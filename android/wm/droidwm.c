/* droidwm.c — see droidwm.h. No I/O here. */
#include "droidwm.h"

#include <stdarg.h>
#include <stdio.h>
#include <string.h>

int dw_pkg_ok(const char *p) {
    if (!p) return 0;
    size_t n = strlen(p);
    if (n < 3 || n > DW_PKG_MAX) return 0;
    int segs = 0, start = 1;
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

/* length of the valid UTF-8 sequence at s (max m bytes), 0 if invalid; rejects overlongs, surrogates, > U+10FFFF */
static size_t utf8_len(const unsigned char *s, size_t m) {
    unsigned c = s[0];
    if (c < 0x80) return 1;
    size_t l = c >= 0xF0 ? 4 : c >= 0xE0 ? 3 : c >= 0xC2 ? 2 : 0;
    if (!l || l > m || c > 0xF4) return 0;
    for (size_t i = 1; i < l; i++) if ((s[i] & 0xC0) != 0x80) return 0;
    if (c == 0xE0 && s[1] < 0xA0) return 0;
    if (c == 0xED && s[1] >= 0xA0) return 0;
    if (c == 0xF0 && s[1] < 0x90) return 0;
    if (c == 0xF4 && s[1] >= 0x90) return 0;
    return l;
}

/* a code point that would break a key file line or hide text: C0, DEL, C1, bidi overrides/isolates, LS/PS */
static int bad_cp(const unsigned char *s, size_t l) {
    if (l == 1) return s[0] < 0x20 || s[0] == 0x7F;
    if (l == 2) return s[0] == 0xC2 && s[1] < 0xA0;
    if (l == 3 && s[0] == 0xE2 && s[1] == 0x80) return (s[2] >= 0xA8 && s[2] <= 0xAE);   /* U+2028..U+202E */
    if (l == 3 && s[0] == 0xE2 && s[1] == 0x81) return (s[2] >= 0xA6 && s[2] <= 0xA9);   /* U+2066..U+2069 */
    return 0;
}

char *dw_label_clean(const char *in, const char *pkg, char *out, size_t n) {
    size_t o = 0, cap = n ? n - 1 : 0;
    if (cap > DW_LABEL_MAX) cap = DW_LABEL_MAX;
    const unsigned char *s = (const unsigned char *)(in ? in : "");
    size_t m = strlen((const char *)s);
    for (size_t i = 0; i < m;) {
        size_t l = utf8_len(s + i, m - i);
        if (!l) { i++; continue; }
        if (!bad_cp(s + i, l)) {
            if (o + l > cap) break;
            if (!(o == 0 && s[i] == ' ')) { memcpy(out + o, s + i, l); o += l; }
        }
        i += l;
    }
    while (o && out[o - 1] == ' ') o--;
    if (n) out[o] = 0;
    if (!o && n && pkg && dw_pkg_ok(pkg)) {
        const char *last = strrchr(pkg, '.');
        snprintf(out, n, "%s", last ? last + 1 : pkg);
    }
    return out;
}

/* one line [p, e) without the '\n'; returns the start of the next one */
static const char *line(const char *p, const char *end, const char **e) {
    const char *q = memchr(p, '\n', (size_t)(end - p));
    *e = q ? q : end;
    return q ? q + 1 : end;
}

static int starts(const char *p, const char *e, const char *k) {
    size_t l = strlen(k);
    return (size_t)(e - p) >= l && !memcmp(p, k, l);
}

static void copy_field(char *dst, size_t n, const char *p, const char *e) {
    size_t l = (size_t)(e - p);
    if (l && p[l - 1] == '\r') l--;
    if (l >= n) l = n - 1;
    memcpy(dst, p, l);
    dst[l] = 0;
    if (memchr(dst, 0, l)) dst[0] = 0;          /* a NUL inside the field: drop it */
}

int dw_applist_parse(const char *text, size_t len, DwApp *apps, int max, int *bad) {
    int n = 0, nbad = 0, have = 0, in_cats = 0;
    DwApp cur;
    char raw[4 * DW_LABEL_MAX + 1], pkg[DW_PKG_MAX + 2];
    memset(&cur, 0, sizeof cur);
    cur.version = -1; cur.notify = -1; cur.push = -1;
    raw[0] = pkg[0] = 0;
    const char *p = text, *end = text + len, *e;
#define FLUSH() do { \
        if (have) { \
            if (dw_pkg_ok(pkg) && n < max) { \
                /* dw_pkg_ok bounds the length to DW_PKG_MAX; pkg[] is one byte longer to catch overlong names */ \
                size_t pl_ = strlen(pkg); \
                if (pl_ >= sizeof cur.pkg) pl_ = sizeof cur.pkg - 1; \
                memcpy(cur.pkg, pkg, pl_); cur.pkg[pl_] = 0; \
                dw_label_clean(raw, pkg, cur.label, sizeof cur.label); \
                apps[n++] = cur; \
            } else if (!dw_pkg_ok(pkg)) nbad++; \
        } \
        memset(&cur, 0, sizeof cur); cur.version = -1; cur.notify = -1; cur.push = -1; \
        raw[0] = pkg[0] = 0; have = 0; in_cats = 0; \
    } while (0)
    while (p < end) {
        const char *s = p;
        p = line(p, end, &e);
        if (starts(s, e, "Name: ")) {
            FLUSH();
            copy_field(raw, sizeof raw, s + 6, e);
            have = 1;
        } else if (starts(s, e, "packageName: ")) {
            copy_field(pkg, sizeof pkg, s + 13, e);
            have = 1;
        } else if (starts(s, e, "versionCode: ")) {
            char v[24];
            copy_field(v, sizeof v, s + 13, e);
            long long x = 0;
            int okv = v[0] != 0;
            for (const char *q = v; *q && okv; q++) {
                if (*q < '0' || *q > '9' || x > 900719925474099LL) okv = 0;
                else x = x * 10 + (*q - '0');
            }
            cur.version = okv ? x : -1;
            in_cats = 0;
        } else if (starts(s, e, "notifications: ")) {
            char v[16];
            copy_field(v, sizeof v, s + 15, e);
            cur.notify = !strcmp(v, "granted") ? 1 : !strcmp(v, "denied") ? 0 : -1;
            in_cats = 0;
        } else if (starts(s, e, "push: ")) {
            char v[8];
            copy_field(v, sizeof v, s + 6, e);
            cur.push = !strcmp(v, "yes") ? 1 : !strcmp(v, "no") ? 0 : -1;
            in_cats = 0;
        } else if (starts(s, e, "categories:")) {
            in_cats = 1;
        } else if (in_cats && s < e && *s == '\t') {
            char cat[128];
            copy_field(cat, sizeof cat, s + 1, e);
            if (!strcmp(cat, "android.intent.category.LAUNCHER")) cur.launcher = 1;
        } else {
            in_cats = 0;
        }
    }
    FLUSH();
#undef FLUSH
    if (bad) *bad = nbad;
    return n;
}

