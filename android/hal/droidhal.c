/* droidhal.c — LordOS's sensors and location for Android (stage A3 prototype; test virtual machines only).
 *
 * Two host-side HALs, android.hardware.sensors@1.0::ISensors/default and android.hardware.gnss@1.0::IGnss/default,
 * served over hwbinder with no Android library and no
 * libgbinder: raw BINDER_WRITE_READ, HIDL's parcel layout written by hand. Android's own sensors HAL in Waydroid's
 * vendor image steps aside when waydroid.stub_sensors_hal=0 (lord-droid --sensors), and Android's sensorservice
 * finds this one through hwservicemanager.
 *
 *   droidhal --system-uid UID [--hwbinder PATH] [--fd N] [--no-sensors] [--gnss]
 *                                               (PATH default /dev/hwbinder; --fd: an fd already open, as LordOS's
 *                                                admin.c would hand it to the sandboxed agent; UID: Android's `system`
 *                                                (AID 1000) as this process sees it, the container's base + 1000 from
 *                                                the host, 1000 from inside the container's user namespace)
 *   stdin: lines "accel X Y Z" (m/s², the screen's frame), "light LUX", "place LAT LON ACCURACY_M" (the place the
 *   person lent: a city centre from LordOS's offline list, never a GPS fix of the host) and "noplace" (location
 *   taken back: no more fixes). No accel line = a slow synthetic tilt.
 *
 * The IGnss HAL needs a VINTF entry Waydroid's vendor image lacks: lord-droid --location binds an edited copy of
 * /vendor/etc/vintf/manifest.xml with one more <hal> (android.hardware.gnss@1.0::IGnss/default).
 *
 * In LordOS the readings come from lord-server (hw/accel.c already reads the IIO accelerometer for automatic
 * rotation) over a socket, only while the person lends "motion sensors" to Android; this process never opens a
 * sysfs or device file of its own. The binder data it receives is untrusted: every read is bounds-checked against
 * the transaction's own buffer.
 *
 * Who may call: /dev/hwbinder is open to every Android process and the container runs without SELinux, so the
 * IGnss and ISensors methods answer only Android's `system` uid (system_server, where sensorservice and the GNSS
 * service live; the kernel gives the caller's euid in droidhal's own user namespace); anyone else gets EX_SECURITY.
 * The IGnss callback has one owner (the process that set it) until its binder dies: setCallback, start and stop from
 * another process are refused. ISensors poll never holds more than one looper thread, and returns empty after
 * POLL_IDLE_MS when no sensor is active instead of blocking. The HIDL base methods (interfaceChain, ping, ...)
 * answer anyone: hwservicemanager calls them while registering.
 *
 * Only the ioctls BINDER_WRITE_READ, BINDER_VERSION and BINDER_SET_MAX_THREADS are used (the X8 filter). */
#include <errno.h>
#include <fcntl.h>
#include <linux/android/binder.h>
#include <math.h>
#include <poll.h>
#include <pthread.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <time.h>
#include <unistd.h>

#define PK(a, b, c, d) (((uint32_t)(a) << 24) | ((b) << 16) | ((c) << 8) | (d))
#define HIDL_CHAIN   PK(0x0f, 'C', 'H', 'N')
#define HIDL_DESC    PK(0x0f, 'D', 'S', 'C')
#define HIDL_HASH    PK(0x0f, 'H', 'S', 'H')
#define HIDL_PING    PK(0x0f, 'P', 'N', 'G')
#define HIDL_INFO    PK(0x0f, 'R', 'E', 'F')
#define HIDL_SYSPROP PK(0x0f, 'S', 'Y', 'S')
#define HIDL_INSTR   PK(0x0f, 'I', 'N', 'T')

#define IFACE "android.hardware.sensors@1.0::ISensors"
#define IBASE "android.hidl.base@1.0::IBase"
#define ISM   "android.hidl.manager@1.0::IServiceManager"
#define IGNSS "android.hardware.gnss@1.0::IGnss"
#define IGNSSCB "android.hardware.gnss@1.0::IGnssCallback"

enum { S_GETLIST = 1, S_OPMODE, S_ACTIVATE, S_POLL, S_BATCH, S_FLUSH, S_INJECT, S_REGDIRECT, S_UNREGDIRECT, S_CFGDIRECT };
enum { RES_OK = 0, RES_BAD_VALUE = -22, RES_INVALID_OP = -38 };
enum { T_ACCEL = 1, T_LIGHT = 5, T_META = 0 };

static int bfd = -1;
static int dbg;
static uint32_t sys_uid = (uint32_t)-1;     /* --system-uid: Android's `system` as the kernel names it to us */
#define EX_SECURITY (-1)                    /* ::android::hardware::Status exception code */
#define POLL_IDLE_MS 1000
static int poll_idle_ms = POLL_IDLE_MS;     /* the tests set 0 */

