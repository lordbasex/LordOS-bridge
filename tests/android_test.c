/* android_test.c — the Android state machine, the state file, the downloader (every bad server we could think of,
 * through a fake transport) and path safety. Built with ASan + UBSan and -DLB_TESTING (make test). No network. */
#include "../src/android.h"
#include "../src/backend.h"
#include "../src/catalog.h"
#include "../src/fetch.h"
#include "../src/sha256.h"

#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

static int fails, checks;
#define CHECK(c) do { checks++; if (!(c)) { fails++; fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); } } while (0)

/* ---------- a fake server ---------- */

typedef struct {
    const char *url;
    int status;                 /* 200, 404, 302… */
    const char *location;
    const unsigned char *body;
    size_t len;
    int ranges;                 /* honours Range with 206 */
    int64_t lie_length;         /* >=0: announce this Content-Length instead; -2: announce none */
    int64_t lie_total;          /* >=0: announce this Content-Range total instead */
    size_t cut;                 /* >0: stop after this many body bytes (a dropped connection) */
} Route;

typedef struct { Route r[8]; int n; int calls; uint64_t last_from; } Fake;

static int fake_get(void *ud, const char *url, uint64_t from, LbHttp *h, int (*head)(const LbHttp *, void *),
                    int (*body)(const void *, size_t, void *), void *bud) {
    Fake *f = ud;
    f->calls++;
    f->last_from = from;
    const Route *r = NULL;
    for (int i = 0; i < f->n; i++) if (!strcmp(f->r[i].url, url)) r = &f->r[i];
    if (!r) return -1;                                    /* host unreachable */
    h->status = r->status;
    if (r->location) snprintf(h->location, sizeof h->location, "%s", r->location);
    size_t start = 0;
    if (r->status == 200) {
        if (from && r->ranges && from <= r->len) {
            h->status = 206;
            start = (size_t)from;
            h->range_start = (int64_t)from;
            h->range_total = r->lie_total >= 0 ? r->lie_total : (int64_t)r->len;
        }
        h->content_length = r->lie_length >= 0 ? r->lie_length : r->lie_length == -2 ? -1 : (int64_t)(r->len - start);
    }
    if (head(h, bud)) return -1;
    if (h->status < 200 || h->status >= 300) return 0;
    size_t end = r->len;
    if (r->cut && start + r->cut < end) end = start + r->cut;
    for (size_t p = start; p < end;) {
        size_t k = end - p < 1000 ? end - p : 1000;
        if (body(r->body + p, k, bud)) return -1;
        p += k;
    }
    return r->cut ? -1 : 0;
}

static unsigned char payload[100000];
static char payload_sha[65];

static LbEntry mkentry(const char *file) {
    LbEntry e;
    memset(&e, 0, sizeof e);
    snprintf(e.id, sizeof e.id, "system-vanilla");
    snprintf(e.slot, sizeof e.slot, "system-vanilla");
    snprintf(e.arch, sizeof e.arch, "any");
    snprintf(e.file, sizeof e.file, "%s", file);
    e.size = sizeof payload;
    snprintf(e.sha256, sizeof e.sha256, "%s", payload_sha);
    snprintf(e.url[0], 512, "https://a.example.org/img.zip");
    snprintf(e.url[1], 512, "https://b.example.org/img.zip");
    e.nurl = 2;
    snprintf(e.host[0], 128, "a.example.org");
    snprintf(e.host[1], 128, "b.example.org");
    snprintf(e.host[2], 128, ".dl.example.org");
    e.nhost = 3;
    return e;
}

static Route ok_route(const char *url) {
    Route r = {url, 200, NULL, payload, sizeof payload, 1, -1, -1, 0};
    return r;
}

static char tmpdir[256];
static int newdir(void) {
    static int k;
    char p[300];
    snprintf(p, sizeof p, "%s/d%d", tmpdir, k++);
    return lb_private_dir(p);
}
static int exists(int d, const char *n) { struct stat st; return !fstatat(d, n, &st, AT_SYMLINK_NOFOLLOW); }
static long fsize(int d, const char *n) { struct stat st; return fstatat(d, n, &st, AT_SYMLINK_NOFOLLOW) ? -1 : (long)st.st_size; }

