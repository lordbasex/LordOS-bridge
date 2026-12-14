/* pulseproxy.c — the relay between Android's PulseAudio clients and the person's pipewire-pulse (see pulse.h).
 * Runs as the person, in the Android service's supervisor cgroup, with a seccomp allowlist: no open, no exec,
 * no new sockets except AF_UNIX ones to connect to the server. */
#include "pulse.h"
#include <errno.h>
#include <linux/audit.h>
#include <linux/filter.h>
#include <linux/seccomp.h>
#include <poll.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/prctl.h>
#include <sys/socket.h>
#include <sys/syscall.h>
#include <sys/un.h>
#include <time.h>
#include <unistd.h>

#define MAX_CONN 32

typedef struct {
    int cfd, sfd;           /* the container's client; our connection to the server */
    PfBuf cin, sin;         /* bytes read, not yet a whole packet */
    PfBuf cout, sout;       /* to write: to the client, to the server */
    PfConn st;
    double last;            /* last traffic (monotonic seconds) */
    double t0;              /* accepted */
    double t_auth;          /* the client's AUTH went to the server (0: not yet, or answered) */
    double t_denied;        /* the first refusal */
} Conn;

static double mono(void) {
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return (double)t.tv_sec + t.tv_nsec / 1e9;
}

static int mic_allowed(int fd) {
    char b = '0';
    return fd >= 0 && pread(fd, &b, 1, 0) == 1 && b == '1';
}

/* why: what ended it (the client left, the server left, a bad packet, the microphone taken back, ...). Logged when a
 * command was refused or the handshake was still waiting: a client that waits on us is what makes a recorder stall. */
static void conn_close(Conn *c, const char *why) {
    if (c->cfd >= 0) close(c->cfd);
    if (c->sfd >= 0) close(c->sfd);
    double now = mono();
    if (c->st.denied)
        fprintf(stderr, "lord-droid: sound: a client ended (%s) %.2f s after it connected, %u command(s) refused "
                "(last: command %u, %.2f s after it connected)\n", why, now - c->t0, c->st.denied, c->st.last_denied,
                c->t_denied - c->t0);
    else if (c->t_auth > 0)
        fprintf(stderr, "lord-droid: sound: a client ended (%s) %.2f s after it connected, its handshake not answered "
                "by the sound server in %.2f s\n", why, now - c->t0, now - c->t_auth);
    pf_free(&c->cin); pf_free(&c->sin); pf_free(&c->cout); pf_free(&c->sout);
    memset(c, 0, sizeof *c);
    c->cfd = c->sfd = -1;
}

/* read what is there (fds passed with it are dropped by recv without a control buffer), then cut whole packets */
static int pump(int fd, PfBuf *in, Conn *c, int from_client, int mic) {
    uint8_t tmp[65536];
    ssize_t r = recv(fd, tmp, sizeof tmp, MSG_DONTWAIT | MSG_CMSG_CLOEXEC);
    if (r == 0) return -1;
    if (r < 0) return errno == EAGAIN || errno == EINTR ? 0 : -1;
    if (pf_put(in, tmp, (size_t)r)) return -2;
    size_t off = 0, len;
    for (;;) {
        int need = pf_frame(in->p + off, in->n - off, &len);
        if (need < 0) return -2;
        if (need > 0) break;
        int pending = c->st.auth_pending;
        unsigned denied = c->st.denied;
        int bad = from_client ? pf_client_packet(&c->st, in->p + off, len, mic, &c->sout, &c->cout)
                              : pf_server_packet(&c->st, in->p + off, len, &c->cout);
        if (bad) return -2;
        if (!pending && c->st.auth_pending) c->t_auth = mono();
        if (pending && !c->st.auth_pending) {
            double w = mono() - c->t_auth;
            if (w > 1.0) fprintf(stderr, "lord-droid: sound: the sound server answered a client's handshake in %.2f s\n", w);
            c->t_auth = 0;
        }
        if (!denied && c->st.denied) c->t_denied = mono();
        off += len;
    }
    memmove(in->p, in->p + off, in->n - off);
    in->n -= off;
    return 0;
}

static int flush(int fd, PfBuf *b) {
    while (b->n) {
        ssize_t w = send(fd, b->p, b->n, MSG_DONTWAIT | MSG_NOSIGNAL);
        if (w < 0) return errno == EAGAIN || errno == EINTR ? 0 : -1;
        memmove(b->p, b->p + w, b->n - (size_t)w);
        b->n -= (size_t)w;
    }
    return 0;
}

