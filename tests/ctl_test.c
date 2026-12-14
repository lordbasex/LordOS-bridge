/* ctl_test.c — the person's control socket (android/launcher/ctlproto.h, ctl.c; decision B, 2026-12-08).
 *
 *   build/ctl-test                       grammar, the reply line, the task parser, a fuzz of ctl_parse, and the real
 *                                        server (droid_ctl_listen / droid_ctl_accept) on a scratch folder: peer
 *                                        credentials, the installed check, list and icon, a verb run, slow and huge
 *                                        requests, the worker limit
 *   build/ctl-test serve SOCKDIR DATA    the real server for tests/share_cli_test.sh, until killed
 *   build/ctl-test app <uid> <verb> …    what the server execs as /proc/self/exe here: prints its argv, exits
 *                                        FAKE_RC (default 0)
 * Runs as an ordinary user: setfsuid then changes nothing, chown to oneself is allowed. */
#include "../android/launcher/droid.h"
#include "../android/launcher/ctlproto.h"
#include "../android/launcher/share.h"
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

static int fails;
#define CHECK(x) do { if (!(x)) { fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #x); fails++; } } while (0)

static int ok(const char *s) { CtlReq r; return ctl_parse(s, strlen(s), &r) == 0; }

static void t_grammar(void) {
    CHECK(ok("list") && ok("list\n"));
    CHECK(!ok("list x") && !ok("") && !ok("\n") && !ok(" list") && !ok("list ") && !ok("LIST") && !ok("lis"));
    CHECK(ok("launch org.fdroid.fdroid") && ok("info com.android.settings") && ok("icon a.b"));
    CHECK(!ok("launch") && !ok("launch org") && !ok("launch org.a b") && !ok("launch org..a") && !ok("launch ../x"));
    CHECK(!ok("launch org.a;reboot") && !ok("launch org.a\tb") && !ok("launch org.a  b") && !ok("launch org.\xc3\xa9t\xc3\xa9"));
    CHECK(ok("share org.a.b 0123456789abcdef0123456789abcdef"));
    CHECK(!ok("share org.a.b 0123456789ABCDEF0123456789abcdef") && !ok("share org.a.b ../../etc") && !ok("share org.a.b"));
    CHECK(ok("share-targets image/png") && ok("share-targets a/a b/b c/c d/d e/e f/f g/g h/h"));
    CHECK(!ok("share-targets") && !ok("share-targets a/a b/b c/c d/d e/e f/f g/g h/h i/i") && !ok("share-targets */*"));
    CHECK(ok("settings locale=es-AR tz=America/Argentina/Buenos_Aires dark=1 accent=0a84ff"));
    CHECK(ok("settings locale=zh-Hans-CN") && ok("settings locale=es-419") && ok("settings locale=fil") && ok("settings tz=UTC"));
    CHECK(ok("settings tz=Etc/GMT+3") && ok("settings dark=0"));
    CHECK(!ok("settings") && !ok("settings dark=2") && !ok("settings dark=1 dark=0") && !ok("settings accent=0A84FF"));
    CHECK(!ok("settings accent=0a84f") && !ok("settings tz=../../etc/passwd") && !ok("settings tz=America/../x"));
    CHECK(!ok("settings tz=/UTC") && !ok("settings tz=UTC/") && !ok("settings tz=a/b/c/d") && !ok("settings locale=english"));
    CHECK(!ok("settings locale=es_AR") && !ok("settings locale=es-ar") && !ok("settings foo=1") && !ok("settings locale="));
    CHECK(!ok("settings locale=es-AR locale=en-US"));
    CHECK(ok("resize org.a.b 800 600") && ok("resize org.a.b 64 16384"));
    CHECK(!ok("resize org.a.b 63 600") && !ok("resize org.a.b 800 16385") && !ok("resize org.a.b 0800 600"));
    CHECK(!ok("resize org.a.b -800 600") && !ok("resize org.a.b 800") && !ok("resize org.a.b 8e2 600"));
    CHECK(ok("stop org.videolan.vlc") && ok("stop org.lineageos.eleven") && ok("stop com.android.settings") && ok("stop a.b\n"));
    CHECK(!ok("stop") && !ok("stop org.a.b x") && !ok("stop org") && !ok("stop org.a;reboot") && !ok("stop ../x"));
    CHECK(!ok("stop org.a b") && !ok("stop  org.a.b") && !ok("stop org.a.b ") && !ok("STOP org.a.b") && !ok("stop org.\xc3\xa9t"));
    CHECK(!ok("stop android") && !ok("stop org.lordos.share") && !ok("stop org.lordos.home") && !ok("stop com.android.systemui"));
    CHECK(!ok("stop com.android.launcher3") && !ok("stop com.android.phone") && !ok("stop com.android.shell"));
    CHECK(!ok("stop com.google.android.gms") && !ok("stop com.android.vending"));    /* microG: every app's push */
    CHECK(ok("stop org.lordosx.app") && ok("stop com.android.systemuix"));    /* the exact names and the prefix only */
    CHECK(ctl_stop_pkg_ok("org.a.b") && !ctl_stop_pkg_ok("") && !ctl_stop_pkg_ok(NULL) && !ctl_stop_pkg_ok("org.lordos."));
    { CtlReq r; CHECK(ctl_parse("stop org.a.b", 12, &r) == 0 && r.verb == CTL_STOP && r.argc == 1 && !strcmp(r.argv[0], "org.a.b")); }
    CHECK(ctl_verb_word(CTL_STOP) && !strcmp(ctl_verb_word(CTL_STOP), "stop") && !ctl_verb_word(CTL_VERB_LAST + 1));
    CHECK(ctl_verb_has_pkg(CTL_STOP));
    char big[CTL_LINE_MAX + 10];
    memset(big, 'a', sizeof big);
    big[0] = 'l';
    CHECK(ctl_parse(big, sizeof big, &(CtlReq){ 0 }) == -1);
    CHECK(ctl_verb_has_pkg(CTL_LAUNCH) && ctl_verb_has_pkg(CTL_RESIZE) && !ctl_verb_has_pkg(CTL_TARGETS) && !ctl_verb_has_pkg(CTL_LIST));

    static const char L[] = "# lordos-icon-export 1\nName: A\npackageName: org.a.b\r\nName: C\npackageName: org.c.dd\n";
    CHECK(ctl_applist_has(L, sizeof L - 1, "org.a.b") && ctl_applist_has(L, sizeof L - 1, "org.c.dd"));
    CHECK(!ctl_applist_has(L, sizeof L - 1, "org.c.d") && !ctl_applist_has(L, sizeof L - 1, "org.a") && !ctl_applist_has(L, sizeof L - 1, "A"));

    int code;
    char w[40];
    CHECK(ctl_reply_parse("ok 0\n", 5, &code, w, sizeof w) == 0 && code == 0);
    CHECK(ctl_reply_parse("ok 255", 6, &code, w, sizeof w) == 0 && code == 255);
    CHECK(ctl_reply_parse("err not-installed\n", 18, &code, w, sizeof w) == 1 && !strcmp(w, "not-installed"));
    CHECK(ctl_reply_parse("ok 256", 6, &code, w, sizeof w) == -1 && ctl_reply_parse("ok", 2, &code, w, sizeof w) == -1);
    CHECK(ctl_reply_parse("err <b>", 7, &code, w, sizeof w) == -1 && ctl_reply_parse("hello", 5, &code, w, sizeof w) == -1);
}

