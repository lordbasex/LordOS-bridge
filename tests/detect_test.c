/* detect_test.c — the format detector on made-up files: real headers, truncated ones and lying ones (offsets past the
 * end, huge sizes); nothing may crash or read outside the buffer (built with -fsanitize=address,undefined). */
#include "../src/detect.h"
#include "../src/runtimes.h"

#include <stdio.h>
#include <string.h>

static int fails = 0, oks = 0;
#define CHECK(name, cond) do { if (cond) oks++; else { fails++; fprintf(stderr, "FAIL %s\n", name); } } while (0)
static void put16(unsigned char *p, unsigned v) { p[0] = (unsigned char)v; p[1] = (unsigned char)(v >> 8); }
static void put32(unsigned char *p, unsigned v) { put16(p, v & 0xffff); put16(p + 2, v >> 16); }

int main(void) {
    LbReport r;
    unsigned char b[4096];
    /* ELF x86-64 */
    memset(b, 0, sizeof b); memcpy(b, "\x7f" "ELF", 4); b[4] = 2; b[5] = 1; put16(b + 18, 62);
    lb_detect_buf(b, 64, 64, &r);
    CHECK("elf x86_64", r.format == LB_FMT_ELF && r.arch == LB_ARCH_X86_64 && !strcmp(lb_engine_for(&r, LB_ARCH_X86_64), "native"));
    CHECK("elf on another CPU: a translator", !strcmp(lb_engine_for(&r, LB_ARCH_ARM64), "fex"));
    /* PE32+ GUI x86-64 */
    memset(b, 0, sizeof b); b[0] = 'M'; b[1] = 'Z'; put32(b + 0x3c, 0x80); memcpy(b + 0x80, "PE\0\0", 4);
    put16(b + 0x84, 0x8664); put16(b + 0x80 + 20, 240); put16(b + 0x80 + 22, 0x0022); put16(b + 0x98, 0x20b); put16(b + 0x98 + 68, 2);
    lb_detect_buf(b, 1024, 1024, &r);
    CHECK("pe64 gui", r.format == LB_FMT_PE && r.arch == LB_ARCH_X86_64 && r.gui == 1 && !r.dll && !strcmp(lb_engine_for(&r, LB_ARCH_X86_64), "wine"));
    put32(b + 0x98 + 112 + 14 * 8, 0x2000);
    lb_detect_buf(b, 1024, 1024, &r);
    CHECK("pe .NET", r.dotnet == 1);
    /* a DLL: nothing to run */
    put16(b + 0x80 + 22, 0x2022);
    lb_detect_buf(b, 1024, 1024, &r);
    CHECK("pe dll", r.dll && !strcmp(lb_engine_for(&r, LB_ARCH_X86_64), "none"));
    /* lying PE offset */
    put32(b + 0x3c, 0xfffffff0);
    lb_detect_buf(b, 1024, 1024, &r);
    CHECK("pe offset past the end", r.format == LB_FMT_UNKNOWN);
    /* truncated MZ */
    lb_detect_buf((const unsigned char *)"MZ\x90\0", 4, 4, &r);
    CHECK("tiny MZ", r.format == LB_FMT_PE && r.arch == LB_ARCH_UNKNOWN);
    /* MSI */
    memcpy(b, "\xd0\xcf\x11\xe0\xa1\xb1\x1a\xe1", 8);
    lb_detect_buf(b, 512, 512, &r);
    CHECK("msi", r.format == LB_FMT_MSI && !strcmp(lb_engine_for(&r, LB_ARCH_X86_64), "wine"));
    /* Mach-O arm64 and universal; a Java class is not Mach-O */
    memset(b, 0, 64); put32(b, 0xfeedfacf); put32(b + 4, 0x0100000c);
    lb_detect_buf(b, 64, 64, &r);
    CHECK("macho arm64", r.format == LB_FMT_MACHO && r.arch == LB_ARCH_ARM64 && !strcmp(lb_engine_for(&r, LB_ARCH_X86_64), "darwin"));
    memset(b, 0, 64); b[0] = 0xca; b[1] = 0xfe; b[2] = 0xba; b[3] = 0xbe; b[7] = 2;
    lb_detect_buf(b, 64, 64, &r);
    CHECK("macho universal", r.format == LB_FMT_MACHO && r.arch == LB_ARCH_MULTI);
    b[7] = 0x34; b[6] = 0;
    lb_detect_buf(b, 64, 64, &r);
    CHECK("java class is not macho", r.format == LB_FMT_UNKNOWN);
    /* APK: a ZIP whose central directory names AndroidManifest.xml and lib/arm64-v8a/ */
    {
        unsigned char z[1024];
        memset(z, 0, sizeof z);
        put32(z, 0x04034b50);
        size_t cd = 100, q = cd;
        const char *names[] = { "AndroidManifest.xml", "lib/arm64-v8a/libx.so" };
        for (int i = 0; i < 2; i++) {
            put32(z + q, 0x02014b50); put16(z + q + 28, (unsigned)strlen(names[i]));
            memcpy(z + q + 46, names[i], strlen(names[i]));
            q += 46 + strlen(names[i]);
        }
        size_t eocd = q;
        put32(z + eocd, 0x06054b50); put16(z + eocd + 10, 2); put32(z + eocd + 12, (unsigned)(q - cd)); put32(z + eocd + 16, (unsigned)cd);
        size_t n = eocd + 22;
        lb_detect_buf(z, n, n, &r);
        CHECK("apk arm64", r.format == LB_FMT_APK && r.arch == LB_ARCH_ARM64 && !strcmp(lb_engine_for(&r, LB_ARCH_X86_64), "android"));
        put32(z + eocd + 16, 0xffffff00);
        lb_detect_buf(z, n, n, &r);
        CHECK("zip directory past the end", r.format == LB_FMT_ZIP);
        put32(z + eocd + 16, (unsigned)cd); put16(z + cd + 28, 0xffff);
        lb_detect_buf(z, n, n, &r);
        CHECK("zip name longer than the file", r.format == LB_FMT_ZIP);
    }
    lb_detect_buf((const unsigned char *)"#!/bin/sh\n", 10, 10, &r);
    CHECK("script", r.format == LB_FMT_SHELL);
    lb_detect_buf((const unsigned char *)"hello", 5, 5, &r);
    CHECK("unknown", r.format == LB_FMT_UNKNOWN && !strcmp(lb_engine_for(&r, LB_ARCH_X86_64), "none"));
    lb_detect_buf(NULL, 0, 0, &r);
    CHECK("nothing", r.format == LB_FMT_UNKNOWN);
    /* names that become paths, and versions compared as people read them */
    CHECK("names", lb_name_ok("10.0") && lb_name_ok("GE-Proton10-4") && !lb_name_ok("..") && !lb_name_ok("a/b") && !lb_name_ok("-rf") && !lb_name_ok(""));
    CHECK("engines", lb_engine_ok("wine") && lb_engine_ok("proton") && lb_engine_ok("android") && !lb_engine_ok("darwin"));
    CHECK("versions", lb_version_cmp("9.0", "10.0") < 0 && lb_version_cmp("GE-Proton9-27", "GE-Proton10-4") < 0 && lb_version_cmp("10.0", "10.0") == 0);
    /* file names shown in text mode: nothing a terminal would act on gets through (F5) */
    {
        char o[64];
        CHECK("safe plain", !strcmp(lb_safe_name("setup.exe", o, sizeof o), "setup.exe"));
        CHECK("safe utf8 kept", !strcmp(lb_safe_name("caf\xc3\xa9 \xe6\x97\xa5.exe", o, sizeof o), "caf\xc3\xa9 \xe6\x97\xa5.exe"));
        CHECK("safe newline+csi", !strcmp(lb_safe_name("a\n\x1b[1A\x1b[2Kb", o, sizeof o), "a\\x0a\\x1b[1A\\x1b[2Kb"));
        CHECK("safe osc52 bel", !strcmp(lb_safe_name("\x1b]52;c;eA==\x07", o, sizeof o), "\\x1b]52;c;eA==\\x07"));
        CHECK("safe del+backslash", !strcmp(lb_safe_name("x\x7f\\y", o, sizeof o), "x\\x7f\\x5cy"));
        CHECK("safe c1 csi", !strcmp(lb_safe_name("a\xc2\x9b" "2J", o, sizeof o), "a\\xc2\\x9b" "2J"));
        CHECK("safe invalid utf8", !strcmp(lb_safe_name("a\xff\xc3(", o, sizeof o), "a\\xff\\xc3("));
        CHECK("safe overlong", !strcmp(lb_safe_name("\xc0\xaf", o, sizeof o), "\\xc0\\xaf"));
        CHECK("safe bidi override", !strcmp(lb_safe_name("x\xe2\x80\xae" "exe.txt", o, sizeof o), "x\\xe2\\x80\\xaeexe.txt"));
        char t[12];
        lb_safe_name("\x1b\x1b\x1b\x1b\x1b", t, sizeof t);
        CHECK("safe truncated", !strcmp(t, "\\x1b\\x1b...") && strlen(t) < sizeof t);
        char u[3];
        CHECK("safe tiny buffer", lb_safe_name("abc", u, sizeof u)[0] == 0);
        CHECK("safe null in", !strcmp(lb_safe_name(NULL, o, sizeof o), ""));
    }
    printf(fails ? "detect-test: %d FAILED\n" : "detect-test: %d ok\n", fails ? fails : oks);
    return fails ? 1 : 0;
}
