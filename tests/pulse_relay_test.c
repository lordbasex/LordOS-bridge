/* pulse_relay_test.c — the real relay (pulseproxy.c) under its own seccomp filter, in a child, between test clients
 * and a fake sound server: a refused command is answered at once (never left to a client timeout), also while the
 * server has not answered the handshake yet, and a server whose accept queue is full makes a new client fail at once
 * instead of stalling the relay. */
#include "../android/launcher/pulse.h"
#include <errno.h>
#include <poll.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

static int fails;
#define CHECK(x) do { if (!(x)) { fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #x); fails++; } } while (0)

static double now_s(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return t.tv_sec + t.tv_nsec / 1e9; }
static void be(uint8_t *p, uint32_t v) { p[0] = v >> 24; p[1] = v >> 16; p[2] = v >> 8; p[3] = v; }
static uint32_t rbe(const uint8_t *p) { return (uint32_t)p[0] << 24 | p[1] << 16 | p[2] << 8 | p[3]; }

/* a control packet: header + 'L' values (+ an optional raw tail) */
static size_t pkt(uint8_t *out, const uint32_t *v, int nv, const uint8_t *tail, size_t tl) {
    size_t n = PF_HDR;
    for (int i = 0; i < nv; i++) { out[n] = 'L'; be(out + n + 1, v[i]); n += 5; }
    if (tl) memcpy(out + n, tail, tl);
    n += tl;
    be(out, (uint32_t)(n - PF_HDR));
    be(out + 4, PF_CONTROL);
    memset(out + 8, 0, 12);
    return n;
}

static int listen_at(const char *path, int backlog) {
    struct sockaddr_un a = { .sun_family = AF_UNIX };
    snprintf(a.sun_path, sizeof a.sun_path, "%s", path);
    unlink(path);
    int fd = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
    if (fd < 0 || bind(fd, (struct sockaddr *)&a, sizeof a) || listen(fd, backlog)) { perror("listen"); exit(2); }
    return fd;
}
static int connect_to(const char *path, int nonblock) {
    struct sockaddr_un a = { .sun_family = AF_UNIX };
    snprintf(a.sun_path, sizeof a.sun_path, "%s", path);
    int fd = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC | (nonblock ? SOCK_NONBLOCK : 0), 0);
    if (fd < 0) return -1;
    if (connect(fd, (struct sockaddr *)&a, sizeof a)) { close(fd); return -1; }
    return fd;
}
/* one whole packet within ms, or -1 (0 = the peer closed) */
static long read_pkt(int fd, uint8_t *buf, size_t cap, int ms) {
    size_t have = 0, need = PF_HDR;
    double end = now_s() + ms / 1000.0;
    while (have < need) {
        int left = (int)((end - now_s()) * 1000);
        if (left <= 0) return -1;
        struct pollfd p = { fd, POLLIN, 0 };
        if (poll(&p, 1, left) <= 0) return -1;
        ssize_t r = read(fd, buf + have, need - have);
        if (r == 0) return 0;
        if (r < 0) { if (errno == EINTR || errno == EAGAIN) continue; return -1; }
        have += (size_t)r;
        if (have == PF_HDR) { need = PF_HDR + rbe(buf); if (need > cap) return -1; }
    }
    return (long)have;
}
static int write_all(int fd, const uint8_t *p, size_t n) {
    while (n) { ssize_t w = write(fd, p, n); if (w <= 0) return -1; p += w; n -= (size_t)w; }
    return 0;
}

static size_t auth_pkt(uint8_t *b, uint32_t tag) {
    uint8_t cookie[5 + 256] = { 'x' };
    be(cookie + 1, 256);
    uint32_t v[] = { PA_C_AUTH, tag, 35 };
    return pkt(b, v, 3, cookie, sizeof cookie);
}
/* CREATE_RECORD_STREAM: refused with the microphone off before anything else is looked at */
static size_t record_pkt(uint8_t *b, uint32_t tag) {
    static const uint8_t name[] = { 't', 'x', 0 };
    uint32_t v[] = { PA_C_CREATE_RECORD_STREAM, tag };
    return pkt(b, v, 2, name, sizeof name);
}
static int is_access_error(const uint8_t *b, long n, uint32_t tag) {
    return n == PF_HDR + 15 && rbe(b + PF_HDR + 1) == PA_C_ERROR && rbe(b + PF_HDR + 6) == tag && rbe(b + PF_HDR + 11) == PA_E_ACCESS;
}