static void t_task(void) {
    static const char D[] =
        "Display #0\n"
        "  * Task{1a2b #12 type=standard A=10087:org.other.app U=0 visible=true mode=freeform}\n"
        "    mBounds=Rect(5, 6 - 700, 800)\n"
        "  * Task{3c4d #15 type=standard A=10090:org.fdroid.fdroid U=0 visible=true mode=freeform translucent=false sz=1}\n"
        "    userId=0 effectiveUid=u0a90\n"
        "    mBounds=Rect(100, 200 - 900, 800)\n"
        "  * Task{5e6f #16 type=standard A=10091:org.fdroid.fdroid.extra U=0}\n";
    int id, l, t, r, b;
    CHECK(droid_task_of(D, sizeof D - 1, "org.fdroid.fdroid", &id, &l, &t, &r, &b) == 0 && id == 15 && l == 100 && t == 200 && r == 900 && b == 800);
    CHECK(droid_task_of(D, sizeof D - 1, "org.other.app", &id, &l, &t, &r, &b) == 0 && id == 12 && l == 5 && b == 800);
    CHECK(droid_task_of(D, sizeof D - 1, "org.fdroid", &id, &l, &t, &r, &b) == -1);
    CHECK(droid_task_of(D, sizeof D - 1, "org.fdroid.fdroid.extra", &id, &l, &t, &r, &b) == 0 && id == 16 && l == -1);
    /* VM 148, LineageOS 23.2: Settings' affinity is "com.android.settings.root"; its packageName line names it; the Desk
     * task around it and the config lines' own "winConfig={ mBounds=" are not the task's */
    static const char S[] =
        "  * Task{930950 #6 name=Desk type=standard U=0 visible=true mode=freeform translucent=true sz=1}\n"
        "    * Task{8726e7a #9 type=standard A=1000:com.android.settings.root U=0 rootTaskId=6 visible=true mode=freeform sz=1}\n"
        "      mBounds=Rect(179, 84 - 1100, 660)\n"
        "      * Hist  #0: ActivityRecord{254884517 u0 com.android.settings/.Settings t9}\n"
        "        packageName=com.android.settings processName=com.android.settings\n"
        "          mGlobalConfig={1.0 winConfig={ mBounds=Rect(0, 0 - 1280, 800) }\n"
        "  * Task{b836a2a #10 type=standard A=10048:com.android.wm.shell.desktop_wallpaper U=0 mode=fullscreen}\n";
    CHECK(droid_task_of(S, sizeof S - 1, "com.android.settings", &id, &l, &t, &r, &b) == 0 && id == 9 && l == 179 && t == 84 && r == 1100 && b == 660);
    CHECK(droid_task_of(S, sizeof S - 1, "com.android", &id, &l, &t, &r, &b) == -1);
    CHECK(droid_task_of(S, sizeof S - 1, "com.android.wm.shell.desktop_wallpaper", &id, &l, &t, &r, &b) == 0 && id == 10 && l == -1);
    static const char E[] = "* Task{x #abc A=1:org.a.b}\n* Task{y #7 A=1:org.a.b}\n mBounds=Rect(1, 2 - 3)\n";
    CHECK(droid_task_of(E, sizeof E - 1, "org.a.b", &id, &l, &t, &r, &b) == 0 && id == 7 && l == -1);
}

