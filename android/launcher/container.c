/* container.c — `lord-droid run <uid>`: the supervisor. Runs as root inside the transient service
 * lordos-android-<uid>.service (memory, pids and device limits from systemd; cgroup delegated to us), builds the
 * container, waits for it, and tears it down.
 *
 *   P (this process, host root)          C (container init; pid 1 of its pid namespace)
 *   clone(USER|NS|PID|IPC|UTS|NET) --->  waits on `go`
 *   uid_map/gid_map: 0 -> base, 1 Mi ids
 *   C into <service>/android (delegated)
 *   go #1  -------------------------->   mounts / private, says `ready`
 *   H = fork: images loop-mounted read-only with the new mount API, idmapped through C's user namespace;
 *       private /dev tmpfs (owned by the host's initial namespace, so its nodes work) with only the nodes Android
 *       needs; /run tmpfs with the Wayland socket; /data; waydroid.prop. setns(C's mount ns) and move_mount.
 *       The binds of host paths (/data, the files) are made private before they are attached: a clone of a host
 *       mount is otherwise a peer of it, and what Android mounts under /data would appear on the host.
 *   P checks C's mountinfo: no mount there may be shared or a slave (fail closed)
 *   pasta into C's network namespace (own cgroup lordos-net-android.scope: the firewall row lordos:android)
 *   go #2  -------------------------->   cgroup ns, proc/sys/cgroup2, setresuid(0) = host `base`, pivot_root,
 *                                        bounding set without module/rawio/boot/time/mac/syslog, seccomp,
 *                                        exec /init (Android's init; without CAP_SYS_BOOT it runs in container
 *                                        mode: SIGTERM shuts Android down)
 *   reads /dev/kmsg (a FIFO) into the journal; watches for Android's launcher; SIGTERM -> C, then SIGKILL. */
#include "droid.h"
#include "ctlproto.h"
#include "pulse.h"
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <grp.h>
#include <linux/loop.h>
#include <poll.h>
#include <pwd.h>
#include <sched.h>
#include <signal.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/mount.h>
#include <sys/prctl.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <sys/sysmacros.h>
#include <sys/un.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

static void logf_(const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    fputs("lord-droid: ", stderr);
    vfprintf(stderr, fmt, ap);
    fputc('\n', stderr);
    va_end(ap);
}
#define FAIL(...) do { logf_(__VA_ARGS__); goto fail; } while (0)

static int write_file(const char *path, const char *s) {
    int fd = open(path, O_WRONLY | O_CLOEXEC);
    if (fd < 0) return -1;
    ssize_t w = write(fd, s, strlen(s));
    close(fd);
    return w == (ssize_t)strlen(s) ? 0 : -1;
}
static double now_s(void) {
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return (double)t.tv_sec + t.tv_nsec / 1e9;
}

/* ---- cgroup: <service>/{supervisor,android,lordos-net-android.scope} ---- */
static char cg_svc[600];
static int cgroup_setup(uid_t base) {
    FILE *f = fopen("/proc/self/cgroup", "re");
    char line[512] = "";
    if (!f) return -1;
    while (fgets(line, sizeof line, f))
        if (!strncmp(line, "0::", 3)) break;
    fclose(f);
    line[strcspn(line, "\n")] = 0;
    if (strncmp(line, "0::/", 4) || strstr(line, "..")) return -1;
    snprintf(cg_svc, sizeof cg_svc, "/sys/fs/cgroup%s", line + 3);
    if (!strstr(cg_svc, "/lordos-android-")) { logf_("not inside lordos-android-<uid>.service (%s)", cg_svc); return -1; }
    char p[700];
    snprintf(p, sizeof p, "%s/supervisor", cg_svc);
    if (mkdir(p, 0755) && errno != EEXIST) return -1;
    snprintf(p, sizeof p, "%s/supervisor/cgroup.procs", cg_svc);
    if (write_file(p, "0")) return -1;
    /* cgroup v2 refuses to enable controllers for the children of a cgroup that still holds processes itself
     * (EBUSY, LordOS QA B7). droid_run calls this before it starts any child, so normally nothing else is there;
     * one 24.0 boot-check still got EBUSY (2026-12-14, sound proxy then started before this, cause not found).
     * Whatever is there is moved into supervisor/ too, and a refusal moves it again and retries a few times;
     * each pass after the first logs the pids it moved and their comm. */
    snprintf(p, sizeof p, "%s/cgroup.subtree_control", cg_svc);
    for (int tries = 0;; tries++) {
        char procs[700], sup[700], pid[24], moved[512] = "";
        size_t ml = 0;
        snprintf(procs, sizeof procs, "%s/cgroup.procs", cg_svc);
        snprintf(sup, sizeof sup, "%s/supervisor/cgroup.procs", cg_svc);
        FILE *pf = fopen(procs, "re");
        if (pf) {
            while (fgets(pid, sizeof pid, pf)) {
                pid[strcspn(pid, "\n")] = 0;
                if (!pid[0] || strspn(pid, "0123456789") != strlen(pid)) continue;
                if (tries > 0 && ml < sizeof moved - 1) {
                    char cp[64], comm[32] = "?";
                    snprintf(cp, sizeof cp, "/proc/%s/comm", pid);
                    FILE *cf = fopen(cp, "re");
                    if (cf) {
                        if (fgets(comm, sizeof comm, cf)) comm[strcspn(comm, "\n")] = 0;
                        fclose(cf);
                    }
                    int n = snprintf(moved + ml, sizeof moved - ml, " %s(%s)", pid, comm);
                    if (n > 0) ml = ml + (size_t)n < sizeof moved ? ml + (size_t)n : sizeof moved - 1;
                }
                if (write_file(sup, pid) && errno != ESRCH)
                    logf_("could not move pid %s into supervisor/: %s", pid, strerror(errno));
            }
            fclose(pf);
        }
        if (tries > 0)
            logf_("memory/pids controllers: attempt %d, moved again:%s", tries + 1, moved[0] ? moved : " nothing");
        if (!write_file(p, "+memory +pids")) {
            if (tries > 0) logf_("memory/pids controllers on after %d attempts", tries + 1);
            break;
        }
        if (errno != EBUSY || tries >= 9) { logf_("could not enable memory/pids controllers: %s", strerror(errno)); break; }
        struct timespec ts = { 0, 20 * 1000 * 1000 };
        nanosleep(&ts, NULL);
    }
    static const char *const sub[] = { "android", "lordos-net-android.scope" };
    for (int i = 0; i < 2; i++) {
        snprintf(p, sizeof p, "%s/%s", cg_svc, sub[i]);
        if (mkdir(p, 0755) && errno != EEXIST) return -1;
    }
    /* Delegate android/ to the container's root (cgroup v2 delegation: the directory and its three files) */
    static const char *const del[] = { "", "/cgroup.procs", "/cgroup.threads", "/cgroup.subtree_control" };
    for (int i = 0; i < 4; i++) {
        snprintf(p, sizeof p, "%s/android%s", cg_svc, del[i]);
        if (chown(p, base, base)) return -1;
    }
    return 0;
}
static int cgroup_put(const char *sub, pid_t pid) {
    char p[700], v[32];
    snprintf(p, sizeof p, "%s/%s/cgroup.procs", cg_svc, sub);
    snprintf(v, sizeof v, "%d", (int)pid);
    return write_file(p, v);
}
static long cgroup_read(const char *sub, const char *file) {
    char p[700], v[64] = "";
    snprintf(p, sizeof p, "%s/%s/%s", cg_svc, sub, file);
    int fd = open(p, O_RDONLY | O_CLOEXEC);
    if (fd < 0) return -1;
    ssize_t r = read(fd, v, sizeof v - 1);
    close(fd);
    return r > 0 ? atol(v) : -1;
}

/* LordOS pauses Android by freezing android/ alone (its admin action android-freeze writes android/cgroup.freeze), so
 * this supervisor stays awake: a stop, ours or the one systemd sends at shutdown, thaws Android first (a frozen init
 * never sees SIGTERM; systemd refuses to stop a unit frozen whole, ~90 s at reboot, LordOS ws244 e2e) */
static int android_paused(void) { return (droid_paused_bits(cg_svc) & DROID_PAUSED_CHILD) != 0; }
static void android_thaw(void) {
    if (droid_child_thaw(cg_svc)) logf_("could not thaw Android: %s", strerror(errno));   /* plan.c: never through a link */
}

static int person_fd(const DroidCfg *c, int (*open_fn)(const DroidCfg *, const char *), const char *arg, int *code);
static int open_shared_as_person(const DroidCfg *c, const char *unused);
static int shared_ro;                      /* H: ~/Android up, but Android can't write (the person's group is shared) */

/* ---- H: the mounts ---- */
typedef struct { int ctl, imgfd; } LoopReal;
static int lr_get_free(void *ud) { return ioctl(((LoopReal *)ud)->ctl, LOOP_CTL_GET_FREE); }
static int lr_open(void *ud, const char *dev) { (void)ud; return open(dev, O_RDONLY | O_CLOEXEC); }
static int lr_configure(void *ud, int fd) {
    struct loop_config cfg;
    memset(&cfg, 0, sizeof cfg);
    cfg.fd = (unsigned)((LoopReal *)ud)->imgfd;
    cfg.info.lo_flags = LO_FLAGS_READ_ONLY | LO_FLAGS_AUTOCLEAR;
    return ioctl(fd, LOOP_CONFIGURE, &cfg);
}
static void lr_close(void *ud, int fd) { (void)ud; close(fd); }
static void lr_sleep(void *ud, int ms) { (void)ud; struct timespec ts = { ms / 1000, (long)(ms % 1000) * 1000000L }; nanosleep(&ts, NULL); }

