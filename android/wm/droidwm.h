/* droidwm.h — window glue between Android tasks and LordOS windows (prototype, branch proto/wm).
 *
 * Android's hardware composer (Waydroid's images) already draws every Android task as its own xdg_toplevel with the
 * app id "waydroid.<package>". What LordOS needs on top is: a launcher entry per Android app whose desktop id equals
 * that app id (so the Dock groups the window under the app and shows its icon), the app's icon re-checked and copied
 * into a folder LordOS owns, and nothing in those files taken unchecked from Android.
 *
 * Everything here is pure parsing and rendering over buffers, so it is unit tested and fuzzable. The program that
 * runs it is main.c (lord-droid-wm). Android's answers are untrusted data: package names follow the grammar in
 * dw_pkg_ok, labels are cleaned by dw_label_clean, icons must pass dw_png_check.
 */
#ifndef DROIDWM_H
#define DROIDWM_H

#include <stddef.h>
#include <stdint.h>

#define DW_PKG_MAX   200        /* Android allows 255; our desktop ids and paths stay short */
#define DW_LABEL_MAX 128        /* bytes of UTF-8 in Name= */
#define DW_APPS_MAX  2048       /* apps read from one list */
#define DW_ICON_MAX  (512 * 1024)
#define DW_ICON_DIM  512
#define DW_EXPORT_DIM 256       /* LordOSIconExport (our image): every icon exactly this size, 8-bit RGBA */
#define DW_EXPORT_MAGIC "# lordos-icon-export 1\n"   /* first line of LordOSIconExport's apps.list */

typedef struct {
    char pkg[DW_PKG_MAX + 1];
    char label[DW_LABEL_MAX + 1];
    int launcher;               /* has android.intent.category.LAUNCHER: gets a visible entry */
    long long version;          /* the export's versionCode (0..2^53), -1 when absent */
    signed char notify;         /* the export's "notifications: granted|denied": 1, 0, -1 absent (LordOS: may notify) */
    signed char push;           /* the export's "push: yes|no" (declares FCM's c2dm RECEIVE): 1, 0, -1 absent */
} DwApp;

/* A valid Android package name: two or more dot-separated segments, each [A-Za-z][A-Za-z0-9_]*, at most DW_PKG_MAX
 * bytes. This is the only shape that ever reaches a file name, an Exec line or an app id. */
int dw_pkg_ok(const char *pkg);

/* A label safe for a .desktop Name=: control characters and invalid UTF-8 dropped, spaces trimmed, cut at a
 * character boundary to DW_LABEL_MAX bytes. Empty result → the package's last segment. Returns out. */
char *dw_label_clean(const char *in, const char *pkg, char *out, size_t n);

/* Parses the text of `waydroid app list` (blocks of "Name: …", "packageName: …", "categories:" + tab-indented
 * lines). Entries with a bad package name are skipped and counted in *bad. Returns the number of apps (≤ max). */
int dw_applist_parse(const char *text, size_t len, DwApp *apps, int max, int *bad);

/* Desktop entry text for one app. launch_prog is the fixed program LordOS runs for it, as the person:
 * /usr/lib/lordos/bin/lord-droid-wm, so Exec= is "<prog> launch <package>" (LordOS starts or thaws Android first,
 * sdk/apps.js ensureAndroid, then runs the entry). No desktop actions. Android's Settings is named "Android settings".
 * icon is an absolute path or "". hidden: NoDisplay=true. Returns the length, or -1 if it does not fit / bad input. */
int dw_desktop_render(const DwApp *a, const char *launch_prog, const char *icon, int hidden, char *out, size_t n);

/* A PNG we accept as an app icon: signature, IHDR first, 1..DW_ICON_DIM square-ish (ratio ≤ 4), bit depth and
 * colour type valid, total size ≤ DW_ICON_MAX, IEND present. Returns 0 if fine, else a short reason. Not a decoder:
 * the product re-encodes the pixels (needs item N4). */
const char *dw_png_check(const unsigned char *b, size_t n, uint32_t *w, uint32_t *h);

/* The stricter gate for icons from our image's exporter (LordOSIconExport, docs/ANDROID.md §3.2): dw_png_check, and
 * exactly DW_EXPORT_DIM x DW_EXPORT_DIM, 8-bit RGBA (colour type 6), not interlaced. Anything else from that exporter
 * is refused. Still not a decoder (item N4). Returns 0 if fine, else a short reason. */
const char *dw_png_check_export(const unsigned char *b, size_t n);

/* 1 if the list text is LordOSIconExport's apps.list (starts with DW_EXPORT_MAGIC); its icons then go through
 * dw_png_check_export. The rest of that file is the `waydroid app list` text dw_applist_parse reads, with extra
 * per-app lines ("activity:", "iconShape:", "iconCrc:") that the parser skips, and "versionCode:", "notifications:"
 * (granted|denied: POST_NOTIFICATIONS) and "push:" (yes|no) that it reads; anything else in those two is "absent". */
int dw_applist_is_export(const char *text, size_t len);

/* System packages kept out of the launcher (IME, private space, the stock apps Waydroid hides…): NoDisplay=true.
 * Android's Settings stays visible, as "Android settings". */
int dw_pkg_hidden(const char *pkg);

/* Waiting for an Android that is starting (lord-droid-wm launch right after LordOS started it: the unit is up ~20 s
 * before Android's launcher is). The supervisor's state file (/run/lordos-android/<uid>/state, root's, mode 0644):
 * 1 when its "launcher_s=" line holds a value >= 0 (the launcher is up), 0 when it says -1 or has no such line (still
 * starting, or restarting its system services), -1 for no text. Only decides whether to wait: the root side checks
 * every request again whatever this says. */
int dw_state_ready(const char *text, size_t len);

/* One step of the wait before a request. frozen: the unit's cgroup is frozen (LordOS paused Android); unit: the unit's
 * cgroup exists (started or starting); state: dw_state_ready's answer, or -1 when the file can't be read (ENOENT is 0);
 * left: time remains. DW_WAIT_CALL send the request now; DW_WAIT_POLL look again shortly; DW_WAIT_OFF answer "Android
 * is not running" (exit 3) at once: paused, stopped, or still not ready when the time ran out. */
enum { DW_WAIT_CALL, DW_WAIT_POLL, DW_WAIT_OFF };
int dw_wait_step(int frozen, int unit, int state, int left);

/* After a request: 1 when its answer means "not ready yet" (not_ready: no socket, or "err no-list"/"err busy") and the
 * unit is still starting (up, not frozen) with time left: wait and send it again; 0 to take the answer as it is. */
int dw_wait_again(int not_ready, int frozen, int unit, int left);

#endif