/* ---------- tests ---------- */

static void test_sha256(void) {
    LbSha256 s;
    unsigned char d[32];
    char hex[65];
    lb_sha256_init(&s); lb_sha256_final(&s, d); lb_sha256_hex(d, hex);
    CHECK(!strcmp(hex, "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855"));
    lb_sha256_init(&s); lb_sha256_update(&s, "abc", 3); lb_sha256_final(&s, d); lb_sha256_hex(d, hex);
    CHECK(!strcmp(hex, "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad"));
    const char *m = "abcdbcdecdefdefgefghfghighijhijkijkljklmklmnlmnomnopnopq";
    lb_sha256_init(&s);
    for (const char *p = m; *p; p++) lb_sha256_update(&s, p, 1);               /* byte by byte */
    lb_sha256_final(&s, d); lb_sha256_hex(d, hex);
    CHECK(!strcmp(hex, "248d6a61d20638b8e5c026930c3e6039a33ce45964ff2167f6ecedd419db06c1"));
    CHECK(lb_sha256_hex_ok(hex));
    CHECK(!lb_sha256_hex_ok("ABCD"));
    hex[3] = 'G';
    CHECK(!lb_sha256_hex_ok(hex));
}

static void test_state_machine(void) {
    LbAndroid a;
    lb_android_init(&a);
    CHECK(a.state == LB_A_OFF);
    CHECK(lb_android_next(&a, LB_EV_STEP_OK) == -1 && a.state == LB_A_OFF);
    CHECK(lb_android_next(&a, LB_EV_STOPPED) == -1);
    CHECK(!lb_android_next(&a, LB_EV_ENABLE) && a.state == LB_A_ENABLING && a.step == LB_STEP_PKG);
    CHECK(!lb_android_next(&a, LB_EV_STEP_OK) && a.step == LB_STEP_BINDER);
    CHECK(!lb_android_next(&a, LB_EV_STEP_OK) && a.step == LB_STEP_IMAGES);
    snprintf(a.error, sizeof a.error, "network");
    CHECK(!lb_android_next(&a, LB_EV_STEP_FAIL) && a.state == LB_A_ENABLING && a.step == LB_STEP_IMAGES && a.error[0]);
    CHECK(!lb_android_next(&a, LB_EV_ENABLE) && a.step == LB_STEP_IMAGES && !a.error[0]);      /* resume, same step */
    while (a.state == LB_A_ENABLING) CHECK(!lb_android_next(&a, LB_EV_STEP_OK));
    CHECK(a.state == LB_A_ON && a.step == LB_STEP_DONE);
    CHECK(!lb_android_next(&a, LB_EV_ENABLE) && a.state == LB_A_ON);
    CHECK(lb_android_next(&a, LB_EV_STEP_OK) == -1);
    /* Google Play on top */
    CHECK(lb_play_next(&a, LB_PE_FETCHED) == -1);
    CHECK(!lb_play_next(&a, LB_PE_CONSENT) && a.play == LB_P_CONSENTED);
    CHECK(!lb_play_next(&a, LB_PE_CONSENT) && a.play == LB_P_CONSENTED);
    CHECK(lb_play_next(&a, LB_PE_REGISTERED) == -1);
    CHECK(!lb_play_next(&a, LB_PE_FETCHED) && !lb_play_next(&a, LB_PE_INSTALLED));
    CHECK(lb_play_next(&a, LB_PE_REGISTERED) == -1);                  /* no GSF id shown yet */
    snprintf(a.gsf, sizeof a.gsf, "3987654321234567890");
    CHECK(!lb_play_next(&a, LB_PE_GSF) && a.play == LB_P_REGISTERING);
    CHECK(!lb_play_next(&a, LB_PE_GSF));
    CHECK(!lb_play_next(&a, LB_PE_REGISTERED) && a.play == LB_P_REGISTERED);
    a.profile = LB_T_GENERAL;
    a.translator_installed = 1;
    /* turn off: data kept */
    CHECK(!lb_android_next(&a, LB_EV_DISABLE) && a.state == LB_A_DISABLING);
    CHECK(lb_android_next(&a, LB_EV_ENABLE) == -1 && a.state == LB_A_DISABLING);
    CHECK(!lb_android_next(&a, LB_EV_STEP_FAIL) && a.state == LB_A_DISABLING);
    CHECK(!lb_android_next(&a, LB_EV_STOPPED) && a.state == LB_A_OFF && a.play == LB_P_REGISTERED);
    CHECK(lb_play_next(&a, LB_PE_CONSENT) == -1);                     /* Play needs Android on */
    /* remove completely: everything but the backend and the profile preference goes */
    snprintf(a.backend, sizeof a.backend, "waydroid");
    CHECK(!lb_android_next(&a, LB_EV_REMOVE) && a.state == LB_A_REMOVING);
    CHECK(lb_android_next(&a, LB_EV_DISABLE) == -1);
    CHECK(lb_android_next(&a, LB_EV_ENABLE) == -1);
    CHECK(!lb_android_next(&a, LB_EV_REMOVED));
    CHECK(a.state == LB_A_OFF && a.play == LB_P_NONE && !a.gsf[0] && !a.translator_installed);
    CHECK(a.profile == LB_T_GENERAL && !strcmp(a.backend, "waydroid"));
    CHECK(lb_play_next(&a, LB_PE_REMOVE) == -1);
    /* cancel while enabling */
    CHECK(!lb_android_next(&a, LB_EV_ENABLE) && !lb_android_next(&a, LB_EV_DISABLE) && a.state == LB_A_DISABLING);
    LbProfile p;
    CHECK(!lb_profile_parse("games", &p) && p == LB_T_GAMES);
    CHECK(lb_profile_parse("houdini", &p) == -1);
}

