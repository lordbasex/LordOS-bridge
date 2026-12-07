/* droidhal_test.c — droidhal's dispatch on crafted hwbinder transactions (no binder device: every BC_* write fails
 * harmlessly on fd -1): only Android's system uid reaches IGnss and ISensors, the GNSS callback has one owner until
 * its binder dies, start/stop belong to that owner, poll never blocks with no sensor active and never holds a second
 * looper thread, and truncated parcels get an error. Built with -fsanitize=address,undefined. */
#define DROIDHAL_TEST
#pragma GCC diagnostic ignored "-Wunused-function"     /* main()'s threads and registration aren't built here */
#include "../android/hal/droidhal.c"

static int fails;
#define CHECK(x) do { if (!(x)) { fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #x); fails++; } } while (0)

#define BASE   0x40000000u
#define SYSTEM (BASE + 1000u)
#define APP    (BASE + 10057u)

static uint8_t buf[512];
static binder_size_t offs[1];

/* a transaction to iface (&gnss_self or &sens_self) with the interface token, then extra bytes */
static struct binder_transaction_data tx(void *iface, uint32_t code, uint32_t euid, pid_t pid, const char *token,
                                         const void *extra, size_t extran) {
    struct binder_transaction_data t;
    memset(&t, 0, sizeof t);
    memset(buf, 0, sizeof buf);
    size_t n = 0;
    if (token) { size_t l = strlen(token) + 1; memcpy(buf, token, l); n = (l + 3) & ~(size_t)3; }
    if (extra) { memcpy(buf + n, extra, extran); n += extran; }
    t.code = code;
    t.cookie = (binder_uintptr_t)(uintptr_t)iface;
    t.sender_euid = euid;
    t.sender_pid = pid;
    t.data_size = n;
    t.data.ptr.buffer = (binder_uintptr_t)(uintptr_t)buf;
    t.data.ptr.offsets = (binder_uintptr_t)(uintptr_t)offs;
    return t;
}
static int32_t word(const Parcel *p, size_t i) { int32_t v = 0; if (p->n >= 4 * (i + 1)) memcpy(&v, p->data + 4 * i, 4); return v; }
static Parcel *call(struct binder_transaction_data t) {
    static Parcel p;
    memset(&p, 0, sizeof p);
    dispatch(&t, &p);
    return &p;
}
/* setCallback with a callback object (handle h) */
static Parcel *set_cb(uint32_t euid, pid_t pid, uint32_t h) {
    struct flat_binder_object fo;
    memset(&fo, 0, sizeof fo);
    fo.hdr.type = BINDER_TYPE_HANDLE;
    fo.handle = h;
    struct binder_transaction_data t = tx(&gnss_self, 1, euid, pid, IGNSS, &fo, sizeof fo);
    offs[0] = t.data_size - sizeof fo;
    t.offsets_size = sizeof(binder_size_t);
    return call(t);
}
static double secs(void) { struct timespec ts; clock_gettime(CLOCK_MONOTONIC, &ts); return (double)ts.tv_sec + ts.tv_nsec / 1e9; }
/* events in a poll reply: the length of its second buffer object / sizeof(Event) */
static long poll_events(const Parcel *p) {
    if (p->no < 2) return -1;
    struct binder_buffer_object o;
    memcpy(&o, p->data + p->offs[1], sizeof o);
    return (long)(o.length / sizeof(Event));
}

