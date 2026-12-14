/* pulsefilter.c — the PulseAudio packet filter between Android and the person's pipewire-pulse (see pulse.h).
 * Pure logic: no I/O. Everything from the client is untrusted; every read is bounds-checked. */
#include "pulse.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

int pf_put(PfBuf *b, const void *p, size_t n) {
    if (n > PF_BUF_MAX || b->n > PF_BUF_MAX - n) return -1;
    if (b->n + n > b->cap) {
        size_t cap = b->cap ? b->cap : 4096;
        while (cap < b->n + n) cap *= 2;
        uint8_t *q = realloc(b->p, cap);
        if (!q) return -1;
        b->p = q;
        b->cap = cap;
    }
    if (n) memcpy(b->p + b->n, p, n);
    b->n += n;
    return 0;
}
void pf_free(PfBuf *b) { free(b->p); b->p = NULL; b->n = b->cap = 0; }

static uint32_t be32(const uint8_t *p) { return (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | p[3]; }
static void put_be32(uint8_t *p, uint32_t v) { p[0] = (uint8_t)(v >> 24); p[1] = (uint8_t)(v >> 16); p[2] = (uint8_t)(v >> 8); p[3] = (uint8_t)v; }

int pf_frame(const uint8_t *buf, size_t have, size_t *len) {
    if (have < PF_HDR) return (int)(PF_HDR - have);
    uint32_t l = be32(buf);
    if (l > PF_MAX_FRAME) return -1;
    if (have < PF_HDR + l) return (int)(PF_HDR + l - have);
    *len = PF_HDR + l;
    return 0;
}

/* ---- tagstruct values ---- */

static long proplist_size(const uint8_t *p, size_t n);

long pf_value_size(const uint8_t *p, size_t n) {
    if (n < 1) return -1;
    switch (p[0]) {
    case 't': { const uint8_t *z = memchr(p + 1, 0, n - 1); return z ? (long)(z - p) + 1 : -1; }
    case 'N': case '0': case '1': return 1;
    case 'L': case 'V': return n >= 5 ? 5 : -1;
    case 'B': return n >= 2 ? 2 : -1;
    case 'R': case 'r': case 'T': case 'U': return n >= 9 ? 9 : -1;
    case 'a': return n >= 7 ? 7 : -1;
    case 'x': { if (n < 5) return -1; uint32_t l = be32(p + 1); return l <= n - 5 ? (long)(5 + l) : -1; }
    case 'm': return n >= 2 && (size_t)p[1] + 2 <= n ? (long)p[1] + 2 : -1;
    case 'v': return n >= 2 && (size_t)p[1] * 4 + 2 <= n ? (long)p[1] * 4 + 2 : -1;
    case 'P': { long s = proplist_size(p + 1, n - 1); return s < 0 ? -1 : s + 1; }
    case 'f': {
        if (n < 3 || p[1] != 'B') return -1;
        if (n < 4 || p[3] != 'P') return -1;
        long s = proplist_size(p + 4, n - 4);
        return s < 0 ? -1 : s + 4;
    }
    default: return -1;
    }
}

/* key ('t'), length ('L'), value ('x' of that length) ... then 'N' */
static long proplist_size(const uint8_t *p, size_t n) {
    size_t o = 0;
    for (int i = 0; i < 4096; i++) {
        if (o >= n) return -1;
        if (p[o] == 'N') return (long)o + 1;
        if (p[o] != 't') return -1;
        long k = pf_value_size(p + o, n - o);
        if (k < 3) return -1;                       /* an empty key is not allowed */
        o += (size_t)k;
        if (o + 5 > n || p[o] != 'L') return -1;
        uint32_t l = be32(p + o + 1);
        o += 5;
        long x = pf_value_size(p + o, n - o);
        if (x < 0 || p[o] != 'x' || be32(p + o + 1) != l) return -1;
        o += (size_t)x;
    }
    return -1;
}

static int put_u32(PfBuf *b, uint32_t v) { uint8_t t[5] = { 'L' }; put_be32(t + 1, v); return pf_put(b, t, 5); }
static int put_prop(PfBuf *b, const char *k, const char *v) {
    size_t kl = strlen(k) + 1, vl = strlen(v) + 1;
    uint8_t x[5] = { 'x' };
    put_be32(x + 1, (uint32_t)vl);
    return pf_put(b, "t", 1) || pf_put(b, k, kl) || put_u32(b, (uint32_t)vl) || pf_put(b, x, 5) || pf_put(b, v, vl);
}

/* A stream's properties: an allowlist. Only what names the stream for the person (media.name, media.title) and a
 * plain media.role survive; everything else is dropped: application.* and window.* (pipewire-pulse merges a stream's
 * keys over the client's, so a stream could pose as another app), and every routing or node key (target.object,
 * node.target, node.*, stream.capture.sink, media.class, pipewire.*, …), which could send a recording to a monitor or
 * another app's output, or a playback to another sink. */
static int role_ok(const uint8_t *v, uint32_t l) {
    if (l < 2 || l > 17 || v[l - 1]) return 0;
    for (uint32_t i = 0; i + 1 < l; i++) if (v[i] < 'a' || v[i] > 'z') return 0;
    return 1;
}
static int put_stream_props(PfBuf *b, const uint8_t *p, size_t n) {
    if (pf_put(b, "P", 1)) return -1;
    size_t o = 1;
    while (o < n && p[o] == 't') {
        long k = pf_value_size(p + o, n - o);
        const char *key = (const char *)p + o + 1;
        size_t start = o;
        o += (size_t)k + 5;
        long x = pf_value_size(p + o, n - o);
        const uint8_t *val = p + o + 5;
        uint32_t vl = (uint32_t)(x - 5);
        o += (size_t)x;
        int keep = !strcmp(key, "media.name") || !strcmp(key, "media.title") ||
                   (!strcmp(key, "media.role") && role_ok(val, vl));
        if (keep && pf_put(b, p + start, o - start)) return -1;
    }
    return pf_put(b, "N", 1);
}

static int packet(PfBuf *out, const PfBuf *payload) {
    uint8_t h[PF_HDR];
    put_be32(h, (uint32_t)payload->n);
    put_be32(h + 4, PF_CONTROL);
    memset(h + 8, 0, 12);
    return pf_put(out, h, PF_HDR) || pf_put(out, payload->p, payload->n);
}

static int refuse(PfConn *st, uint32_t cmd, uint32_t tag, PfBuf *to_client) {
    PfBuf b = { 0 };
    int r = put_u32(&b, PA_C_ERROR) || put_u32(&b, tag) || put_u32(&b, PA_E_ACCESS) || packet(to_client, &b);
    pf_free(&b);
    st->denied++;
    st->last_denied = cmd;
    return r ? -1 : 0;
}

/* Commands that only act on the client's own streams (their index is the connection's own channel) or read the
 * server's defaults. */
static int allowed(uint32_t cmd, int mic) {
    switch (cmd) {
    case PA_C_CREATE_PLAYBACK_STREAM: case PA_C_DELETE_PLAYBACK_STREAM: case PA_C_DELETE_RECORD_STREAM:
    case PA_C_LOOKUP_SINK: case PA_C_DRAIN_PLAYBACK_STREAM: case PA_C_GET_PLAYBACK_LATENCY:
    case PA_C_GET_SERVER_INFO: case PA_C_GET_SINK_INFO:
    case PA_C_CORK_PLAYBACK_STREAM: case PA_C_FLUSH_PLAYBACK_STREAM: case PA_C_TRIGGER_PLAYBACK_STREAM:
    case PA_C_PREBUF_PLAYBACK_STREAM: case PA_C_SET_PLAYBACK_STREAM_NAME: case PA_C_SET_RECORD_STREAM_NAME:
    case PA_C_GET_RECORD_LATENCY: case PA_C_CORK_RECORD_STREAM: case PA_C_FLUSH_RECORD_STREAM:
    case PA_C_SET_PLAYBACK_STREAM_BUFFER_ATTR: case PA_C_SET_RECORD_STREAM_BUFFER_ATTR:
    case PA_C_UPDATE_PLAYBACK_STREAM_SAMPLE_RATE: case PA_C_UPDATE_RECORD_STREAM_SAMPLE_RATE:
        return 1;
    case PA_C_CREATE_RECORD_STREAM: case PA_C_LOOKUP_SOURCE: case PA_C_GET_SOURCE_INFO:
        return mic == PF_MIC_ON;
    default:
        return 0;
    }
}

/* Re-encode a create-stream command: the values are walked one by one; the stream's proplist keeps only the allowed
 * keys; the device (values 4 and 5: the sink of a playback, the source of a recording) becomes "the default", and a
 * recording's direct_on_input (the first u32 after the proplist) "none". */
static int rewrite_create(const uint8_t *p, size_t n, int record, PfBuf *out) {
    size_t o = 0;
    int after_props = 0;
    for (int i = 0; o < n; i++) {
        long s = pf_value_size(p + o, n - o);
        if (s < 0 || i > 64) return -1;
        if (i == 4) {
            if (p[o] != 'L' || put_u32(out, 0xFFFFFFFFu)) return -1;
        } else if (i == 5) {
            if ((p[o] != 't' && p[o] != 'N') || pf_put(out, "N", 1)) return -1;
        } else if (p[o] == 'P' && !after_props) {
            if (put_stream_props(out, p + o, (size_t)s)) return -1;
            after_props = 1;
            o += (size_t)s;
            if (record) {                       /* direct_on_input */
                if (o + 5 > n || p[o] != 'L' || put_u32(out, 0xFFFFFFFFu)) return -1;
                o += 5;
                i++;
            }
            continue;
        } else if (pf_put(out, p + o, (size_t)s)) return -1;
        o += (size_t)s;
    }
    return after_props ? 0 : -1;               /* protocol ≥ 13 always has the proplist */
}

int pf_client_packet(PfConn *st, const uint8_t *pkt, size_t n, int mic, PfBuf *to_server, PfBuf *to_client) {
    if (n < PF_HDR || be32(pkt) != n - PF_HDR) return -1;
    uint32_t chan = be32(pkt + 4), flags = be32(pkt + 16);
    const uint8_t *p = pkt + PF_HDR;
    size_t pl = n - PF_HDR;
    if (chan != PF_CONTROL) {
        /* audio for one of its playback streams: plain data in the packet, never shared memory */
        if (!st->version || (flags & 0xFF000000u)) return -1;
        return pf_put(to_server, pkt, n);
    }
    if (flags || be32(pkt + 8) || be32(pkt + 12)) return -1;
    if (pl < 10 || p[0] != 'L' || p[5] != 'L') return -1;
    uint32_t cmd = be32(p + 1), tag = be32(p + 6);
    if (!st->version && !st->auth_pending) {
        /* AUTH first: L cmd, L tag, L version|flags, x cookie */
        if (cmd != PA_C_AUTH || pl < 15 || p[10] != 'L') return -1;
        uint32_t v = be32(p + 11);
        uint32_t ver = v & 0xFFFFu;
        if (ver < PF_MIN_PROTO) return -1;
        long cs = pf_value_size(p + 15, pl - 15);
        if (cs < 0 || p[15] != 'x' || (size_t)(15 + cs) != pl) return -1;
        size_t at = to_server->n;
        if (pf_put(to_server, pkt, n)) return -1;
        put_be32(to_server->p + at + PF_HDR + 11, v & ~(PA_PROTO_SHM | PA_PROTO_MEMFD));
        st->version = ver;
        st->auth_tag = tag;
        st->auth_pending = 1;
        return 0;
    }
    if (!st->version) return -1;
    /* every command must parse as a whole tagstruct */
    for (size_t o = 0; o < pl;) {
        long s = pf_value_size(p + o, pl - o);
        if (s <= 0) return -1;
        o += (size_t)s;
    }
    if (cmd == PA_C_SET_CLIENT_NAME) {
        /* whatever Android says, the client is "Android" */
        char pid[16];
        snprintf(pid, sizeof pid, "%d", (int)st->proxy_pid);
        PfBuf b = { 0 };
        int r = put_u32(&b, cmd) || put_u32(&b, tag) || pf_put(&b, "P", 1) ||
                put_prop(&b, "application.name", "Android") || put_prop(&b, "application.id", "org.lordos.android") ||
                put_prop(&b, "application.icon_name", "android") || put_prop(&b, "application.process.id", pid) ||
                put_prop(&b, "application.process.binary", "lord-droid") || pf_put(&b, "N", 1) || packet(to_server, &b);
        pf_free(&b);
        return r ? -1 : 0;
    }
    if (!allowed(cmd, mic)) return refuse(st, cmd, tag, to_client);
    if (cmd == PA_C_CREATE_PLAYBACK_STREAM || cmd == PA_C_CREATE_RECORD_STREAM) {
        PfBuf b = { 0 };
        int rec = cmd == PA_C_CREATE_RECORD_STREAM;
        int r = rewrite_create(p, pl, rec, &b) || packet(to_server, &b);
        pf_free(&b);
        if (r) return -1;
        if (rec) st->recorded = 1;
        return 0;
    }
    return pf_put(to_server, pkt, n);
}

int pf_server_packet(PfConn *st, const uint8_t *pkt, size_t n, PfBuf *to_client) {
    if (n < PF_HDR || be32(pkt) != n - PF_HDR) return -1;
    uint32_t chan = be32(pkt + 4), flags = be32(pkt + 16);
    if (chan != PF_CONTROL) {
        if (flags & 0xFF000000u) return -1;     /* shared memory was switched off in the handshake */
        return pf_put(to_client, pkt, n);
    }
    const uint8_t *p = pkt + PF_HDR;
    size_t pl = n - PF_HDR;
    if (pl >= 10 && p[0] == 'L' && p[5] == 'L') {
        uint32_t cmd = be32(p + 1), tag = be32(p + 6);
        if (cmd == PA_C_ENABLE_SRBCHANNEL || cmd == PA_C_REGISTER_MEMFD_SHMID) return -1;
        if (st->auth_pending && tag == st->auth_tag && (cmd == PA_C_REPLY || cmd == PA_C_ERROR)) {
            st->auth_pending = 0;
            if (cmd == PA_C_ERROR) st->version = 0;
            size_t at = to_client->n;
            if (pf_put(to_client, pkt, n)) return -1;
            if (cmd == PA_C_REPLY && pl >= 15 && p[10] == 'L') {
                uint32_t v = be32(p + 11);
                put_be32(to_client->p + at + PF_HDR + 11, v & ~(PA_PROTO_SHM | PA_PROTO_MEMFD));
            }
            return 0;
        }
    }
    return pf_put(to_client, pkt, n);
}
