/* devices.c — lending a device to Android, one at a time, by the person's decision (stage A3 prototype).
 *
 * Camera: Android never gets a real camera. LordOS owns a v4l2loopback device whose card is "LordOS Android <uid>"
 * (one per person; a computer with one person may use the plain "LordOS Android"); only LordOS writes into it (in
 * the product: lord-media, from the real camera lord-server opened after the person allowed "Android" to use the
 * camera; on the test VM: a test pattern). Lending the camera = a new device node for that loopback appears in the
 * container's private /dev as /dev/video0, owned by Android's cameraserver (uid 1047) and group camera (1006), mode
 * 0660; Waydroid's external camera HAL (android.hardware.camera.provider@2.7-external) sees it by inotify.
 * Returning it = every node of that device in the container's /dev is unlinked (the HAL drops the camera and
 * cameraserver evicts the app using it), and the cgroup device filter goes back to the container's baseline, so no
 * new open of the device can succeed; LordOS stops writing frames.
 *
 * The container's root can write its /dev (it owns that tmpfs), so it could swap a name between two of our calls.
 * Nothing here acts on a container path by name after creating it: the work runs in a child that has entered the
 * container's mount namespace (so every path, and every symlink in one, resolves inside the container), the node
 * is made with its final mode in one mknodat (umask 0), and from then on it is handled only through an O_PATH fd
 * whose inode was checked (a character device with exactly the loopback's rdev): ownership with
 * fchownat(fd, "", AT_EMPTY_PATH), the final name with linkat(fd, "", AT_EMPTY_PATH). Revocation removes by name
 * only entries that are, at that moment, character devices with that rdev; removing anything else the container
 * put in its own /dev would be harmless anyway.
 *
 * The host's own /dev/video* nodes, real or loopback, are never bound into the container, and no host node's
 * permissions change. */
#include "droid.h"
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <linux/magic.h>
#include <linux/videodev2.h>
#include <pwd.h>
#include <sched.h>
#include <sys/file.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/stat.h>
#include <sys/statfs.h>
#include <sys/sysmacros.h>
#include <sys/wait.h>
#include <unistd.h>

/* Finds this person's loopback among /dev/video0..63: a character device of major 81 whose driver is v4l2loopback
 * and whose card is droid_cam_caps_ok's. Never another camera. 0 and its rdev and path, or -1. */
/* 2 = this person's device, 1 = the shared one, -1 = none */
int droid_cam_find(uid_t uid, dev_t *rdev, char *path, size_t n) {
    int found = -1;
    for (int i = 0; i < 64; i++) {
        char p[32];
        snprintf(p, sizeof p, "/dev/video%d", i);
        int fd = open(p, O_RDONLY | O_NONBLOCK | O_CLOEXEC | O_NOFOLLOW);
        if (fd < 0) continue;
        struct stat st;
        struct v4l2_capability cap;
        memset(&cap, 0, sizeof cap);
        int ok = !fstat(fd, &st) && S_ISCHR(st.st_mode) && major(st.st_rdev) == 81 &&
                 !ioctl(fd, VIDIOC_QUERYCAP, &cap);
        close(fd);
        if (!ok) continue;
        char drv[sizeof cap.driver + 1], card[sizeof cap.card + 1];
        memcpy(drv, cap.driver, sizeof cap.driver); drv[sizeof cap.driver] = 0;
        memcpy(card, cap.card, sizeof cap.card); card[sizeof cap.card] = 0;
        int m = droid_cam_caps_ok(drv, card, uid);
        if (m == 2 || (m == 1 && found < 0)) {      /* the person's own device wins over the shared one */
            *rdev = st.st_rdev;
            snprintf(path, n, "%s", p);
            found = m;
            if (m == 2) break;
        }
    }
    return found;
}

/* ---- in a child, inside the container's mount namespace ---- */

