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
    char render[16];            /* "renderD<n>": the render node Android's Mesa uses; empty = software rendering */
    char gralloc[24];           /* ro.hardware.gralloc with a render node: minigbm_gbm_mesa (default) or gbm */
    char vulkan[16];            /* ro.hardware.vulkan, from the node's kernel driver (radeon, intel); may be empty */
    char test_display[200];     /* test only: bind this Wayland socket (owned by the person) instead of lord-server's */
    int multiwin;               /* persist.waydroid.multi_windows */
    int net;                    /* pasta networking */
    int native_route;           /* the image routes by itself (lordos-android): no supervisor route fixup */
    int sensors;                /* LordOS's sensors bridge serves ISensors (waydroid.stub_sensors_hal=0) */
    int location;               /* declare android.hardware.gnss@1.0::IGnss/default (LordOS's location bridge) */
    int mic;                    /* the microphone allowed at start (lord-droid mic-on/mic-off change it later) */
    int microg;                 /* the person turned microG on (admin.c's saved choice, M7): ro.lordos.microg=1, the
                                 * image's spoofing gate (M1); otherwise ro.lordos.microg=0, always written so that
                                 * nothing inside Android can set the read-only key first */
    unsigned long mem_max_mb;   /* service MemoryMax */
    char locale[24];            /* --locale: the person's language (BCP 47, ctl_locale_ok), persist.sys.locale at boot */
    char tz[72];                /* --tz: the person's time zone (Area/City, ctl_tz_ok), persist.sys.timezone at boot */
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
#define DROID_AID_MEDIA_RW 1023u
#define DROID_PULSE_DIR   "/run/pulse"        /* inside the container: the sound proxy's socket is native in it */

/* Render nodes (docs/ANDROID.md §9.3). Only DRM render nodes, never a primary node (card*, KMS/modesetting) or
 * anything else: name "renderD<128..255>" and device 226:<the same number>. */
#define DROID_DRM_MAJOR   226u
int droid_render_name_ok(const char *name);        /* "renderD128".."renderD255", no leading zeros */
int droid_render_dev_ok(const char *name, unsigned major, unsigned minor);   /* major 226, minor = the name's */
const char *droid_vulkan_for_driver(const char *kdriver);   /* amdgpu -> radeon, i915/xe -> intel, else NULL */
int droid_gralloc_ok(const char *g);               /* the gralloc HALs Waydroid's vendor image ships for Mesa */

/* pasta's command line (docs/ANDROID.md §6). Out only: no port forwarded in, and the gateway address is never the
 * host's loopback (--no-map-gw, --map-host-loopback none), so an Android app can't reach a service listening on the
 * host's 127.0.0.1. DNS: queries to DROID_DNS_ADDR (announced by DHCP) go to the host's first nameserver, loopback
 * resolvers included; that one port is the only way into the host's loopback. argv gets at most DROID_PASTA_ARGS
 * entries, NULL-terminated, pointing into ids/userns/netns. Returns the count, or -1. */
#define DROID_DNS_ADDR    "169.254.0.53"
#define DROID_PASTA_ARGS  40
/* Where pasta finds the container's "user" or "net" namespace: /proc/<pid>/ns/<ns>, pid the container's first process on
 * the host. Only there: Debian's AppArmor profile for pasta lets it read /proc/<a number>/ns/{net,user} and no path of
 * ours. 0 or -1 */
int droid_pasta_ns(char *out, size_t n, pid_t pid, const char *ns);
int droid_pasta_argv(const char **argv, size_t max, const char *ids, const char *userns, const char *netns);

/* Mount propagation (docs/ANDROID.md §9.2). Every mount in the container's namespace is private before Android starts:
 * nothing Android mounts may reach the host, nothing the host mounts later reaches Android. /proc/<pid>/mountinfo
 * lines (proc(5)):
 *   droid_mountinfo_propagates: 1 if the line's optional fields carry shared:N or master:N, 0 if private, -1 malformed
 *   droid_mountinfo_point: the mount point, octal escapes (\040 ...) decoded; 0 or -1
 *   droid_path_beneath: 1 if path is dir itself or inside it (component-wise, no "..") */
