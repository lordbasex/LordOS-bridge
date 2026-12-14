/* lordos-bridge-fdroid — the sandboxed reader of an F-Droid-format repository (docs/ANDROID.md hook X10, the LordOS
 * lord-appstream precedent). Started only by lordos-bridge-store (and, in LordOS, by lord-server):
 *
 *   lordos-bridge-fdroid <pinned certificate sha256> <lang>
 *     stdin: entry.jar (opened by the caller)   fd 3: index-v2.json (opened by the caller)   stdout: the line index
 *   lordos-bridge-fdroid --entry <pinned certificate sha256>
 *     stdin: entry.jar   stdout: one 'N' line (which index-v2.json the signed entry names: SHA-256 and size)
 *   lordos-bridge-fdroid --apk
 *     stdin: an APK (a regular file or memfd, at most 2 GiB)   stdout: one 'P' line (apk.h: package, versionCode,
 *     the SHA-256 of the signer certificate Android 17 verifies, minSdk or -1, the verified older certificates of its
 *     proof-of-rotation); nothing on stdout and exit != 0 on any refusal. The APK is not read
 *     whole: the helper locks itself in first, then reads only the parts it needs through the already open fd 0
 *     (lseek + read, both in the allowlist).
 *   lordos-bridge-fdroid --apk-verify
 *     stdin: as --apk   stdout: the P line, then L lines (the older certificates of the signer's proof-of-rotation),
 *     an A line (native ABIs) and "E verified" (apk.h apk_vlines): everything --apk checks, plus the signature and
 *     content digest of the signer Android 17 verifies (RSA PKCS#1 v1.5 SHA-256/512 only; anything else is refused).
 *     For the Store's commercial origin, where no index hash pins the bytes. The caller reads the output with
 *     apk_vparse. Same lock-in as --apk; nothing on stdout and exit != 0 on any refusal.
 *
 * It reads both files whole, then locks itself in (no_new_privs, a seccomp allowlist of read/write/memory/exit only:
 * no open, no socket, no exec, no fork; limits on file size and CPU) before one byte of them is parsed. Then:
 * the jar's signature against the pinned key (jar.c), entry.json (fdentry_parse), index-v2's size and SHA-256 against
 * the entry, the index to lines (fdindex_lines), and an 'E' line last. Exit 0 only when all of it passed; the caller
 * checks every line again (fdline_parse). It links only the C library. */
#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif
#include "apk.h"
#include "crypto.h"
#include "fdindex.h"
#include "jar.h"

#include <errno.h>
#include <linux/audit.h>
#include <linux/filter.h>
#include <linux/seccomp.h>
#include <signal.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/prctl.h>
#include <sys/resource.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <unistd.h>

#if defined(__x86_64__)
#define LB_AUDIT_ARCH AUDIT_ARCH_X86_64
#elif defined(__aarch64__)
#define LB_AUDIT_ARCH AUDIT_ARCH_AARCH64
#else
#error "lordos-bridge-fdroid: x86-64 and arm64 only"
#endif

static int lock_in(void) {
    static const int allow[] = {
        SYS_read, SYS_write, SYS_close, SYS_fstat, SYS_lseek, SYS_mmap, SYS_munmap, SYS_mremap, SYS_brk,
        SYS_madvise, SYS_exit, SYS_exit_group, SYS_rt_sigreturn, SYS_futex,
#ifdef SYS_newfstatat
        SYS_newfstatat,
#endif
    };
    struct sock_filter f[64];
    int n = 0;
    f[n++] = (struct sock_filter)BPF_STMT(BPF_LD | BPF_W | BPF_ABS, offsetof(struct seccomp_data, arch));
    f[n++] = (struct sock_filter)BPF_JUMP(BPF_JMP | BPF_JEQ | BPF_K, LB_AUDIT_ARCH, 1, 0);
    f[n++] = (struct sock_filter)BPF_STMT(BPF_RET | BPF_K, SECCOMP_RET_KILL_PROCESS);
    f[n++] = (struct sock_filter)BPF_STMT(BPF_LD | BPF_W | BPF_ABS, offsetof(struct seccomp_data, nr));
    for (size_t i = 0; i < sizeof allow / sizeof *allow; i++) {
        f[n++] = (struct sock_filter)BPF_JUMP(BPF_JMP | BPF_JEQ | BPF_K, (unsigned)allow[i], 0, 1);
        f[n++] = (struct sock_filter)BPF_STMT(BPF_RET | BPF_K, SECCOMP_RET_ALLOW);
    }
    f[n++] = (struct sock_filter)BPF_STMT(BPF_RET | BPF_K, SECCOMP_RET_KILL_PROCESS);
    struct sock_fprog prog = { (unsigned short)n, f };
    struct rlimit cpu = { 120, 120 }, fsz = { 64L << 20, 64L << 20 }, nofile = { 8, 8 };
    setrlimit(RLIMIT_CPU, &cpu);
    setrlimit(RLIMIT_FSIZE, &fsz);
    setrlimit(RLIMIT_NOFILE, &nofile);
    if (prctl(PR_SET_NO_NEW_PRIVS, 1, 0, 0, 0)) return -1;
    if (syscall(SYS_seccomp, SECCOMP_SET_MODE_FILTER, 0, &prog)) return -1;
    return 0;
}