int main(void) {
    init_sensors();
    Parcel *p;

    /* no --system-uid: nothing reaches the interfaces */
    p = call(tx(&sens_self, S_GETLIST, SYSTEM, 10, IFACE, NULL, 0));
    CHECK(p->n == 4 && word(p, 0) == EX_SECURITY);
    sys_uid = SYSTEM;

    /* ISensors */
    p = call(tx(&sens_self, S_GETLIST, APP, 10, IFACE, NULL, 0));
    CHECK(p->n == 4 && word(p, 0) == EX_SECURITY && p->no == 0);
    p = call(tx(&sens_self, S_GETLIST, SYSTEM, 10, IFACE, NULL, 0));
    CHECK(word(p, 0) == 0 && p->no > 2);
    int32_t act[2] = { 1, 1 };
    p = call(tx(&sens_self, S_ACTIVATE, APP, 10, IFACE, act, sizeof act));
    CHECK(word(p, 0) == EX_SECURITY && !active[0]);
    p = call(tx(&sens_self, S_ACTIVATE, SYSTEM, 10, IFACE, act, 4));      /* truncated: no enable word */
    CHECK(word(p, 0) == 0 && word(p, 1) == RES_BAD_VALUE && !active[0]);
    p = call(tx(&sens_self, S_ACTIVATE, SYSTEM, 10, "wrong.iface", act, sizeof act));
    CHECK(word(p, 1) == RES_BAD_VALUE && !active[0]);
    int32_t maxev = 8;
    p = call(tx(&sens_self, S_POLL, APP, 10, IFACE, &maxev, 4));
    CHECK(p->n == 4 && word(p, 0) == EX_SECURITY);

    /* poll with nothing active: empty after the idle time, never forever */
    poll_idle_ms = 150;
    double t0 = secs();
    p = call(tx(&sens_self, S_POLL, SYSTEM, 10, IFACE, &maxev, 4));
    double dt = secs() - t0;
    CHECK(word(p, 0) == 0 && word(p, 1) == RES_OK && poll_events(p) == 0);
    CHECK(dt >= 0.1 && dt < 0.9);
    /* a second poll while one waits: at once, empty */
    poll_busy = 1;
    t0 = secs();
    p = call(tx(&sens_self, S_POLL, SYSTEM, 10, IFACE, &maxev, 4));
    CHECK(poll_events(p) == 0 && secs() - t0 < 0.05);
    poll_busy = 0;
    /* an active sensor: events at once */
    p = call(tx(&sens_self, S_ACTIVATE, SYSTEM, 10, IFACE, act, sizeof act));
    CHECK(word(p, 1) == RES_OK && active[0]);
    p = call(tx(&sens_self, S_POLL, SYSTEM, 10, IFACE, &maxev, 4));
    CHECK(poll_events(p) == 1 && !poll_busy);
    act[1] = 0;
    call(tx(&sens_self, S_ACTIVATE, SYSTEM, 10, IFACE, act, sizeof act));
    CHECK(!active[0]);

    /* HIDL base methods answer anyone (hwservicemanager calls them while registering) */
    p = call(tx(&sens_self, HIDL_PING, APP, 10, NULL, NULL, 0));
    CHECK(p->n == 4 && word(p, 0) == 0);
    p = call(tx(&gnss_self, HIDL_CHAIN, APP, 10, NULL, NULL, 0));
    CHECK(word(p, 0) == 0 && p->no > 0);
    /* not one of our objects */
    p = call(tx((void *)8, 1, SYSTEM, 10, NULL, NULL, 0));
    CHECK(p->n == 4 && word(p, 0) == -1);

    /* IGnss: an app can't set the callback, start or stop */
    p = set_cb(APP, 300, 7);
    CHECK(word(p, 0) == EX_SECURITY && gnss_cb == 0);
    p = call(tx(&gnss_self, 2, APP, 300, IGNSS, NULL, 0));
    CHECK(word(p, 0) == EX_SECURITY && !gnss_on);
    /* system_server (pid 100) owns it */
    p = set_cb(SYSTEM, 100, 7);
    CHECK(word(p, 0) == 0 && word(p, 1) == 1 && gnss_cb == 7 && gnss_owner == 100);
    p = call(tx(&gnss_self, 2, SYSTEM, 100, IGNSS, NULL, 0));
    CHECK(word(p, 1) == 1 && gnss_on);
    /* another process, even with the system uid, can't take it over or stop it */
    p = set_cb(SYSTEM, 200, 9);
    CHECK(word(p, 0) == 0 && word(p, 1) == 0 && gnss_cb == 7 && gnss_owner == 100);
    p = call(tx(&gnss_self, 3, SYSTEM, 200, IGNSS, NULL, 0));
    CHECK(word(p, 1) == 0 && gnss_on);
    /* the owner may replace its own callback */
    p = set_cb(SYSTEM, 100, 8);
    CHECK(word(p, 1) == 1 && gnss_cb == 8 && gnss_owner == 100);
    /* a setCallback without an object */
    p = call(tx(&gnss_self, 1, SYSTEM, 100, IGNSS, NULL, 0));
    CHECK(word(p, 1) == 0 && gnss_cb == 8);
    /* the owner's binder dies (framework restart): no owner, stopped; a new system_server takes it */
    gnss_dead(12345);
    CHECK(gnss_cb == 8);
    gnss_dead((binder_uintptr_t)(uintptr_t)&gnss_death);
    CHECK(gnss_cb == 0 && gnss_owner == 0 && !gnss_on);
    p = set_cb(SYSTEM, 200, 9);
    CHECK(word(p, 1) == 1 && gnss_cb == 9 && gnss_owner == 200);
    p = call(tx(&gnss_self, 3, SYSTEM, 200, IGNSS, NULL, 0));
    CHECK(word(p, 1) == 1 && !gnss_on);

    if (fails) { fprintf(stderr, "droidhal-test: %d FAILED\n", fails); return 1; }
    puts("droidhal-test: ok");
    return 0;
}