/* key-file value escaping (Desktop Entry Specification: \s \n \t \r \\); labels are already free of controls */
static int put_value(char *out, size_t n, size_t *o, const char *v) {
    for (; *v; v++) {
        const char *rep = *v == '\\' ? "\\\\" : NULL;
        size_t l = rep ? 2 : 1;
        if (*o + l >= n) return -1;
        memcpy(out + *o, rep ? rep : v, l);
        *o += l;
    }
    return 0;
}

static int put(char *out, size_t n, size_t *o, const char *fmt, ...) __attribute__((format(printf, 4, 5)));
static int put(char *out, size_t n, size_t *o, const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    int w = vsnprintf(out + *o, n - *o, fmt, ap);
    va_end(ap);
    if (w < 0 || (size_t)w >= n - *o) return -1;
    *o += (size_t)w;
    return 0;
}

/* an absolute path with no "..", no control or key-file special characters: what we write into Icon= */
static int path_ok(const char *p) {
    if (!p || p[0] != '/' || strstr(p, "..") || strlen(p) >= 512) return 0;
    for (; *p; p++) if ((unsigned char)*p < 0x20 || *p == '\\' || *p == ' ' || *p == '%' || *p == ';') return 0;
    return 1;
}

/* Labels LordOS gives instead of Android's own: Android's Settings app is "Settings" in Android, next to LordOS's own
 * Settings in the launcher, so it is named "Android settings" (with its translations in the languages LordOS ships
 * first; other languages read the English name). */
