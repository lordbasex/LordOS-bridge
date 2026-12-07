/* fetch.h — download one catalog entry: mirrors in order, resumable, size-capped, verified before use.
 *
 *   <dir>/<file>.part   bytes so far (resumed with a Range request; restarted if the server ignores the range)
 *   <dir>/<file>        appears only after its size and SHA-256 match the catalog's pin
 *
 * Rules (docs/SECURITY.md §2): only https URLs; every URL and every redirect target must be on the entry's host list
 * (a redirect to any other host, or to http, is refused and the next mirror is tried); at most LB_MAX_REDIRECTS hops;
 * the server's announced size (Content-Length / Content-Range total) must equal the pin; never more than the pinned
 * size is written; a file whose hash does not match is deleted. Files are opened relative to a directory fd with
 * O_NOFOLLOW, must be regular files with one link, and the folder must be the caller's, mode 0700, not a symlink.
 *
 * The network is a transport (LbTransport) so tests can feed every bad server behaviour without a network. The real
 * transport is libcurl with redirects off (fetch_curl.c); in LordOS the product moves to the fixed-host fetcher of hook
 * X11. A test build (-DLB_TESTING) also accepts http://127.0.0.1 so a local fixture server can stand in. */
#ifndef LB_FETCH_H
#define LB_FETCH_H

#include "catalog.h"

#include <stddef.h>
#include <stdint.h>

#define LB_MAX_REDIRECTS 5

typedef enum {
    LB_F_OK = 0,
    LB_F_NOT_PINNED,        /* the entry has no SHA-256 or no size: refused before any request */
    LB_F_BAD_NAME,          /* the file name is not safe */
    LB_F_BAD_URL,           /* not https, no host, or a host outside the entry's list */
    LB_F_REDIRECT_HOST,     /* a redirect to another host or scheme */
    LB_F_TOO_MANY_REDIRECTS,
    LB_F_HTTP,              /* an HTTP status other than 200/206/3xx */
    LB_F_NET,               /* the transport failed */
    LB_F_WRONG_SIZE,        /* the server announced a size other than the pin */
    LB_F_TOO_BIG,           /* the server sent more bytes than the pin */
    LB_F_TRUNCATED,         /* the connection ended before the pinned size (the .part stays, to resume) */
    LB_F_BAD_HASH,          /* full size, wrong SHA-256: the file is deleted */
    LB_F_UNSAFE_PATH,       /* a symlink, a hard link, a non-regular file, or a folder that isn't private */
    LB_F_IO,
} LbFetchErr;

const char *lb_fetch_err_text(LbFetchErr e);

/* one HTTP exchange, redirects NOT followed. The transport fills h from the response headers and calls head() once
 * before any body byte; then, for a 2xx status only, body() for each chunk. Either callback returns nonzero to abort
 * the transfer. Returns 0 if the exchange ended normally (any status, possibly short), -1 on a network error or an
 * abort. */
typedef struct {
    int status;
    char location[1024];            /* for 3xx */
    int64_t content_length;         /* -1 unknown */
    int64_t range_start, range_total;   /* from Content-Range on 206, else -1 */
} LbHttp;

typedef struct {
    int (*get)(void *ud, const char *url, uint64_t from, LbHttp *h, int (*head)(const LbHttp *h, void *bud),
               int (*body)(const void *p, size_t n, void *bud), void *bud);
    void *ud;
} LbTransport;

typedef void (*LbProgress)(uint64_t have, uint64_t total, void *ud);

/* download e into the folder dirfd; on LB_F_OK the verified file is <file> in that folder. which_url gets the index of
 * the mirror that worked (or the last tried). */
LbFetchErr lb_fetch(const LbTransport *t, const LbEntry *e, int dirfd, LbProgress pr, void *pud, int *which_url);
/* the verified file, opened read-only (size and SHA-256 rechecked now), or -1 with *err set */
int lb_open_verified(const LbEntry *e, int dirfd, LbFetchErr *err);
/* parse scheme://host[:port]/...; 0 ok. https only, or http only for 127.0.0.1 in a test build. */
int lb_url_host(const char *url, char *host, size_t n);
/* open (creating it 0700 if needed) a private folder: refuses symlinks at the last component, other owners, and
 * group/other permission bits. Returns an O_DIRECTORY fd or -1. */
int lb_private_dir(const char *path);

/* the libcurl transport (fetch_curl.c) */
LbTransport lb_transport_curl(void);

#endif