int droid_mountinfo_propagates(const char *line);
int droid_mountinfo_point(const char *line, char *out, size_t n);
int droid_path_beneath(const char *path, const char *dir);

/* The shared folder (docs/ANDROID.md §7, X6): the person's ~/Android bound onto Android's /data/media/0/LordOS (the
 * lower path MediaProvider's FUSE serves as /sdcard/LordOS). An idmapped bind: only the person's uid and gid are
 * mapped, to MediaProvider's own uid and gid (an app's gid is its uid); every other owner shows as the overflow id. nosuid, nodev, noexec, private.
 *   droid_shared_map_line: the helper user namespace's uid_map / gid_map line, "<host id> <base + android id> 1\n"
 *     (uid and gid: MediaProvider's, droid_media_uid); on an idmapped mount the on-disk id is read as
 *     the namespace id and shown as the host id beside it
 *   droid_shared_attr: the mount_setattr attributes
 *   droid_shared_dir_ok: the opened ~/Android may be bound: a folder (not a link: opened O_NOFOLLOW), owned by the
 *     person, mode exactly 0700 (droid_shared_dir_open sets it)
 * The mount is writable: Android could leave setuid, setgid or executable files that are the person's on the host, so
 * lord-droid sweeps those bits off (droid_shared_sweep) before the bind, after Android stops and in every received
 * batch. */
#define DROID_SHARED_NAME  "Android"
#define DROID_SHARED_IN    "media/0/LordOS"      /* under Android's /data */
#define DROID_SWEEP_DEPTH   16
#define DROID_SWEEP_ENTRIES 200000
int droid_shared_map_line(char *buf, size_t n, unsigned long host_id, uid_t base, unsigned long android_id);
/* MediaProvider's own uid, the one the person's uid and gid are mapped to (its FUSE daemon reads and writes the
 * lower filesystem as that uid and gid; owner-only files need the owner, new files get its gid):
 *   droid_pkglist_uid: from packages.list text, the one line "<pkg> <uid> ..."; 0, or -1 when the line is missing,
 *     repeated or malformed (fields split by one space, the uid digits only), or the uid is not an app uid
 *     (10000..19999)
 *   droid_media_uid: reads <data>/system/packages.list (each component O_NOFOLLOW, a regular file of at most
 *     DROID_PKGLIST_MAX bytes) for DROID_MEDIA_PKG; -1 when absent (first boot) or refused */
#define DROID_MEDIA_PKG   "com.android.providers.media.module"
#define DROID_PKGLIST_MAX (4u << 20)
int droid_pkglist_uid(const char *buf, size_t n, const char *pkg, unsigned long *uid);
int droid_media_uid(const char *data, unsigned long *uid);
unsigned long long droid_shared_attr(void);
int droid_shared_dir_ok(unsigned mode, uid_t owner, uid_t person);
/* Whether the person's primary group is theirs alone (1) or shared (0): no other member in the group entry, and no
 * other account (users[], the passwd entries whose gid is that gid) has it as its primary group; gid 0 is never
 * private. A shared group is not mapped by the bind (uid only). */
typedef struct { uid_t uid; gid_t gid; } DroidPwEnt;
int droid_gid_private(gid_t gid, uid_t person, const char *person_name, const char *const *members,
                      const DroidPwEnt *users, size_t n);
/* received.c, run as the person: <home>/Android, made 0700 when missing, opened O_DIRECTORY | O_NOFOLLOW (a link is
 * refused), someone else's refused, its mode set to exactly 0700 on the fd. The fd, or -1. */
