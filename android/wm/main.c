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
 * Back end: LordOS's own launcher, never Waydroid, through the person's control socket of the running Android
 * (/run/lordos-android/<uid>/ctl.sock, android/launcher/ctlproto.h; decision B, approved 2026-12-08): one request line a
 * call, checked here with the same grammar the root side checks again (package grammar and Android's installed list,
 * drop ids, MIME types, settings values, sizes). Exit codes: the verb's own, 2 refused, 3 Android isn't running,
 * 4 not an installed app. Extra verbs: `info PACKAGE` (App info), `apply-settings KEY=VALUE...` (locale, tz, dark,
 * accent), `resize PACKAGE WIDTH HEIGHT` (hook N2).
 *
 * sync and watch read the export of our image's LordOSIconExport (docs/ANDROID.md §3.2) through the socket's `list` and
 * `icon` verbs (root reads it from Android's /data/lordos/icons, no link followed): apps.list (first line
 * DW_EXPORT_MAGIC) and one 256x256 RGBA PNG per app; only the export format is taken here too (dw_applist_is_export,
 * dw_png_check_export). `--list FILE` reads another copy of apps.list (its icons next to it), for tests.
 * Desktop ids are "waydroid.<package>" on purpose: that is the app id Android's composer gives each window, and
 * LordOS's Dock matches a window to the .desktop whose id equals its app id; each entry's Exec is
 * "/usr/lib/lordos/bin/lord-droid-wm launch <package>", run by LordOS after it starts or thaws Android
 * (LordOS sdk/apps.js). The list carries a CRC of every icon and the app's version, so `watch` re-syncs on installs,
 * removals, updates and icon changes.
 */
#include "droidwm.h"
#include "../launcher/share.h"
#include "../launcher/ctlproto.h"

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <poll.h>
#include <time.h>
#include <unistd.h>


#define LIST_MAX (1 << 20)
#define WM_PROG     "/usr/lib/lordos/bin/lord-droid-wm"     /* what the entries' Exec= runs */
static char ctl_sock[200];                                  /* /run/lordos-android/<uid>/ctl.sock (LORD_DROID_CTL: tests) */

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

/* One request on the person's control socket (ctlproto.h). The answer's exit code (>= 0) with its output in *out
 * (malloc'd, NUL-terminated, at most CTL_OUT_MAX bytes); -1: no socket (Android isn't running); -2: "err <word>" (in
 * err); -3: anything else. 35 s at most. */
/* 1 while LordOS has the person's Android paused (systemctl freeze of lordos-android-<uid>.service: the supervisor is
 * frozen too, so a request would wait for nothing); LORD_DROID_CGROUP: tests */
static int android_frozen(void) {
    char p[300], c = 0;
    const char *e = getenv("LORD_DROID_CGROUP");
    if (e && e[0] == '/') snprintf(p, sizeof p, "%.250s/cgroup.freeze", e);
    else snprintf(p, sizeof p, "/sys/fs/cgroup/system.slice/lordos-android-%u.service/cgroup.freeze", (unsigned)getuid());
    int fd = open(p, O_RDONLY | O_CLOEXEC | O_NOFOLLOW);
    if (fd < 0) return 0;
    int r = read(fd, &c, 1) == 1 && c == '1';
    close(fd);
    return r;
}