/* random lines: whatever ctl_parse accepts has a known verb, the right count and printable arguments */
static void t_fuzz(void) {
    srand(7);
    static const char *const seeds[] = { "list", "icon ", "launch ", "info ", "share ", "share-targets ", "settings ", "resize ", "stop " };
    static const char alpha[] = "abcdefghijklmnopqrstuvwxyzABC.0123456789_/=- \n;\t\x01\xc3";
    char b[600];
    int accepted = 0;
    for (int it = 0; it < 300000; it++) {
        int k = rand() % 9;
        size_t n = (size_t)snprintf(b, sizeof b, "%s", seeds[k]);
        size_t extra = (size_t)(rand() % 80);
        for (size_t i = 0; i < extra && n < sizeof b - 1; i++) b[n++] = alpha[rand() % (int)(sizeof alpha - 1)];
        CtlReq r;
        if (ctl_parse(b, n, &r)) continue;
        accepted++;
        if (r.verb < CTL_LIST || r.verb > CTL_VERB_LAST || r.argc < 0 || r.argc > CTL_ARGS_MAX) { fails++; break; }
        for (int a = 0; a < r.argc; a++)
            for (const char *q = r.argv[a]; *q; q++) if ((unsigned char)*q < 0x21 || (unsigned char)*q > 0x7e) { fails++; break; }
    }
    CHECK(accepted > 0);
}

