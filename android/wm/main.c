/* lord-droid-wm — the person's session glue for Android windows on LordOS (prototype, branch proto/wm).
 *
 *   lord-droid-wm sync  [--list FILE]          write one launcher entry per Android app + checked icon copies
 *   lord-droid-wm watch [--list FILE] [--interval SECONDS]
 *                                              sync again whenever Android's app list or icons change
 *   lord-droid-wm launch PACKAGE               start an app (package grammar checked, fixed argv, no shell)
 *   lord-droid-wm share PACKAGE DROP-ID        hand ~/Android/From LordOS/DROP-ID/ to that app's send screen
 *   lord-droid-wm share-targets MIME...        the apps that accept those types (1 to 8)
 *                                              (both: docs/proto/android-share-dnd.md §9; arguments checked again,
 *                                              exit 2 when refused, then `<prog> app share…` with a fixed argv)
 *   lord-droid-wm props                        the Android properties LordOS wants (multi-window etc.)
 *   lord-droid-wm settings                     the Android settings LordOS wants (no on-screen keyboard with a real one)
 *
 * Prototype back end: stock Waydroid (`/usr/bin/waydroid app list|launch`, icons in
 * $XDG_DATA_HOME/waydroid/data/icons). In the product the same code takes the list and icon bytes from lord-droidd
 * over binder and the files are written by lord-server (the applications folder is protected in LordOS); see
 * docs/proto/wm-lordos-needs.md. Desktop ids are "waydroid.<package>" on purpose: that is the app id Android's
 * composer gives each window, and LordOS's Dock matches a window to the .desktop whose id equals its app id.
 *
 * Our image (lordos-android) has its own exporter, LordOSIconExport (docs/ANDROID.md §3.2): it writes
 * /data/lordos/icons/apps.list (the `waydroid app list` text, first line DW_EXPORT_MAGIC) and one 256x256 RGBA PNG per
 * app next to it, the list last. `--list` reads that file; its icons are then taken from the list's own folder (unless
 * LORD_DROID_ICONS says otherwise) and must pass dw_png_check_export. The list carries a CRC of every icon and the
 * app's version, so `watch --list` re-syncs on installs, removals, updates and icon changes.
 */
#include "droidwm.h"
#include "../launcher/share.h"

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <spawn.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

extern char **environ;

#define LIST_MAX (1 << 20)
static const char *prog = "/usr/bin/waydroid";

static void die(const char *m) { fprintf(stderr, "lord-droid-wm: %s\n", m); exit(1); }

static void data_home(char *out, size_t n) {
    const char *x = getenv("XDG_DATA_HOME"), *h = getenv("HOME");
    if (x && x[0] == '/') snprintf(out, n, "%s", x);
    else if (h && h[0] == '/') snprintf(out, n, "%s/.local/share", h);
    else die("no HOME");
}

static int mkdirs(const char *path) {
    char p[4096];
    snprintf(p, sizeof p, "%s", path);
    for (char *s = p + 1; *s; s++)
        if (*s == '/') { *s = 0; if (mkdir(p, 0700) && errno != EEXIST) return -1; *s = '/'; }
    return mkdir(p, 0700) && errno != EEXIST ? -1 : 0;
}

/* runs prog with argv (no shell), returns its stdout (at most LIST_MAX bytes, 20 s) or NULL */
static char *run_capture(char *const argv[], size_t *len) {
    int pfd[2];
    if (pipe2(pfd, O_CLOEXEC)) return NULL;
    posix_spawn_file_actions_t fa;
    posix_spawn_file_actions_init(&fa);
    posix_spawn_file_actions_adddup2(&fa, pfd[1], 1);
    posix_spawn_file_actions_addopen(&fa, 0, "/dev/null", O_RDONLY, 0);
    pid_t pid;
    int rc = posix_spawn(&pid, argv[0], &fa, NULL, argv, environ);
    posix_spawn_file_actions_destroy(&fa);
    close(pfd[1]);
    if (rc) { close(pfd[0]); return NULL; }
    char *buf = malloc(LIST_MAX + 1);
    size_t n = 0;
    time_t until = time(NULL) + 20;
    while (buf && n < LIST_MAX) {
        struct pollfd p = { .fd = pfd[0], .events = POLLIN };
        int left = (int)(until - time(NULL));
        if (left <= 0 || poll(&p, 1, left * 1000) <= 0) break;
        ssize_t r = read(pfd[0], buf + n, LIST_MAX - n);
        if (r <= 0) break;
        n += (size_t)r;
    }
    close(pfd[0]);
    kill(pid, SIGTERM);
    waitpid(pid, NULL, 0);
    if (!buf) return NULL;
    buf[n] = 0;
    *len = n;
    return buf;
}

