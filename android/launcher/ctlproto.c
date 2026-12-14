/* ctlproto.c — the control socket's grammar (ctlproto.h). No I/O. */
#include "ctlproto.h"
#include "share.h"
#include <string.h>

static const char *const verbs[] = { NULL, "list", "icon", "launch", "info", "share", "share-targets", "settings", "resize", "stop" };

const char *ctl_verb_word(int verb) {
    return verb >= CTL_LIST && verb <= CTL_VERB_LAST ? verbs[verb] : NULL;
}

int ctl_verb_has_pkg(int verb) {
    return verb == CTL_ICON || verb == CTL_LAUNCH || verb == CTL_INFO || verb == CTL_SHARE || verb == CTL_RESIZE ||
           verb == CTL_STOP;
}

int ctl_stop_pkg_ok(const char *pkg) {
    static const char *const core[] = { "android", "com.android.systemui", "com.android.launcher3", "com.android.phone",
                                        "com.android.shell", "com.google.android.gms", "com.android.vending", NULL };
    if (!pkg || !pkg[0] || !strncmp(pkg, "org.lordos.", 11)) return 0;
    for (int i = 0; core[i]; i++) if (!strcmp(pkg, core[i])) return 0;
    return 1;
}

static int lower(char c) { return c >= 'a' && c <= 'z'; }
static int upper(char c) { return c >= 'A' && c <= 'Z'; }
static int digit(char c) { return c >= '0' && c <= '9'; }

int ctl_locale_ok(const char *s) {
    size_t n = strlen(s), i = 0;
    while (i < n && lower(s[i])) i++;
    if (i < 2 || i > 3) return 0;
    if (i + 5 <= n && s[i] == '-' && upper(s[i + 1]) && lower(s[i + 2]) && lower(s[i + 3]) && lower(s[i + 4]) &&
        (i + 5 == n || s[i + 5] == '-'))
        i += 5;                                         /* -Scri */
    if (i == n) return 1;
    if (s[i] != '-') return 0;
    if (n - i == 3 && upper(s[i + 1]) && upper(s[i + 2])) return 1;                       /* -RR */
    if (n - i == 4 && digit(s[i + 1]) && digit(s[i + 2]) && digit(s[i + 3])) return 1;   /* -419 */
    return 0;
}

int ctl_tz_ok(const char *s) {
    size_t n = strlen(s);
    if (!n || n > 64) return 0;
    int segs = 0, start = 1, seglen = 0;
    for (size_t i = 0; i < n; i++) {
        char c = s[i];
        if (c == '/') {
            if (start) return 0;
            start = 1;
            seglen = 0;
            continue;
        }
        if (start) {
            if (!(upper(c) || lower(c) || digit(c))) return 0;   /* never a dot: no ".." */
            start = 0;
            segs++;
        } else if (!(upper(c) || lower(c) || digit(c) || c == '_' || c == '+' || c == '-')) {
            return 0;
        }
        if (++seglen > 30) return 0;
    }
    return !start && segs >= 1 && segs <= 3;
}

int ctl_setting_ok(const char *kv) {
    if (!strncmp(kv, "locale=", 7)) return ctl_locale_ok(kv + 7);
    if (!strncmp(kv, "tz=", 3)) return ctl_tz_ok(kv + 3);
    if (!strncmp(kv, "dark=", 5)) return !strcmp(kv + 5, "0") || !strcmp(kv + 5, "1");
    if (!strncmp(kv, "accent=", 7)) {
        const char *v = kv + 7;
        if (strlen(v) != 6) return 0;
        for (int i = 0; i < 6; i++) if (!(digit(v[i]) || (v[i] >= 'a' && v[i] <= 'f'))) return 0;
        return 1;
    }
    return 0;
}

static int dim_ok(const char *s) {
    size_t n = strlen(s);
    if (!n || n > 5 || s[0] == '0') return 0;
    long v = 0;
    for (size_t i = 0; i < n; i++) { if (!digit(s[i])) return 0; v = v * 10 + (s[i] - '0'); }
    return v >= CTL_DIM_MIN && v <= CTL_DIM_MAX;
}

