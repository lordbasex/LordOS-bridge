/* detect.c — see detect.h. Pure parsing over a buffer; lb_detect only reads the file into it. */
#include "detect.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

static uint16_t le16(const unsigned char *p) { return (uint16_t)(p[0] | p[1] << 8); }
static uint32_t le32(const unsigned char *p) { return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24; }
static uint32_t be32(const unsigned char *p) { return (uint32_t)p[3] | (uint32_t)p[2] << 8 | (uint32_t)p[1] << 16 | (uint32_t)p[0] << 24; }
/* [off, off + len) inside n bytes, without overflow */
static int in(size_t n, uint64_t off, uint64_t len) { return off <= n && len <= n - off; }

const char *lb_format_name(LbFormat f) {
    static const char *const n[] = { "unknown", "elf", "pe", "msi", "macho", "apk", "zip", "shell" };
    return (unsigned)f < sizeof n / sizeof n[0] ? n[f] : "unknown";
}
const char *lb_arch_name(LbArch a) {
    static const char *const n[] = { "unknown", "x86", "x86_64", "arm", "arm64", "riscv64", "multi" };
    return (unsigned)a < sizeof n / sizeof n[0] ? n[a] : "unknown";
}

LbArch lb_host_arch(void) {
#if defined(__x86_64__)
    return LB_ARCH_X86_64;
#elif defined(__aarch64__)
    return LB_ARCH_ARM64;
#elif defined(__riscv) && __riscv_xlen == 64
    return LB_ARCH_RISCV64;
#else
    return LB_ARCH_UNKNOWN;
#endif
}

static void elf(const unsigned char *p, size_t n, LbReport *r) {
    r->format = LB_FMT_ELF;
    if (!in(n, 0, 20)) { snprintf(r->note, sizeof r->note, "truncated ELF header"); return; }
    int big = p[5] == 2;
    uint16_t m = big ? (uint16_t)(p[18] << 8 | p[19]) : le16(p + 18);
    r->arch = m == 3 ? LB_ARCH_X86 : m == 62 ? LB_ARCH_X86_64 : m == 40 ? LB_ARCH_ARM : m == 183 ? LB_ARCH_ARM64 : m == 243 ? LB_ARCH_RISCV64 : LB_ARCH_UNKNOWN;
    snprintf(r->note, sizeof r->note, "Linux program (ELF %s)", lb_arch_name(r->arch));
}

static void pe(const unsigned char *p, size_t n, LbReport *r) {
    r->format = LB_FMT_PE;
    r->gui = -1;
    if (!in(n, 0x3c, 4)) { snprintf(r->note, sizeof r->note, "MZ without a PE header"); return; }
    uint32_t off = le32(p + 0x3c);
    if (!in(n, off, 24) || memcmp(p + off, "PE\0\0", 4)) { r->format = LB_FMT_UNKNOWN; snprintf(r->note, sizeof r->note, "MZ (DOS) program, no PE header"); return; }
    uint16_t m = le16(p + off + 4), chars = le16(p + off + 22), optsz = le16(p + off + 20);
    r->arch = m == 0x14c ? LB_ARCH_X86 : m == 0x8664 ? LB_ARCH_X86_64 : m == 0xaa64 ? LB_ARCH_ARM64 : (m == 0x1c0 || m == 0x1c4) ? LB_ARCH_ARM : LB_ARCH_UNKNOWN;
    r->dll = (chars & 0x2000) != 0;
    uint64_t opt = (uint64_t)off + 24;
    if (optsz >= 70 && in(n, opt, optsz)) {
        uint16_t magic = le16(p + opt);
        uint16_t sub = le16(p + opt + 68);
        r->gui = sub == 2 ? 1 : sub == 3 ? 0 : -1;
        /* data directory 14: the CLR (.NET) header */
        uint64_t dd = opt + (magic == 0x20b ? 112 : 96);
        if (in(n, dd + 14 * 8, 8) && dd + 14 * 8 + 8 <= opt + optsz) r->dotnet = le32(p + dd + 14 * 8) != 0;
    }
    snprintf(r->note, sizeof r->note, "Windows %s (%s%s%s)", r->dll ? "library" : "program", lb_arch_name(r->arch),
             r->gui == 1 ? ", GUI" : r->gui == 0 ? ", console" : "", r->dotnet ? ", .NET" : "");
}