static uint8_t *slurp(int fd, size_t max, size_t *len) {
    struct stat st;
    if (fstat(fd, &st) || !S_ISREG(st.st_mode) || st.st_size <= 0 || (size_t)st.st_size > max) return NULL;
    uint8_t *b = malloc((size_t)st.st_size + 1);
    size_t have = 0;
    while (b && have < (size_t)st.st_size) {
        ssize_t r = read(fd, b + have, (size_t)st.st_size - have);
        if (r < 0 && errno == EINTR) continue;
        if (r <= 0) break;
        have += (size_t)r;
    }
    if (!b || have != (size_t)st.st_size) { free(b); return NULL; }
    b[have] = 0;
    *len = have;
    return b;
}

static char obuf[1 << 16];
static size_t on;
static int flush_out(void) {
    size_t o = 0;
    while (o < on) {
        ssize_t w = write(1, obuf + o, on - o);
        if (w < 0 && errno == EINTR) continue;
        if (w <= 0) return -1;
        o += (size_t)w;
    }
    on = 0;
    return 0;
}
static int out(void *ud, const char *line, size_t n) {
    (void)ud;
    if (on + n > sizeof obuf && flush_out()) return -1;
    if (n > sizeof obuf) return -1;
    memcpy(obuf + on, line, n);
    on += n;
    return 0;
}

static int lang_ok(const char *s) {
    size_t n = strlen(s);
    if (!n || n > 15) return 0;
    for (; *s; s++) if (!((*s >= 'a' && *s <= 'z') || (*s >= 'A' && *s <= 'Z') || *s == '-' || *s == '_')) return 0;
    return 1;
}

static void fail(const char *what, const char *why) {
    char b[400];
    int n = snprintf(b, sizeof b, "lordos-bridge-fdroid: %s: %s\n", what, why);
    if (n > 0) { ssize_t w = write(2, b, (size_t)n < sizeof b ? (size_t)n : sizeof b - 1); (void)w; }
}