/* ---- HIDL structures (64-bit layout) ---- */
typedef struct { uint64_t ptr; uint32_t size; uint8_t owns; uint8_t pad[3]; } HStr;     /* hidl_string, 16 */
typedef struct { uint64_t ptr; uint32_t size; uint8_t owns; uint8_t pad[3]; } HVec;     /* hidl_vec, 16 */
typedef struct {
    int32_t handle; uint32_t pad0; HStr name, vendor; int32_t version, type; HStr typestr;
    float maxRange, resolution, power; int32_t minDelay; uint32_t fifoRes, fifoMax; HStr perm;
    int32_t maxDelay; uint32_t flags;
} SensorInfo;                                                                             /* 112 */
typedef struct { int64_t ts; int32_t handle, type; union { float f[16]; uint8_t raw[64]; } u; } Event;  /* 80 */
_Static_assert(sizeof(SensorInfo) == 112, "SensorInfo");
_Static_assert(sizeof(Event) == 80, "Event");

/* ---- parcel writer ---- */
typedef struct {
    uint8_t data[8192]; size_t n;
    binder_size_t offs[64]; size_t no;
    size_t sg;          /* bytes of scatter-gather buffers, each 8-aligned */
} Parcel;
static void p_raw(Parcel *p, const void *v, size_t len) {
    size_t a = (len + 3) & ~(size_t)3;
    if (p->n + a > sizeof p->data) { fprintf(stderr, "droidhal: parcel full\n"); exit(1); }
    memcpy(p->data + p->n, v, len);
    memset(p->data + p->n + len, 0, a - len);
    p->n += a;
}
static void p_i32(Parcel *p, int32_t v) { p_raw(p, &v, 4); }
static void p_cstr(Parcel *p, const char *s) { p_raw(p, s, strlen(s) + 1); }
/* a buffer object; returns its index (the "parent" handle of embedded buffers) */
static size_t p_buf(Parcel *p, const void *ptr, size_t len, int has_parent, size_t parent, size_t poff) {
    struct binder_buffer_object o;
    memset(&o, 0, sizeof o);
    o.hdr.type = BINDER_TYPE_PTR;
    o.flags = has_parent ? BINDER_BUFFER_FLAG_HAS_PARENT : 0;
    o.buffer = (binder_uintptr_t)(uintptr_t)ptr;
    o.length = len;
    o.parent = parent;
    o.parent_offset = poff;
    if (p->no >= 64) exit(1);
    p->offs[p->no] = p->n;
    p_raw(p, &o, sizeof o);
    p->sg += (len + 7) & ~(size_t)7;
    return p->no++;
}
static void p_hstr_emb(Parcel *p, const HStr *s, size_t parent, size_t poff) {
    p_buf(p, (const void *)(uintptr_t)s->ptr, s->size + 1, 1, parent, poff);
}
static HStr hs(const char *s) { HStr h = { (uint64_t)(uintptr_t)s, (uint32_t)strlen(s), 0, {0} }; return h; }

/* ---- binder plumbing ---- */
static int bwr(void *w, size_t wn, void *r, size_t rn, size_t *got) {
    struct binder_write_read b = { wn, 0, (binder_uintptr_t)(uintptr_t)w, rn, 0, (binder_uintptr_t)(uintptr_t)r };
    for (;;) {
        if (ioctl(bfd, BINDER_WRITE_READ, &b) == 0) break;
        if (errno != EINTR) return -1;
    }
    if (got) *got = b.read_consumed;
    return 0;
}
static void free_buffer(binder_uintptr_t buf) {
    struct { uint32_t cmd; binder_uintptr_t p; } __attribute__((packed)) c = { BC_FREE_BUFFER, buf };
    bwr(&c, sizeof c, NULL, 0, NULL);
}
static int send_parcel(uint32_t cmd, uint32_t handle, uint32_t code, Parcel *p, uint32_t flags) {
    struct { uint32_t cmd; struct binder_transaction_data_sg t; } __attribute__((packed)) c;
    memset(&c, 0, sizeof c);
    c.cmd = cmd;
    c.t.transaction_data.target.handle = handle;
    c.t.transaction_data.code = code;
    c.t.transaction_data.flags = flags | TF_ACCEPT_FDS;
    c.t.transaction_data.data_size = p->n;
    c.t.transaction_data.offsets_size = p->no * sizeof(binder_size_t);
    c.t.transaction_data.data.ptr.buffer = (binder_uintptr_t)(uintptr_t)p->data;
    c.t.transaction_data.data.ptr.offsets = (binder_uintptr_t)(uintptr_t)p->offs;
    c.t.buffers_size = p->sg;
    return bwr(&c, sizeof c, NULL, 0, NULL);
}

