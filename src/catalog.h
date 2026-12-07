/* catalog.h — the files LordBridge may download for Android, each pinned by size and SHA-256.
 *
 * The product reads a signed JSON catalog (store/, docs/ANDROID.md §1). This prototype compiles the catalog in, so
 * nothing on disk can change a pin. Pins for Waydroid's images were taken on 2026-12-06 from Waydroid's own OTA
 * metadata (https://ota.waydro.id/system/lineage/waydroid_x86_64/{VANILLA,GAPPS}.json and
 * .../vendor/waydroid_x86_64/MAINLINE.json; Waydroid's "id" field is the SHA-256 of the zip). An entry whose sha256 is
 * empty is not offered: the download is refused before any byte is fetched.
 *
 * Only a test build (-DLB_TESTING) can read another catalog, from $LORDBRIDGE_CATALOG, in a line format:
 *     entry <id> <slot> <arch> <size> <sha256|-> <file>
 *     url <https url>          (up to LB_URLS, tried in order: the mirrors)
 *     host <name>|.<suffix>    (hosts a download or a redirect may reach; ".x.org" = any subdomain of x.org)
 */
#ifndef LB_CATALOG_H
#define LB_CATALOG_H

#include <stdint.h>

#define LB_URLS 4
#define LB_HOSTS 6

typedef struct {
    char id[32];                        /* system-vanilla, system-gapps, vendor, translator-general, translator-games */
    char slot[32];                      /* the admin.c android-image-install slot it goes into (hook X2) */
    char arch[16];                      /* x86_64, arm64, or "any" (fixtures) */
    char file[128];                     /* the file name in the download folder */
    uint64_t size;
    char sha256[65];                    /* "" = not pinned yet → never downloaded */
    char url[LB_URLS][512];
    int nurl;
    char host[LB_HOSTS][128];
    int nhost;
    const char *publisher, *licence, *note;
} LbEntry;

/* the entry with this id for this host architecture, or NULL */
const LbEntry *lb_catalog_find(const char *id, const char *arch);
/* every entry, for status; n set to the count */
const LbEntry *lb_catalog_all(int *n);
/* 1 if a file name is safe to create in the download folder: [A-Za-z0-9._+-], 1–127 bytes, no leading '.' or '-' */
int lb_file_name_ok(const char *s);
/* 1 if host is allowed by the entry (exact, or a ".suffix" rule matching a proper subdomain) */
int lb_host_allowed(const LbEntry *e, const char *host);
/* test builds: load a fixture catalog in the line format above; 0 ok. Release builds: always -1. */
int lb_catalog_load_file(const char *path);

#endif
