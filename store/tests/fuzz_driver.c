/* fuzz_driver.c — a small mutation driver for fdroid_fuzz.c where clang's libFuzzer runtime isn't installed (Debian:
 * libclang-rt-19-dev). Built with gcc's ASan + UBSan. Usage: build/fdroid-fuzz-gcc <seconds> <seed files...>
 * Mutations: byte flips, random bytes, JSON/ZIP tokens, truncation, duplication of a slice, splicing two seeds. */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

int LLVMFuzzerTestOneInput(const uint8_t *d, size_t n);

static uint64_t s = 88172645463325252ull;
static uint64_t rnd(void) { s ^= s << 13; s ^= s >> 7; s ^= s << 17; return s; }

int main(int argc, char **argv) {
    if (argc < 3) { fprintf(stderr, "usage: %s <seconds> <seeds...>\n", argv[0]); return 2; }
    int secs = atoi(argv[1]), ns = argc - 2;
    uint8_t **seed = calloc((size_t)ns, sizeof *seed);
    size_t *sl = calloc((size_t)ns, sizeof *sl), cap = 0;
    for (int i = 0; i < ns; i++) {
        FILE *f = fopen(argv[i + 2], "rb");
        if (!f) { perror(argv[i + 2]); return 2; }
        fseek(f, 0, SEEK_END);
        sl[i] = (size_t)ftell(f);
        fseek(f, 0, SEEK_SET);
        seed[i] = malloc(sl[i] + 1);
        if (fread(seed[i], 1, sl[i], f) != sl[i]) return 2;
        fclose(f);
        if (sl[i] > cap) cap = sl[i];
        LLVMFuzzerTestOneInput(seed[i], sl[i]);
    }
    cap = cap * 2 + 1024;
    uint8_t *b = malloc(cap);
    static const char *tok[] = { "{", "}", "[", "]", "\"", ":", ",", "\\u", "\\ud800", "null", "-1", "1e999", "PK\x03\x04", "PK\x01\x02",
                                 "PK\x05\x06", "\x30\x82", "\xff\xff\xff\xff", "\t", "\n", "\xe2\x80\xae", "/../", "\"versionCode\":" };
    time_t end = time(NULL) + secs;
    unsigned long runs = 0;
    while (time(NULL) < end) {
        int k = (int)(rnd() % (uint64_t)ns);
        size_t n = sl[k];
        memcpy(b, seed[k], n);
        int edits = 1 + (int)(rnd() % 6);
        for (int e = 0; e < edits && n > 1; e++) {
            size_t pos = 1 + rnd() % (n - 1);
            switch (rnd() % 6) {
            case 0: b[pos] ^= (uint8_t)(1u << (rnd() % 8)); break;
            case 1: b[pos] = (uint8_t)rnd(); break;
            case 2: {
                const char *t = tok[rnd() % (sizeof tok / sizeof *tok)];
                size_t tl = strlen(t);
                if (n + tl < cap) { memmove(b + pos + tl, b + pos, n - pos); memcpy(b + pos, t, tl); n += tl; }
                break;
            }
            case 3: n = pos; break;
            case 4: { size_t l = rnd() % 64; if (pos + l <= n && n + l < cap) { memmove(b + pos + l, b + pos, n - pos); n += l; } break; }
            case 5: {
                int o = (int)(rnd() % (uint64_t)ns);
                size_t from = rnd() % (sl[o] ? sl[o] : 1), l = rnd() % 256;
                if (from + l <= sl[o] && pos + l <= n) memcpy(b + pos, seed[o] + from, l);
                break;
            }
            }
        }
        LLVMFuzzerTestOneInput(b, n);
        runs++;
    }
    printf("fdroid-fuzz-gcc: %lu runs in %d s, no crash\n", runs, secs);
    fflush(stdout);
    for (int i = 0; i < ns; i++) free(seed[i]);
    free(seed);
    free(sl);
    free(b);
    return 0;
}
