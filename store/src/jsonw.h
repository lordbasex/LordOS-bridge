/* jsonw.h — writing JSON to stdout: strings escaped for JSON and for embedding in JavaScript (U+2028, U+2029). */
#ifndef LB_JSONW_H
#define LB_JSONW_H

#include <stdio.h>
#include <string.h>

static inline void jw_str(FILE *f, const char *s) {
    fputc('"', f);
    for (const unsigned char *p = (const unsigned char *)(s ? s : ""); *p; p++) {
        unsigned c = *p;
        if (c == '"') fputs("\\\"", f);
        else if (c == '\\') fputs("\\\\", f);
        else if (c == '\n') fputs("\\n", f);
        else if (c < 0x20 || c == 0x7f) fprintf(f, "\\u%04x", c);
        else if (c == 0xe2 && p[1] == 0x80 && (p[2] == 0xa8 || p[2] == 0xa9)) { fprintf(f, "\\u%04x", p[2] == 0xa8 ? 0x2028 : 0x2029); p += 2; }
        else fputc((int)c, f);
    }
    fputc('"', f);
}
static inline void jw_key(FILE *f, int *first, const char *k) {
    if (!*first) fputc(',', f);
    *first = 0;
    jw_str(f, k);
    fputc(':', f);
}
/* a comma-separated list as a JSON array of strings */
static inline void jw_list(FILE *f, const char *csv) {
    fputc('[', f);
    int first = 1;
    const char *p = csv ? csv : "";
    while (*p) {
        const char *e = strchr(p, ',');
        size_t n = e ? (size_t)(e - p) : strlen(p);
        char item[256];
        if (n >= sizeof item) n = sizeof item - 1;
        memcpy(item, p, n);
        item[n] = 0;
        if (!first) fputc(',', f);
        first = 0;
        jw_str(f, item);
        p += n;
        if (*p == ',') p++;
    }
    fputc(']', f);
}

#endif