static void test_state_file(void) {
    LbAndroid a, b;
    lb_android_init(&a);
    a.state = LB_A_ON; a.step = LB_STEP_DONE; a.profile = LB_T_GAMES; a.translator_installed = 1;
    a.play = LB_P_REGISTERING; snprintf(a.gsf, sizeof a.gsf, "123456789"); snprintf(a.error, sizeof a.error, "last try failed");
    char buf[2048];
    CHECK(!lb_android_format(&a, buf, sizeof buf));
    CHECK(!lb_android_parse(buf, &b));
    CHECK(b.state == LB_A_ON && b.profile == LB_T_GAMES && b.play == LB_P_REGISTERING && !strcmp(b.gsf, "123456789") && !strcmp(b.error, "last try failed"));
    CHECK(lb_android_parse("state flying\n", &b) == -1);
    CHECK(lb_android_parse("state off\ncolour red\n", &b) == -1);
    CHECK(lb_android_parse("state on\nstep images\n", &b) == -1);                 /* on before the last step */
    CHECK(lb_android_parse("state off\nbackend ../../bin/sh\n", &b) == -1);
    CHECK(lb_android_parse("state on\nstep done\nplay registering\ngsf 12a4\n", &b) == -1);
    CHECK(lb_android_parse("state on\nstep done\nplay registering\ngsf -\n", &b) == -1);
    CHECK(lb_android_parse("state off\nerror a\033[2Jb\n", &b) == -1);
    CHECK(lb_android_parse("", &b) == 0 && b.state == LB_A_OFF);
}

