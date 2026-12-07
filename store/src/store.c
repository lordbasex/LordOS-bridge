/* lordos-bridge-store — the Android store backend of LordOS Bridge (docs/ANDROID.md §4; prototype, docs/proto/).
 *
 * Reads F-Droid-format repositories (F-Droid, IzzyOnDroid, any other added by its signing key's fingerprint) through
 * the sandboxed helper lordos-bridge-fdroid, keeps their verified line index, and answers in JSON: stores, repos,
 * categories, list, search, show, asset (an icon or screenshot, hash-checked), download (an APK, hash-checked),
 * install / remove / installed / updates through a droid backend (droid.h). Every answer is one JSON object on stdout,
 * {"ok":true,…} or {"ok":false,"error":"<code>","detail":"…"} with exit status 1.
 *
 * Network: the prototype runs curl with a fixed argv (https only, no other protocol after a redirect, a size cap and
 * a time limit); in LordOS this becomes a lord-fetch request on a connector (docs/proto/store-lordos-needs.md §4).
 * --offline DIR reads <DIR>/<repo id><path> instead, for the tests and recorded fixtures. */
#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif
#include "../fdroid/crypto.h"
#include "../fdroid/fdindex.h"
#include "droid.h"
#include "jsonw.h"

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#define ANDROID_SDK_DEFAULT 33          /* Waydroid's LineageOS 20 is Android 13 */
#define REPOS_MAX 16
#define ASSET_MAX (8L << 20)
#define APK_MAX (2LL << 30)               /* an APK bigger than this is listed as "too-big" and never fetched */

/* ---- options ---- */

static struct {
    char root[2048];
    char lang[16];
    char arch[16];             /* x86_64 or arm64 */
    int sdk;
    char translation[16];      /* none, general, games */
    int beta;
    char offline[2048];
    char backend[16];
    char adb_serial[80];
    char repo[33];
    char category[65];
    long long version;
    int offset, limit;
    char self_dir[PATH_MAX];
} O;

static void fail(const char *code, const char *fmt, ...) {
    char d[600];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(d, sizeof d, fmt, ap);
    va_end(ap);
    printf("{\"ok\":false,\"error\":");
    jw_str(stdout, code);
    printf(",\"detail\":");
    jw_str(stdout, d);
    printf("}\n");
    exit(1);
}

/* ---- repositories ---- */

typedef struct {
    char id[33], fp[65], address[256], name[129];
    int enabled, builtin;
} Repo;
static Repo R[REPOS_MAX];
static int nR;

static const Repo BUILTIN[] = {
    /* F-Droid's main repository; the fingerprint every F-Droid client pins (the SHA-256 of its signing certificate) */
    { "fdroid", "43238d512c1e5eb2d6569f4a3afbf5523418b82e0a3ed1552770abb9a9c9ccab", "https://f-droid.org/repo", "F-Droid", 1, 1 },
    /* IzzyOnDroid, off until the person turns it on */
    { "izzyondroid", "3bf0d6abfeae2f401707b6d966be743bf0eee49c2561b9ba39073711f628937a", "https://apt.izzysoft.de/fdroid/repo", "IzzyOnDroid", 0, 1 },
};

static int id_ok(const char *s) {
    size_t n = strlen(s);
    if (!n || n > 32) return 0;
    for (; *s; s++) if (!((*s >= 'a' && *s <= 'z') || (*s >= '0' && *s <= '9') || *s == '-')) return 0;
    return 1;
}
/* https://host[:port][/path], no user info, query or fragment, no "..", printable ASCII */
static int address_ok(const char *s) {
    size_t n = strlen(s);
    if (n < 9 || n > 200 || strncmp(s, "https://", 8)) return 0;
    if (strpbrk(s, "@?#\\ \"'<>`") || strstr(s, "..") || s[n - 1] == '/') return 0;
    const char *h = s + 8;
    if (!*h || *h == '/' || *h == ':') return 0;
    for (const char *p = s; *p; p++) if ((unsigned char)*p <= 0x20 || (unsigned char)*p >= 0x7f) return 0;
    return 1;
}

/* A repo's state lives in repos/<id>/<pinned fingerprint>/ (entry.jar, index-v2.json, state, catalog-<lang>.lines):
 * what was read under one key is never taken for the same id under another. repo-remove deletes repos/<id>/ whole;
 * the anti-replay floor of each id under each key also stays in floors/<id>.<fp> (see floor_load), which it keeps. */
static void repo_base(const char *id, char *out, size_t n) {
    if (snprintf(out, n, "%s/repos/%s", O.root, id) >= (int)n) fail("path", "the state folder's path is too long");
}
static void repo_dir(const Repo *r, char *out, size_t n) {
    if (snprintf(out, n, "%s/repos/%s/%s", O.root, r->id, r->fp) >= (int)n) fail("path", "the state folder's path is too long");
}

/* removes name under at and everything in it, never following a link (a link is removed, not its target).
 * 0, or -1 when something stayed. */