/* ---- incoming parcel reader (untrusted) ---- */
typedef struct Rd { const uint8_t *d; size_t n, at; int bad; } Rd;
static int32_t r_i32(Rd *r) {
    if (r->at + 4 > r->n) { r->bad = 1; return 0; }
    int32_t v; memcpy(&v, r->d + r->at, 4); r->at += 4; return v;
}
static int64_t r_i64(Rd *r) {
    if (r->at + 8 > r->n) { r->bad = 1; return 0; }
    int64_t v; memcpy(&v, r->d + r->at, 8); r->at += 8; return v;
}
static int r_token(Rd *r, const char *want) {   /* the interface token: a NUL-terminated string, 4-aligned */
    const uint8_t *e = r->at < r->n ? memchr(r->d + r->at, 0, r->n - r->at) : NULL;
    if (!e) { r->bad = 1; return 0; }
    size_t len = (size_t)(e - (r->d + r->at));
    int ok = len == strlen(want) && !memcmp(r->d + r->at, want, len);
    r->at += (len + 1 + 3) & ~(size_t)3;
    return ok;
}

/* ---- the sensors ---- */
static SensorInfo sensors[2];
static pthread_mutex_t mu = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t cv = PTHREAD_COND_INITIALIZER;
static int active[2];
static int64_t period_ns[2] = { 200000000, 200000000 };
static int64_t next_ns[2];
static int pending_flush[2];
static double accel[3] = { 0, 9.81, 0 }, lux = 120;
static int fed;

static int64_t now_ns(void) {
    struct timespec t;
    clock_gettime(CLOCK_BOOTTIME, &t);      /* Android's sensor timestamps are elapsedRealtimeNanos */
    return (int64_t)t.tv_sec * 1000000000 + t.tv_nsec;
}
static void init_sensors(void) {
    memset(sensors, 0, sizeof sensors);
    SensorInfo *a = &sensors[0];
    a->handle = 1; a->name = hs("LordOS accelerometer"); a->vendor = hs("LordOS"); a->version = 1;
    a->type = T_ACCEL; a->typestr = hs("android.sensor.accelerometer"); a->maxRange = 39.2f; a->resolution = 0.01f;
    a->power = 0.1f; a->minDelay = 10000; a->perm = hs(""); a->maxDelay = 1000000;
    a->flags = 0;                           /* continuous */
    SensorInfo *l = &sensors[1];
    l->handle = 2; l->name = hs("LordOS light"); l->vendor = hs("LordOS"); l->version = 1;
    l->type = T_LIGHT; l->typestr = hs("android.sensor.light"); l->maxRange = 65535; l->resolution = 1;
    l->power = 0.1f; l->minDelay = 0; l->perm = hs(""); l->maxDelay = 1000000;
    l->flags = 2;                           /* SENSOR_FLAG_ON_CHANGE_MODE */
}
static int idx_of(int32_t h) { return h == 1 ? 0 : h == 2 ? 1 : -1; }

static void w_status(Parcel *p) { p_i32(p, 0); }      /* ::android::hardware::Status::ok() */

static void reply_sensor_list(Parcel *p) {
    static HVec v;
    v.ptr = (uint64_t)(uintptr_t)sensors; v.size = 2; v.owns = 0;
    w_status(p);
    size_t pv = p_buf(p, &v, sizeof v, 0, 0, 0);
    size_t pa = p_buf(p, sensors, sizeof sensors, 1, pv, 0);
    for (size_t i = 0; i < 2; i++) {
        size_t base = i * sizeof(SensorInfo);
        p_hstr_emb(p, &sensors[i].name, pa, base + offsetof(SensorInfo, name));
        p_hstr_emb(p, &sensors[i].vendor, pa, base + offsetof(SensorInfo, vendor));
        p_hstr_emb(p, &sensors[i].typestr, pa, base + offsetof(SensorInfo, typestr));
        p_hstr_emb(p, &sensors[i].perm, pa, base + offsetof(SensorInfo, perm));
    }
}

