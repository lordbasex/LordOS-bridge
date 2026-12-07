/* fetch_curl.c — the real transport for fetch.c: libcurl, one exchange per call, redirects off (fetch.c follows
 * them after checking the host), https only (plus http in a test build, for the 127.0.0.1 fixture server), TLS
 * verification on, connect and low-speed timeouts. */
#include "fetch.h"

#include <curl/curl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

typedef struct {
    LbHttp *h;
    CURL *c;
    int (*head)(const LbHttp *, void *);
    int (*body)(const void *, size_t, void *);
    void *bud;
    int head_done, aborted;
} Ctx;

static int64_t num(const char *p) {
    char *e;
    while (*p == ' ') p++;
    if (*p < '0' || *p > '9') return -1;
    unsigned long long v = strtoull(p, &e, 10);
    return v > INT64_MAX ? -1 : (int64_t)v;
}

static size_t on_header(char *b, size_t sz, size_t n, void *ud) {
    Ctx *x = ud;
    size_t len = sz * n;
    char line[1200];
    size_t k = len < sizeof line - 1 ? len : sizeof line - 1;
    memcpy(line, b, k);
    line[k] = 0;
    line[strcspn(line, "\r\n")] = 0;
    if (!strncmp(line, "HTTP/", 5)) {                    /* a new response (curl may show 100-continue first) */
        const char *sp = strchr(line, ' ');
        x->h->status = sp ? atoi(sp + 1) : 0;
        x->h->location[0] = 0;
        x->h->content_length = x->h->range_start = x->h->range_total = -1;
    } else if (!strncasecmp(line, "content-length:", 15)) x->h->content_length = num(line + 15);
    else if (!strncasecmp(line, "location:", 9)) {
        const char *v = line + 9;
        while (*v == ' ') v++;
        size_t vl = strlen(v);
        if (vl >= sizeof x->h->location) vl = 0;              /* too long: treated as no location (refused) */
        memcpy(x->h->location, v, vl);
        x->h->location[vl] = 0;
    } else if (!strncasecmp(line, "content-range:", 14)) {
        const char *v = line + 14;
        while (*v == ' ') v++;
        if (!strncasecmp(v, "bytes ", 6)) {
            x->h->range_start = num(v + 6);
            const char *sl = strchr(v, '/');
            x->h->range_total = sl ? num(sl + 1) : -1;
        }
    } else if (!line[0] && x->h->status >= 200) {        /* end of the final headers */
        if (!x->head_done) {
            x->head_done = 1;
            if (x->head(x->h, x->bud)) { x->aborted = 1; return 0; }
        }
    }
    return len;
}

static size_t on_body(char *b, size_t sz, size_t n, void *ud) {
    Ctx *x = ud;
    if (x->h->status < 200 || x->h->status >= 300) return sz * n;     /* a redirect's or an error's body: ignored */
    if (x->body(b, sz * n, x->bud)) { x->aborted = 1; return 0; }
    return sz * n;
}

static int curl_get(void *ud, const char *url, uint64_t from, LbHttp *h, int (*head)(const LbHttp *, void *),
                    int (*body)(const void *, size_t, void *), void *bud) {
    (void)ud;
    static int inited;
    if (!inited) { curl_global_init(CURL_GLOBAL_DEFAULT); inited = 1; }
    CURL *c = curl_easy_init();
    if (!c) return -1;
    Ctx x = {h, c, head, body, bud, 0, 0};
    char range[48];
    curl_easy_setopt(c, CURLOPT_URL, url);
#ifdef LB_TESTING
    curl_easy_setopt(c, CURLOPT_PROTOCOLS_STR, "https,http");
#else
    curl_easy_setopt(c, CURLOPT_PROTOCOLS_STR, "https");
#endif
    curl_easy_setopt(c, CURLOPT_FOLLOWLOCATION, 0L);
    curl_easy_setopt(c, CURLOPT_SSL_VERIFYPEER, 1L);
    curl_easy_setopt(c, CURLOPT_SSL_VERIFYHOST, 2L);
    curl_easy_setopt(c, CURLOPT_CONNECTTIMEOUT, 20L);
    curl_easy_setopt(c, CURLOPT_LOW_SPEED_LIMIT, 1024L);
    curl_easy_setopt(c, CURLOPT_LOW_SPEED_TIME, 60L);
    curl_easy_setopt(c, CURLOPT_USERAGENT, "lordos-bridge/0.0.2");
    curl_easy_setopt(c, CURLOPT_ACCEPT_ENCODING, NULL);           /* the bytes on the wire are the file */
    curl_easy_setopt(c, CURLOPT_NOSIGNAL, 1L);
    if (from) {
        snprintf(range, sizeof range, "%llu-", (unsigned long long)from);
        curl_easy_setopt(c, CURLOPT_RANGE, range);
    }
    curl_easy_setopt(c, CURLOPT_HEADERFUNCTION, on_header);
    curl_easy_setopt(c, CURLOPT_HEADERDATA, &x);
    curl_easy_setopt(c, CURLOPT_WRITEFUNCTION, on_body);
    curl_easy_setopt(c, CURLOPT_WRITEDATA, &x);
    CURLcode rc = curl_easy_perform(c);
    curl_easy_cleanup(c);
    if (x.aborted) return -1;
    if (!x.head_done && h->status >= 200) {               /* headers without the blank line (should not happen) */
        if (head(h, bud)) return -1;
    }
    /* a partial transfer is reported through the byte count, not here: fetch.c sees it as TRUNCATED */
    if (rc == CURLE_PARTIAL_FILE || rc == CURLE_RECV_ERROR || rc == CURLE_OPERATION_TIMEDOUT) return h->status ? 0 : -1;
    return rc == CURLE_OK ? 0 : -1;
}

LbTransport lb_transport_curl(void) {
    LbTransport t = {curl_get, NULL};
    return t;
}
