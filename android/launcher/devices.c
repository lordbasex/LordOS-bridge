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
#include <sched.h>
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
            found = 0;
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
    if (depth > 4) return 0;
    int left = 0, dup = fcntl(dir, F_DUPFD_CLOEXEC, 0);
    DIR *dp = dup >= 0 ? fdopendir(dup) : NULL;
    if (!dp) { if (dup >= 0) close(dup); return 1; }
    struct dirent *e;
    int seen = 0;
    while ((e = readdir(dp)) && seen++ < 4096) {
        if (!strcmp(e->d_name, ".") || !strcmp(e->d_name, "..")) continue;
        struct stat st;
        if (fstatat(dir, e->d_name, &st, AT_SYMLINK_NOFOLLOW) || st.st_dev != fsdev) continue;
        if (S_ISCHR(st.st_mode) && st.st_rdev == rdev) {
            if (unlinkat(dir, e->d_name, 0) && errno != ENOENT) left++;
        } else if (S_ISDIR(st.st_mode)) {
            int sub = openat(dir, e->d_name, O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
            if (sub >= 0) {
                struct stat ss;
                if (!fstat(sub, &ss) && ss.st_dev == fsdev) left += sweep(sub, fsdev, rdev, depth + 1);
                close(sub);
            }
        }
    }
    closedir(dp);
    return left;
}

/* Does the container's /dev hold a node of rdev? (another person's container: lending is refused then) */
static int holds(int dir, dev_t fsdev, dev_t rdev, int depth) {
    if (depth > 4) return 0;
    int dup = fcntl(dir, F_DUPFD_CLOEXEC, 0), hit = 0;
    DIR *dp = dup >= 0 ? fdopendir(dup) : NULL;
    if (!dp) { if (dup >= 0) close(dup); return 1; }    /* unreadable: assume it does */
    struct dirent *e;
    int seen = 0;
    while (!hit && (e = readdir(dp)) && seen++ < 4096) {
        if (!strcmp(e->d_name, ".") || !strcmp(e->d_name, "..")) continue;
        struct stat st;
        if (fstatat(dir, e->d_name, &st, AT_SYMLINK_NOFOLLOW) || st.st_dev != fsdev) continue;
        if (S_ISCHR(st.st_mode) && st.st_rdev == rdev) hit = 1;
        else if (S_ISDIR(st.st_mode)) {
            int sub = openat(dir, e->d_name, O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
            if (sub >= 0) { hit = holds(sub, fsdev, rdev, depth + 1); close(sub); }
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

/* Is that loopback lent to another person's running container? Scans DROID_RUNDIR/<uid>/state. */
static int lent_elsewhere(const DroidCfg *c, dev_t rdev) {
    DIR *dp = opendir(DROID_RUNDIR);
    if (!dp) return 0;
    struct dirent *e;
    int hit = 0;
    while (!hit && (e = readdir(dp))) {
        char *end;
        unsigned long u = strtoul(e->d_name, &end, 10);
        if (*end || !droid_uid_ok(u) || u == c->uid) continue;
        char p[300], line[128];
        snprintf(p, sizeof p, "%s/%lu/state", DROID_RUNDIR, u);
        FILE *f = fopen(p, "re");
        if (!f) continue;
        int pid = 0;
        while (fgets(line, sizeof line, f)) if (!strncmp(line, "pid=", 4)) pid = atoi(line + 4);
        fclose(f);
        if (pid > 1 && in_container(pid, droid_map_base((uid_t)u), OP_HOLDS, rdev) == 1) hit = 1;
    }
    closedir(dp);
    return hit;
}

/* Lend (on=1) or return (on=0) the camera. pid = the container's init (from the state file). */
int droid_camera(const DroidCfg *c, pid_t pid, int on) {
    dev_t rdev;
    char hostp[32];
    if (droid_cam_find(c->uid, &rdev, hostp, sizeof hostp)) {
        if (!on) {   /* no loopback any more: nothing can be open through the filter; reset it anyway */
            return set_filter(c, NULL) ? -1 : 0;
        }
        fprintf(stderr, "lord-droid: no \"%s\" loopback device\n", DROID_CAM_CARD);
        return -1;
    }
    if (!on) {
        int f = set_filter(c, NULL);            /* first: no new open can succeed */
        int r = in_container(pid, c->base, OP_RETURN, rdev);
        if (f || r) { fprintf(stderr, "lord-droid: return camera: %s\n", f ? "device filter" : "node left behind"); return -1; }
        return 0;
    }
    if (lent_elsewhere(c, rdev)) {
        fprintf(stderr, "lord-droid: that camera is lent to another person's Android\n");
        return -1;
    }
    if (set_filter(c, hostp)) { fprintf(stderr, "lord-droid: device filter not updated\n"); return -1; }
    if (in_container(pid, c->base, OP_LEND, rdev)) {
        set_filter(c, NULL);
        fprintf(stderr, "lord-droid: lend camera failed\n");
        return -1;
    }
    return 0;
}
