/* backend.c — see backend.h. */
#include "backend.h"

#include <errno.h>
#include <fcntl.h>
#include <spawn.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

extern char **environ;

#define UNCERTIFIED_URL "https://www.google.com/android/uncertified"

static void record(const char *backend, const char *hook, const char *fmt, ...) {
    const char *log = getenv("LORDOS_BRIDGE_STUB_LOG");
    char args[512] = "";
    if (fmt) {
        va_list ap;
        va_start(ap, fmt);
        vsnprintf(args, sizeof args, fmt, ap);
        va_end(ap);
    }
    if (log && log[0] == '/') {
        int fd = open(log, O_WRONLY | O_APPEND | O_CREAT | O_CLOEXEC | O_NOFOLLOW, 0600);
        if (fd >= 0) { dprintf(fd, "%s %s%s%s\n", backend, hook, args[0] ? " " : "", args); close(fd); }
    }
}

static int injected(const char *hook) {
    const char *f = getenv("LORDOS_BRIDGE_STUB_FAIL");
    return f && !strcmp(f, hook);
}

/* ---- lord-droid: stubs for the future LordOS hooks ---- */

#define STUB(hook, what, ...) do { \
        record("lord-droid", hook, __VA_ARGS__); \
        fprintf(stderr, "  [stub %s] %s\n", hook, what); \
        if (injected(hook)) { fprintf(stderr, "  [stub %s] failing on purpose (LORDOS_BRIDGE_STUB_FAIL)\n", hook); return -1; } \
    } while (0)

static int ld_pkg(void) { STUB("pkg-install", "LordOS Store job: install lordos-bridge-android (existing admin.c pkg-install)", "lordos-bridge-android"); return 0; }
static int ld_binder(void) { STUB("X1:android-binder", "admin.c android-binder: modprobe binder_linux devices=binder,hwbinder,vndbinder", NULL); return 0; }
static int ld_image(const LbEntry *e, int fd) {
    STUB("X2:android-image-install", "admin.c android-image-install: verified file by fd into /var/lib/lordos-bridge/android/images/", "%s %s %llu fd=%s", e->slot, e->sha256, (unsigned long long)e->size, fd >= 0 ? "yes" : "no");
    return fd >= 0 ? 0 : -1;
}
static int ld_tclear(void) { STUB("X2:android-image-install", "admin.c android-image-install translator-none: clear the translator slot", "translator-none"); return 0; }
static int ld_extract(const LbEntry *e, int fd) {
    STUB("lord-droidx:extract", "sandboxed helper lord-droidx: translator files out of the image (fd in, files out), each hashed against the signed list", "%s fd=%s", e->id, fd >= 0 ? "yes" : "no");
    return fd >= 0 ? 0 : -1;
}
static int ld_start(void) { STUB("X3:android-start", "admin.c android-start: /usr/lib/lordos/bin/lord-droid for the caller's uid", NULL); return 0; }
static int ld_stop(void) { STUB("X3:android-stop", "admin.c android-stop", NULL); return 0; }
static int ld_fds(void) { STUB("X4:android-binder-fds", "admin.c android-binder-fds: binder fds to the person's lord-droidd", NULL); return 0; }
static int ld_remove(const char *what) {
    STUB("X5:android-remove", "admin.c android-remove: Android data to the Trash, then delete (and the images for \"all\")", "%s", what);
    return 0;
}
static int ld_gsf(char *out, size_t n) {
    STUB("X8:lord-droidd:gsf-id", "lord-droidd closed query: the Google Services Framework id", NULL);
    /* stand-in for lord-droidd's answer; treated as untrusted exactly like the real one */
    const char *v = getenv("LORDOS_BRIDGE_STUB_GSF_ID");
    if (!v) { fprintf(stderr, "  [stub X8] no container yet: set LORDOS_BRIDGE_STUB_GSF_ID to simulate lord-droidd's reply\n"); return -1; }
    snprintf(out, n, "%s", v);
    return 0;
}