/* imgst (may be NULL): the stat of the file the loop device was given, for the image-info record's stamp */
static int loop_mount(const char *img, int userns, struct stat *imgst) {
    int imgfd = open(img, O_RDONLY | O_CLOEXEC), ctl = open("/dev/loop-control", O_RDWR | O_CLOEXEC), lfd = -1;
    char dev[32];
    if (imgst && imgfd >= 0 && fstat(imgfd, imgst)) memset(imgst, 0, sizeof *imgst);
    if (imgfd < 0 || ctl < 0) {
        logf_("%s: %s", imgfd < 0 ? img : "/dev/loop-control", strerror(errno));
        if (imgfd >= 0) close(imgfd);
        if (ctl >= 0) close(ctl);
        return -1;
    }
    /* right after boot the node or loop-control may not be ready yet: a bounded backoff (droid_loop_acquire) */
    LoopReal lr = { ctl, imgfd };
    static const DroidLoopOps ops = { lr_get_free, lr_open, lr_configure, lr_close, lr_sleep };
    int err = 0;
    lfd = droid_loop_acquire(&ops, &lr, dev, sizeof dev, &err);
    close(ctl);
    close(imgfd);
    if (lfd < 0) {
        logf_("no loop device for %s: %s%s", img, strerror(err),
              err == EPERM ? " (the unit's device filter: was the loop driver loaded when it started?)" : "");
        return -1;
    }
    int fs = fsopen("ext4", FSOPEN_CLOEXEC), m = -1;
    if (fs < 0 || fsconfig(fs, FSCONFIG_SET_STRING, "source", dev, 0) ||
        fsconfig(fs, FSCONFIG_SET_FLAG, "ro", NULL, 0) || fsconfig(fs, FSCONFIG_CMD_CREATE, NULL, NULL, 0) ||
        (m = fsmount(fs, FSMOUNT_CLOEXEC, MOUNT_ATTR_RDONLY | MOUNT_ATTR_NODEV)) < 0) {
        logf_("mount %s (%s): %s", img, dev, strerror(errno));
        close(lfd);
        return -1;
    }
    close(fs);
    close(lfd);                         /* autoclear: the loop device goes with the last mount */
    struct mount_attr a = { .attr_set = MOUNT_ATTR_IDMAP, .userns_fd = (unsigned)userns };
    if (mount_setattr(m, "", AT_EMPTY_PATH, &a, sizeof a)) { logf_("idmap %s: %s", img, strerror(errno)); close(m); return -1; }
    return m;
}
static int tmpfs_mount(uid_t uid, const char *extra) {
    int fs = fsopen("tmpfs", FSOPEN_CLOEXEC), m = -1;
    char v[32];
    snprintf(v, sizeof v, "%u", (unsigned)uid);
    if (fs < 0 || fsconfig(fs, FSCONFIG_SET_STRING, "mode", "0755", 0) || fsconfig(fs, FSCONFIG_SET_STRING, "uid", v, 0) ||
        fsconfig(fs, FSCONFIG_SET_STRING, "gid", v, 0) || fsconfig(fs, FSCONFIG_SET_STRING, "size", extra, 0) ||
        fsconfig(fs, FSCONFIG_CMD_CREATE, NULL, NULL, 0) ||
        (m = fsmount(fs, FSMOUNT_CLOEXEC, MOUNT_ATTR_NOSUID | MOUNT_ATTR_NOEXEC)) < 0)
        logf_("tmpfs: %s", strerror(errno));
    if (fs >= 0) close(fs);
    return m;
}
static int node(int dir, const char *name, mode_t mode, dev_t dev, uid_t owner) {
    if (mknodat(dir, name, mode, dev) || fchownat(dir, name, owner, owner, AT_SYMLINK_NOFOLLOW) ||
        fchmodat(dir, name, mode & 07777, 0)) {
        logf_("node %s: %s", name, strerror(errno));
        return -1;
    }
    return 0;
}
static int host_rdev(const char *path, dev_t *d) {
    struct stat st;
    if (stat(path, &st) || !S_ISCHR(st.st_mode)) return -1;
    *d = st.st_rdev;
    return 0;
}
static int attach(int m, const char *root, const char *rel) {
    char p[512];
    snprintf(p, sizeof p, "%s%s", root, rel);
    if (move_mount(m, "", AT_FDCWD, p, MOVE_MOUNT_F_EMPTY_PATH)) { logf_("attach %s: %s", p, strerror(errno)); return -1; }
    close(m);
    return 0;
}
/* A clone of a host mount starts in the host mount's peer group (open_tree copies a shared mount as shared): once
 * attached in the container, Android's own mounts under it (vold's /data/user/0 binds, init's `shared rec`) would
 * propagate back into the host's namespace. Every bind of a host path is made private while it is still detached. */
static int private_tree(int m, const char *what) {
    struct mount_attr a = { .propagation = MS_PRIVATE };
    if (m >= 0 && mount_setattr(m, "", AT_EMPTY_PATH, &a, sizeof a)) {
        logf_("private %s: %s", what, strerror(errno));
        close(m);
        return -1;
    }
    return m;
}
static int bind_tree(const char *path) {
    int m = (int)open_tree(AT_FDCWD, path, OPEN_TREE_CLONE | OPEN_TREE_CLOEXEC);
    if (m < 0) logf_("open_tree %s: %s", path, strerror(errno));
    return private_tree(m, path);
}

/* ---- the render node (docs/ANDROID.md §9.3) ----
 * Only a DRM render node: no modesetting, no DRM master, no display; just GPU command submission and buffer
 * allocation, which the kernel already isolates per open file. The container gets a new inode with the node's
 * device number in its private /dev (the host's node keeps its owner and mode), and the service's device
 * filter allows that one device and nothing else under major 226. The person must be able to open the node
 * themselves: Android never gets a GPU its person could not use. */
static dev_t render_rdev;

static int read_line_val(const char *path, const char *key, char *out, size_t n) {
    char b[1024];
    int fd = open(path, O_RDONLY | O_CLOEXEC | O_NOFOLLOW);
    if (fd < 0) return -1;
    ssize_t r = read(fd, b, sizeof b - 1);
    close(fd);
    if (r <= 0) return -1;
    b[r] = 0;
    size_t kl = strlen(key);
    for (char *l = b; l && *l; l = strchr(l, '\n') ? strchr(l, '\n') + 1 : NULL) {
        if (!strncmp(l, key, kl) && l[kl] == '=') {
            size_t vl = strcspn(l + kl + 1, "\n");
            if (vl >= n) return -1;
            memcpy(out, l + kl + 1, vl);
            out[vl] = 0;
            return 0;
        }
    }
    return -1;
}

