/* appinst.c — the pure parts of `lord-droid app <uid> install|remove` (droid.h; the verbs run in main.c): argument
 * grammar, pm's answers, the state file's busy= line, the fixed argv of each step, and the sealed copy of the APK
 * (droid_app_seal) that is the only thing pm ever reads. */
#include "droid.h"
#include "../../store/fdroid/crypto.h"

#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <string.h>
#include <stdint.h>
#include <sys/file.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

int droid_app_pkg_ok(const char *p) {
    if (!p) return 0;
    size_t n = strlen(p);
    if (!n || n > DROID_APP_PKG_MAX) return 0;
    int segs = 0, start = 1;
    for (size_t i = 0; i < n; i++) {
        char c = p[i];
        int alpha = (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z');
        if (c == '.') { if (start) return 0; start = 1; continue; }
        if (start) { if (!alpha) return 0; segs++; start = 0; continue; }
        if (!alpha && !(c >= '0' && c <= '9') && c != '_') return 0;
    }
    return !start && segs >= 2;
}

int droid_app_num(const char *s, unsigned long long max, unsigned long long *v) {
    if (!s || !*s || strlen(s) > 20 || s[0] == '0') return -1;
    unsigned long long x = 0;
    for (const char *p = s; *p; p++) {
        if (*p < '0' || *p > '9') return -1;
        unsigned d = (unsigned)(*p - '0');
        if (x > (max - d) / 10) return -1;
        x = x * 10 + d;
    }
    if (!x) return -1;
    *v = x;
    return 0;
}

int droid_app_removable(const char *pkg) {
    static const char *const fixed[] = { "com.android.", "org.lineageos.", "org.lordos.", NULL };
    if (!droid_app_pkg_ok(pkg)) return 0;
    /* microG Companion installs under Play's name (docs/proto/microg-eval.md; the maintainer allowed its removal on
     * 2026-12-08, only this package and only when its signer is microG's): LordOS's admin helper checks the installed
     * APK's signer before it asks, and `list packages -s` below still refuses a copy that is part of the image */
    if (!strcmp(pkg, "com.android.vending")) return 1;
    for (int i = 0; fixed[i]; i++) if (!strncmp(pkg, fixed[i], strlen(fixed[i]))) return 0;
    /* "android" itself fails the two-segment grammar already; kept explicit. androidx.* and android.* apps are not
     * the framework and stay removable unless Android lists them as system packages. */
    return strcmp(pkg, "android") != 0;
}

/* the next line of *p (without '\r' / '\n') into l → 1, or 0 at the end */
static int next_line(const char **p, char *l, size_t cap, int *too_long) {
    const char *s = *p;
    if (!*s) return 0;
    const char *e = strchr(s, '\n');
    size_t n = e ? (size_t)(e - s) : strlen(s);
    *p = e ? e + 1 : s + n;
    if (n && s[n - 1] == '\r') n--;
    *too_long = n >= cap;
    if (*too_long) n = 0;
    memcpy(l, s, n);
    l[n] = 0;
    return 1;
}

int droid_pm_status(const char *out) {
    char l[512];
    int tl, ok = 0;
    const char *p = out;
    while (next_line(&p, l, sizeof l, &tl)) {
        if (tl) continue;
        if (!strncmp(l, "Failure [", 9) || !strncmp(l, "Failure", 7) || !strncmp(l, "Error:", 6) ||
            !strncmp(l, "Exception occurred", 18))
            return 1;
        if (!strcmp(l, "Success")) ok = 1;
    }
    return ok ? 0 : -1;
}

int droid_pkg_version(const char *out, const char *pkg, unsigned long long *vc) {
    char l[512];
    int tl, found = 0;
    size_t pl = strlen(pkg);
    const char *p = out;
    while (next_line(&p, l, sizeof l, &tl)) {
        if (tl) return -1;
        if (!l[0]) continue;
        if (strncmp(l, "package:", 8)) return -1;
        const char *name = l + 8, *sp = strchr(name, ' ');
        if (!sp || strncmp(sp, " versionCode:", 13)) return -1;
        if ((size_t)(sp - name) != pl || strncmp(name, pkg, pl)) continue;
        unsigned long long v;
        if (droid_app_num(sp + 13, 9223372036854775807ull, &v)) return -1;
        if (found++) return -1;
        *vc = v;
    }
    return found;
}

int droid_pkg_listed(const char *out, const char *pkg) {
    char l[512];
    int tl, found = 0;
    const char *p = out;
    while (next_line(&p, l, sizeof l, &tl)) {
        if (tl) return -1;
        if (!l[0]) continue;
        if (strncmp(l, "package:", 8) || strchr(l + 8, ' ')) return -1;
        if (!strcmp(l + 8, pkg)) found = 1;
    }
    return found;
}

long droid_state_busy(const char *in, size_t n, int busy, char *out, size_t cap) {
    size_t o = 0, i = 0;
    while (i < n) {
        size_t j = i;
        while (j < n && in[j] != '\n') j++;
        size_t ll = j - i;
        if (!(ll >= 5 && !memcmp(in + i, "busy=", 5)) && ll) {
            if (o + ll + 1 >= cap) return -1;
            memcpy(out + o, in + i, ll);
            o += ll;
            out[o++] = '\n';
        }
        i = j < n ? j + 1 : j;
    }
    if (busy) {
        static const char b[] = "busy=install\n";
        if (o + sizeof b > cap) return -1;
        memcpy(out + o, b, sizeof b - 1);
        o += sizeof b - 1;
    }
    if (o >= cap) return -1;
    out[o] = 0;
    return (long)o;
}

/* `cmd package …` directly: /system/bin/pm is a shell script around it (`cmd package "$@"`), so this is the same
 * command without a shell in between. TO CONFIRM on the real image (Android 16 under nsenter -a): that `install -S
 * <size>` reads the APK from the stdin the host passes through nsenter, and that `-i org.lordos.store` is accepted
 * although no package of that name is installed (if Android refuses an unknown installer, either ship a stub
 * org.lordos.store in the image or drop -i; the Store keeps its own record anyway). */
int droid_app_argv(int step, const char *pid, const char *a, const char **av, int max) {
    const char *head[] = { "/usr/bin/nsenter", "-t", pid, "-a", "/system/bin/cmd", "package" };
    const char *tail[8];
    int k = 0, t = 0;
    switch (step) {
    case DROID_APP_STEP_INSTALL:
        tail[t++] = "install"; tail[t++] = "-S"; tail[t++] = a; tail[t++] = "-i"; tail[t++] = DROID_APP_INSTALLER;
        break;
    case DROID_APP_STEP_VERSION:
        tail[t++] = "list"; tail[t++] = "packages"; tail[t++] = "--show-versioncode"; tail[t++] = a;
        break;
    case DROID_APP_STEP_SYSTEM:
        tail[t++] = "list"; tail[t++] = "packages"; tail[t++] = "-s"; tail[t++] = a;
        break;
    case DROID_APP_STEP_LISTED:
        tail[t++] = "list"; tail[t++] = "packages"; tail[t++] = a;
        break;
    case DROID_APP_STEP_UNINSTALL:
        tail[t++] = "uninstall"; tail[t++] = a;
        break;
    default:
        return -1;
    }
    if (!pid || !a || max < 6 + t + 1) return -1;
    for (int i = 0; i < 6; i++) av[k++] = head[i];
    for (int i = 0; i < t; i++) av[k++] = tail[i];
    av[k] = NULL;
    return k;
}

int droid_state_lock(const char *run) {
    char p[400];
    if (snprintf(p, sizeof p, "%s/state.lock", run) >= (int)sizeof p) return -1;
    int fd = open(p, O_RDWR | O_CREAT | O_NOFOLLOW | O_CLOEXEC, 0600);
    if (fd < 0) return -1;
    /* bounded (security review 2026-12-08): a lock held by a stuck process can't hold an install past admin.c's 300 s */
    for (int i = 0; i < DROID_STATE_LOCK_MS / 20; i++) {
        if (!flock(fd, LOCK_EX | LOCK_NB)) return fd;
        if (errno != EWOULDBLOCK && errno != EINTR) break;
        struct timespec ts = { 0, 20 * 1000000L };
        nanosleep(&ts, NULL);
    }
    close(fd);
    return -1;
}

int droid_cgroup_owns(const char *proc_cgroup, const char *state_cg) {
    /* the state's cgroup= is the supervisor's cg_svc (container.c): "/sys/fs/cgroup<the unit's cgroup>/android", a
     * filesystem path, while /proc/<pid>/cgroup's "0::" line holds the path inside the hierarchy: drop the mount point
     * first. The pid must be in that unit's tree. */
    static const char mnt[] = "/sys/fs/cgroup";
    if (!proc_cgroup || !state_cg || strncmp(state_cg, mnt, sizeof mnt - 1)) return 0;
    state_cg += sizeof mnt - 1;
    if (state_cg[0] != '/') return 0;
    const char *slash = strrchr(state_cg, '/');
    size_t un = (size_t)(slash - state_cg);
    if (!un) return 0;
    const char *l = proc_cgroup;
    while (l && *l) {
        const char *e = strchr(l, '\n');
        size_t n = e ? (size_t)(e - l) : strlen(l);
        if (n > 3 && !memcmp(l, "0::", 3)) {
            const char *path = l + 3;
            size_t pn = n - 3;
            return pn >= un && !memcmp(path, state_cg, un) && (pn == un || path[un] == '/');
        }
        l = e ? e + 1 : NULL;
    }
    return 0;
}

int droid_launchfail_ok(const char *v) {
    const char *sp = v ? strchr(v, ' ') : NULL;
    if (!sp || sp == v || (size_t)(sp - v) > DROID_APP_PKG_MAX) return 0;
    char pkg[DROID_APP_PKG_MAX + 1];
    memcpy(pkg, v, (size_t)(sp - v));
    pkg[sp - v] = 0;
    if (!droid_app_pkg_ok(pkg)) return 0;
    size_t d = 0;
    for (const char *q = sp + 1; *q; q++, d++) if (*q < '0' || *q > '9') return 0;
    return d >= 1 && d <= 12;
}

int droid_launchfail_marker(const char *run, char *v, size_t n) {
    char p[400], b[DROID_APP_PKG_MAX + 16];
    if (n == 0 || snprintf(p, sizeof p, "%s/%s", run, DROID_LAUNCH_FAIL_FILE) >= (int)sizeof p) return 0;
    int fd = open(p, O_RDONLY | O_NOFOLLOW | O_CLOEXEC);
    if (fd < 0) return 0;
    ssize_t r = read(fd, b, sizeof b - 1);
    close(fd);
    if (r <= 0) return 0;
    b[r] = 0;
    b[strcspn(b, "\n")] = 0;
    if (!droid_launchfail_ok(b) || strlen(b) >= n) return 0;
    memcpy(v, b, strlen(b) + 1);
    return 1;
}

long droid_state_launchfail(const char *in, size_t n, const char *val, char *out, size_t cap) {
    static const char k[] = "launch_failed=";
    size_t o = 0, i = 0, kl = sizeof k - 1;
    while (i < n) {
        size_t j = i;
        while (j < n && in[j] != '\n') j++;
        size_t ll = j - i;
        if (!(ll >= kl && !memcmp(in + i, k, kl)) && ll) {
            if (o + ll + 1 >= cap) return -1;
            memcpy(out + o, in + i, ll);
            o += ll;
            out[o++] = '\n';
        }
        i = j < n ? j + 1 : j;
    }
    if (val) {
        size_t vl = strlen(val);
        if (o + kl + vl + 2 > cap) return -1;
        memcpy(out + o, k, kl); o += kl;
        memcpy(out + o, val, vl); o += vl;
        out[o++] = '\n';
    }
    if (o >= cap) return -1;
    out[o] = 0;
    return (long)o;
}

int droid_busy_marker(const char *run) {
    char p[400], v[16];
    if (snprintf(p, sizeof p, "%s/%s", run, DROID_APP_BUSY_FILE) >= (int)sizeof p) return 0;
    int fd = open(p, O_RDONLY | O_NOFOLLOW | O_CLOEXEC);
    if (fd < 0) return 0;
    ssize_t r = read(fd, v, sizeof v - 1);
    close(fd);
    if (r <= 0) return 0;
    v[r] = 0;
    return !strcmp(v, "install\n") || !strcmp(v, "install");
}

int droid_app_sha_ok(const char *s) {
    if (!s || strlen(s) != 64) return 0;
    for (; *s; s++) if (!((*s >= '0' && *s <= '9') || (*s >= 'a' && *s <= 'f'))) return 0;
    return 1;
}

#define DROID_SEALS_NEEDED (F_SEAL_WRITE | F_SEAL_SHRINK | F_SEAL_GROW)

int droid_app_sealed(int fd) {
    int s = fcntl(fd, F_GET_SEALS);
    return s >= 0 && (s & DROID_SEALS_NEEDED) == DROID_SEALS_NEEDED;
}

static int full_write(int fd, const uint8_t *b, size_t n) {
    while (n) {
        ssize_t w = write(fd, b, n);
        if (w < 0 && errno == EINTR) continue;
        if (w <= 0) return -1;
        b += w;
        n -= (size_t)w;
    }
    return 0;
}

int droid_app_seal(int in, unsigned long long size, const char *sha256, int *why) {
    struct stat st;
    *why = DROID_APP_ARGS;
    if (!droid_app_sha_ok(sha256) || !size || size > DROID_APP_SIZE_MAX) return -1;
    if (fstat(in, &st) || !S_ISREG(st.st_mode) || (unsigned long long)st.st_size != size) return -1;
    int sealed = droid_app_sealed(in);
    int fd = in;
    *why = DROID_APP_FAILED;
    if (!sealed) {
        fd = memfd_create("lord-droid-apk", MFD_CLOEXEC | MFD_ALLOW_SEALING);
        if (fd < 0) return -1;
    }
    if (lseek(in, 0, SEEK_SET) != 0) { if (fd != in) close(fd); return -1; }
    static uint8_t buf[1 << 16];
    Sha256 h;
    sha256_init(&h);
    unsigned long long got = 0;
    for (;;) {
        ssize_t r = read(in, buf, sizeof buf);
        if (r < 0 && errno == EINTR) continue;
        if (r < 0) { if (fd != in) close(fd); return -1; }
        if (r == 0) break;
        got += (unsigned long long)r;
        if (got > size) { *why = DROID_APP_ARGS; if (fd != in) close(fd); return -1; }   /* grew meanwhile */
        sha256_update(&h, buf, (size_t)r);
        if (fd != in && full_write(fd, buf, (size_t)r)) { if (fd != in) close(fd); return -1; }
    }
    if (got != size) { *why = DROID_APP_ARGS; if (fd != in) close(fd); return -1; }
    if (fd != in && fcntl(fd, F_ADD_SEALS, F_SEAL_WRITE | F_SEAL_SHRINK | F_SEAL_GROW | F_SEAL_SEAL)) { close(fd); return -1; }
    uint8_t d[32];
    char hex[65];
    sha256_final(&h, d);
    hex_encode(d, 32, hex);
    if (strcmp(hex, sha256)) { *why = DROID_APP_MISMATCH; if (fd != in) close(fd); return -1; }
    if (lseek(fd, 0, SEEK_SET) != 0) { if (fd != in) close(fd); return -1; }
    return fd;
}

