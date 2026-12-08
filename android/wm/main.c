/* lord-droid-wm — the person's session glue for Android windows on LordOS.
 *
 *   lord-droid-wm sync  [--list FILE]          write one launcher entry per Android app + checked icon copies
 *   lord-droid-wm watch [--list FILE] [--interval SECONDS]
 *                                              sync again whenever Android's app list or icons change
 *   lord-droid-wm launch PACKAGE               start an app (package grammar checked, fixed argv, no shell)
 *   lord-droid-wm info PACKAGE                 Android's App info screen for that app (same rules)
 *   lord-droid-wm share PACKAGE DROP-ID        hand ~/Android/From LordOS/DROP-ID/ to that app's send screen
 *   lord-droid-wm share-targets MIME...        the apps that accept those types (1 to 8)
 *                                              (both: docs/proto/android-share-dnd.md §9; arguments checked again,
 *                                              exit 2 when refused)
 *   lord-droid-wm props                        the Android properties LordOS wants (multi-window etc.)
 *   lord-droid-wm settings                     the Android settings LordOS wants (no on-screen keyboard with a real one)
 *
 * Back end: LordOS's own launcher, never Waydroid. launch, share and share-targets run
 * `/usr/lib/lordos/bin/lord-droid app <the caller's uid> launch|share|share-targets …` with a fixed argv and no shell
 * (the uid is getuid(), never an argument). lord-droid needs root for those (it enters Android's namespaces), and
 * lord-droid-wm runs as the person, so on LordOS they work only once the privilege step between the two is approved
 * (packaging/README.md, "Known gap"); until then lord-droid answers "needs root" and lord-droid-wm exits with its code.
 *
 * sync and watch read the export of our image's LordOSIconExport (docs/ANDROID.md §3.2): apps.list (first line
 * DW_EXPORT_MAGIC) and one 256x256 RGBA PNG per app, in Android's /data/lordos/icons, which is
 * /var/lib/lordos/android/<uid>/data/lordos/icons on the host. That tree is Android's: every component is opened with
 * O_NOFOLLOW from a fixed root, files must be regular and within the size caps, and only the export format is taken
 * (dw_applist_is_export, dw_png_check_export). `--list FILE` reads another copy of apps.list (its icons next to it), for
 * tests. Desktop ids are "waydroid.<package>" on purpose: that is the app id Android's composer gives each window, and
 * LordOS's Dock matches a window to the .desktop whose id equals its app id; each entry's Exec is
 * "/usr/lib/lordos/bin/lord-droid-wm launch <package>", run by LordOS after it starts or thaws Android
 * (LordOS sdk/apps.js). The list carries a CRC of every icon and the app's version, so `watch` re-syncs on installs,
 * removals, updates and icon changes.
 */
#include "droidwm.h"
#include "../launcher/share.h"

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

extern char **environ;

#define LIST_MAX (1 << 20)
#define WM_PROG     "/usr/lib/lordos/bin/lord-droid-wm"     /* what the entries' Exec= runs */
#define EXPORT_ROOT "/var/lib/lordos/android"               /* lord-droid's DROID_VARDIR */
static const char *prog = "/usr/lib/lordos/bin/lord-droid";  /* LORD_DROID_PROG (absolute) overrides it, for tests */
static const char *export_root = EXPORT_ROOT;               /* LORD_DROID_EXPORT_ROOT, for tests */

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

/* Android's export folder, <root>/<uid>/data/lordos/icons, opened one component at a time without following links
 * (Android owns everything below data/); a directory fd or -1 */
