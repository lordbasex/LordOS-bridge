/* droid_test.c — lord-droid's pure logic: uid ranges, idmap lines, names, paths, properties. */
#include "../android/launcher/droid.h"
#include <stdio.h>
#include <errno.h>
#include <string.h>
#include <fcntl.h>
#include <stdlib.h>
#include <sys/prctl.h>
#include <sys/stat.h>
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
    c.gpu = 1; c.multiwin = 1;
    CHECK(droid_props(b, sizeof b, &c) > 0);
    CHECK(strstr(b, "ro.hardware.gralloc=gbm\n") && strstr(b, "multi_windows=true\n"));
    CHECK(droid_props(b, 64, &c) < 0);
    CHECK(droid_props(b, sizeof b, &c) > 0);
    CHECK(strstr(b, "waydroid.pulse_runtime_path=/run/pulse\n"));
    /* /dev/input: the hwcomposer's three FIFOs, owned by `system` (here: whoever runs the test) */
    {
        char tmpl[] = "/tmp/droid-test-XXXXXX";
        CHECK(mkdtemp(tmpl) != NULL);
        int d = open(tmpl, O_RDONLY | O_DIRECTORY);
        CHECK(d >= 0 && droid_dev_input(d, getuid(), getgid()) == 0);
        struct stat st;
        CHECK(fstatat(d, "input", &st, AT_SYMLINK_NOFOLLOW) == 0 && S_ISDIR(st.st_mode) && (st.st_mode & 07777) == 0775);
        for (int i = 0; i < DROID_INPUT_FIFOS; i++) {
            char f[64];
            snprintf(f, sizeof f, "input/%s", droid_input_fifo[i]);
            CHECK(fstatat(d, f, &st, AT_SYMLINK_NOFOLLOW) == 0 && S_ISFIFO(st.st_mode) && (st.st_mode & 07777) == 0660 &&
                  st.st_uid == getuid());
            /* what the supervisor does: hold it read-write; then a read-only open (init's keychord scan) never blocks */
            if (i == 0) {
                int hold = openat(d, f, O_RDWR | O_NONBLOCK);
                CHECK(hold >= 0);
                int ro = openat(d, f, O_RDONLY);        /* would block forever without the holder */
                CHECK(ro >= 0);
                if (ro >= 0) close(ro);
                if (hold >= 0) close(hold);
            }
            unlinkat(d, f, 0);
        }
        CHECK(!strcmp(droid_input_fifo[1], "wl_keyboard_events") && !strcmp(droid_input_fifo[3], "wl_tablet_events"));
        /* an existing FIFO (a second start in the same /dev) is an error, not silently reused */
        CHECK(mkfifoat(d, "input/wl_touch_events", 0600) == 0 && droid_dev_input(d, getuid(), getgid()) < 0);
        unlinkat(d, "input/wl_touch_events", 0);
        unlinkat(d, "input", AT_REMOVEDIR);
        close(d);
        rmdir(tmpl);
    }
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
