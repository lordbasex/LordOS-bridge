/* seccomp.c — the container's outer seccomp filter, installed on Android's init before exec (no no_new_privs:
 * init is root in its own user namespace, so it may install a filter, and file capabilities keep working).
 *
 * A deny list, like Waydroid's and LXC's: Android installs its own, much stricter filters for apps (zygote).
 * Most of these calls already fail in a user namespace (they check capabilities in the initial namespace); the
 * filter makes that independent of the kernel's checks. x32 calls get ENOSYS; i386 is allowed (the image has
 * 32-bit x86 libraries) with its own numbers. */
#include "droid.h"
#include <errno.h>
#include <linux/audit.h>
#include <linux/filter.h>
#include <linux/seccomp.h>
#include <stddef.h>
#include <sys/prctl.h>
#include <sys/syscall.h>
#include <unistd.h>

typedef struct { unsigned nr; unsigned ret; } Rule;
#define NOSYS (SECCOMP_RET_ERRNO | ENOSYS)      /* "not in this kernel": what ART and others expect for optional calls */
#define PERM  (SECCOMP_RET_ERRNO | EPERM)

static const Rule x86_64[] = {
    { 246, PERM }, { 320, NOSYS },              /* kexec_load, kexec_file_load */
    { 175, PERM }, { 313, PERM }, { 176, PERM },/* init_module, finit_module, delete_module */
    { 304, PERM },                              /* open_by_handle_at (the classic container escape) */
    { 172, PERM }, { 173, PERM },               /* iopl, ioperm */
    { 167, PERM }, { 168, PERM },               /* swapon, swapoff */
    { 103, PERM },                              /* syslog: the host's kernel log */
    { 163, PERM },                              /* acct */
    { 179, PERM },                              /* quotactl */
    { 212, NOSYS },                             /* lookup_dcookie */
    { 298, NOSYS },                             /* perf_event_open */
    { 323, NOSYS },                             /* userfaultfd (ART checks for ENOSYS or EACCES) */
    { 425, NOSYS }, { 426, NOSYS }, { 427, NOSYS }, /* io_uring */
    { 227, PERM }, { 164, PERM }, { 159, PERM }, { 305, PERM }, /* clock_settime, settimeofday, adjtimex, clock_adjtime */
    { 153, PERM },                              /* vhangup */
};
static const Rule i386[] = {
    { 283, PERM },                              /* kexec_load */
    { 128, PERM }, { 350, PERM }, { 129, PERM },
    { 342, PERM },
    { 110, PERM }, { 101, PERM },
    { 87, PERM }, { 115, PERM },
    { 103, PERM },
    { 51, PERM },
    { 131, PERM },
    { 253, NOSYS },
    { 336, NOSYS },
    { 374, NOSYS },
    { 425, NOSYS }, { 426, NOSYS }, { 427, NOSYS },
    { 264, PERM }, { 79, PERM }, { 124, PERM }, { 343, PERM },
    { 111, PERM },
};

#define LD(off)   BPF_STMT(BPF_LD | BPF_W | BPF_ABS, (off))
#define RET(v)    BPF_STMT(BPF_RET | BPF_K, (v))

int droid_seccomp_install(void) {
    enum { N64 = sizeof x86_64 / sizeof x86_64[0], N32 = sizeof i386 / sizeof i386[0] };
    struct sock_filter f[16 + 2 * N64 + 2 * N32];
    size_t k = 0;
    f[k++] = (struct sock_filter)LD(offsetof(struct seccomp_data, arch));
    f[k++] = (struct sock_filter)BPF_JUMP(BPF_JMP | BPF_JEQ | BPF_K, AUDIT_ARCH_X86_64, 2, 0);
    f[k++] = (struct sock_filter)BPF_JUMP(BPF_JMP | BPF_JEQ | BPF_K, AUDIT_ARCH_I386, (unsigned char)(2 * N64 + 5), 0);
    f[k++] = (struct sock_filter)RET(SECCOMP_RET_KILL_PROCESS);           /* any other architecture */
    /* x86_64 (index 4) */
    f[k++] = (struct sock_filter)LD(offsetof(struct seccomp_data, nr));
    f[k++] = (struct sock_filter)BPF_JUMP(BPF_JMP | BPF_JGE | BPF_K, 0x40000000u, 0, 1);
    f[k++] = (struct sock_filter)RET(NOSYS);                               /* x32 */
    for (size_t i = 0; i < N64; i++) {
        f[k++] = (struct sock_filter)BPF_JUMP(BPF_JMP | BPF_JEQ | BPF_K, x86_64[i].nr, 0, 1);
        f[k++] = (struct sock_filter)RET(x86_64[i].ret);
    }
    f[k++] = (struct sock_filter)RET(SECCOMP_RET_ALLOW);
    /* i386 (index 8 + 2*N64; the jump above lands here: 2 + 1 + (2*N64 + 5)) */
    f[k++] = (struct sock_filter)LD(offsetof(struct seccomp_data, nr));
    for (size_t i = 0; i < N32; i++) {
        f[k++] = (struct sock_filter)BPF_JUMP(BPF_JMP | BPF_JEQ | BPF_K, i386[i].nr, 0, 1);
        f[k++] = (struct sock_filter)RET(i386[i].ret);
    }
    f[k++] = (struct sock_filter)RET(SECCOMP_RET_ALLOW);
    struct sock_fprog prog = { .len = (unsigned short)k, .filter = f };
    return (int)syscall(SYS_seccomp, SECCOMP_SET_MODE_FILTER, 0, &prog);
}