/* ---- the real server on a scratch folder ---- */
static char D[64];

static int connect_to(const char *path) {
    struct sockaddr_un a = { .sun_family = AF_UNIX };
    snprintf(a.sun_path, sizeof a.sun_path, "%s", path);
    int fd = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
    if (fd < 0 || connect(fd, (struct sockaddr *)&a, sizeof a)) { if (fd >= 0) close(fd); return -1; }
    return fd;
}
static size_t ask(const char *path, const char *req, size_t reqn, char *out, size_t cap) {
    int fd = connect_to(path);
    if (fd < 0) return 0;
    if (reqn) { ssize_t w = send(fd, req, reqn, MSG_NOSIGNAL); (void)w; }
    shutdown(fd, SHUT_WR);
    size_t n = 0;
    for (;;) {
        struct pollfd p = { fd, POLLIN, 0 };
        if (poll(&p, 1, 40000) <= 0) break;
        ssize_t r = recv(fd, out + n, cap - 1 - n, 0);
        if (r <= 0) break;
        n += (size_t)r;
    }
    out[n] = 0;
    close(fd);
    return n;
}

/* the supervisor's part: accepts and reaps until stopped */
static pid_t start_server(DroidCfg *c, int lfd) {
    pid_t s = fork();
    if (s == 0) {
        int workers = 0;
        pid_t w[CTL_WORKERS];
        for (int i = 0; i < CTL_WORKERS; i++) w[i] = -1;
        for (;;) {
            struct pollfd p = { lfd, POLLIN, 0 };
            if (poll(&p, 1, 50) > 0) {
                pid_t k = droid_ctl_accept(c, lfd, &workers);
                for (int i = 0; k > 0 && i < CTL_WORKERS; i++) if (w[i] < 0) { w[i] = k; break; }
            }
            pid_t d;
            while ((d = waitpid(-1, NULL, WNOHANG)) > 0)
                for (int i = 0; i < CTL_WORKERS; i++) if (w[i] == d) { w[i] = -1; workers--; }
        }
    }
    return s;
}

static void mkexport(const char *data) {
    char p[512];
    snprintf(p, sizeof p, "%s/lordos", data); mkdir(p, 0755);
    snprintf(p, sizeof p, "%s/lordos/icons", data); mkdir(p, 0755);
    snprintf(p, sizeof p, "%s/lordos/icons/apps.list", data);
    FILE *f = fopen(p, "w");
    fputs("# lordos-icon-export 1\nName: F-Droid\npackageName: org.fdroid.fdroid\ncategories:\n\tandroid.intent.category.LAUNCHER\n", f);
    fclose(f);
    snprintf(p, sizeof p, "%s/lordos/icons/org.fdroid.fdroid.png", data);
    f = fopen(p, "w");
    fwrite("\x89PNG\r\n\x1a\nfake", 1, 12, f);
    fclose(f);
}