static void test_fetch(void) {
    Fake f;
    LbTransport t = {fake_get, &f};
    LbEntry e = mkentry("img.zip");
    int d, which;

    /* 1. good download */
    d = newdir();
    memset(&f, 0, sizeof f);
    f.r[f.n++] = ok_route("https://a.example.org/img.zip");
    CHECK(lb_fetch(&t, &e, d, NULL, NULL, &which) == LB_F_OK && which == 0);
    CHECK(fsize(d, "img.zip") == (long)sizeof payload && !exists(d, "img.zip.part"));
    LbFetchErr err;
    int fd = lb_open_verified(&e, d, &err);
    CHECK(fd >= 0 && err == LB_F_OK);
    if (fd >= 0) close(fd);
    f.calls = 0;
    CHECK(lb_fetch(&t, &e, d, NULL, NULL, &which) == LB_F_OK && f.calls == 0);      /* already verified: no request */
    close(d);

    /* 2. bad hash: deleted, never promoted; tried on both mirrors */
    d = newdir();
    memset(&f, 0, sizeof f);
    static unsigned char evil[sizeof payload];
    memcpy(evil, payload, sizeof evil);
    evil[5000] ^= 1;
    Route r = ok_route("https://a.example.org/img.zip"); r.body = evil; f.r[f.n++] = r;
    r.url = "https://b.example.org/img.zip"; f.r[f.n++] = r;
    CHECK(lb_fetch(&t, &e, d, NULL, NULL, &which) == LB_F_BAD_HASH && which == 1);
    CHECK(!exists(d, "img.zip") && !exists(d, "img.zip.part"));
    close(d);

    /* 3. mirror fallback: first mirror 404, second good */
    d = newdir();
    memset(&f, 0, sizeof f);
    Route nf = {"https://a.example.org/img.zip", 404, NULL, NULL, 0, 0, -1, -1, 0};
    f.r[f.n++] = nf;
    f.r[f.n++] = ok_route("https://b.example.org/img.zip");
    CHECK(lb_fetch(&t, &e, d, NULL, NULL, &which) == LB_F_OK && which == 1);
    close(d);

    /* 4. truncated (connection drops), then resumed with a Range request */
    d = newdir();
    memset(&f, 0, sizeof f);
    r = ok_route("https://a.example.org/img.zip"); r.cut = 30000; f.r[f.n++] = r;
    e.nurl = 1;
    CHECK(lb_fetch(&t, &e, d, NULL, NULL, &which) == LB_F_TRUNCATED);
    CHECK(fsize(d, "img.zip.part") == 30000 && !exists(d, "img.zip"));
    f.r[0].cut = 0;
    CHECK(lb_fetch(&t, &e, d, NULL, NULL, &which) == LB_F_OK && f.last_from == 30000);
    CHECK(fsize(d, "img.zip") == (long)sizeof payload);
    close(d);

    /* 5. a short body without an error (server sent fewer bytes than it said) */
    d = newdir();
    memset(&f, 0, sizeof f);
    r = ok_route("https://a.example.org/img.zip"); r.len = 1000; r.lie_length = sizeof payload; f.r[f.n++] = r;
    CHECK(lb_fetch(&t, &e, d, NULL, NULL, &which) == LB_F_TRUNCATED);
    close(d);

    /* 6. wrong size announced: refused before any byte is written */
    d = newdir();
    memset(&f, 0, sizeof f);
    r = ok_route("https://a.example.org/img.zip"); r.lie_length = 5; f.r[f.n++] = r;
    CHECK(lb_fetch(&t, &e, d, NULL, NULL, &which) == LB_F_WRONG_SIZE && fsize(d, "img.zip.part") == 0);
    close(d);

    /* 7. a different file of another size (no Content-Length): more than the pin is never written */
    d = newdir();
    memset(&f, 0, sizeof f);
    static unsigned char big[sizeof payload + 5000];
    r = ok_route("https://a.example.org/img.zip"); r.body = big; r.len = sizeof big; r.lie_length = -2; f.r[f.n++] = r;
    CHECK(lb_fetch(&t, &e, d, NULL, NULL, &which) == LB_F_TOO_BIG);
    CHECK(fsize(d, "img.zip.part") <= (long)sizeof payload && !exists(d, "img.zip"));
    f.r[0].lie_length = -1;                                      /* announced honestly: refused up front */
    CHECK(lb_fetch(&t, &e, d, NULL, NULL, &which) == LB_F_WRONG_SIZE);
    close(d);

    /* 8. 206 with another total, on resume */
    d = newdir();
    memset(&f, 0, sizeof f);
    r = ok_route("https://a.example.org/img.zip"); r.cut = 100; f.r[f.n++] = r;
    CHECK(lb_fetch(&t, &e, d, NULL, NULL, &which) == LB_F_TRUNCATED);
    f.r[0].cut = 0; f.r[0].lie_total = 99999999;
    CHECK(lb_fetch(&t, &e, d, NULL, NULL, &which) == LB_F_WRONG_SIZE);
    close(d);

    /* 9. resume against a server that ignores Range: starts over and still verifies */
    d = newdir();
    memset(&f, 0, sizeof f);
    r = ok_route("https://a.example.org/img.zip"); r.cut = 4000; r.ranges = 0; f.r[f.n++] = r;
    CHECK(lb_fetch(&t, &e, d, NULL, NULL, &which) == LB_F_TRUNCATED);
    f.r[0].cut = 0;
    CHECK(lb_fetch(&t, &e, d, NULL, NULL, &which) == LB_F_OK);
    close(d);

    /* 10. a .part longer than the pin (stale junk) is discarded */
    d = newdir();
    int pf = openat(d, "img.zip.part", O_WRONLY | O_CREAT, 0600);
    CHECK(pf >= 0 && !ftruncate(pf, sizeof payload + 10));
    close(pf);
    memset(&f, 0, sizeof f);
    f.r[f.n++] = ok_route("https://a.example.org/img.zip");
    CHECK(lb_fetch(&t, &e, d, NULL, NULL, &which) == LB_F_OK && f.last_from == 0);
    close(d);

    /* 11. redirects */
    e.nurl = 1;
    const char *bad_targets[] = {
        "https://evil.example.com/img.zip",            /* another host */
        "https://evildl.example.org/img.zip",          /* looks like the suffix, isn't a subdomain */
        "https://dl.example.org.evil.com/img.zip",     /* suffix at the wrong end */
        "http://x.dl.example.org/img.zip",             /* downgrade to http */
        "https://a.example.org@evil.com/img.zip",      /* userinfo trick */
        "ftp://a.example.org/img.zip",
        "/relative/img.zip",                            /* relative: refused rather than guessed */
        "",
    };
    for (size_t i = 0; i < sizeof bad_targets / sizeof *bad_targets; i++) {
        d = newdir();
        memset(&f, 0, sizeof f);
        Route rd = {"https://a.example.org/img.zip", 302, bad_targets[i], NULL, 0, 0, -1, -1, 0};
        f.r[f.n++] = rd;
        f.r[f.n++] = ok_route(bad_targets[i]);
        LbFetchErr got = lb_fetch(&t, &e, d, NULL, NULL, &which);
        CHECK(got == LB_F_REDIRECT_HOST);
        if (got != LB_F_REDIRECT_HOST) fprintf(stderr, "  redirect target %s → %s\n", bad_targets[i], lb_fetch_err_text(got));
        CHECK(f.calls == 1 && !exists(d, "img.zip"));
        close(d);
    }
    d = newdir();
    memset(&f, 0, sizeof f);
    Route rd = {"https://a.example.org/img.zip", 302, "https://mirror1.dl.example.org/img.zip?x=1", NULL, 0, 0, -1, -1, 0};
    f.r[f.n++] = rd;
    f.r[f.n++] = ok_route("https://mirror1.dl.example.org/img.zip?x=1");
    CHECK(lb_fetch(&t, &e, d, NULL, NULL, &which) == LB_F_OK && f.calls == 2);
    close(d);
    d = newdir();
    memset(&f, 0, sizeof f);
    Route loop = {"https://a.example.org/img.zip", 301, "https://a.example.org/img.zip", NULL, 0, 0, -1, -1, 0};
    f.r[f.n++] = loop;
    CHECK(lb_fetch(&t, &e, d, NULL, NULL, &which) == LB_F_TOO_MANY_REDIRECTS && f.calls == LB_MAX_REDIRECTS + 1);
    close(d);

    /* 12. refused before any request */
    d = newdir();
    memset(&f, 0, sizeof f);
    LbEntry u = e;
    u.sha256[0] = 0;
    CHECK(lb_fetch(&t, &u, d, NULL, NULL, &which) == LB_F_NOT_PINNED && f.calls == 0);
    u = e; u.size = 0;
    CHECK(lb_fetch(&t, &u, d, NULL, NULL, &which) == LB_F_NOT_PINNED && f.calls == 0);
    u = e; snprintf(u.url[0], 512, "http://a.example.org/img.zip");
    CHECK(lb_fetch(&t, &u, d, NULL, NULL, &which) == LB_F_BAD_URL && f.calls == 0);
    u = e; snprintf(u.url[0], 512, "https://not-listed.example.net/img.zip");
    CHECK(lb_fetch(&t, &u, d, NULL, NULL, &which) == LB_F_BAD_URL && f.calls == 0);
    u = e; snprintf(u.file, sizeof u.file, "../../.bashrc");
    CHECK(lb_fetch(&t, &u, d, NULL, NULL, &which) == LB_F_BAD_NAME && f.calls == 0);
    u = e; u.nurl = 0;
    CHECK(lb_fetch(&t, &u, d, NULL, NULL, &which) == LB_F_NOT_PINNED);
    close(d);

    /* 13. network down */
    d = newdir();
    memset(&f, 0, sizeof f);
    CHECK(lb_fetch(&t, &e, d, NULL, NULL, &which) == LB_F_NET);
    close(d);
    e.nurl = 2;
}

