/* wlctx.c — hand lord-server a listening socket for Android (wp_security_context_v1, engine "lordos.android").
 *
 * Runs as the person (it is an ordinary, unsandboxed client of the person's compositor, which is who may create a
 * context). Speaks the Wayland wire protocol directly: get the registry, bind the manager, create_listener with
 * the listening socket and the close fd, set engine / app id / instance id, commit, then a sync to see that the
 * compositor accepted it. The listening socket stays with lord-server; it stops listening when the other end of
 * close_fd (held by the launcher) is closed. Any compositor reply is read with bounds checks. */
#include "droid.h"
#include <errno.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>

typedef struct { uint8_t b[1024]; size_t n; } Msg;

static void put32(Msg *m, uint32_t v) { if (m->n + 4 <= sizeof m->b) { memcpy(m->b + m->n, &v, 4); m->n += 4; } }
static void putstr(Msg *m, const char *s) {
    uint32_t l = (uint32_t)strlen(s) + 1;
    put32(m, l);
    if (m->n + ((l + 3) & ~3u) > sizeof m->b) return;
    memset(m->b + m->n, 0, (l + 3) & ~3u);
    memcpy(m->b + m->n, s, l);
    m->n += (l + 3) & ~3u;
}
static void begin(Msg *m, uint32_t obj) { m->n = 0; put32(m, obj); put32(m, 0); }
static int send_msg(int fd, Msg *m, uint16_t op, const int *fds, int nfd) {
    uint32_t hdr = ((uint32_t)m->n << 16) | op;
    memcpy(m->b + 4, &hdr, 4);
    struct iovec iov = { m->b, m->n };
    union { struct cmsghdr h; char buf[CMSG_SPACE(2 * sizeof(int))]; } u;
    struct msghdr mh = { .msg_iov = &iov, .msg_iovlen = 1 };
    if (nfd > 0) {
        memset(&u, 0, sizeof u);
        mh.msg_control = u.buf;
        mh.msg_controllen = CMSG_SPACE((size_t)nfd * sizeof(int));
        struct cmsghdr *c = CMSG_FIRSTHDR(&mh);
        c->cmsg_level = SOL_SOCKET;
        c->cmsg_type = SCM_RIGHTS;
        c->cmsg_len = CMSG_LEN((size_t)nfd * sizeof(int));
        memcpy(CMSG_DATA(c), fds, (size_t)nfd * sizeof(int));
    }
    ssize_t w;
    do w = sendmsg(fd, &mh, MSG_NOSIGNAL); while (w < 0 && errno == EINTR);
    return w == (ssize_t)m->n ? 0 : -1;
}

/* Reads events until wl_callback `cb` is done. Records the global name of the security-context manager.
 * Returns 0, or -1 on error (including a wl_display.error). */
static int pump(int fd, uint32_t cb, uint32_t *mgr_name) {
    static uint8_t buf[65536];
    size_t have = 0;
    for (;;) {
        ssize_t r = recv(fd, buf + have, sizeof buf - have, 0);
        if (r < 0 && errno == EINTR) continue;
        if (r <= 0) return -1;
        have += (size_t)r;
        size_t off = 0;
        while (have - off >= 8) {
            uint32_t obj, hdr;
            memcpy(&obj, buf + off, 4);
            memcpy(&hdr, buf + off + 4, 4);
            size_t len = hdr >> 16;
            uint16_t op = hdr & 0xffff;
            if (len < 8 || (len & 3)) return -1;
            if (have - off < len) break;
            const uint8_t *p = buf + off + 8;
            size_t pl = len - 8;
            if (obj == 1 && op == 0) {                  /* wl_display.error(object, code, message) */
                uint32_t code = 0;
                if (pl >= 8) memcpy(&code, p + 4, 4);
                fprintf(stderr, "lord-droid: compositor error %u\n", code);
                return -1;
            }
            if (obj == 2 && op == 0 && pl >= 8) {       /* wl_registry.global(name, interface, version) */
                uint32_t name, sl;
                memcpy(&name, p, 4);
                memcpy(&sl, p + 4, 4);
                if (sl > 0 && sl <= pl - 8 && p[8 + sl - 1] == 0 &&
                    !strcmp((const char *)p + 8, "wp_security_context_manager_v1"))
                    *mgr_name = name;
            }
            if (obj == cb && op == 0) return 0;         /* wl_callback.done */
            off += len;
        }
        memmove(buf, buf + off, have - off);
        have -= off;
        if (have == sizeof buf) return -1;
    }
}

int droid_wlctx(const char *display_path, int listen_fd, int close_fd, const char *instance) {
    int fd = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
    struct sockaddr_un a = { .sun_family = AF_UNIX };
    if (fd < 0 || strlen(display_path) >= sizeof a.sun_path) return -1;
    strcpy(a.sun_path, display_path);
    if (connect(fd, (struct sockaddr *)&a, sizeof a) != 0) { perror("lord-droid: connect to the compositor"); close(fd); return -1; }
    Msg m;
    uint32_t mgr = 0;
    begin(&m, 1); put32(&m, 2); send_msg(fd, &m, 1, NULL, 0);      /* wl_display.get_registry(2) */
    begin(&m, 1); put32(&m, 3); send_msg(fd, &m, 0, NULL, 0);      /* wl_display.sync(3) */
    if (pump(fd, 3, &mgr) != 0 || !mgr) {
        fprintf(stderr, "lord-droid: the compositor offers no wp_security_context_manager_v1\n");
        close(fd);
        return -1;
    }
    begin(&m, 2); put32(&m, mgr); putstr(&m, "wp_security_context_manager_v1"); put32(&m, 1); put32(&m, 4);
    send_msg(fd, &m, 0, NULL, 0);                                   /* wl_registry.bind -> 4 */
    int fds[2] = { listen_fd, close_fd };
    begin(&m, 4); put32(&m, 5); send_msg(fd, &m, 1, fds, 2);       /* create_listener -> 5 */
    begin(&m, 5); putstr(&m, "lordos.android"); send_msg(fd, &m, 1, NULL, 0);
    begin(&m, 5); putstr(&m, "android"); send_msg(fd, &m, 2, NULL, 0);
    begin(&m, 5); putstr(&m, instance); send_msg(fd, &m, 3, NULL, 0);
    begin(&m, 5); send_msg(fd, &m, 4, NULL, 0);                     /* commit */
    begin(&m, 1); put32(&m, 6); send_msg(fd, &m, 0, NULL, 0);      /* sync(6) */
    int rc = pump(fd, 6, &mgr);
    close(fd);
    return rc;
}