/* poll: blocks until an active sensor is due (or a flush), then returns its events */
static __thread Event evbuf[8];
static int poll_busy;               /* a looper thread is already waiting in poll */
static void reply_poll(Parcel *p, int32_t max) {
    int n = 0, mine = 0;
    if (max > 8) max = 8;
    pthread_mutex_lock(&mu);
    /* only one poll waits at a time (sensorservice has one poll thread): a second one answers at once, empty, so
     * the other looper threads always stay free */
    if (poll_busy) max = 0;
    else mine = poll_busy = 1;
    int64_t idle_until = now_ns() + (int64_t)poll_idle_ms * 1000000;
    /* poll(0): sensorservice's "is the HAL alive" poke at connect time; answer at once with nothing */
    for (; max > 0;) {
        int64_t t = now_ns(), wake = t + 1000000000;
        for (int i = 0; i < 2 && n < max; i++) {
            if (pending_flush[i]) {   /* META_DATA_FLUSH_COMPLETE */
                Event *e = &evbuf[n++];
                memset(e, 0, sizeof *e);
                e->ts = 0; e->handle = 0; e->type = T_META;
                uint32_t what = 1, h = (uint32_t)sensors[i].handle;
                memcpy(e->u.raw, &what, 4);
                memcpy(e->u.raw + 4, &h, 4);   /* MetaData{what}; the flushed handle travels in sensorHandle */
                e->handle = sensors[i].handle;
                pending_flush[i] = 0;
            }
            if (!active[i] || n >= max) continue;
            if (t >= next_ns[i]) {
                Event *e = &evbuf[n++];
                memset(e, 0, sizeof *e);
                e->ts = t; e->handle = sensors[i].handle; e->type = sensors[i].type;
                if (i == 0) {
                    double x = accel[0], y = accel[1], z = accel[2];
                    if (!fed) {   /* synthetic: tilt slowly left and right */
                        double a = sin((double)t / 4e9) * 0.6;
                        x = 9.81 * sin(a); y = 9.81 * cos(a); z = 0.4;
                    }
                    e->u.f[0] = (float)x; e->u.f[1] = (float)y; e->u.f[2] = (float)z;
                    e->u.raw[12] = 3;     /* SensorStatus ACCURACY_HIGH */
                } else e->u.f[0] = (float)lux;
                next_ns[i] = t + period_ns[i];
            }
            if (active[i] && next_ns[i] < wake) wake = next_ns[i];
        }
        if (n) break;
        if (!active[0] && !active[1]) {     /* nothing to wait for: empty after POLL_IDLE_MS, never forever */
            if (t >= idle_until) break;
            if (idle_until < wake) wake = idle_until;
        }
        struct timespec ts;
        clock_gettime(CLOCK_REALTIME, &ts);
        int64_t d = wake - now_ns();
        if (d < 1000000) d = 1000000;
        ts.tv_sec += d / 1000000000; ts.tv_nsec += d % 1000000000;
        if (ts.tv_nsec >= 1000000000) { ts.tv_sec++; ts.tv_nsec -= 1000000000; }
        pthread_cond_timedwait(&cv, &mu, &ts);
    }
    if (mine) poll_busy = 0;
    pthread_mutex_unlock(&mu);
    static __thread HVec vd, va;
    vd.ptr = (uint64_t)(uintptr_t)evbuf; vd.size = (uint32_t)n; vd.owns = 0;
    va.ptr = 0; va.size = 0; va.owns = 0;
    w_status(p);
    p_i32(p, RES_OK);
    size_t pd = p_buf(p, &vd, sizeof vd, 0, 0, 0);
    p_buf(p, evbuf, (size_t)n * sizeof(Event), 1, pd, 0);
    size_t pa = p_buf(p, &va, sizeof va, 0, 0, 0);
    p_buf(p, NULL, 0, 1, pa, 0);
}

static void reply_chain(Parcel *p, const char *iface) {
    static __thread HStr names[2];
    static __thread HVec v;
    names[0] = hs(iface); names[1] = hs(IBASE);
    v.ptr = (uint64_t)(uintptr_t)names; v.size = 2;
    w_status(p);
    size_t pv = p_buf(p, &v, sizeof v, 0, 0, 0);
    size_t pa = p_buf(p, names, sizeof names, 1, pv, 0);
    p_hstr_emb(p, &names[0], pa, 0);
    p_hstr_emb(p, &names[1], pa, sizeof(HStr));
}
static void reply_hash(Parcel *p) {
    static uint8_t hashes[2][32];
    static HVec v;
    v.ptr = (uint64_t)(uintptr_t)hashes; v.size = 2;
    w_status(p);
    size_t pv = p_buf(p, &v, sizeof v, 0, 0, 0);
    p_buf(p, hashes, sizeof hashes, 1, pv, 0);
}


/* ---- GNSS: fixes from the place the person lent ---- */
typedef struct {
    uint16_t flags; uint16_t pad0[3]; double lat, lon, alt;
    float speed, bearing, hacc, vacc, sacc, bacc; int64_t utc_ms;
} GnssLocation;                                                                           /* 64 */
_Static_assert(sizeof(GnssLocation) == 64, "GnssLocation");
static struct flat_binder_object gnss_self;
static uint32_t gnss_cb;            /* handle of the framework's IGnssCallback, 0 = none */
static pid_t gnss_owner;            /* the process that set it (sender_pid); it alone may replace it, start, stop */
static uint8_t gnss_death;          /* its address is the death-notification cookie of gnss_cb */
static int gnss_on, have_place;
static double place[3];             /* lat, lon, accuracy m */
static pthread_mutex_t txmu = PTHREAD_MUTEX_INITIALIZER;
static int loop(int want_reply, struct Rd *reply_copy, uint8_t *keep, size_t keepn);

