/* lord-droid — LordOS's Android container launcher (prototype; test virtual machines only).
 *
 *   lord-droid start  [--gpu renderD<n>] [--gralloc minigbm_gbm_mesa|gbm] [--multiwin] [--no-net] [--mic] [--microg] [--sensors] [--location] [--mem MiB]
 *                     [--display <socket>] <uid>          start Android for that person
 *     --gpu: a DRM render node only (renderD128..255; never card*), checked on the root side (docs/ANDROID.md §9.3)
 *     --nice: test only, the service's Nice= (Android may still raise its own threads within LimitNICE)
 *     --display: test only, a Wayland socket of a compositor the person runs (the GPU test's headless weston)
 *     --locale, --tz: the person's language and time zone, as persist.sys.locale and persist.sys.timezone in the
 *               boot properties, so even Android's very first boot comes up in them (they were set only once Android
 *               ran, and taken at its next start: LordOS QA B12). Android's own later changes are kept in /data.
 *     --microg: the person's saved microG choice (admin.c android-microg, M7): ro.lordos.microg=1, which lets our
 *               image's framework trust microG's own two packages as Play services (docs/proto/microg-eval.md)
 *   lord-droid stop   <uid>
 *   lord-droid mic-on|mic-off <uid>       allow or take back Android's microphone while it runs (the person's
 *                                         switch; off by default; off closes any recording at once)
 *   lord-droid status <uid>
 *   lord-droid logs   <uid>                 the supervisor's journal (Android's kernel log included)
 *   lord-droid shell  <uid> [cmd ...]       a root shell inside Android's namespaces (test VMs only)
 *   lord-droid props  <uid>                 print the waydroid.prop it would write
 *   lord-droid run    <uid> [...]           what `start` runs inside lordos-android-<uid>.service
 *   lord-droid camera <uid> lend|return     put LordOS's "LordOS Android" loopback camera in Android's /dev, or
 *                                           take it away (A3; future admin.c android-camera)
 *   lord-droid app <uid> launch <package>   open an app as its own LordOS window
 *   lord-droid app <uid> info <package>     open Android's App info screen for that app (permissions, storage,
 *                                           notifications, open by default) in a window of its own
 *   lord-droid app <uid> settings <key>=<value>...
 *                                           LordOS's own settings into Android: locale=<tag> (persist.sys.locale and
 *                                           system_locales; Android takes it at its next start), tz=<Area/City>,
 *                                           dark=0|1, accent=<rrggbb> (the system palette); ctlproto.h's grammar
 *   lord-droid app <uid> resize <package> <width> <height>
 *                                           the app's freeform task to that size, its top-left corner kept (hook N2)
 *   lord-droid app <uid> share <package> <drop-id>
 *                                           hand the files lord-server copied to ~/Android/From LordOS/<drop-id>/ to
 *                                           that app's "send" screen, through our image's LordOSShare
 *                                           (docs/proto/android-share-dnd.md §9): exit 0 started, 2 arguments
 *                                           refused, 3 Android not running, 4 no SEND handler, other: failed
 *   lord-droid app <uid> share-targets <mime>...
 *                                           the apps that accept those types (`lordos-share-targets 1`, then one
 *                                           package a line); exit 3 when Android is not running
 *   lord-droid app <uid> install <package> <versionCode> <size> <sha256>
 *                                           stdin: the APK (a regular file of exactly <size> bytes), copied once into
 *                                           a sealed memfd (or used as it is when it already is one) whose SHA-256
 *                                           must be <sha256>; only that copy is given to `cmd package
 *                                           install -S <size> -i org.lordos.store` inside the container (no shell),
 *                                           then Android must list exactly that versionCode (LordOS admin.c
 *                                           android-app-install, docs/proto/store-install-design.md §3.3)
 *   lord-droid app <uid> stop <package>     `am force-stop --user 0 <package>` (approved 2026-12-14): LordOS asks it
 *                                           through the control socket when the person closed the app's last window
 *                                           and the app may not run in the background; the grammar and
 *                                           ctl_stop_pkg_ok here, the installed list in ctl.c; exit 0 stopped, 1 failed,
 *                                           2 refused, 3 Android not running, paused or not ready (nothing is asked of
 *                                           a frozen Android)
 *   lord-droid app <uid> remove <package>   `cmd package uninstall`; refuses system packages and the image's own
 *                                           namespaces; Android must no longer list it (android-app-remove)
 *                                           Both: exit 0 done, 1 failed, 2 arguments refused, 3 Android refused it
 *                                           (install) / a system app (remove), 4 not confirmed, 5 Android not
 *                                           running, 6 another install or remove runs, 7 (install) the SHA-256
 *                                           isn't <sha256> (droid.h DROID_APP_*);
 *                                           `busy=install` in the state file while they run
 *
 * Everything except `props` needs root. In LordOS this becomes admin.c's `android-start` / `android-stop`
 * (the uid comes from the caller's session, never from an argument). */
#include "droid.h"
#include "share.h"
#include "ctlproto.h"
#include <poll.h>
#include <signal.h>
#include <errno.h>
#include <fcntl.h>
#include <pwd.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/file.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

/* An Android package name: dot-separated segments that start with a letter, then letters, digits or '_'. */
static int pkg_ok(const char *p) {
    size_t n = p ? strlen(p) : 0;
    if (n < 3 || n > 255) return 0;
    int start = 1, dots = 0;
    for (size_t i = 0; i < n; i++) {
        char ch = p[i];
        if (start) {
            if (!((ch >= 'a' && ch <= 'z') || (ch >= 'A' && ch <= 'Z'))) return 0;
            start = 0;
        } else if (ch == '.') {
            start = 1;
            dots++;
        } else if (!((ch >= 'a' && ch <= 'z') || (ch >= 'A' && ch <= 'Z') || (ch >= '0' && ch <= '9') || ch == '_')) {
            return 0;
        }
    }
    return !start && dots > 0;
}

static int usage(void) {
    fputs("usage: lord-droid start|stop|status|logs|shell|props|run|camera|mic-on|mic-off [--gpu renderD<n>]\n"
          "       lord-droid app <uid> launch <package>\n"
          "       lord-droid app <uid> info <package>\n"
          "       lord-droid app <uid> settings <key>=<value>...\n"
          "       lord-droid app <uid> resize <package> <width> <height>\n"
          "       lord-droid app <uid> stop <package>\n"
          "       lord-droid app <uid> share <package> <drop-id>\n"
          "       lord-droid app <uid> share-targets <mime>...\n"
          "       lord-droid app <uid> install <package> <versionCode> <size> <sha256> <apk\n"
          "       lord-droid app <uid> remove <package>\n"
          "       [--gralloc minigbm_gbm_mesa|gbm] [--multiwin] [--no-net] [--native-route] [--mic] [--microg] [--sensors]\n"
          "       [--location] [--mem MiB] [--locale <tag>] [--tz <Area/City>] [--nice 0..19] [--display <socket>] <uid>\n"
          /* what this lord-droid can do, read by LordOS (js_droidsys.c): --microg and removing microG Companion
           * (com.android.vending), before it offers microG's card; locale-tz: start takes --locale and --tz (Android's
           * first-boot language and time zone); app-stop: the control socket's `stop <package>`. Words are only ever added (tests/droid_caps_test.sh). */
          "lord-droid-caps: microg microg-vending-remove locale-tz app-stop\n",
          stderr);
    return 2;
}