static const LbBackend lord_droid = {"lord-droid", 1, 1, ld_pkg, ld_binder, ld_image, ld_tclear, ld_extract,
                                     ld_start, ld_stop, ld_fds, ld_remove, ld_gsf};

/* ---- waydroid: stock Waydroid, test VMs only ---- */

static int wd_allowed(void) {
    const char *v = getenv("LORDOS_BRIDGE_TEST_VM");
    if (v && !strcmp(v, "1")) return 1;
    fprintf(stderr, "lordos-bridge: the waydroid backend drives stock Waydroid as root through sudo; it is for test "
                    "virtual machines only. Set LORDOS_BRIDGE_TEST_VM=1 on a test VM to use it.\n");
    return 0;
}

/* run argv (fixed by us, no shell); capture up to n-1 bytes of stdout into out when out != NULL */
static int run(char *const argv[], char *out, size_t n) {
    char line[512] = "";
    for (int i = 0; argv[i]; i++) {
        size_t l = strlen(line);
        snprintf(line + l, sizeof line - l, "%s%s", i ? " " : "", argv[i]);
    }
    record("waydroid", "run", "%s", line);
    if (getenv("LORDOS_BRIDGE_DRYRUN")) { fprintf(stderr, "  [dry run] %s\n", line); if (out && n) out[0] = 0; return 0; }
    if (!wd_allowed()) return -1;
    fprintf(stderr, "  [waydroid] %s\n", line);
    int p[2] = {-1, -1};
    posix_spawn_file_actions_t fa;
    posix_spawn_file_actions_init(&fa);
    if (out) {
        if (pipe2(p, O_CLOEXEC)) return -1;
        posix_spawn_file_actions_adddup2(&fa, p[1], 1);
    }
    pid_t pid;
    int rc = posix_spawnp(&pid, argv[0], &fa, NULL, argv, environ);
    posix_spawn_file_actions_destroy(&fa);
    if (out) close(p[1]);
    if (rc) { if (out) close(p[0]); fprintf(stderr, "lordos-bridge: can't run %s: %s\n", argv[0], strerror(rc)); return -1; }
    if (out) {
        size_t k = 0;
        ssize_t r;
        while ((r = read(p[0], out + k, n - 1 - k)) > 0 || (r < 0 && errno == EINTR)) if (r > 0) { k += (size_t)r; if (k >= n - 1) break; }
        out[k] = 0;
        close(p[0]);
    }
    int st;
    while (waitpid(pid, &st, 0) < 0 && errno == EINTR) {}
    return WIFEXITED(st) && WEXITSTATUS(st) == 0 ? 0 : -1;
}

#define RUN(...) do { if (injected(hook)) return -1; char *const a_[] = {__VA_ARGS__, NULL}; return run(a_, NULL, 0); } while (0)