/* The container's /dev must be the tmpfs lord-droid made: owned by Android's root, not a link. */
static int open_dev(uid_t base) {
    int d = open("/dev", O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
    if (d < 0) return -1;
    struct statfs sf;
    struct stat st;
    if (fstatfs(d, &sf) || sf.f_type != TMPFS_MAGIC || fstat(d, &st) || st.st_uid != base) {
        close(d);
        errno = EPERM;
        return -1;
    }
    return d;
}

/* Unlinks every character device with rdev in the tree under dir that lives on the same file system (the
 * container could have hard-linked the node elsewhere in its /dev; it can't link it out of that tmpfs). Depth
 * and entry counts are capped. Returns how many remain (0 = clean). */
static int sweep(int dir, dev_t fsdev, dev_t rdev, int depth) {
    if (depth > 4) return 1;                    /* too deep to look: not known clean */
    int left = 0, dup = fcntl(dir, F_DUPFD_CLOEXEC, 0);
    DIR *dp = dup >= 0 ? fdopendir(dup) : NULL;
    if (!dp) { if (dup >= 0) close(dup); return 1; }
    struct dirent *e;
    int seen = 0;
    while ((e = readdir(dp))) {
        if (++seen > 4096) { left++; break; }   /* too many entries: not known clean */
        if (!strcmp(e->d_name, ".") || !strcmp(e->d_name, "..")) continue;
        struct stat st;
        if (fstatat(dir, e->d_name, &st, AT_SYMLINK_NOFOLLOW) || st.st_dev != fsdev) continue;
        if (S_ISCHR(st.st_mode) && st.st_rdev == rdev) {
            if (unlinkat(dir, e->d_name, 0) && errno != ENOENT) left++;
        } else if (S_ISDIR(st.st_mode)) {
            int sub = openat(dir, e->d_name, O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
            if (sub < 0) { left++; continue; }  /* swapped under us: not known clean */
            struct stat ss;
            if (!fstat(sub, &ss) && ss.st_dev == fsdev) left += sweep(sub, fsdev, rdev, depth + 1);
            close(sub);
        }
    }
    closedir(dp);
    return left;
}

/* Does the container's /dev hold a node of rdev? (another person's container: lending is refused then) */
static int holds(int dir, dev_t fsdev, dev_t rdev, int depth) {
    if (depth > 4) return 1;                    /* caps: fail closed */
    int dup = fcntl(dir, F_DUPFD_CLOEXEC, 0), hit = 0;
    DIR *dp = dup >= 0 ? fdopendir(dup) : NULL;
    if (!dp) { if (dup >= 0) close(dup); return 1; }    /* unreadable: assume it does */
    struct dirent *e;
    int seen = 0;
    while (!hit && (e = readdir(dp))) {
        if (++seen > 4096) { hit = 1; break; }
        if (!strcmp(e->d_name, ".") || !strcmp(e->d_name, "..")) continue;
        struct stat st;
        if (fstatat(dir, e->d_name, &st, AT_SYMLINK_NOFOLLOW) || st.st_dev != fsdev) continue;
        if (S_ISCHR(st.st_mode) && st.st_rdev == rdev) hit = 1;
        else if (S_ISDIR(st.st_mode)) {
            int sub = openat(dir, e->d_name, O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
            if (sub < 0) { hit = 1; break; }
            hit = holds(sub, fsdev, rdev, depth + 1);
            close(sub);
        }
    }
    closedir(dp);
    return hit;
}

enum { OP_LEND, OP_RETURN, OP_HOLDS };

/* fork, setns into pid's mount namespace (paths and symlinks now resolve inside the container), do op. Exit code:
 * 0 ok / not held, 1 failed / held, 2 can't enter. */
static int in_container(pid_t pid, uid_t base, int op, dev_t rdev) {
    char p[64];
    snprintf(p, sizeof p, "/proc/%d/ns/mnt", (int)pid);
    int ns = open(p, O_RDONLY | O_CLOEXEC);
    if (ns < 0) return 2;
    pid_t k = fork();
    if (k == 0) {
        if (setns(ns, CLONE_NEWNS) || chdir("/")) _exit(2);
        int d = open_dev(base);
        if (d < 0) _exit(2);
        struct stat ds;
        if (fstat(d, &ds)) _exit(2);
        if (op == OP_HOLDS) _exit(holds(d, ds.st_dev, rdev, 0) ? 1 : 0);
        if (op == OP_RETURN) _exit(sweep(d, ds.st_dev, rdev, 0) ? 1 : 0);
        /* lend: whatever sits on our names goes first (a stale node, or something the container put there) */
        unlinkat(d, DROID_CAM_TMP, 0);
        unlinkat(d, DROID_CAM_NODE, 0);
        umask(0);
        if (mknodat(d, DROID_CAM_TMP, S_IFCHR | 0660, rdev)) _exit(1);
        int fd = openat(d, DROID_CAM_TMP, O_PATH | O_NOFOLLOW | O_CLOEXEC);
        struct stat st;
        int ok = fd >= 0 && !fstat(fd, &st) && S_ISCHR(st.st_mode) && st.st_rdev == rdev && st.st_dev == ds.st_dev &&
                 (st.st_mode & 07777) == 0660 && st.st_nlink == 1;
        /* the inode is ours from here: ownership and the final name through the fd, never through a path */
        ok = ok && !fchownat(fd, "", base + DROID_AID_CAMERASERVER, base + DROID_AID_CAMERA, AT_EMPTY_PATH);
        ok = ok && !linkat(fd, "", d, DROID_CAM_NODE, AT_EMPTY_PATH);   /* the IN_CREATE the HAL acts on */
        unlinkat(d, DROID_CAM_TMP, 0);
        if (!ok) sweep(d, ds.st_dev, rdev, 0);
        _exit(ok ? 0 : 1);
    }
    close(ns);
    int st = 0;
    if (k < 0 || waitpid(k, &st, 0) < 0 || !WIFEXITED(st)) return 2;
    return WEXITSTATUS(st);
}

/* the cgroup device filter: the baseline, plus the camera when lent. "DeviceAllow=" first empties the list. */
static int set_filter(const DroidCfg *c, const char *cam) {
    char unit[64], camallow[64], gpuallow[64];
    snprintf(unit, sizeof unit, "lordos-android-%u.service", (unsigned)c->uid);
    const char *av[32];
    int k = 0;
    av[k++] = "/usr/bin/systemctl"; av[k++] = "set-property"; av[k++] = "--runtime"; av[k++] = unit;
    av[k++] = "DeviceAllow=";
    for (const char *const *b = droid_device_allow(); *b && k < 26; b++) av[k++] = *b;
    if (droid_render_name_ok(c->render)) {     /* keep the one render node the container was started with */
        snprintf(gpuallow, sizeof gpuallow, "DeviceAllow=/dev/dri/%s rwm", c->render);
        av[k++] = gpuallow;
    }
    if (cam) { snprintf(camallow, sizeof camallow, "DeviceAllow=%s rw", cam); av[k++] = camallow; }
    av[k] = NULL;
    pid_t p = fork();
    if (p == 0) { execv(av[0], (char *const *)av); _exit(127); }
    int st = 0;
    return p > 0 && waitpid(p, &st, 0) > 0 && WIFEXITED(st) && !WEXITSTATUS(st) ? 0 : -1;
}

/* ---- who holds the loopback: a root-owned lease, not what any container's /dev says ----
 *
 * DROID_RUNDIR (root 0755, never inside a container) holds camera.lock (every lend and return runs under an exclusive
 * flock of it, so check, filter and node can't interleave with another lend) and one lease per loopback,
 * camera-<major>-<minor>.lease, naming the uid it is lent to. A lease is released only after a return that reset
 * the filter and left no node. A lease of a person whose Android is no longer running is stale (its /dev tmpfs died
 * with it) and may be taken; everything else that is unclear counts as held. */
static int lock_fd = -1;
static int cam_lock(void) {
    char p[160];
    if (mkdir(DROID_RUNDIR, 0755) && errno != EEXIST) return -1;
    struct stat st;
    if (lstat(DROID_RUNDIR, &st) || !S_ISDIR(st.st_mode) || st.st_uid != 0 || (st.st_mode & 022)) return -1;
    snprintf(p, sizeof p, "%s/camera.lock", DROID_RUNDIR);
    lock_fd = open(p, O_RDWR | O_CREAT | O_NOFOLLOW | O_CLOEXEC, 0600);
    if (lock_fd < 0) return -1;
    if (flock(lock_fd, LOCK_EX)) { close(lock_fd); lock_fd = -1; return -1; }
    return 0;
}
static void cam_unlock(void) {
    if (lock_fd >= 0) { flock(lock_fd, LOCK_UN); close(lock_fd); lock_fd = -1; }
}
static void lease_path(char *p, size_t n, dev_t rdev) {
    char name[64];
    droid_lease_name(name, sizeof name, rdev);
    snprintf(p, n, "%s/%s", DROID_RUNDIR, name);
}
/* the lease's holder: a uid, 0 = none, -1 = unreadable (held) */
static long lease_holder(dev_t rdev) {
    char p[200], b[32];
    lease_path(p, sizeof p, rdev);
    int fd = open(p, O_RDONLY | O_NOFOLLOW | O_CLOEXEC);
    if (fd < 0) return errno == ENOENT ? 0 : -1;
    struct stat st;
    ssize_t r = fstat(fd, &st) || !S_ISREG(st.st_mode) || st.st_uid != 0 ? -1 : read(fd, b, sizeof b - 1);
    close(fd);
    if (r < 0) return -1;
    b[r] = 0;
    uid_t u;
    return droid_lease_parse(b, &u) ? -1 : (long)u;
}
static int lease_write(dev_t rdev, uid_t uid) {
    char p[200], t[220], b[32];
    lease_path(p, sizeof p, rdev);
    snprintf(t, sizeof t, "%s.new", p);
    unlink(t);
    int fd = open(t, O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW | O_CLOEXEC, 0600);
    if (fd < 0) return -1;
    int n = snprintf(b, sizeof b, "uid=%u\n", (unsigned)uid);
    int ok = write(fd, b, (size_t)n) == n && !fsync(fd);
    close(fd);
    if (!ok || rename(t, p)) { unlink(t); return -1; }
    return 0;
}
static int lease_drop(dev_t rdev) {
    char p[200];
    lease_path(p, sizeof p, rdev);
    return unlink(p) && errno != ENOENT ? -1 : 0;
}
/* pid of that person's running container, 0 = not running, -1 = can't tell */
static pid_t running_pid(uid_t u) {
    char p[200], line[128];
    snprintf(p, sizeof p, "%s/%u/state", DROID_RUNDIR, (unsigned)u);
    FILE *f = fopen(p, "re");
    if (!f) return errno == ENOENT ? 0 : -1;
    int pid = 0;
    while (fgets(line, sizeof line, f)) if (!strncmp(line, "pid=", 4)) pid = atoi(line + 4);
    fclose(f);
    if (pid <= 1) return 0;
    snprintf(p, sizeof p, "/proc/%d/ns/mnt", pid);
    return access(p, F_OK) ? 0 : pid;
}
/* does that person's unit's device filter name the host node? 1 yes, 0 no, -1 couldn't tell */
static int unit_allows(uid_t u, const char *hostp) {
    char unit[64];
    snprintf(unit, sizeof unit, "lordos-android-%u.service", (unsigned)u);
    int pf[2];
    if (pipe2(pf, O_CLOEXEC)) return -1;
    pid_t k = fork();
    if (k == 0) {
        dup2(pf[1], 1);
        char *av[] = { "/usr/bin/systemctl", "show", unit, "-p", "DeviceAllow", "--value", NULL };
        execv(av[0], av);
        _exit(127);
    }
    close(pf[1]);
    char out[4096];
    size_t n = 0;
    ssize_t r;
    while (n < sizeof out - 1 && (r = read(pf[0], out + n, sizeof out - 1 - n)) > 0) n += (size_t)r;
    close(pf[0]);
    out[n] = 0;
    int st = 0;
    if (k < 0 || waitpid(k, &st, 0) < 0 || !WIFEXITED(st) || WEXITSTATUS(st) || n == sizeof out - 1) return -1;
    return droid_allow_names(out, hostp);
}
/* Is that loopback in another person's hands? The authorities are host-side: the root-owned lease, and the other
 * units' cgroup filters (a container can't open a device its filter doesn't allow, whatever its /dev holds).
 * Another container's /dev is that person's to fill, so scanning it must never let them deny someone else their
 * own camera: it is looked at only for the shared loopback (shared = 1), where an inconclusive scan counts as held;
 * a person's own loopback is never allowed in another unit's filter, so their /dev doesn't matter for it. */
static int lent_elsewhere(const DroidCfg *c, dev_t rdev, const char *hostp, int shared) {
    long h = lease_holder(rdev);
    if (h < 0) return 1;
    if (h > 0 && (uid_t)h != c->uid) {
        pid_t p = running_pid((uid_t)h);
        if (p != 0) return 1;                       /* running (or unknown): held */
        if (lease_drop(rdev)) return 1;             /* stale: its /dev died with its Android */
    }
    DIR *dp = opendir(DROID_RUNDIR);
    if (!dp) return errno == ENOENT ? 0 : 1;
    struct dirent *e;
    int hit = 0;
    while (!hit && (e = readdir(dp))) {
        char *end;
        unsigned long u = strtoul(e->d_name, &end, 10);
        if (*end || !droid_uid_ok(u) || u == c->uid) continue;
        int a = unit_allows((uid_t)u, hostp);       /* 1 names it, 0 doesn't, -1 couldn't tell */
        if (a == 1 || (a < 0 && shared)) { hit = 1; break; }
        if (!shared) continue;
        pid_t p = running_pid((uid_t)u);
        if (p < 0 || (p > 0 && in_container(p, droid_map_base((uid_t)u), OP_HOLDS, rdev) != 0)) hit = 1;
    }
    closedir(dp);
    return hit;
}
/* people on this computer (uids DROID_UID_MIN..MAX in the user database) */
static int people(void) {
    int n = 0;
    struct passwd *pw;
    setpwent();
    while ((pw = getpwent())) if (droid_uid_ok(pw->pw_uid)) n++;
    endpwent();
    return n;
}

/* Lend (on=1) or return (on=0) the camera. pid = the container's init (from the state file).
 *
 * Open fds: v4l2loopback can't revoke an fd already open on the device, and LordOS keeps /dev/v4l2loopback unused
 * (no device deletion). After a return Android's camera HAL closes its own fd (the camera is removed; measured:
 * cameraserver evicts the client), apps can't open the node themselves (cameraserver:camera 0660), and LordOS stops
 * writing, so a reader that kept an fd gets no new frame. Recreating the device is left to a module reload when no
 * one uses it (the Studio package's rule). */
static int camera_locked(const DroidCfg *c, pid_t pid, int on) {
    dev_t rdev;
    char hostp[32];
    int m = droid_cam_find(c->uid, &rdev, hostp, sizeof hostp);
    if (m < 0) {
        if (!on) return set_filter(c, NULL) ? -1 : 0;   /* no loopback any more: reset the filter anyway */
        fprintf(stderr, "lord-droid: no \"%s\" loopback device\n", DROID_CAM_CARD);
        return -1;
    }
    if (!on) {
        int f = set_filter(c, NULL);            /* first: no new open can succeed */
        int r = in_container(pid, c->base, OP_RETURN, rdev);
        if (f || r) {                           /* the lease stays: still counts as lent */
            fprintf(stderr, "lord-droid: return camera: %s\n", f ? "device filter" : "node left behind");
            return -1;
        }
        long h = lease_holder(rdev);
        if (h == (long)c->uid && lease_drop(rdev)) return -1;
        return 0;
    }
    if (m == 1 && people() > 1) {
        fprintf(stderr, "lord-droid: the shared \"%s\" camera is for one-person computers; use \"%s %u\"\n",
                DROID_CAM_CARD, DROID_CAM_CARD, (unsigned)c->uid);
        return -1;
    }
    if (lent_elsewhere(c, rdev, hostp, m == 1)) {
        fprintf(stderr, "lord-droid: that camera is lent to another person's Android\n");
        return -1;
    }
    if (lease_write(rdev, c->uid)) { fprintf(stderr, "lord-droid: lease not written\n"); return -1; }
    if (set_filter(c, hostp)) { fprintf(stderr, "lord-droid: device filter not updated\n"); goto undo; }
    if (in_container(pid, c->base, OP_LEND, rdev)) { fprintf(stderr, "lord-droid: lend camera failed\n"); goto undo; }
    return 0;
undo:
    if (!set_filter(c, NULL) && !in_container(pid, c->base, OP_RETURN, rdev)) lease_drop(rdev);
    return -1;
}
int droid_camera(const DroidCfg *c, pid_t pid, int on) {
    if (cam_lock()) { fprintf(stderr, "lord-droid: camera lock: %s\n", strerror(errno)); return -1; }
    int r = camera_locked(c, pid, on);
    cam_unlock();
    return r;
}