static int run_wait(char *const argv[]) {
    pid_t p = fork();
    if (p == 0) { execv(argv[0], argv); _exit(127); }
    int st = 0;
    if (p < 0 || waitpid(p, &st, 0) < 0) return -1;
    return WIFEXITED(st) ? WEXITSTATUS(st) : -1;
}

static int run_capture(char *const argv[], char *out, size_t cap, int secs);

int droid_locale_apply(pid_t pid, const char *tag, int seed) {
    if (!ctl_locale_ok(tag)) return 1;
    char t[16], out[4096];
    snprintf(t, sizeof t, "%d", (int)pid);
    if (seed) {
        /* cmd, not the settings script: the script finds cmd by PATH, and the supervisor's (systemd's default) has
         * no /bin, which is /system/bin in Android's root */
        char *g[] = { "/usr/bin/nsenter", "-t", t, "-a", "/system/bin/cmd", "settings", "get", "system", "system_locales", NULL };
        if (run_capture(g, out, sizeof out, 5) != 0) return 1;
        if (!droid_locales_unset(out, strlen(out))) return 0;
    } else {
        char *a1[] = { "/usr/bin/nsenter", "-t", t, "-a", "/system/bin/setprop", "persist.sys.locale", (char *)tag, NULL };
        if (run_capture(a1, out, sizeof out, 5) != 0) return 1;
    }
    char *a2[] = { "/usr/bin/nsenter", "-t", t, "-a", "/system/bin/cmd", "settings", "put", "system", "system_locales", (char *)tag, NULL };
    return run_capture(a2, out, sizeof out, 5) != 0;
}

/* Runs argv (no shell), stdin /dev/null, stdout into out (at most cap - 1 bytes, NUL-terminated), stderr kept; killed
 * after secs seconds. The exit status, or -1. */
static int run_capture(char *const argv[], char *out, size_t cap, int secs) {
    int pfd[2];
    out[0] = 0;
    if (pipe2(pfd, O_CLOEXEC)) return -1;
    pid_t p = fork();
    if (p == 0) {
        /* a group of its own: nsenter forks the command into Android's pid namespace, and a timeout must end that child
         * too (an `am` blocked on a frozen Android would otherwise run whenever it is thawed; review 2026-12-14) */
        setpgid(0, 0);
        int nul = open("/dev/null", O_RDONLY | O_CLOEXEC);
        if (nul < 0 || dup2(nul, 0) < 0 || dup2(pfd[1], 1) < 0 || dup2(nul, 2) < 0) _exit(127);
        execv(argv[0], argv);
        _exit(127);
    }
    close(pfd[1]);
    if (p < 0) { close(pfd[0]); return -1; }
    setpgid(p, p);                                   /* either side may run first */
    size_t n = 0;
    struct timespec t0;
    clock_gettime(CLOCK_MONOTONIC, &t0);
    for (;;) {
        struct timespec t;
        clock_gettime(CLOCK_MONOTONIC, &t);
        long left = (long)secs * 1000 - ((t.tv_sec - t0.tv_sec) * 1000 + (t.tv_nsec - t0.tv_nsec) / 1000000);
        struct pollfd pf = { .fd = pfd[0], .events = POLLIN };
        if (left <= 0 || poll(&pf, 1, (int)left) <= 0) { kill(-p, SIGKILL); kill(p, SIGKILL); break; }
        char tmp[4096];
        ssize_t r = read(pfd[0], tmp, sizeof tmp);
        if (r <= 0) break;
        size_t k = (size_t)r < cap - 1 - n ? (size_t)r : cap - 1 - n;   /* the rest is drained and dropped */
        memcpy(out + n, tmp, k);
        n += k;
    }
    out[n] = 0;
    close(pfd[0]);
    int st = 0;
    if (waitpid(p, &st, 0) < 0) return -1;
    return WIFEXITED(st) ? WEXITSTATUS(st) : -1;
}

/* `share` and `share-targets` (docs/proto/android-share-dnd.md §9): LordOSShare's non-exported receiver, reached
 * through `cmd activity broadcast` as Android's root (only root and the system uid may reach a component that is not
 * exported; Android's shell uid and apps may not). Every value is checked before it is passed, as its own argv entry:
 * no shell anywhere. LordOSShare answers with the broadcast's result code and data. */
#define SHARE_TIMEOUT_S 20     /* lord-server gives the whole verb 30 s */
static int app_share(pid_t pid, char **arg, int n) {
    int targets = !strcmp(arg[0], "share-targets");
    if (targets) {
        if (n < 2 || n > 1 + SHARE_TYPES_MAX) return usage();
        for (int j = 1; j < n; j++) if (!share_mime_ok(arg[j])) return usage();
    } else if (n != 3 || !share_pkg_ok(arg[1], SHARE_PKG_MAX) || !share_drop_id_ok(arg[2])) {
        return usage();
    }
    char t[16];
    snprintf(t, sizeof t, "%d", (int)pid);
    static char out[256 * 1024], data[sizeof out], filtered[sizeof out];
    if (!targets) {
        /* as `launch` does: the hwcomposer shows Android's task windows only once waydroid.active_apps is set */
        char *sp[] = { "/usr/bin/nsenter", "-t", t, "-a", "/system/bin/setprop", "waydroid.active_apps", arg[1], NULL };
        run_capture(sp, out, sizeof out, 5);
        char *wk[] = { "/usr/bin/nsenter", "-t", t, "-a", "/system/bin/cmd", "power", "wakeup", NULL };   /* see launch */
        run_capture(wk, out, sizeof out, 5);
    }
    char types[SHARE_TYPES_MAX * (SHARE_MIME_MAX + 1)] = "";
    for (int j = 1; targets && j < n; j++) {           /* --esa splits on ','; the MIME grammar has none */
        strcat(types, arg[j]);
        if (j + 1 < n) strcat(types, ",");
    }
    char *av[32];
    int k = 0;
    av[k++] = "/usr/bin/nsenter"; av[k++] = "-t"; av[k++] = t; av[k++] = "-a";
    av[k++] = "/system/bin/cmd"; av[k++] = "activity"; av[k++] = "broadcast";
    av[k++] = "--user"; av[k++] = "0";
    if (!targets) av[k++] = "--allow-background-activity-starts";
    av[k++] = "-a"; av[k++] = targets ? SHARE_ACTION_TARGETS : SHARE_ACTION;
    av[k++] = "-n"; av[k++] = SHARE_COMPONENT;
    av[k++] = "--include-stopped-packages"; av[k++] = "--receiver-foreground";
    if (targets) { av[k++] = "--esa"; av[k++] = "TYPES"; av[k++] = types; }
    else { av[k++] = "--es"; av[k++] = "PACKAGE"; av[k++] = arg[1]; av[k++] = "--es"; av[k++] = "DROP"; av[k++] = arg[2]; }
    av[k] = NULL;
    int rc = run_capture(av, out, sizeof out, SHARE_TIMEOUT_S);
    int code = -1;
    int found = rc == 0 && !share_am_result(out, strlen(out), &code, data, sizeof data);
    if (!targets) {
        int e = share_exit_code(found, code, data);
        if (e) fprintf(stderr, "lord-droid: share: %s\n", e == SHARE_EXIT_NOHANDLER ? "the app takes no such files" :
                                                          e == SHARE_EXIT_ARGS ? "refused" : "failed");
        return e;
    }
    if (!found || code != 0 || share_targets_filter(data, filtered, sizeof filtered) < 0) {
        fprintf(stderr, "lord-droid: share-targets: no answer from LordOSShare\n");
        return SHARE_EXIT_FAILED;
    }
    fputs(filtered, stdout);
    return fflush(stdout) ? SHARE_EXIT_FAILED : 0;
}

