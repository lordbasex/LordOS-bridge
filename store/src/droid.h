/* droid.h — how the store hands a verified APK to Android. One small interface, several backends:
 *
 *   stub       records what would be installed in <root>/stub-android/installed.tsv (tests, the mock, machines
 *              without Android)
 *   waydroid   stock Waydroid, the MVP: `waydroid app install <apk>`, `waydroid app remove <package>`,
 *              `waydroid app list`, each run with a fixed argv (execvp, no shell) and a clean environment
 *   adb        a test VM's Android over adb: `adb -s <serial> install -r <apk>` (prototype only)
 *   lord-droid the product (docs/ANDROID.md hooks X3/X7/X8): lord-server hands the APK as an fd to the person's
 *              sandboxed lord-droidd with {"op":"install","package":…,"versionCode":…,"sha256":…}; see
 *              docs/proto/store-lordos-needs.md §5. Not built yet: the backend answers "unavailable".
 *
 * The caller has already checked the APK's size and SHA-256 against the signed index, and passes the package name it
 * expects (checked by fd_package_ok). Backends never take a path from outside the store's own cache. */
#ifndef LB_DROID_H
#define LB_DROID_H

#include <stddef.h>

typedef struct {
    const char *root;           /* the store's state folder */
    const char *adb_serial;     /* adb only */
} DroidCtx;

typedef struct {
    const char *name;
    /* 0, or -1 with why */
    int (*install)(const DroidCtx *c, const char *apk_path, const char *pkg, long long code, const char *sha256,
                   char *why, size_t why_n);
    int (*remove)(const DroidCtx *c, const char *pkg, char *why, size_t why_n);
    /* calls each(ud, package, versionCode or -1 when unknown); → count, or -1 with why */
    int (*list)(const DroidCtx *c, void (*each)(void *ud, const char *pkg, long long code), void *ud, char *why, size_t why_n);
} DroidBackend;

const DroidBackend *droid_backend(const char *name);   /* NULL for an unknown name */

#endif