static int render_setup(DroidCfg *c) {
    if (!droid_render_name_ok(c->render)) { logf_("render node: name must be renderD128..renderD255"); return -1; }
    int dir = open("/dev/dri", O_PATH | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
    int fd = dir < 0 ? -1 : openat(dir, c->render, O_PATH | O_NOFOLLOW | O_CLOEXEC);
    if (dir >= 0) close(dir);
    struct stat st;
    if (fd < 0 || fstat(fd, &st) || !S_ISCHR(st.st_mode) ||
        !droid_render_dev_ok(c->render, major(st.st_rdev), minor(st.st_rdev))) {
        logf_("render node /dev/dri/%s: not a DRM render node", c->render);
        if (fd >= 0) close(fd);
        return -1;
    }
    /* the kernel's own name for that device number must be the render node, never card* */
    char sp[96], v[64];
    snprintf(sp, sizeof sp, "/sys/dev/char/%u:%u/uevent", major(st.st_rdev), minor(st.st_rdev));
    char want[32];
    snprintf(want, sizeof want, "dri/%s", c->render);
    if (read_line_val(sp, "DEVNAME", v, sizeof v) || strcmp(v, want)) {
        logf_("render node %s: sysfs names it %s", c->render, v);
        close(fd);
        return -1;
    }
    /* the person's own access, decided by the kernel (mode, group, logind's ACL): reopen this inode as them */
    pid_t p = fork();
    if (p == 0) {
        char self[64];
        snprintf(self, sizeof self, "/proc/self/fd/%d", fd);
        if (initgroups(c->user, c->gid) || setresgid(c->gid, c->gid, c->gid) || setresuid(c->uid, c->uid, c->uid))
            _exit(2);
        int o = open(self, O_RDWR | O_CLOEXEC | O_NOCTTY);
        _exit(o < 0 ? 1 : 0);
    }
    int ws = 0;
    if (p < 0 || waitpid(p, &ws, 0) < 0 || !WIFEXITED(ws) || WEXITSTATUS(ws)) {
        logf_("render node %s: %s may not open it", c->render, c->user);
        close(fd);
        return -1;
    }
    close(fd);
    render_rdev = st.st_rdev;
    snprintf(sp, sizeof sp, "/sys/dev/char/%u:%u/device/uevent", major(st.st_rdev), minor(st.st_rdev));
    const char *vk = read_line_val(sp, "DRIVER", v, sizeof v) ? NULL : droid_vulkan_for_driver(v);
    snprintf(c->vulkan, sizeof c->vulkan, "%s", vk ? vk : "");
    logf_("GPU: /dev/dri/%s (%u:%u, driver %s)", c->render, major(st.st_rdev), minor(st.st_rdev), vk ? v : "?");
    return 0;
}

/* Test only (--display): a Wayland socket of a compositor the person runs (a headless weston in the GPU test),
 * bound into the container instead of a lord-server security-context socket. It must be a socket the person
 * owns and others may write (the hwcomposer connects as an unprivileged uid of the container's range). */
static int test_display_tree(const DroidCfg *c) {
    int fd = open(c->test_display, O_PATH | O_NOFOLLOW | O_CLOEXEC);
    struct stat st;
    if (fd < 0 || fstat(fd, &st) || !S_ISSOCK(st.st_mode) || st.st_uid != c->uid || !(st.st_mode & 0002)) {
        logf_("--display %s: must be a socket owned by %s, mode o+w", c->test_display, c->user);
        if (fd >= 0) close(fd);
        return -1;
    }
    int m = (int)open_tree(fd, "", AT_EMPTY_PATH | OPEN_TREE_CLONE | OPEN_TREE_CLOEXEC);
    if (m < 0) logf_("open_tree %s: %s", c->test_display, strerror(errno));
    close(fd);
    return private_tree(m, c->test_display);
}

/* The helper user namespace of the shared folder's idmap: only the person's uid and gid, each to base + MediaProvider's
 * uid (droid_shared_map_line); the gid only when it is the person's own. A child unshares it and waits; its ns fd is kept, the child killed. fd or -1. */
/* Whether the person's primary group is theirs alone (droid_gid_private over the group entry and every account
 * with that primary gid). */
static int gid_private(const DroidCfg *c) {
    struct group *g = getgrgid(c->gid);
    const char *const none[] = { NULL };
    const char *const *members = g ? (const char *const *)g->gr_mem : none;
    static DroidPwEnt users[256];
    size_t n = 0;
    int over = 0;
    setpwent();
    struct passwd *pw;
    while ((pw = getpwent())) {
        if (pw->pw_gid != c->gid) continue;
        if (n < sizeof users / sizeof *users) users[n++] = (DroidPwEnt){ pw->pw_uid, pw->pw_gid };
        else over = 1;
    }
    endpwent();
    return !over && droid_gid_private(c->gid, c->uid, c->user, members, users, n);
}

static int shared_idmap_ns(const DroidCfg *c, unsigned long media_uid) {
    char ul[64], gl[64], p[64];
    int map_gid = gid_private(c);
    if (!map_gid) {
        shared_ro = 1;
        logf_("~/Android: the person's primary group is shared with others; only the uid is mapped, so Android can "
              "read the folder but not write to it (shared=on readonly)");
    }
    /* an app's primary gid is its uid (Android gives every app uid the group of the same number): MediaProvider
     * creates files with it, so the person's gid maps there, or its writes fail with EOVERFLOW */
    if (droid_shared_map_line(ul, sizeof ul, c->uid, c->base, media_uid) < 0 ||
        (map_gid && droid_shared_map_line(gl, sizeof gl, c->gid, c->base, media_uid) < 0))
        return -1;
    int pp[2];
    if (pipe2(pp, O_CLOEXEC)) return -1;
    pid_t k = fork();
    if (k == 0) {
        close(pp[0]);
        prctl(PR_SET_PDEATHSIG, SIGKILL);
        if (unshare(CLONE_NEWUSER) || write(pp[1], "u", 1) != 1) _exit(1);
        for (;;) pause();
    }
    close(pp[1]);
    char b;
    int ns = -1;
    if (k > 0 && read(pp[0], &b, 1) == 1) {
        snprintf(p, sizeof p, "/proc/%d/uid_map", (int)k);
        int ok = !write_file(p, ul);
        snprintf(p, sizeof p, "/proc/%d/gid_map", (int)k);
        if (map_gid) ok = ok && !write_file(p, gl);     /* a shared group stays unmapped (overflow gid) */
        snprintf(p, sizeof p, "/proc/%d/ns/user", (int)k);
        if (ok) ns = open(p, O_RDONLY | O_CLOEXEC);
    }
    close(pp[0]);
    if (k > 0) { kill(k, SIGKILL); waitpid(k, NULL, 0); }
    return ns;
}

/* The shared folder (docs/ANDROID.md §7, X6): the person's own ~/Android, opened as the person (person_fd: one
 * component from the home, O_PATH | O_NOFOLLOW, owner and mode checked), cloned alone (no submounts, nothing else of
 * the home), private, idmapped (the uid and gid to MediaProvider's), nosuid, nodev, noexec. A detached
 * mount, -2 when the person has none to give, -1 on failure (Android then starts without it). */
static const char *shared_off;             /* H: why the shared folder is off (droid_shared_state_ok) */
static int shared_tree(const DroidCfg *c) {
    int code = 0;
    int dfd = person_fd(c, open_shared_as_person, NULL, &code);
    if (dfd < 0) {
        shared_off = code == 4 ? "limit" : "refused";
        logf_("~/Android: not shared (%s); Android starts without it", code == 4 ? "the sweep of setuid, setgid and "
              "execute bits hit a limit" : "not the person's own folder, or a link");
        return -2;
    }
    shared_off = "mapfail";
    /* MediaProvider's uid from this /data's packages.list (the host directory attached as Android's /data); a
     * first boot has none yet: no bind this time, the next start has it ("off firstboot": by design, not a failure) */
    unsigned long media_uid = 0;
    if (droid_media_uid(c->data, &media_uid)) {
        char pl[400];
        struct stat pst;
        snprintf(pl, sizeof pl, "%s/system/packages.list", c->data);
        shared_off = droid_shared_nomap_why(lstat(pl, &pst) == 0);
        close(dfd);
        if (!strcmp(shared_off, "firstboot"))
            logf_("~/Android: not shared this time: Android's first boot has no /data/system/packages.list yet; the "
                  "next start shares it");
        else
            logf_("~/Android: not shared: no usable %s line in Android's /data/system/packages.list", DROID_MEDIA_PKG);
        return -1;
    }
    shared_off = "mapfail";
    int m = (int)open_tree(dfd, "", AT_EMPTY_PATH | OPEN_TREE_CLONE | OPEN_TREE_CLOEXEC);
    close(dfd);
    if (m < 0) { logf_("open_tree ~/Android: %s", strerror(errno)); return -1; }
    if ((m = private_tree(m, "~/Android")) < 0) return -1;
    int ns = shared_idmap_ns(c, media_uid);
    if (ns < 0) { logf_("~/Android: no idmap namespace"); close(m); return -1; }
    struct mount_attr a = { .attr_set = droid_shared_attr(), .userns_fd = (unsigned)ns };
    int r = mount_setattr(m, "", AT_EMPTY_PATH, &a, sizeof a);
    int e = errno;
    close(ns);
    if (r) {
        logf_("~/Android: idmapped mount refused (%s): the home's filesystem or the kernel can't idmap it", strerror(e));
        close(m);
        return -1;
    }
    return m;
}

/* run/shared: "on", or "off <reason>"; write_state copies it into the state file's shared= line. The file is
 * opened on the host (shared_file) before build_mounts joins the container's mount namespace. */
static int shared_file(const DroidCfg *c) {
    char p[300];
    snprintf(p, sizeof p, "%s/shared", c->run);
    return open(p, O_WRONLY | O_CREAT | O_TRUNC | O_NOFOLLOW | O_CLOEXEC, 0644);
}
static void write_shared(int fd, const char *off) {
    char v[32];
    int n = off ? snprintf(v, sizeof v, "off %s\n", off) : snprintf(v, sizeof v, shared_ro ? "on readonly\n" : "on\n");
    if (fd >= 0 && write(fd, v, (size_t)n) != n) logf_("run/shared: %s", strerror(errno));
    if (fd >= 0) close(fd);
}

/* Attaches the shared folder at <root>/data/media/0/LordOS, after /data is attached. Every step is opened from the
 * attached /data with O_NOFOLLOW (Android's /data is the container's: a link there is never followed); folders that
 * are missing are made for media_rw, 0770, as vold and init make them. */
static int attach_shared(const DroidCfg *c, int m) {
    char p[400];
    snprintf(p, sizeof p, "%s/data", c->root);
    int d = open(p, O_PATH | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
    static const char *const steps[] = { "media", "0", "LordOS" };
    uid_t mrw = c->base + DROID_AID_MEDIA_RW;
    for (size_t i = 0; d >= 0 && i < sizeof steps / sizeof *steps; i++) {
        int made = mkdirat(d, steps[i], 0770) == 0;
        if (made && (fchownat(d, steps[i], mrw, mrw, AT_SYMLINK_NOFOLLOW) || fchmodat(d, steps[i], 0770, 0))) {
            close(d);
            d = -1;
            break;
        }
        int n = openat(d, steps[i], O_PATH | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
        close(d);
        d = n;
    }
    if (d < 0) { logf_("/data/" DROID_SHARED_IN ": not a folder; Android starts without ~/Android"); close(m); return -1; }
    int r = move_mount(m, "", d, "", MOVE_MOUNT_F_EMPTY_PATH | MOVE_MOUNT_T_EMPTY_PATH);
    if (r) logf_("attach ~/Android: %s", strerror(errno));
    close(d);
    close(m);
    return r ? -1 : 0;
}

#define DROID_MATRIX "system/etc/vintf/compatibility_matrix.device.xml"
/* A copy of one of the image's init files, edited line by line, bound over the original. The image is data:
 * size-capped read, no links followed, only whole lines dropped or replaced. */
typedef const char *(*LineEdit)(const char *line, size_t len);
static int patch_rc(int sys, const char *rel, const char *run, const char *name, LineEdit edit) {
    char in[16384], out[17408], p[300];
    int fd = openat(sys, rel, O_RDONLY | O_CLOEXEC | O_NOFOLLOW);
    if (fd < 0) { logf_("%s: %s", rel, strerror(errno)); return -1; }
    ssize_t n = read(fd, in, sizeof in - 1);
    close(fd);
    if (n <= 0 || n == (ssize_t)sizeof in - 1) { logf_("%s: unexpected size", rel); return -1; }
    in[n] = 0;
    size_t o = 0;
    for (char *l = in, *e; *l; l = e) {
        e = strchr(l, '\n');
        e = e ? e + 1 : l + strlen(l);
        const char *r = edit(l, (size_t)(e - l));
        size_t rl = r ? strlen(r) : (size_t)(e - l);
        if (o + rl >= sizeof out) return -1;
        memcpy(out + o, r ? r : l, rl);
        o += rl;
    }
    snprintf(p, sizeof p, "%s/%s", run, name);
    fd = open(p, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC | O_NOFOLLOW, 0644);
    if (fd < 0 || write(fd, out, o) != (ssize_t)o) { logf_("%s: %s", p, strerror(errno)); if (fd >= 0) close(fd); return -1; }
    close(fd);
    return 0;
}
static int starts(const char *l, const char *w) {
    while (*l == ' ' || *l == '\t') l++;
    return !strncmp(l, w, strlen(w));
}
/* ueventd asks for a 16 MiB netlink buffer; past net.core.rmem_max that needs SO_RCVBUFFORCE, which a user
 * namespace can't have, and ueventd exits (a critical service: Android reboots). Ask for 128 KiB. */
static const char *edit_ueventd(const char *l, size_t n) {
    (void)n;
    return starts(l, "uevent_socket_rcvbuf_size") ? "uevent_socket_rcvbuf_size 128K\n" : NULL;
}
/* bpfloader needs bpf(2) with CAP_SYS_ADMIN in the host's namespace, which the container never has, and is
 * marked reboot_on_failure. Without it netd waits for bpf.progs_loaded; set it so the boot goes on (no per-app
 * traffic accounting or BPF firewall inside Android; LordOS's firewall is outside anyway). */
static const char *edit_bpfloader(const char *l, size_t n) {
    (void)n;
    if (starts(l, "reboot_on_failure")) return "";
    if (starts(l, "exec_start bpfloader")) return "    exec_start bpfloader\n    setprop bpf.progs_loaded 1\n";
    if (starts(l, "write /proc/sys/kernel/unprivileged_bpf_disabled")) return "";
    return NULL;
}

/* LordOS's location bridge (A3) serves android.hardware.gnss@1.0::IGnss/default from the host over hwbinder;
 * Android's HIDL clients look a HAL up only when the device manifest declares it, and Waydroid's vendor image
 * declares no GNSS. One <hal> entry is added before </manifest>; nothing else changes. */
static const char *edit_manifest(const char *l, size_t n) {
    (void)n;
    if (starts(l, "</manifest>"))
        return "    <hal format=\"hidl\">\n"
               "        <name>android.hardware.gnss</name>\n"
               "        <transport>hwbinder</transport>\n"
               "        <version>1.0</version>\n"
               "        <interface>\n"
               "            <name>IGnss</name>\n"
               "            <instance>default</instance>\n"
               "        </interface>\n"
               "        <fqname>@1.0::IGnss/default</fqname>\n"
               "    </hal>\n"
               "</manifest>\n";
    return NULL;
}

/* A `user` image compares the kernel with its framework compatibility matrix at every boot (Build.isBuildConsistent;
 * userdebug images skip it) and, when they don't match, shows "There's an internal problem with your device" over the
 * first app. libvintf reads the kernel's SELinux policy version from selinuxfs, which the container doesn't have, so
 * it is always 0 here and the matrix asks for 30. The version it asks for is all that changes: the rest of the check
 * (manifests against matrices) still runs. */
static const char *edit_matrix(const char *l, size_t n) {
    (void)n;
    return starts(l, "<kernel-sepolicy-version>") ? "        <kernel-sepolicy-version>0</kernel-sepolicy-version>\n" : NULL;
}

/* A build.prop of the mounted system image (sys), never through a link, at most 64 KiB; its length or -1 */
static ssize_t read_prop(int sys, const char *rel, char *buf, size_t cap) {
    int fd = openat(sys, rel, O_RDONLY | O_CLOEXEC | O_NOFOLLOW | O_NONBLOCK);
    struct stat st;
    ssize_t n = -1;
    if (fd >= 0 && !fstat(fd, &st) && S_ISREG(st.st_mode) && st.st_size >= 0 && (size_t)st.st_size < cap) {
        n = 0;
        for (ssize_t k; (size_t)n < cap - 1 && (k = read(fd, buf + n, cap - 1 - (size_t)n)) != 0; n += k)
            if (k < 0) { if (errno == EINTR) { k = 0; continue; } n = -1; break; }
    }
    if (fd >= 0) close(fd);
    return n;
}

/* The installed image's version for LordOS (droid.h, droid_image_info): read from the image just mounted, written next
 * to it by rename (root's, 0644). Only logged when it fails: Android starts all the same. */
static void record_image_info(const DroidCfg *c, int sys, const struct stat *imgst) {
    enum { CAP = 65536 };
    char *sp = malloc(CAP), *pp = malloc(CAP), rec[512], tmp[300], dst[300];
    ssize_t sn = sp ? read_prop(sys, "system/build.prop", sp, CAP) : -1;
    ssize_t pn = pp ? read_prop(sys, "system/product/etc/build.prop", pp, CAP) : -1;
    int n = !imgst->st_ino ? -1 : droid_image_info(rec, sizeof rec, sp, sn > 0 ? (size_t)sn : 0, pp, pn > 0 ? (size_t)pn : 0,
                                                    (unsigned long long)imgst->st_ino, (unsigned long long)imgst->st_size,
                                                    (long long)imgst->st_mtim.tv_sec, imgst->st_mtim.tv_nsec);
    free(sp);
    free(pp);
    if (n < 0) { logf_("image version: not found in the system image's build.prop"); return; }
    snprintf(tmp, sizeof tmp, "%s/.%s.%d", c->images, DROID_IMAGE_INFO, (int)getpid());
    snprintf(dst, sizeof dst, "%s/%s", c->images, DROID_IMAGE_INFO);
    unlink(tmp);
    int fd = open(tmp, O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW | O_CLOEXEC, 0644);
    int bad = fd < 0 || write(fd, rec, (size_t)n) != n || fchmod(fd, 0644) || fsync(fd);
    if (fd >= 0 && close(fd)) bad = 1;
    if (!bad && rename(tmp, dst)) bad = 1;
    if (bad) { logf_("image version: %s: %s", dst, strerror(errno)); unlink(tmp); }
}

static int build_mounts(const DroidCfg *c, int userns, int mntns) {
    char img[300], p[300];
    struct stat sysst;
    memset(&sysst, 0, sizeof sysst);
    snprintf(img, sizeof img, "%s/system.img", c->images);
    int sys = loop_mount(img, userns, &sysst);
    snprintf(img, sizeof img, "%s/vendor.img", c->images);
    int ven = loop_mount(img, userns, NULL);
    if (sys < 0 || ven < 0) return -1;
    record_image_info(c, sys, &sysst);

    /* /dev: only what Android needs. The binder nodes are new inodes with the host's device numbers, owned by
     * the container; the host's own /dev/binder* stay root 0600. The cgroup device filter allows only these. */
    int dev = tmpfs_mount(c->base, "8m");
    if (dev < 0) return -1;
    static const struct { const char *n; unsigned ma, mi; } std[] = {
        { "null", 1, 3 }, { "zero", 1, 5 }, { "full", 1, 7 }, { "random", 1, 8 }, { "urandom", 1, 9 },
        { "tty", 5, 0 }, { "fuse", 10, 229 },
    };
    for (size_t i = 0; i < sizeof std / sizeof std[0]; i++)
        if (node(dev, std[i].n, S_IFCHR | 0666, makedev(std[i].ma, std[i].mi), c->base)) return -1;
    static const char *const binders[] = { "binder", "hwbinder", "vndbinder" };
    for (int i = 0; i < 3; i++) {
        dev_t d;
        snprintf(p, sizeof p, "/dev/%s", binders[i]);
        if (host_rdev(p, &d)) { logf_("%s missing: load binder_linux with devices=binder,hwbinder,vndbinder", p); return -1; }
        if (node(dev, binders[i], S_IFCHR | 0666, d, c->base)) return -1;
    }
    if (node(dev, "kmsg", S_IFIFO | 0622, 0, c->base)) return -1;      /* Android's kernel log -> our journal */
    if (c->render[0]) {
        snprintf(p, sizeof p, "dri/%s", c->render);
        if (!render_rdev || mkdirat(dev, "dri", 0755) || fchownat(dev, "dri", c->base, c->base, 0) ||
            node(dev, p, S_IFCHR | 0666, render_rdev, c->base)) return -1;
    }
    if (symlinkat("pts/ptmx", dev, "ptmx") || mkdirat(dev, "pts", 0755)) return -1;
    /* the hwcomposer's input FIFOs: without /dev/input it logs "Failed to open pipe to InputFlinger" and Android gets
     * no pointer, keyboard or touch. They are made here, before init, and the supervisor keeps each open read-write
     * (input_hold): init's keychord scan opens every /dev/input entry read-only, which on a FIFO with no writer
     * blocks init itself (measured: Android hangs in KeychordInit). With a writer there, the open returns, the
     * evdev ioctl fails and init closes it. */
    if (droid_dev_input(dev, c->base + DROID_AID_SYSTEM, c->base + DROID_AID_SYSTEM)) {
        logf_("/dev/input: %s", strerror(errno));
        return -1;
    }

    /* /run: the Wayland socket lord-server listens on for Android (wp_security_context), at /run/xdg/wayland-0 */
    int run = tmpfs_mount(c->base, "4m");
    if (run < 0) return -1;
    if (mkdirat(run, "xdg", 0700) || fchownat(run, "xdg", c->base + DROID_HOST_AID, c->base + DROID_HOST_AID, 0))
        return -1;
    int t = openat(run, "xdg/wayland-0", O_CREAT | O_WRONLY | O_CLOEXEC, 0600);
    if (t < 0) return -1;
    close(t);
    /* /run/pulse: the sound proxy's socket (pulse.h), for Android's `system` and the `audio` group (the audio
     * HAL) only */
    if (mkdirat(run, "pulse", 0750) ||
        fchownat(run, "pulse", c->base + DROID_AID_SYSTEM, c->base + DROID_AID_AUDIO, 0) ||
        fchmodat(run, "pulse", 0750, 0))
        return -1;
    t = openat(run, "pulse/native", O_CREAT | O_WRONLY | O_CLOEXEC, 0600);
    if (t < 0) return -1;
    close(t);

    /* ueventd asks for a 16 MiB netlink buffer; past net.core.rmem_max it needs SO_RCVBUFFORCE, which a user
     * namespace can't have, and then it exits (a critical service: Android reboots). A copy of the image's
     * ueventd.rc asking for 128 KiB is bound over it. */
    /* Android 14+ images have no system/etc/init/bpfloader.rc (netbpfload lives in the Tethering APEX;
     * lordos-android's loader copes with a refused bpf(2) by itself), so that edit only applies when the file is there. */
    int has_mtx = faccessat(sys, DROID_MATRIX, F_OK, AT_SYMLINK_NOFOLLOW) == 0;
    int has_bpfrc = faccessat(sys, "system/etc/init/bpfloader.rc", F_OK, AT_SYMLINK_NOFOLLOW) == 0;
    if (patch_rc(sys, "system/etc/ueventd.rc", c->run, "ueventd.rc", edit_ueventd) ||
        (has_bpfrc && patch_rc(sys, "system/etc/init/bpfloader.rc", c->run, "bpfloader.rc", edit_bpfloader)) ||
        (has_mtx && patch_rc(sys, DROID_MATRIX, c->run, "compatibility_matrix.xml", edit_matrix)))
        return -1;
    int data = bind_tree(c->data);
    snprintf(p, sizeof p, "%s/waydroid.prop", c->run);
    int prop = bind_tree(p);
    snprintf(p, sizeof p, "%s/wl/wayland-0", c->run);
    int wl = c->test_display[0] ? test_display_tree(c) : access(p, F_OK) == 0 ? bind_tree(p) : -2;
    snprintf(p, sizeof p, "%s/pulse/native", c->run);
    int snd = access(p, F_OK) == 0 ? bind_tree(p) : -2;
    if (data < 0 || prop < 0 || wl == -1 || snd == -1) return -1;
    int shared = shared_tree(c);              /* optional: Android starts without it */
    int shf = shared_file(c);

    snprintf(p, sizeof p, "%s/ueventd.rc", c->run);
    int uev = bind_tree(p);
    int bpf = -2;
    if (has_bpfrc) {
        snprintf(p, sizeof p, "%s/bpfloader.rc", c->run);
        bpf = bind_tree(p);
    }
    int mtx = -2;
    if (has_mtx) {
        snprintf(p, sizeof p, "%s/compatibility_matrix.xml", c->run);
        mtx = bind_tree(p);
    }
    if (uev < 0 || bpf == -1 || mtx == -1) return -1;
    int man = -2;
    if (c->location) {
        if (patch_rc(ven, "etc/vintf/manifest.xml", c->run, "manifest.xml", edit_manifest)) return -1;
        snprintf(p, sizeof p, "%s/manifest.xml", c->run);
        if ((man = bind_tree(p)) < 0) return -1;
    }
    if (setns(mntns, CLONE_NEWNS)) { logf_("setns mnt: %s", strerror(errno)); return -1; }
    if (attach(sys, c->root, "") || attach(ven, c->root, "/vendor") || attach(dev, c->root, "/dev") ||
        attach(run, c->root, "/run") || attach(data, c->root, "/data") ||
        attach(prop, c->root, "/vendor/waydroid.prop") || attach(uev, c->root, "/system/etc/ueventd.rc") ||
        (bpf >= 0 && attach(bpf, c->root, "/system/etc/init/bpfloader.rc")) || (wl >= 0 && attach(wl, c->root, "/run/xdg/wayland-0")) ||
        (mtx >= 0 && attach(mtx, c->root, "/" DROID_MATRIX)) ||
        (man >= 0 && attach(man, c->root, "/vendor/etc/vintf/manifest.xml")) ||
        (snd >= 0 && attach(snd, c->root, DROID_PULSE_DIR "/native")))
        return -1;
    if (shared >= 0 && !attach_shared(c, shared)) {
        shared_off = NULL;
        logf_("~/Android shared as /sdcard/LordOS (idmapped to MediaProvider's uid and gid%s)", shared_ro ? "; read only for Android" : "");
    }
    write_shared(shf, shared_off);
    return 0;
}

/* Fail closed: after H, before Android runs, no mount in C's namespace may be shared or a slave. Android's init
 * makes its tree shared again (`mount rootfs rootfs / shared rec`), but with every mount private first those are new
 * peer groups of the container's own. 0 when all are private. */
static int mounts_private(pid_t pid) {
    char p[64], *line = NULL;
    size_t cap = 0;
    snprintf(p, sizeof p, "/proc/%d/mountinfo", (int)pid);
    FILE *f = fopen(p, "re");
    int bad = 0, n = 0;
    if (!f) { logf_("%s: %s", p, strerror(errno)); return -1; }
    while (getline(&line, &cap, f) > 0) {
        n++;
        int r = droid_mountinfo_propagates(line);
        if (r) {
            char mp[512] = "?";
            droid_mountinfo_point(line, mp, sizeof mp);
            logf_("container mount %s is %s", mp, r > 0 ? "not private" : "unreadable");
            bad++;
        }
    }
    free(line);
    fclose(f);
    return bad || !n ? -1 : 0;
}

int droid_leftover_mounts(const DroidCfg *c, int report) {
    char *line = NULL, mp[4096];
    size_t cap = 0;
    FILE *f = fopen("/proc/self/mountinfo", "re");
    int n = 0;
    if (!f) return -1;
    while (getline(&line, &cap, f) > 0) {
        if (droid_mountinfo_point(line, mp, sizeof mp)) continue;
        if (!droid_path_beneath(mp, c->data) && !droid_path_beneath(mp, c->run)) continue;
        if (report) logf_("mount left on the host: %s", mp);
        n++;
    }
    free(line);
    fclose(f);
    return n;
}

/* ---- C: inside ---- */
static int go_rd = -1, ready_wr = -1;
static void wait_go(void) {
    char b;
    while (read(go_rd, &b, 1) < 0 && errno == EINTR) {}
    if (b != 'g') _exit(120);
}
static int pivot(const char *root) {
    if (chdir(root) || syscall(SYS_pivot_root, ".", ".") || umount2(".", MNT_DETACH) || chdir("/")) return -1;
    return 0;
}
static void cfail(int code, const char *what) {
    fprintf(stderr, "lord-droid: container: %s: %s\n", what, strerror(errno));
    _exit(code);
}
static void child(const DroidCfg *c) {
    char p[300];
    prctl(PR_SET_PDEATHSIG, SIGKILL);
    wait_go();
    if (mount(NULL, "/", NULL, MS_REC | MS_PRIVATE, NULL)) cfail(121, "make / private");
    if (write(ready_wr, "r", 1) != 1) _exit(122);
    wait_go();
    if (unshare(CLONE_NEWCGROUP)) cfail(123, "cgroup namespace");
    if (setresgid(0, 0, 0) || setgroups(0, NULL) || setresuid(0, 0, 0)) cfail(124, "become root of the namespace");
    /* Cosmetic: the container has its own UTS namespace, so a failure leaves only the inherited name in it. */
    if (sethostname("lordos-android", 14)) { /* not fatal */ }
    snprintf(p, sizeof p, "%s/proc", c->root);
    if (mount("proc", p, "proc", MS_NOSUID | MS_NODEV | MS_NOEXEC, "hidepid=2,gid=3009")) cfail(125, "mount proc");
    snprintf(p, sizeof p, "%s/sys", c->root);
    if (mount("sysfs", p, "sysfs", MS_NOSUID | MS_NODEV | MS_NOEXEC, NULL)) cfail(126, "mount sysfs");
    if (pivot(c->root)) cfail(128, "pivot_root");
    /* What Android's first-stage init would do. It can't run here: it mknods /dev/kmsg, /dev/random and the
     * rest and chmods /proc/cmdline, which a user namespace refuses, and treats each failure as fatal. So the
     * launcher prepares the same tree and starts init's second stage directly. */
    if (mount("devpts", "/dev/pts", "devpts", MS_NOSUID | MS_NOEXEC, "newinstance,ptmxmode=0666,mode=0620,gid=5"))
        cfail(133, "mount devpts");
    if (mkdir("/dev/socket", 0755) || mkdir("/dev/dm-user", 0755)) cfail(134, "/dev/socket");
    if (mount("tmpfs", "/mnt", "tmpfs", MS_NOEXEC | MS_NOSUID | MS_NODEV, "mode=0755,uid=0,gid=1000") ||
        mkdir("/mnt/vendor", 0755) || mkdir("/mnt/product", 0755))
        cfail(135, "mount /mnt");
    if (mount("tmpfs", "/debug_ramdisk", "tmpfs", MS_NOEXEC | MS_NOSUID | MS_NODEV, "mode=0755,uid=0,gid=0") ||
        mount("tmpfs", "/second_stage_resources", "tmpfs", MS_NOEXEC | MS_NOSUID | MS_NODEV, "mode=0755,uid=0,gid=0"))
        cfail(136, "mount ramdisk dirs");
    gid_t readproc = 3009;                  /* AID_READPROC, as first stage gives init */
    if (setgroups(1, &readproc)) cfail(137, "groups");
    /* Inside a user namespace every capability is checked against that namespace, never the host's; the ones
     * that would matter on the host are module loading, raw I/O, the clock, syslog, and the seccomp filter refuses
     * those calls anyway. Zygote gives system_server SYS_MODULE and SYS_TIME and logd asks for SYSLOG, and a capset
     * outside the bounding set is fatal to them, so those stay. Without SYS_BOOT, Android's init knows it runs in a
     * container: SIGTERM shuts Android down cleanly. */
    static const int drop[] = { 17 /* SYS_RAWIO */, 22 /* SYS_BOOT */, 32 /* MAC_OVERRIDE */, 33 /* MAC_ADMIN */ };
    for (size_t i = 0; i < sizeof drop / sizeof drop[0]; i++)
        if (prctl(PR_CAPBSET_DROP, drop[i], 0, 0, 0)) cfail(129, "capability bounding set");
    int nul = open("/dev/null", O_RDWR);
    if (nul < 0) cfail(130, "/dev/null");
    dup2(nul, 0); dup2(nul, 1); dup2(nul, 2);
    for (int fd = 3; fd < 1024; fd++) close(fd);
    if (droid_seccomp_install()) _exit(131);
    struct timespec bt;
    clock_gettime(CLOCK_BOOTTIME, &bt);
    char started[48];
    snprintf(started, sizeof started, "INIT_STARTED_AT=%lld", (long long)bt.tv_sec * 1000000000LL + bt.tv_nsec);
    char *const argv[] = { "/system/bin/init", "second_stage", NULL };
    char *const envp[] = { "PATH=/product/bin:/apex/com.android.runtime/bin:/apex/com.android.art/bin:"
                           "/system_ext/bin:/system/bin:/system/xbin:/odm/bin:/vendor/bin:/vendor/xbin",
                           started, "INIT_SELINUX_TOOK=0", NULL };
    execve("/system/bin/init", argv, envp);
    _exit(132);
}

/* ---- P: the supervisor ---- */
static volatile sig_atomic_t stop_req;
static void on_term(int s) { (void)s; stop_req = 1; }

static int start_wayland(const DroidCfg *c, int *close_wr) {
    char path[300], disp[300];
    if (c->test_display[0]) { logf_("Wayland: test display %s (no lord-server)", c->test_display); return 0; }
    /* in run/wl (root 0700): the socket itself is 0666, reachable only through the container's bind mount */
    snprintf(path, sizeof path, "%s/wl", c->run);
    if ((mkdir(path, 0700) && errno != EEXIST) || chmod(path, 0700)) return -1;
    snprintf(path, sizeof path, "%s/wl/wayland-0", c->run);
    snprintf(disp, sizeof disp, "%s/%s", c->runtime, c->wayland);
    unlink(path);
    int l = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
    struct sockaddr_un a = { .sun_family = AF_UNIX };
    if (strlen(path) >= sizeof a.sun_path) return -1;
    memcpy(a.sun_path, path, strlen(path) + 1);
    if (l < 0 || bind(l, (struct sockaddr *)&a, sizeof a) || listen(l, 16) || chmod(path, 0666)) {
        logf_("wayland socket: %s", strerror(errno));
        return -1;
    }
    int cp[2];
    if (pipe2(cp, O_CLOEXEC)) return -1;
    pid_t h = fork();
    if (h == 0) {
        if (setgroups(0, NULL) || setresgid(c->gid, c->gid, c->gid) || setresuid(c->uid, c->uid, c->uid)) _exit(1);
        /* lord-server offers the security-context manager only to clients it can see are unsandboxed: it opens
         * /proc/<pid>/root, which needs this process to be dumpable again after the uid change */
        prctl(PR_SET_DUMPABLE, 1);
        _exit(droid_wlctx(disp, l, cp[0], "0") ? 1 : 0);
    }
    int st = 0;
    waitpid(h, &st, 0);
    close(l);
    close(cp[0]);
    if (!WIFEXITED(st) || WEXITSTATUS(st)) {
        logf_("lord-server refused the Android socket (%s); Android will have no display", disp);
        close(cp[1]);
        unlink(path);
        return -1;
    }
    *close_wr = cp[1];                  /* lord-server listens until we close this (the supervisor exits) */
    logf_("Wayland: %s (wp_security_context, engine lordos.android)", path);
    return 0;
}

/* Sound: a socket in run/pulse (root 0700; the socket 0666, reachable only through the container's bind mount at
 * /run/pulse/native) served by the filtering proxy (pulse.h), a child running as the person that relays to the
 * person's own pipewire-pulse. run/mic holds '1' while the microphone is allowed; the proxy keeps an fd to it
 * (opened here, as root) and re-reads it every second. Returns the proxy's pid, or -1 (Android then has no
 * sound). */
/* The person's pulse socket, opened as the person (O_PATH, last component not followed) and checked to be a socket
 * the person owns, handed back over a socketpair: root never resolves a path in the person's runtime directory, which
 * the person controls (a swapped symlink would otherwise have root bind any file). -1 on failure. */
static int open_socket_as_person(const DroidCfg *c, const char *path) {
    int fd = open(path, O_PATH | O_NOFOLLOW | O_CLOEXEC);
    struct stat st;
    if (fd >= 0 && (fstat(fd, &st) || !S_ISSOCK(st.st_mode) || st.st_uid != c->uid)) { close(fd); fd = -1; }
    return fd;
}
/* ~/Android as the person, swept of setuid, setgid and execute bits, "From LordOS" included (droid_shared_prepare;
 * fails closed) */
static int open_shared_as_person(const DroidCfg *c, const char *unused) {
    (void)unused;
    struct passwd *pw = getpwuid(c->uid);
    return pw ? droid_shared_prepare(pw->pw_dir, c->uid) : -1;
}
/* An fd opened by open_fn in a child that dropped to the person (groups, gid, uid), handed back over a socketpair. */
static int person_fd(const DroidCfg *c, int (*open_fn)(const DroidCfg *, const char *), const char *arg, int *code) {
    int sp[2];
    if (socketpair(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0, sp)) return -1;
    pid_t k = fork();
    if (k == 0) {
        close(sp[0]);
        if (setgroups(0, NULL) || setresgid(c->gid, c->gid, c->gid) || setresuid(c->uid, c->uid, c->uid)) _exit(1);
        int fd = open_fn(c, arg);
        if (fd < 0) _exit(fd == -2 ? 4 : 2);      /* 4: the sweep hit a limit (droid_shared_prepare) */
        char b = 's';
        union { struct cmsghdr h; char buf[CMSG_SPACE(sizeof(int))]; } u;
        struct iovec io = { &b, 1 };
        struct msghdr m = { .msg_iov = &io, .msg_iovlen = 1, .msg_control = u.buf, .msg_controllen = sizeof u.buf };
        struct cmsghdr *h = CMSG_FIRSTHDR(&m);
        h->cmsg_level = SOL_SOCKET;
        h->cmsg_type = SCM_RIGHTS;
        h->cmsg_len = CMSG_LEN(sizeof(int));
        memcpy(CMSG_DATA(h), &fd, sizeof fd);
        _exit(sendmsg(sp[1], &m, 0) == 1 ? 0 : 3);
    }
    close(sp[1]);
    int fd = -1, st = 0;
    if (k > 0) {
        char b;
        union { struct cmsghdr h; char buf[CMSG_SPACE(sizeof(int))]; } u;
        struct iovec io = { &b, 1 };
        struct msghdr m = { .msg_iov = &io, .msg_iovlen = 1, .msg_control = u.buf, .msg_controllen = sizeof u.buf };
        if (recvmsg(sp[0], &m, MSG_CMSG_CLOEXEC) == 1) {
            struct cmsghdr *h = CMSG_FIRSTHDR(&m);
            if (h && h->cmsg_level == SOL_SOCKET && h->cmsg_type == SCM_RIGHTS && h->cmsg_len == CMSG_LEN(sizeof(int)))
                memcpy(&fd, CMSG_DATA(h), sizeof fd);
        }
        waitpid(k, &st, 0);
    }
    close(sp[0]);
    if (fd >= 0 && (!WIFEXITED(st) || WEXITSTATUS(st))) { close(fd); fd = -1; }
    if (code) *code = k > 0 && WIFEXITED(st) ? WEXITSTATUS(st) : -1;
    return fd;
}
static int person_socket(const DroidCfg *c, const char *path) {
    int fd = person_fd(c, open_socket_as_person, path, NULL);
    if (fd < 0) logf_("sound: %s is not the person's own socket", path);
    return fd;
}

static pid_t start_pulse(const DroidCfg *c) {
    char path[300], server[200];
    snprintf(path, sizeof path, "%s/mic", c->run);
    int mf = open(path, O_RDWR | O_CREAT | O_TRUNC | O_CLOEXEC | O_NOFOLLOW, 0644);
    if (mf < 0 || write(mf, c->mic ? "1" : "0", 1) != 1) { logf_("%s: %s", path, strerror(errno)); if (mf >= 0) close(mf); return -1; }
    snprintf(path, sizeof path, "%s/pulse", c->run);
    if ((mkdir(path, 0700) && errno != EEXIST) || chmod(path, 0700)) { close(mf); return -1; }
    snprintf(path, sizeof path, "%s/pulse/native", c->run);
    snprintf(server, sizeof server, "%s/pulse/native", c->runtime);
    unlink(path);
    int l = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
    struct sockaddr_un a = { .sun_family = AF_UNIX };
    if (l < 0 || strlen(path) >= sizeof a.sun_path) { close(mf); return -1; }
    memcpy(a.sun_path, path, strlen(path) + 1);
    if (bind(l, (struct sockaddr *)&a, sizeof a) || listen(l, 16) || chmod(path, 0666)) {
        logf_("sound socket: %s", strerror(errno));
        close(l); close(mf);
        return -1;
    }
    pid_t p = fork();
    if (p == 0) {
        prctl(PR_SET_PDEATHSIG, SIGKILL);
        /* the supervisor's SIGTERM handler only sets stop_req: the proxy must die on SIGTERM (the supervisor's own at
         * the end, systemd's at stop), or the supervisor waits on it until systemd's SIGKILL and its cleanup
         * never runs */
        signal(SIGTERM, SIG_DFL);
        signal(SIGINT, SIG_DFL);
        int rd = open("/proc/self/fd", O_RDONLY | O_DIRECTORY | O_CLOEXEC);      /* nothing else of ours is kept */
        DIR *d = rd >= 0 ? fdopendir(rd) : NULL;
        struct dirent *e;
        while (d && (e = readdir(d))) {
            int fd = atoi(e->d_name);
            if (fd > 2 && fd != l && fd != mf && fd != rd) close(fd);
        }
        if (d) closedir(d);
        char mp[300];
        snprintf(mp, sizeof mp, "%s/mic", c->run);
        int mro = open(mp, O_RDONLY | O_CLOEXEC | O_NOFOLLOW);   /* read-only for the person's process */
        close(mf);
        if (mro < 0) _exit(1);
        /* The relay can connect(), so it must have nothing else to connect to: its own mount namespace whose root is a
         * tmpfs holding only the person's pulse socket (bound at /native), and its own network namespace (no abstract
         * sockets of the host). A parser bug can then reach pipewire-pulse and nothing else of the person's. */
        char jail[300];
        snprintf(jail, sizeof jail, "%s/sndroot", c->run);
        if ((mkdir(jail, 0700) && errno != EEXIST) || unshare(CLONE_NEWNS | CLONE_NEWNET) ||
            mount(NULL, "/", NULL, MS_REC | MS_PRIVATE, NULL) ||
            mount("tmpfs", jail, "tmpfs", MS_NOSUID | MS_NODEV | MS_NOEXEC, "mode=0755,size=16k"))
            _exit(4);
        char jn[320];
        snprintf(jn, sizeof jn, "%s/native", jail);
        int t = open(jn, O_CREAT | O_WRONLY | O_CLOEXEC, 0600);
        if (t < 0) _exit(4);
        close(t);
        int sock = person_socket(c, server);
        char sp[64];
        snprintf(sp, sizeof sp, "/proc/self/fd/%d", sock);
        if (sock < 0 || mount(sp, jn, NULL, MS_BIND, NULL) || chdir(jail) || chroot(".") || chdir("/")) _exit(4);
        close(sock);
        if (setgroups(0, NULL) || setresgid(c->gid, c->gid, c->gid) || setresuid(c->uid, c->uid, c->uid))
            _exit(1);
        prctl(PR_SET_DUMPABLE, 0);
        if (droid_pulse_seccomp()) _exit(2);
        _exit(droid_pulse_proxy(l, "/native", mro) ? 3 : 0);
    }
    close(l);
    close(mf);
    if (p < 0) return -1;
    logf_("sound: %s -> %s (filtering proxy, pid %d; microphone %s)", path, server, (int)p, c->mic ? "allowed" : "off");
    return p;
}

/* pasta runs as `base` (the owner of the container's user namespace, nothing else on the host) in its own
 * cgroup named like LordOS's other network components, so the firewall sees one row "lordos:android". It opens the
 * container's namespaces at /proc/<pid>/ns/{user,net}, the names Debian's AppArmor profile for pasta allows. Up to
 * 0.0.4 they were nsfs binds in run/ns, which that profile refuses: Android had no network wherever AppArmor was on.
 * A launcher of that age that was killed leaves its binds behind: they go before this start looks for leftovers. */
static void ns_unbind_old(const DroidCfg *c) {
    static const char *const old[] = { "user", "net" };
    char d[300], p[320];
    snprintf(d, sizeof d, "%s/ns", c->run);
    for (size_t i = 0; i < sizeof old / sizeof *old; i++) {
        snprintf(p, sizeof p, "%s/%s", d, old[i]);
        umount2(p, MNT_DETACH | UMOUNT_NOFOLLOW);
        unlink(p);
    }
    rmdir(d);
}
/* The kernel lets `base` open those two only once the container's first process is Android's init: until its execve it
 * is a copy of this root launcher, not dumpable. pasta tries once and gives up, so wait for it here, as `base`
 * itself. 0 when both open; -1 (errno) after ms milliseconds, or at once when the process is gone. */
static int ns_wait_openable(uid_t base, const char *userns, const char *netns, int ms) {
    int r = -1, e = 0;
    if (setresgid((gid_t)-1, base, (gid_t)-1) || setresuid((uid_t)-1, base, (uid_t)-1)) return -1;
    for (int waited = 0;; waited += 10) {
        int u = open(userns, O_RDONLY | O_CLOEXEC), n = u >= 0 ? open(netns, O_RDONLY | O_CLOEXEC) : -1;
        e = errno;
        if (u >= 0) close(u);
        if (n >= 0) { close(n); r = 0; break; }
        if ((e != EACCES && e != EPERM) || waited >= ms) break;
        struct timespec ts = { 0, 10000000 };
        nanosleep(&ts, NULL);
    }
    if (setresuid((uid_t)-1, 0, (uid_t)-1) || setresgid((gid_t)-1, 0, (gid_t)-1)) return -1;
    errno = e;
    return r;
}
/* Android 13's netd can't attach eth0 to its network without its BPF programs (networkAddInterface -> EINVAL),
 * so the per-network routing tables stay empty and every socket gets "network unreachable". Until BPF works in
 * the container, the supervisor adds one rule ahead of Android's (pref 9000, table 999) with an on-link default
 * route through pasta, which answers ARP for every address. Done from the host side with fixed arguments.
 * Returns 1 once eth0 has the route. */
static int net_fixup(pid_t pid) {
    pid_t k = fork();
    if (k == 0) {
        char p[64];
        snprintf(p, sizeof p, "/proc/%d/ns/net", (int)pid);
        int fd = open(p, O_RDONLY | O_CLOEXEC);
        if (fd < 0 || setns(fd, CLONE_NEWNET)) _exit(1);
        int nul = open("/dev/null", O_RDWR);
        if (nul >= 0) { dup2(nul, 1); dup2(nul, 2); }
        pid_t a = fork();
        if (a == 0) { execl("/usr/sbin/ip", "ip", "rule", "add", "pref", "9000", "lookup", "999", (char *)NULL); _exit(127); }
        waitpid(a, NULL, 0);            /* fails harmlessly when it is already there */
        execl("/usr/sbin/ip", "ip", "route", "replace", "default", "dev", "eth0", "table", "999", (char *)NULL);
        _exit(127);
    }
    int st = 0;
    waitpid(k, &st, 0);
    return WIFEXITED(st) && WEXITSTATUS(st) == 0;
}

static pid_t start_pasta(const DroidCfg *c, pid_t pid) {
    char u[64], n[64], ids[32];
    if (droid_pasta_ns(u, sizeof u, pid, "user") || droid_pasta_ns(n, sizeof n, pid, "net")) return -1;
    snprintf(ids, sizeof ids, "%u:%u", (unsigned)c->base, (unsigned)c->base);
    pid_t p = fork();
    if (p == 0) {
        signal(SIGTERM, SIG_DFL);                       /* on_term only sets a flag: a stop must end the wait below */
        signal(SIGINT, SIG_DFL);
        cgroup_put("lordos-net-android.scope", 0);
        int nul = open("/dev/null", O_RDONLY);
        if (nul >= 0) dup2(nul, 0);
        const char *argv[DROID_PASTA_ARGS];             /* out only, gateway never the host's loopback (plan.c) */
        if (droid_pasta_argv(argv, DROID_PASTA_ARGS, ids, u, n) < 0) _exit(127);
        if (ns_wait_openable(c->base, u, n, 30000)) {
            logf_("network: the container's namespaces can't be opened for pasta: %s", strerror(errno));
            _exit(126);
        }
        execv("/usr/bin/pasta", (char *const *)argv);
        _exit(127);
    }
    return p;
}

/* one of Android's processes, by its name (its cmdline's first word) among the container's, and by its uids: the
 * name alone is the process's own to write (droid_proc_role_ok). 1 or 0 */
static int is_named(const char *pid, ino_t pidns, const char *const *names, uid_t base, int role) {
    char p[300], cmd[64] = "", st_text[2048];
    struct stat st;
    snprintf(p, sizeof p, "/proc/%s/ns/pid", pid);
    if (stat(p, &st) || st.st_ino != pidns) return 0;
    snprintf(p, sizeof p, "/proc/%s/cmdline", pid);
    int fd = open(p, O_RDONLY | O_CLOEXEC);
    if (fd < 0) return 0;
    ssize_t r = read(fd, cmd, sizeof cmd - 1);
    close(fd);
    int named = 0;
    for (int i = 0; r > 0 && names[i]; i++) if (!strcmp(cmd, names[i])) named = 1;
    if (!named) return 0;
    snprintf(p, sizeof p, "/proc/%s/status", pid);
    fd = open(p, O_RDONLY | O_CLOEXEC);
    if (fd < 0) return 0;
    r = read(fd, st_text, sizeof st_text);
    close(fd);
    return r > 0 && droid_proc_role_ok(st_text, (size_t)r, base, role);
}
/* the first such process that is not skip (the launcher from before a drop, while it may still be dying): its host
 * pid, or 0 */
static int find_proc(ino_t pidns, const char *const *names, uid_t base, int role, int skip) {
    DIR *d = opendir("/proc");
    struct dirent *e;
    int found = 0;
    while (d && !found && (e = readdir(d))) {
        if (e->d_name[0] < '1' || e->d_name[0] > '9') continue;
        int pid = atoi(e->d_name);
        if (pid == skip) continue;
        if (is_named(e->d_name, pidns, names, base, role)) found = pid;
    }
    if (d) closedir(d);
    return found;
}
/* Android's launcher process (Trebuchet is com.android.launcher3; lordos-android's HOME is org.lordos.home) */
static const char *const launcher_names[] = { "com.android.launcher3", "org.lordos.home", NULL };
static const char *const ss_names[] = { "system_server", NULL };
/* that pid is still Android's system_server (checked by name, namespace and uid: a reused pid is not) */
static int ss_alive(int pid, ino_t pidns, uid_t base) {
    char b[16];
    snprintf(b, sizeof b, "%d", pid);
    return pid > 0 && is_named(b, pidns, ss_names, base, DROID_ROLE_SYSTEM_SERVER);
}

/* The bind that was up is still there: Android's /data/media/0/LordOS, walked from the container's root one component
 * at a time (O_PATH | O_NOFOLLOW: nothing of Android's is followed or read), is another mount than its parent. A reset
 * of vold (Android restarting its system services after a composer crash) unmounts its own recursive copy of
 * /data/media, and the unmount propagates to ours (the two are peers since Android's init made its tree shared).
 * 1 lost (run/shared rewritten "off lost", so the state file and LordOS say so), 0 there or never up, -1 can't tell. */
static int shared_probe(const DroidCfg *c, pid_t pid) {
    char p[300], sv[32] = "";
    snprintf(p, sizeof p, "%s/shared", c->run);
    int sfd = open(p, O_RDONLY | O_NOFOLLOW | O_CLOEXEC);
    ssize_t sn = sfd >= 0 ? read(sfd, sv, sizeof sv - 1) : -1;
    if (sfd >= 0) close(sfd);
    sv[sn > 0 ? sn : 0] = 0;
    sv[strcspn(sv, "\n")] = 0;
    if (!droid_shared_lost(sv, 0, 0, 0)) return 0;                 /* not up: nothing to lose */
    snprintf(p, sizeof p, "/proc/%d/root", (int)pid);
    int d = open(p, O_PATH | O_DIRECTORY | O_CLOEXEC);
    static const char *const steps[] = { "data", "media", "0" };
    for (size_t i = 0; d >= 0 && i < sizeof steps / sizeof *steps; i++) {
        int n = openat(d, steps[i], O_PATH | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
        close(d);
        d = n;
    }
    if (d < 0) return -1;
    struct statx px, dx;
    memset(&px, 0, sizeof px);
    memset(&dx, 0, sizeof dx);
    int pk = statx(d, "", AT_EMPTY_PATH, STATX_MNT_ID, &px) == 0 && (px.stx_mask & STATX_MNT_ID);
    int f = openat(d, "LordOS", O_PATH | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
    int e = errno;
    close(d);
    if (!pk || (f < 0 && e != ENOENT && e != ENOTDIR && e != ELOOP)) { if (f >= 0) close(f); return -1; }
    int dk = f >= 0 && statx(f, "", AT_EMPTY_PATH, STATX_MNT_ID, &dx) == 0 && (dx.stx_mask & STATX_MNT_ID);
    if (f >= 0) close(f);
    if (f >= 0 && !dk) return -1;
    if (!droid_shared_lost(sv, f >= 0, px.stx_mnt_id, dx.stx_mnt_id)) return 0;
    snprintf(p, sizeof p, "%s/shared", c->run);
    write_shared(open(p, O_WRONLY | O_TRUNC | O_NOFOLLOW | O_CLOEXEC), "lost");
    return 1;
}

static void write_state(const DroidCfg *c, pid_t pid, double t0, double launcher) {
    char p[300], tmp[310];
    snprintf(p, sizeof p, "%s/state", c->run);
    snprintf(tmp, sizeof tmp, "%s.tmp", p);
    FILE *f = fopen(tmp, "we");
    if (!f) return;
    char sp[300], sv[32] = "";
    snprintf(sp, sizeof sp, "%s/shared", c->run);
    int sfd = open(sp, O_RDONLY | O_NOFOLLOW | O_CLOEXEC);
    ssize_t sn = sfd >= 0 ? read(sfd, sv, sizeof sv - 1) : -1;
    if (sfd >= 0) close(sfd);
    sv[sn > 0 ? sn : 0] = 0;
    sv[strcspn(sv, "\n")] = 0;
    fprintf(f, "pid=%d\nstarted=%.3f\nlauncher_s=%.2f\ncgroup=%s/android\nrender=%s\nshared=%s\n", (int)pid, t0, launcher,
            cg_svc, droid_render_name_ok(c->render) ? c->render : "", droid_shared_state_ok(sv) ? sv : "off refused");
    /* `app install|remove` (appinst.c) rewrite this file too, under the same lock: keep their busy= line; and whole or
     * not at all: readers (LordOS's lord.android.state) never see a half-written file */
    int lk = droid_state_lock(c->run);
    if (droid_busy_marker(c->run)) fputs("busy=install\n", f);
    char lf[DROID_APP_PKG_MAX + 16];
    if (droid_launchfail_marker(c->run, lf, sizeof lf)) fprintf(f, "launch_failed=%s\n", lf);
    int ok = !fflush(f) && !fsync(fileno(f));
    if (fclose(f) || !ok || rename(tmp, p)) unlink(tmp);
    if (lk >= 0) close(lk);
}

int droid_run(DroidCfg *c) {
    pid_t C = -1, pasta = -1, snd = -1;
    int input_hold[DROID_INPUT_FIFOS] = { -1, -1, -1, -1 };
    int go[2] = { -1, -1 }, ready[2] = { -1, -1 }, close_wr = -1, kmsg = -1, userns = -1, mntns = -1;
    char p[400], map[64];
    signal(SIGPIPE, SIG_IGN);
    struct sigaction sa = { .sa_handler = on_term };
    sigaction(SIGTERM, &sa, NULL);
    sigaction(SIGINT, &sa, NULL);
    /* The cgroups first, before any child (the render node check, the Wayland helper, the sound proxy and theirs):
     * every one is born in supervisor/, so the service's own cgroup is empty when its controllers are enabled */
    if (cgroup_setup(c->base)) FAIL("cgroup setup failed (run through `lord-droid start`)");

    if (mkdir(DROID_RUNDIR, 0755) && errno != EEXIST) FAIL("%s: %s", DROID_RUNDIR, strerror(errno));
    if ((mkdir(c->run, 0711) && errno != EEXIST) || chmod(c->run, 0711)) FAIL("%s: %s", c->run, strerror(errno));
    if (mkdir(c->root, 0755) && errno != EEXIST) FAIL("%s: %s", c->root, strerror(errno));
    snprintf(p, sizeof p, "%s/%u", DROID_VARDIR, (unsigned)c->uid);
    if ((mkdir(DROID_VARDIR, 0755) && errno != EEXIST) || (mkdir(p, 0700) && errno != EEXIST))
        FAIL("%s: %s", p, strerror(errno));
    if (mkdir(c->data, 0771) && errno != EEXIST) FAIL("%s: %s", c->data, strerror(errno));
    if (chown(c->data, c->base + DROID_HOST_AID, c->base + DROID_HOST_AID) || chmod(c->data, 0771))
        FAIL("%s: %s", c->data, strerror(errno));
    if (c->render[0] && render_setup(c)) FAIL("no GPU for Android");
    ns_unbind_old(c);
    if (droid_leftover_mounts(c, 1) > 0) logf_("mounts from an earlier start are still on the host (a reboot clears them)");
    char props[2048];
    snprintf(p, sizeof p, "%s/waydroid.prop", c->run);
    int pf = open(p, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0644);
    if (pf < 0 || droid_props(props, sizeof props, c) < 0 || write(pf, props, strlen(props)) != (ssize_t)strlen(props))
        FAIL("%s: %s", p, strerror(errno));
    close(pf);

    start_wayland(c, &close_wr);
    snd = start_pulse(c);
    if (pipe2(go, O_CLOEXEC) || pipe2(ready, O_CLOEXEC)) FAIL("pipe");

    double t0 = now_s();
    /* The user namespace is created with effective uid `base`, so its owner is the container's own range: pasta,
     * running as `base` on the host, may then join it without any host privilege. */
    if (setresuid((uid_t)-1, c->base, (uid_t)-1)) FAIL("seteuid: %s", strerror(errno));
    C = (pid_t)syscall(SYS_clone, CLONE_NEWUSER | CLONE_NEWNS | CLONE_NEWPID | CLONE_NEWIPC | CLONE_NEWUTS |
                       CLONE_NEWNET | SIGCHLD, NULL, NULL, NULL, NULL);
    int clone_err = errno;
    if (C != 0 && setresuid((uid_t)-1, 0, (uid_t)-1)) FAIL("seteuid back: %s", strerror(errno));
    if (C < 0) FAIL("clone: %s", strerror(clone_err));
    if (C == 0) {
        close(go[1]); close(ready[0]);
        go_rd = go[0]; ready_wr = ready[1];
        child(c);
    }
    close(go[0]); close(ready[1]);
    if (droid_idmap_line(map, sizeof map, c->base) < 0) FAIL("idmap");
    snprintf(p, sizeof p, "/proc/%d/uid_map", (int)C);
    if (write_file(p, map)) FAIL("uid_map: %s", strerror(errno));
    snprintf(p, sizeof p, "/proc/%d/gid_map", (int)C);
    if (write_file(p, map)) FAIL("gid_map: %s", strerror(errno));
    if (cgroup_put("android", C)) FAIL("cgroup move: %s", strerror(errno));
    if (write(go[1], "g", 1) != 1) FAIL("go");
    char b;
    if (read(ready[0], &b, 1) != 1) FAIL("container did not get ready");

    snprintf(p, sizeof p, "/proc/%d/ns/user", (int)C);
    userns = open(p, O_RDONLY | O_CLOEXEC);
    snprintf(p, sizeof p, "/proc/%d/ns/mnt", (int)C);
    mntns = open(p, O_RDONLY | O_CLOEXEC);
    if (userns < 0 || mntns < 0) FAIL("namespaces: %s", strerror(errno));
    snprintf(p, sizeof p, "%s/shared", c->run);
    unlink(p);
    pid_t H = fork();
    if (H == 0) _exit(build_mounts(c, userns, mntns) ? 1 : 0);
    int st = 0;
    waitpid(H, &st, 0);
    if (!WIFEXITED(st) || WEXITSTATUS(st)) FAIL("mounts failed");
    if (mounts_private(C)) FAIL("the container's mounts are not all private; not starting Android");
    close(userns); close(mntns);
    userns = mntns = -1;

    for (int i = 0; i < DROID_INPUT_FIFOS; i++) {
        snprintf(p, sizeof p, "/proc/%d/root%s/dev/input/%s", (int)C, c->root, droid_input_fifo[i]);
        input_hold[i] = open(p, O_RDWR | O_NONBLOCK | O_CLOEXEC | O_NOFOLLOW);
        if (input_hold[i] < 0) FAIL("%s: %s", p, strerror(errno));
    }
    snprintf(p, sizeof p, "/proc/%d/root%s/dev/kmsg", (int)C, c->root);
    kmsg = open(p, O_RDONLY | O_NONBLOCK | O_CLOEXEC);
    if (kmsg < 0) logf_("kmsg fifo: %s", strerror(errno));
    if (c->net) pasta = start_pasta(c, C);
    if (c->net && c->native_route) logf_("network: native routing, no supervisor route fixup (--native-route)");
    if (write(go[1], "g", 1) != 1) FAIL("go");
    double t_setup = now_s() - t0;
    logf_("container pid %d (host), base uid %u, setup %.2f s", (int)C, (unsigned)c->base, t_setup);

    struct stat nst;
    snprintf(p, sizeof p, "/proc/%d/ns/pid", (int)C);
    ino_t pidns = stat(p, &nst) == 0 ? nst.st_ino : 0;
    double launcher = -1, next_scan = 0, term_at = 0, next_net = 0, next_recv = 0, dropped_at = 0, next_shared = 0;
    int ss_pid = 0, launcher_pid = 0, stale_lp = 0, dropped = 0;      /* host pids: system_server, the launcher, the one before a drop */
    pid_t recv = -1;
    int net_ok = -1;
    write_state(c, C, t0, launcher);
    /* the person's control socket (ctl.c): list, icon, launch, info, share, share-targets, settings, resize */
    int ctl = droid_ctl_listen(c), ctl_n = 0;
    pid_t ctl_w[CTL_WORKERS];
    for (int i = 0; i < CTL_WORKERS; i++) ctl_w[i] = -1;
    if (ctl < 0) logf_("control socket: %s (apps can't be opened from LordOS)", strerror(errno));
    char lb[4096];
    size_t ll = 0;
    for (;;) {
        struct pollfd pfs[2] = { { kmsg, POLLIN, 0 }, { ctl, POLLIN, 0 } };
        int n = poll(pfs, 2, 250);
        struct pollfd pf2 = pfs[0];
        if (n > 0 && ctl >= 0 && (pfs[1].revents & POLLIN)) {
            pid_t wk = droid_ctl_accept(c, ctl, &ctl_n);
            for (int i = 0; wk > 0 && i < CTL_WORKERS; i++) if (ctl_w[i] < 0) { ctl_w[i] = wk; break; }
        }
        if (n > 0 && (pf2.revents & POLLIN)) {
            ssize_t r = read(kmsg, lb + ll, sizeof lb - 1 - ll);
            if (r > 0) {
                ll += (size_t)r;
                lb[ll] = 0;
                char *s = lb, *nl;
                while ((nl = memchr(s, '\n', ll - (size_t)(s - lb)))) {
                    *nl = 0;
                    for (char *q = s; *q; q++) if ((unsigned char)*q < 0x20 && *q != '\t') *q = '?';
                    fprintf(stderr, "[android] %s\n", s);
                    s = nl + 1;
                }
                ll -= (size_t)(s - lb);
                memmove(lb, s, ll);
                if (ll == sizeof lb - 1) ll = 0;
            }
        }
        if (n > 0 && (pf2.revents & POLLHUP)) {     /* no writer right now: reopen-free wait */
            struct timespec ts = { 0, 200000000 };
            nanosleep(&ts, NULL);
        }
        int ws;
        pid_t w = waitpid(-1, &ws, WNOHANG);
        if (w == C) {
            logf_("Android stopped (%s %d)", WIFEXITED(ws) ? "exit" : "signal", WIFEXITED(ws) ? WEXITSTATUS(ws) : WTERMSIG(ws));
            C = -1;
            break;
        }
        for (int i = 0; w > 0 && i < CTL_WORKERS; i++) if (ctl_w[i] == w) { ctl_w[i] = -1; ctl_n--; }
        /* every finished worker now, not one child a pass: a stale count would answer "busy" */
        for (int i = 0; i < CTL_WORKERS; i++)
            if (ctl_w[i] > 0 && waitpid(ctl_w[i], NULL, WNOHANG) == ctl_w[i]) { ctl_w[i] = -1; ctl_n--; }
        if (w == pasta && pasta > 0) { 
            logf_("pasta exited (%d)%s", WIFEXITED(ws) ? WEXITSTATUS(ws) : -WTERMSIG(ws),
                  stop_req ? "" : ": Android has no network until its next start");
            pasta = -1;
        }
        if (w == recv && recv > 0) {
            recv = -1;
            if (WIFEXITED(ws) && WEXITSTATUS(ws) == 4 && !stop_req) {
                /* the sweep of ~/Android/Received hit a limit: nothing Android leaves there may stay unchecked */
                logf_("~/Android: the sweep hit a limit while Android runs; stopping Android");
                stop_req = 1;
            }
            if (WIFEXITED(ws) && WEXITSTATUS(ws) == 3) next_recv = now_s() + 60;   /* Received unusable: back off */
        }
        if (w == snd && snd > 0) { logf_("sound proxy exited (%d)", WIFEXITED(ws) ? WEXITSTATUS(ws) : -WTERMSIG(ws)); snd = -1; }
        double t = now_s();
        /* launcher_s follows Android's readiness both ways (droid_ready_next): set once system_server and the
         * launcher run, back to -1 while Android restarts its system services (a composer crash takes surfaceflinger,
         * zygote and system_server down, ws237) and set again once they are back, so LordOS's `ready` and
         * lord-droid-wm's wait see the restart. One stat and two reads a second while ready; a /proc scan every 0.5 s
         * while not. */
        if (t >= next_scan && pidns) {
            if (launcher < 0) {
                next_scan = t + 0.5;
                stale_lp = droid_stale_next(stale_lp, dropped_at, t);
                int ss = find_proc(pidns, ss_names, c->base, DROID_ROLE_SYSTEM_SERVER, 0);
                int lp = ss ? find_proc(pidns, launcher_names, c->base, DROID_ROLE_LAUNCHER, stale_lp) : 0;
                if (droid_ready_next(0, ss > 0, lp, stale_lp)) {
                    launcher = t - t0;
                    ss_pid = ss;
                    launcher_pid = lp;
                    if (!dropped) {
                        logf_("launcher (host pid %d) up %.2f s after start; container memory %ld MiB",
                              lp, launcher, cgroup_read("android", "memory.current") / 1048576);
                        /* start --locale: Android's locale list too, when it has none yet (droid_locales_unset); in
                         * a child, a few tries while the settings service comes up; reaped by the waitpid above */
                        if (c->locale[0] && droid_fork_stoppable() == 0) {
                            int rc = 1;
                            for (int k = 0; k < 10 && (rc = droid_locale_apply(C, c->locale, 1)); k++) sleep(3);
                            if (rc) logf_("could not write Android's locale list (%s)", c->locale);
                            _exit(rc);
                        }
                    } else
                        logf_("Android's system services and launcher (host pid %d) are back; ready again", lp);
                    write_state(c, C, t0, launcher);
                    stale_lp = 0;
                    next_shared = 0;
                }
            } else {
                next_scan = t + 1;
                if (!droid_ready_next(1, ss_alive(ss_pid, pidns, c->base), 0, 0)) {
                    logf_("system_server (host pid %d) is gone: Android is restarting its system services; not ready "
                          "until they and the launcher are back", ss_pid);
                    launcher = -1;
                    stale_lp = launcher_pid;
                    dropped_at = t;
                    dropped = 1;
                    ss_pid = 0;
                    write_state(c, C, t0, launcher);
                }
            }
        }
        /* ~/Android's bind, looked at every 3 s while Android is ready and at once when its system services are back
         * (next_shared is reset then): gone means "off lost" in the state file, so LordOS tells the person instead
         * of showing a folder that no longer reaches Android (QA 2026-12-13, B3) */
        /* paused: nothing asks the frozen Android anything (the bind, its route, its outbox) until LordOS thaws it */
        int paused = android_paused();
        if (launcher >= 0 && !stop_req && !paused && t >= next_shared) {
            next_shared = t + 3;
            if (shared_probe(c, C) == 1) {
                logf_("~/Android: the bind is gone (Android restarted its system services and unmounted it); not "
                      "shared until the next start (shared=off lost)");
                write_state(c, C, t0, launcher);
            }
        }
        if (c->net && !c->native_route && !paused && t >= next_net) {                /* Android re-provisions eth0: keep the route */
            next_net = t + 10;
            int ok = net_fixup(C);
            if (ok != net_ok) logf_(ok ? "network: default route for Android set (table 999)" : "network: eth0 not ready");
            net_ok = ok;
        }
        /* "Share → LordOS": a worker moves LordOSShareTarget's outbox into ~/Android/Received (received.c); one at a
         * time, so a large copy never holds this loop */
        if (recv < 0 && launcher >= 0 && !stop_req && !paused && t >= next_recv) {
            next_recv = t + 2;
            recv = fork();
            if (recv == 0) {
                if (ctl >= 0) close(ctl);                  /* the person's socket stays the supervisor's alone */
                signal(SIGTERM, SIG_DFL);                  /* on_term only sets a flag: the worker must stop on it */
                signal(SIGINT, SIG_DFL);
                int r = droid_received_run(c);
                _exit(r == -3 ? 4 : r == -2 ? 3 : r < 0 ? 1 : 0);
            }
        }
        if (stop_req && !term_at) {
            if (paused) { logf_("Android is paused: thawing it to stop it"); android_thaw(); }
            logf_("stopping Android (SIGTERM to init)");
            kill(C, SIGTERM);
            term_at = t;
        } else if (term_at && paused) android_thaw();      /* a pause that came after the SIGTERM never holds the stop */
        if (term_at && t - term_at > 15) { kill(C, SIGKILL); term_at = t + 1e9; }
    }
    if (pasta > 0) { kill(pasta, SIGTERM); waitpid(pasta, NULL, 0); }
    if (snd > 0) { kill(snd, SIGTERM); waitpid(snd, NULL, 0); }
    if (recv > 0) { kill(recv, SIGTERM); waitpid(recv, NULL, 0); }
    if (ctl >= 0) {
        close(ctl);
        snprintf(p, sizeof p, "%s/%s", c->run, CTL_SOCK_NAME);
        unlink(p);
    }
    for (int i = 0; i < CTL_WORKERS; i++) if (ctl_w[i] > 0) { kill(ctl_w[i], SIGKILL); waitpid(ctl_w[i], NULL, 0); }
    {   /* what Android left in ~/Android loses setuid, setgid and execute bits (as the person); Android has stopped */
        int sf = person_fd(c, open_shared_as_person, NULL, NULL);
        if (sf >= 0) close(sf);
        else logf_("~/Android: the sweep after Android stopped failed or hit a limit; check the folder");
    }
    snprintf(p, sizeof p, "%s/pulse/native", c->run);
    unlink(p);
    logf_("peak memory %ld MiB", cgroup_read("android", "memory.peak") / 1048576);
    snprintf(p, sizeof p, "%s/state", c->run);
    unlink(p);
    snprintf(p, sizeof p, "%s/shared", c->run);
    unlink(p);
    snprintf(p, sizeof p, "%s/%s", c->run, DROID_APP_BUSY_FILE);
    unlink(p);
    snprintf(p, sizeof p, "%s/wl/wayland-0", c->run);
    unlink(p);
    if (close_wr >= 0) close(close_wr);
    for (int i = 0; i < DROID_INPUT_FIFOS; i++) if (input_hold[i] >= 0) close(input_hold[i]);
    if (droid_leftover_mounts(c, 1)) { logf_("Android stopped but left mounts on the host"); return 1; }
    return 0;
fail:
    if (C > 0) { kill(C, SIGKILL); waitpid(C, NULL, 0); }
    if (snd > 0) { kill(snd, SIGKILL); waitpid(snd, NULL, 0); }
    if (pasta > 0) { kill(pasta, SIGKILL); waitpid(pasta, NULL, 0); }
    if (close_wr >= 0) close(close_wr);
    for (int i = 0; i < DROID_INPUT_FIFOS; i++) if (input_hold[i] >= 0) close(input_hold[i]);
    return 1;
}