static char *read_file_at(int dirfd, const char *name, size_t max, size_t *len) {
    int fd = openat(dirfd, name, O_RDONLY | O_NOFOLLOW | O_CLOEXEC | O_NONBLOCK);
    if (fd < 0) return NULL;
    struct stat st;
    if (fstat(fd, &st) || !S_ISREG(st.st_mode) || (size_t)st.st_size > max) { close(fd); return NULL; }
    char *b = malloc((size_t)st.st_size + 1);
    size_t n = 0;
    while (b && n < (size_t)st.st_size) {
        ssize_t r = read(fd, b + n, (size_t)st.st_size - n);
        if (r <= 0) break;
        n += (size_t)r;
    }
    close(fd);
    if (!b || n != (size_t)st.st_size) { free(b); return NULL; }
    b[n] = 0;
    *len = n;
    return b;
}

/* dir/name ← data, through a temporary file and rename, mode 0644; never follows a link at name */
static int write_atomic(const char *dir, const char *name, const void *data, size_t n) {
    char tmp[4096], dst[4096];
    snprintf(tmp, sizeof tmp, "%s/.%s.tmp%d", dir, name, (int)getpid());
    snprintf(dst, sizeof dst, "%s/%s", dir, name);
    int fd = open(tmp, O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW | O_CLOEXEC, 0644);
    if (fd < 0) return -1;
    int ok = write(fd, data, n) == (ssize_t)n && !fsync(fd);
    close(fd);
    if (!ok || rename(tmp, dst)) { unlink(tmp); return -1; }
    return 0;
}

static int same_file(const char *path, const char *data, size_t n) {
    size_t l;
    char *b = read_file_at(AT_FDCWD, path, 1 << 16, &l);
    int same = b && l == n && !memcmp(b, data, n);
    free(b);
    return same;
}

static char *app_list(const char *file, size_t *len) {
    if (file) return read_file_at(AT_FDCWD, file, LIST_MAX, len);
    char *argv[] = { (char *)prog, "app", "list", NULL };
    return run_capture(argv, len);
}

typedef struct { int written, same, icons, icon_bad, removed, bad, apps; } Stats;