int droid_shared_dir_open(const char *home, uid_t person);
/* Run as the person: under dir, regular files lose S_ISUID, S_ISGID and every execute bit. fd-based, no link
 * followed, same filesystem only. Fails closed: past droid_sweep_max_entries entries, or a folder below
 * DROID_SWEEP_DEPTH (which is set to mode 0, not looked into), it returns -1 (the rest is still swept). Files changed,
 * or -1. droid_sweep_max_entries is DROID_SWEEP_ENTRIES (tests lower it). */
extern long droid_sweep_max_entries;
int droid_shared_sweep(int dir);
/* The state file's (and `lord-droid status`'s) shared= value: "on" (the bind is up), "on readonly" (up, but the
 * person's primary group is shared with others, so it stays unmapped and Android's writes fail), or "off limit" (the sweep hit
 * a limit), "off refused" (not the person's own folder, or a link), "off mapfail" (the idmapped bind failed), "off firstboot"
 * (Android's first boot: its /data has no packages.list yet to say MediaProvider's uid, so the bind waits for the next
 * start; by design, nothing failed), "off lost" (the bind was up and is gone: Android restarted its system services and
 * vold's reset unmounted it with its own copy; the supervisor's probe saw it, and the next start shares it again). */
int droid_shared_state_ok(const char *v);
/* why there is no bind when packages.list gives no MediaProvider uid: "firstboot" when the file isn't there yet,
 * "mapfail" when it is and has no usable line */
const char *droid_shared_nomap_why(int has_pkglist);
/* The supervisor's probe of a bind that was up (state: run/shared's value, "on" or "on readonly"; anything else is never
 * lost): gone when the folder in Android's /data isn't there or is on the same mount as its parent (the mount ids,
 * statx STATX_MNT_ID; 0: not known, counted as gone only together with a folder that was opened). 1 lost, 0 not. */
int droid_shared_lost(const char *state, int have_dir, unsigned long long parent_mnt, unsigned long long dir_mnt);
/* droid_shared_dir_open + droid_shared_sweep (the whole folder, "From LordOS" included): the fd to bind, or -1 (the
 * folder is not shared; logged) */
int droid_shared_prepare(const char *home, uid_t person);   /* -2 when the sweep hit a limit */

/* seccomp.c */
int droid_seccomp_install(void);

/* wlctx.c: as the person, hand lord-server a listening socket tagged engine "lordos.android" */
int droid_wlctx(const char *display_path, int listen_fd, int close_fd, const char *instance);

/* devices.c: lending a device to Android by the person's decision (stage A3) */
#define DROID_CAM_CARD          "LordOS Android"   /* v4l2loopback card LordOS writes Android's camera into:
                                                     * "LordOS Android <uid>" per person, or this one shared */
#define DROID_CAM_NODE          "video0"           /* its name in the container's /dev */
#define DROID_CAM_TMP           ".lord-camera"     /* staging name the camera HAL ignores */
#define DROID_AID_CAMERASERVER  1047u
#define DROID_AID_CAMERA        1006u
int droid_cam_caps_ok(const char *driver, const char *card, uid_t uid);   /* 2 the person's, 1 shared, 0 no */
int droid_cam_find(uid_t uid, dev_t *rdev, char *path, size_t n);
const char *const *droid_device_allow(void);
int droid_lease_name(char *buf, size_t n, dev_t rdev);
int droid_lease_parse(const char *s, uid_t *uid);
int droid_allow_names(const char *systemctl_value, const char *hostp);    /* the unit's baseline DeviceAllow= list, NULL-terminated */
int droid_camera(const DroidCfg *c, pid_t pid, int on);

/* appinst.c: `lord-droid app <uid> install <pkg> <versionCode> <size>` and `app <uid> remove <pkg>` (the Store's
 * Android apps; LordOS admin.c android-app-install / android-app-remove; docs/proto/store-install-design.md §3.3).
 * Exit codes, which admin.c turns into its answers: */