static void gnss_send_fix(void) {
    static GnssLocation l;
    pthread_mutex_lock(&mu);
    int go = gnss_on && have_place && gnss_cb;
    uint32_t h = gnss_cb;
    memset(&l, 0, sizeof l);
    l.flags = 1 | 16;                       /* HAS_LAT_LONG | HAS_HORIZONTAL_ACCURACY */
    l.lat = place[0]; l.lon = place[1]; l.hacc = (float)place[2];
    struct timespec ts;
    clock_gettime(CLOCK_REALTIME, &ts);
    l.utc_ms = (int64_t)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
    pthread_mutex_unlock(&mu);
    if (!go) return;
    pthread_mutex_lock(&txmu);
    Parcel *p = calloc(1, sizeof *p);
    p_cstr(p, IGNSSCB);
    p_buf(p, &l, sizeof l, 0, 0, 0);
    if (!send_parcel(BC_TRANSACTION_SG, h, 1 /* gnssLocationCb */, p, 0)) {
        static uint8_t keep[64];
        loop(1, NULL, keep, sizeof keep);
    }
    free(p);
    pthread_mutex_unlock(&txmu);
}
static void *gnss_thread(void *x) {   /* not a looper: it only sends (and reads its own replies) */
    (void)x;
    for (;;) { sleep(1); gnss_send_fix(); }
    return NULL;
}
/* drops our references to a callback handle and its death notification (BC_* to the kernel; nothing if 0) */
static void gnss_release(uint32_t h, int clear_death) {
    if (!h) return;
    struct { uint32_t c; uint32_t h; binder_uintptr_t ck; } __attribute__((packed)) cd =
        { BC_CLEAR_DEATH_NOTIFICATION, h, (binder_uintptr_t)(uintptr_t)&gnss_death };
    if (clear_death) bwr(&cd, sizeof cd, NULL, 0, NULL);
    struct { uint32_t c1, h1, c2, h2; } __attribute__((packed)) a = { BC_RELEASE, h, BC_DECREFS, h };
    bwr(&a, sizeof a, NULL, 0, NULL);
}
/* BR_DEAD_BINDER: the owner's callback died (system_server restarted): no owner, GNSS stopped */
static void gnss_dead(binder_uintptr_t cookie) {
    if (cookie != (binder_uintptr_t)(uintptr_t)&gnss_death) return;
    pthread_mutex_lock(&mu);
    uint32_t h = gnss_cb;
    gnss_cb = 0; gnss_owner = 0; gnss_on = 0;
    pthread_mutex_unlock(&mu);
    struct { uint32_t c; binder_uintptr_t ck; } __attribute__((packed)) d = { BC_DEAD_BINDER_DONE, cookie };
    bwr(&d, sizeof d, NULL, 0, NULL);
    gnss_release(h, 0);
    fprintf(stderr, "droidhal: gnss callback died\n");
}
static void gnss_tx(uint32_t code, Rd *r, Parcel *p, const struct binder_transaction_data *t) {
    pid_t from = (pid_t)t->sender_pid;
    switch (code) {
    case 1: {   /* setCallback(IGnssCallback) -> bool */
        int ok = r_token(r, IGNSS);
        const uint8_t *d = r->d;
        uint32_t h = 0;
        /* the callback is the one object in this transaction: a handle the kernel gave us */
        if (ok && t->offsets_size == sizeof(binder_size_t)) {
            binder_size_t off;
            memcpy(&off, (const void *)(uintptr_t)t->data.ptr.offsets, sizeof off);
            if (off + sizeof(struct flat_binder_object) <= t->data_size) {
                struct flat_binder_object fo;
                memcpy(&fo, d + off, sizeof fo);
                if (fo.hdr.type == BINDER_TYPE_HANDLE) h = fo.handle;
            }
        }
        uint32_t old = 0;
        int fresh = 0;
        if (h) {
            pthread_mutex_lock(&mu);
            if (gnss_cb && gnss_owner != from) h = 0;      /* one owner: another process can't take the fixes */
            else if (gnss_cb != h) { old = gnss_cb; gnss_cb = h; gnss_owner = from; fresh = 1; }
            pthread_mutex_unlock(&mu);
            if (!h) fprintf(stderr, "droidhal: gnss setCallback refused (pid %d is not the owner)\n", (int)from);
        }
        if (fresh) {
            struct { uint32_t c1, h1, c2, h2, c3, h3; binder_uintptr_t ck; } __attribute__((packed)) a =
                { BC_INCREFS, h, BC_ACQUIRE, h, BC_REQUEST_DEATH_NOTIFICATION, h, (binder_uintptr_t)(uintptr_t)&gnss_death };
            bwr(&a, sizeof a, NULL, 0, NULL);
            gnss_release(old, 1);                           /* the owner replaced its own callback */
            fprintf(stderr, "droidhal: gnss callback set (handle %u, pid %d)\n", h, (int)from);
        }
        w_status(p); p_i32(p, h ? 1 : 0); break;
    }
    case 2: case 3: {   /* start / stop -> bool: only the callback's owner (or anyone allowed while there is none) */
        pthread_mutex_lock(&mu);
        int ok = !gnss_cb || gnss_owner == from;
        if (ok) gnss_on = code == 2;
        pthread_mutex_unlock(&mu);
        fprintf(stderr, "droidhal: gnss %s%s\n", code == 2 ? "start" : "stop", ok ? "" : " refused (not the owner)");
        w_status(p); p_i32(p, ok); break;
    }
    case 4: case 7: w_status(p); break;                         /* cleanup, deleteAidingData */
    case 5: case 6: case 8: w_status(p); p_i32(p, 1); break;    /* injectTime, injectLocation, setPositionMode */
    default:
        if (code >= 9 && code <= 18) {                           /* getExtension*: none */
            /* a null interface: the object's bytes with NO offset entry (libhwbinder does the same); listed as an
             * object, the kernel would make a node for binder 0 and the framework would call into it */
            struct flat_binder_object n;
            memset(&n, 0, sizeof n);
            n.hdr.type = BINDER_TYPE_BINDER;
            w_status(p);
            p_raw(p, &n, sizeof n);
        } else p_i32(p, -1);
    }
}