static int ctl_call(const char *line, char **out, size_t *outn, char *err, size_t en) {
    *out = NULL;
    *outn = 0;
    if (err && en) err[0] = 0;
    if (android_frozen()) return -1;                           /* paused: answered as "not running", at once */
    struct sockaddr_un a = { .sun_family = AF_UNIX };
    if (strlen(ctl_sock) >= sizeof a.sun_path) return -3;
    memcpy(a.sun_path, ctl_sock, strlen(ctl_sock) + 1);
    int fd = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
    if (fd < 0) return -3;
    if (connect(fd, (struct sockaddr *)&a, sizeof a)) { close(fd); return -1; }
    size_t ln = strlen(line);
    if (send(fd, line, ln, MSG_NOSIGNAL) != (ssize_t)ln || send(fd, "\n", 1, MSG_NOSIGNAL) != 1) { close(fd); return -3; }
    shutdown(fd, SHUT_WR);
    size_t cap = CTL_OUT_MAX + 64, n = 0;
    char *b = malloc(cap + 1);
    time_t until = time(NULL) + CTL_VERB_S + 5;
    while (b && n < cap) {
        struct pollfd p = { fd, POLLIN, 0 };
        int left = (int)(until - time(NULL));
        if (left <= 0 || poll(&p, 1, left * 1000) <= 0) break;
        ssize_t r = recv(fd, b + n, cap - n, 0);
        if (r <= 0) break;
        n += (size_t)r;
    }
    close(fd);
    if (!b) return -3;
    b[n] = 0;
    char *nl = memchr(b, '\n', n);
    int code = -1;
    char word[40];
    int k = nl ? ctl_reply_parse(b, (size_t)(nl - b) + 1, &code, word, sizeof word) : -1;
    if (k == 1) { if (err && en) snprintf(err, en, "%s", word); free(b); return -2; }
    if (k != 0) { free(b); return -3; }
    size_t hl = (size_t)(nl - b) + 1;
    memmove(b, b + hl, n - hl + 1);
    *out = b;
    *outn = n - hl;
    return code;
}

/* a verb's answer as lord-droid-wm's own exit: the output to stdout, the code passed through; Android not running 3,
 * refused 2, not an installed app 4, anything else 1 */
static int ctl_verb(const char *line) {
    char *out, err[40];
    size_t n;
    int rc = ctl_call(line, &out, &n, err, sizeof err);
    if (rc >= 0) {
        fwrite(out, 1, n, stdout);
        free(out);
        return fflush(stdout) ? 1 : rc;
    }
    if (rc == -1) { fprintf(stderr, "lord-droid-wm: Android is not running (or paused)\n"); return SHARE_EXIT_OFF; }
    if (rc == -2) fprintf(stderr, "lord-droid-wm: %s\n", err);
    return rc == -2 && !strcmp(err, "refused") ? SHARE_EXIT_ARGS : rc == -2 && !strcmp(err, "not-installed") ? SHARE_EXIT_NOHANDLER : 1;
}

/* the list text: --list FILE (its icons in that file's folder: *dirfd), else Android's own, through the socket */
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
    char *out;
    int rc = ctl_call("list", &out, len, NULL, 0);
    if (rc != 0) { free(rc >= 0 ? out : NULL); return NULL; }
    if (*len > LIST_MAX) { free(out); return NULL; }
    return out;
}

/* an app's icon: from the list's folder, or through the socket; malloc'd or NULL */
static int icon_failed;                                     /* an icon the socket couldn't give (busy, timeout) */
static char *icon_of(int srcfd, int via_ctl, const char *pkg, size_t *len) {
    char name[DW_PKG_MAX + 16];
    snprintf(name, sizeof name, "%.200s.png", pkg);
    if (!via_ctl) return srcfd >= 0 ? read_file_at(srcfd, name, DW_ICON_MAX, len) : NULL;
    char line[DW_PKG_MAX + 16], *out;
    snprintf(line, sizeof line, "icon %.200s", pkg);
    char err[40];
    int rc = ctl_call(line, &out, len, err, sizeof err);
    if (rc != 0 && !(rc == -2 && !strcmp(err, "no-icon"))) icon_failed = 1;   /* asked again at the next sync */
    if (rc != 0 || *len > DW_ICON_MAX) { free(rc >= 0 ? out : NULL); return NULL; }
    return out;
}

typedef struct { int written, same, icons, icon_bad, removed, bad, apps; } Stats;

