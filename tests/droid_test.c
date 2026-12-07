/* droid_test.c — lord-droid's pure logic: uid ranges, idmap lines, names, paths, properties. */
#include "../android/launcher/droid.h"
#include <stdio.h>
#include <errno.h>
#include <string.h>
#include <sys/prctl.h>
#include <sys/sysmacros.h>
#include <sys/syscall.h>
#include <sys/wait.h>
#include <unistd.h>

static int fails;
#define CHECK(x) do { if (!(x)) { fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #x); fails++; } } while (0)

int main(void) {
    CHECK(!droid_uid_ok(0));
    CHECK(!droid_uid_ok(999));
    CHECK(droid_uid_ok(1000));
    CHECK(droid_uid_ok(2023));
    CHECK(!droid_uid_ok(2024));
    CHECK(!droid_uid_ok(65534));
    CHECK(droid_map_base(1000) == 0x40000000u);
    CHECK(droid_map_base(1001) == 0x40000000u + DROID_MAP_COUNT);
    CHECK(droid_map_base(999) == (uid_t)-1);
    /* ranges never overlap and stay below 2^31 */
    CHECK((unsigned long)droid_map_base(2023) + DROID_MAP_COUNT <= 0x80000000ul);
    char b[2048];
    CHECK(droid_idmap_line(b, sizeof b, droid_map_base(1000)) > 0 && !strcmp(b, "0 1073741824 1048576\n"));
    CHECK(droid_idmap_line(b, sizeof b, (uid_t)-1) < 0);
    CHECK(droid_idmap_line(b, 8, droid_map_base(1000)) < 0);
    CHECK(droid_name_ok("prueba", 64));
    CHECK(droid_name_ok("wayland-0", 64));
    CHECK(!droid_name_ok("../x", 64));
    CHECK(!droid_name_ok("a/b", 64));
    CHECK(!droid_name_ok(".hidden", 64));
    CHECK(!droid_name_ok("-n", 64));
    CHECK(!droid_name_ok("", 64));
    CHECK(!droid_name_ok("abcdefgh", 8));
    DroidCfg c;
    memset(&c, 0, sizeof c);
    c.uid = 1000;
    CHECK(droid_cfg_paths(&c) == 0);
    CHECK(!strcmp(c.run, "/run/lordos-android/1000"));
    CHECK(!strcmp(c.root, "/run/lordos-android/1000/root"));
    CHECK(!strcmp(c.data, "/var/lib/lordos/android/1000/data"));
    CHECK(!strcmp(c.wayland, "wayland-0"));
    strcpy(c.wayland, "../wayland-0");
    CHECK(droid_cfg_paths(&c) < 0);
    c.uid = 0;
    CHECK(droid_cfg_paths(&c) < 0);
    c.uid = 1000;
    c.wayland[0] = 0;
    CHECK(droid_cfg_paths(&c) == 0);
    CHECK(droid_props(b, sizeof b, &c) > 0);
    CHECK(strstr(b, "sys.use_memfd=true\n"));
    CHECK(strstr(b, "ro.hardware.egl=swiftshader\n"));
    CHECK(strstr(b, "waydroid.host.uid=1000\n"));
    CHECK(strstr(b, "persist.waydroid.multi_windows=false\n"));
    CHECK(strstr(b, "waydroid.stub_sensors_hal=1\n"));        /* no sensors bridge: Android's stub HAL */
    c.sensors = 1;
    CHECK(droid_props(b, sizeof b, &c) > 0 && strstr(b, "waydroid.stub_sensors_hal=0\n"));
    c.sensors = 0;
    /* only LordOS's own loopback is ever lent as Android's camera */
    CHECK(droid_cam_caps_ok("v4l2 loopback", "LordOS Android", 1000) == 1);
    CHECK(droid_cam_caps_ok("v4l2 loopback", "LordOS Android 1000", 1000) == 2);
    CHECK(droid_cam_caps_ok("v4l2 loopback", "LordOS Android 1001", 1000) == 0);  /* another person's */
    CHECK(droid_cam_caps_ok("v4l2 loopback", "LordOS Android 10000", 1000) == 0);
    CHECK(droid_cam_caps_ok("v4l2 loopback", "LordOS Android 0", 0) == 0);
    CHECK(!droid_cam_caps_ok("v4l2 loopback", "LordOS Studio", 1000));
    CHECK(!droid_cam_caps_ok("v4l2 loopback", "OBS Virtual Camera", 1000));
    CHECK(!droid_cam_caps_ok("uvcvideo", "LordOS Android", 1000));
    CHECK(!droid_cam_caps_ok("v4l2 loopback", "LordOS Android ", 1000));
    CHECK(!droid_cam_caps_ok(NULL, "LordOS Android", 1000));
    /* camera leases */
    CHECK(droid_lease_name(b, sizeof b, makedev(81, 48)) == 0 && !strcmp(b, "camera-81-48.lease"));
    CHECK(droid_lease_name(b, 8, makedev(81, 48)) < 0);
    uid_t lu = 0;
    CHECK(droid_lease_parse("uid=1000\n", &lu) == 0 && lu == 1000);
    CHECK(droid_lease_parse("uid=1001", &lu) == 0 && lu == 1001);
    CHECK(droid_lease_parse("uid=0\n", &lu) < 0);
    CHECK(droid_lease_parse("uid=\n", &lu) < 0);
    CHECK(droid_lease_parse("uid=1000x\n", &lu) < 0);
    CHECK(droid_lease_parse("uid=1000\n\n", &lu) < 0);
    CHECK(droid_lease_parse("pid=1000\n", &lu) < 0);
    CHECK(droid_lease_parse("uid=99999\n", &lu) < 0);
    /* another unit's DeviceAllow naming the loopback */
    CHECK(droid_allow_names("/dev/binder rwm\n/dev/video48 rw\n", "/dev/video48"));
    CHECK(!droid_allow_names("/dev/binder rwm\n/dev/video480 rw\n", "/dev/video48"));
    CHECK(!droid_allow_names("/dev/binder rwm\nchar-pts rw\n", "/dev/video48"));
    CHECK(!droid_allow_names("", "/dev/video48"));
    /* the baseline filter never names a camera */
    for (const char *const *d = droid_device_allow(); *d; d++) CHECK(!strstr(*d, "video"));
    c.gpu = 1; c.multiwin = 1;
    CHECK(droid_props(b, sizeof b, &c) > 0);
    CHECK(strstr(b, "ro.hardware.gralloc=gbm\n") && strstr(b, "multi_windows=true\n"));
    CHECK(droid_props(b, 64, &c) < 0);
    /* the seccomp filter, in a child (no_new_privs: the test runs unprivileged) */
    pid_t p = fork();
    if (p == 0) {
        if (prctl(PR_SET_NO_NEW_PRIVS, 1, 0, 0, 0) || droid_seccomp_install()) _exit(10);
        if (getpid() <= 0) _exit(11);
        errno = 0;
        if (syscall(SYS_userfaultfd, 0) != -1 || errno != ENOSYS) _exit(12);
        errno = 0;
        if (syscall(SYS_kexec_load, 0, 0, 0, 0) != -1 || errno != EPERM) _exit(13);
        errno = 0;
        if (syscall(SYS_open_by_handle_at, -1, 0, 0) != -1 || errno != EPERM) _exit(14);
        errno = 0;
        if (syscall(0x40000000 | 39) != -1 || errno != ENOSYS) _exit(15);     /* x32 getpid */
        _exit(0);
    }
    int st = 0;
    waitpid(p, &st, 0);
    CHECK(WIFEXITED(st) && WEXITSTATUS(st) == 0);
    if (fails) return 1;
    puts("droid-test: ok");
    return 0;
}