enum {
    DROID_APP_OK = 0,
    DROID_APP_FAILED = 1,          /* android.installFailed / android.removeFailed */
    DROID_APP_ARGS = 2,            /* android.badArgs (also: stdin isn't a regular file of exactly <size> bytes) */
    DROID_APP_REFUSED = 3,         /* install: Android said Failure; remove: a system app or a fixed prefix */
    DROID_APP_UNCONFIRMED = 4,     /* Android doesn't show the result (versionCode, or the package still there) */
    DROID_APP_OFF = 5,             /* Android isn't running (or its launcher isn't up yet) */
    DROID_APP_BUSY = 6,            /* another install or remove of this person's Android runs */
    DROID_APP_MISMATCH = 7,        /* android.apkMismatch: the sealed copy's SHA-256 isn't <sha256> */
};
#define DROID_APP_PKG_MAX     200                  /* the same grammar as LordOS droidicon_pkg_ok */
#define DROID_APP_SIZE_MAX    2147483648ull        /* 2 GiB */
#define DROID_APP_INSTALLER   "org.lordos.store"   /* pm's -i. Android 16 accepts it but records it only once a package of
                                                    * that name exists (VM 154, 2026-12-08: installerPackageName=null);
                                                    * the Store's own record is what counts */
#define DROID_APP_INSTALL_S   240                  /* admin.c gives the whole verb 300 s */
#define DROID_APP_QUERY_S     20
#define DROID_APP_BUSY_FILE   "busy"               /* <run>/busy: "install" while an app verb runs; write_state copies
                                                    * it into the state file's busy= line (the only value LordOS takes) */
int droid_app_pkg_ok(const char *p);
/* decimal, no sign, no leading zero, 1..max → 0 with *v, or -1 */
int droid_app_num(const char *s, unsigned long long max, unsigned long long *v);
/* 0 for the image's own namespaces (com.android.*, org.lineageos.*, org.lordos.*) and the framework ("android"); one
 * exception, com.android.vending (microG Companion; a system copy is still refused by `list packages -s`) */
int droid_app_removable(const char *pkg);
/* pm's answer to install / uninstall: 0 a "Success" line, 1 a "Failure [...]" (or "Error:") line, -1 neither */
int droid_pm_status(const char *out);
/* 64 lowercase hex digits → 1, else 0 */
int droid_app_sha_ok(const char *s);
/* F_GET_SEALS of an fd: 1 when it is a memfd sealed against every change (write, shrink, grow), else 0 */
int droid_app_sealed(int fd);
/* The APK as root hands it to Android (store-install-design §3.2–3.3, the TOCTOU fix of 2026-12-08): from in, a
 * regular file of exactly size bytes. A memfd already sealed against write/shrink/grow (admin.c's, on which it ran
 * lord-fdroid --apk) is used as it is; anything else is copied once into a private memfd, which is then sealed
 * (F_SEAL_WRITE|SHRINK|GROW|SEAL). Either way the SHA-256 is taken of those immutable bytes and must equal sha256
 * (64 lowercase hex). → the fd to give pm (lseek'd to 0; the caller closes it if it isn't in), or -1 with *why:
 * DROID_APP_ARGS (not a regular file of size bytes, short, longer) or DROID_APP_MISMATCH (hash), DROID_APP_FAILED. */
int droid_app_seal(int in, unsigned long long size, const char *sha256, int *why);
/* `list packages --show-versioncode <pkg>`: 1 with *vc when exactly one line "package:<pkg> versionCode:<n>", 0 when
 * no line names pkg, -1 malformed output or pkg twice */
int droid_pkg_version(const char *out, const char *pkg, unsigned long long *vc);
/* `list packages [-s] <pkg>`: 1 when a line is exactly "package:<pkg>", 0 when none is, -1 for a line that isn't
 * "package:<name>" */