static int do_sync(const char *list_file, int verbose, Stats *st) {
    memset(st, 0, sizeof *st);
    size_t len = 0;
    int srcfd = -1;
    char *text = app_list(list_file, &len, &srcfd);
    if (!text) { fprintf(stderr, "lord-droid-wm: no app list (is Android running, with LordOS's image?)\n"); return -1; }
    if (!dw_applist_is_export(text, len)) {             /* only LordOSIconExport's format is taken */
        fprintf(stderr, "lord-droid-wm: the app list is not LordOSIconExport's\n");
        free(text);
        if (srcfd >= 0) close(srcfd);
        return -1;
    }
    /* the list carries every app's version and icon CRC: the same list as the last sync's means nothing changed, so
     * no icon is asked for again (LordOS syncs every 20 s while Android runs) */
    char dh[3000], appdir[4096], icondir[4096], sumf[4096], sum[32];
    data_home(dh, sizeof dh);
    snprintf(appdir, sizeof appdir, "%s/applications", dh);
    snprintf(icondir, sizeof icondir, "%s/lordos/android/icons", dh);
    snprintf(sumf, sizeof sumf, "%s/lordos/android/apps.list.sum", dh);
    unsigned long long h = 1469598103934665603ULL;           /* FNV-1a */
    for (size_t i = 0; i < len; i++) { h ^= (unsigned char)text[i]; h *= 1099511628211ULL; }
    int sl = snprintf(sum, sizeof sum, "%016llx\n", h);
    if (!list_file && same_file(sumf, sum, (size_t)sl)) {
        free(text);
        if (srcfd >= 0) close(srcfd);
        st->same = -1;                                         /* unchanged since the last sync */
        return 0;
    }
    icon_failed = 0;
    static DwApp apps[DW_APPS_MAX];
    int n = dw_applist_parse(text, len, apps, DW_APPS_MAX, &st->bad);
    free(text);
    st->apps = n;
    if (mkdirs(appdir) || mkdirs(icondir)) die("cannot create the applications or icon folder");

    for (int i = 0; i < n; i++) {
        char name[DW_PKG_MAX + 16], icon[4096] = "", txt[8192];
        snprintf(name, sizeof name, "%.200s.png", apps[i].pkg);
        size_t il;
        char *png = icon_of(srcfd, !list_file, apps[i].pkg, &il);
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
    if (!list_file && !icon_failed) {                      /* a missing icon: the next sync tries again */
        char adir[4096];
        snprintf(adir, sizeof adir, "%s/lordos/android", dh);
        write_atomic(adir, "apps.list.sum", sum, (size_t)sl);
    }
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
    const char *e = getenv("LORD_DROID_CTL");
    if (e && e[0] == '/') snprintf(ctl_sock, sizeof ctl_sock, "%.190s", e);
    else snprintf(ctl_sock, sizeof ctl_sock, "%s/%u/%s", CTL_RUNDIR, (unsigned)getuid(), CTL_SOCK_NAME);
    if (argc < 2) {
        fprintf(stderr, "usage: lord-droid-wm sync [--list FILE] | watch [--list FILE] [--interval S] | props | settings\n"
                        "       lord-droid-wm launch PACKAGE | info PACKAGE | resize PACKAGE WIDTH HEIGHT\n"
                        "       lord-droid-wm share PACKAGE DROP-ID | share-targets MIME... | apply-settings KEY=VALUE...\n");
        return 2;
    }
    if (!strcmp(argv[1], "props")) return cmd_props();
    if (!strcmp(argv[1], "settings")) return cmd_settings();
    /* the verbs: one request line, checked here by the same grammar the supervisor checks again (exit 2 refused) */
    static const char *const verbs[][2] = { { "launch", "launch" }, { "info", "info" }, { "share", "share" },
        { "share-targets", "share-targets" }, { "apply-settings", "settings" }, { "resize", "resize" } };
    for (size_t v = 0; v < sizeof verbs / sizeof verbs[0]; v++) {
        if (strcmp(argv[1], verbs[v][0])) continue;
        char line[CTL_LINE_MAX];
        size_t o = (size_t)snprintf(line, sizeof line, "%s", verbs[v][1]);
        for (int i = 2; i < argc && o < sizeof line; i++) o += (size_t)snprintf(line + o, sizeof line - o, " %s", argv[i]);
        CtlReq rq;
        if (o >= sizeof line || ctl_parse(line, o, &rq)) { fprintf(stderr, "lord-droid-wm: %s: refused arguments\n", argv[1]); return SHARE_EXIT_ARGS; }
        return ctl_verb(line);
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
        if (st.same < 0) { puts("unchanged"); return 0; }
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