static const struct { const char *pkg, *name, *es, *pt; } named[] = {
    { "com.android.settings", "Android settings", "Ajustes de Android", "Configurações do Android" },
};

int dw_desktop_render(const DwApp *a, const char *prog, const char *icon, int hidden, char *out, size_t n) {
    if (!a || !dw_pkg_ok(a->pkg) || !path_ok(prog) || (icon && icon[0] && !path_ok(icon)) || n < 64) return -1;
    char label[DW_LABEL_MAX + 1];
    dw_label_clean(a->label, a->pkg, label, sizeof label);
    const char *es = NULL, *pt = NULL;
    for (size_t i = 0; i < sizeof named / sizeof named[0]; i++)
        if (!strcmp(a->pkg, named[i].pkg)) { snprintf(label, sizeof label, "%s", named[i].name); es = named[i].es; pt = named[i].pt; }
    size_t o = 0;
    if (put(out, n, &o, "[Desktop Entry]\nType=Application\nVersion=1.5\nName=") ||
        put_value(out, n, &o, label) ||
        (es && put(out, n, &o, "\nName[es]=%s\nName[pt]=%s", es, pt)) ||
        put(out, n, &o, "\nComment=Android app (%s)\n", a->pkg) ||
        put(out, n, &o, "Exec=%s launch %s\n", prog, a->pkg) ||
        (icon && icon[0] && put(out, n, &o, "Icon=%s\n", icon)) ||
        put(out, n, &o, "Categories=X-LordOS-Android;\nStartupWMClass=waydroid.%s\nX-LordOS-Android=%s\n", a->pkg, a->pkg) ||
        (hidden && put(out, n, &o, "NoDisplay=true\n")) ||
        (a->version >= 0 && put(out, n, &o, "X-LordOS-Android-Version=%lld\n", a->version)) ||
        (a->notify >= 0 && put(out, n, &o, "X-LordOS-Android-Notifications=%s\n", a->notify ? "granted" : "denied")) ||
        (a->push >= 0 && put(out, n, &o, "X-LordOS-Android-Push=%s\n", a->push ? "yes" : "no")))
        return -1;
    return (int)o;
}

