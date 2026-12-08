/* share.c — pure logic for files between LordOS and Android apps (share.h; docs/proto/android-share-dnd.md §9). */
#include "share.h"
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

int share_pkg_ok(const char *p, size_t max) {
    if (!p) return 0;
    size_t n = strnlen(p, max + 1);
    if (n < 3 || n > max) return 0;
    int start = 1, segs = 0;
    for (size_t i = 0; i < n; i++) {
        char c = p[i];
        if (start) {
            if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z'))) return 0;
            start = 0;
            segs++;
        } else if (c == '.') {
            start = 1;
        } else if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_')) {
            return 0;
        }
    }
    return !start && segs >= 2;
}

int share_drop_id_ok(const char *s) {
    if (!s) return 0;
    for (int i = 0; i < SHARE_DROP_ID_LEN; i++)
        if (!((s[i] >= '0' && s[i] <= '9') || (s[i] >= 'a' && s[i] <= 'f'))) return 0;
    return s[SHARE_DROP_ID_LEN] == 0;
}

static int mime_first(char c) { return (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9'); }
static int mime_rest(char c) { return mime_first(c) || (c && strchr("!#$&^_.+-", c)); }

int share_mime_ok(const char *s) {
    if (!s) return 0;
    for (int part = 0; part < 2; part++) {
        if (!mime_first(*s)) return 0;
        size_t n = 1;
        while (mime_rest(s[n])) n++;
        if (n > 127) return 0;
        s += n;
        if (part == 0 && *s++ != '/') return 0;
    }
    return *s == 0;
}

/* length of the valid UTF-8 sequence at s (at most m bytes) and its code point; 0 if invalid (overlongs, surrogates,
 * past U+10FFFF) */
static size_t utf8_dec(const unsigned char *s, size_t m, unsigned *cp) {
    unsigned c = s[0];
    if (c < 0x80) { *cp = c; return 1; }
    size_t l = c >= 0xF0 ? 4 : c >= 0xE0 ? 3 : c >= 0xC2 ? 2 : 0;
    if (!l || l > m || c > 0xF4) return 0;
    unsigned v = c & (0x7F >> l);
    for (size_t i = 1; i < l; i++) {
        if ((s[i] & 0xC0) != 0x80) return 0;
        v = (v << 6) | (s[i] & 0x3F);
    }
    if ((l == 3 && v < 0x800) || (l == 4 && v < 0x10000) || v > 0x10FFFF || (v >= 0xD800 && v <= 0xDFFF)) return 0;
    *cp = v;
    return l;
}

/* control and invisible format characters a name never keeps */
static int cp_dropped(unsigned v) {
    return v < 0x20 || v == 0x7F || (v >= 0x80 && v <= 0x9F) || v == '/' || v == 0xAD || v == 0x61C || v == 0x180E ||
           (v >= 0x200B && v <= 0x200F) || (v >= 0x2028 && v <= 0x202E) || (v >= 0x2060 && v <= 0x206F) ||
           v == 0xFEFF || (v >= 0xFFF9 && v <= 0xFFFB) || v == 0xFFFE || v == 0xFFFF;
}

/* largest cut <= want that does not split a UTF-8 sequence of s */
static size_t utf8_cut(const char *s, size_t want) {
    while (want > 0 && ((unsigned char)s[want] & 0xC0) == 0x80) want--;
    return want;
}

/* offset of a short extension (".ext", at most 16 bytes, not the whole name), or len */
static size_t ext_at(const char *s, size_t len) {
    const char *d = NULL;
    for (size_t i = 1; i < len; i++) if (s[i] == '.') d = s + i;
    return d && (size_t)(s + len - d) <= 16 ? (size_t)(d - s) : len;
}

/* name = stem (cut at a boundary) + tail, at most SHARE_NAME_MAX bytes */
static size_t join_cut(const char *stem, size_t sl, const char *tail, size_t tl, char *out) {
    if (tl > SHARE_NAME_MAX) tl = 0;
    size_t room = SHARE_NAME_MAX - tl;
    if (sl > room) sl = utf8_cut(stem, room);
    memmove(out, stem, sl);
    memcpy(out + sl, tail, tl);
    out[sl + tl] = 0;
    return sl + tl;
}

size_t share_name_clean(const char *in, size_t n, char out[SHARE_NAME_MAX + 1]) {
    /* the cleaned text is built in a bounded buffer: at most 4 bytes per input byte is never exceeded since
     * nothing grows, but the input is cut first to keep the work bounded */
    char b[4 * SHARE_RAW_NAME_MAX + 8];
    size_t bl = 0;
    if (!in) n = 0;
    if (n > SHARE_RAW_NAME_MAX * 4) n = SHARE_RAW_NAME_MAX * 4;
    const unsigned char *s = (const unsigned char *)in;
    for (size_t i = 0; i < n;) {
        unsigned cp;
        size_t l = utf8_dec(s + i, n - i, &cp);
        if (!l) { i++; continue; }                     /* invalid byte: dropped */
        if (!cp_dropped(cp) && !(bl == 0 && (cp == '.' || cp == ' '))) {
            memcpy(b + bl, s + i, l);
            bl += l;
        }
        i += l;
    }
    if (bl == 0) { memcpy(out, "file", 5); return 4; }
    if (bl <= SHARE_NAME_MAX) { memcpy(out, b, bl); out[bl] = 0; return bl; }
    size_t e = ext_at(b, bl);
    return join_cut(b, e, b + e, bl - e, out);
}

int share_name_numbered(const char *clean, unsigned k, char out[SHARE_NAME_MAX + 1]) {
    if (!clean || k < 2 || k > SHARE_NUMBER_MAX) return -1;
    size_t len = strnlen(clean, SHARE_NAME_MAX);
    size_t e = ext_at(clean, len);
    char tail[40];
    int tl = 0;
    tl += snprintf(tail, sizeof tail, " (%u)", k);
    if ((size_t)tl + (len - e) >= sizeof tail) return -1;
    memcpy(tail + tl, clean + e, len - e);
    tl += (int)(len - e);
    char stem[SHARE_NAME_MAX + 1];
    memcpy(stem, clean, e);
    join_cut(stem, e, tail, (size_t)tl, out);
    return 0;
}

static const char *memmem_last(const char *h, size_t hl, const char *needle) {
    size_t nl = strlen(needle);
    const char *last = NULL;
    for (const char *p = h; hl >= nl && (p = memmem(p, hl - (size_t)(p - h), needle, nl)); p++) last = p;
    return last;
}

int share_am_result(const char *out, size_t len, int *code, char *data, size_t dn) {
    static const char key[] = "Broadcast completed: result=";
    if (!out || !data || dn == 0) return -1;
    data[0] = 0;
    const char *p = memmem_last(out, len, key);
    if (!p) return -1;
    const char *end = out + len;
    p += sizeof key - 1;
    int neg = 0;
    if (p < end && *p == '-') { neg = 1; p++; }
    if (p >= end || *p < '0' || *p > '9') return -1;
    long v = 0;
    while (p < end && *p >= '0' && *p <= '9') {
        v = v * 10 + (*p++ - '0');
        if (v > 1000000000L) return -1;
    }
    *code = (int)(neg ? -v : v);
    static const char dk[] = ", data=\"";
    if (end - p >= (long)sizeof dk - 1 && !memcmp(p, dk, sizeof dk - 1)) {
        p += sizeof dk - 1;
        const char *q = NULL;                          /* the data's closing quote: the last one in the output */
        for (const char *r = p; r < end; r++) if (*r == '"') q = r;
        if (!q) return -1;
        size_t l = (size_t)(q - p);
        if (l >= dn || memchr(p, 0, l)) return -1;
        memcpy(data, p, l);
        data[l] = 0;
    }
    return 0;
}

int share_exit_code(int found, int code, const char *data) {
    if (!found || !data || strcmp(data, SHARE_RESULT_MAGIC)) return SHARE_EXIT_FAILED;
    if (code == SHARE_EXIT_OK || code == SHARE_EXIT_ARGS || code == SHARE_EXIT_NOHANDLER) return code;
    return SHARE_EXIT_FAILED;
}

int share_targets_filter(const char *data, char *out, size_t on) {
    size_t ml = strlen(SHARE_TARGETS_MAGIC);
    if (!data || !out || strncmp(data, SHARE_TARGETS_MAGIC, ml) || (data[ml] != '\n' && data[ml] != 0)) return -1;
    if (on < ml + 2) return -1;
    memcpy(out, SHARE_TARGETS_MAGIC "\n", ml + 1);
    size_t o = ml + 1;
    out[o] = 0;
    int count = 0;
    const char *s = data + ml;
    while (*s && count < SHARE_TARGETS_MAX) {
        if (*s == '\n') { s++; continue; }
        const char *nl = strchr(s, '\n');
        size_t l = nl ? (size_t)(nl - s) : strlen(s);
        char pkg[SHARE_PKG_MAX + 1];
        if (l <= SHARE_PKG_MAX) {
            memcpy(pkg, s, l);
            pkg[l] = 0;
            int dup = 0;
            for (const char *q = out + ml + 1; *q && !dup;) {     /* earlier lines of out */
                const char *e = strchr(q, '\n');
                dup = (size_t)(e - q) == l && !memcmp(q, pkg, l);
                q = e + 1;
            }
            if (share_pkg_ok(pkg, SHARE_PKG_MAX) && !dup) {
                if (o + l + 2 > on) return -1;
                memcpy(out + o, pkg, l);
                o += l;
                out[o++] = '\n';
                out[o] = 0;
                count++;
            }
        }
        s += l;
    }
    return count;
}

int share_outbox_index(char *text, size_t len, const char *name[SHARE_FILES_MAX]) {
    for (int i = 0; i < SHARE_FILES_MAX; i++) name[i] = NULL;
    size_t ml = strlen(SHARE_OUT_MAGIC);
    if (!text || len < ml + 1 || memcmp(text, SHARE_OUT_MAGIC "\n", ml + 1) || memchr(text, 0, len)) return -1;
    char *s = text + ml + 1, *end = text + len;
    int count = 0;
    while (s < end) {
        char *nl = memchr(s, '\n', (size_t)(end - s));
        if (!nl) return -1;                             /* every line ends with \n: a cut file is refused */
        *nl = 0;
        char *tab = strchr(s, '\t');
        if (!tab || tab == s || tab - s > 2) return -1;
        if (s[0] == '0' && tab - s > 1) return -1;      /* no leading zeros */
        int idx = 0;
        for (char *q = s; q < tab; q++) {
            if (*q < '0' || *q > '9') return -1;
            idx = idx * 10 + (*q - '0');
        }
        if (idx >= SHARE_FILES_MAX || name[idx]) return -1;
        if (strlen(tab + 1) > SHARE_RAW_NAME_MAX) return -1;
        name[idx] = tab + 1;
        count++;
        s = nl + 1;
    }
    return count;
}