static void test_paths(void) {
    CHECK(lb_file_name_ok("lineage-20.0-20260927-VANILLA-waydroid_x86_64-system.zip"));
    const char *bad[] = {"", ".", "..", "../x", "a/b", ".hidden", "-rf", "a b", "a\nb", "a\\b", "é.zip", NULL};
    for (int i = 0; bad[i]; i++) CHECK(!lb_file_name_ok(bad[i]));
    char longn[200];
    memset(longn, 'a', sizeof longn - 1);
    longn[sizeof longn - 1] = 0;
    CHECK(!lb_file_name_ok(longn));

    char h[256];
    CHECK(!lb_url_host("https://sitsa.dl.sourceforge.net/project/x.zip?viasf=1", h, sizeof h) && !strcmp(h, "sitsa.dl.sourceforge.net"));
    CHECK(!lb_url_host("https://example.org:8443/x", h, sizeof h) && !strcmp(h, "example.org"));
    CHECK(lb_url_host("https://example.org:84a/x", h, sizeof h) == -1);
    CHECK(lb_url_host("https://example.org:/x", h, sizeof h) == -1);
    CHECK(lb_url_host("https://user@example.org/x", h, sizeof h) == -1);
    CHECK(lb_url_host("https://example.org?x", h, sizeof h) == -1);
    CHECK(lb_url_host("https://exa mple.org/x", h, sizeof h) == -1);
    CHECK(lb_url_host("https://example.org/a b", h, sizeof h) == -1);
    CHECK(lb_url_host("https:///x", h, sizeof h) == -1);
    CHECK(lb_url_host("http://example.org/x", h, sizeof h) == -1);
    CHECK(!lb_url_host("http://127.0.0.1:8080/x", h, sizeof h));     /* test build only */
    CHECK(lb_url_host("http://127.0.0.1.evil.com/x", h, sizeof h) == -1);

    LbEntry e = mkentry("img.zip");
    CHECK(lb_host_allowed(&e, "a.example.org") && lb_host_allowed(&e, "A.Example.Org"));
    CHECK(lb_host_allowed(&e, "x.dl.example.org"));
    CHECK(!lb_host_allowed(&e, "dl.example.org"));                   /* ".suffix" means a proper subdomain */
    CHECK(!lb_host_allowed(&e, "xdl.example.org"));
    CHECK(!lb_host_allowed(&e, "a.example.org.evil.com"));
    CHECK(!lb_host_allowed(&e, ""));

    Fake f;
    LbTransport t = {fake_get, &f};
    int which;
    char victim[300];
    snprintf(victim, sizeof victim, "%s/victim", tmpdir);
    int v = open(victim, O_WRONLY | O_CREAT | O_TRUNC, 0600);
    CHECK(v >= 0 && write(v, "keep", 4) == 4);
    close(v);

    /* a symlink planted as the .part: refused, the target untouched */
    int d = newdir();
    CHECK(!symlinkat(victim, d, "img.zip.part"));
    memset(&f, 0, sizeof f);
    f.r[f.n++] = ok_route("https://a.example.org/img.zip");
    CHECK(lb_fetch(&t, &e, d, NULL, NULL, &which) == LB_F_UNSAFE_PATH && f.calls == 0);
    struct stat st;
    CHECK(!stat(victim, &st) && st.st_size == 4);
    close(d);

    /* a symlink planted as the final file */
    d = newdir();
    CHECK(!symlinkat(victim, d, "img.zip"));
    LbFetchErr err;
    CHECK(lb_open_verified(&e, d, &err) == -1 && err == LB_F_UNSAFE_PATH);
    CHECK(lb_fetch(&t, &e, d, NULL, NULL, &which) == LB_F_UNSAFE_PATH);
    close(d);

    /* a hard link to another file as the .part */
    d = newdir();
    char dp[300];
    snprintf(dp, sizeof dp, "%s/d%s", tmpdir, "hl");
    close(d);
    d = lb_private_dir(dp);
    CHECK(d >= 0);
    if (!linkat(AT_FDCWD, victim, d, "img.zip.part", 0)) {
        CHECK(lb_fetch(&t, &e, d, NULL, NULL, &which) == LB_F_UNSAFE_PATH);
        CHECK(!stat(victim, &st) && st.st_size == 4);
    }
    close(d);

    /* the folder itself: a symlink, or open to others */
    char real[300], link[300], open_[300];
    snprintf(real, sizeof real, "%s/real", tmpdir);
    snprintf(link, sizeof link, "%s/link", tmpdir);
    snprintf(open_, sizeof open_, "%s/open", tmpdir);
    CHECK(!mkdir(real, 0700) && !symlink(real, link));
    CHECK(lb_private_dir(link) == -1);
    CHECK(!mkdir(open_, 0700) && !chmod(open_, 0755));
    CHECK(lb_private_dir(open_) == -1);
    int ok = lb_private_dir(real);
    CHECK(ok >= 0);
    if (ok >= 0) close(ok);
}