static int wd_pkg(void) {
    const char *hook = "pkg-install";
    record("waydroid", hook, "check");
    if (injected(hook)) return -1;
    if (getenv("LORDOS_BRIDGE_DRYRUN")) return 0;
    if (access("/usr/bin/waydroid", X_OK)) { fprintf(stderr, "lordos-bridge: /usr/bin/waydroid is missing (install Waydroid on the test VM first)\n"); return -1; }
    return 0;
}
static int wd_binder(void) { const char *hook = "X1:android-binder"; RUN("sudo", "systemctl", "start", "waydroid-container.service"); }
static int wd_image(const LbEntry *e, int fd) {
    (void)fd;
    const char *hook = "X2:android-image-install";
    if (!strcmp(e->slot, "vendor")) { record("waydroid", hook, "vendor (fetched by waydroid init)"); return 0; }
    if (!strcmp(e->slot, "system-gapps")) RUN("sudo", "waydroid", "init", "-f", "-s", "GAPPS");
    RUN("sudo", "waydroid", "init", "-f", "-s", "VANILLA");
}
static int wd_no_translator(void) { fprintf(stderr, "lordos-bridge: the waydroid test backend has no translator support\n"); return -1; }
static int wd_extract(const LbEntry *e, int fd) { (void)e; (void)fd; return wd_no_translator(); }
static int wd_start(void) {
    const char *hook = "X3:android-start";
    if (injected(hook)) return -1;
    char *const a[] = {"sudo", "systemctl", "start", "waydroid-container.service", NULL};
    if (run(a, NULL, 0)) return -1;
    char *const b[] = {"waydroid", "prop", "set", "persist.waydroid.multi_windows", "true", NULL};
    run(b, NULL, 0);
    /* the user manager does not always have the session's Wayland variables: pass the caller's (--setenv=NAME
     * without a value copies it); --collect so a failed run does not block the unit name next time */
    char *const c[] = {"systemd-run", "--user", "--collect", "--unit=lordos-bridge-waydroid-session",
                       "--setenv=WAYLAND_DISPLAY", "--setenv=XDG_RUNTIME_DIR",
                       "/usr/bin/waydroid", "session", "start", NULL};
    return run(c, NULL, 0);
}
static int wd_stop(void) { const char *hook = "X3:android-stop"; RUN("waydroid", "session", "stop"); }
static int wd_fds(void) { record("waydroid", "X4:android-binder-fds", "(waydroid's own container)"); return injected("X4:android-binder-fds") ? -1 : 0; }
static int wd_remove(const char *what) {
    const char *hook = "X5:android-remove";
    record("waydroid", hook, "%s", what);
    if (injected(hook)) return -1;
    /* stock Waydroid has no "remove" command; on a test VM the person deletes /var/lib/waydroid and
     * ~/.local/share/waydroid themselves. We stop the container and say so, never rm -rf as root from here. */
    char *const a[] = {"sudo", "systemctl", "stop", "waydroid-container.service", NULL};
    int rc = run(a, NULL, 0);
    fprintf(stderr, "  [waydroid] to wipe it on the test VM: sudo rm -rf /var/lib/waydroid ~/.local/share/waydroid\n");
    return rc;
}
static int wd_gsf(char *out, size_t n) {
    const char *hook = "X8:lord-droidd:gsf-id";
    if (injected(hook)) return -1;
    char *const a[] = {"sudo", "waydroid", "shell", "--", "sqlite3", "/data/data/com.google.android.gsf/databases/gservices.db",
                       "select value from main where name = 'android_id';", NULL};
    if (getenv("LORDOS_BRIDGE_DRYRUN") && getenv("LORDOS_BRIDGE_STUB_GSF_ID")) {
        run(a, NULL, 0);
        snprintf(out, n, "%s", getenv("LORDOS_BRIDGE_STUB_GSF_ID"));
        return 0;
    }
    if (run(a, out, n)) return -1;
    out[strcspn(out, "\r\n")] = 0;
    return 0;
}

static const LbBackend waydroid = {"waydroid", 0, 0, wd_pkg, wd_binder, wd_image, wd_no_translator, wd_extract,
                                   wd_start, wd_stop, wd_fds, wd_remove, wd_gsf};

const LbBackend *lb_backend(const char *name) {
    if (!name || !strcmp(name, "lord-droid")) return &lord_droid;
    if (!strcmp(name, "waydroid")) return &waydroid;
    return NULL;
}

int lb_gsf_id_ok(const char *s) {
    size_t n = s ? strlen(s) : 0;
    if (!n || n > 20) return 0;
    for (; *s; s++) if (*s < '0' || *s > '9') return 0;
    return 1;
}

int lb_open_url(const char *url) {
    if (strcmp(url, UNCERTIFIED_URL)) return -1;                  /* fixed URLs only */
    record("any", "open-url", "%s", url);
    if (getenv("LORDOS_BRIDGE_NO_BROWSER")) return 0;
    char *const a[] = {"xdg-open", (char *)UNCERTIFIED_URL, NULL};
    pid_t pid;
    if (posix_spawnp(&pid, a[0], NULL, NULL, a, environ)) return -1;
    int st;
    while (waitpid(pid, &st, 0) < 0 && errno == EINTR) {}
    return WIFEXITED(st) && WEXITSTATUS(st) == 0 ? 0 : -1;
}
