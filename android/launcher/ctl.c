/* ctl.c — the person's control socket in the supervisor (ctlproto.h; decision B, approved 2026-12-08).
 *
 * droid_ctl_listen: /run/lordos-android/<uid>/ctl.sock (the run folder is root's 0711): bound, then given to the person
 * with mode 0600 (never through a link: fchownat/fchmodat with AT_SYMLINK_NOFOLLOW on the root-owned folder).
 * droid_ctl_accept: one pending connection; its SO_PEERCRED uid must be the person's (anything else is closed unread);
 * at most CTL_WORKERS workers at once ("err busy"). A worker reads one line within CTL_READ_MS, parses it with
 * ctl_parse (every argument by its grammar), checks the package against Android's own app list, and answers:
 *   list / icon   read by root from Android's export /data/lordos/icons with the file-system uid of Android's
 *                 "system" (setfsuid: a file Android linked in from elsewhere it couldn't read stays unreadable), every
 *                 component O_NOFOLLOW, regular files within the caps, the list only with LordOSIconExport's first line
 *   the others    `/proc/self/exe app <uid> <verb> <args>` (this same lord-droid, root): a fixed argv, no shell, stdout
 *                 captured (at most CTL_OUT_MAX), killed after CTL_VERB_S
 * "ok <exit code>\n" + output, or "err <word>\n". */
#include "droid.h"
#include "ctlproto.h"
#include "share.h"
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <grp.h>
#include <sys/fsuid.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#define EXPORT_MAGIC "# lordos-icon-export 1\n"