static int rm_tree_at(int at, const char *name, int depth) {
    if (depth > 8) return -1;
    if (!unlinkat(at, name, 0)) return 0;
    if (errno == ENOENT) return 0;
    if (errno != EISDIR && errno != EPERM) return -1;
    int fd = openat(at, name, O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
    if (fd < 0) return -1;
    DIR *d = fdopendir(fd);
    if (!d) { close(fd); return -1; }
    int rc = 0;
    struct dirent *e;
    while ((e = readdir(d))) {
        if (!strcmp(e->d_name, ".") || !strcmp(e->d_name, "..")) continue;
        if (rm_tree_at(dirfd(d), e->d_name, depth + 1)) rc = -1;
    }
    closedir(d);
    if (unlinkat(at, name, AT_REMOVEDIR) && errno != ENOENT) rc = -1;
    return rc;
}
/* everything kept for a repo id (every key's state); keep_fp: the one key folder to leave, or NULL for all */
static int repo_forget(const char *id, const char *keep_fp) {
    char base[PATH_MAX];
    repo_base(id, base, sizeof base);
    if (!keep_fp) {
        char reposd[PATH_MAX];
        snprintf(reposd, sizeof reposd, "%s/repos", O.root);
        int rd = open(reposd, O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
        if (rd < 0) return errno == ENOENT ? 0 : -1;
        int rc = rm_tree_at(rd, id, 0);
        close(rd);
        return rc;
    }
    int fd = open(base, O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
    if (fd < 0) return errno == ENOENT ? 0 : -1;
    DIR *d = fdopendir(fd);
    if (!d) { close(fd); return -1; }
    int rc = 0;
    struct dirent *e;
    while ((e = readdir(d))) {
        if (!strcmp(e->d_name, ".") || !strcmp(e->d_name, "..") || !strcmp(e->d_name, keep_fp)) continue;
        if (rm_tree_at(dirfd(d), e->d_name, 1)) rc = -1;      /* another key's folder, or the old flat layout */
    }
    closedir(d);
    return rc;
}

static void mkdirs(const char *path) {
    char tmp[PATH_MAX];
    snprintf(tmp, sizeof tmp, "%s", path);
    for (char *p = tmp + 1; *p; p++) if (*p == '/') { *p = 0; mkdir(tmp, 0700); *p = '/'; }
    mkdir(tmp, 0700);
}

static void repos_save(void) {
    char path[PATH_MAX], tmp[PATH_MAX + 8];
    snprintf(path, sizeof path, "%s/repos.tsv", O.root);
    snprintf(tmp, sizeof tmp, "%s.tmp", path);
    FILE *f = fopen(tmp, "w");
    if (!f) fail("io", "can't write %s", tmp);
    for (int i = 0; i < nR; i++) fprintf(f, "%s\t%d\t%s\t%s\t%s\n", R[i].id, R[i].enabled, R[i].fp, R[i].address, R[i].name);
    if (fclose(f) || rename(tmp, path)) fail("io", "can't write %s", path);
}

static void repos_load(void) {
    char path[PATH_MAX], line[1024];
    snprintf(path, sizeof path, "%s/repos.tsv", O.root);
    FILE *f = fopen(path, "r");
    nR = 0;
    if (!f) {
        for (size_t i = 0; i < sizeof BUILTIN / sizeof *BUILTIN; i++) R[nR++] = BUILTIN[i];
        return;
    }
    while (nR < REPOS_MAX && fgets(line, sizeof line, f)) {
        line[strcspn(line, "\n")] = 0;
        char *fld[5], *save = NULL;
        int k = 0;
        for (char *t = strtok_r(line, "\t", &save); t && k < 5; t = strtok_r(NULL, "\t", &save)) fld[k++] = t;
        if (k != 5 || !id_ok(fld[0]) || strlen(fld[2]) != 64 || !fd_hex64_ok(fld[2]) || !address_ok(fld[3]) ||
            strlen(fld[4]) > 128 || !fd_utf8_text_ok(fld[4], 0))
            continue;
        Repo r = { 0 };
        snprintf(r.id, sizeof r.id, "%s", fld[0]);
        r.enabled = !strcmp(fld[1], "1");
        snprintf(r.fp, sizeof r.fp, "%s", fld[2]);
        snprintf(r.address, sizeof r.address, "%s", fld[3]);
        snprintf(r.name, sizeof r.name, "%s", fld[4]);
        for (size_t i = 0; i < sizeof BUILTIN / sizeof *BUILTIN; i++) if (!strcmp(BUILTIN[i].id, r.id)) r.builtin = 1;
        int dup = 0;
        for (int i = 0; i < nR; i++) if (!strcmp(R[i].id, r.id)) dup = 1;
        if (!dup) R[nR++] = r;
    }
    fclose(f);
}

static Repo *repo_find(const char *id) {
    for (int i = 0; i < nR; i++) if (!strcmp(R[i].id, id)) return &R[i];
    return NULL;
}

/* ---- files ---- */

static int sha256_file(const char *path, char hex[65], long long *size) {
    int fd = open(path, O_RDONLY | O_CLOEXEC | O_NOFOLLOW);
    if (fd < 0) return -1;
    Sha256 s;
    sha256_init(&s);
    static uint8_t b[1 << 16];
    long long total = 0;
    for (;;) {
        ssize_t r = read(fd, b, sizeof b);
        if (r < 0 && errno == EINTR) continue;
        if (r < 0) { close(fd); return -1; }
        if (!r) break;
        sha256_update(&s, b, (size_t)r);
        total += r;
    }
    close(fd);
    uint8_t d[32];
    sha256_final(&s, d);
    hex_encode(d, 32, hex);
    if (size) *size = total;
    return 0;
}

static int copy_capped(const char *from, const char *to, long long max) {
    int in = open(from, O_RDONLY | O_CLOEXEC | O_NOFOLLOW);
    if (in < 0) return -1;
    int out = open(to, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC | O_NOFOLLOW, 0600);
    if (out < 0) { close(in); return -1; }
    static char b[1 << 16];
    long long total = 0;
    int rc = 0;
    for (;;) {
        ssize_t r = read(in, b, sizeof b);
        if (r < 0 && errno == EINTR) continue;
        if (r <= 0) { rc = r < 0 ? -1 : 0; break; }
        total += r;
        if (total > max || write(out, b, (size_t)r) != r) { rc = -1; break; }
    }
    close(in);
    if (close(out)) rc = -1;
    return rc;
}

/* the URL of a repository file: the configured address (never the one inside the index) and the path, each byte
 * outside [A-Za-z0-9/._~-] percent-encoded */
static void url_of(const Repo *r, const char *path, char *out, size_t n) {
    size_t o = (size_t)snprintf(out, n, "%s", r->address);
    for (const unsigned char *p = (const unsigned char *)path; *p && o + 4 < n; p++) {
        if ((*p >= 'a' && *p <= 'z') || (*p >= 'A' && *p <= 'Z') || (*p >= '0' && *p <= '9') || strchr("/._~-", *p)) out[o++] = (char)*p;
        else o += (size_t)snprintf(out + o, n - o, "%%%02X", *p);
    }
    out[o] = 0;
}

/* fetches repository path into dest (at most max bytes) → 0, or -1 with why */
static int fetch(const Repo *r, const char *path, const char *dest, long long max, char *why, size_t why_n) {
    if (!fd_path_ok(path)) { snprintf(why, why_n, "a bad path"); return -1; }
    unlink(dest);
    if (O.offline[0]) {
        char src[PATH_MAX];
        snprintf(src, sizeof src, "%s/%s%s", O.offline, r->id, path);
        if (copy_capped(src, dest, max)) { snprintf(why, why_n, "offline: %s missing or over %lld bytes", path, max); unlink(dest); return -1; }
        return 0;
    }
    char url[1024], maxs[32];
    url_of(r, path, url, sizeof url);
    snprintf(maxs, sizeof maxs, "%lld", max);
    pid_t pid = fork();
    if (pid < 0) { snprintf(why, why_n, "fork"); return -1; }
    if (!pid) {
        int nul = open("/dev/null", O_RDWR);
        if (nul >= 0) { dup2(nul, 0); dup2(nul, 1); dup2(nul, 2); }
        char *argv[] = { "curl", "--fail", "--silent", "--location", "--proto", "=https", "--proto-redir", "=https",
                         "--max-redirs", "3", "--max-filesize", maxs, "--max-time", "900", "--connect-timeout", "20",
                         "--user-agent", "lordos-bridge-store", "--output", (char *)dest, "--", url, NULL };
        static char envpath[] = "PATH=/usr/bin:/bin";
        char *envp[] = { envpath, NULL };
        execve("/usr/bin/curl", argv, envp);
        _exit(127);
    }
    int st;
    while (waitpid(pid, &st, 0) < 0 && errno == EINTR) {}
    if (!WIFEXITED(st) || WEXITSTATUS(st)) {
        snprintf(why, why_n, "download of %.300s failed (curl %d)", url, WIFEXITED(st) ? WEXITSTATUS(st) : -1);
        unlink(dest);
        return -1;
    }
    struct stat sb;
    if (stat(dest, &sb) || sb.st_size > max) { snprintf(why, why_n, "%.300s is over %lld bytes", url, max); unlink(dest); return -1; }
    return 0;
}

/* fetches and checks size and SHA-256; dest is only there when both match */
static int fetch_verified(const Repo *r, const char *path, const char *sha, long long size, const char *dest, char *why, size_t why_n) {
    char tmp[PATH_MAX + 8], hex[65];
    long long got = 0;
    if (!sha256_file(dest, hex, &got) && got == size && !strcmp(hex, sha)) return 0;   /* already here */
    snprintf(tmp, sizeof tmp, "%s.part", dest);
    if (fetch(r, path, tmp, size, why, why_n)) return -1;
    if (sha256_file(tmp, hex, &got) || got != size || strcmp(hex, sha)) {
        unlink(tmp);
        snprintf(why, why_n, "%s doesn't match the signed index (size or SHA-256)", path);
        return -1;
    }
    if (rename(tmp, dest)) { unlink(tmp); snprintf(why, why_n, "rename failed"); return -1; }
    return 0;
}

/* ---- the helper ---- */

/* the last helper run's exit status, or -1 when it didn't run or exit (fork, exec, a signal) */
static int helper_exit = -1;

/* runs lordos-bridge-fdroid (next to this program) with the given fds; its stdout into a file; → 0 and the output
 * (malloc'd) or -1 with why (the helper's own words) */
static int helper(char *const args[], int jar_fd, int idx_fd, char **out, size_t *outlen, char *why, size_t why_n) {
    char bin[PATH_MAX + 32], outp[PATH_MAX], errp[PATH_MAX];
    snprintf(bin, sizeof bin, "%s/lordos-bridge-fdroid", O.self_dir);
    snprintf(outp, sizeof outp, "%s/tmp-helper-out.%d", O.root, (int)getpid());
    snprintf(errp, sizeof errp, "%s/tmp-helper-err.%d", O.root, (int)getpid());
    int of = open(outp, O_RDWR | O_CREAT | O_TRUNC | O_CLOEXEC, 0600), ef = open(errp, O_RDWR | O_CREAT | O_TRUNC | O_CLOEXEC, 0600);
    if (of < 0 || ef < 0) { snprintf(why, why_n, "can't create the helper's output"); return -1; }
    unlink(outp);
    unlink(errp);
    pid_t pid = fork();
    if (pid < 0) { snprintf(why, why_n, "fork"); return -1; }
    if (!pid) {
        /* fds 0 (entry.jar), 1 (lines), 2 (errors), 3 (index) and nothing else */
        int j = fcntl(jar_fd, F_DUPFD_CLOEXEC, 10), x = idx_fd >= 0 ? fcntl(idx_fd, F_DUPFD_CLOEXEC, 10) : -1;
        int o2 = fcntl(of, F_DUPFD_CLOEXEC, 10), e2 = fcntl(ef, F_DUPFD_CLOEXEC, 10);
        dup2(j, 0);
        dup2(o2, 1);
        dup2(e2, 2);
        if (x >= 0) dup2(x, 3); else close(3);
        char *envp[] = { NULL };
        execve(bin, args, envp);
        _exit(127);
    }
    int st;
    while (waitpid(pid, &st, 0) < 0 && errno == EINTR) {}
    helper_exit = WIFEXITED(st) ? WEXITSTATUS(st) : -1;
    struct stat sb;
    if (!WIFEXITED(st) || WEXITSTATUS(st)) {
        char e[400] = "";
        ssize_t n = pread(ef, e, sizeof e - 1, 0);
        if (n > 0) e[n] = 0;
        e[strcspn(e, "\n")] = 0;
        snprintf(why, why_n, "%s", e[0] ? e : WIFSIGNALED(st) ? "the helper was killed (sandbox or limits)" : "the helper failed");
        close(of);
        close(ef);
        return -1;
    }
    close(ef);
    if (fstat(of, &sb) || sb.st_size > (256L << 20)) { close(of); snprintf(why, why_n, "the helper's output is too big"); return -1; }
    *out = malloc((size_t)sb.st_size + 1);
    if (!*out || pread(of, *out, (size_t)sb.st_size, 0) != sb.st_size) { close(of); snprintf(why, why_n, "read"); return -1; }
    (*out)[sb.st_size] = 0;
    *outlen = (size_t)sb.st_size;
    close(of);
    return 0;
}

/* ---- refresh ---- */

/* The anti-replay high-water mark of a repo id under one pinned key: <root>/floors/<id>.<fp>, one decimal timestamp.
 * It lives outside repos/<id>/ so repo-remove and a re-add under the same key keep it; a re-add under another key
 * starts at 0, since that key never signed anything we read. Never lowered. */
static int floor_name(const char *id, const char *fp, char *out, size_t n) {
    return snprintf(out, n, "%s.%s", id, fp) >= (int)n ? -1 : 0;
}
/* a strict "<digits>\n" (or without the newline) from a regular file under at, never through a link → ts, or 0 */
static long long ts_file_at(int at, const char *name) {
    int fd = openat(at, name, O_RDONLY | O_CLOEXEC | O_NOFOLLOW | O_NONBLOCK);
    if (fd < 0) return 0;
    struct stat sb;
    char b[32];
    ssize_t got = -1;
    if (!fstat(fd, &sb) && S_ISREG(sb.st_mode) && sb.st_size < (off_t)sizeof b) got = pread(fd, b, sizeof b - 1, 0);
    close(fd);
    if (got <= 0) return 0;
    b[got] = 0;
    if (b[got - 1] == '\n') b[--got] = 0;
    if (!got || got > 19) return 0;
    long long ts = 0;
    for (ssize_t i = 0; i < got; i++) {
        if (b[i] < '0' || b[i] > '9' || ts > (LLONG_MAX - (b[i] - '0')) / 10) return 0;
        ts = ts * 10 + (b[i] - '0');
    }
    return ts;
}
static long long floor_load(const char *id, const char *fp) {
    char d[PATH_MAX], name[128];
    if (floor_name(id, fp, name, sizeof name)) return 0;
    snprintf(d, sizeof d, "%s/floors", O.root);
    int dfd = open(d, O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
    if (dfd < 0) return 0;
    long long ts = ts_file_at(dfd, name);
    close(dfd);
    return ts;
}
/* raises the mark to ts (never lowers it) → 0, or -1 when it couldn't be written */
static int floor_raise(const char *id, const char *fp, long long ts) {
    if (ts <= 0 || ts <= floor_load(id, fp)) return 0;
    char d[PATH_MAX], name[128], tmp[160];
    if (floor_name(id, fp, name, sizeof name)) return -1;
    snprintf(d, sizeof d, "%s/floors", O.root);
    snprintf(tmp, sizeof tmp, "%s.tmp", name);
    mkdir(d, 0700);
    int dfd = open(d, O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
    if (dfd < 0) return -1;
    unlinkat(dfd, tmp, 0);
    int fd = openat(dfd, tmp, O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC | O_NOFOLLOW, 0600);
    if (fd < 0) { close(dfd); return -1; }
    char b[32];
    int n = snprintf(b, sizeof b, "%lld\n", ts);
    int rc = write(fd, b, (size_t)n) == n ? 0 : -1;
    if (fsync(fd)) rc = -1;
    if (close(fd)) rc = -1;
    if (!rc && renameat(dfd, tmp, dfd, name)) rc = -1;
    if (rc) unlinkat(dfd, tmp, 0);
    close(dfd);
    return rc;
}

typedef struct { long long ts; char sha[65]; } RepoState;

/* what an older store kept in the flat layout (repos/<id>/state and entry.jar), counted only when that entry.jar
 * still verifies under the key pinned now (the sandboxed helper, --entry): → 0 and the larger of the old state's
 * timestamp and the entry's, with the entry's index SHA-256; -1 when there is none or it isn't this key's (a link,
 * not a regular file, over the size cap, unparseable, another key: all ignored, and the floor then starts from what
 * floors/ holds); -2 (why set) when a flat entry.jar is there but the helper gave no verdict on it (missing, killed,
 * out of resources): the caller then forgets nothing, so the floor is never lost to a helper that couldn't run */
static int flat_state(const Repo *r, RepoState *s, char *why, size_t why_n) {
    char base[PATH_MAX];
    memset(s, 0, sizeof *s);
    repo_base(r->id, base, sizeof base);
    int bd = open(base, O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
    if (bd < 0) return -1;
    long long old = 0;
    int sf = openat(bd, "state", O_RDONLY | O_CLOEXEC | O_NOFOLLOW | O_NONBLOCK);
    if (sf >= 0) {
        struct stat sb;
        char line[256];
        if (!fstat(sf, &sb) && S_ISREG(sb.st_mode) && sb.st_size < (off_t)sizeof line) {
            ssize_t got = pread(sf, line, sizeof line - 1, 0);
            if (got > 0) {
                line[got] = 0;
                char sha[65];
                long long ts;
                if (sscanf(line, "%lld %64s", &ts, sha) == 2 && ts > 0 && fd_hex64_ok(sha)) old = ts;
            }
        }
        close(sf);
    }
    int jf = openat(bd, "entry.jar", O_RDONLY | O_CLOEXEC | O_NOFOLLOW | O_NONBLOCK);
    close(bd);
    if (jf < 0) return -1;
    struct stat jb;
    if (fstat(jf, &jb) || !S_ISREG(jb.st_mode) || jb.st_size > (1 << 20)) { close(jf); return -1; }
    char *args[] = { "lordos-bridge-fdroid", "--entry", (char *)r->fp, NULL };
    char *out = NULL;
    size_t n = 0;
    helper_exit = -1;
    int rc = helper(args, jf, -1, &out, &n, why, why_n);
    close(jf);
    /* the helper's own refusals: 3 the input (over the cap), 5 the jar (signature, another key), 6 entry.json */
    if (rc) return helper_exit == 3 || helper_exit == 5 || helper_exit == 6 ? -1 : -2;
    FdLine *l = malloc(sizeof *l);
    if (!l) { free(out); snprintf(why, why_n, "out of memory"); return -2; }
    int ok = n >= 2 && out[n - 1] == '\n' && !fdline_parse(out, n - 1, l) && l->type == 'N' && !strcmp(l->f[0], r->fp);
    if (!ok) snprintf(why, why_n, "the helper's entry answer is malformed");
    if (ok) {
        long long ets = atoll(l->f[1]);
        s->ts = ets > old ? ets : old;
        memcpy(s->sha, l->f[3], 65);
    }
    free(l);
    free(out);
    if (!ok) return -2;
    return s->ts > 0 ? 0 : -1;
}

/* before anything kept for r->id is forgotten: the floor it held under the pinned key goes into floors/, from the
 * flat layout (flat: already read by flat_state, or NULL to read it here) and from repos/<id>/<fp>/state → 0, or -1
 * (why set) when the flat entry.jar couldn't be checked or floors/ couldn't be written: then nothing may be forgotten */
static int floor_keep(const Repo *r, const RepoState *flat, char *why, size_t why_n) {
    RepoState fs;
    long long hi = 0;
    if (flat) hi = flat->ts;
    else {
        int f = flat_state(r, &fs, why, why_n);
        if (f == -2) return -1;
        if (!f) hi = fs.ts;
    }
    char p[PATH_MAX];
    if (snprintf(p, sizeof p, "%s/repos/%s/%s", O.root, r->id, r->fp) < (int)sizeof p) {
        int dfd = open(p, O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
        if (dfd >= 0) {
            int sf = openat(dfd, "state", O_RDONLY | O_CLOEXEC | O_NOFOLLOW | O_NONBLOCK);
            close(dfd);
            if (sf >= 0) {
                struct stat sb;
                char line[256];
                if (!fstat(sf, &sb) && S_ISREG(sb.st_mode) && sb.st_size < (off_t)sizeof line) {
                    ssize_t got = pread(sf, line, sizeof line - 1, 0);
                    long long ts;
                    if (got > 0) { line[got] = 0; if (sscanf(line, "%lld", &ts) == 1 && ts > hi) hi = ts; }
                }
                close(sf);
            }
        }
    }
    if (hi > 0 && floor_raise(r->id, r->fp, hi)) { snprintf(why, why_n, "can't record the anti-replay floor"); return -1; }
    return 0;
}


static void state_load(const Repo *r, RepoState *s) {
    char p[PATH_MAX], line[256];
    repo_dir(r, p, sizeof p);
    strncat(p, "/state", sizeof p - strlen(p) - 1);
    memset(s, 0, sizeof *s);
    FILE *f = fopen(p, "r");
    if (f && fgets(line, sizeof line, f)) {
        char sha[65];
        long long ts;
        if (sscanf(line, "%lld %64s", &ts, sha) == 2 && fd_hex64_ok(sha)) { s->ts = ts; memcpy(s->sha, sha, 65); }
    }
    if (f) fclose(f);
}
static void state_save(const Repo *r, const RepoState *s) {
    char p[PATH_MAX];
    repo_dir(r, p, sizeof p);
    strncat(p, "/state", sizeof p - strlen(p) - 1);
    FILE *f = fopen(p, "w");
    if (f) { fprintf(f, "%lld %s\n", s->ts, s->sha); fclose(f); }
}

/* the helper over the cached entry.jar + index-v2.json → catalog-<lang>.lines, every line checked again here */
static int build_catalog(const Repo *r, char *why, size_t why_n) {
    char dir[PATH_MAX], jp[PATH_MAX + 16], ip[PATH_MAX + 16], cp[PATH_MAX + 32], tmp[PATH_MAX + 40];
    repo_dir(r, dir, sizeof dir);
    snprintf(jp, sizeof jp, "%s/entry.jar", dir);
    snprintf(ip, sizeof ip, "%s/index-v2.json", dir);
    snprintf(cp, sizeof cp, "%s/catalog-%s.lines", dir, O.lang);
    snprintf(tmp, sizeof tmp, "%s.tmp", cp);
    int jf = open(jp, O_RDONLY | O_CLOEXEC | O_NOFOLLOW), xf = open(ip, O_RDONLY | O_CLOEXEC | O_NOFOLLOW);
    if (jf < 0 || xf < 0) { if (jf >= 0) close(jf); if (xf >= 0) close(xf); snprintf(why, why_n, "%s has never been fetched", r->id); return -1; }
    char *args[] = { "lordos-bridge-fdroid", (char *)r->fp, O.lang, NULL };
    char *out;
    size_t n;
    int rc = helper(args, jf, xf, &out, &n, why, why_n);
    close(jf);
    close(xf);
    if (rc) return -1;
    /* check every line; the last must be E with the pinned key */
    FdLine *l = malloc(sizeof *l);
    size_t i = 0;
    long lines = 0;
    int ended = 0;
    while (i < n) {
        char *e = memchr(out + i, '\n', n - i);
        if (!e) break;
        if (ended || fdline_parse(out + i, (size_t)(e - (out + i)), l)) {
            snprintf(why, why_n, "the helper wrote a bad line %ld", lines + 1);
            free(l); free(out);
            return -1;
        }
        if (l->type == 'E') {
            if (strcmp(l->f[0], r->fp)) { snprintf(why, why_n, "the helper names another key"); free(l); free(out); return -1; }
            ended = 1;
        }
        lines++;
        i = (size_t)(e - out) + 1;
    }
    free(l);
    if (!ended || i != n) { free(out); snprintf(why, why_n, "the helper's output is incomplete"); return -1; }
    FILE *f = fopen(tmp, "w");
    if (!f || fwrite(out, 1, n, f) != n) { if (f) fclose(f); free(out); snprintf(why, why_n, "can't write the catalog"); return -1; }
    free(out);
    if (fclose(f) || rename(tmp, cp)) { snprintf(why, why_n, "can't write the catalog"); return -1; }
    return 0;
}

typedef struct { int changed; long long ts; char sha[65]; long long size; } RefreshInfo;

static int refresh_repo(const Repo *r, RefreshInfo *ri, char *why, size_t why_n) {
    char dir[PATH_MAX], jnew[PATH_MAX + 16], jcur[PATH_MAX + 16], inew[PATH_MAX + 24], icur[PATH_MAX + 24];
    repo_dir(r, dir, sizeof dir);
    /* the old flat layout's floor is carried over when its entry.jar verifies under the key pinned now (and so is
     * the pinned key's own); then state read under another key (or the old flat layout) goes */
    RepoState fs;
    char fwhy[300];
    int fr = flat_state(r, &fs, fwhy, sizeof fwhy), flat = !fr;
    if (fr == -2) { snprintf(why, why_n, "can't check the earlier version's entry.jar, kept for now: %s", fwhy); return -1; }
    if (floor_keep(r, flat ? &fs : NULL, why, why_n)) return -1;
    mkdirs(dir);
    if (flat) {
        RepoState cur;
        state_load(r, &cur);
        if (fs.ts > cur.ts) state_save(r, &fs);
    }
    repo_forget(r->id, r->fp);
    snprintf(jnew, sizeof jnew, "%s/entry.jar.new", dir);
    snprintf(jcur, sizeof jcur, "%s/entry.jar", dir);
    snprintf(inew, sizeof inew, "%s/index-v2.json.new", dir);
    snprintf(icur, sizeof icur, "%s/index-v2.json", dir);
    memset(ri, 0, sizeof *ri);
    if (fetch(r, "/entry.jar", jnew, 1 << 20, why, why_n)) return -1;
    int jf = open(jnew, O_RDONLY | O_CLOEXEC);
    char *args[] = { "lordos-bridge-fdroid", "--entry", (char *)r->fp, NULL };
    char *out;
    size_t n;
    int rc = helper(args, jf, -1, &out, &n, why, why_n);
    close(jf);
    if (rc) { unlink(jnew); return -1; }
    FdLine *l = malloc(sizeof *l);
    if (n < 2 || out[n - 1] != '\n' || fdline_parse(out, n - 1, l) || l->type != 'N' || strcmp(l->f[0], r->fp)) {
        free(l); free(out); unlink(jnew);
        snprintf(why, why_n, "the helper's entry answer is malformed");
        return -1;
    }
    ri->ts = atoll(l->f[1]);
    memcpy(ri->sha, l->f[3], 65);
    ri->size = atoll(l->f[4]);
    free(l);
    free(out);
    RepoState st;
    state_load(r, &st);
    /* no going back in time: an older signed entry than the newest this id read under this key is a replay (the
     * floor in floors/ survives repo-remove, so a re-add under the same key doesn't start over) */
    long long floor = floor_load(r->id, r->fp);
    if (st.ts > floor) floor = st.ts;
    if (floor && ri->ts < floor) { unlink(jnew); snprintf(why, why_n, "the repository's entry is older than the one already read (replay?)"); return -1; }
    if (floor_raise(r->id, r->fp, ri->ts)) { unlink(jnew); snprintf(why, why_n, "can't record the anti-replay floor"); return -1; }
    char hex[65];
    long long got = 0;
    if (strcmp(st.sha, ri->sha) || sha256_file(icur, hex, &got) || strcmp(hex, ri->sha)) {
        if (fetch_verified(r, "/index-v2.json", ri->sha, ri->size, inew, why, why_n)) { unlink(jnew); return -1; }
        if (rename(inew, icur)) { unlink(jnew); snprintf(why, why_n, "rename failed"); return -1; }
        ri->changed = 1;
    }
    if (rename(jnew, jcur)) { snprintf(why, why_n, "rename failed"); return -1; }
    /* the catalog for every language already built goes stale; rebuild this one now */
    if (build_catalog(r, why, why_n)) return -1;
    st.ts = ri->ts;
    memcpy(st.sha, ri->sha, 65);
    state_save(r, &st);
    return 0;
}

/* ---- the catalog in memory ---- */

typedef struct {
    long long code, minsdk, target, size, added;
    char *name, *abis, *path, *sha, *anti, *signer, *perms;
    int beta;
} Ver;
typedef struct { char *path, *sha; long long size; } Shot;
typedef struct {
    int repo;
    char *pkg, *name, *summary, *icon, *iconsha, *cats, *license, *author, *src, *web, *desc;
    long long iconsize, added, updated;
    Shot shots[FD_SHOTS_MAX];
    int nshots, nv;
    Ver v[FD_VERSIONS_MAX];
} App;
typedef struct { int repo; char *id, *name; } Cat;

static App *A;
static int nA, capA;
static Cat *C;
static int nC, capC;
static struct { char name[129], icon[256], iconsha[65]; long long iconsize, ts, packages; int loaded; } RS[REPOS_MAX];

static char *sdup(const char *s) { char *d = strdup(s); if (!d) fail("oom", "out of memory"); return d; }

/* 1 when the catalog file's last line is an E line naming fp (build_catalog writes it last, after every other) */
static int catalog_bound(const char *cp, const char *fp) {
    int fd = open(cp, O_RDONLY | O_CLOEXEC | O_NOFOLLOW);
    if (fd < 0) return 0;
    struct stat st;
    char *buf = malloc(FD_LINE_MAX + 4);
    FdLine *l = malloc(sizeof *l);
    int ok = 0;
    if (buf && l && !fstat(fd, &st) && S_ISREG(st.st_mode) && st.st_size >= 2) {
        off_t want = st.st_size < FD_LINE_MAX + 2 ? st.st_size : FD_LINE_MAX + 2;
        ssize_t got = pread(fd, buf, (size_t)want, st.st_size - want);
        if (got == want && buf[got - 1] == '\n') {
            ssize_t b = got - 1;
            while (b > 0 && buf[b - 1] != '\n') b--;
            if ((b > 0 || want == st.st_size) && !fdline_parse(buf + b, (size_t)(got - 1 - b), l) && l->type == 'E' &&
                !strcmp(l->f[0], fp))
                ok = 1;
        }
    }
    free(buf);
    free(l);
    close(fd);
    return ok;
}

static void load_repo(int ri) {
    Repo *r = &R[ri];
    char dir[PATH_MAX], cp[PATH_MAX + 32], why[300];
    repo_dir(r, dir, sizeof dir);
    snprintf(cp, sizeof cp, "%s/catalog-%s.lines", dir, O.lang);
    if (access(cp, R_OK) && build_catalog(r, why, sizeof why)) return;   /* never fetched: the repo is just empty */
    /* only a catalog whose final E line names the key pinned now; otherwise rebuild it from the cached, signed
     * entry (the helper checks it against the pinned key again) or show the repo empty */
    if (!catalog_bound(cp, r->fp) && (build_catalog(r, why, sizeof why) || !catalog_bound(cp, r->fp))) return;
    FILE *f = fopen(cp, "r");
    if (!f) return;
    FdLine *l = malloc(sizeof *l);
    char *line = malloc(FD_LINE_MAX + 4);
    App *cur = NULL;
    while (fgets(line, FD_LINE_MAX + 4, f)) {
        size_t n = strcspn(line, "\n");
        line[n] = 0;
        if (fdline_parse(line, n, l)) continue;           /* checked again; a bad line is skipped */
        char **x = l->f;
        switch (l->type) {
        case 'R':
            snprintf(RS[ri].name, sizeof RS[ri].name, "%s", x[0]);
            RS[ri].ts = atoll(x[1]);
            RS[ri].packages = atoll(x[2]);
            snprintf(RS[ri].icon, sizeof RS[ri].icon, "%s", x[3]);
            snprintf(RS[ri].iconsha, sizeof RS[ri].iconsha, "%s", x[4]);
            RS[ri].iconsize = atoll(x[5]);
            RS[ri].loaded = 1;
            break;
        case 'C':
            if (nC == capC) { capC = capC ? capC * 2 : 64; C = realloc(C, sizeof *C * (size_t)capC); if (!C) fail("oom", "oom"); }
            C[nC].repo = ri; C[nC].id = sdup(x[0]); C[nC].name = sdup(x[1]); nC++;
            break;
        case 'A':
            if (nA == capA) { capA = capA ? capA * 2 : 1024; A = realloc(A, sizeof *A * (size_t)capA); if (!A) fail("oom", "oom"); }
            cur = &A[nA++];
            memset(cur, 0, sizeof *cur);
            cur->repo = ri;
            cur->pkg = sdup(x[0]); cur->name = sdup(x[1]); cur->summary = sdup(x[2]); cur->icon = sdup(x[3]); cur->iconsha = sdup(x[4]);
            cur->iconsize = atoll(x[5]); cur->cats = sdup(x[6]); cur->license = sdup(x[7]); cur->author = sdup(x[8]);
            cur->added = atoll(x[9]); cur->updated = atoll(x[10]); cur->src = sdup(x[11]); cur->web = sdup(x[12]);
            cur->desc = sdup("");
            break;
        case 'D':
            if (cur && !strcmp(cur->pkg, x[0])) { free(cur->desc); cur->desc = sdup(x[1]); }
            break;
        case 'S':
            if (cur && !strcmp(cur->pkg, x[0]) && cur->nshots < FD_SHOTS_MAX) {
                Shot *s = &cur->shots[cur->nshots++];
                s->path = sdup(x[2]); s->sha = sdup(x[3]); s->size = atoll(x[4]);
            }
            break;
        case 'V':
            if (cur && !strcmp(cur->pkg, x[0]) && cur->nv < FD_VERSIONS_MAX) {
                Ver *v = &cur->v[cur->nv++];
                v->code = atoll(x[1]); v->name = sdup(x[2]); v->minsdk = atoll(x[3]); v->target = atoll(x[4]); v->abis = sdup(x[5]);
                v->path = sdup(x[6]); v->sha = sdup(x[7]); v->size = atoll(x[8]); v->added = atoll(x[9]); v->anti = sdup(x[10]);
                v->beta = x[11][0] == '1'; v->signer = sdup(x[12]); v->perms = sdup(x[13]);
            }
            break;
        }
    }
    free(l);
    free(line);
    fclose(f);
}

static void load_all(void) {
    for (int i = 0; i < nR; i++) {
        if (!R[i].enabled) continue;
        if (O.repo[0] && strcmp(O.repo, R[i].id)) continue;
        load_repo(i);
    }
}

/* ---- compatibility ---- */

static int has_abi(const char *abis, const char *a) {
    char probe[FD_LIST_MAX + 3], item[40];
    snprintf(probe, sizeof probe, ",%s,", abis);
    snprintf(item, sizeof item, ",%s,", a);
    return strstr(probe, item) != NULL;
}

/* "too-big" (an APK over APK_MAX), "native", "translation" (runs with the chosen ARM translation profile), "needs-translation" (would run with one),
 * "wont-run" (no ABI this computer can run), "too-new" (needs a newer Android than the container's) */
static const char *compat(const Ver *v) {
    if (v->size > APK_MAX) return "too-big";          /* never offered, never downloaded */
    if (v->minsdk > O.sdk) return "too-new";
    const char *a = v->abis;
    if (!a[0]) return "native";                       /* no native code: Java/Kotlin only */
    if (!strcmp(O.arch, "x86_64")) {
        if (has_abi(a, "x86_64") || has_abi(a, "x86")) return "native";
        if (has_abi(a, "arm64-v8a") || has_abi(a, "armeabi-v7a") || has_abi(a, "armeabi"))
            return strcmp(O.translation, "none") ? "translation" : "needs-translation";
        return "wont-run";
    }
    /* arm64 (Raspberry Pi 5): AArch32 code still runs on the Cortex-A76 when the image carries 32-bit libraries */
    if (has_abi(a, "arm64-v8a") || has_abi(a, "armeabi-v7a") || has_abi(a, "armeabi")) return "native";
    return "wont-run";
}
static int runnable(const char *c) { return !strcmp(c, "native") || !strcmp(c, "translation"); }

/* the version to offer: the newest that runs here, stable unless --beta */
static const Ver *suggested(const App *a) {
    for (int pass = 0; pass < 2; pass++) {
        for (int i = 0; i < a->nv; i++) {
            if (a->v[i].beta && !O.beta) continue;
            const char *c = compat(&a->v[i]);
            if (pass == 0 ? runnable(c) : 1) return &a->v[i];
        }
    }
    return a->nv ? &a->v[0] : NULL;
}

/* notes a store shows on an app's card (docs/ANDROID.md §4) */
static const char *note_of(const App *a) {
    if (!strcmp(a->pkg, "com.aurora.store")) return "aurora-tos";
    return NULL;
}

/* ---- JSON out ---- */

static void out_file(const Repo *r, const char *path, const char *sha, long long size) {
    if (!path || !path[0]) { printf("null"); return; }
    char url[1024];
    url_of(r, path, url, sizeof url);
    printf("{\"path\":"); jw_str(stdout, path);
    printf(",\"url\":"); jw_str(stdout, url);
    printf(",\"sha256\":"); jw_str(stdout, sha);
    printf(",\"size\":%lld}", size);
}

static void out_version(const Ver *v) {
    printf("{\"versionCode\":%lld,\"versionName\":", v->code); jw_str(stdout, v->name);
    printf(",\"minSdk\":%lld,\"targetSdk\":%lld,\"abis\":", v->minsdk, v->target); jw_list(stdout, v->abis);
    printf(",\"compat\":"); jw_str(stdout, compat(v));
    printf(",\"size\":%lld,\"sha256\":", v->size); jw_str(stdout, v->sha);
    printf(",\"added\":%lld,\"antiFeatures\":", v->added); jw_list(stdout, v->anti);
    printf(",\"beta\":%s,\"signer\":", v->beta ? "true" : "false"); jw_str(stdout, v->signer);
    printf(",\"permissions\":"); jw_list(stdout, v->perms);
    printf("}");
}

static void out_app(const App *a, int full) {
    const Repo *r = &R[a->repo];
    const Ver *s = suggested(a);
    printf("{\"id\":"); jw_str(stdout, a->pkg);
    printf(",\"repo\":"); jw_str(stdout, r->id);
    printf(",\"name\":"); jw_str(stdout, a->name);
    printf(",\"summary\":"); jw_str(stdout, a->summary);
    printf(",\"icon\":"); out_file(r, a->icon, a->iconsha, a->iconsize);
    printf(",\"categories\":"); jw_list(stdout, a->cats);
    printf(",\"license\":"); jw_str(stdout, a->license);
    printf(",\"author\":"); jw_str(stdout, a->author);
    printf(",\"added\":%lld,\"updated\":%lld", a->added, a->updated);
    printf(",\"compat\":"); jw_str(stdout, s ? compat(s) : "wont-run");
    printf(",\"version\":"); if (s) jw_str(stdout, s->name); else printf("null");
    printf(",\"versionCode\":%lld", s ? s->code : 0);
    printf(",\"size\":%lld", s ? s->size : 0);
    printf(",\"antiFeatures\":"); jw_list(stdout, s ? s->anti : "");
    const char *note = note_of(a);
    printf(",\"note\":"); if (note) jw_str(stdout, note); else printf("null");
    if (full) {
        printf(",\"description\":"); jw_str(stdout, a->desc);
        printf(",\"sourceCode\":"); jw_str(stdout, a->src);
        printf(",\"webSite\":"); jw_str(stdout, a->web);
        printf(",\"screenshots\":[");
        for (int i = 0; i < a->nshots; i++) { if (i) printf(","); out_file(r, a->shots[i].path, a->shots[i].sha, a->shots[i].size); }
        printf("],\"versions\":[");
        for (int i = 0; i < a->nv; i++) { if (i) printf(","); out_version(&a->v[i]); }
        printf("]");
    }
    printf("}");
}

/* ---- search ---- */

static int ci_find(const char *hay, const char *needle) {     /* ASCII case-insensitive; → position or -1 */
    size_t n = strlen(needle);
    for (size_t i = 0; hay[i]; i++) if (!strncasecmp(hay + i, needle, n)) return (int)i;
    return -1;
}

typedef struct { int idx, score; } Hit;
static int hit_cmp(const void *x, const void *y) {
    const Hit *a = x, *b = y;
    if (a->score != b->score) return b->score - a->score;
    if (A[a->idx].updated != A[b->idx].updated) return A[b->idx].updated > A[a->idx].updated ? 1 : -1;
    return strcmp(A[a->idx].pkg, A[b->idx].pkg);
}

static int in_category(const App *a) {
    return !O.category[0] || has_abi(a->cats, O.category);   /* same comma-list membership test */
}

static void list_or_search(const char *q) {
    Hit *h = malloc(sizeof *h * (size_t)(nA ? nA : 1));
    int nh = 0;
    for (int i = 0; i < nA; i++) {
        const App *a = &A[i];
        if (!in_category(a)) continue;
        int score = 1;
        if (q) {
            int p;
            if (!strcasecmp(a->name, q)) score = 100;
            else if ((p = ci_find(a->name, q)) == 0) score = 80;
            else if (p > 0) score = 60;
            else if (ci_find(a->pkg, q) >= 0) score = 40;
            else if (ci_find(a->summary, q) >= 0) score = 20;
            else if (ci_find(a->desc, q) >= 0) score = 5;
            else continue;
        }
        h[nh].idx = i;
        h[nh].score = score;
        nh++;
    }
    qsort(h, (size_t)nh, sizeof *h, hit_cmp);
    printf("{\"ok\":true,\"total\":%d,\"offset\":%d,\"apps\":[", nh, O.offset);
    int shown = 0;
    for (int i = O.offset; i < nh && shown < O.limit; i++, shown++) {
        if (shown) printf(",");
        out_app(&A[h[i].idx], 0);
    }
    printf("]}\n");
    free(h);
}

static App *find_app(const char *pkg) {
    for (int i = 0; i < nA; i++) if (!strcmp(A[i].pkg, pkg)) return &A[i];   /* repos in order: F-Droid first */
    return NULL;
}

static const Ver *pick_version(const App *a) {
    if (O.version >= 0) {
        for (int i = 0; i < a->nv; i++) if (a->v[i].code == O.version) return &a->v[i];
        fail("no-version", "%s has no version %lld in the index", a->pkg, O.version);
    }
    const Ver *v = suggested(a);
    if (!v) fail("no-version", "%s has no version", a->pkg);
    return v;
}

/* the verified APK in the cache */
static void apk_get(const App *a, const Ver *v, char *dest, size_t n) {
    char dir[PATH_MAX], why[400];
    if (v->size <= 0 || v->size > APK_MAX) fail("too-big", "%s %s is %lld bytes, over the %lld-byte cap", a->pkg, v->name, v->size, APK_MAX);
    snprintf(dir, sizeof dir, "%s/apk", O.root);
    mkdirs(dir);
    snprintf(dest, n, "%s/%s.apk", dir, v->sha);
    if (fetch_verified(&R[a->repo], v->path, v->sha, v->size, dest, why, sizeof why)) fail("download", "%s", why);
}

/* ---- installed records ---- */

typedef struct { char pkg[256], repo[33], sha[65]; long long code; } Inst;

static int inst_load(Inst *out, int max) {
    char p[PATH_MAX], line[512];
    snprintf(p, sizeof p, "%s/installed.tsv", O.root);
    FILE *f = fopen(p, "r");
    int n = 0;
    while (f && n < max && fgets(line, sizeof line, f)) {
        Inst x;
        if (sscanf(line, "%255s %32s %lld %64s", x.pkg, x.repo, &x.code, x.sha) == 4 && fd_package_ok(x.pkg)) out[n++] = x;
    }
    if (f) fclose(f);
    return n;
}
static void inst_set(const char *pkg, const char *repo, long long code, const char *sha) {
    static Inst all[4096];
    int n = inst_load(all, 4096);
    char p[PATH_MAX], tmp[PATH_MAX + 8];
    snprintf(p, sizeof p, "%s/installed.tsv", O.root);
    snprintf(tmp, sizeof tmp, "%s.tmp", p);
    FILE *f = fopen(tmp, "w");
    if (!f) return;
    for (int i = 0; i < n; i++) if (strcmp(all[i].pkg, pkg)) fprintf(f, "%s\t%s\t%lld\t%s\n", all[i].pkg, all[i].repo, all[i].code, all[i].sha);
    if (repo) fprintf(f, "%s\t%s\t%lld\t%s\n", pkg, repo, code, sha);
    if (!fclose(f)) rename(tmp, p);
}

typedef struct { int n; } ListCtx;
static void list_cb(void *ud, const char *pkg, long long code) {
    ListCtx *c = ud;
    static Inst rec[4096];
    static int nrec = -1;
    if (nrec < 0) nrec = inst_load(rec, 4096);
    const Inst *mine = NULL;
    for (int i = 0; i < nrec; i++) if (!strcmp(rec[i].pkg, pkg)) mine = &rec[i];
    if (c->n++) printf(",");
    const App *a = find_app(pkg);
    if (code < 0 && mine) code = mine->code;
    printf("{\"id\":"); jw_str(stdout, pkg);
    printf(",\"versionCode\":"); if (code >= 0) printf("%lld", code); else printf("null");
    printf(",\"fromStore\":%s,\"repo\":", mine ? "true" : "false");
    if (mine) jw_str(stdout, mine->repo); else printf("null");
    printf(",\"name\":"); if (a) jw_str(stdout, a->name); else printf("null");
    const Ver *s = a ? suggested(a) : NULL;
    int upd = s && code >= 0 && s->code > code && runnable(compat(s));
    printf(",\"update\":"); if (upd) printf("{\"versionCode\":%lld,\"versionName\":", s->code), jw_str(stdout, s->name), printf("}"); else printf("null");
    printf("}");
}

/* ---- commands ---- */

static void usage(void) {
    fprintf(stderr,
        "lordos-bridge-store [options] <command> [args]\n"
        "commands: stores | repos | repo-add <id> <https address> <fingerprint> [name] | repo-enable <id> on|off |\n"
        "          repo-remove <id> | refresh [<id>] | categories | list | search <text> | show <package> |\n"
        "          asset <repo> <path> | download <package> | install <package> | remove <package> | installed | updates\n"
        "options:  --root DIR  --lang es-AR  --arch x86_64|arm64  --sdk 33  --translation none|general|games  --beta\n"
        "          --offline DIR  --backend stub|waydroid|adb|lord-droid  --adb-serial S  --repo ID  --category C\n"
        "          --version CODE  --offset N  --limit N\n");
    exit(2);
}

static const DroidBackend *backend(DroidCtx *ctx) {
    const DroidBackend *b = droid_backend(O.backend);
    if (!b) fail("backend", "unknown backend %s", O.backend);
    ctx->root = O.root;
    ctx->adb_serial = O.adb_serial;
    return b;
}

int main(int argc, char **argv) {
    /* defaults */
    const char *home = getenv("HOME"), *xdg = getenv("XDG_CACHE_HOME");
    if (xdg && xdg[0] == '/') snprintf(O.root, sizeof O.root, "%s/lordos-bridge/store", xdg);
    else snprintf(O.root, sizeof O.root, "%s/.cache/lordos-bridge/store", home ? home : "/tmp");
    snprintf(O.lang, sizeof O.lang, "en-US");
    const char *lg = getenv("LANG");
    if (lg && strlen(lg) >= 2 && strlen(lg) < 12) {
        snprintf(O.lang, sizeof O.lang, "%.*s", (int)strcspn(lg, ".@"), lg);
        for (char *c = O.lang; *c; c++) if (*c == '_') *c = '-';
    }
#if defined(__aarch64__)
    snprintf(O.arch, sizeof O.arch, "arm64");
#else
    snprintf(O.arch, sizeof O.arch, "x86_64");
#endif
    O.sdk = ANDROID_SDK_DEFAULT;
    snprintf(O.translation, sizeof O.translation, "none");
    snprintf(O.backend, sizeof O.backend, "stub");
    O.version = -1;
    O.limit = 50;
    {
        char self[PATH_MAX];
        ssize_t n = readlink("/proc/self/exe", self, sizeof self - 1);
        if (n <= 0) fail("self", "can't find this program");
        self[n] = 0;
        char *s = strrchr(self, '/');
        if (s) *s = 0;
        snprintf(O.self_dir, sizeof O.self_dir, "%s", self);
    }
    int i = 1;
    for (; i < argc && !strncmp(argv[i], "--", 2); i++) {
        const char *o = argv[i];
        const char *v = i + 1 < argc ? argv[i + 1] : NULL;
#define TAKE(buf) do { if (!v || strlen(v) >= sizeof(buf)) usage(); snprintf(buf, sizeof(buf), "%s", v); i++; } while (0)
        if (!strcmp(o, "--root")) TAKE(O.root);
        else if (!strcmp(o, "--lang")) TAKE(O.lang);
        else if (!strcmp(o, "--arch")) TAKE(O.arch);
        else if (!strcmp(o, "--sdk")) { if (!v) usage(); O.sdk = atoi(v); i++; }
        else if (!strcmp(o, "--translation")) TAKE(O.translation);
        else if (!strcmp(o, "--beta")) O.beta = 1;
        else if (!strcmp(o, "--offline")) TAKE(O.offline);
        else if (!strcmp(o, "--backend")) TAKE(O.backend);
        else if (!strcmp(o, "--adb-serial")) TAKE(O.adb_serial);
        else if (!strcmp(o, "--repo")) TAKE(O.repo);
        else if (!strcmp(o, "--category")) TAKE(O.category);
        else if (!strcmp(o, "--version")) { if (!v) usage(); O.version = atoll(v); i++; }
        else if (!strcmp(o, "--offset")) { if (!v) usage(); O.offset = atoi(v); i++; }
        else if (!strcmp(o, "--limit")) { if (!v) usage(); O.limit = atoi(v); i++; }
        else usage();
    }
    if (i >= argc) usage();
    if (O.root[0] != '/') fail("usage", "--root must be absolute");
    if (strcmp(O.arch, "x86_64") && strcmp(O.arch, "arm64")) fail("usage", "--arch x86_64 or arm64");
    if (strcmp(O.translation, "none") && strcmp(O.translation, "general") && strcmp(O.translation, "games")) fail("usage", "--translation none, general or games");
    if (O.sdk < 1 || O.sdk > 99 || O.offset < 0 || O.limit < 1 || O.limit > 1000) fail("usage", "a number out of range");
    {
        int ok = O.lang[0] != 0;
        for (char *c = O.lang; *c; c++) if (!((*c >= 'a' && *c <= 'z') || (*c >= 'A' && *c <= 'Z') || *c == '-')) ok = 0;
        if (!ok) snprintf(O.lang, sizeof O.lang, "en-US");
    }
    mkdirs(O.root);
    repos_load();
    const char *cmd = argv[i++];
    int nargs = argc - i;
    char **args = argv + i;
    char why[512] = "";

    if (!strcmp(cmd, "repos")) {
        printf("{\"ok\":true,\"repos\":[");
        for (int k = 0; k < nR; k++) {
            RepoState st;
            state_load(&R[k], &st);
            if (k) printf(",");
            printf("{\"id\":"); jw_str(stdout, R[k].id);
            printf(",\"name\":"); jw_str(stdout, R[k].name);
            printf(",\"address\":"); jw_str(stdout, R[k].address);
            printf(",\"fingerprint\":"); jw_str(stdout, R[k].fp);
            printf(",\"enabled\":%s,\"builtin\":%s,\"timestamp\":%lld}", R[k].enabled ? "true" : "false", R[k].builtin ? "true" : "false", st.ts);
        }
        printf("]}\n");
        return 0;
    }
    if (!strcmp(cmd, "stores")) {
        /* the stores list of Settings → Android → Stores (docs/ANDROID.md §4): the F-Droid-format repos, then the
         * stores that are apps of their own */
        printf("{\"ok\":true,\"stores\":[");
        for (int k = 0; k < nR; k++) {
            if (k) printf(",");
            printf("{\"id\":"); jw_str(stdout, R[k].id);
            printf(",\"kind\":\"fdroid-repo\",\"name\":"); jw_str(stdout, R[k].name);
            printf(",\"enabled\":%s,\"native\":true}", R[k].enabled ? "true" : "false");
        }
        printf(",{\"id\":\"google-play\",\"kind\":\"window\",\"name\":\"Google Play\",\"package\":\"com.android.vending\","
               "\"native\":false,\"requires\":\"gapps-image\",\"note\":\"google-play\"}");
        printf(",{\"id\":\"aurora\",\"kind\":\"app\",\"name\":\"Aurora Store\",\"package\":\"com.aurora.store\",\"repo\":\"fdroid\","
               "\"native\":false,\"featured\":false,\"note\":\"aurora-tos\"}");
        printf(",{\"id\":\"lordos\",\"kind\":\"fdroid-repo\",\"name\":\"LordOS\",\"native\":true,\"available\":false,\"note\":\"later\"}");
        printf("]}\n");
        return 0;
    }
    if (!strcmp(cmd, "repo-add")) {
        if (nargs < 3) usage();
        if (!id_ok(args[0])) fail("usage", "a repo id is 1 to 32 of a-z 0-9 -");
        if (!address_ok(args[1])) fail("usage", "the address must be https://host/path without a query, user or trailing /");
        char fp[65];
        size_t fl = 0;
        for (const char *c = args[2]; *c && fl < 64; c++) if (*c != ':' && *c != ' ') fp[fl++] = (char)(*c >= 'A' && *c <= 'F' ? *c + 32 : *c);
        fp[fl] = 0;
        if (!fd_hex64_ok(fp)) fail("usage", "the fingerprint is the SHA-256 of the repository's signing certificate (64 hex)");
        if (repo_find(args[0])) fail("exists", "%s is already there", args[0]);
        if (nR >= REPOS_MAX) fail("full", "at most %d repositories", REPOS_MAX);
        Repo r = { 0 };
        snprintf(r.id, sizeof r.id, "%s", args[0]);
        snprintf(r.address, sizeof r.address, "%s", args[1]);
        snprintf(r.fp, sizeof r.fp, "%s", fp);
        snprintf(r.name, sizeof r.name, "%s", nargs > 3 && strlen(args[3]) <= 128 && fd_utf8_text_ok(args[3], 0) && !strchr(args[3], '\t') ? args[3] : args[0]);
        r.enabled = 1;
        /* leftovers of an earlier r.id: a floor read under this same key is kept in floors/, the rest goes */
        if (floor_keep(&r, NULL, why, sizeof why)) fail("io", "%s: %s", r.id, why);
        if (repo_forget(r.id, NULL)) fail("io", "can't clear what was kept for an earlier %s", r.id);
        R[nR++] = r;
        repos_save();
        printf("{\"ok\":true}\n");
        return 0;
    }
    if (!strcmp(cmd, "repo-enable")) {
        if (nargs != 2) usage();
        Repo *r = repo_find(args[0]);
        if (!r) fail("no-repo", "no repository %s", args[0]);
        r->enabled = !strcmp(args[1], "on");
        repos_save();
        printf("{\"ok\":true}\n");
        return 0;
    }
    if (!strcmp(cmd, "repo-remove")) {
        if (nargs != 1) usage();
        Repo *r = repo_find(args[0]);
        if (!r) fail("no-repo", "no repository %s", args[0]);
        if (r->builtin) fail("builtin", "a built-in repository is turned off, not removed");
        char gone[33];
        snprintf(gone, sizeof gone, "%s", r->id);
        /* its anti-replay floor under this key stays in floors/ (a re-add under the same key keeps it) */
        if (floor_keep(r, NULL, why, sizeof why)) fail("io", "%s: %s", gone, why);
        *r = R[--nR];
        repos_save();
        /* its entry, index, state and catalogs go: a later repo with this id starts with an empty catalog */
        if (repo_forget(gone, NULL)) fail("io", "removed, but can't delete what was kept for %s", gone);
        printf("{\"ok\":true}\n");
        return 0;
    }
    if (!strcmp(cmd, "refresh")) {
        /* {"ok": every repo refreshed, "repos":[{id, ok, changed, timestamp, indexSha256, indexSize | detail}]} */
        char *body = NULL;
        size_t bl = 0;
        FILE *m = open_memstream(&body, &bl);
        if (!m) fail("oom", "out of memory");
        int n = 0, failed = 0;
        for (int k = 0; k < nR; k++) {
            if (nargs ? strcmp(args[0], R[k].id) : !R[k].enabled) continue;
            RefreshInfo ri;
            int rc = refresh_repo(&R[k], &ri, why, sizeof why);
            if (n++) fprintf(m, ",");
            fprintf(m, "{\"id\":"); jw_str(m, R[k].id);
            if (rc) { failed++; fprintf(m, ",\"ok\":false,\"detail\":"); jw_str(m, why); fprintf(m, "}"); continue; }
            fprintf(m, ",\"ok\":true,\"changed\":%s,\"timestamp\":%lld,\"indexSha256\":", ri.changed ? "true" : "false", ri.ts);
            jw_str(m, ri.sha);
            fprintf(m, ",\"indexSize\":%lld}", ri.size);
        }
        fclose(m);
        if (nargs && !n) fail("no-repo", "no repository %s", args[0]);
        printf("{\"ok\":%s,\"failed\":%d,\"repos\":[%s]}\n", failed ? "false" : "true", failed, body);
        free(body);
        return failed ? 1 : 0;
    }

    load_all();

    if (!strcmp(cmd, "categories")) {
        printf("{\"ok\":true,\"categories\":[");
        int n = 0;
        for (int k = 0; k < nC; k++) {
            int count = 0, seen = 0;
            for (int j = 0; j < k; j++) if (!strcmp(C[j].id, C[k].id)) seen = 1;
            if (seen) continue;
            for (int j = 0; j < nA; j++) if (has_abi(A[j].cats, C[k].id)) count++;
            if (!count) continue;
            if (n++) printf(",");
            printf("{\"id\":"); jw_str(stdout, C[k].id);
            printf(",\"name\":"); jw_str(stdout, C[k].name);
            printf(",\"count\":%d}", count);
        }
        printf("]}\n");
        return 0;
    }
    if (!strcmp(cmd, "list")) { list_or_search(NULL); return 0; }
    if (!strcmp(cmd, "search")) {
        if (nargs != 1 || !args[0][0] || strlen(args[0]) > 100) usage();
        list_or_search(args[0]);
        return 0;
    }
    if (!strcmp(cmd, "show")) {
        if (nargs != 1 || !fd_package_ok(args[0])) usage();
        App *a = find_app(args[0]);
        if (!a) fail("no-app", "%s isn't in the enabled repositories", args[0]);
        printf("{\"ok\":true,\"app\":");
        out_app(a, 1);
        printf(",\"alsoIn\":[");
        int n = 0;
        for (int k = 0; k < nA; k++) if (&A[k] != a && !strcmp(A[k].pkg, a->pkg)) { if (n++) printf(","); jw_str(stdout, R[A[k].repo].id); }
        printf("]}\n");
        return 0;
    }
    if (!strcmp(cmd, "asset")) {
        /* only a file the verified index names (the repo's icon, an app's icon or screenshot), checked by hash */
        if (nargs != 2) usage();
        int ri = -1;
        for (int k = 0; k < nR; k++) if (!strcmp(R[k].id, args[0])) ri = k;
        if (ri < 0 || !fd_path_ok(args[1])) fail("usage", "asset <repo> <path from the index>");
        const char *sha = NULL;
        long long size = 0;
        if (RS[ri].loaded && !strcmp(RS[ri].icon, args[1])) { sha = RS[ri].iconsha; size = RS[ri].iconsize; }
        for (int k = 0; k < nA && !sha; k++) {
            if (A[k].repo != ri) continue;
            if (!strcmp(A[k].icon, args[1])) { sha = A[k].iconsha; size = A[k].iconsize; }
            for (int s = 0; s < A[k].nshots && !sha; s++) if (!strcmp(A[k].shots[s].path, args[1])) { sha = A[k].shots[s].sha; size = A[k].shots[s].size; }
        }
        if (!sha) fail("no-asset", "the index doesn't name %s", args[1]);
        if (size > ASSET_MAX) fail("too-big", "over %ld bytes", ASSET_MAX);
        char dir[PATH_MAX], dest[PATH_MAX + 80];
        snprintf(dir, sizeof dir, "%s/assets", O.root);
        mkdirs(dir);
        const char *dot = strrchr(args[1], '.');
        const char *ext = dot && (!strcasecmp(dot, ".png") || !strcasecmp(dot, ".jpg") || !strcasecmp(dot, ".jpeg") || !strcasecmp(dot, ".webp")) ? dot : ".bin";
        snprintf(dest, sizeof dest, "%s/%s%s", dir, sha, ext);
        if (fetch_verified(&R[ri], args[1], sha, size, dest, why, sizeof why)) fail("download", "%s", why);
        printf("{\"ok\":true,\"file\":"); jw_str(stdout, dest);
        printf(",\"sha256\":"); jw_str(stdout, sha);
        printf(",\"size\":%lld}\n", size);
        return 0;
    }
    if (!strcmp(cmd, "download") || !strcmp(cmd, "install")) {
        if (nargs != 1 || !fd_package_ok(args[0])) usage();
        App *a = find_app(args[0]);
        if (!a) fail("no-app", "%s isn't in the enabled repositories", args[0]);
        const Ver *v = pick_version(a);
        const char *c = compat(v);
        if (!strcmp(cmd, "install") && !runnable(c)) fail(c, "%s %s can't run here (%s)", a->pkg, v->name, c);
        char apk[PATH_MAX + 80];
        apk_get(a, v, apk, sizeof apk);
        if (!strcmp(cmd, "install")) {
            DroidCtx ctx;
            const DroidBackend *b = backend(&ctx);
            if (b->install(&ctx, apk, a->pkg, v->code, v->sha, why, sizeof why)) fail("install", "%s", why);
            inst_set(a->pkg, R[a->repo].id, v->code, v->sha);
        }
        printf("{\"ok\":true,\"id\":"); jw_str(stdout, a->pkg);
        printf(",\"repo\":"); jw_str(stdout, R[a->repo].id);
        printf(",\"versionCode\":%lld,\"versionName\":", v->code); jw_str(stdout, v->name);
        printf(",\"compat\":"); jw_str(stdout, c);
        printf(",\"file\":"); jw_str(stdout, apk);
        printf(",\"sha256\":"); jw_str(stdout, v->sha);
        printf(",\"size\":%lld", v->size);
        if (!strcmp(cmd, "install")) { printf(",\"backend\":"); jw_str(stdout, O.backend); }
        printf("}\n");
        return 0;
    }
    if (!strcmp(cmd, "remove")) {
        if (nargs != 1 || !fd_package_ok(args[0])) usage();
        DroidCtx ctx;
        const DroidBackend *b = backend(&ctx);
        if (b->remove(&ctx, args[0], why, sizeof why)) fail("remove", "%s", why);
        inst_set(args[0], NULL, 0, NULL);
        printf("{\"ok\":true}\n");
        return 0;
    }
    if (!strcmp(cmd, "installed") || !strcmp(cmd, "updates")) {
        DroidCtx ctx;
        const DroidBackend *b = backend(&ctx);
        if (!strcmp(cmd, "installed")) {
            char *body = NULL;
            size_t bl = 0;
            FILE *m = open_memstream(&body, &bl);
            if (!m) fail("oom", "out of memory");
            FILE *saved = stdout;
            stdout = m;                                  /* list_cb writes to stdout */
            ListCtx lc = { 0 };
            int r = b->list(&ctx, list_cb, &lc, why, sizeof why);
            stdout = saved;
            fclose(m);
            if (r < 0) { free(body); fail("list", "%s", why); }
            printf("{\"ok\":true,\"backend\":"); jw_str(stdout, O.backend);
            printf(",\"apps\":[%s]}\n", body);
            free(body);
            return 0;
        }
        /* updates: our own records against the catalog (the backend's list carries no version for waydroid) */
        static Inst rec[4096];
        int n = inst_load(rec, 4096), shown = 0;
        printf("{\"ok\":true,\"updates\":[");
        for (int k = 0; k < n; k++) {
            App *a = find_app(rec[k].pkg);
            const Ver *s = a ? suggested(a) : NULL;
            if (!s || s->code <= rec[k].code || !runnable(compat(s))) continue;
            if (shown++) printf(",");
            printf("{\"id\":"); jw_str(stdout, a->pkg);
            printf(",\"name\":"); jw_str(stdout, a->name);
            printf(",\"from\":%lld,\"to\":%lld,\"versionName\":", rec[k].code, s->code); jw_str(stdout, s->name);
            printf(",\"size\":%lld}", s->size);
        }
        printf("]}\n");
        return 0;
    }
    usage();
    return 2;
}