static char shared_state[24];   /* the state file's shared= value (droid_shared_state_ok) */
static int read_state(DroidCfg *c, int *pid, double *launcher, char *cg, size_t cgn) {
    char p[300], line[512];
    snprintf(p, sizeof p, "%s/state", c->run);
    FILE *f = fopen(p, "re");
    if (!f) return -1;
    *pid = 0; *launcher = -1; cg[0] = 0;
    while (fgets(line, sizeof line, f)) {
        line[strcspn(line, "\n")] = 0;
        if (!strncmp(line, "pid=", 4)) *pid = atoi(line + 4);
        else if (!strncmp(line, "launcher_s=", 11)) *launcher = atof(line + 11);
        else if (!strncmp(line, "cgroup=", 7)) snprintf(cg, cgn, "%s", line + 7);
        else if (!strncmp(line, "shared=", 7) && droid_shared_state_ok(line + 7)) memcpy(shared_state, line + 7, strlen(line + 7) + 1);   /* at most "off refused" */
        else if (!strncmp(line, "render=", 7) && droid_render_name_ok(line + 7))   /* the node lent at start */
            memcpy(c->render, line + 7, strlen(line + 7) + 1);   /* droid_render_name_ok: exactly 10 chars */
    }
    fclose(f);
    return *pid > 0 ? 0 : -1;
}
static long read_num(const char *dir, const char *file) {
    char p[700], v[64] = "";
    snprintf(p, sizeof p, "%s/%s", dir, file);
    FILE *f = fopen(p, "re");
    if (!f) return -1;
    if (!fgets(v, sizeof v, f)) v[0] = 0;
    fclose(f);
    return atol(v);
}

/* ---- app install | remove (appinst.c holds the pure parts) ---- */

static volatile sig_atomic_t app_stop;
static volatile pid_t app_child;
static void app_on_signal(int sig) {
    (void)sig;
    app_stop = 1;
    pid_t ch = app_child;
    if (ch > 0) kill(-ch, SIGKILL);     /* the step's own process group: nsenter and the command it forked */
}

/* argv (no shell) with stdin = in_fd (or /dev/null when -1), stdout and stderr into out; killed after secs or on
 * SIGTERM. The exit status, -1 when it could not run, -2 when it was killed (timeout or signal). */
static int app_run(const char **argv, int in_fd, char *out, size_t cap, int secs) {
    int pfd[2];
    out[0] = 0;
    if (app_stop || pipe2(pfd, O_CLOEXEC)) return -1;
    pid_t p = fork();
    if (p == 0) {
        /* a process group of its own: nsenter forks once more to enter the pid namespace, and a timeout or SIGTERM
         * must stop that child (the command inside Android) too, not only nsenter */
        setpgid(0, 0);
        signal(SIGTERM, SIG_DFL);
        signal(SIGINT, SIG_DFL);
        signal(SIGHUP, SIG_DFL);
        int in = in_fd >= 0 ? in_fd : open("/dev/null", O_RDONLY | O_CLOEXEC);
        if (in < 0 || dup2(in, 0) < 0 || dup2(pfd[1], 1) < 0 || dup2(pfd[1], 2) < 0) _exit(127);
        execv(argv[0], (char *const *)argv);
        _exit(127);
    }
    close(pfd[1]);
    if (p < 0) { close(pfd[0]); return -1; }
    setpgid(p, p);
    app_child = p;
    if (app_stop) kill(-p, SIGKILL);
    int killed = 0;
    size_t n = 0;
    struct timespec t0;
    clock_gettime(CLOCK_MONOTONIC, &t0);
    for (;;) {
        struct timespec t;
        clock_gettime(CLOCK_MONOTONIC, &t);
        long left = (long)secs * 1000 - ((t.tv_sec - t0.tv_sec) * 1000 + (t.tv_nsec - t0.tv_nsec) / 1000000);
        struct pollfd pf = { .fd = pfd[0], .events = POLLIN };
        if (app_stop || left <= 0) { kill(-p, SIGKILL); killed = 1; break; }
        int pr = poll(&pf, 1, (int)(left < 500 ? left : 500));
        if (pr < 0 && errno == EINTR) continue;
        if (pr <= 0) continue;
        char tmp[4096];
        ssize_t r = read(pfd[0], tmp, sizeof tmp);
        if (r < 0 && errno == EINTR) continue;
        if (r <= 0) break;
        size_t k = (size_t)r < cap - 1 - n ? (size_t)r : cap - 1 - n;
        memcpy(out + n, tmp, k);
        n += k;
    }
    out[n] = 0;
    close(pfd[0]);
    int st = 0;
    siginfo_t si;
    while (waitid(P_PID, (id_t)p, &si, WEXITED | WNOWAIT) < 0 && errno == EINTR) {}
    kill(-p, SIGKILL);                  /* nothing of the step outlives it (the group stays ours until p is reaped) */
    while (waitpid(p, &st, 0) < 0 && errno == EINTR) {}
    app_child = 0;
    if (killed || app_stop) return -2;
    return WIFEXITED(st) ? WEXITSTATUS(st) : -2;
}

/* launch_failed=<val> in the state file (and <run>/launchfail, which the supervisor's own rewrites copy), or both
 * cleared (val NULL); under the state lock, whole or not at all, as app_busy */
static void launch_failed_note(const DroidCfg *c, const char *val) {
    char p[400], tmp[420], lp[400], in[8192], out[8600];
    if (val && !droid_launchfail_ok(val)) return;
    int lk = droid_state_lock(c->run);
    snprintf(lp, sizeof lp, "%s/%s", c->run, DROID_LAUNCH_FAIL_FILE);
    if (val) {
        int fd = open(lp, O_WRONLY | O_CREAT | O_TRUNC | O_NOFOLLOW | O_CLOEXEC, 0644);
        if (fd >= 0) { ssize_t w = write(fd, val, strlen(val)); (void)w; w = write(fd, "\n", 1); (void)w; close(fd); }
    } else if (unlink(lp) && errno == ENOENT) {
        if (lk >= 0) close(lk);
        return;                                 /* nothing to clear: the state file is left alone */
    }
    snprintf(p, sizeof p, "%s/state", c->run);
    snprintf(tmp, sizeof tmp, "%s.launch.tmp", p);
    int fd = open(p, O_RDONLY | O_NOFOLLOW | O_CLOEXEC);
    struct stat st;
    mode_t mode = 0644;
    if (fd >= 0 && !fstat(fd, &st)) mode = st.st_mode & 0777;
    ssize_t n = fd >= 0 ? read(fd, in, sizeof in) : -1;
    if (fd >= 0) close(fd);
    long m = n >= 0 && (size_t)n < sizeof in ? droid_state_launchfail(in, (size_t)n, val, out, sizeof out) : -1;
    if (m >= 0) {
        int w = open(tmp, O_WRONLY | O_CREAT | O_TRUNC | O_NOFOLLOW | O_CLOEXEC, 0644);
        if (w >= 0) {
            int ok = write(w, out, (size_t)m) == (ssize_t)m && !fchmod(w, mode);
            close(w);
            if (!ok || rename(tmp, p)) unlink(tmp);
        }
    }
    if (lk >= 0) close(lk);
}

