/* droid_test.c — lord-droid's pure logic: uid ranges, idmap lines, names, paths, properties. */
#include "../android/launcher/droid.h"
#include "../store/fdroid/crypto.h"
#include <stdio.h>
#include <errno.h>
#include <string.h>
#include <fcntl.h>
#include <stdlib.h>
#include <sys/mman.h>
#include <sys/mount.h>
#include <sys/prctl.h>
#include <signal.h>
#include <sys/wait.h>
#include <time.h>
#include <sys/sysmacros.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <sys/wait.h>
#include <unistd.h>

static int fails;
#define CHECK(x) do { if (!(x)) { fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #x); fails++; } } while (0)

/* droid_app_seal (the TOCTOU fix of 2026-12-08): pm only ever reads an immutable copy whose SHA-256 was checked */
static int seal_tests(void) {
    static const char data[] = "PK\3\4 not really an apk, only bytes to hash";
    const unsigned long long n = sizeof data - 1;
    char hex[65];
    { /* a plain memfd with a hash that isn't its own */
        int t = memfd_create("t", MFD_CLOEXEC);
        if (t < 0 || write(t, data, n) != (ssize_t)n) return 1;
        int why;
        int fd = droid_app_seal(t, n, "0000000000000000000000000000000000000000000000000000000000000000", &why);
        CHECK(fd < 0 && why == DROID_APP_MISMATCH);
        close(t);
    }
    {
        char path[] = "/tmp/droid-seal-XXXXXX";
        int f = mkstemp(path);
        if (f < 0 || write(f, data, n) != (ssize_t)n) return 1;
        unlink(path);
        uint8_t d[32];
        sha256(data, n, d);
        hex_encode(d, 32, hex);
        int why = 0;
        int fd = droid_app_seal(f, n, hex, &why);
        CHECK(fd >= 0 && fd != f);
        CHECK(fd >= 0 && droid_app_sealed(fd));
        CHECK(fd >= 0 && (fcntl(fd, F_GET_SEALS) & F_SEAL_SEAL));
        /* the source rewritten afterwards: the copy keeps the checked bytes */
        CHECK(pwrite(f, "XXXX", 4, 0) == 4);
        char back[sizeof data];
        CHECK(fd >= 0 && pread(fd, back, n, 0) == (ssize_t)n && !memcmp(back, data, n));
        CHECK(fd >= 0 && write(fd, "y", 1) < 0);                 /* sealed against writes */
        CHECK(fd >= 0 && ftruncate(fd, 1) < 0);                  /* and shrinking */
        /* wrong size, uppercase hash, a size changed under us */
        CHECK(droid_app_seal(f, n - 1, hex, &why) < 0 && why == DROID_APP_ARGS);
        char up[65];
        for (int i = 0; i < 65; i++) up[i] = (char)(hex[i] >= 'a' && hex[i] <= 'f' ? hex[i] - 32 : hex[i]);
        CHECK(droid_app_seal(f, n, up, &why) < 0 && why == DROID_APP_ARGS);
        /* a memfd already sealed (admin.c's) is used as it is, after its hash is checked */
        int m = fd >= 0 ? fd : -1;
        int fd2 = m >= 0 ? droid_app_seal(m, n, hex, &why) : -1;
        CHECK(fd2 == m);
        /* a sealed memfd with other bytes than the hash: refused */
        CHECK(m >= 0 && droid_app_seal(m, n, "0000000000000000000000000000000000000000000000000000000000000000", &why) < 0 && why == DROID_APP_MISMATCH);
        /* a pipe isn't a regular file */
        int pp[2];
        CHECK(!pipe(pp) && droid_app_seal(pp[0], n, hex, &why) < 0 && why == DROID_APP_ARGS);
        close(pp[0]); close(pp[1]);
        if (fd >= 0) close(fd);
        close(f);
    }
    return 0;
}

/* a scripted loop device: each call takes the next errno from its list (0: success) */
typedef struct { const int *gf, *op, *cf; int igf, iop, icf, slept, sleeps, closed; } FakeLoop;
static int fl_next(const int *l, int *i) { int e = l[*i]; if (e != -2) (*i)++; return e; }   /* -2: repeat forever */
static int fl_get_free(void *u) { FakeLoop *f = u; int e = fl_next(f->gf, &f->igf); if (e == -2) e = f->gf[f->igf]; if (e > 0) { errno = e; return -1; } return 7; }
static int fl_open(void *u, const char *d) { FakeLoop *f = u; (void)d; int e = fl_next(f->op, &f->iop); if (e > 0) { errno = e; return -1; } return 42; }
static int fl_conf(void *u, int fd) { FakeLoop *f = u; (void)fd; int e = fl_next(f->cf, &f->icf); if (e > 0) { errno = e; return -1; } return 0; }
static void fl_close(void *u, int fd) { (void)fd; ((FakeLoop *)u)->closed++; }
static void fl_sleep(void *u, int ms) { ((FakeLoop *)u)->slept += ms; ((FakeLoop *)u)->sleeps++; }
static const DroidLoopOps fl_ops = { fl_get_free, fl_open, fl_conf, fl_close, fl_sleep };

static void t_loop(void) {
    char dev[32];
    int err;
    /* udev not settled: the node is missing twice, then there */
    static const int g1[] = { 0, 0, 0, 0 }, o1[] = { ENOENT, ENOENT, 0 }, c1[] = { 0 };
    FakeLoop f = { g1, o1, c1, 0, 0, 0, 0, 0, 0 };
    CHECK(droid_loop_acquire(&fl_ops, &f, dev, sizeof dev, &err) == 42 && !strcmp(dev, "/dev/loop7") && f.sleeps == 2 && f.slept == 30);
    /* another process took the device (EBUSY at configure), then loop-control answered EBUSY once */
    static const int g2[] = { 0, EBUSY, 0 }, o2[] = { 0, 0 }, c2[] = { EBUSY, 0 };
    FakeLoop f2 = { g2, o2, c2, 0, 0, 0, 0, 0, 0 };
    CHECK(droid_loop_acquire(&fl_ops, &f2, dev, sizeof dev, &err) == 42 && f2.closed == 1 && f2.sleeps == 2);
    /* never ready: bounded, the last errno reported, about 3 s of waiting in all */
    static const int g3[] = { 0, -2 }, o3[] = { ENXIO, ENXIO, ENXIO, ENXIO, ENXIO, ENXIO, ENXIO, ENXIO, ENXIO, ENXIO, ENXIO, ENXIO, ENXIO }, c3[] = { 0 };
    FakeLoop f3 = { g3, o3, c3, 0, 0, 0, 0, 0, 0 };
    CHECK(droid_loop_acquire(&fl_ops, &f3, dev, sizeof dev, &err) == -1 && err == ENXIO && f3.sleeps == DROID_LOOP_TRIES - 1 &&
          f3.slept >= 2000 && f3.slept <= 5000);
    /* any other error: no retry */
    static const int g4[] = { EPERM }, o4[] = { 0 }, c4[] = { 0 };
    FakeLoop f4 = { g4, o4, c4, 0, 0, 0, 0, 0, 0 };
    CHECK(droid_loop_acquire(&fl_ops, &f4, dev, sizeof dev, &err) == -1 && err == EPERM && f4.sleeps == 0);
    static const int g5[] = { 0 }, o5[] = { 0 }, c5[] = { EINVAL };
    FakeLoop f5 = { g5, o5, c5, 0, 0, 0, 0, 0, 0 };
    CHECK(droid_loop_acquire(&fl_ops, &f5, dev, sizeof dev, &err) == -1 && err == EINVAL && f5.closed == 1 && f5.sleeps == 0);
    static const char PD[] = "Character devices:\n  1 mem\n  7 vcs\n 10 misc\n\nBlock devices:\n  7 loop\n  8 sd\n";
    static const char PD2[] = "Character devices:\n  7 loop\n\nBlock devices:\n  8 sd\n259 blkext\n";
    CHECK(droid_devices_has_loop(PD, sizeof PD - 1) && !droid_devices_has_loop(PD2, sizeof PD2 - 1) && !droid_devices_has_loop("", 0));
    CHECK(droid_loop_backoff_ms(0) == 10 && droid_loop_backoff_ms(1) == 20 && droid_loop_backoff_ms(6) == 640 && droid_loop_backoff_ms(20) == 640);
}


