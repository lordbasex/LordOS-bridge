/* droid.c — see droid.h. */
#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif
#include "droid.h"
#include "../fdroid/fdindex.h"

#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

/* where waydroid and adb are (a test build points it at store/tests/fakebin) */
#ifndef LB_DROID_BIN_DIR
#define LB_DROID_BIN_DIR "/usr/bin"
#endif

#define WHY(...) do { if (why && why_n) snprintf(why, why_n, __VA_ARGS__); return -1; } while (0)

/* Runs argv (argv[0] a fixed program name in LB_DROID_BIN_DIR), stdout+stderr into out (cap bytes, 0-ended).
 * → exit status, or -1 when it couldn't start, -2 on timeout. */
static int run(char *const argv[], char *out, size_t cap, int timeout_s) {
    int p[2];
    if (pipe2(p, O_CLOEXEC)) return -1;
    pid_t pid = fork();
    if (pid < 0) { close(p[0]); close(p[1]); return -1; }
    if (!pid) {
        dup2(p[1], 1);
        dup2(p[1], 2);
        int nul = open("/dev/null", O_RDONLY);
        if (nul >= 0) dup2(nul, 0);
        static char env_path[] = "PATH=/usr/bin:/bin";
        char *envp[6];
        int n = 0;
        envp[n++] = env_path;
        static char home[512], xdg[512], dbus[512];
        const char *h = getenv("HOME"), *x = getenv("XDG_RUNTIME_DIR"), *d = getenv("DBUS_SESSION_BUS_ADDRESS");
        if (h && snprintf(home, sizeof home, "HOME=%s", h) < (int)sizeof home) envp[n++] = home;
        if (x && snprintf(xdg, sizeof xdg, "XDG_RUNTIME_DIR=%s", x) < (int)sizeof xdg) envp[n++] = xdg;
        if (d && snprintf(dbus, sizeof dbus, "DBUS_SESSION_BUS_ADDRESS=%s", d) < (int)sizeof dbus) envp[n++] = dbus;
        envp[n] = NULL;
        char prog[256];
        snprintf(prog, sizeof prog, "%s/%s", LB_DROID_BIN_DIR, argv[0]);
        execve(prog, argv, envp);
        _exit(127);
    }
    close(p[1]);
    size_t o = 0;
    time_t end = time(NULL) + timeout_s;
    int status = 0, timed_out = 0;
    for (;;) {
        struct pollfd pf = { p[0], POLLIN, 0 };
        int pr = poll(&pf, 1, 200);
        if (pr < 0 && errno != EINTR) break;
        if (pr > 0) {
            char b[4096];
            ssize_t r = read(p[0], b, sizeof b);
            if (r < 0 && errno == EINTR) continue;
            if (r <= 0) break;
            size_t k = (size_t)r;
            if (o + k >= cap) k = cap - 1 - o;
            memcpy(out + o, b, k);
            o += k;
        }
        if (time(NULL) > end) { kill(pid, SIGKILL); timed_out = 1; break; }
    }
    close(p[0]);
    out[o] = 0;
    while (waitpid(pid, &status, 0) < 0 && errno == EINTR) {}
    if (timed_out) return -2;
    return WIFEXITED(status) ? WEXITSTATUS(status) : -1;
}

/* the last non-empty line of a program's output, for an error message */
static void last_line(const char *out, char *why, size_t why_n) {
    const char *e = out + strlen(out);
    while (e > out && (e[-1] == '\n' || e[-1] == ' ')) e--;
    const char *s = e;
    while (s > out && s[-1] != '\n') s--;
    snprintf(why, why_n, "%.*s", (int)(e - s > 200 ? 200 : e - s), s);
}

/* ---- stub ---- */

static void stub_file(const DroidCtx *c, char *p, size_t n) { snprintf(p, n, "%s/stub-android/installed.tsv", c->root); }