static uint32_t be32(const unsigned char *p) { return (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | p[3]; }

const char *dw_png_check(const unsigned char *b, size_t n, uint32_t *w, uint32_t *h) {
    static const unsigned char sig[8] = { 0x89, 'P', 'N', 'G', '\r', '\n', 0x1A, '\n' };
    if (w) *w = 0;
    if (h) *h = 0;
    if (!b || n < 8 + 25 + 12) return "too short";
    if (n > DW_ICON_MAX) return "too large";
    if (memcmp(b, sig, 8)) return "not a PNG";
    if (be32(b + 8) != 13 || memcmp(b + 12, "IHDR", 4)) return "IHDR not first";
    uint32_t W = be32(b + 16), H = be32(b + 20);
    unsigned depth = b[24], type = b[25];
    if (!W || !H || W > DW_ICON_DIM || H > DW_ICON_DIM) return "bad size";
    if (W > 4 * H || H > 4 * W) return "bad aspect";
    int ok = (type == 0 && (depth == 1 || depth == 2 || depth == 4 || depth == 8 || depth == 16)) ||
             (type == 3 && (depth == 1 || depth == 2 || depth == 4 || depth == 8)) ||
             ((type == 2 || type == 4 || type == 6) && (depth == 8 || depth == 16));
    if (!ok || b[26] || b[27] || b[28] > 1) return "bad IHDR";
    /* walk the chunks to IEND, every length inside the file */
    size_t off = 8;
    int seen_end = 0, seen_idat = 0;
    while (off + 12 <= n) {
        uint32_t l = be32(b + off);
        if (l > n - off - 12) return "chunk past end";
        if (!memcmp(b + off + 4, "IDAT", 4)) seen_idat = 1;
        if (!memcmp(b + off + 4, "IEND", 4)) { seen_end = 1; break; }
        off += 12 + (size_t)l;
    }
    if (!seen_idat || !seen_end) return "no IDAT/IEND";
    if (w) *w = W;
    if (h) *h = H;
    return 0;
}

const char *dw_png_check_export(const unsigned char *b, size_t n) {
    uint32_t w, h;
    const char *why = dw_png_check(b, n, &w, &h);
    if (why) return why;
    if (w != DW_EXPORT_DIM || h != DW_EXPORT_DIM) return "not the exporter's size";
    if (b[24] != 8 || b[25] != 6) return "not 8-bit RGBA";
    if (b[28]) return "interlaced";
    return 0;
}

int dw_applist_is_export(const char *text, size_t len) {
    size_t m = sizeof DW_EXPORT_MAGIC - 1;
    return text && len >= m && !memcmp(text, DW_EXPORT_MAGIC, m);
}

int dw_pkg_hidden(const char *pkg) {
    static const char *const sys[] = {
        "com.android.calculator2", "com.android.camera2", "com.android.contacts", "com.android.deskclock",
        "com.android.documentsui", "com.android.email", "com.android.gallery3d", "com.android.inputmethod.latin",
        "com.google.android.gms", "org.lineageos.aperture", "org.lineageos.eleven",
        "org.lineageos.etar", "org.lineageos.jelly", "org.lineageos.recorder",
        /* Android 15+'s private space ("Add" in the export on the maintainer's PC, ws233): a profile set-up screen,
         * not an app */
        "com.android.privatespace", NULL };
    for (int i = 0; sys[i]; i++) if (pkg && !strcmp(pkg, sys[i])) return 1;
    return 0;
}

int dw_state_ready(const char *text, size_t len) {
    if (!text) return -1;
    for (size_t i = 0; i < len;) {
        size_t e = i;
        while (e < len && text[e] != '\n') e++;
        if (e - i > 11 && !memcmp(text + i, "launcher_s=", 11)) {
            /* lord-droid writes "%.2f": -1.00 until the launcher is up, then its seconds after start */
            size_t k = i + 11, digits = 0;
            if (text[k] == '-') return 0;
            for (; k < e && text[k] >= '0' && text[k] <= '9'; k++) digits++;
            if (k < e && text[k] == '.') for (k++; k < e && text[k] >= '0' && text[k] <= '9'; k++) {}
            return digits && k == e ? 1 : 0;
        }
        i = e + 1;
    }
    return 0;
}

int dw_wait_step(int frozen, int unit, int state, int left) {
    if (frozen) return DW_WAIT_OFF;                  /* paused: nothing to wait for (LordOS thaws before it asks) */
    if (state == 1 || state < 0) return DW_WAIT_CALL;  /* ready, or can't tell: the answer decides */
    if (!unit) return DW_WAIT_CALL;                  /* no unit: the call answers "not running" at once, as before */
    return left ? DW_WAIT_POLL : DW_WAIT_OFF;        /* starting: wait, bounded */
}

int dw_wait_again(int not_ready, int frozen, int unit, int left) {
    return not_ready && !frozen && unit && left;
}
