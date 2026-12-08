/* fdroid_fuzz.c — libFuzzer target over everything lordos-bridge-fdroid parses: the first byte picks entry.jar (against
 * the test key), entry.json, index-v2.json, one line of the trusted check, an APK (--apk mode, apk.c) or a binary
 * AndroidManifest.xml alone. An APK that is accepted must make a P line the trusted side takes. Build: make fuzz (clang); run:
 * ./build/fdroid-fuzz -max_total_time=60 store/tests/fixtures/testrepo store/tests/fixtures/jars */
#include "../fdroid/apk.h"
#include "../fdroid/crypto.h"
#include "../fdroid/fdindex.h"
#include "../fdroid/jar.h"

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int sink(void *ud, const char *line, size_t n) {
    FdLine *l = ud;
    if (n && line[n - 1] == '\n') n--;
    if (fdline_parse(line, n, l)) {             /* the helper must never write a line the trusted side refuses */
        fprintf(stderr, "refused line: ");
        for (size_t i = 0; i < n; i++) fprintf(stderr, (unsigned char)line[i] < 0x20 || (unsigned char)line[i] >= 0x7f ? "\\x%02x" : "%c", (unsigned char)line[i]);
        fprintf(stderr, "\n");
        abort();
    }
    return 0;
}

int LLVMFuzzerTestOneInput(const uint8_t *d, size_t n) {
    static FdLine l;
    if (!n) return 0;
    uint8_t fp[32];
    hex_decode("3dfe2b84be9b0fbfe9a8dce65e898856c25aac504774df37fe1f6702c2bd7cf1", fp, 32);   /* store/tests/fixtures/fingerprint.txt */
    char why[256], cf[65];
    uint8_t *j;
    size_t jl;
    FdEntry e;
    ApkId id;
    char pl[512];
    switch (d[0] % 6) {
    case 0:
        if (!jar_verify_entry(d + 1, n - 1, fp, &j, &jl, cf, why, sizeof why)) free(j);
        break;
    case 1:
        fdentry_parse((const char *)d + 1, n - 1, &e, why, sizeof why);
        break;
    case 2: {
        long bad;
        fdindex_lines((const char *)d + 1, n - 1, "es-AR", sink, &l, &bad, why, sizeof why);
        break;
    }
    case 3:
        if (n - 1 <= FD_LINE_MAX) fdline_parse((const char *)d + 1, n - 1, &l);
        break;
    case 4:
        if (!apk_identity_mem(d + 1, n - 1, &id, why, sizeof why)) {
            int k = apk_line(&id, pl, sizeof pl);
            if (k < 2) abort();
            sink(&l, pl, (size_t)k);
        }
        break;
    case 5:
        apk_manifest(d + 1, n - 1, &id, why, sizeof why);
        break;
    }
    return 0;
}
