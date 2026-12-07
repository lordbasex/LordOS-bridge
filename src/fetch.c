/* fetch.c — see fetch.h. */
#include "fetch.h"
#include "sha256.h"

#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <unistd.h>

const char *lb_fetch_err_text(LbFetchErr e) {
    switch (e) {
    case LB_F_OK: return "ok";
    case LB_F_NOT_PINNED: return "not offered: the catalog has no pinned size and SHA-256 for it";
    case LB_F_BAD_NAME: return "unsafe file name in the catalog";
    case LB_F_BAD_URL: return "URL refused (only https, only the catalog's hosts)";
    case LB_F_REDIRECT_HOST: return "redirect to another host or to plain http refused";
    case LB_F_TOO_MANY_REDIRECTS: return "too many redirects";
    case LB_F_HTTP: return "the server answered with an error";
    case LB_F_NET: return "network error";
    case LB_F_WRONG_SIZE: return "the server's file is not the pinned size";
    case LB_F_TOO_BIG: return "the server sent more than the pinned size";
    case LB_F_TRUNCATED: return "the download stopped early (run it again to resume)";
    case LB_F_BAD_HASH: return "SHA-256 mismatch: the file was deleted";
    case LB_F_UNSAFE_PATH: return "unsafe download folder or file (symlink, hard link or not private)";
    case LB_F_IO: return "could not write the file";
    }
    return "?";
}

int lb_url_host(const char *url, char *host, size_t n) {
    const char *p;
    if (!strncmp(url, "https://", 8)) p = url + 8;
#ifdef LB_TESTING
    else if (!strncmp(url, "http://127.0.0.1:", 17) || !strncmp(url, "http://127.0.0.1/", 17)) p = url + 7;
#endif
    else return -1;
    size_t k = strcspn(p, ":/?#");
    if (!k || k >= n) return -1;
    for (size_t i = 0; i < k; i++) {
        char c = p[i];
        if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '.' || c == '-')) return -1;
    }
    if (p[k] && p[k] != ':' && p[k] != '/') return -1;          /* no query or fragment straight after the host */
    if (p[k] == ':') {                                          /* a port: 1-5 digits, then '/' or the end */
        size_t d = 0;
        while (p[k + 1 + d] >= '0' && p[k + 1 + d] <= '9') d++;
        if (!d || d > 5 || (p[k + 1 + d] && p[k + 1 + d] != '/')) return -1;
    }
    memcpy(host, p, k);
    host[k] = 0;
    for (const char *q = url; *q; q++) if ((unsigned char)*q <= 0x20 || *q == 0x7f) return -1;
    return 0;
}