int droid_pkg_listed(const char *out, const char *pkg);
/* the state file's text with every busy= line dropped and, if busy, "busy=install\n" added → its length, or -1 */
long droid_state_busy(const char *in, size_t n, int busy, char *out, size_t cap);
/* An app that LordOS launched and whose process was gone right after Android showed it (`app launch` watches it for
 * DROID_LAUNCH_WATCH_S: VLC's own service crash on a cold start, LordOS QA 2026-12-14, C-1). <run>/launchfail holds
 * "<package> <unix seconds>"; write_state copies it into the state file's launch_failed= line, so LordOS (which reads
 * that file for lord.android.state) can tell the person the app didn't open instead of waiting for a window. */
#define DROID_LAUNCH_FAIL_FILE "launchfail"
#define DROID_LAUNCH_WATCH_S   3
#define DROID_LAUNCH_DIED      5           /* `app launch`'s exit code when the app's process was gone after the watch */
/* "<package> <1..12 digits>" → 1, else 0 */
int droid_launchfail_ok(const char *v);
/* <run>/launchfail's value when it is well-formed (copied into v, at most n bytes) → 1, else 0 */
int droid_launchfail_marker(const char *run, char *v, size_t n);
/* the state file's text with every launch_failed= line dropped and, if val is not NULL, "launch_failed=<val>\n"
 * added → its length, or -1 */
long droid_state_launchfail(const char *in, size_t n, const char *val, char *out, size_t cap);
/* the fixed argv (no shell) for one step: DROID_APP_STEP_* with the container's pid; a = size or package →
 * argc, or -1 */
enum { DROID_APP_STEP_INSTALL, DROID_APP_STEP_VERSION, DROID_APP_STEP_SYSTEM, DROID_APP_STEP_LISTED, DROID_APP_STEP_UNINSTALL };
int droid_app_argv(int step, const char *pid, const char *a, const char **av, int max);
/* <run>/state.lock, locked: taken around every rewrite of the state file; waits at most DROID_STATE_LOCK_MS. fd, or -1 */
#define DROID_STATE_LOCK_MS 10000
int droid_state_lock(const char *run);
/* /proc/<pid>/cgroup's text names a cgroup inside the unit of the state file's cgroup= ("<unit>/android") → 1, else 0
 * (the pid from the state file is checked before nsenter: a reused pid isn't entered) */
int droid_cgroup_owns(const char *proc_cgroup, const char *state_cg);
/* What `lord-droid stop` must undo before systemctl stop, read from the unit's cgroup directory (every file O_NOFOLLOW):
 * DROID_PAUSED_UNIT the unit frozen whole (systemctl freeze, an earlier LordOS: systemd refuses to stop a frozen unit,
 * "Cannot perform operation on frozen unit"), DROID_PAUSED_CHILD Android's own child frozen (LordOS's android-freeze;
 * the supervisor thaws it on a stop too, this is the safety net). A missing directory or file reads as not paused. */
enum { DROID_PAUSED_UNIT = 1, DROID_PAUSED_CHILD = 2 };
int droid_paused_bits(const char *unit_cg);
/* "0" written to <unit_cg>/android/cgroup.freeze (the directory lstat'ed a real one, the file opened O_NOFOLLOW) → 0, or -1 */
int droid_child_thaw(const char *unit_cg);

/* Readiness (the state file's launcher_s) after one look at Android's processes, by the supervisor (container.c).
 * ready: 1 while launcher_s is set. Set again only once Android's system_server runs (ss_alive) and its launcher
 * process is found (launcher_pid > 0) that is not the one from before a drop (stale_pid: a process of the old zygote
 * may outlive system_server for a moment). Dropped when system_server is gone: after a composer crash Android
 * restarts surfaceflinger, zygote and system_server (ws237), and nothing can be opened until they are back. The
 * launcher alone dying (Android's low-memory killer, home not shown) is not a drop: Android is still fine. */
