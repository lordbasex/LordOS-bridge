/* share_fuzz.c — libFuzzer target over the share pieces that read untrusted bytes: the name cleaner and numbering,
 * LordOSShare's broadcast answer, the share-targets filter, the outbox index and the argument checks. Build: make
 * fuzz (gcc driver: build/share-fuzz-gcc <seconds> tests/share-seeds/<files>) or with clang -fsanitize=fuzzer. Byte 0 picks
 * the parser. */
#include "../android/launcher/share.h"
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

int LLVMFuzzerTestOneInput(const uint8_t *d, size_t n);

int LLVMFuzzerTestOneInput(const uint8_t *d, size_t n) {
    if (n < 1) return 0;
    static char buf[1 << 17], data[1 << 17], out[1 << 17];
    size_t l = n - 1 < sizeof buf - 1 ? n - 1 : sizeof buf - 1;
    memcpy(buf, d + 1, l);
    buf[l] = 0;
    switch (d[0] % 5) {
    case 0: {
        char o[SHARE_NAME_MAX + 1], k[SHARE_NAME_MAX + 1];
        size_t cl = share_name_clean(buf, l, o);
        if (cl != strlen(o) || cl == 0 || cl > SHARE_NAME_MAX || o[0] == '.' || strchr(o, '/')) abort();
        if (share_name_numbered(o, 2 + (unsigned)(l % (SHARE_NUMBER_MAX - 1)), k) || strlen(k) > SHARE_NAME_MAX) abort();
        break;
    }
    case 1: {
        int code;
        if (!share_am_result(buf, l, &code, data, sizeof data)) {
            share_exit_code(1, code, data);
            share_targets_filter(data, out, sizeof out);
        }
        break;
    }
    case 2:
        share_targets_filter(buf, out, sizeof out);
        break;
    case 3: {
        const char *name[SHARE_FILES_MAX];
        share_outbox_index(buf, l, name);
        break;
    }
    default:
        share_pkg_ok(buf, SHARE_PKG_MAX);
        share_drop_id_ok(buf);
        share_mime_ok(buf);
        break;
    }
    return 0;
}