int ctl_parse(const char *line, size_t n, CtlReq *r) {
    memset(r, 0, sizeof *r);
    if (!line || !n || n > CTL_LINE_MAX) return -1;
    if (line[n - 1] == '\n') n--;
    if (!n) return -1;
    char tok[1 + CTL_ARGS_MAX][CTL_ARG_MAX];
    int nt = 0;
    size_t i = 0;
    while (i < n) {
        size_t s = i;
        while (i < n && line[i] != ' ') {
            unsigned char c = (unsigned char)line[i];
            if (c < 0x21 || c > 0x7e) return -1;        /* printable ASCII only: no NUL, controls, UTF-8 */
            i++;
        }
        size_t l = i - s;
        if (!l || l >= CTL_ARG_MAX || nt >= 1 + CTL_ARGS_MAX) return -1;   /* empty token: a double or edge space */
        memcpy(tok[nt], line + s, l);
        tok[nt][l] = 0;
        nt++;
        if (i < n) { i++; if (i == n) return -1; }   /* a trailing space */
    }
    int verb = 0;
    for (int v = CTL_LIST; v <= CTL_VERB_LAST; v++) if (!strcmp(tok[0], verbs[v])) verb = v;
    int argc = nt - 1;
    switch (verb) {
    case CTL_LIST:
        if (argc != 0) return -1;
        break;
    case CTL_ICON: case CTL_LAUNCH: case CTL_INFO:
        if (argc != 1 || !share_pkg_ok(tok[1], SHARE_PKG_MAX)) return -1;
        break;
    case CTL_SHARE:
        if (argc != 2 || !share_pkg_ok(tok[1], SHARE_PKG_MAX) || !share_drop_id_ok(tok[2])) return -1;
        break;
    case CTL_TARGETS:
        if (argc < 1 || argc > SHARE_TYPES_MAX) return -1;
        for (int k = 1; k <= argc; k++) if (!share_mime_ok(tok[k])) return -1;
        break;
    case CTL_SETTINGS: {
        if (argc < 1 || argc > 4) return -1;
        unsigned seen = 0;
        for (int k = 1; k <= argc; k++) {
            if (!ctl_setting_ok(tok[k])) return -1;
            unsigned bit = tok[k][0] == 'l' ? 1u : tok[k][0] == 't' ? 2u : tok[k][0] == 'd' ? 4u : 8u;
            if (seen & bit) return -1;
            seen |= bit;
        }
        break;
    }
    case CTL_RESIZE:
        if (argc != 3 || !share_pkg_ok(tok[1], SHARE_PKG_MAX) || !dim_ok(tok[2]) || !dim_ok(tok[3])) return -1;
        break;
    case CTL_STOP:
        if (argc != 1 || !share_pkg_ok(tok[1], SHARE_PKG_MAX) || !ctl_stop_pkg_ok(tok[1])) return -1;
        break;
    default:
        return -1;
    }
    r->verb = verb;
    r->argc = argc;
    for (int k = 0; k < argc; k++) memcpy(r->argv[k], tok[k + 1], sizeof r->argv[k]);
    return 0;
}

int ctl_applist_has(const char *list, size_t n, const char *pkg) {
    size_t pl = strlen(pkg);
    if (!list || !pl) return 0;
    for (size_t i = 0; i < n;) {
        size_t e = i;
        while (e < n && list[e] != '\n') e++;
        size_t l = e - i;
        if (l && list[e - 1] == '\r') l--;
        if (l == 13 + pl && !memcmp(list + i, "packageName: ", 13) && !memcmp(list + i + 13, pkg, pl)) return 1;
        i = e + 1;
    }
    return 0;
}

int ctl_reply_parse(const char *line, size_t n, int *code, char *word, size_t wn) {
    if (n && line[n - 1] == '\n') n--;
    if (n > 3 && n < 8 && !memcmp(line, "ok ", 3)) {
        int v = 0;
        for (size_t i = 3; i < n; i++) { if (!digit(line[i])) return -1; v = v * 10 + (line[i] - '0'); }
        if (v > 255) return -1;
        *code = v;
        return 0;
    }
    if (n > 4 && n - 4 < wn && n - 4 <= 32 && !memcmp(line, "err ", 4)) {
        for (size_t i = 4; i < n; i++) if (!(lower(line[i]) || line[i] == '-')) return -1;
        memcpy(word, line + 4, n - 4);
        word[n - 4] = 0;
        return 1;
    }
    return -1;
}
