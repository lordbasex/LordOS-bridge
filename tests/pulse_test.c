/* pulse_test.c — the PulseAudio filter between Android and the person's pipewire-pulse (android/launcher/pulse.h):
 * handshake, identity, allowlist, microphone gate, record-source rewrite, shared memory refused, malformed input,
 * and a mutation pass over valid packets (run under ASan/UBSan by `make test`). */
#include "../android/launcher/pulse.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int fails;
#define CHECK(x) do { if (!(x)) { fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #x); fails++; } } while (0)

static uint32_t be32(const uint8_t *p) { return (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | p[3]; }
static void w32(PfBuf *b, uint32_t v) { uint8_t t[4] = { (uint8_t)(v >> 24), (uint8_t)(v >> 16), (uint8_t)(v >> 8), (uint8_t)v }; pf_put(b, t, 4); }
static void tu32(PfBuf *b, uint32_t v) { pf_put(b, "L", 1); w32(b, v); }
static void tstr(PfBuf *b, const char *s) { if (!s) { pf_put(b, "N", 1); return; } pf_put(b, "t", 1); pf_put(b, s, strlen(s) + 1); }
static void tbool(PfBuf *b, int v) { pf_put(b, v ? "1" : "0", 1); }
static void tprop(PfBuf *b, const char *const *kv) {
    pf_put(b, "P", 1);
    for (; kv && kv[0]; kv += 2) {
        tstr(b, kv[0]);
        size_t l = strlen(kv[1]) + 1;
        tu32(b, (uint32_t)l);
        pf_put(b, "x", 1); w32(b, (uint32_t)l); pf_put(b, kv[1], l);
    }
    pf_put(b, "N", 1);
}
static void tss(PfBuf *b) { uint8_t ss[7] = { 'a', 3, 2, 0, 0, 0xBB, 0x80 }; pf_put(b, ss, 7); }
static void tmap(PfBuf *b) { uint8_t m[4] = { 'm', 2, 1, 2 }; pf_put(b, m, 4); }
/* a whole packet around payload pl on channel ch */
static PfBuf pkt(const PfBuf *pl, uint32_t ch, uint32_t flags) {
    PfBuf b = { 0 };
    w32(&b, (uint32_t)pl->n); w32(&b, ch); w32(&b, 0); w32(&b, 0); w32(&b, flags);
    pf_put(&b, pl->p, pl->n);
    return b;
}
static PfBuf cmd(uint32_t c, uint32_t tag) { PfBuf b = { 0 }; tu32(&b, c); tu32(&b, tag); return b; }

static int send_client(PfConn *st, PfBuf *pl, int mic, PfBuf *srv, PfBuf *cli) {
    PfBuf p = pkt(pl, PF_CONTROL, 0);
    int r = pf_client_packet(st, p.p, p.n, mic, srv, cli);
    pf_free(&p); pf_free(pl);
    return r;
}
static int has(const PfBuf *b, const char *s) { size_t l = strlen(s); for (size_t i = 0; i + l <= b->n; i++) if (!memcmp(b->p + i, s, l)) return 1; return 0; }

static void auth(PfConn *st, PfBuf *srv, PfBuf *cli) {
    PfBuf a = cmd(PA_C_AUTH, 1);
    tu32(&a, 35u | PA_PROTO_SHM | PA_PROTO_MEMFD);
    uint8_t cookie[256] = { 0 };
    pf_put(&a, "x", 1); w32(&a, 256); pf_put(&a, cookie, 256);
    CHECK(send_client(st, &a, PF_MIC_OFF, srv, cli) == 0);
}

/* a CREATE_RECORD_STREAM as libpulse sends it at protocol 35 */
static PfBuf record_cmd(uint32_t tag, uint32_t source, const char *source_name, uint32_t direct) {
    PfBuf b = cmd(PA_C_CREATE_RECORD_STREAM, tag);
    tss(&b); tmap(&b); tu32(&b, source); tstr(&b, source_name);
    tu32(&b, 0xFFFFFFFFu); tbool(&b, 0); tu32(&b, 0xFFFFFFFFu);
    for (int i = 0; i < 7; i++) tbool(&b, 0);
    tbool(&b, 0); tbool(&b, 1);
    const char *kv[] = { "media.name", "rec", "application.name", "Firefox", NULL };
    tprop(&b, kv);
    tu32(&b, direct);
    tbool(&b, 0); tbool(&b, 0); tbool(&b, 0);
    return b;
}
static PfBuf playback_cmd(uint32_t tag) {
    PfBuf b = cmd(PA_C_CREATE_PLAYBACK_STREAM, tag);
    tss(&b); tmap(&b); tu32(&b, 0xFFFFFFFFu); tstr(&b, NULL);
    for (int i = 0; i < 4; i++) tu32(&b, 0xFFFFFFFFu);
    tu32(&b, 0);
    uint8_t v[10] = { 'v', 2, 0, 1, 0, 0, 0, 1, 0, 0 }; pf_put(&b, v, 10);
    for (int i = 0; i < 9; i++) tbool(&b, 0);
    const char *kv[] = { "media.name", "AudioTrack", "application.name", "Firefox", "window.x11.display", ":0",
                         "application.process.id", "1", NULL };
    tprop(&b, kv);
    tbool(&b, 0); tbool(&b, 0);
    return b;
}

int main(void) {
    PfConn st = { .proxy_pid = 4242 };
    PfBuf srv = { 0 }, cli = { 0 };

    /* nothing before AUTH */
    PfBuf x = cmd(PA_C_GET_SERVER_INFO, 1);
    CHECK(send_client(&st, &x, PF_MIC_OFF, &srv, &cli) < 0);
    /* AUTH: shared memory and memfd switched off, version kept */
    auth(&st, &srv, &cli);
    CHECK(srv.n == PF_HDR + 5 + 5 + 5 + 5 + 256 && be32(srv.p + PF_HDR + 11) == 35u);
    CHECK(st.version == 35 && st.auth_pending);
    /* the server's AUTH reply loses the flags too */
    PfBuf r = cmd(PA_C_REPLY, 1); tu32(&r, 35u | PA_PROTO_SHM | PA_PROTO_MEMFD);
    PfBuf rp = pkt(&r, PF_CONTROL, 0);
    PfBuf toc = { 0 };
    CHECK(pf_server_packet(&st, rp.p, rp.n, &toc) == 0 && be32(toc.p + PF_HDR + 11) == 35u && !st.auth_pending);
    pf_free(&r); pf_free(&rp); pf_free(&toc);
    srv.n = 0;

    /* SET_CLIENT_NAME: replaced by "Android", the proxy's pid */
    x = cmd(PA_C_SET_CLIENT_NAME, 2);
    const char *kv[] = { "application.name", "Totally Firefox", "application.process.id", "1", NULL };
    tprop(&x, kv);
    CHECK(send_client(&st, &x, PF_MIC_OFF, &srv, &cli) == 0);
    CHECK(has(&srv, "Android") && has(&srv, "org.lordos.android") && has(&srv, "4242") && !has(&srv, "Firefox"));
    srv.n = 0;

    /* commands outside the allowlist: answered PA_ERR_ACCESS by the proxy, never forwarded */
    static const uint32_t denied[] = { 51 /* LOAD_MODULE */, 52, 36 /* SET_SINK_VOLUME */, 37, 44, 48, 49, 50, 67, 68,
                                       35 /* SUBSCRIBE */, 28, 30, 32, 15, 18, 7 /* EXIT */, 81, 82, PA_C_AUTH,
                                       PA_C_REGISTER_MEMFD_SHMID, 104, 9999 };
    for (size_t i = 0; i < sizeof denied / sizeof denied[0]; i++) {
        x = cmd(denied[i], 100 + (uint32_t)i);
        tu32(&x, 0);
        cli.n = 0;
        CHECK(send_client(&st, &x, PF_MIC_ON, &srv, &cli) == 0);
        CHECK(srv.n == 0);
        CHECK(cli.n == PF_HDR + 15 && be32(cli.p + PF_HDR + 1) == PA_C_ERROR && be32(cli.p + PF_HDR + 6) == 100 + i &&
              be32(cli.p + PF_HDR + 11) == PA_E_ACCESS);
    }
    unsigned denied_n = st.denied;
    CHECK(denied_n == sizeof denied / sizeof denied[0]);

    /* playback: forwarded; the stream's identity keys dropped */
    x = playback_cmd(200);
    cli.n = 0;
    CHECK(send_client(&st, &x, PF_MIC_OFF, &srv, &cli) == 0 && cli.n == 0);
    CHECK(has(&srv, "AudioTrack") && !has(&srv, "Firefox") && !has(&srv, "window.x11") && !has(&srv, "application."));
    srv.n = 0;
    /* audio data for a stream: forwarded as is; with shared-memory flags: the connection ends */
    PfBuf d = { 0 };
    pf_put(&d, "\x01\x02\x03\x04", 4);
    PfBuf dp = pkt(&d, 0, 0);
    CHECK(pf_client_packet(&st, dp.p, dp.n, PF_MIC_OFF, &srv, &cli) == 0 && srv.n == dp.n);
    pf_free(&dp);
    dp = pkt(&d, 0, 0x80000000u);
    CHECK(pf_client_packet(&st, dp.p, dp.n, PF_MIC_OFF, &srv, &cli) < 0);
    pf_free(&dp); pf_free(&d);
    srv.n = 0;

    /* recording: refused while the microphone is off */
    x = record_cmd(300, 7, "alsa_output.monitor", 12);
    cli.n = 0;
    CHECK(send_client(&st, &x, PF_MIC_OFF, &srv, &cli) == 0 && srv.n == 0 && be32(cli.p + PF_HDR + 1) == PA_C_ERROR);
    CHECK(!st.recorded);
    x = cmd(PA_C_LOOKUP_SOURCE, 301); tstr(&x, "alsa_output.monitor");
    cli.n = 0;
    CHECK(send_client(&st, &x, PF_MIC_OFF, &srv, &cli) == 0 && srv.n == 0 && cli.n);
    /* allowed: always the default source, never another app's stream */
    x = record_cmd(302, 7, "alsa_output.monitor", 12);
    cli.n = 0;
    CHECK(send_client(&st, &x, PF_MIC_ON, &srv, &cli) == 0 && cli.n == 0 && st.recorded);
    CHECK(!has(&srv, "monitor") && !has(&srv, "Firefox") && has(&srv, "rec"));
    {
        /* values: cmd, tag, ss, map, source u32, source name, ... */
        const uint8_t *p = srv.p + PF_HDR;
        size_t o = 0;
        long sz[25];
        int n = 0;
        while (o < srv.n - PF_HDR && n < 25) { sz[n] = pf_value_size(p + o, srv.n - PF_HDR - o); if (sz[n] <= 0) break; if (n == 4) CHECK(p[o] == 'L' && be32(p + o + 1) == 0xFFFFFFFFu); if (n == 5) CHECK(p[o] == 'N'); if (n == 19) CHECK(p[o] == 'L' && be32(p + o + 1) == 0xFFFFFFFFu); o += (size_t)sz[n++]; }
        CHECK(o == srv.n - PF_HDR && n == 23);
    }
    srv.n = 0;

    /* stream properties are an allowlist: routing keys never reach the server, on a recording or a playback */
    {
        static const char *const route[] = { "media.name", "keep-me", "media.role", "music", "target.object", "alsa_output.monitor",
            "stream.capture.sink", "true", "node.target", "77", "media.class", "Audio/Source", "pipewire.access", "unrestricted",
            "node.name", "Firefox", "media.title", "title-ok", NULL };
        for (int rec = 0; rec < 2; rec++) {
            PfBuf b = cmd(rec ? PA_C_CREATE_RECORD_STREAM : PA_C_CREATE_PLAYBACK_STREAM, 500 + (uint32_t)rec);
            tss(&b); tmap(&b); tu32(&b, 3); tstr(&b, rec ? "alsa_output.pci.monitor" : "other_sink");
            if (rec) { tu32(&b, 0xFFFFFFFFu); tbool(&b, 0); tu32(&b, 0xFFFFFFFFu); for (int i = 0; i < 9; i++) tbool(&b, 0); }
            else { for (int i = 0; i < 4; i++) tu32(&b, 0xFFFFFFFFu); tu32(&b, 0);
                   uint8_t v[10] = { 'v', 2, 0, 1, 0, 0, 0, 1, 0, 0 }; pf_put(&b, v, 10); for (int i = 0; i < 9; i++) tbool(&b, 0); }
            tprop(&b, route);
            if (rec) tu32(&b, 9);
            tbool(&b, 0);
            srv.n = 0; cli.n = 0;
            CHECK(send_client(&st, &b, PF_MIC_ON, &srv, &cli) == 0 && cli.n == 0);
            CHECK(has(&srv, "keep-me") && has(&srv, "music") && has(&srv, "title-ok"));
            CHECK(!has(&srv, "target.object") && !has(&srv, "stream.capture.sink") && !has(&srv, "node.") &&
                  !has(&srv, "media.class") && !has(&srv, "pipewire.") && !has(&srv, "monitor") && !has(&srv, "other_sink") &&
                  !has(&srv, "Firefox"));
            const uint8_t *p = srv.p + PF_HDR;   /* value 4: the device index, now "the default" */
            size_t o = 0;
            for (int i = 0; i < 4; i++) o += (size_t)pf_value_size(p + o, srv.n - PF_HDR - o);
            CHECK(p[o] == 'L' && be32(p + o + 1) == 0xFFFFFFFFu);
            o += 5;
            CHECK(p[o] == 'N');
        }
        /* a role that isn't a plain word is dropped */
        static const char *const badrole[] = { "media.name", "n", "media.role", "Music;x", NULL };
        PfBuf b = cmd(PA_C_CREATE_PLAYBACK_STREAM, 510);
        tss(&b); tmap(&b); tu32(&b, 0xFFFFFFFFu); tstr(&b, NULL);
        for (int i = 0; i < 4; i++) tu32(&b, 0xFFFFFFFFu);
        tu32(&b, 0);
        uint8_t v[10] = { 'v', 2, 0, 1, 0, 0, 0, 1, 0, 0 }; pf_put(&b, v, 10);
        for (int i = 0; i < 9; i++) tbool(&b, 0);
        tprop(&b, badrole);
        srv.n = 0;
        CHECK(send_client(&st, &b, PF_MIC_OFF, &srv, &cli) == 0 && !has(&srv, "media.role") && has(&srv, "media.name"));
        srv.n = 0;
    }

    /* malformed: truncated tagstruct, unknown tag, bad proplist, oversize frame */
    x = cmd(PA_C_GET_SERVER_INFO, 400); pf_put(&x, "L\x00", 2);
    CHECK(send_client(&st, &x, PF_MIC_OFF, &srv, &cli) < 0);
    x = cmd(PA_C_GET_SERVER_INFO, 401); pf_put(&x, "Z", 1);
    CHECK(send_client(&st, &x, PF_MIC_OFF, &srv, &cli) < 0);
    x = cmd(PA_C_SET_CLIENT_NAME, 402); pf_put(&x, "Pt\0L\0\0\0\x02x\0\0\0\x01" "aN", 16);   /* empty key */
    CHECK(send_client(&st, &x, PF_MIC_OFF, &srv, &cli) < 0);
    uint8_t big[PF_HDR] = { 0x7f, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff };
    size_t len;
    CHECK(pf_frame(big, sizeof big, &len) < 0);
    CHECK(pf_frame(big, 3, &len) == PF_HDR - 3);
    /* the server may not start shared-memory channels */
    r = cmd(PA_C_ENABLE_SRBCHANNEL, 0xFFFFFFFFu);
    rp = pkt(&r, PF_CONTROL, 0);
    CHECK(pf_server_packet(&st, rp.p, rp.n, &toc) < 0);
    pf_free(&r); pf_free(&rp); pf_free(&toc);

    /* mutation pass: flip bytes in valid packets; must never crash, and nothing outside the allowlist may reach
     * the server */
    srand(1);
    for (int it = 0; it < 200000; it++) {
        PfConn s2 = { .version = 35, .proxy_pid = 1 };
        PfBuf pl = (it % 3 == 0) ? record_cmd(5, 1, "x", 2) : (it % 3 == 1) ? playback_cmd(6) : cmd(PA_C_SET_CLIENT_NAME, 7);
        if (it % 3 == 2) { const char *k2[] = { "a", "b", NULL }; tprop(&pl, k2); }
        int flips = 1 + rand() % 4;
        for (int f = 0; f < flips && pl.n; f++) pl.p[rand() % pl.n] = (uint8_t)rand();
        if (rand() % 4 == 0 && pl.n) pl.n = (size_t)rand() % pl.n;
        PfBuf p2 = pkt(&pl, PF_CONTROL, 0);
        PfBuf s3 = { 0 }, c3 = { 0 };
        int rr = pf_client_packet(&s2, p2.p, p2.n, it & 1, &s3, &c3);
        if (rr == 0 && s3.n >= PF_HDR + 5) {
            uint32_t c = be32(s3.p + PF_HDR + 1);
            static const uint32_t ok[] = { 3, 4, 6, 9, 10, 12, 14, 20, 21, 41, 42, 43, 46, 47, 57, 58, 59, 60, 72, 73, 74, 75 };
            int fine = (c == PA_C_CREATE_RECORD_STREAM || c == PA_C_LOOKUP_SOURCE || c == PA_C_GET_SOURCE_INFO) && (it & 1);
            for (size_t k = 0; k < sizeof ok / sizeof ok[0]; k++) fine |= c == ok[k];
            CHECK(fine);
        }
        pf_free(&pl); pf_free(&p2); pf_free(&s3); pf_free(&c3);
    }
    pf_free(&srv); pf_free(&cli);
    if (fails) return 1;
    printf("pulse filter: ok (%u refusals checked, 200000 mutations)\n", denied_n);
    return 0;
}