int droid_ready_next(int ready, int ss_alive, int launcher_pid, int stale_pid);
/* `settings get system system_locales` output (n bytes, need not end in NUL): 1 when Android has no locale list yet
 * (empty or "null", surrounding whitespace ignored), 0 when it has one (never overwritten: the person may have set
 * several). lord-droid start --locale writes it then: Android takes persist.sys.locale as its configuration, but
 * writes system_locales only on a user switch or a locale change by the person (QA 2026-12-13: null on 16 and 17). */
int droid_locales_unset(const char *out, size_t n);

/* ---- the installed image's version, for LordOS (Settings → Android shows it, Android running or not) ----
 * lord-droid start reads the system image's build.prop files from its mount (as root, before Android runs) and writes
 * DROID_IMAGES/DROID_IMAGE_INFO (root's, 0644, replaced by rename): a stamp of system.img (inode, size, mtime: LordOS
 * shows nothing when the image was replaced since) and the version, each value checked here:
 *   # comment
 *   system=<ino> <size> <mtime seconds>.<nanoseconds, 9 digits>
 *   android=17            ro.build.version.release
 *   image=26              ro.lordos.image.build: LordOS's own build number of the image (what Settings shows: "Android
 *                         17 · LordOS (build 26)"), digits with at most one lowercase letter after them (25b)
 *   lineage=24.0          ro.lineage.build.version (diagnostic: LordOS doesn't show it)
 *   build=20261220        the image build's day: ro.lordos.image.date, else the date in ro.lineage.version
 *                         (24.0-20261214-UNOFFICIAL-...) for an image built before that property (key kept as it was)
 * android= is always there (no record without it); image=, lineage= and build= only when the image says them.
 * droid_prop_value: the value of the first "<key>=" line of a build.prop text (exact key; comments skipped), copied when
 * it fits; 1 found, 0 not. droid_image_version_ok: [0-9]+(.[0-9]+)*, at most DROID_IMAGE_VER_MAX characters.
 * droid_image_build_ok: [0-9]+[a-z]?, at most DROID_IMAGE_BUILD_MAX characters.
 * droid_image_info: the record from system/build.prop (sysp) and system/product/etc/build.prop (prodp); its length,
 * or -1 (no valid Android version, or no room). */
#define DROID_IMAGE_INFO     ".image-info"
#define DROID_IMAGE_VER_MAX  12
#define DROID_IMAGE_BUILD_MAX 8
int droid_prop_value(const char *buf, size_t n, const char *key, char *out, size_t on);
int droid_image_version_ok(const char *v);
int droid_image_build_ok(const char *v);
int droid_image_info(char *out, size_t n, const char *sysp, size_t sn, const char *prodp, size_t pn,
                     unsigned long long ino, unsigned long long size, long long mtime, long nsec);
/* fork() for a supervisor helper child: in the child SIGTERM and SIGINT are back at their defaults (the supervisor's
 * on_term only sets a flag, so a child that kept it would sit out its retries through `lord-droid stop`). */
pid_t droid_fork_stoppable(void);
/* Which process is Android's, beyond its name (cmdline is writable by the process itself: a native process in the
 * container's pid namespace could name itself system_server or org.lordos.home). status: /proc/<pid>/status text
 * as the host sees it (n bytes, need not end in NUL); its Uid: line (real, effective, saved, fs) must be four equal
 * ids and, for DROID_ROLE_SYSTEM_SERVER, base + AID_SYSTEM; for DROID_ROLE_LAUNCHER (an unshared app: Trebuchet,
 * org.lordos.home), an app uid of some Android user (n*100000 + 10000..19999) inside the container's map. 1, else 0 */
enum { DROID_ROLE_SYSTEM_SERVER, DROID_ROLE_LAUNCHER };
int droid_proc_role_ok(const char *status, size_t n, uid_t base, int role);
/* The launcher pid from before a drop is skipped only for DROID_STALE_S seconds after the drop (dropped_at): long
 * enough for the old zygote's processes to go, short enough that a new launcher reusing that host pid cannot keep
 * Android from being ready forever. stale, or 0 once expired */
