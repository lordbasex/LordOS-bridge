/* droid.h — lord-droid, LordOS's Android container launcher (prototype, stage A1 groundwork).
 *
 * Boots Waydroid's LineageOS 20 images (system.img, vendor.img) in an unprivileged user-namespace container:
 * Android's uids 0..DROID_MAP_COUNT-1 are mapped to a dedicated range per person (droid_map_base), the images are
 * mounted read-only through idmapped mounts, /dev is a private tmpfs with only the nodes Android needs, the
 * network goes through pasta, Android's windows reach lord-server through a wp_security_context socket of their
 * own. Root is used only by the launcher itself (future LordOS admin.c action X3); everything inside the container
 * is an unprivileged uid on the host. */
#ifndef LORD_DROID_H
#define LORD_DROID_H
#include <stddef.h>
#include <sys/types.h>

#define DROID_MAP_FIRST   0x40000000u   /* first host uid used for containers (far above /etc/subuid's usual ranges) */
#define DROID_MAP_COUNT   0x100000u     /* uids per container: Android users 0..9 (user n = n*100000 + app uid) */
#define DROID_UID_MIN     1000u         /* people only */
#define DROID_UID_MAX     (1000u + 1023u)
#define DROID_HOST_AID    1000u         /* waydroid.host.uid: Android's "host" user (hwcomposer, audio HAL) */

#define DROID_IMAGES      "/var/lib/lordos/android/images"
#define DROID_VARDIR      "/var/lib/lordos/android"
#define DROID_RUNDIR      "/run/lordos-android"

typedef struct {
    uid_t uid;                  /* the person */
    gid_t gid;
    char user[64];
    char runtime[128];          /* /run/user/<uid> */
    char wayland[64];           /* wayland display name, default wayland-0 */
    char images[256];           /* holds system.img and vendor.img */
    char data[256];             /* Android's /data on the host */
    char run[128];              /* /run/lordos-android/<uid> (root 0700) */
    char root[160];             /* run/root: the container's root mount point */
    uid_t base;                 /* host uid of Android's root */
    int gpu;                    /* bind the render node (else software rendering) */
    int multiwin;               /* persist.waydroid.multi_windows */
    int net;                    /* pasta networking */
    int mic;                    /* the microphone allowed at start (lord-droid mic-on/mic-off change it later) */
    unsigned long mem_max_mb;   /* service MemoryMax */
} DroidCfg;

/* plan.c: pure logic, unit-tested */
int droid_uid_ok(unsigned long uid);
uid_t droid_map_base(uid_t person);
int droid_idmap_line(char *buf, size_t n, uid_t base);
int droid_props(char *buf, size_t n, const DroidCfg *c);
int droid_name_ok(const char *s, size_t max);     /* user and display names: [A-Za-z0-9._-], no leading dot */
int droid_cfg_paths(DroidCfg *c);                  /* fills run/root/data/images from uid; 0 or -1 */
/* /dev/input in the container's /dev (dirfd): the FIFOs Waydroid's hwcomposer writes Wayland input into and
 * Android's InputFlinger reads (droid_input_fifo), owned by Android's `system`, directory 0775, FIFOs 0660.
 * 0 or -1. */
#define DROID_INPUT_FIFOS 4
extern const char *const droid_input_fifo[DROID_INPUT_FIFOS];
int droid_dev_input(int devdir, uid_t owner, gid_t group);
#define DROID_AID_SYSTEM  1000u
#define DROID_AID_AUDIO   1005u
#define DROID_PULSE_DIR   "/run/pulse"        /* inside the container: the sound proxy's socket is native in it */

/* seccomp.c */
int droid_seccomp_install(void);

/* wlctx.c: as the person, hand lord-server a listening socket tagged engine "lordos.android" */
int droid_wlctx(const char *display_path, int listen_fd, int close_fd, const char *instance);

/* container.c */
int droid_run(DroidCfg *c);         /* the supervisor: builds the container, waits, cleans up */

#endif