static void t_server(void) {
    snprintf(D, sizeof D, "/tmp/ctl-test.XXXXXX");
    if (!mkdtemp(D)) { fails++; return; }
    DroidCfg c;
    memset(&c, 0, sizeof c);
    c.uid = getuid();
    c.gid = getgid();
    c.base = 0;
    snprintf(c.run, sizeof c.run, "%s/run", D);
    snprintf(c.data, sizeof c.data, "%s/data", D);
    mkdir(c.run, 0711);
    mkdir(c.data, 0771);
    mkexport(c.data);
    int lfd = droid_ctl_listen(&c);
    CHECK(lfd >= 0);
    if (lfd < 0) return;
    char sock[400];
    snprintf(sock, sizeof sock, "%s/%s", c.run, CTL_SOCK_NAME);
    struct stat st;
    CHECK(!lstat(sock, &st) && S_ISSOCK(st.st_mode) && (st.st_mode & 0777) == 0600 && st.st_uid == c.uid);
    pid_t srv = start_server(&c, lfd);
    static char out[CTL_OUT_MAX + 128];

    size_t n = ask(sock, "list\n", 5, out, sizeof out);
    CHECK(n > 5 && !strncmp(out, "ok 0\n# lordos-icon-export 1\n", 28));
    n = ask(sock, "icon org.fdroid.fdroid\n", 23, out, sizeof out);
    CHECK(n == 5 + 12 && !memcmp(out, "ok 0\n\x89PNG", 9));
    n = ask(sock, "launch org.fdroid.fdroid\n", 25, out, sizeof out);
    char want[200];
    snprintf(want, sizeof want, "ok 7\n[app][%u][launch][org.fdroid.fdroid]\n", (unsigned)c.uid);
    CHECK(!strcmp(out, want));
    n = ask(sock, "launch org.not.installed\n", 25, out, sizeof out);
    CHECK(!strcmp(out, "err not-installed\n"));
    n = ask(sock, "resize org.fdroid.fdroid 800 600\n", 33, out, sizeof out);
    snprintf(want, sizeof want, "ok 7\n[app][%u][resize][org.fdroid.fdroid][800][600]\n", (unsigned)c.uid);
    CHECK(!strcmp(out, want));
    n = ask(sock, "stop org.fdroid.fdroid\n", 23, out, sizeof out);
    snprintf(want, sizeof want, "ok 7\n[app][%u][stop][org.fdroid.fdroid]\n", (unsigned)c.uid);
    CHECK(!strcmp(out, want));
    n = ask(sock, "stop org.not.installed\n", 23, out, sizeof out);
    CHECK(!strcmp(out, "err not-installed\n"));
    n = ask(sock, "stop org.lordos.share\n", 22, out, sizeof out);
    CHECK(!strcmp(out, "err refused\n"));
    n = ask(sock, "stop org.a;reboot\n", 18, out, sizeof out);
    CHECK(!strcmp(out, "err refused\n"));
    n = ask(sock, "settings locale=es-AR dark=1\n", 29, out, sizeof out);
    snprintf(want, sizeof want, "ok 7\n[app][%u][settings][locale=es-AR][dark=1]\n", (unsigned)c.uid);
    CHECK(!strcmp(out, want));
    n = ask(sock, "share-targets image/png\n", 24, out, sizeof out);
    snprintf(want, sizeof want, "ok 7\n[app][%u][share-targets][image/png]\n", (unsigned)c.uid);
    CHECK(!strcmp(out, want));
    /* refused: bad grammar, no newline (the client hung up), a line too long, binary */
    n = ask(sock, "launch org.a;reboot\n", 20, out, sizeof out);
    CHECK(!strcmp(out, "err refused\n"));
    n = ask(sock, "list", 4, out, sizeof out);
    CHECK(!strcmp(out, "err refused\n"));
    static char huge[CTL_LINE_MAX * 4];
    memset(huge, 'a', sizeof huge);
    n = ask(sock, huge, sizeof huge, out, sizeof out);
    CHECK(!strcmp(out, "err refused\n"));
    n = ask(sock, "list\0\n", 6, out, sizeof out);
    CHECK(!strcmp(out, "err refused\n"));
    /* slow drip: a client that never ends its line is cut after CTL_READ_MS */
    int slow = connect_to(sock);
    { ssize_t w = send(slow, "li", 2, MSG_NOSIGNAL); (void)w; }
    struct pollfd p = { slow, POLLIN, 0 };
    CHECK(poll(&p, 1, CTL_READ_MS + 3000) == 1);
    close(slow);
    /* the list must be the exporter's, and a link in the export is never followed */
    char path[600], tgt[600];
    snprintf(path, sizeof path, "%s/lordos/icons/apps.list", c.data);
    snprintf(tgt, sizeof tgt, "%s/elsewhere", D);
    rename(path, tgt);
    CHECK(!symlink(tgt, path));
    n = ask(sock, "list\n", 5, out, sizeof out);
    CHECK(!strcmp(out, "err no-list\n"));
    unlink(path);
    FILE *f = fopen(path, "w");
    fputs("Name: X\npackageName: org.fdroid.fdroid\n", f);
    fclose(f);
    n = ask(sock, "launch org.fdroid.fdroid\n", 25, out, sizeof out);
    CHECK(!strcmp(out, "err no-list\n"));
    /* the worker limit: CTL_WORKERS silent clients hold every worker; the next one is told "busy" */
    int hold[CTL_WORKERS];
    for (int i = 0; i < CTL_WORKERS; i++) hold[i] = connect_to(sock);
    struct timespec ts = { 0, 300000000 };
    nanosleep(&ts, NULL);
    n = ask(sock, "list\n", 5, out, sizeof out);
    CHECK(!strcmp(out, "err busy\n"));
    for (int i = 0; i < CTL_WORKERS; i++) if (hold[i] >= 0) close(hold[i]);
    kill(srv, SIGKILL);
    waitpid(srv, NULL, 0);

    /* peer credentials: a connection from any other uid is closed unread */
    c.uid = getuid() + 1;
    srv = start_server(&c, lfd);
    n = ask(sock, "list\n", 5, out, sizeof out);
    CHECK(n == 0);
    kill(srv, SIGKILL);
    waitpid(srv, NULL, 0);
    close(lfd);
    /* a folder that is someone else's or a planted link at the socket's name: listen gives the socket to the person
     * only through the root-owned run folder (fchownat with AT_SYMLINK_NOFOLLOW) */
    c.uid = getuid();
    unlink(sock);
    CHECK(!symlink("/tmp/ctl-test-elsewhere", sock));
    lfd = droid_ctl_listen(&c);        /* the link is removed, never followed */
    CHECK(lfd >= 0 && !lstat(sock, &st) && S_ISSOCK(st.st_mode));
    if (lfd >= 0) close(lfd);
    char cmd[600];
    snprintf(cmd, sizeof cmd, "rm -rf '%s'", D);
    CHECK(system(cmd) == 0);
}