/* busy=install in the state file (and <run>/busy, which the supervisor's own rewrites copy), or both cleared */
static void app_busy(const DroidCfg *c, int on) {
    char p[400], tmp[410], bp[400], in[8192], out[8300];
    int lk = droid_state_lock(c->run);
    snprintf(bp, sizeof bp, "%s/%s", c->run, DROID_APP_BUSY_FILE);
    if (on) {
        int fd = open(bp, O_WRONLY | O_CREAT | O_TRUNC | O_NOFOLLOW | O_CLOEXEC, 0644);
        if (fd >= 0) { ssize_t w = write(fd, "install\n", 8); (void)w; close(fd); }
    } else {
        unlink(bp);
    }
    snprintf(p, sizeof p, "%s/state", c->run);
    snprintf(tmp, sizeof tmp, "%s.app.tmp", p);
    int fd = open(p, O_RDONLY | O_NOFOLLOW | O_CLOEXEC);
    struct stat st;
    mode_t mode = 0644;
    if (fd >= 0 && !fstat(fd, &st)) mode = st.st_mode & 0777;   /* keep the supervisor's mode, whatever our umask */
    ssize_t n = fd >= 0 ? read(fd, in, sizeof in) : -1;
    if (fd >= 0) close(fd);
    long m = n >= 0 && (size_t)n < sizeof in ? droid_state_busy(in, (size_t)n, on, out, sizeof out) : -1;
    if (m >= 0) {
        int w = open(tmp, O_WRONLY | O_CREAT | O_TRUNC | O_NOFOLLOW | O_CLOEXEC, 0644);
        if (w >= 0) {
            int ok = write(w, out, (size_t)m) == (ssize_t)m && !fchmod(w, mode);
            close(w);
            if (!ok || rename(tmp, p)) unlink(tmp);
        }
    }
    if (lk >= 0) close(lk);
}

/* arg: "install" <pkg> <versionCode> <size>, or "remove" <pkg>. Checks in the order: arguments (2), Android running
 * (5), the per-person lock (6). */
static int app_store(const DroidCfg *c, char **arg, int n) {
    int install = !strcmp(arg[0], "install");
    unsigned long long vc = 0, size = 0;
    if (install ? n != 5 : n != 2) return usage();
    if (!droid_app_pkg_ok(arg[1])) { fprintf(stderr, "lord-droid: %s: bad package name\n", arg[0]); return DROID_APP_ARGS; }
    if (install) {
        struct stat st;
        if (droid_app_num(arg[2], 9223372036854775807ull, &vc) || droid_app_num(arg[3], DROID_APP_SIZE_MAX, &size) ||
            !droid_app_sha_ok(arg[4])) {
            fprintf(stderr, "lord-droid: install: versionCode 1..2^63-1, size 1..2 GiB, sha256 64 lowercase hex\n");
            return DROID_APP_ARGS;
        }
        if (fstat(0, &st) || !S_ISREG(st.st_mode) || (unsigned long long)st.st_size != size) {
            fprintf(stderr, "lord-droid: install: stdin must be the APK, a regular file of exactly %llu bytes\n", size);
            return DROID_APP_ARGS;
        }
    } else if (!droid_app_removable(arg[1])) {
        fprintf(stderr, "lord-droid: remove: %s is part of the system image\n", arg[1]);
        return DROID_APP_REFUSED;
    }
    int pid;
    double launcher;
    char cg[512], pidb[16];
    if (read_state((DroidCfg *)c, &pid, &launcher, cg, sizeof cg) || launcher < 0) {
        fprintf(stderr, "lord-droid: %s: Android is not running (or not ready)\n", arg[0]);
        return DROID_APP_OFF;
    }
    snprintf(pidb, sizeof pidb, "%d", pid);
    if (kill(pid, 0) && errno == ESRCH) { fprintf(stderr, "lord-droid: %s: Android is not running\n", arg[0]); return DROID_APP_OFF; }
    {   /* the pid is the one in Android's unit, not a reused one (security review 2026-12-08) */
        char cp[64], ct[4096];
        snprintf(cp, sizeof cp, "/proc/%d/cgroup", pid);
        int cf = open(cp, O_RDONLY | O_CLOEXEC);
        ssize_t cn = cf >= 0 ? read(cf, ct, sizeof ct - 1) : -1;
        if (cf >= 0) close(cf);
        ct[cn > 0 ? cn : 0] = 0;
        if (cn <= 0 || !droid_cgroup_owns(ct, cg)) {
            fprintf(stderr, "lord-droid: %s: the state file's pid isn't in Android's unit\n", arg[0]);
            return DROID_APP_OFF;
        }
    }
    /* one install or remove at a time per person: held until exit */
    char lp[400];
    snprintf(lp, sizeof lp, "%s/app.lock", c->run);
    int lk = open(lp, O_RDWR | O_CREAT | O_NOFOLLOW | O_CLOEXEC, 0600);
    if (lk < 0) { fprintf(stderr, "lord-droid: %s: %s: %s\n", arg[0], lp, strerror(errno)); return DROID_APP_FAILED; }
    if (flock(lk, LOCK_EX | LOCK_NB)) {
        fprintf(stderr, "lord-droid: %s: another install or remove is running\n", arg[0]);
        return DROID_APP_BUSY;
    }
    struct sigaction sa = { .sa_handler = app_on_signal };
    sigaction(SIGTERM, &sa, NULL);
    sigaction(SIGINT, &sa, NULL);
    sigaction(SIGHUP, &sa, NULL);
    signal(SIGPIPE, SIG_IGN);
    app_busy(c, 1);                    /* also replaces a stale busy= left by a killed run */
    static char out[256 * 1024];
    const char *av[24];
    int rc = DROID_APP_FAILED, r, apk = -1;
    if (install) {
        /* Never stdin's bytes as they may be later: pm reads only an immutable copy whose SHA-256 was just checked
         * (admin.c's own sealed memfd, on which it ran lord-fdroid --apk, used as it is; anything else copied into a
         * private memfd and sealed first). A writer of stdin's file can't change what Android installs. */
        int why = DROID_APP_FAILED;
        apk = droid_app_seal(0, size, arg[4], &why);
        if (apk < 0) {
            fprintf(stderr, "lord-droid: install: %s\n", why == DROID_APP_MISMATCH ? "the APK's SHA-256 isn't the one asked for"
                    : why == DROID_APP_ARGS ? "stdin changed size or isn't a regular file of that size" : "could not copy the APK");
            rc = why;
            goto done;
        }
        if (droid_app_argv(DROID_APP_STEP_INSTALL, pidb, arg[3], av, 24) < 0) goto done;
        r = app_run(av, apk, out, sizeof out, DROID_APP_INSTALL_S);
        if (r == -2) {
            /* stopped or timed out once pm had the APK: system_server holds its own reference and may still commit
             * it (VM 154, 2026-12-08), so the outcome is unknown, not a failure; the caller re-reads Android's list */
            fprintf(stderr, "lord-droid: install: stopped while Android was installing; it may still finish\n");
            rc = DROID_APP_UNCONFIRMED;
            goto done;
        }
        int pm = droid_pm_status(out);
        if (r == -1 || r == 127) { fprintf(stderr, "lord-droid: install: could not enter Android\n"); goto done; }
        if (pm == 1) {
            out[strcspn(out, "\n")] = 0;
            fprintf(stderr, "lord-droid: install: Android refused it: %.300s\n", out);
            rc = DROID_APP_REFUSED;
            goto done;
        }
        /* whatever pm said (Success, nothing, a timeout), only the versionCode Android lists counts */
        unsigned long long got = 0;
        if (droid_app_argv(DROID_APP_STEP_VERSION, pidb, arg[1], av, 24) < 0) goto done;
        r = app_run(av, -1, out, sizeof out, DROID_APP_QUERY_S);
        int v = r == 0 ? droid_pkg_version(out, arg[1], &got) : -1;
        if (v == 1 && got == vc) rc = DROID_APP_OK;
        else {
            if (v == 1) fprintf(stderr, "lord-droid: install: Android lists versionCode %llu, not %llu\n", got, vc);
            else fprintf(stderr, "lord-droid: install: Android doesn't list %s\n", arg[1]);
            rc = DROID_APP_UNCONFIRMED;
        }
    } else {
        if (droid_app_argv(DROID_APP_STEP_SYSTEM, pidb, arg[1], av, 24) < 0) goto done;
        r = app_run(av, -1, out, sizeof out, DROID_APP_QUERY_S);
        int sys = r == 0 ? droid_pkg_listed(out, arg[1]) : -1;
        if (sys < 0) { fprintf(stderr, "lord-droid: remove: could not read Android's system packages\n"); goto done; }
        if (sys) { fprintf(stderr, "lord-droid: remove: %s is a system app\n", arg[1]); rc = DROID_APP_REFUSED; goto done; }
        if (droid_app_argv(DROID_APP_STEP_UNINSTALL, pidb, arg[1], av, 24) < 0) goto done;
        r = app_run(av, -1, out, sizeof out, DROID_APP_INSTALL_S);
        if (r == -1 || r == 127) { fprintf(stderr, "lord-droid: remove: could not enter Android\n"); goto done; }
        int pm = droid_pm_status(out);
        if (droid_app_argv(DROID_APP_STEP_LISTED, pidb, arg[1], av, 24) < 0) goto done;
        r = app_run(av, -1, out, sizeof out, DROID_APP_QUERY_S);
        int left = r == 0 ? droid_pkg_listed(out, arg[1]) : -1;
        if (left == 0) rc = DROID_APP_OK;                  /* gone (or never there): the outcome asked for */
        else if (left == 1 && pm == 1) { fprintf(stderr, "lord-droid: remove: Android refused to uninstall %s\n", arg[1]); rc = DROID_APP_FAILED; }
        else { fprintf(stderr, "lord-droid: remove: Android still lists %s\n", arg[1]); rc = DROID_APP_UNCONFIRMED; }
    }
done:
    if (apk > 0) close(apk);
    if (app_stop && rc != DROID_APP_OK && rc != DROID_APP_UNCONFIRMED) rc = DROID_APP_FAILED;
    app_busy(c, 0);
    close(lk);
    return rc;
}

