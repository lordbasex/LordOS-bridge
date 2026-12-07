/* droidhal_fuzz.c — libFuzzer target over droidhal's incoming parcels: every IGnss and ISensors method (and the HIDL
 * base ones) with arbitrary bytes, an arbitrary object offset and either caller uid. Build: make fuzz (gcc driver,
 * build/droidhal-fuzz-gcc <seconds> <seeds...>) or with clang -fsanitize=fuzzer. Input: byte 0 picks the code,
 * byte 1 the interface and caller, byte 2 an object offset, the rest is the parcel. */
#define DROIDHAL_TEST
#pragma GCC diagnostic ignored "-Wunused-function"     /* main()'s threads and registration aren't built here */
#include "../android/hal/droidhal.c"

int LLVMFuzzerTestOneInput(const uint8_t *d, size_t n);

static const uint32_t codes[] = { 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 18, 19, 0, HIDL_CHAIN, HIDL_DESC, HIDL_HASH,
                                  HIDL_PING, HIDL_INFO, HIDL_SYSPROP, HIDL_INSTR, 0x7fffffff };

int LLVMFuzzerTestOneInput(const uint8_t *d, size_t n) {
    static int once;
    if (!once) { once = 1; init_sensors(); sys_uid = 0x40000000u + 1000u; poll_idle_ms = 0; }
    if (n < 3) return 0;
    static Parcel p;
    static uint8_t data[2048];
    static binder_size_t off;
    size_t dn = n - 3 < sizeof data ? n - 3 : sizeof data;
    memcpy(data, d + 3, dn);
    struct binder_transaction_data t;
    memset(&t, 0, sizeof t);
    t.code = codes[d[0] % (sizeof codes / sizeof *codes)];
    t.cookie = (binder_uintptr_t)(uintptr_t)((d[1] & 1) ? (void *)&gnss_self : (void *)&sens_self);
    t.sender_euid = (d[1] & 2) ? sys_uid : 0x40000000u + 10000u + d[1];
    t.sender_pid = (d[1] >> 2) & 3;
    t.data_size = dn;
    t.data.ptr.buffer = (binder_uintptr_t)(uintptr_t)data;
    /* the kernel only lists objects that lie inside the data: keep that promise */
    off = d[2];
    if (off + sizeof(struct flat_binder_object) <= dn && (d[1] & 16)) t.offsets_size = sizeof off;
    t.data.ptr.offsets = (binder_uintptr_t)(uintptr_t)&off;
    memset(&p, 0, sizeof p);
    dispatch(&t, &p);
    /* the state the next input starts from */
    active[0] = active[1] = 0;
    pending_flush[0] = pending_flush[1] = 0;
    gnss_cb = 0; gnss_owner = 0; gnss_on = 0;
    return 0;
}