#define DROID_STALE_S 60.0
int droid_stale_next(int stale, double dropped_at, double now);
/* 1 when <run>/busy says "install" */
int droid_busy_marker(const char *run);
/* A loop device for an image (plan.c; container.c's loop_mount gives the real calls, tests/droid_test.c fakes).
 * get_free: LOOP_CTL_GET_FREE (the number, or -1 with errno); open_dev: open /dev/loop<n> read-only (fd or -1/errno);
 * configure: LOOP_CONFIGURE read-only + autoclear on that fd (0 or -1/errno); close_fd; sleep_ms. Right after boot the
 * device node may not exist yet (udev not settled: ENOENT), loop-control may answer EBUSY/ENXIO/EAGAIN, and another
 * process may take the device between GET_FREE and CONFIGURE (EBUSY): those are retried with a bounded backoff
 * (DROID_LOOP_TRIES tries, 10 ms doubling to 640 ms, about 3 s in all). The fd, with dev set to its path; or -1 with
 * *err the last errno (any other error is not retried). */
#define DROID_LOOP_TRIES 12
typedef struct {
    int (*get_free)(void *ud);
    int (*open_dev)(void *ud, const char *dev);
    int (*configure)(void *ud, int fd);
    void (*close_fd)(void *ud, int fd);
    void (*sleep_ms)(void *ud, int ms);
} DroidLoopOps;
int droid_loop_retryable(int err);
int droid_loop_backoff_ms(int attempt);
int droid_loop_acquire(const DroidLoopOps *ops, void *ud, char *dev, size_t devn, int *err);
/* /proc/devices' text lists the block driver "loop" (systemd resolves DeviceAllow=block-loop through it) */
int droid_devices_has_loop(const char *text, size_t n);
int droid_proc_has_loop(void);

/* Android's freeform task of a package in `dumpsys activity activities`: the first "* Task{… #<id> … A=<uid>:<pkg> …}"
 * line, and its bounds from the next "mBounds=Rect(l, t - r, b)" before another Task line (left -1 when none). 0 and the
 * id, or -1. Pure: tests/droid_test.c. */
int droid_task_of(const char *dump, size_t n, const char *pkg, int *task, int *l, int *t, int *r, int *b);

/* ctl.c: the person's control socket (ctlproto.h). listen: the socket fd or -1. accept: one connection served by a
 * forked worker (its pid, or -1); *workers counts those running. */
int droid_ctl_listen(const DroidCfg *c);
int droid_ctl_accept(const DroidCfg *c, int lfd, int *workers);

/* container.c */
int droid_run(DroidCfg *c);
/* main.c: the person's language into the running Android (pid: the container's host pid; tag: ctl_locale_ok).
 * seed 0 (ctl's locale=): persist.sys.locale and system_locales. seed 1 (start --locale, once Android is ready):
 * system_locales only, and only when droid_locales_unset. 0 done or nothing to do, 1 failed. */
int droid_locale_apply(pid_t pid, const char *tag, int seed);         /* the supervisor: builds the container, waits, cleans up */
/* Host mounts left under the person's Android data or run directory (none, whether Android runs or
 * not). Each one is logged when report is set. Returns the count, or -1. */
int droid_leftover_mounts(const DroidCfg *c, int report);

/* received.c: moves what Android apps shared with "LordOS" (LordOSShareTarget's outbox) into ~/Android/Received/, as
 * the person (share.h). Run by the supervisor in a worker process. Batches moved; -2 when ~/Android/Received could
 * not be opened (the batch is kept: the supervisor tries again later); -3 when the sweep of Received hit a limit (the
 * supervisor stops Android); -1 on other errors. */
int droid_received_run(const DroidCfg *c);

#endif