static void test_gsf_and_backends(void) {
    CHECK(lb_gsf_id_ok("3987654321234567890"));
    CHECK(!lb_gsf_id_ok(""));
    CHECK(!lb_gsf_id_ok("123456789012345678901"));
    CHECK(!lb_gsf_id_ok("android_id|123"));
    CHECK(!lb_gsf_id_ok("12 34"));
    CHECK(!lb_gsf_id_ok("123\n"));
    CHECK(lb_backend("lord-droid") && lb_backend("waydroid") && !lb_backend("lxc") && lb_backend(NULL));
    CHECK(lb_open_url("https://evil.example.com/") == -1);
    CHECK(lb_open_url("https://www.google.com/android/uncertified?x") == -1);
    setenv("LORDOS_BRIDGE_NO_BROWSER", "1", 1);
    CHECK(lb_open_url("https://www.google.com/android/uncertified") == 0);
}

static void test_builtin_catalog(void) {
    int n;
    const LbEntry *e = lb_catalog_all(&n);
    CHECK(n >= 5);
    for (int i = 0; i < n; i++) {
        CHECK(lb_file_name_ok(e[i].file));
        if (e[i].sha256[0]) CHECK(lb_sha256_hex_ok(e[i].sha256) && e[i].size && e[i].nurl);
        for (int k = 0; k < e[i].nurl; k++) {
            char h[256];
            CHECK(!lb_url_host(e[i].url[k], h, sizeof h) && lb_host_allowed(&e[i], h) && !strncmp(e[i].url[k], "https://", 8));
        }
    }
    /* the translators are not offered until a pin exists */
    const LbEntry *g = lb_catalog_find("translator-general", "x86_64"), *h = lb_catalog_find("translator-games", "x86_64");
    CHECK(g && !g->sha256[0] && h && !h->sha256[0]);
    CHECK(lb_catalog_find("system-vanilla", "arm64") == NULL);
    CHECK(lb_catalog_find("system-gapps", "x86_64") != NULL);
}

int main(void) {
    snprintf(tmpdir, sizeof tmpdir, "/tmp/lb-android-test-XXXXXX");
    if (!mkdtemp(tmpdir)) return 1;
    for (size_t i = 0; i < sizeof payload; i++) payload[i] = (unsigned char)(i * 2654435761u >> 13);
    LbSha256 s;
    unsigned char d[32];
    lb_sha256_init(&s); lb_sha256_update(&s, payload, sizeof payload); lb_sha256_final(&s, d); lb_sha256_hex(d, payload_sha);

    test_sha256();
    test_state_machine();
    test_state_file();
    test_fetch();
    test_paths();
    test_gsf_and_backends();
    test_builtin_catalog();

    char cmd[300];
    snprintf(cmd, sizeof cmd, "rm -rf '%s'", tmpdir);
    if (system(cmd)) { /* best effort */ }
    printf("android-test: %d checks, %d failed\n", checks, fails);
    return fails ? 1 : 0;
}