static int stub_rewrite(const DroidCtx *c, const char *pkg, const char *add, char *why, size_t why_n) {
    char path[4096], tmp[4200], dir[4096];
    snprintf(dir, sizeof dir, "%s/stub-android", c->root);
    mkdir(dir, 0700);
    stub_file(c, path, sizeof path);
    snprintf(tmp, sizeof tmp, "%s.tmp", path);
    FILE *in = fopen(path, "r"), *out = fopen(tmp, "w");
    if (!out) { if (in) fclose(in); WHY("can't write %s", tmp); }
    char line[512];
    size_t pl = strlen(pkg);
    int found = 0;
    while (in && fgets(line, sizeof line, in)) {
        if (!strncmp(line, pkg, pl) && line[pl] == '\t') { found = 1; continue; }
        fputs(line, out);
    }
    if (add) fputs(add, out);
    if (in) fclose(in);
    if (fclose(out) || rename(tmp, path)) WHY("can't write %s", path);
    if (!add && !found) WHY("%s isn't installed", pkg);
    return 0;
}

static int stub_install(const DroidCtx *c, const char *apk, const char *pkg, long long code, const char *sha, char *why, size_t why_n) {
    struct stat st;
    if (stat(apk, &st) || !S_ISREG(st.st_mode)) WHY("the APK isn't there");
    char line[400];
    snprintf(line, sizeof line, "%s\t%lld\t%s\n", pkg, code, sha);
    return stub_rewrite(c, pkg, line, why, why_n);
}
static int stub_remove(const DroidCtx *c, const char *pkg, char *why, size_t why_n) { return stub_rewrite(c, pkg, NULL, why, why_n); }
static int stub_list(const DroidCtx *c, void (*each)(void *, const char *, long long), void *ud, char *why, size_t why_n) {
    (void)why; (void)why_n;
    char path[4096], line[512];
    stub_file(c, path, sizeof path);
    FILE *f = fopen(path, "r");
    int n = 0;
    while (f && fgets(line, sizeof line, f)) {
        char *t = strchr(line, '\t');
        if (!t) continue;
        *t = 0;
        if (!fd_package_ok(line)) continue;
        each(ud, line, atoll(t + 1));
        n++;
    }
    if (f) fclose(f);
    return n;
}

/* ---- waydroid ---- */

static int wd_list(const DroidCtx *c, void (*each)(void *, const char *, long long), void *ud, char *why, size_t why_n) {
    (void)c;
    char *out = malloc(1 << 20);
    if (!out) WHY("out of memory");
    char *argv[] = { "waydroid", "app", "list", NULL };
    int r = run(argv, out, 1 << 20, 60);
    if (r != 0) { last_line(out, why, why_n); free(out); if (!why[0]) WHY("waydroid app list failed (%d)", r); return -1; }
    int n = 0;
    char *save = NULL;
    for (char *l = strtok_r(out, "\n", &save); l; l = strtok_r(NULL, "\n", &save)) {
        if (strncmp(l, "packageName: ", 13)) continue;
        if (fd_package_ok(l + 13)) { each(ud, l + 13, -1); n++; }
    }
    free(out);
    return n;
}


/* The versionCode Android has for pkg, from `waydroid shell -- dumpsys package <pkg>`: the first "versionCode=N" in
 * its "Packages:" section. → 0 and *code, 1 when Android doesn't have the package, -1 when it can't be asked (with
 * why). waydroid shell needs root on stock Waydroid; without it nothing can be confirmed and the install is refused. */