/* The supervisor's stop handler: it only sets a flag */
static volatile sig_atomic_t test_stop_req;
static void test_on_term(int s) { (void)s; test_stop_req = 1; }

/* A child that sits in the locale seed's retries (10 tries, 3 s apart) gets SIGTERM, as at `lord-droid stop`:
 * returns 1 when it ended on that signal within 2 s, 0 when it was still running (then it is killed) */
static int seed_child_stops(int stoppable) {
    pid_t p = stoppable ? droid_fork_stoppable() : fork();
    if (p == 0) {
        for (int k = 0; k < 10; k++) sleep(3);
        _exit(1);
    }
    if (p < 0) return -1;
    struct timespec d = { 0, 100000000 };
    nanosleep(&d, NULL);                        /* the child is in its sleep */
    kill(p, SIGTERM);
    int st = 0;
    for (int i = 0; i < 20; i++) {
        if (waitpid(p, &st, WNOHANG) == p) return WIFSIGNALED(st) && WTERMSIG(st) == SIGTERM;
        nanosleep(&d, NULL);
    }
    kill(p, SIGKILL);
    waitpid(p, NULL, 0);
    return 0;
}

int main(void) {
    /* readiness: dropped while Android restarts its system services, set again once they and the launcher are back */
    CHECK(droid_ready_next(1, 1, 0, 0) == 1);
    CHECK(droid_ready_next(1, 0, 0, 0) == 0);
    CHECK(droid_ready_next(1, 0, 4242, 0) == 0);
    /* start --locale writes system_locales only when Android has no list yet */
    CHECK(droid_locales_unset("null\n", 5) == 1);
    CHECK(droid_locales_unset(" null \r\n", 9) == 1);
    CHECK(droid_locales_unset("", 0) == 1);
    CHECK(droid_locales_unset("\n", 1) == 1);
    CHECK(droid_locales_unset("es-AR\n", 6) == 0);
    CHECK(droid_locales_unset("es-AR,en-US\n", 12) == 0);
    CHECK(droid_locales_unset("nullx\n", 6) == 0);
    CHECK(droid_locales_unset("Null\n", 5) == 0);
    CHECK(droid_locales_unset("nul", 3) == 0);
    {   /* the installed image's version record (droid_image_info): what LordOS's Settings → Android shows */
        char v[64], rec[512];
        const char *sys16 = "# begin build properties\nro.build.version.sdk=36\nro.build.version.release=16\r\n"
                            "ro.lineage.device=lordos_android_x86_64\n";
        const char *prod16 = "ro.build.version.release=16\nro.lineage.version=23.2-20261208-UNOFFICIAL-lordos_android_x86_64\n"
                             "ro.lineage.build.version=23.2\n";
        CHECK(droid_prop_value(sys16, strlen(sys16), "ro.build.version.release", v, sizeof v) && !strcmp(v, "16"));
        CHECK(!droid_prop_value(sys16, strlen(sys16), "ro.build.version", v, sizeof v) && !v[0]);     /* exact key */
        CHECK(!droid_prop_value("#ro.x=1\n", 8, "ro.x", v, sizeof v));
        CHECK(!droid_prop_value("ro.x=123456\n", 12, "ro.x", v, 4));                                  /* no room */
        CHECK(!droid_prop_value("ro.x=1\0002\n", 9, "ro.x", v, sizeof v));                            /* a NUL */
        CHECK(droid_prop_value("ro.x=1", 6, "ro.x", v, sizeof v) && !strcmp(v, "1"));                /* no newline */
        CHECK(droid_image_version_ok("16") && droid_image_version_ok("24.0") && droid_image_version_ok("23.2.1"));
        const char *badv[] = { "", ".1", "1.", "1..2", "16a", "1 6", "-1", "1234567890123", "16\n", NULL };
        for (int i = 0; badv[i]; i++) CHECK(!droid_image_version_ok(badv[i]));
        int n = droid_image_info(rec, sizeof rec, sys16, strlen(sys16), prod16, strlen(prod16), 77, 2577756160ULL, 1796695211LL, 5);
        CHECK(n > 0 && (size_t)n == strlen(rec));
        CHECK(strstr(rec, "\nsystem=77 2577756160 1796695211.000000005\nandroid=16\nlineage=23.2\nbuild=20261208\n") != NULL);
        /* 17 / 24.0: the release only in the product partition */
        const char *prod17 = "ro.build.version.release=17\nro.lineage.build.version=24.0\nro.lineage.version=24.0-20261214-UNOFFICIAL-x\n";
        n = droid_image_info(rec, sizeof rec, "", 0, prod17, strlen(prod17), 1, 2, 3, 0);
        CHECK(n > 0 && strstr(rec, "android=17\nlineage=24.0\nbuild=20261214\n"));
        /* LordOS's own build number and day (ro.lordos.image.build / .date): image= and build= from them */
        const char *prod26 = "ro.build.version.release=17\nro.lineage.build.version=24.0\n"
                             "ro.lineage.version=24.0-20261219-UNOFFICIAL-x\nro.lordos.image.build=26\nro.lordos.image.date=20261221\n";
        n = droid_image_info(rec, sizeof rec, "", 0, prod26, strlen(prod26), 1, 2, 3, 0);
        CHECK(n > 0 && strstr(rec, "android=17\nimage=26\nlineage=24.0\nbuild=20261221\n"));
        const char *prod25b = "ro.build.version.release=17\nro.lordos.image.build=25b\n";
        n = droid_image_info(rec, sizeof rec, "", 0, prod25b, strlen(prod25b), 1, 2, 3, 0);
        CHECK(n > 0 && strstr(rec, "android=17\nimage=25b\n") && !strstr(rec, "lineage=") && !strstr(rec, "build="));
        /* in the system partition when the product one has none */
        n = droid_image_info(rec, sizeof rec, "ro.lordos.image.build=7\n", 24, prod17, strlen(prod17), 1, 2, 3, 0);
        CHECK(n > 0 && strstr(rec, "android=17\nimage=7\nlineage=24.0\nbuild=20261214\n"));
        CHECK(droid_image_build_ok("26") && droid_image_build_ok("25b") && droid_image_build_ok("1234567a") && droid_image_build_ok("0"));
        const char *badb[] = { "", "b25", "25B", "25bb", "25-b", "2 5", "123456789", "1234567ab", "25.1", "25\n", NULL };
        for (int i = 0; badb[i]; i++) CHECK(!droid_image_build_ok(badb[i]));
        /* a bad number or day: left out (the day falls back to LineageOS's), never copied */
        const char *prodbad = "ro.build.version.release=17\nro.lordos.image.build=26;rm\nro.lordos.image.date=2026122\n"
                              "ro.lineage.version=24.0-20261219-UNOFFICIAL-x\n";
        n = droid_image_info(rec, sizeof rec, "", 0, prodbad, strlen(prodbad), 1, 2, 3, 0);
        CHECK(n > 0 && !strstr(rec, "image=") && strstr(rec, "build=20261219\n"));
        const char *prodbad2 = "ro.build.version.release=17\nro.lordos.image.build=123456789\nro.lordos.image.date=2026122x\n";
        n = droid_image_info(rec, sizeof rec, "", 0, prodbad2, strlen(prodbad2), 1, 2, 3, 0);
        CHECK(n > 0 && !strstr(rec, "image=") && !strstr(rec, "build="));
        /* not LineageOS: only android= */
        n = droid_image_info(rec, sizeof rec, sys16, strlen(sys16), NULL, 0, 1, 2, 3, 0);
        CHECK(n > 0 && strstr(rec, "android=16\n") && !strstr(rec, "lineage=") && !strstr(rec, "build="));
        /* a date that isn't 8 digits, a version with junk: left out, never copied */
        const char *odd = "ro.build.version.release=16\nro.lineage.build.version=23.2;rm\nro.lineage.version=23.2-2026120-X\n";
        n = droid_image_info(rec, sizeof rec, odd, strlen(odd), NULL, 0, 1, 2, 3, 0);
        CHECK(n > 0 && !strstr(rec, "lineage=") && !strstr(rec, "build="));
        const char *odd2 = "ro.lineage.version=23.2-202612080-X\n";
        n = droid_image_info(rec, sizeof rec, sys16, strlen(sys16), odd2, strlen(odd2), 1, 2, 3, 0);
        CHECK(n > 0 && !strstr(rec, "build="));
        /* no Android version, a bad one, no room, a bad stamp: no record */
        CHECK(droid_image_info(rec, sizeof rec, "ro.x=1\n", 7, NULL, 0, 1, 2, 3, 0) == -1);
        CHECK(droid_image_info(rec, sizeof rec, "ro.build.version.release=Baklava\n", 33, NULL, 0, 1, 2, 3, 0) == -1);
        CHECK(droid_image_info(rec, 40, sys16, strlen(sys16), prod16, strlen(prod16), 1, 2, 3, 0) == -1);
        CHECK(droid_image_info(rec, sizeof rec, sys16, strlen(sys16), NULL, 0, 1, 2, 3, 1000000000L) == -1);
        CHECK(droid_image_info(rec, sizeof rec, sys16, strlen(sys16), NULL, 0, 1, 2, -1, 0) == -1);
    }
    {   /* the locale seed's child ends at a stop instead of sitting out its retries */
        struct sigaction sa = { .sa_handler = test_on_term }, old_term, old_int;
        sigaction(SIGTERM, &sa, &old_term);
        sigaction(SIGINT, &sa, &old_int);
        CHECK(seed_child_stops(0) == 0);        /* a plain fork keeps the flag-only handler: the bug */
        CHECK(seed_child_stops(1) == 1);
        CHECK(test_stop_req == 0);
        sigaction(SIGTERM, &old_term, NULL);
        sigaction(SIGINT, &old_int, NULL);
    }
    CHECK(droid_ready_next(0, 1, 4242, 0) == 1);
    CHECK(droid_ready_next(0, 1, 4242, 4242) == 0);       /* the old launcher, still dying */
    CHECK(droid_ready_next(0, 1, 4343, 4242) == 1);
    CHECK(droid_ready_next(0, 0, 4343, 4242) == 0);       /* launcher found but system_server not back */
    CHECK(droid_ready_next(0, 1, 0, 0) == 0);
    {   /* droid_proc_role_ok: the uids, not the self-written name, say which process is Android's */
        const uid_t B = 0x40000000u;
        char ss[256], ln[256];
        snprintf(ss, sizeof ss, "Name:\tsystem_server\nUmask:\t0077\nUid:\t%u\t%u\t%u\t%u\nGid:\t%u\t%u\t%u\t%u\n",
                 B + 1000, B + 1000, B + 1000, B + 1000, B + 1000, B + 1000, B + 1000, B + 1000);
        CHECK(droid_proc_role_ok(ss, strlen(ss), B, DROID_ROLE_SYSTEM_SERVER) == 1);
        CHECK(droid_proc_role_ok(ss, strlen(ss), B, DROID_ROLE_LAUNCHER) == 0);
        CHECK(droid_proc_role_ok(ss, strlen(ss), B + 0x100000u, DROID_ROLE_SYSTEM_SERVER) == 0);   /* another person's */
        CHECK(droid_proc_role_ok(ss, strlen("Name:\tsystem_server\nUmask:\t0077\nUid:\t"), B, DROID_ROLE_SYSTEM_SERVER) == 0);
        snprintf(ln, sizeof ln, "Name:\tx\nUid:\t%u\t%u\t%u\t%u\n", B + 10123, B + 10123, B + 10123, B + 10123);
        CHECK(droid_proc_role_ok(ln, strlen(ln), B, DROID_ROLE_LAUNCHER) == 1);
        CHECK(droid_proc_role_ok(ln, strlen(ln), B, DROID_ROLE_SYSTEM_SERVER) == 0);
        snprintf(ln, sizeof ln, "Uid:\t%u\t%u\t%u\t%u", B + 110123, B + 110123, B + 110123, B + 110123);   /* user 1, no \n */
        CHECK(droid_proc_role_ok(ln, strlen(ln), B, DROID_ROLE_LAUNCHER) == 1);
        snprintf(ln, sizeof ln, "Uid:\t%u\t%u\t%u\t%u\n", B + 2000, B + 2000, B + 2000, B + 2000);         /* shell */
        CHECK(droid_proc_role_ok(ln, strlen(ln), B, DROID_ROLE_LAUNCHER) == 0);
        snprintf(ln, sizeof ln, "Uid:\t%u\t%u\t%u\t%u\n", B + 9999, B + 9999, B + 9999, B + 9999);
        CHECK(droid_proc_role_ok(ln, strlen(ln), B, DROID_ROLE_LAUNCHER) == 0);
        snprintf(ln, sizeof ln, "Uid:\t%u\t%u\t%u\t%u\n", B + 20000, B + 20000, B + 20000, B + 20000);
        CHECK(droid_proc_role_ok(ln, strlen(ln), B, DROID_ROLE_LAUNCHER) == 0);
        snprintf(ln, sizeof ln, "Uid:\t%u\t%u\t%u\t%u\n", B + 0x100000u + 10123, B + 0x100000u + 10123,
                 B + 0x100000u + 10123, B + 0x100000u + 10123);                                         /* past the map */
        CHECK(droid_proc_role_ok(ln, strlen(ln), B, DROID_ROLE_LAUNCHER) == 0);
        snprintf(ln, sizeof ln, "Uid:\t%u\t%u\t%u\t%u\n", 10123, 10123, 10123, 10123);                  /* below base */
        CHECK(droid_proc_role_ok(ln, strlen(ln), B, DROID_ROLE_LAUNCHER) == 0);
        snprintf(ln, sizeof ln, "Uid:\t%u\t%u\t%u\t%u\n", B + 1000, B, B + 1000, B + 1000);             /* uids differ */
        CHECK(droid_proc_role_ok(ln, strlen(ln), B, DROID_ROLE_SYSTEM_SERVER) == 0);
        snprintf(ln, sizeof ln, "Uid:\t%u\t%u\t%u\n", B + 1000, B + 1000, B + 1000);                    /* three ids */
        CHECK(droid_proc_role_ok(ln, strlen(ln), B, DROID_ROLE_SYSTEM_SERVER) == 0);
        snprintf(ln, sizeof ln, "Uid:\t%u\t%u\t%u\t%u\t5\n", B + 1000, B + 1000, B + 1000, B + 1000);    /* five ids */
        CHECK(droid_proc_role_ok(ln, strlen(ln), B, DROID_ROLE_SYSTEM_SERVER) == 0);
        CHECK(droid_proc_role_ok("Uid:\t99999999999\t99999999999\t99999999999\t99999999999\n", 53, B, DROID_ROLE_SYSTEM_SERVER) == 0);
        CHECK(droid_proc_role_ok("Uid:\t-1\t-1\t-1\t-1\n", 17, B, DROID_ROLE_SYSTEM_SERVER) == 0);
        CHECK(droid_proc_role_ok("Name:\tx\n", 8, B, DROID_ROLE_SYSTEM_SERVER) == 0);
        CHECK(droid_proc_role_ok("", 0, B, DROID_ROLE_SYSTEM_SERVER) == 0);
        CHECK(droid_proc_role_ok(NULL, 10, B, DROID_ROLE_SYSTEM_SERVER) == 0);
        snprintf(ln, sizeof ln, "XUid:\t%u\t%u\t%u\t%u\n", B + 1000, B + 1000, B + 1000, B + 1000);     /* not the line's start */
        CHECK(droid_proc_role_ok(ln, strlen(ln), B, DROID_ROLE_SYSTEM_SERVER) == 0);
        snprintf(ln, sizeof ln, "Uid:\t%u\t%u\t%u\t%u\n", B + 1000, B + 1000, B + 1000, B + 1000);
        CHECK(droid_proc_role_ok(ln, strlen(ln), B, 7) == 0);
        /* droid_stale_next: the old launcher's pid is skipped for DROID_STALE_S after the drop, then forgotten */
        CHECK(droid_stale_next(4242, 100.0, 100.5) == 4242);
        CHECK(droid_stale_next(4242, 100.0, 100.0 + DROID_STALE_S - 0.1) == 4242);
        CHECK(droid_stale_next(4242, 100.0, 100.0 + DROID_STALE_S) == 0);
        CHECK(droid_stale_next(4242, 100.0, 1e6) == 0);
        CHECK(droid_stale_next(0, 100.0, 100.5) == 0);
        /* a new launcher that reuses the old host pid becomes ready once the skip has expired */
        int st = droid_stale_next(4242, 100.0, 161.0);
        CHECK(droid_ready_next(0, 1, 4242, st) == 1);
    }
    {   /* lord-droid stop's thaw first: which pause a stop must undo, and the child's thaw (never through a link) */
        char d[] = "/tmp/droid-paused-XXXXXX", p[300], q[300];
        CHECK(mkdtemp(d) != NULL);
        CHECK(droid_paused_bits(d) == 0);                               /* no files: running, not paused */
        CHECK(droid_paused_bits("/nonexistent/lordos-android-1.service") == 0);
        CHECK(droid_paused_bits(NULL) == 0);
        CHECK(droid_child_thaw(d) == -1);                               /* no child: nothing written */
        snprintf(p, sizeof p, "%s/cgroup.freeze", d);
        FILE *f = fopen(p, "w"); fputs("1\n", f); fclose(f);
        CHECK(droid_paused_bits(d) == DROID_PAUSED_UNIT);               /* frozen whole (an earlier LordOS) */
        snprintf(q, sizeof q, "%s/android", d);
        CHECK(mkdir(q, 0700) == 0);
        snprintf(q, sizeof q, "%s/android/cgroup.freeze", d);
        f = fopen(q, "w"); fputs("1\n", f); fclose(f);
        CHECK(droid_paused_bits(d) == (DROID_PAUSED_UNIT | DROID_PAUSED_CHILD));
        f = fopen(p, "w"); fputs("0\n", f); fclose(f);
        CHECK(droid_paused_bits(d) == DROID_PAUSED_CHILD);              /* LordOS's android-freeze */
        CHECK(droid_child_thaw(d) == 0);
        char ch = 0;
        f = fopen(q, "r"); CHECK(f && fread(&ch, 1, 1, f) == 1); if (f) fclose(f);
        CHECK(ch == '0');
        CHECK(droid_paused_bits(d) == 0);
        /* a linked cgroup.freeze is neither read nor written; a linked android/ is not a child */
        char t[300];
        snprintf(t, sizeof t, "%s/target", d);
        f = fopen(t, "w"); fputs("1\n", f); fclose(f);
        CHECK(unlink(q) == 0 && symlink(t, q) == 0);
        CHECK(droid_paused_bits(d) == 0);
        CHECK(droid_child_thaw(d) == -1);
        f = fopen(t, "r"); ch = 0; CHECK(f && fread(&ch, 1, 1, f) == 1); if (f) fclose(f);
        CHECK(ch == '1');                                                /* the link's target untouched */
        CHECK(unlink(q) == 0);
        snprintf(q, sizeof q, "%s/android", d);
        CHECK(rmdir(q) == 0);
        char real[300];
        snprintf(real, sizeof real, "%s/real", d);
        CHECK(mkdir(real, 0700) == 0);
        snprintf(t, sizeof t, "%s/real/cgroup.freeze", d);
        f = fopen(t, "w"); fputs("1\n", f); fclose(f);
        CHECK(symlink(real, q) == 0);
        CHECK(droid_paused_bits(d) == 0);
        CHECK(droid_child_thaw(d) == -1);
        f = fopen(t, "r"); ch = 0; CHECK(f && fread(&ch, 1, 1, f) == 1); if (f) fclose(f);
        CHECK(ch == '1');
        unlink(t); unlink(q); rmdir(real);
        /* a FIFO for cgroup.freeze: neither read nor written, and nothing waits on it */
        CHECK(mkdir(q, 0700) == 0);
        snprintf(t, sizeof t, "%s/android/cgroup.freeze", d);
        CHECK(mkfifo(t, 0600) == 0);
        CHECK(droid_paused_bits(d) == 0);
        CHECK(droid_child_thaw(d) == -1);
        unlink(t); rmdir(q); unlink(p);
        snprintf(t, sizeof t, "%s/target", d); unlink(t);
        CHECK(rmdir(d) == 0);
    }
    CHECK(droid_cgroup_owns("0::/system.slice/lordos-android-1000.service/android\n", "/sys/fs/cgroup/system.slice/lordos-android-1000.service/android"));
    CHECK(droid_cgroup_owns("0::/system.slice/lordos-android-1000.service/android/x\n", "/sys/fs/cgroup/system.slice/lordos-android-1000.service/android"));
    CHECK(droid_cgroup_owns("0::/system.slice/lordos-android-1000.service\n", "/sys/fs/cgroup/system.slice/lordos-android-1000.service/android"));
    CHECK(!droid_cgroup_owns("0::/system.slice/lordos-android-10000.service/android\n", "/sys/fs/cgroup/system.slice/lordos-android-1000.service/android"));
    CHECK(!droid_cgroup_owns("0::/user.slice/x\n", "/sys/fs/cgroup/system.slice/lordos-android-1000.service/android"));
    CHECK(!droid_cgroup_owns("1:name=systemd:/system.slice/lordos-android-1000.service/android\n", "/sys/fs/cgroup/system.slice/lordos-android-1000.service/android"));
    CHECK(!droid_cgroup_owns("0::/system.slice/lordos-android-1000.service/android\n", "android"));
    CHECK(!droid_cgroup_owns("0::/a\n", "/sys/fs/cgroup/android"));
    CHECK(!droid_cgroup_owns("0::/system.slice/lordos-android-1000.service/android\n", "/system.slice/lordos-android-1000.service/android"));
    CHECK(!droid_cgroup_owns("0::/system.slice/lordos-android-1000.service/android\n", "/sys/fs/cgroupx/system.slice/lordos-android-1000.service/android"));
    CHECK(!droid_cgroup_owns("0::/\n", "/sys/fs/cgroup"));
    if (seal_tests()) fails++;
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
    CHECK(!strstr(b, "gralloc.gbm.device"));
    CHECK(strstr(b, "waydroid.stub_sensors_hal=1\n"));        /* no sensors bridge: Android's stub HAL */
    c.sensors = 1;
    CHECK(droid_props(b, sizeof b, &c) > 0 && strstr(b, "waydroid.stub_sensors_hal=0\n"));
    c.sensors = 0;
    /* M1: the microG gate is always written, 0 unless the person's choice says on, and only one line of it */
    CHECK(droid_props(b, sizeof b, &c) > 0 && strstr(b, "\nro.lordos.microg=0\n") && !strstr(b, "ro.lordos.microg=1"));
    c.microg = 1;
    CHECK(droid_props(b, sizeof b, &c) > 0 && strstr(b, "\nro.lordos.microg=1\n") && !strstr(b, "ro.lordos.microg=0"));
    { const char *f = strstr(b, "ro.lordos.microg"); CHECK(f && !strstr(f + 1, "ro.lordos.microg")); }
    c.microg = 0;
    /* B12: the person's language and time zone as boot properties, only when given */
    CHECK(droid_props(b, sizeof b, &c) > 0 && !strstr(b, "persist.sys.locale") && !strstr(b, "persist.sys.timezone"));
    snprintf(c.locale, sizeof c.locale, "es-AR");
    snprintf(c.tz, sizeof c.tz, "America/Argentina/Buenos_Aires");
    CHECK(droid_props(b, sizeof b, &c) > 0 && strstr(b, "\npersist.sys.locale=es-AR\n")
          && strstr(b, "\npersist.sys.timezone=America/Argentina/Buenos_Aires\n"));
    c.locale[0] = c.tz[0] = 0;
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
    strcpy(c.render, "renderD129"); c.multiwin = 1;
    CHECK(droid_props(b, sizeof b, &c) > 0);
    CHECK(strstr(b, "ro.hardware.gralloc=minigbm_gbm_mesa\n") && strstr(b, "ro.hardware.egl=mesa\n"));
    CHECK(strstr(b, "gralloc.gbm.device=/dev/dri/renderD129\n") && strstr(b, "multi_windows=true\n"));
    CHECK(!strstr(b, "ro.hardware.vulkan="));
    strcpy(c.gralloc, "gbm"); strcpy(c.vulkan, "radeon");
    CHECK(droid_props(b, sizeof b, &c) > 0);
    CHECK(strstr(b, "ro.hardware.gralloc=gbm\n") && strstr(b, "ro.hardware.vulkan=radeon\n"));
    strcpy(c.gralloc, "../x");                       /* never written as is */
    CHECK(droid_props(b, sizeof b, &c) > 0 && strstr(b, "ro.hardware.gralloc=minigbm_gbm_mesa\n"));
    strcpy(c.render, "card0");                       /* not a render node: software rendering */
    CHECK(droid_props(b, sizeof b, &c) > 0 && strstr(b, "ro.hardware.egl=swiftshader\n") && !strstr(b, "/dev/dri"));
    strcpy(c.render, "renderD128");
    CHECK(droid_props(b, 64, &c) < 0);
    /* render nodes: only renderD128..255 with device 226:<same number>; never card*, controlD*, accel */
    CHECK(droid_render_name_ok("renderD128") && droid_render_name_ok("renderD255"));
    CHECK(!droid_render_name_ok("renderD127") && !droid_render_name_ok("renderD256"));
    CHECK(!droid_render_name_ok("renderD0128") && !droid_render_name_ok("renderD12") && !droid_render_name_ok("renderD"));
    CHECK(!droid_render_name_ok("card0") && !droid_render_name_ok("card1") && !droid_render_name_ok("controlD64"));
    CHECK(!droid_render_name_ok("renderD128/") && !droid_render_name_ok("../renderD128") && !droid_render_name_ok(NULL));
    CHECK(!droid_render_name_ok("renderD12a") && !droid_render_name_ok("renderD+28") && !droid_render_name_ok("renderD 128"));
    CHECK(droid_render_dev_ok("renderD129", 226, 129));
    CHECK(!droid_render_dev_ok("renderD129", 226, 1));     /* a card's minor behind a render name */
    CHECK(!droid_render_dev_ok("renderD129", 226, 128));
    CHECK(!droid_render_dev_ok("renderD129", 261, 129));   /* accel or anything else */
    CHECK(!droid_render_dev_ok("card1", 226, 1));
    CHECK(droid_vulkan_for_driver("amdgpu") && !strcmp(droid_vulkan_for_driver("amdgpu"), "radeon"));
    CHECK(droid_vulkan_for_driver("i915") && !strcmp(droid_vulkan_for_driver("i915"), "intel"));
    CHECK(!droid_vulkan_for_driver("nvidia") && !droid_vulkan_for_driver(NULL) && !droid_vulkan_for_driver("radeon"));
    CHECK(droid_gralloc_ok("gbm") && droid_gralloc_ok("minigbm_gbm_mesa") && !droid_gralloc_ok("default") && !droid_gralloc_ok(NULL));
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
    /* pasta finds the container's namespaces only at /proc/<pid>/ns/{user,net}: Debian's AppArmor profile for pasta
     * refuses any path of ours (up to 0.0.4: /run/lordos-android/<uid>/ns, and Android had no network) */
    {
        char np[64];
        CHECK(!droid_pasta_ns(np, sizeof np, 4321, "user") && !strcmp(np, "/proc/4321/ns/user"));
        CHECK(!droid_pasta_ns(np, sizeof np, 4321, "net") && !strcmp(np, "/proc/4321/ns/net"));
        CHECK(droid_pasta_ns(np, sizeof np, 4321, "mnt") && droid_pasta_ns(np, sizeof np, 4321, "../exe"));
        CHECK(droid_pasta_ns(np, sizeof np, 1, "net") && droid_pasta_ns(np, sizeof np, -1, "net"));   /* never the host's init */
        CHECK(droid_pasta_ns(np, 10, 4321, "net") && droid_pasta_ns(np, sizeof np, 4321, NULL));
    }
    /* pasta: the gateway is not the host's loopback; DNS only through the forwarded address (F1) */
    {
        const char *pa[DROID_PASTA_ARGS];
        int pn = droid_pasta_argv(pa, DROID_PASTA_ARGS, "1073741824:1073741824", "/proc/4321/ns/user", "/proc/4321/ns/net");
        CHECK(pn > 0 && pa[pn] == NULL && !strcmp(pa[0], "pasta"));
        int nogw = 0, hostlo = 0, dnsfw = 0, ports = 0, ns = 0;
        for (int i = 0; i < pn; i++) {
            if (!strcmp(pa[i], "--no-map-gw")) nogw++;
            if (i + 1 < pn && !strcmp(pa[i], "--map-host-loopback") && !strcmp(pa[i + 1], "none")) hostlo++;
            if (i + 1 < pn && !strcmp(pa[i], "--dns-forward") && !strcmp(pa[i + 1], DROID_DNS_ADDR)) dnsfw++;
            if (i + 1 < pn && (!strcmp(pa[i], "-t") || !strcmp(pa[i], "-u") || !strcmp(pa[i], "-T") || !strcmp(pa[i], "-U")))
                ports += !strcmp(pa[i + 1], "none");
            if (i + 1 < pn && !strcmp(pa[i], "--netns") && !strcmp(pa[i + 1], "/proc/4321/ns/net")) ns++;
            CHECK(strcmp(pa[i], "--map-gw") && strcmp(pa[i], "--dns") && strcmp(pa[i], "-D") && strcmp(pa[i], "--map-guest-addr"));
        }
        CHECK(nogw == 1 && hostlo == 1 && dnsfw == 1 && ports == 4 && ns == 1);
        CHECK(droid_pasta_argv(pa, 5, "a", "b", "c") < 0);
        CHECK(droid_pasta_argv(pa, DROID_PASTA_ARGS, "", "b", "c") < 0);
        CHECK(droid_pasta_argv(pa, DROID_PASTA_ARGS, "a", NULL, "c") < 0);
    }
    /* mount propagation: the container's mounts must all be private before Android runs (the gate), and what is
     * left on the host under the person's directories is found by mount point */
    {
        /* the leak seen on the test VM: /data bound from the host's / and still in its peer group */
        const char *leak = "617 607 8:3 /var/lib/lordos/android/1000/data /data rw,relatime shared:1 - ext4 /dev/sda3 rw\n";
        const char *slave = "70 68 0:25 / /run rw,nosuid master:5 - tmpfs tmpfs rw\n";
        const char *both = "71 68 0:25 / /run rw shared:9 master:5 propagate_from:2 - tmpfs tmpfs rw\n";
        const char *priv = "607 68 7:0 / / ro,nodev,relatime,idmapped - ext4 /dev/loop0 ro\n";
        const char *unb = "72 68 0:40 / /x rw unbindable - tmpfs tmpfs rw\n";
        const char *fake = "73 68 0:40 / /shared:1 rw - tmpfs shared:1 rw\n";     /* the word elsewhere on the line */
        CHECK(droid_mountinfo_propagates(leak) == 1);
        CHECK(droid_mountinfo_propagates(slave) == 1);
        CHECK(droid_mountinfo_propagates(both) == 1);
        CHECK(droid_mountinfo_propagates(priv) == 0);
        CHECK(droid_mountinfo_propagates(unb) == 0);
        CHECK(droid_mountinfo_propagates(fake) == 0);
        CHECK(droid_mountinfo_propagates("1 2 3:4 / /x rw shared:1\n") == -1);   /* no separator: malformed */
        CHECK(droid_mountinfo_propagates("1 2 3:4\n") == -1);
        CHECK(droid_mountinfo_propagates("") == -1);
        CHECK(droid_mountinfo_propagates(NULL) == -1);
        char mp[64];
        CHECK(!droid_mountinfo_point(leak, mp, sizeof mp) && !strcmp(mp, "/data"));
        CHECK(!droid_mountinfo_point("5 1 8:3 / /var/lib/lordos/android/1000/data/user/0 rw shared:1 - ext4 x rw\n",
                                     mp, sizeof mp) && !strcmp(mp, "/var/lib/lordos/android/1000/data/user/0"));
        CHECK(!droid_mountinfo_point("5 1 8:3 / /a\\040b\\134c rw - ext4 x rw\n", mp, sizeof mp) && !strcmp(mp, "/a b\\c"));
        CHECK(droid_mountinfo_point("5 1 8:3 / /a\\000b rw - ext4 x rw\n", mp, sizeof mp) < 0);     /* NUL */
        CHECK(droid_mountinfo_point("5 1 8:3 / /a\\09 rw - ext4 x rw\n", mp, sizeof mp) < 0);       /* bad escape */
        CHECK(droid_mountinfo_point("5 1 8:3 / rel rw - ext4 x rw\n", mp, sizeof mp) < 0);
        CHECK(droid_mountinfo_point("5 1 8:3 / /0123456789 rw - ext4 x rw\n", mp, 8) < 0);            /* too long */
        const char *d = "/var/lib/lordos/android/1000/data";
        CHECK(droid_path_beneath("/var/lib/lordos/android/1000/data", d));
        CHECK(droid_path_beneath("/var/lib/lordos/android/1000/data/user/0", d));
        CHECK(!droid_path_beneath("/var/lib/lordos/android/1000/database", d));
        CHECK(!droid_path_beneath("/var/lib/lordos/android/1000", d));
        CHECK(!droid_path_beneath("/var/lib/lordos/android/1000/data/../x", d));
        CHECK(!droid_path_beneath("/var/lib/lordos/android/1000/data/x/..", d));
        CHECK(droid_path_beneath("/var/lib/lordos/android/1000/data/..x", d));
        CHECK(!droid_path_beneath("/x", "/"));
        CHECK(!droid_path_beneath("/x/", "/x/"));
        CHECK(!droid_path_beneath("/x", NULL) && !droid_path_beneath(NULL, "/x"));
    }
    {   /* the shared folder's idmapped bind: only the person's ids, to base + media_rw; never root */
        char l[64];
        uid_t base = droid_map_base(1000);
        CHECK(droid_shared_map_line(l, sizeof l, 1000, base, 10068) > 0 && !strcmp(l, "1000 1073751892 1\n"));
        /* the gid line: the person's gid to MediaProvider's gid, which is its uid (an app's primary group) */
        CHECK(droid_shared_map_line(l, sizeof l, 1000, base, 10072) > 0 && !strcmp(l, "1000 1073751896 1\n"));
        CHECK(droid_shared_map_line(l, sizeof l, 1000, base, DROID_AID_MEDIA_RW) > 0 && !strcmp(l, "1000 1073742847 1\n"));
        CHECK(droid_shared_map_line(l, sizeof l, 100, droid_map_base(1001), DROID_AID_MEDIA_RW) > 0 &&
              !strcmp(l, "100 1074791423 1\n"));                       /* a shared primary group: still one id */
        CHECK(droid_shared_map_line(l, sizeof l, 0, base, 10068) < 0);                 /* never the host's root */
        CHECK(droid_shared_map_line(l, sizeof l, 1000, base, 0) < 0);                  /* never Android's root */
        CHECK(droid_shared_map_line(l, sizeof l, 1000, base, DROID_MAP_COUNT) < 0);
        CHECK(droid_shared_map_line(l, sizeof l, 1000, (uid_t)-1, 10068) < 0);
        CHECK(droid_shared_map_line(l, 8, 1000, base, 10068) < 0);
        CHECK(droid_shared_map_line(NULL, 8, 1000, base, 10068) < 0);
        /* packages.list: MediaProvider's line, strictly */
        static const char pl[] =
            "com.android.shell 2000 0 /data/user_de/0/com.android.shell platform:privapp none 0 36 1 @system\n"
            "com.android.providers.media.module 10068 0 /data/user/0/com.android.providers.media.module "
            "media:privapp:targetSdkVersion=36:partition=system 3007 0 36 1 @system\n"
            "com.android.providers.media.modulex 10099 0 /data/user/0/x default 0 36 1 @system\n";
        unsigned long u = 0;
        CHECK(!droid_pkglist_uid(pl, sizeof pl - 1, DROID_MEDIA_PKG, &u) && u == 10068);
        CHECK(droid_pkglist_uid(pl, 100, DROID_MEDIA_PKG, &u) < 0);                    /* missing line */
        CHECK(droid_pkglist_uid("com.android.providers.media.module 1023 0 /x y 0 36 1 @system\n", strlen("com.android.providers.media.module 1023 0 /x y 0 36 1 @system\n"), DROID_MEDIA_PKG, &u) < 0);
        CHECK(droid_pkglist_uid("com.android.providers.media.module 9999 0 /x y\n", strlen("com.android.providers.media.module 9999 0 /x y\n"), DROID_MEDIA_PKG, &u) < 0);
        CHECK(droid_pkglist_uid("com.android.providers.media.module 20000 0 /x y\n", strlen("com.android.providers.media.module 20000 0 /x y\n"), DROID_MEDIA_PKG, &u) < 0);
        static const char *const bad[] = {
            "com.android.providers.media.module  10068 0 /x\n",          /* two spaces */
            "com.android.providers.media.module 10068\n",                /* nothing after the uid */
            "com.android.providers.media.module 1006x 0 /x\n",
            "com.android.providers.media.module -10068 0 /x\n",
            "com.android.providers.media.module 010068 0 /x\n",
            "com.android.providers.media.module 1006800000 0 /x\n",
            "com.android.providers.media.module\t10068 0 /x\n",
            "com.android.providers.media.module 10068 0 /x\ncom.android.providers.media.module 10069 0 /y\n",   /* twice */
        };
        for (size_t i = 0; i < sizeof bad / sizeof *bad; i++) CHECK(droid_pkglist_uid(bad[i], strlen(bad[i]), DROID_MEDIA_PKG, &u) < 0);
        static const char nul[] = "com.android.providers.media.module 10068 0 /x\0\n";
        CHECK(droid_pkglist_uid(nul, sizeof nul - 1, DROID_MEDIA_PKG, &u) < 0);
        CHECK(!droid_pkglist_uid("com.android.providers.media.module 19999 0 /x", 45, DROID_MEDIA_PKG, &u) && u == 19999);
        CHECK(droid_pkglist_uid(NULL, 0, DROID_MEDIA_PKG, &u) < 0 && droid_pkglist_uid(pl, sizeof pl - 1, "", &u) < 0);
        unsigned long long a = droid_shared_attr();
        CHECK((a & MOUNT_ATTR_IDMAP) && (a & MOUNT_ATTR_NOSUID) && (a & MOUNT_ATTR_NODEV) && (a & MOUNT_ATTR_NOEXEC));
        CHECK(!(a & MOUNT_ATTR_RDONLY));                                    /* Android may write there */
        CHECK(droid_shared_state_ok("on") && droid_shared_state_ok("off limit") && droid_shared_state_ok("off refused") &&
              droid_shared_state_ok("off mapfail"));
        CHECK(droid_shared_state_ok("on readonly"));                     /* the person's group is shared */
        /* QA 2026-12-13 B3, B4: the first boot's own word, and a bind that went away while Android runs */
        CHECK(droid_shared_state_ok("off firstboot") && droid_shared_state_ok("off lost"));
        CHECK(!droid_shared_state_ok("off firstboot ") && !droid_shared_state_ok("off lost\n") && !droid_shared_state_ok("on lost"));
        CHECK(strlen("off firstboot") < 16);                             /* LordOS reads it into char[16] */
        CHECK(!strcmp(droid_shared_nomap_why(0), "firstboot") && !strcmp(droid_shared_nomap_why(1), "mapfail"));
        CHECK(droid_shared_lost("on", 1, 391, 391) == 1);               /* the folder is on its parent's mount: unmounted */
        CHECK(droid_shared_lost("on", 1, 391, 392) == 0);               /* still its own mount */
        CHECK(droid_shared_lost("on readonly", 1, 391, 391) == 1 && droid_shared_lost("on readonly", 1, 391, 392) == 0);
        CHECK(droid_shared_lost("on", 0, 391, 0) == 1);                 /* the folder itself is gone */
        CHECK(droid_shared_lost("on", 1, 0, 0) == 1);                   /* opened, no mount ids: never counted as up */
        CHECK(droid_shared_lost("off mapfail", 1, 391, 391) == 0 && droid_shared_lost("off firstboot", 0, 0, 0) == 0 &&
              droid_shared_lost("off lost", 1, 391, 391) == 0);          /* never up: nothing to lose, and told once */
        CHECK(droid_shared_lost("", 0, 0, 0) == 0 && droid_shared_lost(NULL, 0, 0, 0) == 0 && droid_shared_lost("online", 1, 1, 1) == 0);
        CHECK(!droid_shared_state_ok("on read") && !droid_shared_state_ok("on readonly ") && !droid_shared_state_ok("off readonly"));
        CHECK(!droid_shared_state_ok("") && !droid_shared_state_ok("off") && !droid_shared_state_ok("on ") &&
              !droid_shared_state_ok("off other") && !droid_shared_state_ok(NULL));
        CHECK(droid_shared_dir_ok(S_IFDIR | 0700, 1000, 1000));
        CHECK(!droid_shared_dir_ok(S_IFDIR | 0755, 1000, 1000));            /* exactly 0700 (the opener sets it) */
        CHECK(!droid_shared_dir_ok(S_IFDIR | 0700, 1001, 1000));            /* someone else's */
        CHECK(!droid_shared_dir_ok(S_IFDIR | 0700, 0, 1000));
        CHECK(!droid_shared_dir_ok(S_IFDIR | 0770, 1000, 1000));
        CHECK(!droid_shared_dir_ok(S_IFDIR | 02700, 1000, 1000));
        CHECK(!droid_shared_dir_ok(S_IFDIR | 0500, 1000, 1000));
        CHECK(!droid_shared_dir_ok(S_IFLNK | 0700, 1000, 1000));
        CHECK(!droid_shared_dir_ok(S_IFREG | 0700, 1000, 1000));
        /* the primary group: mapped only when it is the person's alone */
        const char *const none[] = { NULL };
        const char *const self[] = { "ana", NULL };
        const char *const others[] = { "ana", "bob", NULL };
        DroidPwEnt only_ana[] = { { 1000, 1000 }, { 1001, 1001 } };
        DroidPwEnt users_grp[] = { { 1000, 100 }, { 1001, 100 } };
        CHECK(droid_gid_private(1000, 1000, "ana", none, only_ana, 2));
        CHECK(droid_gid_private(1000, 1000, "ana", self, only_ana, 2));
        CHECK(droid_gid_private(1000, 1000, "ana", NULL, NULL, 0));
        CHECK(!droid_gid_private(1000, 1000, "ana", others, only_ana, 2));  /* another member */
        CHECK(!droid_gid_private(100, 1000, "ana", none, users_grp, 2));     /* another account's primary group */
        CHECK(droid_gid_private(100, 1000, "ana", none, users_grp, 1));
        CHECK(!droid_gid_private(0, 1000, "ana", none, NULL, 0));
        CHECK(!strcmp(DROID_SHARED_IN, "media/0/LordOS"));
    }
    {   /* app install | remove (appinst.c) */
        unsigned long long v = 0;
        CHECK(droid_app_pkg_ok("org.example.hello"));
        CHECK(droid_app_pkg_ok("a.b"));
        CHECK(droid_app_pkg_ok("Org.Ex_1.z9"));
        CHECK(!droid_app_pkg_ok("hello"));                 /* one segment */
        CHECK(!droid_app_pkg_ok("android"));
        CHECK(!droid_app_pkg_ok("org..x"));
        CHECK(!droid_app_pkg_ok(".org.x"));
        CHECK(!droid_app_pkg_ok("org.x."));
        CHECK(!droid_app_pkg_ok("org.1x"));
        CHECK(!droid_app_pkg_ok("org.x;rm"));
        CHECK(!droid_app_pkg_ok("org.x y"));
        CHECK(!droid_app_pkg_ok("org.x\n"));
        CHECK(!droid_app_pkg_ok("-i.x"));
        CHECK(!droid_app_pkg_ok(""));
        CHECK(!droid_app_pkg_ok(NULL));
        char longp[260];
        memset(longp, 'a', sizeof longp);
        longp[1] = '.';
        longp[200] = 0;
        CHECK(droid_app_pkg_ok(longp));
        longp[200] = 'a';
        longp[201] = 0;
        CHECK(!droid_app_pkg_ok(longp));                   /* 201 bytes */
        CHECK(!droid_app_num("1", 100, &v) && v == 1);
        CHECK(!droid_app_num("9223372036854775807", 9223372036854775807ull, &v) && v == 9223372036854775807ull);
        CHECK(droid_app_num("9223372036854775808", 9223372036854775807ull, &v));
        CHECK(droid_app_num("18446744073709551616", 18446744073709551615ull, &v));
        CHECK(!droid_app_num("2147483648", DROID_APP_SIZE_MAX, &v) && v == 2147483648ull);
        CHECK(droid_app_num("2147483649", DROID_APP_SIZE_MAX, &v));
        CHECK(droid_app_num("0", 100, &v));
        CHECK(droid_app_num("01", 100, &v));
        CHECK(droid_app_num("-1", 100, &v));
        CHECK(droid_app_num("+1", 100, &v));
        CHECK(droid_app_num("1 ", 100, &v));
        CHECK(droid_app_num("", 100, &v));
        CHECK(droid_app_num("0x10", 100, &v));
        CHECK(droid_app_removable("org.example.hello"));
        CHECK(droid_app_removable("androidx.example"));
        CHECK(!droid_app_removable("com.android.settings"));
        CHECK(droid_app_removable("com.android.vending"));          /* microG Companion: the one exception */
        CHECK(!droid_app_removable("com.android.vendingx") && !droid_app_removable("com.android.vending.x"));
        CHECK(!droid_app_removable("org.lineageos.jelly"));
        CHECK(!droid_app_removable("org.lordos.home"));
        CHECK(!droid_app_removable("android"));
        CHECK(!droid_app_removable("org.x;y"));
        CHECK(droid_app_removable("com.androidx.y"));      /* only the "com.android." namespace */
        CHECK(droid_pm_status("Success\n") == 0);
        CHECK(droid_pm_status("Performing Streamed Install\r\nSuccess\r\n") == 0);
        CHECK(droid_pm_status("Failure [INSTALL_FAILED_UPDATE_INCOMPATIBLE: signatures do not match]\n") == 1);
        CHECK(droid_pm_status("Success\nFailure [X]\n") == 1);
        CHECK(droid_pm_status("Error: Unknown option: -i\n") == 1);
        CHECK(droid_pm_status("") == -1);
        CHECK(droid_pm_status("Successful\n") == -1);
        CHECK(droid_pm_status("cmd: Can't find service: package\n") == -1);
        CHECK(droid_pkg_version("package:org.a.b versionCode:12\n", "org.a.b", &v) == 1 && v == 12);
        CHECK(droid_pkg_version("package:org.a.bc versionCode:123\npackage:org.a.b versionCode:12\n", "org.a.b", &v) == 1 && v == 12);
        CHECK(droid_pkg_version("package:org.a.bc versionCode:123\n", "org.a.b", &v) == 0);
        CHECK(droid_pkg_version("", "org.a.b", &v) == 0);
        CHECK(droid_pkg_version("package:org.a.b versionCode:4294967301\n", "org.a.b", &v) == 1 && v == 4294967301ull);
        CHECK(droid_pkg_version("package:org.a.b versionCode:12\npackage:org.a.b versionCode:13\n", "org.a.b", &v) == -1);
        CHECK(droid_pkg_version("package:org.a.b versionCode:12x\n", "org.a.b", &v) == -1);
        CHECK(droid_pkg_version("package:org.a.b versionCode:012\n", "org.a.b", &v) == -1);
        CHECK(droid_pkg_version("package:org.a.b\n", "org.a.b", &v) == -1);
        CHECK(droid_pkg_version("Exception occurred\n", "org.a.b", &v) == -1);
        CHECK(droid_pkg_version("package:org.a.b versionCode:12 uid:10050\n", "org.a.b", &v) == -1);
        CHECK(droid_pkg_listed("package:org.a.b\n", "org.a.b") == 1);
        CHECK(droid_pkg_listed("package:org.a.bc\npackage:xorg.a.b\n", "org.a.b") == 0);
        CHECK(droid_pkg_listed("", "org.a.b") == 0);
        CHECK(droid_pkg_listed("\n", "org.a.b") == 0);
        CHECK(droid_pkg_listed("Error: no service\n", "org.a.b") == -1);
        CHECK(droid_pkg_listed("package:org.a.b versionCode:1\n", "org.a.b") == -1);
        char sb[256];
        const char *s0 = "pid=9\nlauncher_s=1.00\nshared=on\n";
        CHECK(droid_state_busy(s0, strlen(s0), 1, sb, sizeof sb) > 0 && !strcmp(sb, "pid=9\nlauncher_s=1.00\nshared=on\nbusy=install\n"));
        const char *s1 = "pid=9\nbusy=install\nshared=on\nbusy=install";
        CHECK(droid_state_busy(s1, strlen(s1), 1, sb, sizeof sb) > 0 && !strcmp(sb, "pid=9\nshared=on\nbusy=install\n"));
        CHECK(droid_state_busy(s1, strlen(s1), 0, sb, sizeof sb) > 0 && !strcmp(sb, "pid=9\nshared=on\n"));
        CHECK(droid_state_busy("", 0, 0, sb, sizeof sb) == 0 && !sb[0]);
        CHECK(droid_state_busy(s0, strlen(s0), 1, sb, 20) == -1);
        /* launch_failed= (C-1: the launched app's process gone right after its window) */
        CHECK(droid_launchfail_ok("org.videolan.vlc 1765689712"));
        CHECK(droid_launchfail_ok("a.b 1"));
        CHECK(!droid_launchfail_ok("org.videolan.vlc"));
        CHECK(!droid_launchfail_ok("org.videolan.vlc "));
        CHECK(!droid_launchfail_ok(" 12"));
        CHECK(!droid_launchfail_ok("vlc 12"));
        CHECK(!droid_launchfail_ok("org.a.b 12x"));
        CHECK(!droid_launchfail_ok("org.a.b 1234567890123"));
        CHECK(!droid_launchfail_ok("org.a.b 12 3"));
        CHECK(!droid_launchfail_ok("org.a.b\n12"));
        CHECK(!droid_launchfail_ok(NULL));
        const char *s2 = "pid=9\nlaunch_failed=org.a.b 5\nbusy=install\n";
        CHECK(droid_state_launchfail(s2, strlen(s2), "org.c.d 7", sb, sizeof sb) > 0 && !strcmp(sb, "pid=9\nbusy=install\nlaunch_failed=org.c.d 7\n"));
        CHECK(droid_state_launchfail(s2, strlen(s2), NULL, sb, sizeof sb) > 0 && !strcmp(sb, "pid=9\nbusy=install\n"));
        CHECK(droid_state_launchfail(s0, strlen(s0), "org.c.d 7", sb, 30) == -1);
        CHECK(droid_state_launchfail("", 0, NULL, sb, sizeof sb) == 0 && !sb[0]);
        {
            char rd[] = "/tmp/droid-lf-XXXXXX", fp[64], lv[64];
            CHECK(mkdtemp(rd) != NULL);
            snprintf(fp, sizeof fp, "%s/%s", rd, DROID_LAUNCH_FAIL_FILE);
            CHECK(!droid_launchfail_marker(rd, lv, sizeof lv));
            FILE *lf = fopen(fp, "w");
            if (lf) { fputs("org.videolan.vlc 1765689712\n", lf); fclose(lf); }
            CHECK(droid_launchfail_marker(rd, lv, sizeof lv) && !strcmp(lv, "org.videolan.vlc 1765689712"));
            CHECK(!droid_launchfail_marker(rd, lv, 10));
            lf = fopen(fp, "w");
            if (lf) { fputs("org.videolan.vlc; rm -rf / 1\n", lf); fclose(lf); }
            CHECK(!droid_launchfail_marker(rd, lv, sizeof lv));
            unlink(fp);
            rmdir(rd);
        }
        const char *av[24];
        CHECK(droid_app_argv(DROID_APP_STEP_INSTALL, "42", "1000", av, 24) == 11);
        CHECK(!strcmp(av[0], "/usr/bin/nsenter") && !strcmp(av[2], "42") && !strcmp(av[3], "-a") &&
              !strcmp(av[4], "/system/bin/cmd") && !strcmp(av[5], "package") && !strcmp(av[6], "install") &&
              !strcmp(av[7], "-S") && !strcmp(av[8], "1000") && !strcmp(av[9], "-i") && !strcmp(av[10], "org.lordos.store") && !av[11]);
        CHECK(droid_app_argv(DROID_APP_STEP_VERSION, "42", "org.a.b", av, 24) == 10 && !strcmp(av[8], "--show-versioncode") && !strcmp(av[9], "org.a.b"));
        CHECK(droid_app_argv(DROID_APP_STEP_SYSTEM, "42", "org.a.b", av, 24) == 10 && !strcmp(av[8], "-s"));
        CHECK(droid_app_argv(DROID_APP_STEP_LISTED, "42", "org.a.b", av, 24) == 9 && !strcmp(av[8], "org.a.b"));
        CHECK(droid_app_argv(DROID_APP_STEP_UNINSTALL, "42", "org.a.b", av, 24) == 8 && !strcmp(av[6], "uninstall"));
        CHECK(droid_app_argv(99, "42", "x", av, 24) == -1);
        CHECK(droid_app_argv(DROID_APP_STEP_INSTALL, "42", "1", av, 8) == -1);
        for (int stp = 0; stp <= DROID_APP_STEP_UNINSTALL; stp++) {      /* never a shell */
            int k = droid_app_argv(stp, "42", "org.a.b", av, 24);
            for (int j = 0; j < k; j++) CHECK(!strstr(av[j], "/sh") && strcmp(av[j], "-c"));
        }
        /* the busy marker and the state lock */
        char dir[] = "/tmp/droid-test-XXXXXX";
        if (mkdtemp(dir)) {
            char bp[128];
            CHECK(!droid_busy_marker(dir));
            snprintf(bp, sizeof bp, "%s/busy", dir);
            FILE *f = fopen(bp, "w");
            if (f) { fputs("install\n", f); fclose(f); }
            CHECK(droid_busy_marker(dir));
            f = fopen(bp, "w");
            if (f) { fputs("rm -rf\n", f); fclose(f); }
            CHECK(!droid_busy_marker(dir));
            unlink(bp);
            int lk = droid_state_lock(dir);
            CHECK(lk >= 0);
            if (lk >= 0) close(lk);
            snprintf(bp, sizeof bp, "%s/state.lock", dir);
            unlink(bp);
            rmdir(dir);
        }
    }
    if (fails) return 1;
    t_loop();
    if (fails) return 1;
    puts("droid-test: ok");
    return 0;
}