static int export_dir(void) {
    char uid[16];
    snprintf(uid, sizeof uid, "%u", (unsigned)getuid());
    const char *const steps[] = { uid, "data", "lordos", "icons", NULL };
    int fd = open(export_root, O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
    for (int i = 0; fd >= 0 && steps[i]; i++) {
        int next = openat(fd, steps[i], O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
        close(fd);
        fd = next;
    }
    return fd;
}

/* the list text and the folder its icons are in (*dirfd, or -1): --list FILE, else Android's export */
static char *app_list(const char *file, size_t *len, int *dirfd) {
    *dirfd = -1;
    if (file) {
        char dir[4096];
        const char *slash = strrchr(file, '/');
        if (slash && slash != file) snprintf(dir, sizeof dir, "%.*s", (int)(slash - file), file);
        else snprintf(dir, sizeof dir, "%s", slash ? "/" : ".");
        char *t = read_file_at(AT_FDCWD, file, LIST_MAX, len);
        if (t) *dirfd = open(dir, O_RDONLY | O_DIRECTORY | O_CLOEXEC);
        return t;
    }
    int d = export_dir();
    if (d < 0) return NULL;
    char *t = read_file_at(d, "apps.list", LIST_MAX, len);
    if (!t) { close(d); return NULL; }
    *dirfd = d;
    return t;
}

typedef struct { int written, same, icons, icon_bad, removed, bad, apps; } Stats;

static int do_sync(const char *list_file, int verbose, Stats *st) {
    memset(st, 0, sizeof *st);
    size_t len = 0;
    int srcfd = -1;
    char *text = app_list(list_file, &len, &srcfd);
    if (!text) { fprintf(stderr, "lord-droid-wm: no app list (has Android started once, with LordOS's image?)\n"); return -1; }
    if (!dw_applist_is_export(text, len)) {             /* only LordOSIconExport's format is taken */
        fprintf(stderr, "lord-droid-wm: the app list is not LordOSIconExport's\n");
        free(text);
        if (srcfd >= 0) close(srcfd);
        return -1;
    }
    static DwApp apps[DW_APPS_MAX];
    int n = dw_applist_parse(text, len, apps, DW_APPS_MAX, &st->bad);
    free(text);
    st->apps = n;

    char dh[3000], appdir[4096], icondir[4096];
    data_home(dh, sizeof dh);
    snprintf(appdir, sizeof appdir, "%s/applications", dh);
    snprintf(icondir, sizeof icondir, "%s/lordos/android/icons", dh);
    if (mkdirs(appdir) || mkdirs(icondir)) die("cannot create the applications or icon folder");

    for (int i = 0; i < n; i++) {
        char name[DW_PKG_MAX + 16], icon[4096] = "", txt[8192];
        snprintf(name, sizeof name, "%.200s.png", apps[i].pkg);
        size_t il;
        char *png = srcfd >= 0 ? read_file_at(srcfd, name, DW_ICON_MAX, &il) : NULL;
        if (png) {
            const char *why = dw_png_check_export((unsigned char *)png, il);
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
        int l = dw_desktop_render(&apps[i], WM_PROG, icon, hidden, txt, sizeof txt);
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

    /* the old "Android" entry (Waydroid's full UI, show-full-ui): LordOS has no such verb, so it goes */
    {
        size_t fl;
        char full[4200];
        snprintf(full, sizeof full, "%s/lordos-android.desktop", appdir);
        char *b = read_file_at(AT_FDCWD, full, 1 << 16, &fl);
        if (b && strstr(b, "\nX-LordOS-Android=main\n")) unlink(full);
        free(b);
    }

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
    int dfd;
    char *t = app_list(list_file, &len, &dfd);
    if (dfd >= 0) close(dfd);
    unsigned long h = 5381;
    for (size_t i = 0; t && i < len; i++) h = h * 33 + (unsigned char)t[i];
    free(t);
    return t ? h : 0;
}

static int cmd_props(void) {
    /* what LordOS wants Android's composer to do (lord-droid's waydroid.prop; these are the names Android's
     * composer reads) */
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
    e = getenv("LORD_DROID_EXPORT_ROOT");
    if (e && e[0] == '/') export_root = e;
    char uid[16];                                           /* the caller's own uid: lord-droid app <uid> … */
    snprintf(uid, sizeof uid, "%u", (unsigned)getuid());
    if (argc < 2) {
        fprintf(stderr, "usage: lord-droid-wm sync [--list FILE] | watch [--list FILE] [--interval S] | launch PACKAGE | info PACKAGE | props | settings\n"
                        "       lord-droid-wm share PACKAGE DROP-ID | share-targets MIME...\n");
        return 2;
    }
    if (!strcmp(argv[1], "props")) return cmd_props();
    if (!strcmp(argv[1], "settings")) return cmd_settings();
    if (!strcmp(argv[1], "launch")) {
        if (argc != 3 || !dw_pkg_ok(argv[2])) die("launch: not a package name");
        char *av[] = { (char *)prog, "app", uid, "launch", argv[2], NULL };
        execve(prog, av, environ);
        die("cannot run the launcher");
    }
    if (!strcmp(argv[1], "info")) {
        if (argc != 3 || !dw_pkg_ok(argv[2])) die("info: not a package name");
        /* and an installed Android app as LordOS knows it: the entry sync wrote for it (X-LordOS-Android=<pkg>) */
        char dh[3000], ent[4096], want[DW_PKG_MAX + 24];
        data_home(dh, sizeof dh);
        snprintf(ent, sizeof ent, "%s/applications/waydroid.%.200s.desktop", dh, argv[2]);
        snprintf(want, sizeof want, "\nX-LordOS-Android=%s\n", argv[2]);
        size_t el;
        char *b = read_file_at(AT_FDCWD, ent, 1 << 16, &el);
        int installed = b && strstr(b, want);
        free(b);
        if (!installed) die("info: not an installed Android app");
        char *av[] = { (char *)prog, "app", uid, "info", argv[2], NULL };
        execve(prog, av, environ);
        die("cannot run the launcher");
    }
    if (!strcmp(argv[1], "share")) {
        if (argc != 4 || !dw_pkg_ok(argv[2]) || !share_pkg_ok(argv[2], SHARE_PKG_MAX) || !share_drop_id_ok(argv[3])) {
            fprintf(stderr, "lord-droid-wm: share: refused arguments\n");
            return SHARE_EXIT_ARGS;
        }
        char *av[] = { (char *)prog, "app", uid, "share", argv[2], argv[3], NULL };
        execve(prog, av, environ);
        die("cannot run the launcher");
    }
    if (!strcmp(argv[1], "share-targets")) {
        if (argc < 3 || argc > 2 + SHARE_TYPES_MAX) {
            fprintf(stderr, "lord-droid-wm: share-targets: 1 to %d types\n", SHARE_TYPES_MAX);
            return SHARE_EXIT_ARGS;
        }
        char *av[4 + SHARE_TYPES_MAX + 1];
        av[0] = (char *)prog; av[1] = "app"; av[2] = uid; av[3] = "share-targets";
        for (int i = 2; i < argc; i++) {
            if (!share_mime_ok(argv[i])) { fprintf(stderr, "lord-droid-wm: share-targets: refused type\n"); return SHARE_EXIT_ARGS; }
            av[i + 2] = argv[i];
        }
        av[argc + 2] = NULL;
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