static int wd_version(const char *pkg, long long *code, char *why, size_t why_n) {
    char *out = malloc(1 << 20);
    if (!out) WHY("out of memory");
    char *argv[] = { "waydroid", "shell", "--", "dumpsys", "package", (char *)pkg, NULL };
    /* On a test VM (LORDOS_BRIDGE_TEST_VM=1) the person runs the store and `waydroid app install` must run as the
     * session's user (as root Waydroid says "session is stopped" and installs nothing), while `waydroid shell` needs
     * root: ask through `sudo -n` with a fixed argv. Never outside a test VM. */
    char *sudo_argv[] = { "sudo", "-n", "/usr/bin/waydroid", "shell", "--", "dumpsys", "package", (char *)pkg, NULL };
    const char *tv = getenv("LORDOS_BRIDGE_TEST_VM");
    int via_sudo = geteuid() != 0 && tv && !strcmp(tv, "1");
    int r = run(via_sudo ? sudo_argv : argv, out, 1 << 20, 60);
    if (r != 0) {
        last_line(out, why, why_n);
        free(out);
        if (!why[0]) WHY("waydroid shell failed (%d)", r);
        return -1;
    }
    const char *sec = strstr(out, "\nPackages:\n");
    if (!sec && !strncmp(out, "Packages:\n", 10)) sec = out;
    if (!sec) { free(out); return 1; }
    char want[300];
    snprintf(want, sizeof want, "Package [%s]", pkg);
    const char *p = strstr(sec, want);
    const char *v = p ? strstr(p, "versionCode=") : NULL;
    if (!v) { free(out); return 1; }
    v += 12;
    long long x = 0;
    int digits = 0;
    while (*v >= '0' && *v <= '9' && digits < 11) { x = x * 10 + (*v - '0'); v++; digits++; }
    free(out);
    if (!digits || x > 0x7fffffffLL) WHY("dumpsys package gave no versionCode for %s", pkg);
    *code = x;
    return 0;
}

static int wd_install(const DroidCtx *c, const char *apk, const char *pkg, long long code, const char *sha, char *why, size_t why_n) {
    (void)c; (void)sha;
    char out[8192];
    char *argv[] = { "waydroid", "app", "install", (char *)apk, NULL };
    int r = run(argv, out, sizeof out, 300);
    if (r != 0) { last_line(out, why, why_n); if (!why[0]) WHY("waydroid app install failed (%d)", r); return -1; }
    /* Waydroid exits 0 even when Android refused the APK (an older version already there, a downgrade, another
     * signer): success only when Android now has exactly the versionCode asked for. Fail closed when it can't say. */
    long long got = -1;
    int v = 1;
    char w2[300] = "";
    for (int i = 0; i < 6; i++) {
        v = wd_version(pkg, &got, w2, sizeof w2);
        if (v < 0 || (v == 0 && got == code)) break;
        struct timespec ts = { 0, 500 * 1000 * 1000 };
        nanosleep(&ts, NULL);
    }
    if (v < 0) WHY("installed version can't be confirmed (%s); not recorded", w2);
    if (v == 1) WHY("Android refused the APK: %s isn't installed", pkg);
    if (got != code) WHY("Android refused the APK: %s is at versionCode %lld, not %lld", pkg, got, code);
    return 0;
}

static int wd_remove(const DroidCtx *c, const char *pkg, char *why, size_t why_n) {
    (void)c;
    char out[8192];
    char *argv[] = { "waydroid", "app", "remove", (char *)pkg, NULL };
    int r = run(argv, out, sizeof out, 120);
    if (r != 0) { last_line(out, why, why_n); if (!why[0]) WHY("waydroid app remove failed (%d)", r); return -1; }
    return 0;
}

/* ---- adb ---- */