static struct flat_binder_object sens_self;
/* one incoming transaction -> its reply in p (the binder buffer is the caller's to free) */
static void dispatch(const struct binder_transaction_data *t, Parcel *p) {
    Rd r = { (const uint8_t *)(uintptr_t)t->data.ptr.buffer, t->data_size, 0, 0 };
    uint32_t code = t->code;
    int is_gnss = t->cookie == (binder_uintptr_t)(uintptr_t)&gnss_self;
    int is_sens = t->cookie == (binder_uintptr_t)(uintptr_t)&sens_self;
    if (!is_gnss && !is_sens) { p_i32(p, -1); return; }    /* not one of ours */
    if (dbg) fprintf(stderr, "droidhal: %s tx code %#x size %llu euid %u\n", is_gnss ? "gnss" : "sensors", code, (unsigned long long)t->data_size, (unsigned)t->sender_euid);
    /* the interfaces' own methods: Android's system uid only (any app can open /dev/hwbinder) */
    if (code < 0x0f000000 && (sys_uid == (uint32_t)-1 || t->sender_euid != sys_uid)) {
        static int said;
        if (!said++) fprintf(stderr, "droidhal: refused %s call %u from uid %u (only Android's system)\n", is_gnss ? "gnss" : "sensors", code, (unsigned)t->sender_euid);
        p_i32(p, EX_SECURITY);
        return;
    }
    if (is_gnss && code < 0x0f000000) gnss_tx(code, &r, p, t);
    else switch (code) {
    case HIDL_CHAIN: reply_chain(p, is_gnss ? IGNSS : IFACE); break;
    case HIDL_DESC: { static __thread HStr d; d = hs(is_gnss ? IGNSS : IFACE); w_status(p); size_t x = p_buf(p, &d, sizeof d, 0, 0, 0); p_hstr_emb(p, &d, x, 0); break; }
    case HIDL_HASH: reply_hash(p); break;
    case HIDL_PING: case HIDL_SYSPROP: case HIDL_INSTR: w_status(p); break;
    case HIDL_INFO: {
        static struct { int32_t pid; uint32_t pad; uint64_t ptr; int32_t arch; uint32_t pad2; } info;
        info.pid = -1; info.ptr = 0; info.arch = 2;   /* IS_64BIT */
        w_status(p); p_buf(p, &info, sizeof info, 0, 0, 0); break;
    }
    case S_GETLIST: r_token(&r, IFACE); reply_sensor_list(p); break;
    case S_OPMODE: r_token(&r, IFACE); w_status(p); p_i32(p, r_i32(&r) == 0 ? RES_OK : RES_BAD_VALUE); break;
    case S_ACTIVATE: {
        int ok = r_token(&r, IFACE);
        int32_t h = r_i32(&r), en = r_i32(&r) & 0xff;
        int i = idx_of(h);
        if (ok && !r.bad && i >= 0) {
            pthread_mutex_lock(&mu); active[i] = en; next_ns[i] = now_ns(); pthread_cond_broadcast(&cv); pthread_mutex_unlock(&mu);
            fprintf(stderr, "droidhal: %s %s\n", sensors[i].typestr.ptr ? (const char *)(uintptr_t)sensors[i].typestr.ptr : "?", en ? "on" : "off");
        }
        w_status(p); p_i32(p, ok && !r.bad && i >= 0 ? RES_OK : RES_BAD_VALUE); break;
    }
    case S_POLL: { r_token(&r, IFACE); int32_t m = r_i32(&r); reply_poll(p, r.bad ? 1 : m); break; }
    case S_BATCH: {
        int ok = r_token(&r, IFACE);
        int32_t h = r_i32(&r); int64_t per = r_i64(&r); (void)r_i64(&r);
        int i = idx_of(h);
        if (ok && !r.bad && i >= 0) {
            if (per < 10000000) per = 10000000;       /* at most 100 Hz */
            if (per > 1000000000) per = 1000000000;
            pthread_mutex_lock(&mu); period_ns[i] = per; pthread_cond_broadcast(&cv); pthread_mutex_unlock(&mu);
        }
        w_status(p); p_i32(p, ok && !r.bad && i >= 0 ? RES_OK : RES_BAD_VALUE); break;
    }
    case S_FLUSH: {
        int ok = r_token(&r, IFACE); int i = idx_of(r_i32(&r));
        if (ok && !r.bad && i >= 0) { pthread_mutex_lock(&mu); pending_flush[i] = 1; pthread_cond_broadcast(&cv); pthread_mutex_unlock(&mu); }
        w_status(p); p_i32(p, ok && !r.bad && i >= 0 ? RES_OK : RES_BAD_VALUE); break;
    }
    case S_INJECT: w_status(p); p_i32(p, RES_INVALID_OP); break;
    case S_REGDIRECT: w_status(p); p_i32(p, RES_INVALID_OP); p_i32(p, -1); break;
    case S_UNREGDIRECT: w_status(p); p_i32(p, RES_INVALID_OP); break;
    case S_CFGDIRECT: w_status(p); p_i32(p, RES_INVALID_OP); p_i32(p, -1); break;
    default: p_i32(p, -1 /* EX_* : unknown */); break;
    }
}

