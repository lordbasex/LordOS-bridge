/* runtimes.c — see runtimes.h. */
#include "runtimes.h"

#include <ctype.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

int lb_name_ok(const char *s) {
    size_t n = s ? strlen(s) : 0;
    if (!n || n > 64 || !strcmp(s, ".") || !strcmp(s, "..") || s[0] == '-') return 0;
    for (const char *p = s; *p; p++) if (!isalnum((unsigned char)*p) && !strchr(".-_+", *p)) return 0;
    return 1;
}

int lb_engine_ok(const char *e) {
    static const char *const k[] = LB_ENGINES;
    for (int i = 0; e && k[i]; i++) if (!strcmp(e, k[i])) return 1;
    return 0;
}

int lb_dirs(char *data, size_t dn, char *conf, size_t cn) {
    const char *home = getenv("HOME"), *xd = getenv("XDG_DATA_HOME"), *xc = getenv("XDG_CONFIG_HOME");
    if (!home || home[0] != '/') return -1;
    int a = xd && xd[0] == '/' ? snprintf(data, dn, "%s/lordos-bridge", xd) : snprintf(data, dn, "%s/.local/share/lordos-bridge", home);
    int b = xc && xc[0] == '/' ? snprintf(conf, cn, "%s/lordos-bridge", xc) : snprintf(conf, cn, "%s/.config/lordos-bridge", home);
    return a < 0 || (size_t)a >= dn || b < 0 || (size_t)b >= cn ? -1 : 0;
}

/* numbers compared as numbers, the rest as text */
int lb_version_cmp(const char *a, const char *b) {
    while (*a && *b) {
        if (isdigit((unsigned char)*a) && isdigit((unsigned char)*b)) {
            char *ea, *eb;
            unsigned long long x = strtoull(a, &ea, 10), y = strtoull(b, &eb, 10);
            if (x != y) return x < y ? -1 : 1;
            a = ea; b = eb;
            continue;
        }
        if (*a != *b) return (unsigned char)*a < (unsigned char)*b ? -1 : 1;
        a++; b++;
    }
    return *a ? 1 : *b ? -1 : 0;
}

static int by_newest(const void *x, const void *y) { return lb_version_cmp(*(char *const *)y, *(char *const *)x); }

int lb_runtime_list(const char *engine, void (*fn)(const char *version, void *ud), void *ud) {
    char data[1024], conf[1024], dir[1200];
    if (!lb_engine_ok(engine) || lb_dirs(data, sizeof data, conf, sizeof conf)) return 0;
    snprintf(dir, sizeof dir, "%s/runtimes/%s", data, engine);
    DIR *d = opendir(dir);
    if (!d) return 0;
    char *names[256];
    int n = 0;
    for (struct dirent *e; (e = readdir(d)) && n < 256;) {
        if (!lb_name_ok(e->d_name)) continue;
        struct stat st;
        if (fstatat(dirfd(d), e->d_name, &st, AT_SYMLINK_NOFOLLOW) || !S_ISDIR(st.st_mode)) continue;
        names[n++] = strdup(e->d_name);
    }
    closedir(d);
    qsort(names, (size_t)n, sizeof names[0], by_newest);
    for (int i = 0; i < n; i++) { if (names[i]) fn(names[i], ud); free(names[i]); }
    return n;
}

/* defaults.json is ours: one flat object of "engine": "version" pairs, read with a small strict scanner */
static int read_defaults(char *buf, size_t n) {
    char data[1024], conf[1024], path[1100];
    if (lb_dirs(data, sizeof data, conf, sizeof conf)) return -1;
    snprintf(path, sizeof path, "%s/defaults.json", conf);
    int fd = open(path, O_RDONLY | O_CLOEXEC | O_NOFOLLOW);
    if (fd < 0) { buf[0] = 0; return 0; }
    ssize_t k = read(fd, buf, n - 1);
    close(fd);
    buf[k > 0 ? k : 0] = 0;
    return 0;
}

int lb_default_get(const char *engine, char *out, size_t n) {
    out[0] = 0;
    if (!lb_engine_ok(engine)) return -1;
    char buf[4096], key[80];
    if (read_defaults(buf, sizeof buf)) return -1;
    snprintf(key, sizeof key, "\"%s\"", engine);
    const char *p = strstr(buf, key);
    if (!p) return 0;
    p = strchr(p + strlen(key), '"');
    if (!p) return 0;
    const char *e = strchr(++p, '"');
    if (!e || (size_t)(e - p) >= n) return 0;
    memcpy(out, p, (size_t)(e - p));
    out[e - p] = 0;
    if (!lb_name_ok(out)) out[0] = 0;
    return 0;
}

int lb_default_set(const char *engine, const char *version) {
    if (!lb_engine_ok(engine) || !lb_name_ok(version)) return -1;
    static const char *const k[] = LB_ENGINES;
    char cur[3][80] = { "", "", "" }, data[1024], conf[1024], path[1100], tmp[1120];
    for (int i = 0; k[i] && i < 3; i++) {
        if (!strcmp(k[i], engine)) snprintf(cur[i], sizeof cur[i], "%s", version);
        else lb_default_get(k[i], cur[i], sizeof cur[i]);
    }
    if (lb_dirs(data, sizeof data, conf, sizeof conf)) return -1;
    char parent[1100];
    snprintf(parent, sizeof parent, "%s", conf);
    char *slash = strrchr(parent, '/');
    if (slash) { *slash = 0; mkdir(parent, 0700); }
    mkdir(conf, 0700);
    snprintf(path, sizeof path, "%s/defaults.json", conf);
    snprintf(tmp, sizeof tmp, "%s/.defaults.json.tmp", conf);
    FILE *f = fopen(tmp, "we");
    if (!f) return -1;
    fprintf(f, "{");
    int first = 1;
    for (int i = 0; k[i] && i < 3; i++) if (cur[i][0]) { fprintf(f, "%s\"%s\": \"%s\"", first ? "" : ", ", k[i], cur[i]); first = 0; }
    fprintf(f, "}\n");
    if (fclose(f)) return -1;
    return rename(tmp, path);
}
