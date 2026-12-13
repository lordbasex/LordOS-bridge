/* fdroid_fuzz.c — libFuzzer target over everything lordos-bridge-fdroid parses: the first byte picks entry.jar (against
 * the test key), entry.json, index-v2.json, one line of the trusted check, an APK (--apk mode, apk.c) or a binary
 * AndroidManifest.xml alone, or a proof-of-rotation value (apk_lineage), an APK through --apk-verify (apk_verify; its output must be read back by
 * apk_vparse and written again to the same bytes), or --apk-verify output alone (apk_vparse). An APK that is accepted must
 * make a P line the trusted side takes. Build: make fuzz (clang); run:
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

/* the same value against its own last certificate as the signer: what a real APK carries */
static void lineage_last(const uint8_t *v, size_t n, ApkId *id) {
    const uint8_t *cert = NULL, *p = v + 4, *end = v + n;
    size_t cn = 0;
    if (n < 4) return;
    while (end - p >= 4) {
        uint32_t ln = p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24;
        if (ln > (size_t)(end - p) - 4) return;
        const uint8_t *node = p + 4;
        p += 4 + ln;
        if (ln < 8) return;
        uint32_t sl = node[0] | (uint32_t)node[1] << 8 | (uint32_t)node[2] << 16 | (uint32_t)node[3] << 24;
        if (sl > ln - 4 || sl < 4) return;
        uint32_t cl = node[4] | (uint32_t)node[5] << 8 | (uint32_t)node[6] << 16 | (uint32_t)node[7] << 24;
        if (cl > sl - 4) return;
        cert = node + 8;
        cn = cl;
    }
    if (!cert) return;
    char why[256], pl[1024];
    if (!apk_lineage(v, n, cert, cn, id, why, sizeof why)) {
        if (id->nlineage < 0 || id->nlineage > APK_LINEAGE_MAX) abort();
        snprintf(id->package, sizeof id->package, "org.a.b");
        memset(id->signer, 'a', 64);
        id->signer[64] = 0;
        id->min_sdk = 21;
        int k = apk_line(id, pl, sizeof pl);
        static FdLine l;
        if (k < 2) abort();
        sink(&l, pl, (size_t)k);
    }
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
    char pl[1024];
    switch (d[0] % 9) {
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
    case 6:                                     /* a proof-of-rotation value, its last certificate as the signer */
        memset(&id, 0, sizeof id);
        lineage_last(d + 1, n - 1, &id);
        break;
    case 7: {                                   /* --apk-verify: what it writes, the trusted side takes, exactly */
        static ApkVerified v, back;
        static char vo[APK_VOUT_MAX], again[APK_VOUT_MAX];
        if (!apk_verify_mem(d + 1, n - 1, &v, why, sizeof why)) {
            int k = apk_vlines(&v, vo, sizeof vo);
            if (k < 2 || apk_vparse(vo, (size_t)k, &back)) abort();
            if (apk_vlines(&back, again, sizeof again) != k || memcmp(again, vo, (size_t)k)) abort();
        }
        break;
    }
    case 8: {                                   /* the trusted side alone: what it accepts, it writes back the same */
        static ApkVerified v;
        static char again[APK_VOUT_MAX];
        if (n - 1 <= APK_VOUT_MAX && !apk_vparse((const char *)d + 1, n - 1, &v)) {
            int k = apk_vlines(&v, again, sizeof again);
            if (k != (int)(n - 1) || memcmp(again, d + 1, n - 1)) abort();
        }
        break;
    }
    }
    return 0;
}