static int do_sync(const char *list_file, int verbose, Stats *st) {
    memset(st, 0, sizeof *st);
    size_t len = 0;
    char *text = app_list(list_file, &len);
    if (!text) { fprintf(stderr, "lord-droid-wm: no app list (is Android running?)\n"); return -1; }
    static DwApp apps[DW_APPS_MAX];
    int n = dw_applist_parse(text, len, apps, DW_APPS_MAX, &st->bad);
    int strict = dw_applist_is_export(text, len);
    free(text);
    st->apps = n;

    char dh[3000], appdir[4096], icondir[4096], srcdir[4096];
    data_home(dh, sizeof dh);
    snprintf(appdir, sizeof appdir, "%s/applications", dh);
    snprintf(icondir, sizeof icondir, "%s/lordos/android/icons", dh);
    const char *ie = getenv("LORD_DROID_ICONS");       /* where Android's icon exports are (default: Waydroid's) */
    const char *slash = list_file ? strrchr(list_file, '/') : NULL;
    if (ie && ie[0] == '/') snprintf(srcdir, sizeof srcdir, "%.4000s", ie);
    else if (slash && list_file[0] == '/') snprintf(srcdir, sizeof srcdir, "%.*s", (int)(slash - list_file) + 1, list_file);
    else snprintf(srcdir, sizeof srcdir, "%s/waydroid/data/icons", dh);
    if (mkdirs(appdir) || mkdirs(icondir)) die("cannot create the applications or icon folder");
    int srcfd = open(srcdir, O_RDONLY | O_DIRECTORY | O_CLOEXEC);

    for (int i = 0; i < n; i++) {
        char name[DW_PKG_MAX + 16], icon[4096] = "", txt[8192];
        snprintf(name, sizeof name, "%.200s.png", apps[i].pkg);
        size_t il;
        char *png = srcfd >= 0 ? read_file_at(srcfd, name, DW_ICON_MAX, &il) : NULL;
        if (png) {
            uint32_t w, h;
            const char *why = strict ? dw_png_check_export((unsigned char *)png, il)
                                     : dw_png_check((unsigned char *)png, il, &w, &h);
            char dst[4096];
            snprintf(dst, sizeof dst, "%.3800s/%.210s", icondir, name);
            if (why) {
                st->icon_bad++;
                if (verbose) fprintf(stderr, "icon %s refused: %s\n", apps[i].pkg, why);
            } else if (same_file(dst, png, il) || !write_atomic(icondir, name, png, il)) {
                snprintf(icon, sizeof icon, "%s", dst);
                st->icons++;
            }
            free(png);
        }
        int hidden = !apps[i].launcher || dw_pkg_hidden(apps[i].pkg);
        int l = dw_desktop_render(&apps[i], prog, icon, hidden, txt, sizeof txt);
        if (l < 0) continue;
        char fname[DW_PKG_MAX + 32], full[4200];
        snprintf(fname, sizeof fname, "waydroid.%.200s.desktop", apps[i].pkg);
        snprintf(full, sizeof full, "%.3900s/%.230s", appdir, fname);
        if (same_file(full, txt, (size_t)l)) { st->same++; continue; }
        if (!write_atomic(appdir, fname, txt, (size_t)l)) {
            st->written++;
            if (verbose) printf("wrote %s (%s)\n", fname, apps[i].label);
        }
    }
    if (srcfd >= 0) close(srcfd);

    /* the "Android" entry */
    char txt[2048], mainicon[4096] = "";
    snprintf(mainicon, sizeof mainicon, "%s/lordos/android/icons/com.android.settings.png", dh);
    if (access(mainicon, R_OK)) mainicon[0] = 0;
    int l = dw_desktop_render_main(prog, mainicon, txt, sizeof txt);
    char full[4200];
    snprintf(full, sizeof full, "%s/lordos-android.desktop", appdir);
    if (l > 0 && !same_file(full, txt, (size_t)l)) write_atomic(appdir, "lordos-android.desktop", txt, (size_t)l);

    /* entries we wrote for apps that are gone (ours carry X-LordOS-Android=<pkg>; others are left alone) */
    DIR *d = opendir(appdir);
    struct dirent *de;
    while (d && (de = readdir(d))) {
        size_t nl = strlen(de->d_name);
        if (nl < 18 || strncmp(de->d_name, "waydroid.", 9) || strcmp(de->d_name + nl - 8, ".desktop")) continue;
        char pkg[DW_PKG_MAX + 1];
        if (nl - 17 > DW_PKG_MAX) continue;
        memcpy(pkg, de->d_name + 9, nl - 17);
        pkg[nl - 17] = 0;
        int found = 0;
        for (int i = 0; i < n && !found; i++) found = !strcmp(apps[i].pkg, pkg);
        if (found) continue;
        size_t fl;
        int dfd = dirfd(d);
        char *b = read_file_at(dfd, de->d_name, 1 << 16, &fl);
        if (b && strstr(b, "\nX-LordOS-Android=") && !unlinkat(dfd, de->d_name, 0)) {
            st->removed++;
            char ic[DW_PKG_MAX + 8];
            snprintf(ic, sizeof ic, "%s.png", pkg);
            int ifd = open(icondir, O_RDONLY | O_DIRECTORY | O_CLOEXEC);
            if (ifd >= 0) { unlinkat(ifd, ic, 0); close(ifd); }
        }
        free(b);
    }
    if (d) closedir(d);
    return 0;
}

static unsigned long hash_list(const char *list_file) {
    size_t len = 0;
    char *t = app_list(list_file, &len);
    unsigned long h = 5381;
    for (size_t i = 0; t && i < len; i++) h = h * 33 + (unsigned char)t[i];
    free(t);
    return t ? h : 0;
}