int lb_private_dir(const char *path) {
    if (mkdir(path, 0700) && errno != EEXIST) return -1;
    int fd = open(path, O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
    if (fd < 0) return -1;
    struct stat st;
    if (fstat(fd, &st) || st.st_uid != geteuid() || (st.st_mode & 077)) { close(fd); errno = EPERM; return -1; }
    return fd;
}

/* open <name> in dirfd safely: no symlink, regular, one link, ours */
static int open_safe(int dirfd, const char *name, int flags) {
    int fd = openat(dirfd, name, flags | O_NOFOLLOW | O_CLOEXEC | O_NOCTTY, 0600);
    if (fd < 0) return -1;
    struct stat st;
    if (fstat(fd, &st) || !S_ISREG(st.st_mode) || st.st_nlink != 1 || st.st_uid != geteuid()) { close(fd); errno = EPERM; return -2; }
    return fd;
}

typedef struct {
    int fd;
    uint64_t off, cap;
    const LbEntry *e;
    int verdict;                        /* LbFetchErr decided in head(), or -1 = body accepted */
    int too_big, ioerr, restarted;
    LbProgress pr;
    void *pud;
} Sink;

static int sink_head(const LbHttp *h, void *ud) {
    Sink *s = ud;
    if (h->status >= 300 && h->status < 400) { s->verdict = LB_F_OK; return 0; }   /* no body wanted; handled after */
    if (h->status == 200) {
        if (h->content_length >= 0 && (uint64_t)h->content_length != s->cap) { s->verdict = LB_F_WRONG_SIZE; return 1; }
        if (s->off) {                    /* the server ignored our range: start over */
            if (ftruncate(s->fd, 0)) { s->verdict = LB_F_IO; return 1; }
            s->off = 0;
            s->restarted = 1;
        }
    } else if (h->status == 206) {
        if (h->range_start < 0 || (uint64_t)h->range_start != s->off || h->range_total < 0 || (uint64_t)h->range_total != s->cap ||
            (h->content_length >= 0 && (uint64_t)h->content_length != s->cap - s->off)) { s->verdict = LB_F_WRONG_SIZE; return 1; }
    } else { s->verdict = LB_F_HTTP; return 1; }
    s->verdict = -1;
    return 0;
}

static int sink_body(const void *p, size_t n, void *ud) {
    Sink *s = ud;
    if (s->verdict != -1) return 1;
    if (n > s->cap - s->off) { s->too_big = 1; return 1; }
    const char *c = p;
    while (n) {
        ssize_t w = pwrite(s->fd, c, n, (off_t)s->off);
        if (w < 0 && errno == EINTR) continue;
        if (w <= 0) { s->ioerr = 1; return 1; }
        c += w; n -= (size_t)w; s->off += (uint64_t)w;
    }
    if (s->pr) s->pr(s->off, s->cap, s->pud);
    return 0;
}

static LbFetchErr check_hash(int fd, const LbEntry *e) {
    char hex[65];
    struct stat st;
    if (fstat(fd, &st) || (uint64_t)st.st_size != e->size) return LB_F_WRONG_SIZE;
    if (lb_sha256_fd(fd, hex)) return LB_F_IO;
    return strcmp(hex, e->sha256) ? LB_F_BAD_HASH : LB_F_OK;
}

/* one mirror: redirects followed here, never by the transport; bytes go into .part */
static LbFetchErr from_mirror(const LbTransport *t, const LbEntry *e, const char *url0, int fd, LbProgress pr, void *pud) {
    char url[1024], host[256];
    if (strlen(url0) >= sizeof url) return LB_F_BAD_URL;
    snprintf(url, sizeof url, "%s", url0);
    if (lb_url_host(url, host, sizeof host) || !lb_host_allowed(e, host)) return LB_F_BAD_URL;
    struct stat st;
    if (fstat(fd, &st)) return LB_F_IO;
    uint64_t have = (uint64_t)st.st_size;
    if (have > e->size) { if (ftruncate(fd, 0)) return LB_F_IO; have = 0; }
    if (have == e->size) return LB_F_OK;
    for (int hop = 0; hop <= LB_MAX_REDIRECTS; hop++) {
        LbHttp h;
        memset(&h, 0, sizeof h);
        h.content_length = h.range_start = h.range_total = -1;
        Sink s = {fd, have, e->size, e, LB_F_NET, 0, 0, 0, pr, pud};
        int rc = t->get(t->ud, url, have, &h, sink_head, sink_body, &s);
        if (s.too_big) return LB_F_TOO_BIG;
        if (s.ioerr) return LB_F_IO;
        if (s.verdict > 0) return (LbFetchErr)s.verdict;
        if (h.status >= 300 && h.status < 400) {
            char nh[256];
            if (!h.location[0] || lb_url_host(h.location, nh, sizeof nh) || !lb_host_allowed(e, nh)) return LB_F_REDIRECT_HOST;
            if (!strncmp(url, "https://", 8) && strncmp(h.location, "https://", 8)) return LB_F_REDIRECT_HOST;
            snprintf(url, sizeof url, "%s", h.location);
            continue;
        }
        if (s.verdict != -1) return rc ? LB_F_NET : LB_F_HTTP;
        if (s.off < e->size) return LB_F_TRUNCATED;      /* short body, or a dropped connection */
        return LB_F_OK;
    }
    return LB_F_TOO_MANY_REDIRECTS;
}

LbFetchErr lb_fetch(const LbTransport *t, const LbEntry *e, int dirfd, LbProgress pr, void *pud, int *which) {
    char part[160];
    if (which) *which = -1;
    if (!e->size || !lb_sha256_hex_ok(e->sha256) || !e->nurl) return LB_F_NOT_PINNED;
    if (!lb_file_name_ok(e->file)) return LB_F_BAD_NAME;
    snprintf(part, sizeof part, "%s.part", e->file);
    LbFetchErr err;
    int done = lb_open_verified(e, dirfd, &err);
    if (done >= 0) { close(done); return LB_F_OK; }      /* already here and good */
    if (err == LB_F_UNSAFE_PATH) return err;
    if (err == LB_F_BAD_HASH || err == LB_F_WRONG_SIZE) unlinkat(dirfd, e->file, 0);
    LbFetchErr last = LB_F_NET;
    for (int i = 0; i < e->nurl; i++) {
        if (which) *which = i;
        int fd = open_safe(dirfd, part, O_RDWR | O_CREAT);
        if (fd < 0) return fd == -2 ? LB_F_UNSAFE_PATH : (errno == ELOOP ? LB_F_UNSAFE_PATH : LB_F_IO);
        last = from_mirror(t, e, e->url[i], fd, pr, pud);
        if (last == LB_F_OK) {
            last = check_hash(fd, e);
            if (last == LB_F_OK) {
                if (fsync(fd) || renameat(dirfd, part, dirfd, e->file)) last = LB_F_IO;
                close(fd);
                return last;
            }
            unlinkat(dirfd, part, 0);                   /* a complete file with the wrong hash is never kept */
        } else if (last == LB_F_TOO_BIG || last == LB_F_WRONG_SIZE) {
            if (ftruncate(fd, 0)) { /* nothing more to do */ }
        }
        close(fd);
        if (last == LB_F_IO || last == LB_F_UNSAFE_PATH) return last;
    }
    return last;
}

int lb_open_verified(const LbEntry *e, int dirfd, LbFetchErr *err) {
    if (!e->size || !lb_sha256_hex_ok(e->sha256)) { *err = LB_F_NOT_PINNED; return -1; }
    if (!lb_file_name_ok(e->file)) { *err = LB_F_BAD_NAME; return -1; }
    int fd = open_safe(dirfd, e->file, O_RDONLY);
    if (fd == -2 || (fd < 0 && errno == ELOOP)) { *err = LB_F_UNSAFE_PATH; return -1; }
    if (fd < 0) { *err = LB_F_IO; return -1; }
    *err = check_hash(fd, e);
    if (*err) { close(fd); return -1; }
    return fd;
}