static void macho(const unsigned char *p, size_t n, LbReport *r) {
    r->format = LB_FMT_MACHO;
    uint32_t magic = be32(p);
    if (magic == 0xcafebabe) {                              /* universal: several architectures */
        uint32_t k = in(n, 4, 4) ? be32(p + 4) : 0;
        r->arch = k > 1 && k < 32 ? LB_ARCH_MULTI : LB_ARCH_UNKNOWN;
        snprintf(r->note, sizeof r->note, "macOS universal program (%u architectures)", k < 32 ? k : 0);
        return;
    }
    if (!in(n, 0, 8)) return;
    uint32_t cpu = (magic == 0xfeedfacf || magic == 0xfeedface) ? be32(p + 4) : le32(p + 4);
    r->arch = cpu == 7 ? LB_ARCH_X86 : cpu == 0x01000007 ? LB_ARCH_X86_64 : cpu == 12 ? LB_ARCH_ARM : cpu == 0x0100000c ? LB_ARCH_ARM64 : LB_ARCH_UNKNOWN;
    snprintf(r->note, sizeof r->note, "macOS program (Mach-O %s)", lb_arch_name(r->arch));
}

/* a ZIP's central directory: is there an AndroidManifest.xml (an APK)? which lib/<abi>/ folders (its native code)? */
static void zip(const unsigned char *p, size_t n, uint64_t size, LbReport *r) {
    r->format = LB_FMT_ZIP;
    snprintf(r->note, sizeof r->note, "ZIP archive");
    if (size != n || n < 22) return;                        /* the end of the file is needed: only whole files */
    size_t lo = n > 65557 ? n - 65557 : 0;
    for (size_t i = n - 22 + 1; i-- > lo;) {
        if (le32(p + i) != 0x06054b50) continue;
        uint32_t cd_size = le32(p + i + 12), cd_off = le32(p + i + 16);
        uint16_t entries = le16(p + i + 10);
        if (!in(n, cd_off, cd_size)) return;
        int manifest = 0, a64 = 0, a32 = 0, x86 = 0, x64 = 0;
        uint64_t q = cd_off;
        for (unsigned e = 0; e < entries && in(n, q, 46) && le32(p + q) == 0x02014b50; e++) {
            uint16_t nl = le16(p + q + 28), xl = le16(p + q + 30), cl = le16(p + q + 32);
            if (!in(n, q + 46, nl)) return;
            const char *name = (const char *)p + q + 46;
            if (nl == 19 && !memcmp(name, "AndroidManifest.xml", 19)) manifest = 1;
            if (nl > 4 && !memcmp(name, "lib/", 4)) {
                if (nl > 15 && !memcmp(name + 4, "arm64-v8a/", 10)) a64 = 1;
                else if (nl > 16 && !memcmp(name + 4, "armeabi-v7a/", 12)) a32 = 1;
                else if (nl > 11 && !memcmp(name + 4, "x86_64/", 7)) x64 = 1;
                else if (nl > 8 && !memcmp(name + 4, "x86/", 4)) x86 = 1;
            }
            q += 46ull + nl + xl + cl;
        }
        if (!manifest) return;
        r->format = LB_FMT_APK;
        int kinds = a64 + a32 + x86 + x64;
        r->arch = kinds > 1 ? LB_ARCH_MULTI : a64 ? LB_ARCH_ARM64 : a32 ? LB_ARCH_ARM : x64 ? LB_ARCH_X86_64 : x86 ? LB_ARCH_X86 : LB_ARCH_UNKNOWN;
        snprintf(r->note, sizeof r->note, "Android app (%s)", kinds ? lb_arch_name(r->arch) : "no native code: any CPU");
        return;
    }
}

int lb_detect_buf(const unsigned char *p, size_t n, uint64_t size, LbReport *r) {
    memset(r, 0, sizeof *r);
    r->gui = -1;
    snprintf(r->note, sizeof r->note, "not a program LordBridge knows");
    if (!p || n < 4) return 0;
    if (!memcmp(p, "\x7f" "ELF", 4)) elf(p, n, r);
    else if (p[0] == 'M' && p[1] == 'Z') pe(p, n, r);
    else if (n >= 8 && !memcmp(p, "\xd0\xcf\x11\xe0\xa1\xb1\x1a\xe1", 8)) { r->format = LB_FMT_MSI; snprintf(r->note, sizeof r->note, "Windows installer (MSI) or Office file"); }
    else if (be32(p) == 0xfeedface || be32(p) == 0xfeedfacf || le32(p) == 0xfeedface || le32(p) == 0xfeedfacf || be32(p) == 0xcafebabe) {
        /* 0xcafebabe is also a Java class file: those have a small major version where Mach-O has an arch count */
        if (be32(p) == 0xcafebabe && n >= 8 && be32(p + 4) >= 32) { snprintf(r->note, sizeof r->note, "Java class file"); return 0; }
        macho(p, n, r);
    }
    else if (le32(p) == 0x04034b50) zip(p, n, size, r);
    else if (p[0] == '#' && p[1] == '!') { r->format = LB_FMT_SHELL; snprintf(r->note, sizeof r->note, "script"); }
    return 0;
}

