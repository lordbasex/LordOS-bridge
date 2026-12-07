/* devices.c — lending a device to Android, one at a time, by the person's decision (stage A3 prototype).
 *
 * Camera: Android never gets a real camera. LordOS owns one v4l2loopback device whose card is "LordOS Android"
 * (DROID_CAM_CARD); only LordOS writes into it (in the product: lord-media, from the real camera lord-server
 * opened after the person allowed "Android" to use the camera; on the test VM: a test pattern). Lending the
 * camera = a new device node for that loopback appears in the container's private /dev as /dev/video0, created
 * already owned by Android's cameraserver (uid 1047) and group camera (1006), mode 0660; Waydroid's external
 * camera HAL (android.hardware.camera.provider@2.7-external) sees it by inotify and Android gets a camera.
 * Returning it = the node is unlinked (the HAL drops the camera) and LordOS stops writing frames.
 *
 * The host's own /dev/video* nodes, real or loopback, are never bound into the container, and no host node's
 * permissions change. The cgroup device filter gets the loopback's major:minor only (systemd DeviceAllow). */
#include "droid.h"
#include <errno.h>
#include <fcntl.h>
#include <linux/magic.h>
#include <linux/videodev2.h>
#include <stdio.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/stat.h>
#include <sys/statfs.h>
#include <sys/sysmacros.h>
#include <sys/wait.h>
#include <unistd.h>

/* Finds LordOS's loopback among /dev/video0..63: a character device of major 81 whose driver is v4l2loopback
 * and whose card is exactly DROID_CAM_CARD. Never another camera. 0 and its rdev and path, or -1. */
int droid_cam_find(dev_t *rdev, char *path, size_t n) {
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
        if (!droid_cam_caps_ok(drv, card)) continue;
        *rdev = st.st_rdev;
        snprintf(path, n, "%s", p);
        return 0;
    }
    return -1;
}

/* The container's /dev, opened through its init's root: must be the tmpfs lord-droid made (owned by Android's
 * root = c->base). */
static int container_dev(const DroidCfg *c, pid_t pid) {
    char p[64];
    snprintf(p, sizeof p, "/proc/%d/root/dev", (int)pid);
    int d = open(p, O_RDONLY | O_DIRECTORY | O_CLOEXEC);
    if (d < 0) return -1;
    struct statfs sf;
    struct stat st;
    if (fstatfs(d, &sf) || sf.f_type != TMPFS_MAGIC || fstat(d, &st) || st.st_uid != c->base) {
        close(d);
        errno = EPERM;
        return -1;
    }
    return d;
}

/* Lend (on=1) or return (on=0) the camera. pid = the container's init (from the state file). */
int droid_camera(const DroidCfg *c, pid_t pid, int on) {
    int d = container_dev(c, pid);
    if (d < 0) { fprintf(stderr, "lord-droid: container /dev: %s\n", strerror(errno)); return -1; }
    if (!on) {
        int r = unlinkat(d, DROID_CAM_NODE, 0);
        close(d);
        if (r && errno != ENOENT) { fprintf(stderr, "lord-droid: return camera: %s\n", strerror(errno)); return -1; }
        return 0;
    }
    dev_t rdev;
    char hostp[32];
    if (droid_cam_find(&rdev, hostp, sizeof hostp)) {
        close(d);
        fprintf(stderr, "lord-droid: no \"%s\" loopback device\n", DROID_CAM_CARD);
        return -1;
    }
    /* the cgroup device filter: this loopback only (idempotent) */
    char unit[64], allow[64];
    snprintf(unit, sizeof unit, "lordos-android-%u.service", (unsigned)c->uid);
    snprintf(allow, sizeof allow, "DeviceAllow=%s rw", hostp);
    pid_t k = fork();
    if (k == 0) {
        char *av[] = { "/usr/bin/systemctl", "set-property", "--runtime", unit, allow, NULL };
        execv(av[0], av);
        _exit(127);
    }
    int st = 0;
    if (k < 0 || waitpid(k, &st, 0) < 0 || !WIFEXITED(st) || WEXITSTATUS(st)) {
        close(d);
        fprintf(stderr, "lord-droid: device filter not updated\n");
        return -1;
    }
    /* The HAL opens the node on IN_CREATE, so a node chowned after it appears is refused (measured: "deviceAdded
     * open v4l2 device ... Permission denied"). Made under a name the HAL ignores, given to cameraserver:camera
     * 0660, then hard-linked to its name (link() is the IN_CREATE the HAL sees, with the final owner). */
    int r = 0;
    unlinkat(d, DROID_CAM_TMP, 0);
    if (mknodat(d, DROID_CAM_TMP, S_IFCHR | 0600, rdev) ||
        fchownat(d, DROID_CAM_TMP, c->base + DROID_AID_CAMERASERVER, c->base + DROID_AID_CAMERA, AT_SYMLINK_NOFOLLOW) ||
        fchmodat(d, DROID_CAM_TMP, 0660, 0) ||
        (linkat(d, DROID_CAM_TMP, d, DROID_CAM_NODE, 0) && errno != EEXIST))
        r = -1;
    unlinkat(d, DROID_CAM_TMP, 0);
    if (!r) {   /* an existing node must be exactly ours */
        struct stat ns;
        if (fstatat(d, DROID_CAM_NODE, &ns, AT_SYMLINK_NOFOLLOW) || !S_ISCHR(ns.st_mode) || ns.st_rdev != rdev ||
            ns.st_uid != c->base + DROID_AID_CAMERASERVER || ns.st_gid != c->base + DROID_AID_CAMERA ||
            (ns.st_mode & 07777) != 0660) {
            unlinkat(d, DROID_CAM_NODE, 0);
            r = -1;
        }
    }
    close(d);
    if (r) fprintf(stderr, "lord-droid: lend camera failed\n");
    return r;
}