int main(int argc, char **argv) {
    if (argc >= 2 && !strcmp(argv[1], "app")) {          /* the server's /proc/self/exe */
        for (int i = 1; i < argc; i++) printf("[%s]", argv[i]);
        printf("\n");
        const char *rc = getenv("FAKE_RC");
        return rc ? atoi(rc) : 7;
    }
    if (argc == 4 && !strcmp(argv[1], "serve")) {          /* for share_cli_test.sh */
        DroidCfg c;
        memset(&c, 0, sizeof c);
        c.uid = getuid();
        c.gid = getgid();
        snprintf(c.run, sizeof c.run, "%s", argv[2]);
        snprintf(c.data, sizeof c.data, "%s", argv[3]);
        int lfd = droid_ctl_listen(&c);
        if (lfd < 0) return 1;
        /* the server's loop in this very process, so the test's kill ends it (no orphan); it also ends when its parent,
         * the test script, is gone */
        pid_t parent = getppid();
        int workers = 0;
        for (;;) {
            struct pollfd p = { lfd, POLLIN, 0 };
            if (poll(&p, 1, 100) > 0) droid_ctl_accept(&c, lfd, &workers);
            while (waitpid(-1, NULL, WNOHANG) > 0) workers--;
            if (workers < 0) workers = 0;
            if (getppid() != parent) return 0;
        }
    }
    t_grammar();
    t_task();
    t_fuzz();
    t_server();
    if (fails) { fprintf(stderr, "ctl-test: %d failure(s)\n", fails); return 1; }
    puts("ctl-test: ok");
    return 0;
}