int droid_ctl_listen(const DroidCfg *c) {
    char path[sizeof c->run + 16];
    snprintf(path, sizeof path, "%s/%s", c->run, CTL_SOCK_NAME);
    struct sockaddr_un a = { .sun_family = AF_UNIX };
    if (strlen(path) >= sizeof a.sun_path) return -1;
    memcpy(a.sun_path, path, strlen(path) + 1);
    int run = open(c->run, O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
    if (run < 0) return -1;
    unlinkat(run, CTL_SOCK_NAME, 0);
    int l = socket(AF_UNIX, SOCK_STREAM | SOCK_NONBLOCK | SOCK_CLOEXEC, 0);
    mode_t old = umask(0177);                       /* born 0600: nobody but root connects before the chown */
    int ok = l >= 0 && !bind(l, (struct sockaddr *)&a, sizeof a);
    umask(old);
    ok = ok && !fchownat(run, CTL_SOCK_NAME, c->uid, c->gid, AT_SYMLINK_NOFOLLOW) &&
         !fchmodat(run, CTL_SOCK_NAME, 0600, 0) && !listen(l, 8);
    close(run);
    if (!ok) { if (l >= 0) close(l); return -1; }
    return l;
}

static void say(int fd, const char *s, size_t n) {
    while (n) {
        ssize_t w = send(fd, s, n, MSG_NOSIGNAL);
        if (w <= 0) return;
        s += w;
        n -= (size_t)w;
    }
}
static void say_err(int fd, const char *word) {
    char b[64];
    int n = snprintf(b, sizeof b, "err %s\n", word);
    say(fd, b, (size_t)n);
}

/* reads a regular file under dirfd as Android's "system" (fsuid), no link followed, at most max bytes; malloc'd */
static char *read_export(int dirfd, const char *name, size_t max, size_t *len) {
    int fd = openat(dirfd, name, O_RDONLY | O_NOFOLLOW | O_NONBLOCK | O_CLOEXEC);
    if (fd < 0) return NULL;
    struct stat st;
    if (fstat(fd, &st) || !S_ISREG(st.st_mode) || st.st_size <= 0 || (size_t)st.st_size > max) { close(fd); return NULL; }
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

/* as Android's "system" for the reads below; 0, or -1 if the kernel didn't take it (nothing is read then) */
static int as_android(const DroidCfg *c) {
    uid_t u = c->base + DROID_HOST_AID;
    setfsgid(u);
    setfsuid(u);
    return (uid_t)setfsuid((uid_t)-1) == u || geteuid() != 0 ? 0 : -1;   /* tests run unprivileged: nothing to drop */
}
static void as_root(void) { setfsuid(0); setfsgid(0); }

/* Android's /data/lordos/icons: /var/lib/lordos/android/<uid>/data (root's path; root's 0700 <uid> folder can't be
 * crossed as anyone else) opened as root, then lordos/icons below it as Android's "system" (as_android), every component
 * O_NOFOLLOW. A directory fd, or -1; the caller is back to root's file-system ids either way. */
static int export_dir(const DroidCfg *c) {
    int fd = open(c->data, O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
    if (fd < 0) return -1;
    if (as_android(c)) { as_root(); close(fd); return -1; }
    static const char *const steps[] = { "lordos", "icons", NULL };
    for (int i = 0; fd >= 0 && steps[i]; i++) {
        int next = openat(fd, steps[i], O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
        close(fd);
        fd = next;
    }
    return fd;
}

/* the app list (checked: the exporter's first line), as Android's system uid; malloc'd or NULL */
static char *app_list(const DroidCfg *c, size_t *len) {
    int d = export_dir(c);                             /* as Android's system from here (or failed) */
    char *t = d >= 0 ? read_export(d, "apps.list", CTL_OUT_MAX, len) : NULL;
    if (d >= 0) close(d);
    as_root();
    if (t && (*len < sizeof EXPORT_MAGIC - 1 || memcmp(t, EXPORT_MAGIC, sizeof EXPORT_MAGIC - 1))) { free(t); t = NULL; }
    return t;
}

static int run_self(const DroidCfg *c, const CtlReq *r, int out) {
    char uid[16];
    snprintf(uid, sizeof uid, "%u", (unsigned)c->uid);
    char *av[4 + CTL_ARGS_MAX + 1];
    int k = 0;
    av[k++] = "/proc/self/exe";
    av[k++] = "app";
    av[k++] = uid;
    av[k++] = (char *)ctl_verb_word(r->verb);
    for (int i = 0; i < r->argc; i++) av[k++] = (char *)r->argv[i];
    av[k] = NULL;
    int p[2];
    if (pipe2(p, O_CLOEXEC)) return -1;
    pid_t pid = fork();
    if (pid == 0) {
        int nul = open("/dev/null", O_RDWR | O_CLOEXEC);
        /* stderr too: what Android's programs print never reaches the supervisor's journal */
        if (nul < 0 || dup2(nul, 0) < 0 || dup2(p[1], 1) < 0 || dup2(nul, 2) < 0) _exit(127);
        signal(SIGTERM, SIG_DFL);
        signal(SIGINT, SIG_DFL);
        static char *const env[] = { "PATH=/usr/sbin:/usr/bin:/sbin:/bin", "LANG=C.UTF-8", NULL };
        execve(av[0], av, env);
        _exit(127);
    }
    close(p[1]);
    if (pid < 0) { close(p[0]); return -1; }
    static char buf[CTL_OUT_MAX];
    size_t n = 0;
    struct timespec t0, t;
    clock_gettime(CLOCK_MONOTONIC, &t0);
    for (;;) {
        clock_gettime(CLOCK_MONOTONIC, &t);
        long left = CTL_VERB_S * 1000L - ((t.tv_sec - t0.tv_sec) * 1000L + (t.tv_nsec - t0.tv_nsec) / 1000000L);
        struct pollfd pf = { p[0], POLLIN, 0 };
        if (left <= 0 || poll(&pf, 1, (int)left) <= 0) { kill(pid, SIGKILL); break; }
        char tmp[4096];
        ssize_t rd = read(p[0], tmp, sizeof tmp);
        if (rd <= 0) break;
        size_t take = (size_t)rd < sizeof buf - n ? (size_t)rd : sizeof buf - n;   /* the rest is drained, dropped */
        memcpy(buf + n, tmp, take);
        n += take;
    }
    close(p[0]);
    int st = 0;
    if (waitpid(pid, &st, 0) < 0) return -1;
    int code = WIFEXITED(st) ? WEXITSTATUS(st) : 1;
    char head[32];
    int hl = snprintf(head, sizeof head, "ok %d\n", code);
    say(out, head, (size_t)hl);
    say(out, buf, n);
    return 0;
}

/* one connection, in a worker */
static void serve(const DroidCfg *c, int fd) {
    struct timeval tv = { CTL_READ_MS / 1000, (CTL_READ_MS % 1000) * 1000 };
    setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof tv);
    struct timeval sv = { 5, 0 };                     /* a client that never reads the answer can't hold a worker */
    setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &sv, sizeof sv);
    char line[CTL_LINE_MAX + 1];
    size_t n = 0;
    struct timespec t0, t;
    clock_gettime(CLOCK_MONOTONIC, &t0);
    while (n < CTL_LINE_MAX && (n == 0 || line[n - 1] != '\n')) {
        clock_gettime(CLOCK_MONOTONIC, &t);
        if ((t.tv_sec - t0.tv_sec) * 1000L + (t.tv_nsec - t0.tv_nsec) / 1000000L > CTL_READ_MS) break;   /* slow-drip */
        ssize_t r = recv(fd, line + n, CTL_LINE_MAX - n, 0);
        if (r <= 0) break;
        n += (size_t)r;
    }
    CtlReq r;
    if (!n || line[n - 1] != '\n' || ctl_parse(line, n, &r)) { say_err(fd, "refused"); return; }
    size_t ll = 0;
    char *list = NULL;
    if (r.verb == CTL_LIST || ctl_verb_has_pkg(r.verb)) {
        list = app_list(c, &ll);
        if (!list) { say_err(fd, "no-list"); return; }
        if (ctl_verb_has_pkg(r.verb) && !ctl_applist_has(list, ll, r.argv[0])) { free(list); say_err(fd, "not-installed"); return; }
    }
    if (r.verb == CTL_LIST) {
        say(fd, "ok 0\n", 5);
        say(fd, list, ll);
    } else if (r.verb == CTL_ICON) {
        char name[SHARE_PKG_MAX + 8];
        snprintf(name, sizeof name, "%.200s.png", r.argv[0]);
        int d = export_dir(c);
        size_t il = 0;
        char *png = d >= 0 ? read_export(d, name, CTL_ICON_MAX, &il) : NULL;
        if (d >= 0) close(d);
        as_root();
        if (!png || il < 8 || memcmp(png, "\x89PNG\r\n\x1a\n", 8)) say_err(fd, "no-icon");
        else { say(fd, "ok 0\n", 5); say(fd, png, il); }
        free(png);
    } else {
        if (run_self(c, &r, fd)) say_err(fd, "failed");
    }
    free(list);
}

int droid_ctl_accept(const DroidCfg *c, int lfd, int *workers) {
    int fd = accept4(lfd, NULL, NULL, SOCK_CLOEXEC);
    if (fd < 0) return -1;
    struct ucred cr;
    socklen_t cl = sizeof cr;
    if (getsockopt(fd, SOL_SOCKET, SO_PEERCRED, &cr, &cl) || cl != sizeof cr || cr.uid != c->uid) { close(fd); return -1; }
    if (*workers >= CTL_WORKERS) { say_err(fd, "busy"); close(fd); return -1; }
    pid_t w = fork();
    if (w == 0) {
        signal(SIGTERM, SIG_DFL);
        signal(SIGINT, SIG_DFL);
        signal(SIGALRM, SIG_DFL);
        alarm(CTL_VERB_S + 10);                       /* the whole worker, whatever blocks */
        if (geteuid() == 0 && setgroups(0, NULL)) _exit(1);   /* none of the supervisor's groups for its reads */
        close(lfd);
        serve(c, fd);
        shutdown(fd, SHUT_RDWR);
        close(fd);
        _exit(0);
    }
    close(fd);
    if (w < 0) return -1;
    (*workers)++;
    return w;
}
