/* catalog.c — see catalog.h. */
#include "catalog.h"
#include "sha256.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#define SF_SYS "images/system/lineage/waydroid_x86_64/"
#define SF_VEN "images/vendor/waydroid_x86_64/"
#define SF_A "https://sourceforge.net/projects/waydroid/files/"
#define SF_B "https://downloads.sourceforge.net/project/waydroid/"
#define SF_HOSTS {"sourceforge.net", "downloads.sourceforge.net", ".dl.sourceforge.net"}, 3

#define VAN "lineage-20.0-20260927-VANILLA-waydroid_x86_64-system.zip"
#define GAP "lineage-20.0-20260927-GAPPS-waydroid_x86_64-system.zip"
#define VEN "lineage-20.0-20261022-MAINLINE-waydroid_x86_64-vendor.zip"

static const LbEntry builtin[] = {
    {"system-vanilla", "system-vanilla", "x86_64", VAN, 847449341ull,
     "053552725bf4ae25e2d3f7e6f1947203294aa9d73dc17fe1f3abe646e5d3bd8a",
     {SF_A SF_SYS VAN "/download", SF_B SF_SYS VAN}, 2, SF_HOSTS,
     "Waydroid project (LineageOS 20, Android 13)", "LineageOS/AOSP open-source licences",
     "Waydroid's OTA, via SourceForge's mirrors; SHA-256 from ota.waydro.id (2026-12-06)"},
    {"vendor", "vendor", "x86_64", VEN, 189818691ull,
     "91663c337013145208b6c533d7e1fa2a915a9864ddc8fc56966f40cd759648ac",
     {SF_A SF_VEN VEN "/download", SF_B SF_VEN VEN}, 2, SF_HOSTS,
     "Waydroid project (LineageOS 20 vendor, MAINLINE)", "LineageOS/AOSP open-source licences",
     "Waydroid's OTA, via SourceForge's mirrors; SHA-256 from ota.waydro.id (2026-12-06)"},
    {"system-gapps", "system-gapps", "x86_64", GAP, 1191198089ull,
     "1d79df0b17ab8f79d66fd3b5f94500cc02f1abe149cf8caa391380092ede6e2a",
     {SF_A SF_SYS GAP "/download", SF_B SF_SYS GAP}, 2, SF_HOSTS,
     "Waydroid project; contains Google's apps (Google's property)", "Google's apps are not licensed to LordOS",
     "downloaded only when the person runs `android play setup`; never shipped or mirrored by LordOS"},
    {"translator-general", "translator-general", "x86_64", "chromeos-recovery-general.bin.zip", 0, "",
     {""}, 0, {"dl.google.com"}, 1,
     "Google (libndk_translation, from a ChromeOS recovery image)", "proprietary, not redistributable",
     "not offered yet: board, version and SHA-256 are pinned only after the maintainer's legal check (hook X14)"},
    {"translator-games", "translator-games", "x86_64", "libhoudini-source.zip", 0, "",
     {""}, 0, {""}, 0,
     "Intel (libhoudini)", "proprietary, not redistributable",
     "not offered yet: no publisher source that we can pin has been confirmed (docs/ANDROID.md §5.1)"},
};

#ifdef LB_TESTING
/* copy s into d (n bytes); 0 ok, -1 if it does not fit */
static int cp(char *d, size_t n, const char *s) {
    size_t k = strlen(s);
    if (k >= n) return -1;
    memcpy(d, s, k + 1);
    return 0;
}

static LbEntry fixture[16];
static int nfixture = -1;
#endif

const LbEntry *lb_catalog_all(int *n) {
#ifdef LB_TESTING
    if (nfixture >= 0) { *n = nfixture; return fixture; }
#endif
    *n = (int)(sizeof builtin / sizeof builtin[0]);
    return builtin;
}

const LbEntry *lb_catalog_find(const char *id, const char *arch) {
    int n;
    const LbEntry *e = lb_catalog_all(&n);
    for (int i = 0; i < n; i++)
        if (!strcmp(e[i].id, id) && (!strcmp(e[i].arch, arch) || !strcmp(e[i].arch, "any"))) return &e[i];
    return NULL;
}

int lb_file_name_ok(const char *s) {
    size_t n = s ? strlen(s) : 0;
    if (!n || n > 127 || s[0] == '.' || s[0] == '-') return 0;
    for (; *s; s++) if (!isalnum((unsigned char)*s) && !strchr("._+-", *s)) return 0;
    return 1;
}

int lb_host_allowed(const LbEntry *e, const char *host) {
    size_t hn = strlen(host);
    if (!hn) return 0;
    for (int i = 0; i < e->nhost; i++) {
        const char *r = e->host[i];
        size_t rn = strlen(r);
        if (!rn) continue;
        if (r[0] == '.') {
            /* ".dl.sourceforge.net" matches "x.dl.sourceforge.net", never "dl.sourceforge.net.evil" or "evildl.sourceforge.net" */
            if (hn > rn && !strcasecmp(host + hn - rn, r)) return 1;
        } else if (!strcasecmp(host, r)) return 1;
    }
    return 0;
}

int lb_catalog_load_file(const char *path) {
#ifndef LB_TESTING
    (void)path;
    return -1;
#else
    FILE *f = fopen(path, "re");
    if (!f) return -1;
    char line[1024];
    int n = 0, bad = 0;
    LbEntry *cur = NULL;
    memset(fixture, 0, sizeof fixture);
    while (fgets(line, sizeof line, f)) {
        line[strcspn(line, "\r\n")] = 0;
        if (!line[0] || line[0] == '#') continue;
        char a[8][520];
        int k = sscanf(line, "%519s %519s %519s %519s %519s %519s %519s", a[0], a[1], a[2], a[3], a[4], a[5], a[6]);
        if (k == 7 && !strcmp(a[0], "entry") && n < 16) {
            cur = &fixture[n++];
            char *end;
            unsigned long long sz = strtoull(a[4], &end, 10);
            if (*end || !lb_file_name_ok(a[6]) || cp(cur->id, sizeof cur->id, a[1]) || cp(cur->slot, sizeof cur->slot, a[2]) ||
                cp(cur->arch, sizeof cur->arch, a[3]) || cp(cur->file, sizeof cur->file, a[6])) { bad = 1; break; }
            cur->size = sz;
            if (strcmp(a[5], "-") && (!lb_sha256_hex_ok(a[5]) || cp(cur->sha256, sizeof cur->sha256, a[5]))) { bad = 1; break; }
            cur->publisher = "fixture"; cur->licence = "test data"; cur->note = "fixture catalog (test build)";
        } else if (k == 2 && !strcmp(a[0], "url") && cur && cur->nurl < LB_URLS && !cp(cur->url[cur->nurl], 512, a[1])) {
            cur->nurl++;
        } else if (k == 2 && !strcmp(a[0], "host") && cur && cur->nhost < LB_HOSTS && !cp(cur->host[cur->nhost], 128, a[1])) {
            cur->nhost++;
        } else { bad = 1; break; }
    }
    fclose(f);
    if (bad) { nfixture = -1; return -1; }
    nfixture = n;
    return 0;
#endif
}