static int serial_ok(const char *s) {
    if (!s || !*s || strlen(s) > 64) return 0;
    for (; *s; s++) if (!((*s >= '0' && *s <= '9') || (*s >= 'a' && *s <= 'z') || (*s >= 'A' && *s <= 'Z') || *s == '.' || *s == ':' || *s == '-' || *s == '_')) return 0;
    return 1;
}
static int adb_install(const DroidCtx *c, const char *apk, const char *pkg, long long code, const char *sha, char *why, size_t why_n) {
    (void)pkg; (void)code; (void)sha;
    if (!serial_ok(c->adb_serial)) WHY("--adb-serial host:port or a device serial is required");
    char out[8192];
    char *argv[] = { "adb", "-s", (char *)c->adb_serial, "install", "-r", (char *)apk, NULL };
    int r = run(argv, out, sizeof out, 300);
    if (r != 0 || !strstr(out, "Success")) { last_line(out, why, why_n); if (!why[0]) WHY("adb install failed (%d)", r); return -1; }
    return 0;
}
static int adb_remove(const DroidCtx *c, const char *pkg, char *why, size_t why_n) {
    if (!serial_ok(c->adb_serial)) WHY("--adb-serial is required");
    char out[8192];
    char *argv[] = { "adb", "-s", (char *)c->adb_serial, "uninstall", (char *)pkg, NULL };
    int r = run(argv, out, sizeof out, 120);
    if (r != 0 || !strstr(out, "Success")) { last_line(out, why, why_n); return -1; }
    return 0;
}
static int adb_list(const DroidCtx *c, void (*each)(void *, const char *, long long), void *ud, char *why, size_t why_n) {
    if (!serial_ok(c->adb_serial)) WHY("--adb-serial is required");
    char *out = malloc(1 << 20);
    if (!out) WHY("out of memory");
    char *argv[] = { "adb", "-s", (char *)c->adb_serial, "shell", "pm", "list", "packages", "--show-versioncode", "-3", NULL };
    int r = run(argv, out, 1 << 20, 60);
    if (r != 0) { last_line(out, why, why_n); free(out); return -1; }
    int n = 0;
    char *save = NULL;
    for (char *l = strtok_r(out, "\n", &save); l; l = strtok_r(NULL, "\n", &save)) {
        if (strncmp(l, "package:", 8)) continue;
        char *p = l + 8, *v = strstr(p, " versionCode:");
        long long code = -1;
        if (v) { *v = 0; code = atoll(v + 13); }
        l[strcspn(l, "\r")] = 0;
        if (fd_package_ok(p)) { each(ud, p, code); n++; }
    }
    free(out);
    return n;
}

/* ---- lord-droid ----
 * `lord-droid app <uid> install <pkg> <versionCode> <size>` (APK on stdin) and `app <uid> remove <pkg>` exist now
 * (android/launcher/appinst.c, exit codes DROID_APP_* in droid.h), but they need root: in LordOS only admin.c's
 * android-app-install / android-app-remove call them, after lord-server's `--apk` check and root's sandboxed
 * re-check (docs/ANDROID.md §4.2). This prototype runs as the person and has no admin.c, so the backend stays
 * unavailable here; the LordOS Store is where it is wired. */

static int ld_install(const DroidCtx *c, const char *apk, const char *pkg, long long code, const char *sha, char *why, size_t why_n) {
    (void)c; (void)apk; (void)pkg; (void)code; (void)sha;
    WHY("unavailable: lord-droid app install needs root (LordOS admin.c android-app-install)");
}
static int ld_remove(const DroidCtx *c, const char *pkg, char *why, size_t why_n) {
    (void)c; (void)pkg;
    WHY("unavailable: lord-droid app remove needs root (LordOS admin.c android-app-remove)");
}
static int ld_list(const DroidCtx *c, void (*each)(void *, const char *, long long), void *ud, char *why, size_t why_n) {
    (void)c; (void)each; (void)ud;
    WHY("unavailable: lord-droidd isn't built yet");
}

static const DroidBackend BACKENDS[] = {
    { "stub", stub_install, stub_remove, stub_list },
    { "waydroid", wd_install, wd_remove, wd_list },
    { "adb", adb_install, adb_remove, adb_list },
    { "lord-droid", ld_install, ld_remove, ld_list },
};

const DroidBackend *droid_backend(const char *name) {
    for (size_t i = 0; i < sizeof BACKENDS / sizeof *BACKENDS; i++) if (!strcmp(BACKENDS[i].name, name)) return &BACKENDS[i];
    return NULL;
}