static int cmd_props(void) {
    /* what LordOS wants Android's composer to do (set once with `waydroid prop set`, product: lord-droid's
     * build.prop overlay) */
    puts("persist.waydroid.multi_windows=true");
    puts("persist.waydroid.cursor_on_subsurface=true");
    puts("persist.waydroid.suspend=true");
    puts("persist.waydroid.uevent=false");
    return 0;
}

/* Android settings LordOS wants (measured on the test VM, docs/proto/wm-lordos-needs.md): with a hardware keyboard
 * the on-screen keyboard must not open, or it maps as its own "waydroid.InputMethod" window over the screen and
 * takes the focus. Printed as `namespace key value` for `settings put`; lord-droidd applies them in the product. */
static int cmd_settings(void) {
    puts("secure show_ime_with_hard_keyboard 0");
    return 0;
}

int main(int argc, char **argv) {
    const char *e = getenv("LORD_DROID_PROG");
    if (e && e[0] == '/') prog = e;
    if (argc < 2) {
        fprintf(stderr, "usage: lord-droid-wm sync [--list FILE] | watch [--list FILE] [--interval S] | launch PACKAGE | props | settings\n"
                        "       lord-droid-wm share PACKAGE DROP-ID | share-targets MIME...\n");
        return 2;
    }
    if (!strcmp(argv[1], "props")) return cmd_props();
    if (!strcmp(argv[1], "settings")) return cmd_settings();
    if (!strcmp(argv[1], "launch")) {
        if (argc != 3 || !dw_pkg_ok(argv[2])) die("launch: not a package name");
        char *av[] = { (char *)prog, "app", "launch", argv[2], NULL };
        execve(prog, av, environ);
        die("cannot run the launcher");
    }
    if (!strcmp(argv[1], "share")) {
        if (argc != 4 || !dw_pkg_ok(argv[2]) || !share_pkg_ok(argv[2], SHARE_PKG_MAX) || !share_drop_id_ok(argv[3])) {
            fprintf(stderr, "lord-droid-wm: share: refused arguments\n");
            return SHARE_EXIT_ARGS;
        }
        char *av[] = { (char *)prog, "app", "share", argv[2], argv[3], NULL };
        execve(prog, av, environ);
        die("cannot run the launcher");
    }
    if (!strcmp(argv[1], "share-targets")) {
        if (argc < 3 || argc > 2 + SHARE_TYPES_MAX) {
            fprintf(stderr, "lord-droid-wm: share-targets: 1 to %d types\n", SHARE_TYPES_MAX);
            return SHARE_EXIT_ARGS;
        }
        char *av[3 + SHARE_TYPES_MAX + 1];
        av[0] = (char *)prog; av[1] = "app"; av[2] = "share-targets";
        for (int i = 2; i < argc; i++) {
            if (!share_mime_ok(argv[i])) { fprintf(stderr, "lord-droid-wm: share-targets: refused type\n"); return SHARE_EXIT_ARGS; }
            av[i + 1] = argv[i];
        }
        av[argc + 1] = NULL;
        execve(prog, av, environ);
        die("cannot run the launcher");
    }
    const char *list = NULL;
    int every = 5;
    for (int i = 2; i + 1 < argc; i += 2) {
        if (!strcmp(argv[i], "--list")) list = argv[i + 1];
        else if (!strcmp(argv[i], "--interval")) every = atoi(argv[i + 1]);
        else die("unknown option");
    }
    if (argc % 2) die("an option without its value");
    if (!strcmp(argv[1], "sync")) {
        Stats st;
        if (do_sync(list, 1, &st)) return 1;
        printf("apps %d, entries written %d, unchanged %d, icons %d (refused %d), removed %d, bad names %d\n",
               st.apps, st.written, st.same, st.icons, st.icon_bad, st.removed, st.bad);
        return 0;
    }
    if (!strcmp(argv[1], "watch")) {
        if (every < 1 || every > 3600) every = 5;
        unsigned long last = 0;
        for (;;) {
            unsigned long h = hash_list(list);
            if (h && h != last) {
                Stats st;
                if (!do_sync(list, 1, &st)) {
                    last = h;
                    printf("sync: apps %d, written %d, removed %d\n", st.apps, st.written, st.removed);
                    fflush(stdout);
                }
            }
            sleep((unsigned)every);
        }
    }
    fprintf(stderr, "lord-droid-wm: unknown command %s\n", argv[1]);
    return 2;
}