int main(int argc, char **argv) {
    prctl(PR_SET_PDEATHSIG, SIGKILL);
    prctl(PR_SET_DUMPABLE, 0);
    struct rlimit nocore = { 0, 0 };
    setrlimit(RLIMIT_CORE, &nocore);
    alarm(120);
    uint8_t fp[32];
    if (argc == 2 && !strcmp(argv[1], "--apk-verify")) {
        struct stat st;
        if (fstat(0, &st) || !S_ISREG(st.st_mode) || st.st_size < 22 || (unsigned long long)st.st_size > APK_MAX) {
            fail("input", "the APK on stdin, a regular file of at most 2 GiB");
            return 3;
        }
        { void *volatile warm = malloc(64); free(warm); }   /* glibc's malloc asks getrandom on first use: before the lock-in */
        if (lock_in()) { fail("sandbox", strerror(errno)); return 4; }
        static char whyv[256], lv[APK_VOUT_MAX];
        static ApkVerified v, chk;
        if (apk_verify_fd(0, &v, whyv, sizeof whyv)) { fail("apk", whyv); return 5; }
        int nv = apk_vlines(&v, lv, sizeof lv);
        if (nv < 2 || apk_vparse(lv, (size_t)nv, &chk)) { fail("apk", "its verification doesn't make valid lines"); return 5; }
        if (out(NULL, lv, (size_t)nv) || flush_out()) return 9;
        return 0;
    }
    if (argc == 2 && !strcmp(argv[1], "--apk")) {
        struct stat st;
        if (fstat(0, &st) || !S_ISREG(st.st_mode) || st.st_size < 22 || (unsigned long long)st.st_size > APK_MAX) {
            fail("input", "the APK on stdin, a regular file of at most 2 GiB");
            return 3;
        }
        { void *volatile warm = malloc(64); free(warm); }   /* glibc's malloc asks getrandom on first use: before the lock-in */
        if (lock_in()) { fail("sandbox", strerror(errno)); return 4; }
        char whya[256], la[FD_LINE_MAX];
        ApkId id;
        if (apk_identity_fd(0, &id, whya, sizeof whya)) { fail("apk", whya); return 5; }
        int na = apk_line(&id, la, sizeof la);
        static FdLine chk;
        if (na < 2 || fdline_parse(la, (size_t)na - 1, &chk)) { fail("apk", "its identity doesn't make a valid line"); return 5; }
        if (out(NULL, la, (size_t)na) || flush_out()) return 9;
        return 0;
    }
    if (argc == 3 && !strcmp(argv[1], "--entry")) {
        size_t jl0 = 0;
        if (strlen(argv[2]) != 64 || !fd_hex64_ok(argv[2]) || hex_decode(argv[2], fp, 32)) { fail("usage", "--entry <sha256>"); return 2; }
        uint8_t *jar0 = slurp(0, JAR_MAX, &jl0);
        if (!jar0) { fail("input", "entry.jar on stdin, a regular file within the size cap"); return 3; }
        close(0);
        if (lock_in()) { fail("sandbox", strerror(errno)); return 4; }
        char why0[256], fp0[65];
        uint8_t *ej0;
        size_t ejl0;
        FdEntry e0;
        if (jar_verify_entry(jar0, jl0, fp, &ej0, &ejl0, fp0, why0, sizeof why0)) { fail("entry.jar", why0); return 5; }
        if (fdentry_parse((const char *)ej0, ejl0, &e0, why0, sizeof why0)) { fail("entry.json", why0); return 6; }
        char l0[256];
        int n0 = snprintf(l0, sizeof l0, "N\t%s\t%lld\t%lld\t%s\t%lld\n", fp0, e0.timestamp, e0.version, e0.sha256, e0.size);
        if (out(NULL, l0, (size_t)n0) || flush_out()) return 9;
        return 0;
    }
    if (argc != 3 || strlen(argv[1]) != 64 || !fd_hex64_ok(argv[1]) || hex_decode(argv[1], fp, 32) || !lang_ok(argv[2])) {
        fail("usage", "lordos-bridge-fdroid <certificate sha256, 64 lowercase hex> <lang> <entry.jar >lines 3<index-v2.json");
        return 2;
    }
    size_t jl = 0, il = 0;
    uint8_t *jar = slurp(0, JAR_MAX, &jl);
    uint8_t *idx = slurp(3, (size_t)FD_INDEX_MAX, &il);
    if (!jar || !idx) { fail("input", "entry.jar on stdin and index-v2.json on fd 3, regular files within the size caps"); return 3; }
    close(0);
    close(3);
    if (lock_in()) { fail("sandbox", strerror(errno)); return 4; }

    char why[256], certfp[65];
    uint8_t *ej;
    size_t ejl;
    if (jar_verify_entry(jar, jl, fp, &ej, &ejl, certfp, why, sizeof why)) { fail("entry.jar", why); return 5; }
    FdEntry e;
    if (fdentry_parse((const char *)ej, ejl, &e, why, sizeof why)) { fail("entry.json", why); return 6; }
    if ((long long)il != e.size) { fail("index-v2.json", "its size isn't the one the signed entry names"); return 7; }
    uint8_t d[32];
    char hex[65];
    sha256(idx, il, d);
    hex_encode(d, 32, hex);
    if (strcmp(hex, e.sha256)) { fail("index-v2.json", "its SHA-256 isn't the one the signed entry names"); return 7; }
    long bad = 0;
    long n = fdindex_lines((const char *)idx, il, argv[2], out, NULL, &bad, why, sizeof why);
    if (n < 0) { fail("index-v2.json", why); return 8; }
    char last[256];
    int ln = snprintf(last, sizeof last, "E\t%s\t%lld\t%s\t%ld\t%ld\n", certfp, e.timestamp, e.sha256, n, bad);
    if (out(NULL, last, (size_t)ln) || flush_out()) { fail("output", "write failed"); return 9; }
    return 0;
}
