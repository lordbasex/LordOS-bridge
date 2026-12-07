/* detect.h — what kind of program a file is, from its bytes only (never run, never trusted).
 *
 *   lb_detect(fd, &report)   reads at most LB_DETECT_MAX bytes through pread, follows nothing, and fills a report:
 *     format: ELF, PE (Windows .exe/.dll), MSI (an OLE compound file), Mach-O (thin or universal), APK (a ZIP with
 *     AndroidManifest.xml), ZIP, SHELL (#!), UNKNOWN
 *     arch:   x86, x86_64, arm, arm64, riscv64, multi, unknown
 *     engine: the engine LordBridge would propose ("native", "wine", "proton", "android", "darwin", "none")
 *   Every offset and size in a header is checked against the file's size before it is used (tests/detect_test.c
 *   feeds truncated and lying headers). */
#ifndef LB_DETECT_H
#define LB_DETECT_H

#include <stddef.h>
#include <stdint.h>

#define LB_DETECT_MAX (4u << 20)        /* bytes read at most (an APK's central directory sits at its end) */

typedef enum { LB_FMT_UNKNOWN = 0, LB_FMT_ELF, LB_FMT_PE, LB_FMT_MSI, LB_FMT_MACHO, LB_FMT_APK, LB_FMT_ZIP, LB_FMT_SHELL } LbFormat;
typedef enum { LB_ARCH_UNKNOWN = 0, LB_ARCH_X86, LB_ARCH_X86_64, LB_ARCH_ARM, LB_ARCH_ARM64, LB_ARCH_RISCV64, LB_ARCH_MULTI } LbArch;

typedef struct {
    LbFormat format;
    LbArch arch;
    int gui;                            /* PE: Windows GUI subsystem (1) or console (0); -1 unknown */
    int dll;                            /* PE: a DLL, not a program */
    int dotnet;                         /* PE: a .NET assembly (CLR header) */
    char note[96];                      /* why, in a few words (English, for logs and the CLI) */
} LbReport;

int lb_detect(int fd, LbReport *r);                       /* 0 ok (format may be UNKNOWN), -1 unreadable */
int lb_detect_buf(const unsigned char *p, size_t n, uint64_t file_size, LbReport *r);   /* the same over memory */
const char *lb_format_name(LbFormat f);
const char *lb_arch_name(LbArch a);
const char *lb_engine_for(const LbReport *r, LbArch host);
LbArch lb_host_arch(void);
/* A file name made safe for a terminal: printable UTF-8 is kept; control bytes (below 0x20, 0x7f), C1 controls,
 * bidi overrides and isolates, invalid UTF-8 and the backslash itself are written as \xNN (as file(1) does), so a
 * hostile name cannot move the cursor, forge a verdict line or send OSC sequences. Always NUL-terminates; a name
 * that does not fit ends in "...". Returns out. */
char *lb_safe_name(const char *in, char *out, size_t cap);

#endif