int main(int argc, char **argv) {
    if (argc < 3) return usage();
    const char *cmd = argv[1];
    DroidCfg c;
    memset(&c, 0, sizeof c);
    c.net = 1;
    c.mem_max_mb = 4096;
    long nice_ = 0;
    int i = 2;
    for (; i < argc && argv[i][0] == '-'; i++) {
        if (!strcmp(argv[i], "--gpu") && i + 1 < argc) {
            if (!droid_render_name_ok(argv[++i])) { fprintf(stderr, "lord-droid: --gpu takes renderD128..renderD255\n"); return 2; }
            snprintf(c.render, sizeof c.render, "%s", argv[i]);
        } else if (!strcmp(argv[i], "--gralloc") && i + 1 < argc) {
            if (!droid_gralloc_ok(argv[++i])) return usage();
            snprintf(c.gralloc, sizeof c.gralloc, "%s", argv[i]);
        } else if (!strcmp(argv[i], "--nice") && i + 1 < argc) {
            char *e;
            nice_ = strtol(argv[++i], &e, 10);
            if (*e || nice_ < 0 || nice_ > 19) return usage();
        } else if (!strcmp(argv[i], "--display") && i + 1 < argc) {
            const char *d = argv[++i];
            if (d[0] != '/' || strstr(d, "/../") || strlen(d) >= sizeof c.test_display) return usage();
            snprintf(c.test_display, sizeof c.test_display, "%s", d);
        }
        else if (!strcmp(argv[i], "--multiwin")) c.multiwin = 1;
        else if (!strcmp(argv[i], "--no-net")) c.net = 0;
        else if (!strcmp(argv[i], "--native-route")) c.native_route = 1;
        else if (!strcmp(argv[i], "--sensors")) c.sensors = 1;
        else if (!strcmp(argv[i], "--location")) c.location = 1;
        else if (!strcmp(argv[i], "--mic")) c.mic = 1;
        else if (!strcmp(argv[i], "--microg")) c.microg = 1;
        else if (!strcmp(argv[i], "--locale") && i + 1 < argc) {
            if (!ctl_locale_ok(argv[++i]) || strlen(argv[i]) >= sizeof c.locale) return usage();
            snprintf(c.locale, sizeof c.locale, "%s", argv[i]);
        } else if (!strcmp(argv[i], "--tz") && i + 1 < argc) {
            if (!ctl_tz_ok(argv[++i]) || strlen(argv[i]) >= sizeof c.tz) return usage();
            snprintf(c.tz, sizeof c.tz, "%s", argv[i]);
        }
        else if (!strcmp(argv[i], "--mem") && i + 1 < argc) {
            c.mem_max_mb = strtoul(argv[++i], NULL, 10);
            if (c.mem_max_mb < 1024 || c.mem_max_mb > 65536) return usage();
        } else return usage();
    }
    if (i >= argc) return usage();
    char *end;
    errno = 0;
    unsigned long uid = strtoul(argv[i], &end, 10);
    if (errno || *end || !droid_uid_ok(uid)) { fprintf(stderr, "lord-droid: uid out of range\n"); return 2; }
    struct passwd *pw = getpwuid((uid_t)uid);
    if (!pw || !droid_name_ok(pw->pw_name, sizeof c.user)) { fprintf(stderr, "lord-droid: no such person\n"); return 2; }
    c.uid = (uid_t)uid;
    c.gid = pw->pw_gid;
    snprintf(c.user, sizeof c.user, "%s", pw->pw_name);
    if (droid_cfg_paths(&c)) return 2;
    char unit[64];
    snprintf(unit, sizeof unit, "lordos-android-%u.service", (unsigned)c.uid);

    if (!strcmp(cmd, "props")) {
        char b[2048];
        if (droid_props(b, sizeof b, &c) < 0) return 1;
        fputs(b, stdout);
        return 0;
    }
    if (geteuid() != 0) { fprintf(stderr, "lord-droid: needs root (LordOS: admin.c android-start/stop)\n"); return 1; }

    if (!strcmp(cmd, "run")) return droid_run(&c);
    if (!strcmp(cmd, "start")) {
        /* The unit's DeviceAllow=block-loop is resolved by systemd from /proc/devices when the unit starts: on the first
         * start after boot the loop driver may not be loaded yet, so no loop device is allowed and every image mount
         * fails with EPERM (VM 154, "no free loop device"). Opening loop-control loads it (devname:loop-control). */
        int lc = open("/dev/loop-control", O_RDWR | O_CLOEXEC);
        if (lc >= 0) close(lc);
        if (!droid_proc_has_loop()) fprintf(stderr, "lord-droid: the loop driver isn't loaded; the images can't be mounted\n");
        char self[512], mem[64], uidb[16];
        ssize_t n = readlink("/proc/self/exe", self, sizeof self - 1);
        if (n <= 0) return 1;
        self[n] = 0;
        snprintf(mem, sizeof mem, "MemoryMax=%luM", c.mem_max_mb);
        snprintf(uidb, sizeof uidb, "%u", (unsigned)c.uid);
        char unitarg[96];
        snprintf(unitarg, sizeof unitarg, "--unit=%s", unit);
        char *av[64];
        int k = 0;
        av[k++] = "/usr/bin/systemd-run";
        av[k++] = unitarg;
        av[k++] = "--description=LordOS Android";
        av[k++] = "--collect";
        av[k++] = "--service-type=exec";
        static char *const props[] = {
            "Delegate=yes", "TasksMax=8192", "KillMode=control-group", "TimeoutStopSec=25",
            /* hard limits Android's init raises to: it can't raise them itself in a user namespace */
            "LimitMEMLOCK=1G", "LimitRTPRIO=10", "LimitNICE=40",
            "DevicePolicy=closed",
            NULL };
        for (int j = 0; props[j]; j++) { av[k++] = "-p"; av[k++] = props[j]; }
        for (const char *const *d = droid_device_allow(); *d; d++) { av[k++] = "-p"; av[k++] = (char *)*d; }
        av[k++] = "-p"; av[k++] = mem;
        char nicep[32];
        if (nice_ > 0) { snprintf(nicep, sizeof nicep, "Nice=%ld", nice_); av[k++] = "-p"; av[k++] = nicep; }
        char devallow[64];
        if (c.render[0]) {      /* that one node; systemd resolves the path to its 226:<n> */
            snprintf(devallow, sizeof devallow, "DeviceAllow=/dev/dri/%s rwm", c.render);
            av[k++] = "-p"; av[k++] = devallow;
        }
        av[k++] = self;
        av[k++] = "run";
        if (c.render[0]) { av[k++] = "--gpu"; av[k++] = c.render; }
        if (c.gralloc[0]) { av[k++] = "--gralloc"; av[k++] = c.gralloc; }
        if (c.test_display[0]) { av[k++] = "--display"; av[k++] = c.test_display; }
        if (c.multiwin) av[k++] = "--multiwin";
        if (!c.net) av[k++] = "--no-net";
        if (c.native_route) av[k++] = "--native-route";
        if (c.sensors) av[k++] = "--sensors";
        if (c.location) av[k++] = "--location";
        if (c.mic) av[k++] = "--mic";
        if (c.microg) av[k++] = "--microg";
        if (c.locale[0]) { av[k++] = "--locale"; av[k++] = c.locale; }
        if (c.tz[0]) { av[k++] = "--tz"; av[k++] = c.tz; }
        av[k++] = uidb;
        av[k] = NULL;
        return run_wait(av) ? 1 : 0;
    }
    if (!strcmp(cmd, "mic-on") || !strcmp(cmd, "mic-off")) {
        /* written in place: the sound proxy holds this file open and re-reads its first byte every second */
        char p[300];
        snprintf(p, sizeof p, "%s/mic", c.run);
        int fd = open(p, O_WRONLY | O_CLOEXEC | O_NOFOLLOW);
        if (fd < 0) { fprintf(stderr, "lord-droid: not running\n"); return 1; }
        int ok = pwrite(fd, !strcmp(cmd, "mic-on") ? "1" : "0", 1, 0) == 1;
        close(fd);
        return ok ? 0 : 1;
    }
    if (!strcmp(cmd, "stop")) {
        /* a paused Android thawed first: systemd refuses to stop a unit frozen whole ("Cannot perform operation on
         * frozen unit", QA: lord-droid stop while paused), and a frozen init never sees the SIGTERM */
        char ucg[128];
        int ul = snprintf(ucg, sizeof ucg, "/sys/fs/cgroup/system.slice/%s", unit);
        int paused = ul > 0 && (size_t)ul < sizeof ucg ? droid_paused_bits(ucg) : 0;
        if (paused & DROID_PAUSED_UNIT) {
            char *tv[] = { "/usr/bin/systemctl", "thaw", unit, NULL };
            if (run_wait(tv)) fprintf(stderr, "lord-droid: could not thaw %s before stopping it\n", unit);
        }
        if ((paused & DROID_PAUSED_CHILD) && droid_child_thaw(ucg))
            fprintf(stderr, "lord-droid: could not thaw Android before stopping it\n");
        char *av[] = { "/usr/bin/systemctl", "stop", unit, NULL };
        if (run_wait(av)) return 1;
        int left = droid_leftover_mounts(&c, 1);   /* nothing of this person's Android stays mounted on the host */
        if (left < 0) { fprintf(stderr, "lord-droid: could not read the host's mounts after stop\n"); return 1; }
        if (left) { fprintf(stderr, "lord-droid: %d mount(s) left on the host after stop\n", left); return 1; }
        return 0;
    }
    if (!strcmp(cmd, "logs")) {
        char *av[] = { "/usr/bin/journalctl", "--no-pager", "-o", "short-monotonic", "-u", unit, NULL };
        return run_wait(av) ? 1 : 0;
    }
    int pid;
    double launcher;
    char cg[512];
    if (!strcmp(cmd, "status")) {
        if (read_state(&c, &pid, &launcher, cg, sizeof cg)) { printf("stopped\n"); return 3; }
        char p[64];
        snprintf(p, sizeof p, "/proc/%d", pid);
        struct stat st;
        if (stat(p, &st)) { printf("stopped\n"); return 3; }
        printf("running\ncontainer_pid=%d\nbase_uid=%u\n", pid, (unsigned)c.base);
        if (launcher >= 0) printf("launcher=up\nlauncher_after_s=%.2f\n", launcher);
        else printf("launcher=not yet\n");
        if (shared_state[0]) printf("shared=%s\n", shared_state);
        printf("memory_current_mib=%ld\nmemory_peak_mib=%ld\npids=%ld\n", read_num(cg, "memory.current") / 1048576,
               read_num(cg, "memory.peak") / 1048576, read_num(cg, "pids.current"));
        return 0;
    }
    if (!strcmp(cmd, "camera")) {
        if (i + 2 != argc || (strcmp(argv[i + 1], "lend") && strcmp(argv[i + 1], "return"))) return usage();
        if (read_state(&c, &pid, &launcher, cg, sizeof cg)) { fprintf(stderr, "lord-droid: not running\n"); return 1; }
        return droid_camera(&c, (pid_t)pid, !strcmp(argv[i + 1], "lend")) ? 1 : 0;
    }
    if (!strcmp(cmd, "app") && i + 1 < argc && (!strcmp(argv[i + 1], "share") || !strcmp(argv[i + 1], "share-targets"))) {
        /* arguments first (2), then whether Android runs (3) */
        char **arg = argv + i + 1;
        int n = argc - i - 1;
        if (!strcmp(arg[0], "share-targets")) {
            if (n < 2 || n > 1 + SHARE_TYPES_MAX) return usage();
            for (int j = 1; j < n; j++) if (!share_mime_ok(arg[j])) return usage();
        } else if (n != 3 || !share_pkg_ok(arg[1], SHARE_PKG_MAX) || !share_drop_id_ok(arg[2])) {
            return usage();
        }
        if (read_state(&c, &pid, &launcher, cg, sizeof cg)) { fprintf(stderr, "lord-droid: not running\n"); return SHARE_EXIT_OFF; }
        return app_share((pid_t)pid, arg, n);
    }
    if (!strcmp(cmd, "app") && i + 1 < argc && (!strcmp(argv[i + 1], "install") || !strcmp(argv[i + 1], "remove")))
        return app_store(&c, argv + i + 1, argc - i - 1);
    if (!strcmp(cmd, "app") && i + 1 < argc && !strcmp(argv[i + 1], "settings")) {
        /* the same grammar as the control socket's, checked again here */
        char line[CTL_LINE_MAX];
        size_t o = (size_t)snprintf(line, sizeof line, "settings");
        for (int j = i + 2; j < argc && o < sizeof line; j++) o += (size_t)snprintf(line + o, sizeof line - o, " %s", argv[j]);
        CtlReq rq;
        if (o >= sizeof line || ctl_parse(line, o, &rq) || rq.verb != CTL_SETTINGS) return usage();
        if (read_state(&c, &pid, &launcher, cg, sizeof cg)) { fprintf(stderr, "lord-droid: not running\n"); return SHARE_EXIT_OFF; }
        char t[16], out[4096];
        snprintf(t, sizeof t, "%d", pid);
        int bad = 0;
        for (int k = 0; k < rq.argc; k++) {
            const char *kv = rq.argv[k], *v = strchr(kv, '=') + 1;
            if (kv[0] == 'l') {
                bad |= droid_locale_apply(pid, v, 0);
            } else if (kv[0] == 't') {
                char *a1[] = { "/usr/bin/nsenter", "-t", t, "-a", "/system/bin/cmd", "alarm", "set-timezone", (char *)v, NULL };
                bad |= run_capture(a1, out, sizeof out, 5) != 0;
            } else if (kv[0] == 'd') {
                char *a1[] = { "/usr/bin/nsenter", "-t", t, "-a", "/system/bin/cmd", "uimode", "night", v[0] == '1' ? "yes" : "no", NULL };
                bad |= run_capture(a1, out, sizeof out, 5) != 0;
            } else {
                char json[160];
                snprintf(json, sizeof json, "{\"android.theme.customization.system_palette\":\"%s\","
                         "\"android.theme.customization.accent_color\":\"%s\"}", v, v);
                char *a1[] = { "/usr/bin/nsenter", "-t", t, "-a", "/system/bin/settings", "put", "secure",
                               "theme_customization_overlay_packages", json, NULL };
                bad |= run_capture(a1, out, sizeof out, 5) != 0;
            }
        }
        return bad ? 1 : 0;
    }
    if (!strcmp(cmd, "app") && i + 1 < argc && !strcmp(argv[i + 1], "stop")) {
        /* app <uid> stop <package>: the control socket's grammar again (and ctl_stop_pkg_ok); only a ready Android whose
         * state-file pid is in its own unit, never a paused one (nsenter would wait on the frozen init) */
        char line[CTL_LINE_MAX];
        CtlReq rq;
        if (i + 3 != argc) return usage();
        int o = snprintf(line, sizeof line, "stop %s", argv[i + 2]);
        if (o < 0 || (size_t)o >= sizeof line || ctl_parse(line, (size_t)o, &rq) || rq.verb != CTL_STOP) return usage();
        if (read_state(&c, &pid, &launcher, cg, sizeof cg) || launcher < 0 || (kill(pid, 0) && errno == ESRCH)) {
            fprintf(stderr, "lord-droid: stop: Android is not running (or not ready)\n");
            return SHARE_EXIT_OFF;
        }
        char cp[64], ct[4096];
        snprintf(cp, sizeof cp, "/proc/%d/cgroup", pid);
        int cf = open(cp, O_RDONLY | O_CLOEXEC);
        ssize_t cn = cf >= 0 ? read(cf, ct, sizeof ct - 1) : -1;
        if (cf >= 0) close(cf);
        ct[cn > 0 ? cn : 0] = 0;
        if (cn <= 0 || !droid_cgroup_owns(ct, cg)) { fprintf(stderr, "lord-droid: stop: the state file's pid isn't in Android's unit\n"); return SHARE_EXIT_OFF; }
        char ucg[128];
        int ul = snprintf(ucg, sizeof ucg, "/sys/fs/cgroup/system.slice/%s", unit);
        if (ul <= 0 || (size_t)ul >= sizeof ucg || droid_paused_bits(ucg)) { fprintf(stderr, "lord-droid: stop: Android is paused\n"); return SHARE_EXIT_OFF; }
        char t[16], out[4096];
        snprintf(t, sizeof t, "%d", pid);
        char *av[] = { "/usr/bin/nsenter", "-t", t, "-a", "/system/bin/am", "force-stop", "--user", "0", rq.argv[0], NULL };
        return run_capture(av, out, sizeof out, 10) ? 1 : 0;
    }
    if (!strcmp(cmd, "app") && i + 1 < argc && !strcmp(argv[i + 1], "resize")) {
        char line[CTL_LINE_MAX];
        CtlReq rq;
        if (i + 5 != argc) return usage();
        int o = snprintf(line, sizeof line, "resize %s %s %s", argv[i + 2], argv[i + 3], argv[i + 4]);
        if (o < 0 || (size_t)o >= sizeof line || ctl_parse(line, (size_t)o, &rq) || rq.verb != CTL_RESIZE) return usage();
        if (read_state(&c, &pid, &launcher, cg, sizeof cg)) { fprintf(stderr, "lord-droid: not running\n"); return SHARE_EXIT_OFF; }
        char t[16];
        snprintf(t, sizeof t, "%d", pid);
        static char dump[256 * 1024];
        char *ad[] = { "/usr/bin/nsenter", "-t", t, "-a", "/system/bin/dumpsys", "activity", "activities", NULL };
        run_capture(ad, dump, sizeof dump, 5);
        int task, l, tp, r, b;
        if (droid_task_of(dump, strlen(dump), rq.argv[0], &task, &l, &tp, &r, &b)) { fprintf(stderr, "lord-droid: no task for %s\n", rq.argv[0]); return 4; }
        if (l < 0 || tp < 0) { l = 0; tp = 0; }
        int w = atoi(rq.argv[1]), h = atoi(rq.argv[2]);
        char id[16], L[16], T[16], R[16], B[16], out[4096];
        snprintf(id, sizeof id, "%d", task);
        snprintf(L, sizeof L, "%d", l); snprintf(T, sizeof T, "%d", tp);
        snprintf(R, sizeof R, "%d", l + w); snprintf(B, sizeof B, "%d", tp + h);
        char *ar[] = { "/usr/bin/nsenter", "-t", t, "-a", "/system/bin/am", "task", "resize", id, L, T, R, B, NULL };
        return run_capture(ar, out, sizeof out, 5) ? 1 : 0;
    }
    if (!strcmp(cmd, "app") && i + 1 < argc && !strcmp(argv[i + 1], "info")) {
        /* app <uid> info <package>: Android's App info screen (APPLICATION_DETAILS_SETTINGS) for that package, as
         * Android's root, freeform like `launch`; fixed argv, no shell; the package by the grammar */
        if (i + 3 != argc || !pkg_ok(argv[i + 2]) || strlen(argv[i + 2]) > SHARE_PKG_MAX) return usage();
        if (read_state(&c, &pid, &launcher, cg, sizeof cg)) { fprintf(stderr, "lord-droid: not running\n"); return SHARE_EXIT_OFF; }
        char t[16], data[16 + SHARE_PKG_MAX], out[4096];
        snprintf(t, sizeof t, "%d", pid);
        snprintf(data, sizeof data, "package:%s", argv[i + 2]);
        char *sp[] = { "/usr/bin/nsenter", "-t", t, "-a", "/system/bin/setprop", "waydroid.active_apps", "com.android.settings", NULL };
        run_capture(sp, out, sizeof out, 5);
        char *wk[] = { "/usr/bin/nsenter", "-t", t, "-a", "/system/bin/cmd", "power", "wakeup", NULL };   /* see launch */
        run_capture(wk, out, sizeof out, 5);
        char *av[] = { "/usr/bin/nsenter", "-t", t, "-a", "/system/bin/am", "start", "-W", "--windowingMode", "5",
                       "-a", "android.settings.APPLICATION_DETAILS_SETTINGS", "-d", data, NULL };
        execv(av[0], av);
        return 127;
    }
    if (!strcmp(cmd, "app")) {
        /* app <uid> launch <package>: open an app as its own LordOS window. In multi-window mode Waydroid's
         * hwcomposer gives tasks their own windows only once waydroid.active_apps names an app (unset, it stays
         * in closed mode and shows nothing), so set it, then start the app's launcher activity in freeform windowing (5):
         * Android 16 puts it in the display's desk as a task of its own size, which the hwcomposer shows as a normal-size
         * LordOS window (a plain start lands fullscreen until a desk is active). The package is
         * checked (letters, digits, '_' and dots) before it goes into the shell command. Right after
         * sys.boot_completed the package manager can still answer "No activity found" for an app in /data, so the
         * lookup is retried for at most 10 s (20 tries, 0.5 s apart) before giving up.
         * Android is woken first (`cmd power wakeup`, what WayDroidService's own launches do in wakeUpDevice): asleep,
         * SurfaceFlinger composes nothing, so an activity started then never gets a LordOS window. ws237's NewPipe:
         * started while Android slept (TaskInfo isSleeping=true, am start's LaunchState UNKNOWN), its first-run
         * permission dialog on top, and no window ever mapped; a second launch only delivered the intent to it. */
        if (i + 3 != argc || strcmp(argv[i + 1], "launch") || !pkg_ok(argv[i + 2])) return usage();
        if (read_state(&c, &pid, &launcher, cg, sizeof cg)) { fprintf(stderr, "lord-droid: not running\n"); return 1; }
        char t[16], sh[1024];
        const char *p = argv[i + 2];
        snprintf(t, sizeof t, "%d", pid);
        /* Then the app's process is watched for DROID_LAUNCH_WATCH_S: gone by then (it crashed as it opened: VLC's own
         * service crash on a cold start, LordOS QA 2026-12-14 C-1, the card shown for 30 ms), the launch ends with
         * DROID_LAUNCH_DIED and the state file says launch_failed=<package> <unix seconds> (launch_failed_note), so
         * LordOS can tell the person instead of waiting for a window that won't come. */
        snprintf(sh, sizeof sh,
                 "setprop waydroid.active_apps %s || exit 1; cmd power wakeup >/dev/null 2>&1; n=0; "
                 "while :; do a=$(cmd package resolve-activity --brief -a android.intent.action.MAIN "
                 "-c android.intent.category.LAUNCHER %s | tail -1); "
                 "case $a in */*) am start -W --windowingMode 5 -n \"$a\" || exit 1; sleep %d; "
                 "pidof %s >/dev/null && exit 0; echo \"the app closed right after it opened\" >&2; exit %d ;; esac; "
                 "n=$((n + 1)); [ $n -lt 20 ] || break; sleep 0.5; done; "
                 "echo \"no launcher activity\" >&2; exit 1",
                 p, p, DROID_LAUNCH_WATCH_S, p, DROID_LAUNCH_DIED);
        launch_failed_note(&c, NULL);           /* a new launch: the last one's failure is no longer news */
        char *av[] = { "/usr/bin/nsenter", "-t", t, "-a", "/system/bin/sh", "-c", sh, NULL };
        pid_t ch = fork();
        if (ch < 0) return 1;
        if (ch == 0) { execv(av[0], av); _exit(127); }
        int st = 0;
        while (waitpid(ch, &st, 0) < 0 && errno == EINTR) {}
        int code = WIFEXITED(st) ? WEXITSTATUS(st) : 1;
        if (code == DROID_LAUNCH_DIED) {
            char v[DROID_APP_PKG_MAX + 16];
            snprintf(v, sizeof v, "%s %lld", p, (long long)time(NULL));
            launch_failed_note(&c, v);
        }
        return code;
    }
    if (!strcmp(cmd, "shell")) {
        if (read_state(&c, &pid, &launcher, cg, sizeof cg)) { fprintf(stderr, "lord-droid: not running\n"); return 1; }
        char t[16];
        snprintf(t, sizeof t, "%d", pid);
        char *av[64];
        int k = 0;
        av[k++] = "/usr/bin/nsenter";
        av[k++] = "-t"; av[k++] = t;
        av[k++] = "-a";
        av[k++] = "/system/bin/sh";
        if (i + 1 < argc) {
            av[k++] = "-c";
            static char buf[4096];
            size_t o = 0;
            for (int j = i + 1; j < argc && o < sizeof buf - 2; j++)
                o += (size_t)snprintf(buf + o, sizeof buf - o, "%s%s", j > i + 1 ? " " : "", argv[j]);
            av[k++] = buf;
        }
        av[k] = NULL;
        execv(av[0], av);
        return 127;
    }
    return usage();
}
