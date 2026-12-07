/* backend.h — who does the privileged and container work for `lordos-bridge android`.
 *
 * Two backends, chosen with --backend and remembered in the state file:
 *
 *   lord-droid  (the product; default)  Every privileged step is a STUB that maps 1:1 to a future LordOS hook
 *               (docs/ANDROID.md §6). The stubs do nothing but say which hook they stand for and record the call;
 *               the real ones are written in LordOS only after the maintainer approves each hook:
 *                 pkg-install        Store's existing admin.c pkg-install job: lordos-bridge-android  (not new)
 *                 X1 android-binder            modprobe binder_linux devices=binder,hwbinder,vndbinder
 *                 X2 android-image-install <slot>   a verified file by fd (size + SHA-256 rechecked as root)
 *                 X3 android-start / android-stop   lord-droid with argv built in C, uid from the session
 *                 X4 android-binder-fds        binder fds handed to the person's lord-droidd
 *                 X5 android-remove data|all   Android data (to the Trash first) and, for "all", the images
 *                 X8 lord-droidd gsf-id        closed query for the Google Services Framework id
 *                 X2+ lord-droidx extract      sandboxed helper: translator files out of the publisher's image
 *                 open-url                     LordOS's open-in-default-browser, fixed URL (no new hook)
 *
 *   waydroid    (TEST VMs ONLY)  drives stock Waydroid with fixed argv (no shell) through sudo, so the maintainer
 *               can try the flow before the hooks exist. It runs only with LORDOS_BRIDGE_TEST_VM=1; with
 *               LORDOS_BRIDGE_DRYRUN=1 it prints the commands instead of running them. Waydroid downloads its own
 *               images (`waydroid init -s VANILLA|GAPPS`, checked against its OTA's SHA-256), so this backend skips
 *               our fetcher. ARM translators are refused here (that would need waydroid_script's unpinned mirrors).
 *
 * Every call is appended to $LORDOS_BRIDGE_STUB_LOG when set (tests), as "<backend> <hook> <args>".
 * $LORDOS_BRIDGE_STUB_FAIL=<hook> makes that hook fail (to exercise the state machine's resume path). */
#ifndef LB_BACKEND_H
#define LB_BACKEND_H

#include "catalog.h"

#include <stddef.h>

typedef struct {
    const char *name;
    int uses_fetcher;                       /* 1: images come from our verified downloads; 0: the backend fetches */
    int supports_translators;
    int (*pkg_install)(void);
    int (*binder)(void);
    int (*image_install)(const LbEntry *e, int fd);     /* fd = the verified file, -1 if !uses_fetcher */
    int (*translator_clear)(void);
    int (*extract_translator)(const LbEntry *e, int fd);
    int (*start)(void);
    int (*stop)(void);
    int (*binder_fds)(void);
    int (*remove)(const char *what);        /* "data" | "all" */
    int (*gsf_id)(char *out, size_t n);     /* raw reply (untrusted); the caller validates */
} LbBackend;

const LbBackend *lb_backend(const char *name);   /* NULL if unknown */
/* open one of the fixed URLs the flows use (only https://www.google.com/android/uncertified today); 0 ok */
int lb_open_url(const char *url);
/* the Google Services Framework id is 1–20 decimal digits (a 64-bit number); 1 ok */
int lb_gsf_id_ok(const char *s);

#endif