int lb_detect(int fd, LbReport *r) {
    struct stat st;
    if (fd < 0 || fstat(fd, &st) || !S_ISREG(st.st_mode)) return -1;
    size_t n = st.st_size > (off_t)LB_DETECT_MAX ? LB_DETECT_MAX : (size_t)st.st_size;
    unsigned char *b = malloc(n ? n : 1);
    if (!b) return -1;
    size_t got = 0;
    while (got < n) {
        ssize_t k = pread(fd, b + got, n - got, (off_t)got);
        if (k <= 0) break;
        got += (size_t)k;
    }
    int rc = lb_detect_buf(b, got, (uint64_t)st.st_size, r);
    free(b);
    return rc;
}

const char *lb_engine_for(const LbReport *r, LbArch host) {
    switch (r->format) {
    case LB_FMT_ELF: return r->arch == host ? "native" : "fex";        /* another CPU: a translator (later phase) */
    case LB_FMT_PE: return r->dll ? "none" : "wine";
    case LB_FMT_MSI: return "wine";
    case LB_FMT_APK: return "android";
    case LB_FMT_MACHO: return "darwin";
    case LB_FMT_SHELL: return "native";
    default: return "none";
    }
}

/* the length of one well-formed UTF-8 sequence at p (1..4), or 0 when it is invalid, overlong or a surrogate */
static size_t utf8_len(const unsigned char *p, uint32_t *cp) {
    unsigned char c = p[0];
    size_t n;
    uint32_t v, min;
    if (c < 0x80) { *cp = c; return 1; }
    if (c >= 0xc2 && c <= 0xdf) { n = 2; v = c & 0x1f; min = 0x80; }
    else if (c >= 0xe0 && c <= 0xef) { n = 3; v = c & 0x0f; min = 0x800; }
    else if (c >= 0xf0 && c <= 0xf4) { n = 4; v = c & 0x07; min = 0x10000; }
    else return 0;
    for (size_t i = 1; i < n; i++) {
        if ((p[i] & 0xc0) != 0x80) return 0;           /* also stops at the NUL */
        v = (v << 6) | (p[i] & 0x3f);
    }
    if (v < min || v > 0x10ffff || (v >= 0xd800 && v <= 0xdfff)) return 0;
    *cp = v;
    return n;
}

static int cp_unsafe(uint32_t cp) {
    return cp < 0x20 || cp == 0x7f || cp == '\\' || (cp >= 0x80 && cp <= 0x9f) ||
           (cp >= 0x202a && cp <= 0x202e) || (cp >= 0x2066 && cp <= 0x2069) || cp == 0x200e || cp == 0x200f ||
           cp == 0x061c || cp == 0x2028 || cp == 0x2029;
}

char *lb_safe_name(const char *in, char *out, size_t cap) {
    static const char hex[] = "0123456789abcdef";
    if (!out || !cap) return out;
    size_t o = 0;
    const unsigned char *p = (const unsigned char *)(in ? in : "");
    while (*p) {
        uint32_t cp = 0;
        size_t n = utf8_len(p, &cp);
        size_t need = (!n || cp_unsafe(cp)) ? 4 * (n ? n : 1) : n;
        if (o + need + 4 > cap) {                           /* room for "..." and the NUL */
            if (cap >= 4) { size_t k = o < cap - 4 ? o : cap - 4; memcpy(out + k, "...", 3); o = k + 3; }
            break;
        }
        if (n && !cp_unsafe(cp)) { memcpy(out + o, p, n); o += n; p += n; continue; }
        for (size_t i = 0; i < (n ? n : 1); i++) {
            out[o++] = '\\'; out[o++] = 'x'; out[o++] = hex[p[i] >> 4]; out[o++] = hex[p[i] & 15];
        }
        p += n ? n : 1;
    }
    out[o < cap ? o : cap - 1] = 0;
    return out;
}