static int connect_server(const char *path) {
    struct sockaddr_un a = { .sun_family = AF_UNIX };
    if (strlen(path) >= sizeof a.sun_path) return -1;
    memcpy(a.sun_path, path, strlen(path) + 1);
    /* non-blocking: the relay is one thread, and a server whose accept queue is full would block the connect and with
     * it every other client; refused at once (EAGAIN), the new client's connection is closed and its open fails fast */
    int fd = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC | SOCK_NONBLOCK, 0);
    if (fd < 0) return -1;
    if (connect(fd, (struct sockaddr *)&a, sizeof a)) {
        if (errno == EAGAIN) fprintf(stderr, "lord-droid: sound: the sound server is busy (its queue is full): a client refused\n");
        close(fd);
        return -1;
    }
    return fd;
}

int droid_pulse_proxy(int listen_fd, const char *server_path, int mic_fd) {
    static Conn conns[MAX_CONN];
    for (int i = 0; i < MAX_CONN; i++) { memset(&conns[i], 0, sizeof conns[i]); conns[i].cfd = conns[i].sfd = -1; }
    pid_t self = getpid();
    int mic = mic_allowed(mic_fd);
    fprintf(stderr, "lord-droid: sound: relaying Android to %s, microphone %s\n", server_path, mic ? "allowed" : "off");
    struct timespec last;
    clock_gettime(CLOCK_MONOTONIC, &last);
    for (;;) {
        struct pollfd pf[1 + 2 * MAX_CONN];
        int map[1 + 2 * MAX_CONN];
        int n = 0;
        pf[n] = (struct pollfd){ listen_fd, POLLIN, 0 }; map[n++] = -1;
        for (int i = 0; i < MAX_CONN; i++) {
            Conn *c = &conns[i];
            if (c->cfd < 0) continue;
            /* back-pressure: stop reading a side while the other side's queue is full */
            pf[n] = (struct pollfd){ c->cfd, (short)((c->sout.n < PF_BUF_MAX / 2 ? POLLIN : 0) | (c->cout.n ? POLLOUT : 0)), 0 };
            map[n++] = i;
            pf[n] = (struct pollfd){ c->sfd, (short)((c->cout.n < PF_BUF_MAX / 2 ? POLLIN : 0) | (c->sout.n ? POLLOUT : 0)), 0 };
            map[n++] = i;
        }
        int r = poll(pf, (nfds_t)n, 1000);
        if (r < 0 && errno != EINTR) return -1;
        struct timespec now;
        clock_gettime(CLOCK_MONOTONIC, &now);
        if (now.tv_sec != last.tv_sec) {
            last = now;
            int m = mic_allowed(mic_fd);
            if (m != mic) {
                fprintf(stderr, "lord-droid: sound: microphone %s\n", m ? "allowed" : "turned off");
                /* turned off: a client that records loses its connection (the HAL reconnects, without the mic) */
                if (!m) for (int i = 0; i < MAX_CONN; i++) if (conns[i].cfd >= 0 && conns[i].st.recorded) conn_close(&conns[i], "microphone taken back");
                mic = m;
            }
        }
        if (r <= 0) continue;
        if (pf[0].revents & POLLIN) {
            int cfd = accept4(listen_fd, NULL, NULL, SOCK_CLOEXEC | SOCK_NONBLOCK);
            int slot = -1;
            for (int i = 0; cfd >= 0 && i < MAX_CONN; i++) if (conns[i].cfd < 0) { slot = i; break; }
            if (cfd >= 0 && slot < 0) {
                /* full: Waydroid's HAL leaves a connection behind after each failed open (seen when the microphone is
                 * refused); the one quiet the longest goes, a playing stream never is */
                for (int i = 0; i < MAX_CONN; i++) if (slot < 0 || conns[i].last < conns[slot].last) slot = i;
                conn_close(&conns[slot], "too many connections, the quietest went");
            }
            double tc = mono();
            int sfd = slot >= 0 ? connect_server(server_path) : -1;
            if (mono() - tc > 0.2) fprintf(stderr, "lord-droid: sound: connecting to the sound server took %.2f s\n", mono() - tc);
            if (cfd >= 0 && sfd < 0) {
                close(cfd);
                fprintf(stderr, "lord-droid: sound: the sound server is not there\n");
            } else if (cfd >= 0) {
                Conn *c = &conns[slot];
                c->cfd = cfd;
                c->sfd = sfd;
                c->st.proxy_pid = self;
                c->last = c->t0 = (double)now.tv_sec + now.tv_nsec / 1e9;
            }
        }
        for (int k = 1; k < n; k++) {
            Conn *c = &conns[map[k]];
            if (c->cfd < 0 || !pf[k].revents) continue;
            int client = pf[k].fd == c->cfd;
            c->last = (double)now.tv_sec + now.tv_nsec / 1e9;
            const char *why = NULL;
            if ((pf[k].revents & POLLOUT) && flush(pf[k].fd, client ? &c->cout : &c->sout)) why = client ? "client gone" : "server gone";
            if (!why && (pf[k].revents & POLLIN)) {
                int r2 = pump(pf[k].fd, client ? &c->cin : &c->sin, c, client, mic);
                if (r2 == -2) why = client ? "bad packet from the client" : "bad packet from the server";
                else if (r2) why = client ? "client left" : "server left";
            }
            if (!why && (pf[k].revents & (POLLHUP | POLLERR)) && !(pf[k].revents & POLLIN)) why = client ? "client hung up" : "server hung up";
            if (!why && flush(c->cfd, &c->cout)) why = "client gone";
            if (!why && flush(c->sfd, &c->sout)) why = "server gone";
            if (why) conn_close(c, why);
        }
    }
}