int main(void) {
    char dir[] = "/tmp/pulse-relay-test.XXXXXX";
    if (!mkdtemp(dir)) { perror("mkdtemp"); return 2; }
    char lpath[128], spath[128], mpath[128];
    snprintf(lpath, sizeof lpath, "%s/proxy", dir);
    snprintf(spath, sizeof spath, "%s/server", dir);
    snprintf(mpath, sizeof mpath, "%s/mic", dir);
    FILE *m = fopen(mpath, "w");
    fputs("0", m);
    fclose(m);
    int lfd = listen_at(lpath, 16), sfd = listen_at(spath, 16);
    FILE *mf = fopen(mpath, "r");
    int micfd = fileno(mf);

    pid_t pid = fork();
    if (pid == 0) {
        close(sfd);
        if (droid_pulse_seccomp()) { perror("seccomp"); _exit(3); }
        droid_pulse_proxy(lfd, spath, micfd);
        _exit(4);
    }
    close(lfd);
    uint8_t b[4096];
    size_t n;

    /* 1: the handshake answered, then a recording refused: the error comes at once */
    int c = connect_to(lpath, 0);
    CHECK(c >= 0);
    n = auth_pkt(b, 1);
    CHECK(write_all(c, b, n) == 0);
    struct pollfd sp = { sfd, POLLIN, 0 };
    CHECK(poll(&sp, 1, 2000) == 1);
    int srv = accept(sfd, NULL, NULL);
    CHECK(srv >= 0);
    long r = read_pkt(srv, b, sizeof b, 2000);
    CHECK(r > 0 && rbe(b + PF_HDR + 1) == PA_C_AUTH);
    uint32_t rep[] = { PA_C_REPLY, 1, 35 };
    n = pkt(b, rep, 3, NULL, 0);
    CHECK(write_all(srv, b, n) == 0);
    r = read_pkt(c, b, sizeof b, 2000);
    CHECK(r > 0 && rbe(b + PF_HDR + 1) == PA_C_REPLY);
    n = record_pkt(b, 2);
    double t = now_s();
    CHECK(write_all(c, b, n) == 0);
    r = read_pkt(c, b, sizeof b, 2000);
    double dt = now_s() - t;
    CHECK(is_access_error(b, r, 2));
    CHECK(dt < 0.2);
    printf("refusal after the handshake: %.1f ms\n", dt * 1000);
    /* nothing of the refused command reached the server */
    CHECK(read_pkt(srv, b, sizeof b, 200) == -1);
    close(c);
    close(srv);

    /* 2: the server never answers the handshake: a refused command is still answered at once */
    c = connect_to(lpath, 0);
    n = auth_pkt(b, 7);
    CHECK(write_all(c, b, n) == 0);
    CHECK(poll(&sp, 1, 2000) == 1);
    srv = accept(sfd, NULL, NULL);
    CHECK(read_pkt(srv, b, sizeof b, 2000) > 0);
    n = record_pkt(b, 8);
    t = now_s();
    CHECK(write_all(c, b, n) == 0);
    r = read_pkt(c, b, sizeof b, 2000);
    dt = now_s() - t;
    CHECK(is_access_error(b, r, 8));
    CHECK(dt < 0.2);
    printf("refusal with the handshake unanswered: %.1f ms\n", dt * 1000);
    close(c);
    close(srv);

    /* 3: a server whose accept queue is full: the new client is closed at once, the relay does not stall */
    close(sfd);
    sfd = listen_at(spath, 0);
    int fill[4], nf = 0;
    for (int i = 0; i < 4; i++) { int f = connect_to(spath, 1); if (f >= 0) fill[nf++] = f; }
    t = now_s();
    c = connect_to(lpath, 0);
    r = read_pkt(c, b, sizeof b, 3000);
    dt = now_s() - t;
    CHECK(r == 0);
    CHECK(dt < 0.5);
    printf("server queue full: client closed in %.1f ms\n", dt * 1000);
    close(c);
    /* the relay itself still answers: the queue drained, a new client is served */
    for (int i = 0; i < nf; i++) close(fill[i]);
    for (;;) { struct pollfd q = { sfd, POLLIN, 0 }; if (poll(&q, 1, 50) != 1) break; int a = accept(sfd, NULL, NULL); if (a < 0) break; close(a); }
    c = connect_to(lpath, 0);
    n = auth_pkt(b, 9);
    CHECK(write_all(c, b, n) == 0);
    sp.fd = sfd;
    CHECK(poll(&sp, 1, 2000) == 1);
    srv = accept(sfd, NULL, NULL);
    CHECK(srv >= 0 && read_pkt(srv, b, sizeof b, 2000) > 0);
    close(c);
    if (srv >= 0) close(srv);

    int st = 0;
    CHECK(waitpid(pid, &st, WNOHANG) == 0);     /* the relay is still running (not killed by its filter) */
    kill(pid, SIGKILL);
    waitpid(pid, &st, 0);
    unlink(lpath); unlink(spath); unlink(mpath); rmdir(dir);
    printf("pulse relay test: %d failed\n", fails);
    return fails != 0;
}