static void handle_tx(struct binder_transaction_data *t) {
    Parcel *p = calloc(1, sizeof *p);
    if (!p) exit(1);
    dispatch(t, p);
    free_buffer(t->data.ptr.buffer);
    if (!(t->flags & TF_ONE_WAY)) send_parcel(BC_REPLY_SG, 0, 0, p, 0);
    free(p);
}

/* reads and dispatches until a reply arrives (want_reply) or forever */
static int loop(int want_reply, struct Rd *reply_copy, uint8_t *keep, size_t keepn) {
    uint8_t rb[4096];
    for (;;) {
        size_t got = 0;
        if (bwr(NULL, 0, rb, sizeof rb, &got)) { perror("droidhal: BINDER_WRITE_READ"); return -1; }
        size_t at = 0;
        while (at + 4 <= got) {
            uint32_t cmd; memcpy(&cmd, rb + at, 4); at += 4;
            size_t sz = _IOC_SIZE(cmd);
            if (at + sz > got) return -1;
            const uint8_t *arg = rb + at;
            at += sz;
            switch (cmd) {
            case BR_NOOP: case BR_TRANSACTION_COMPLETE: case BR_SPAWN_LOOPER: case BR_FINISHED: break;
            case BR_INCREFS: case BR_ACQUIRE: {
                struct { uint32_t c; struct binder_ptr_cookie pc; } __attribute__((packed)) d;
                d.c = cmd == BR_INCREFS ? BC_INCREFS_DONE : BC_ACQUIRE_DONE;
                memcpy(&d.pc, arg, sizeof d.pc);
                bwr(&d, sizeof d, NULL, 0, NULL);
                break;
            }
            case BR_RELEASE: case BR_DECREFS: case BR_CLEAR_DEATH_NOTIFICATION_DONE: break;
            case BR_DEAD_BINDER: {
                binder_uintptr_t ck;
                memcpy(&ck, arg, sizeof ck);
                gnss_dead(ck);
                break;
            }
            case BR_TRANSACTION: case BR_TRANSACTION_SEC_CTX: {
                struct binder_transaction_data t;
                memcpy(&t, arg, sizeof t);
                handle_tx(&t);
                break;
            }
            case BR_REPLY: {
                struct binder_transaction_data t;
                memcpy(&t, arg, sizeof t);
                size_t n = t.data_size < keepn ? t.data_size : keepn;
                memcpy(keep, (const void *)(uintptr_t)t.data.ptr.buffer, n);
                if (reply_copy) { reply_copy->d = keep; reply_copy->n = n; reply_copy->at = 0; reply_copy->bad = 0; }
                free_buffer(t.data.ptr.buffer);
                if (want_reply) return 0;
                break;
            }
            case BR_DEAD_REPLY: case BR_FAILED_REPLY: fprintf(stderr, "droidhal: transaction failed (%#x)\n", cmd); if (want_reply) return -1; break;
            default: if (dbg) fprintf(stderr, "droidhal: BR %#x\n", cmd); break;
            }
        }
    }
}
static void *looper(void *x) {
    (void)x;
    uint32_t c = BC_ENTER_LOOPER;     /* not REGISTER: the kernel never asked for this thread */
    bwr(&c, sizeof c, NULL, 0, NULL);
    loop(0, NULL, NULL, 0);
    return NULL;
}

/* stdin feed: "accel X Y Z" / "light LUX" (in LordOS: lord-server's readings over the agent's socket) */
static void *feeder(void *x) {
    (void)x;
    char line[128];
    while (fgets(line, sizeof line, stdin)) {
        double a, b, c;
        pthread_mutex_lock(&mu);
        if (sscanf(line, "accel %lf %lf %lf", &a, &b, &c) == 3 && fabs(a) < 200 && fabs(b) < 200 && fabs(c) < 200) {
            accel[0] = a; accel[1] = b; accel[2] = c; fed = 1;
        } else if (sscanf(line, "place %lf %lf %lf", &a, &b, &c) == 3 && fabs(a) <= 90 && fabs(b) <= 180 &&
                   c >= 100 && c <= 100000) {
            place[0] = a; place[1] = b; place[2] = c; have_place = 1;
        } else if (!strncmp(line, "noplace", 7)) {
            have_place = 0;
        } else if (sscanf(line, "light %lf", &a) == 1 && a >= 0 && a < 200000) {
            lux = a;
            next_ns[1] = 0;            /* on change: report now */
        }
        pthread_cond_broadcast(&cv);
        pthread_mutex_unlock(&mu);
    }
    return NULL;
}