/* What the relay may do: move bytes, accept, open AF_UNIX connections to the server, read the mic flag. */
int droid_pulse_seccomp(void) {
#define ALLOW(nr) BPF_JUMP(BPF_JMP | BPF_JEQ | BPF_K, (nr), 0, 1), BPF_STMT(BPF_RET | BPF_K, SECCOMP_RET_ALLOW)
    struct sock_filter f[] = {
        BPF_STMT(BPF_LD | BPF_W | BPF_ABS, offsetof(struct seccomp_data, arch)),
        BPF_JUMP(BPF_JMP | BPF_JEQ | BPF_K, AUDIT_ARCH_X86_64, 1, 0),
        BPF_STMT(BPF_RET | BPF_K, SECCOMP_RET_KILL_PROCESS),
        BPF_STMT(BPF_LD | BPF_W | BPF_ABS, offsetof(struct seccomp_data, nr)),
        BPF_JUMP(BPF_JMP | BPF_JGE | BPF_K, 0x40000000u, 0, 1),
        BPF_STMT(BPF_RET | BPF_K, SECCOMP_RET_KILL_PROCESS),
        /* socket(AF_UNIX, ...) only */
        BPF_JUMP(BPF_JMP | BPF_JEQ | BPF_K, SYS_socket, 0, 3),
        BPF_STMT(BPF_LD | BPF_W | BPF_ABS, offsetof(struct seccomp_data, args[0])),
        BPF_JUMP(BPF_JMP | BPF_JEQ | BPF_K, AF_UNIX, 0, 1),
        BPF_STMT(BPF_RET | BPF_K, SECCOMP_RET_ALLOW),
        BPF_STMT(BPF_LD | BPF_W | BPF_ABS, offsetof(struct seccomp_data, nr)),
        ALLOW(SYS_read), ALLOW(SYS_write), ALLOW(SYS_pread64), ALLOW(SYS_close), ALLOW(SYS_poll), ALLOW(SYS_ppoll),
        ALLOW(SYS_recvfrom), ALLOW(SYS_recvmsg), ALLOW(SYS_sendto), ALLOW(SYS_sendmsg), ALLOW(SYS_accept4),
        ALLOW(SYS_connect), ALLOW(SYS_clock_gettime), ALLOW(SYS_getpid), ALLOW(SYS_brk), ALLOW(SYS_mmap),
        ALLOW(SYS_munmap), ALLOW(SYS_mremap), ALLOW(SYS_exit), ALLOW(SYS_exit_group), ALLOW(SYS_rt_sigreturn),
        ALLOW(SYS_restart_syscall), ALLOW(SYS_fstat), ALLOW(SYS_newfstatat), ALLOW(SYS_lseek), ALLOW(SYS_futex),
        BPF_STMT(BPF_RET | BPF_K, SECCOMP_RET_ERRNO | EPERM),
    };
#undef ALLOW
    struct sock_fprog prog = { (unsigned short)(sizeof f / sizeof f[0]), f };
    if (prctl(PR_SET_NO_NEW_PRIVS, 1, 0, 0, 0)) return -1;
    return (int)syscall(SYS_seccomp, SECCOMP_SET_MODE_FILTER, 0, &prog);
}
