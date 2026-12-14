/* ctlproto.h — the person's control socket of a running Android (decision B, approved by the maintainer 2026-12-08).
 *
 * `lord-droid run` (root, the supervisor) listens on /run/lordos-android/<uid>/ctl.sock: the socket file is the
 * person's, mode 0600, and every connection's SO_PEERCRED uid must be that person's. One request a connection, one
 * line of at most CTL_LINE_MAX bytes: a verb and its arguments, separated by single spaces, printable ASCII only:
 *
 *   list                              Android's app list (LordOSIconExport's apps.list, read by root from the export)
 *   icon <package>                    that app's exported icon (PNG bytes)
 *   launch <package>                  open the app in a window of its own
 *   info <package>                    Android's App info screen for it
 *   share <package> <drop-id>         hand ~/Android/From LordOS/<drop-id>/ to its send screen
 *   share-targets <mime>...           the apps that accept those types (1 to 8)
 *   settings <key>=<value>...         what LordOS's own settings are: locale=, tz=, dark=, accent= (each once)
 *   resize <package> <width> <height> the app's freeform task to that size (hook N2)
 *   stop <package>                    force-stop the app (`am force-stop --user 0`; approved 2026-12-14): LordOS asks it
 *                                     when the person closed the app's last window and the app isn't one they let run
 *                                     in the background (that list is LordOS's, enforced in lord-server); never the
 *                                     image's own glue or Android's core (ctl_stop_pkg_ok)
 *
 * Every package must pass the grammar and be in the app list (installed); every value its own grammar, checked here on
 * the root side whatever the client checked. The answer is "ok <exit code>\n" and then the verb's output, or
 * "err <word>\n". The supervisor reads the request with a time limit and runs at most CTL_WORKERS at once.
 *
 * Pure logic: unit-tested in tests/ctl_test.c and fuzzed by it. */
#ifndef LORD_DROID_CTLPROTO_H
#define LORD_DROID_CTLPROTO_H
#include <stddef.h>

#define CTL_SOCK_NAME   "ctl.sock"
#define CTL_RUNDIR      "/run/lordos-android"
#define CTL_LINE_MAX    4096
#define CTL_ARGS_MAX    8
#define CTL_ARG_MAX     256
#define CTL_WORKERS     4
#define CTL_READ_MS     2000
#define CTL_VERB_S      30
#define CTL_OUT_MAX     (1 << 20)          /* a list or an icon (an icon is at most 512 KiB) */
#define CTL_ICON_MAX    (512 * 1024)
#define CTL_DIM_MIN     64
#define CTL_DIM_MAX     16384

enum { CTL_LIST = 1, CTL_ICON, CTL_LAUNCH, CTL_INFO, CTL_SHARE, CTL_TARGETS, CTL_SETTINGS, CTL_RESIZE, CTL_STOP };
#define CTL_VERB_LAST CTL_STOP

typedef struct {
    int verb;
    int argc;
    char argv[CTL_ARGS_MAX][CTL_ARG_MAX];
} CtlReq;

/* One request line (without or with its final '\n'). 0 and *r filled when every rule holds; -1 otherwise. */
int ctl_parse(const char *line, size_t n, CtlReq *r);
/* the verb's word ("launch"), or NULL */
const char *ctl_verb_word(int verb);
/* whether the verb names a package that must be installed (argv[0]) */
int ctl_verb_has_pkg(int verb);

/* settings values: locale ll[l][-Scri][-RR|-999]; tz Area[/Place[/Sub]] (letters, digits, _ + -; no dots);
 * dark 0|1; accent six lowercase hex digits */
int ctl_locale_ok(const char *s);
int ctl_tz_ok(const char *s);
int ctl_setting_ok(const char *kv);

/* stop's package beyond the grammar: 0 for "android" (the framework), the image's own namespace org.lordos.* and
 * Android's core processes (com.android.systemui, com.android.launcher3, com.android.phone, com.android.shell) and
 * microG's own (com.google.android.gms, com.android.vending: stopped, every app's push would end) */
int ctl_stop_pkg_ok(const char *pkg);

/* 1 when the apps.list text names that package on a "packageName: <pkg>" line */
int ctl_applist_has(const char *list, size_t n, const char *pkg);

/* The answer's first line: "ok <code>" → 0 and *code; "err <word>" → 1 and word copied; -1 for anything else. */
int ctl_reply_parse(const char *line, size_t n, int *code, char *word, size_t wn);

#endif