/* hwservicemanager (handle 0): add(name, obj); the add's own interfaceChain call tells it which interface */
static int sm_add(struct flat_binder_object *obj, const char *what) {
    static HStr name;
    Parcel *p = calloc(1, sizeof *p);
    p_cstr(p, ISM);
    name = hs("default");
    size_t pn = p_buf(p, &name, sizeof name, 0, 0, 0);
    p_hstr_emb(p, &name, pn, 0);
    memset(obj, 0, sizeof *obj);
    obj->hdr.type = BINDER_TYPE_BINDER;
    obj->flags = FLAT_BINDER_FLAG_ACCEPTS_FDS | 0x7f;
    obj->binder = (binder_uintptr_t)(uintptr_t)obj;
    obj->cookie = (binder_uintptr_t)(uintptr_t)obj;
    p->offs[p->no++] = p->n;
    p_raw(p, obj, sizeof *obj);
    pthread_mutex_lock(&txmu);
    int r = send_parcel(BC_TRANSACTION_SG, 0, 2 /* add */, p, 0);
    static uint8_t keep[256];
    Rd rep;
    if (!r) r = loop(1, &rep, keep, sizeof keep);
    pthread_mutex_unlock(&txmu);
    free(p);
    if (r) { fprintf(stderr, "droidhal: add %s failed\n", what); return -1; }
    int32_t st = r_i32(&rep), ok = r_i32(&rep) & 0xff;
    fprintf(stderr, "droidhal: hwservicemanager add(%s/default): status %d, %s\n", what, st, ok ? "registered" : "refused");
    return st || !ok ? -1 : 0;
}

#ifndef DROIDHAL_TEST
int main(int argc, char **argv) {
    const char *dev = "/dev/hwbinder";
    int want_sensors = 1, want_gnss = 0;
    dbg = getenv("DROIDHAL_DEBUG") != NULL;
    for (int i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "--hwbinder") && i + 1 < argc) dev = argv[++i];
        else if (!strcmp(argv[i], "--fd") && i + 1 < argc) bfd = atoi(argv[++i]);
        else if (!strcmp(argv[i], "--no-sensors")) want_sensors = 0;
        else if (!strcmp(argv[i], "--gnss")) want_gnss = 1;
        else if (!strcmp(argv[i], "--system-uid") && i + 1 < argc) {
            char *e;
            unsigned long u = strtoul(argv[++i], &e, 10);
            if (*e || !argv[i][0] || u >= 0xffffffffUL) { fprintf(stderr, "droidhal: bad --system-uid\n"); return 2; }
            sys_uid = (uint32_t)u;
        }
        else { fprintf(stderr, "usage: droidhal --system-uid UID [--hwbinder PATH | --fd N] [--no-sensors] [--gnss]\n"); return 2; }
    }
    if (sys_uid == (uint32_t)-1) { fprintf(stderr, "droidhal: --system-uid is required (Android's system uid as seen here)\n"); return 2; }
    if (bfd < 0) bfd = open(dev, O_RDWR | O_CLOEXEC);
    if (bfd < 0) { perror(dev); return 1; }
    struct binder_version v;
    if (ioctl(bfd, BINDER_VERSION, &v) || v.protocol_version != BINDER_CURRENT_PROTOCOL_VERSION) {
        fprintf(stderr, "droidhal: binder protocol mismatch\n"); return 1;
    }
    if (mmap(NULL, 1024 * 1024 - 8192, PROT_READ, MAP_PRIVATE | MAP_NORESERVE, bfd, 0) == MAP_FAILED) { perror("mmap"); return 1; }
    uint32_t maxt = 4;
    ioctl(bfd, BINDER_SET_MAX_THREADS, &maxt);
    init_sensors();

    pthread_t th;
    for (int i = 0; i < 3; i++) pthread_create(&th, NULL, looper, NULL);
    pthread_create(&th, NULL, feeder, NULL);
    uint32_t enter = BC_ENTER_LOOPER;
    bwr(&enter, sizeof enter, NULL, 0, NULL);
    if (want_sensors && sm_add(&sens_self, IFACE)) return 1;
    if (want_gnss) {
        if (sm_add(&gnss_self, IGNSS)) return 1;
        pthread_create(&th, NULL, gnss_thread, NULL);
    }
    loop(0, NULL, NULL, 0);
    return 0;
}
#endif
