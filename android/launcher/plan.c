/* plan.c — the parts of lord-droid that are pure logic: which uids, which paths, which Android properties.
 * Tested by tests/droid_test.c. */
#include "droid.h"
#include <stdio.h>
#include <errno.h>
#include <limits.h>
#include <fcntl.h>
#include <stdlib.h>
#include <string.h>
#include <signal.h>
#include <sys/mount.h>
#include <sys/stat.h>
#include <sys/sysmacros.h>
#include <unistd.h>

int droid_uid_ok(unsigned long uid) {
    return uid >= DROID_UID_MIN && uid <= DROID_UID_MAX;
}

/* One range per person, never overlapping: person 1000 gets 0x40000000.., 1001 the next 1 Mi uids, … */
uid_t droid_map_base(uid_t person) {
    if (!droid_uid_ok(person)) return (uid_t)-1;
    return (uid_t)(DROID_MAP_FIRST + (person - DROID_UID_MIN) * DROID_MAP_COUNT);
}

int droid_idmap_line(char *buf, size_t n, uid_t base) {
    if (base == (uid_t)-1) return -1;
    int w = snprintf(buf, n, "0 %u %u\n", (unsigned)base, DROID_MAP_COUNT);
    return w < 0 || (size_t)w >= n ? -1 : w;
}

int droid_name_ok(const char *s, size_t max) {
    if (!s || !s[0] || s[0] == '.' || s[0] == '-') return 0;
    size_t i = 0;
    for (; s[i]; i++) {
        char ch = s[i];
        if (i + 1 >= max) return 0;
        if (!((ch >= 'a' && ch <= 'z') || (ch >= 'A' && ch <= 'Z') || (ch >= '0' && ch <= '9') || ch == '.' ||
              ch == '_' || ch == '-'))
            return 0;
    }
    return 1;
}

int droid_cfg_paths(DroidCfg *c) {
    if (!droid_uid_ok(c->uid)) return -1;
    c->base = droid_map_base(c->uid);
    if (!c->images[0] && snprintf(c->images, sizeof c->images, "%s", DROID_IMAGES) >= (int)sizeof c->images) return -1;
    if (snprintf(c->data, sizeof c->data, "%s/%u/data", DROID_VARDIR, (unsigned)c->uid) >= (int)sizeof c->data) return -1;
    if (snprintf(c->run, sizeof c->run, "%s/%u", DROID_RUNDIR, (unsigned)c->uid) >= (int)sizeof c->run) return -1;
    if (snprintf(c->root, sizeof c->root, "%s/root", c->run) >= (int)sizeof c->root) return -1;
    if (snprintf(c->runtime, sizeof c->runtime, "/run/user/%u", (unsigned)c->uid) >= (int)sizeof c->runtime) return -1;
    if (!c->wayland[0]) strcpy(c->wayland, "wayland-0");
    return droid_name_ok(c->wayland, sizeof c->wayland) ? 0 : -1;
}

int droid_render_name_ok(const char *name) {
    if (!name || strncmp(name, "renderD", 7)) return 0;
    const char *d = name + 7;
    size_t n = strlen(d);
    if (n != 3) return 0;                           /* 128..255: always three digits, so no leading zeros */
    unsigned v = 0;
    for (size_t i = 0; i < n; i++) {
        if (d[i] < '0' || d[i] > '9') return 0;
        v = v * 10 + (unsigned)(d[i] - '0');
    }
    return v >= 128 && v <= 255;
}

int droid_render_dev_ok(const char *name, unsigned major, unsigned minor) {
    return droid_render_name_ok(name) && major == DROID_DRM_MAJOR && minor == (unsigned)atoi(name + 7);
}

const char *droid_vulkan_for_driver(const char *k) {
    if (!k) return NULL;
    if (!strcmp(k, "amdgpu")) return "radeon";      /* RADV */
    if (!strcmp(k, "i915") || !strcmp(k, "xe")) return "intel";   /* ANV (Gen9+; Gen7/8 would be intel_hasvk) */
    return NULL;
}

int droid_gralloc_ok(const char *g) {
    return g && (!strcmp(g, "minigbm_gbm_mesa") || !strcmp(g, "gbm"));
}

/* /vendor/waydroid.prop, the file Waydroid's images read at boot (Waydroid writes the same keys from
 * tools/helpers/lxc.py). Software rendering unless the render node is handed in.
 * ro.lordos.microg (docs/proto/microg-eval.md, M1): the gate of our image's microG signature spoofing. It is written
 * on every start, 0 or 1: a read-only property can be set once, and the container has no SELinux to stop an app from
 * setting a key the file left out. */
int droid_props(char *buf, size_t n, const DroidCfg *c) {
    int gpu = droid_render_name_ok(c->render);
    char gpuprops[160] = "debug.stagefright.ccodec=0\n";
    if (gpu && snprintf(gpuprops, sizeof gpuprops, "gralloc.gbm.device=/dev/dri/%s\n%s%s%s", c->render,
                        c->vulkan[0] ? "ro.hardware.vulkan=" : "", c->vulkan, c->vulkan[0] ? "\n" : "")
                   >= (int)sizeof gpuprops)
        return -1;
    int w = snprintf(buf, n,
        "# written by lord-droid\n"
        "sys.use_memfd=true\n"                      /* Debian's kernel has no ashmem: memfd instead */
        "ro.hardware.gralloc=%s\n"
        "ro.hardware.egl=%s\n"
        "%s"
        "ro.opengles.version=196609\n"
        "ro.vndk.lite=true\n"
        "waydroid.updater.disabled=true\n"
        "waydroid.tools_version=1.5.4\n"
        "waydroid.host.user=lordos\n"
        "waydroid.host.uid=%u\n"
        "waydroid.host.gid=%u\n"
        "waydroid.host_data_path=/data/media/0\n"
        "waydroid.xdg_runtime_dir=/run/xdg\n"
        "waydroid.pulse_runtime_path=" DROID_PULSE_DIR "\n"
        "waydroid.wayland_display=wayland-0\n"
        "waydroid.stub_sensors_hal=%d\n"
        "waydroid.background_start=true\n"
        "persist.waydroid.multi_windows=%s\n"
        "ro.product.waydroid.brand=LordOS\n"
        "ro.product.waydroid.manufacturer=LordOS\n"
        "ro.product.waydroid.model=LordOS Android\n"
        "ro.lordos.microg=%d\n",
        gpu ? (droid_gralloc_ok(c->gralloc) ? c->gralloc : "minigbm_gbm_mesa") : "default",
        gpu ? "mesa" : "swiftshader", gpuprops,
        DROID_HOST_AID, DROID_HOST_AID, c->sensors ? 0 : 1, c->multiwin ? "true" : "false", c->microg ? 1 : 0);
    if (w < 0 || (size_t)w >= n) return -1;
    /* the person's language and time zone for Android's first boot (--locale/--tz, validated by main.c) */
    if (c->locale[0]) w += snprintf(buf + w, n - (size_t)w, "persist.sys.locale=%s\n", c->locale);
    if (w < 0 || (size_t)w >= n) return -1;
    if (c->tz[0]) w += snprintf(buf + w, n - (size_t)w, "persist.sys.timezone=%s\n", c->tz);
    return w < 0 || (size_t)w >= n ? -1 : w;
}

/* QUERYCAP's driver and card, as v4l2loopback reports them for LordOS's Android camera device (devices.c):
 * 2 = "LordOS Android <uid>", this person's own; 1 = "LordOS Android", the one shared device of a single-person
 * computer (devices.c refuses it while another person's Android holds it); 0 = anything else. */
int droid_cam_caps_ok(const char *driver, const char *card, uid_t uid) {
    if (!driver || !card || strcmp(driver, "v4l2 loopback")) return 0;
    if (!strcmp(card, DROID_CAM_CARD)) return 1;
    char own[48];
    snprintf(own, sizeof own, "%s %u", DROID_CAM_CARD, (unsigned)uid);
    return droid_uid_ok(uid) && !strcmp(card, own) ? 2 : 0;
}

/* The device filter of lordos-android-<uid>.service (DevicePolicy=closed): set at start, and again whenever a
 * lent device is returned, so the filter never keeps a grant. The render node is added when --gpu. */
const char *const *droid_device_allow(void) {
    static const char *const list[] = {
        "DeviceAllow=/dev/binder rwm", "DeviceAllow=/dev/hwbinder rwm", "DeviceAllow=/dev/vndbinder rwm",
        "DeviceAllow=/dev/fuse rwm", "DeviceAllow=char-pts rw", "DeviceAllow=/dev/net/tun rw",
        "DeviceAllow=/dev/loop-control rw", "DeviceAllow=block-loop r", NULL };
    return list;
}

/* The camera lease's file name for a loopback (devices.c): camera-<major>-<minor>.lease */
int droid_lease_name(char *buf, size_t n, dev_t rdev) {
    int w = snprintf(buf, n, "camera-%u-%u.lease", major(rdev), minor(rdev));
    return w < 0 || (size_t)w >= n ? -1 : 0;
}
/* "uid=<n>\n" with a person's uid; 0 and *uid, or -1 */
int droid_lease_parse(const char *s, uid_t *uid) {
    if (strncmp(s, "uid=", 4)) return -1;
    char *end;
    unsigned long u = strtoul(s + 4, &end, 10);
    if (end == s + 4 || (*end && strcmp(end, "\n")) || !droid_uid_ok(u)) return -1;
    *uid = (uid_t)u;
    return 0;
}
/* Does systemd's DeviceAllow value (lines "<path> <rwm>") name hostp? Unparseable = yes (fail closed). */
int droid_allow_names(const char *out, const char *hostp) {
    size_t hl = strlen(hostp);
    for (const char *l = out; *l;) {
        const char *e = strchr(l, '\n');
        size_t len = e ? (size_t)(e - l) : strlen(l);
        if (len > hl && !strncmp(l, hostp, hl) && l[hl] == ' ') return 1;
        if (len >= 512) return 1;
        l += len + (e ? 1 : 0);
    }
    return 0;
}

const char *const droid_input_fifo[DROID_INPUT_FIFOS] = {
    "wl_touch_events", "wl_keyboard_events", "wl_pointer_events", "wl_tablet_events",
};
int droid_dev_input(int devdir, uid_t owner, gid_t group) {
    const char *const *fifos = droid_input_fifo;
    if (mkdirat(devdir, "input", 0775) && errno != EEXIST) return -1;
    int d = openat(devdir, "input", O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
    if (d < 0) return -1;
    int r = fchown(d, owner, group) || fchmod(d, 0775);
    for (int i = 0; !r && i < DROID_INPUT_FIFOS; i++)
        r = mkfifoat(d, fifos[i], 0660) || fchownat(d, fifos[i], owner, group, AT_SYMLINK_NOFOLLOW) ||
            fchmodat(d, fifos[i], 0660, 0);
    close(d);
    return r ? -1 : 0;
}

int droid_pasta_ns(char *out, size_t n, pid_t pid, const char *ns) {
    if (!out || !ns || pid <= 1 || (strcmp(ns, "user") && strcmp(ns, "net"))) return -1;
    int k = snprintf(out, n, "/proc/%d/ns/%s", (int)pid, ns);
    return k > 0 && (size_t)k < n ? 0 : -1;
}
int droid_pasta_argv(const char **argv, size_t max, const char *ids, const char *userns, const char *netns) {
    /* --dhcp-dns: in pasta mode DHCP carries no DNS servers unless asked (Android reads them only from DHCP) */
    const char *const a[] = { "pasta", "-f", "-q", "--runas", ids, "--config-net", "-I", "eth0", "--ipv4-only",
                              "--no-map-gw", "--map-host-loopback", "none", "--dns-forward", DROID_DNS_ADDR,
                              "--dhcp-dns", "-t", "none", "-u", "none", "-T", "none", "-U", "none",
                              "--userns", userns, "--netns", netns };
    size_t n = sizeof a / sizeof a[0];
    if (!argv || !ids || !userns || !netns || !*ids || !*userns || !*netns || max < n + 1) return -1;
    for (size_t i = 0; i < n; i++) argv[i] = a[i];
    argv[n] = NULL;
    return (int)n;
}

/* mountinfo: "ID PARENT MAJ:MIN ROOT POINT OPTS [OPTIONAL...] - FSTYPE SOURCE SUPER" */
static const char *mi_field(const char *line, int k) {      /* start of field k (0-based), or NULL */
    const char *s = line;
    for (int i = 0; i < k; i++) {
        s = strchr(s, ' ');
        if (!s) return NULL;
        s++;
    }
    return *s && *s != ' ' && *s != '\n' ? s : NULL;
}
int droid_mountinfo_propagates(const char *line) {
    const char *s = line ? mi_field(line, 6) : NULL;
    int prop = 0;
    if (!s) return -1;
    while (*s && *s != '\n') {
        size_t len = strcspn(s, " \n");
        if (len == 1 && *s == '-') return prop;
        if (len > 7 && (!strncmp(s, "shared:", 7) || !strncmp(s, "master:", 7))) prop = 1;
        s += len;
        if (*s == ' ') s++;
    }
    return -1;                          /* no " - " separator */
}
int droid_mountinfo_point(const char *line, char *out, size_t n) {
    const char *s = line ? mi_field(line, 4) : NULL;
    size_t o = 0;
    if (!s || !n) return -1;
    while (*s && *s != ' ' && *s != '\n') {
        int ch = (unsigned char)*s;
        if (*s == '\\') {
            if (s[1] < '0' || s[1] > '3' || s[2] < '0' || s[2] > '7' || s[3] < '0' || s[3] > '7') return -1;
            ch = (s[1] - '0') * 64 + (s[2] - '0') * 8 + (s[3] - '0');
            if (!ch) return -1;
            s += 4;
        } else
            s++;
        if (o + 1 >= n) return -1;
        out[o++] = (char)ch;
    }
    out[o] = 0;
    return o && out[0] == '/' ? 0 : -1;
}
int droid_path_beneath(const char *path, const char *dir) {
    size_t dl = dir ? strlen(dir) : 0;
    if (!path || dl < 2 || dir[0] != '/' || dir[dl - 1] == '/' || strncmp(path, dir, dl)) return 0;
    if (path[dl] != 0 && path[dl] != '/') return 0;
    for (const char *s = path; (s = strstr(s, "/..")); s += 3)       /* a mount point never holds "..": be strict */
        if (s[3] == 0 || s[3] == '/') return 0;
    return 1;
}

int droid_shared_map_line(char *buf, size_t n, unsigned long host_id, uid_t base, unsigned long android_id) {
    if (!buf || base == (uid_t)-1 || host_id == 0 || host_id > 0xFFFFFFFEul) return -1;   /* never root */
    if (android_id == 0 || android_id >= DROID_MAP_COUNT) return -1;                  /* never Android's root */
    int l = snprintf(buf, n, "%lu %lu 1\n", host_id, (unsigned long)base + android_id);
    return l < 0 || (size_t)l >= n ? -1 : l;
}

int droid_pkglist_uid(const char *buf, size_t n, const char *pkg, unsigned long *uid) {
    size_t pl = pkg ? strlen(pkg) : 0;
    int found = 0;
    unsigned long v = 0;
    if (!buf || !pkg || !pl || !uid || memchr(buf, 0, n)) return -1;
    for (size_t i = 0; i < n;) {
        const char *l = buf + i, *e = memchr(l, '\n', n - i);
        size_t ll = e ? (size_t)(e - l) : n - i;
        i += ll + 1;
        if (ll <= pl || memcmp(l, pkg, pl) || l[pl] != ' ') continue;
        if (found++) return -1;                                   /* twice: refused */
        const char *d = l + pl + 1, *end = l + ll;
        size_t k = 0;
        v = 0;
        while (d + k < end && d[k] >= '0' && d[k] <= '9' && k < 6) v = v * 10 + (unsigned long)(d[k++] - '0');
        if (!k || (d + k < end && d[k] != ' ') || (d + k == end)) return -1;   /* digits, then the next field */
        if (k > 1 && d[0] == '0') return -1;
    }
    if (found != 1 || v < 10000 || v > 19999) return -1;
    *uid = v;
    return 0;
}

unsigned long long droid_shared_attr(void) {
    return MOUNT_ATTR_IDMAP | MOUNT_ATTR_NOSUID | MOUNT_ATTR_NODEV | MOUNT_ATTR_NOEXEC;
}

int droid_shared_dir_ok(unsigned mode, uid_t owner, uid_t person) {
    return S_ISDIR(mode) && owner == person && (mode & 07777) == 0700;
}

int droid_gid_private(gid_t gid, uid_t person, const char *person_name, const char *const *members,
                      const DroidPwEnt *users, size_t n) {
    if (gid == 0) return 0;
    for (size_t i = 0; members && members[i]; i++)
        if (!person_name || strcmp(members[i], person_name)) return 0;
    for (size_t i = 0; users && i < n; i++)
        if (users[i].gid == gid && users[i].uid != person) return 0;
    return 1;
}

int droid_shared_state_ok(const char *v) {
    return v && (!strcmp(v, "on") || !strcmp(v, "on readonly") || !strcmp(v, "off limit") || !strcmp(v, "off refused") || !strcmp(v, "off mapfail") ||
                 !strcmp(v, "off firstboot") || !strcmp(v, "off lost"));
}

const char *droid_shared_nomap_why(int has_pkglist) { return has_pkglist ? "mapfail" : "firstboot"; }

int droid_shared_lost(const char *state, int have_dir, unsigned long long parent_mnt, unsigned long long dir_mnt) {
    if (!state || strncmp(state, "on", 2) || (state[2] && state[2] != ' ' && state[2] != '\n')) return 0;
    return !have_dir || !parent_mnt || !dir_mnt || parent_mnt == dir_mnt;
}

/* ---- a loop device, with a bounded backoff (droid.h) ---- */
int droid_loop_retryable(int err) {
    return err == ENOENT || err == EBUSY || err == ENXIO || err == EAGAIN || err == EINTR;
}

int droid_loop_backoff_ms(int attempt) {
    int ms = 10;
    for (int i = 0; i < attempt && ms < 640; i++) ms *= 2;
    return ms;
}

int droid_loop_acquire(const DroidLoopOps *ops, void *ud, char *dev, size_t devn, int *err) {
    *err = 0;
    for (int t = 0; t < DROID_LOOP_TRIES; t++) {
        if (t) ops->sleep_ms(ud, droid_loop_backoff_ms(t - 1));
        int n = ops->get_free(ud);
        if (n < 0) { *err = errno; if (droid_loop_retryable(*err)) continue; return -1; }
        snprintf(dev, devn, "/dev/loop%d", n);
        int fd = ops->open_dev(ud, dev);
        if (fd < 0) { *err = errno; if (droid_loop_retryable(*err)) continue; return -1; }
        if (ops->configure(ud, fd) == 0) return fd;
        *err = errno;
        ops->close_fd(ud, fd);
        if (!droid_loop_retryable(*err)) return -1;
    }
    return -1;
}

/* ---- a package's task in `dumpsys activity activities` (droid.h) ---- */
static long num_at(const char *s, const char *e, const char **end) {
    long v = 0;
    int any = 0, neg = 0;
    if (s < e && *s == '-') { neg = 1; s++; }
    while (s < e && *s >= '0' && *s <= '9' && v < 100000000) { v = v * 10 + (*s - '0'); s++; any = 1; }
    *end = s;
    return any ? (neg ? -v : v) : LONG_MIN;
}

/* "mBounds=Rect(l, t - r, b)" on that line, or 0 */
static int bounds_of(const char *s, const char *end, int *l, int *t, int *r, int *b) {
    const char *m = memmem(s, (size_t)(end - s), "mBounds=Rect(", 13);
    if (!m || (m > s && m[-1] != ' ')) return 0;            /* not "winConfig={ mBounds" deep in a config line */
    for (const char *q = s; q < m; q++) if (*q != ' ') return 0;
    const char *q = m + 13;
    long L = num_at(q, end, &q);
    if (q + 2 <= end && q[0] == ',' && q[1] == ' ') q += 2; else return 0;
    long T = num_at(q, end, &q);
    if (q + 3 <= end && !memcmp(q, " - ", 3)) q += 3; else return 0;
    long R = num_at(q, end, &q);
    if (q + 2 <= end && q[0] == ',' && q[1] == ' ') q += 2; else return 0;
    long B = num_at(q, end, &q);
    if (L == LONG_MIN || T == LONG_MIN || R == LONG_MIN || B == LONG_MIN || L < -100000 || T < -100000 || R > 100000 ||
        B > 100000)
        return 0;
    *l = (int)L; *t = (int)T; *r = (int)R; *b = (int)B;
    return 1;
}

/* a word of the line equal to "<key><pkg>" ending at a space, '}' or the line's end */
static int has_key_pkg(const char *s, const char *end, const char *key, const char *pkg, size_t pl) {
    size_t kl = strlen(key);
    for (const char *q = s; q + kl + pl <= end; q++) {
        if (memcmp(q, key, kl) || memcmp(q + kl, pkg, pl)) continue;
        if (q > s && q[-1] != ' ' && q[-1] != ':') continue;
        const char *e = q + kl + pl;
        if (e == end || *e == ' ' || *e == '}') return 1;
    }
    return 0;
}

int droid_task_of(const char *d, size_t n, const char *pkg, int *task, int *l, int *t, int *r, int *b) {
    size_t pl = strlen(pkg);
    *task = -1; *l = *t = *r = *b = -1;
    int cur = -1, match = 0, bl = -1, bt = -1, br = -1, bb = -1, have_b = 0;
    for (size_t i = 0; i <= n;) {
        size_t e = i;
        while (e < n && d[e] != '\n') e++;
        const char *s = d + i, *end = d + e;
        const char *tk = i < n ? memmem(s, (size_t)(end - s), "* Task{", 7) : NULL;
        if (tk || i >= n) {                                   /* a task's block ends */
            if (cur >= 0 && match) {
                *task = cur;
                if (have_b) { *l = bl; *t = bt; *r = br; *b = bb; }
                return 0;
            }
            cur = -1; match = 0; have_b = 0;
            if (i >= n) break;
            const char *h = memmem(tk, (size_t)(end - tk), " #", 2);
            const char *q;
            long id = h ? num_at(h + 2, end, &q) : -1;
            if (id >= 0 && id < 1000000) cur = (int)id;
            /* A=<uid>:<affinity>: the affinity is the package for most apps (not Settings': ".root") */
            if (cur >= 0) {
                const char *a = memmem(tk, (size_t)(end - tk), " A=", 3);
                const char *colon = a ? memchr(a + 3, ':', (size_t)(end - a - 3)) : NULL;
                if (colon && (size_t)(end - colon - 1) >= pl && !memcmp(colon + 1, pkg, pl) &&
                    (colon + 1 + pl == end || colon[1 + pl] == ' ' || colon[1 + pl] == '}'))
                    match = 1;
            }
        } else if (cur >= 0) {
            if (!have_b && bounds_of(s, end, &bl, &bt, &br, &bb)) have_b = 1;
            if (has_key_pkg(s, end, "packageName=", pkg, pl)) match = 1;   /* the task's activity's own package */
        }
        i = e + 1;
    }
    return -1;
}
/* 1 when /proc/devices lists the block driver "loop" (what systemd's DeviceAllow=block-loop resolves through) */
int droid_devices_has_loop(const char *text, size_t n) {
    int block = 0;
    for (size_t i = 0; i < n;) {
        size_t e = i;
        while (e < n && text[e] != '\n') e++;
        if (e - i >= 14 && !memcmp(text + i, "Block devices:", 14)) block = 1;
        else if (e - i >= 19 && !memcmp(text + i, "Character devices:", 18)) block = 0;
        else if (block) {
            size_t j = i;
            while (j < e && text[j] == ' ') j++;
            while (j < e && text[j] >= '0' && text[j] <= '9') j++;
            if (e - j == 5 && !memcmp(text + j, " loop", 5)) return 1;
        }
        i = e + 1;
    }
    return 0;
}
int droid_proc_has_loop(void) {
    char b[8192];
    int fd = open("/proc/devices", O_RDONLY | O_CLOEXEC);
    if (fd < 0) return 0;
    ssize_t r = read(fd, b, sizeof b);
    close(fd);
    return r > 0 && droid_devices_has_loop(b, (size_t)r);
}

int droid_ready_next(int ready, int ss_alive, int launcher_pid, int stale_pid) {
    if (ready) return ss_alive;
    return ss_alive && launcher_pid > 0 && launcher_pid != stale_pid;
}

int droid_proc_role_ok(const char *status, size_t n, uid_t base, int role) {
    if (!status) return 0;
    size_t i = 0;
    while (i < n) {                                  /* the line that starts with "Uid:" */
        size_t e = i;
        while (e < n && status[e] != '\n' && status[e]) e++;
        if (e - i >= 4 && !memcmp(status + i, "Uid:", 4)) {
            unsigned long long v[4];
            size_t j = i + 4;
            for (int k = 0; k < 4; k++) {
                if (j >= e || (status[j] != '\t' && status[j] != ' ')) return 0;
                while (j < e && (status[j] == '\t' || status[j] == ' ')) j++;
                if (j >= e || status[j] < '0' || status[j] > '9') return 0;
                unsigned long long x = 0;
                while (j < e && status[j] >= '0' && status[j] <= '9') {
                    x = x * 10 + (unsigned)(status[j] - '0');
                    if (x > 0xffffffffull) return 0;
                    j++;
                }
                v[k] = x;
            }
            while (j < e && (status[j] == '\t' || status[j] == ' ')) j++;
            if (j != e || v[1] != v[0] || v[2] != v[0] || v[3] != v[0]) return 0;
            if (v[0] < base || v[0] - base >= DROID_MAP_COUNT) return 0;
            unsigned long long a = v[0] - base;
            if (role == DROID_ROLE_SYSTEM_SERVER) return a == DROID_AID_SYSTEM;
            if (role == DROID_ROLE_LAUNCHER) return a % 100000 >= 10000 && a % 100000 <= 19999;
            return 0;
        }
        if (e >= n || !status[e]) return 0;
        i = e + 1;
    }
    return 0;
}
int droid_stale_next(int stale, double dropped_at, double now) {
    return stale > 0 && now - dropped_at < DROID_STALE_S ? stale : 0;
}

int droid_locales_unset(const char *out, size_t n) {
    size_t a = 0, b = n;
    while (a < b && (out[a] == ' ' || out[a] == '\t' || out[a] == '\r' || out[a] == '\n')) a++;
    while (b > a && (out[b - 1] == ' ' || out[b - 1] == '\t' || out[b - 1] == '\r' || out[b - 1] == '\n' || out[b - 1] == 0)) b--;
    return b == a || (b - a == 4 && !memcmp(out + a, "null", 4));
}

int droid_prop_value(const char *buf, size_t n, const char *key, char *out, size_t on) {
    size_t kl = strlen(key);
    if (out && on) out[0] = 0;
    for (size_t i = 0; buf && i < n;) {
        size_t e = i;
        while (e < n && buf[e] != '\n') e++;
        size_t le = e;
        while (le > i && (buf[le - 1] == '\r' || buf[le - 1] == ' ' || buf[le - 1] == '\t')) le--;
        if (le - i > kl && buf[i] != '#' && !memcmp(buf + i, key, kl) && buf[i + kl] == '=') {
            size_t vl = le - i - kl - 1;
            if (!out || vl >= on || memchr(buf + i + kl + 1, 0, vl)) return 0;
            memcpy(out, buf + i + kl + 1, vl);
            out[vl] = 0;
            return 1;
        }
        i = e + 1;
    }
    return 0;
}

int droid_image_version_ok(const char *v) {
    size_t l = v ? strlen(v) : 0;
    if (!l || l > DROID_IMAGE_VER_MAX || v[0] == '.' || v[l - 1] == '.') return 0;
    for (size_t i = 0; i < l; i++) {
        if (v[i] == '.') { if (v[i + 1] == '.') return 0; }
        else if (v[i] < '0' || v[i] > '9') return 0;
    }
    return 1;
}

int droid_image_build_ok(const char *v) {
    size_t l = v ? strlen(v) : 0, d = 0;
    if (!l || l > DROID_IMAGE_BUILD_MAX) return 0;
    while (d < l && v[d] >= '0' && v[d] <= '9') d++;
    return d > 0 && (d == l || (d + 1 == l && v[d] >= 'a' && v[d] <= 'z'));
}

static int all_digits(const char *v, size_t k) {
    for (size_t i = 0; i < k; i++) if (v[i] < '0' || v[i] > '9') return 0;
    return 1;
}

int droid_image_info(char *out, size_t n, const char *sysp, size_t sn, const char *prodp, size_t pn,
                     unsigned long long ino, unsigned long long size, long long mtime, long nsec) {
    char android[64], lineage[64], lv[128], build[16] = "", image[16] = "", day[16];
    if (!out || !n || nsec < 0 || nsec > 999999999L || mtime < 0) return -1;
    /* the system partition's own release; the product partition says the same on a whole build */
    if (!(droid_prop_value(sysp, sn, "ro.build.version.release", android, sizeof android) && droid_image_version_ok(android)) &&
        !(droid_prop_value(prodp, pn, "ro.build.version.release", android, sizeof android) && droid_image_version_ok(android)))
        return -1;
    /* LineageOS writes its version into the product partition (system/product/etc/build.prop) */
    if (!(droid_prop_value(prodp, pn, "ro.lineage.build.version", lineage, sizeof lineage) && droid_image_version_ok(lineage)) &&
        !(droid_prop_value(sysp, sn, "ro.lineage.build.version", lineage, sizeof lineage) && droid_image_version_ok(lineage)))
        lineage[0] = 0;
    /* LordOS's own build number and day (lordos_android_x86_64.mk: product partition) */
    if (!(droid_prop_value(prodp, pn, "ro.lordos.image.build", image, sizeof image) && droid_image_build_ok(image)) &&
        !(droid_prop_value(sysp, sn, "ro.lordos.image.build", image, sizeof image) && droid_image_build_ok(image)))
        image[0] = 0;
    if ((droid_prop_value(prodp, pn, "ro.lordos.image.date", day, sizeof day) ||
         droid_prop_value(sysp, sn, "ro.lordos.image.date", day, sizeof day)) && strlen(day) == 8 && all_digits(day, 8))
        memcpy(build, day, 9);
    /* an image built before ro.lordos.image.date: the day in LineageOS's version (24.0-20261214-UNOFFICIAL-...) */
    if (!build[0] && (droid_prop_value(prodp, pn, "ro.lineage.version", lv, sizeof lv) ||
                      droid_prop_value(sysp, sn, "ro.lineage.version", lv, sizeof lv))) {
        const char *d = strchr(lv, '-');
        size_t k = 0;
        if (d) for (d++; k < 9 && d[k] >= '0' && d[k] <= '9'; k++) {}
        if (d && k == 8 && (d[8] == 0 || d[8] == '-')) { memcpy(build, d, 8); build[8] = 0; }
    }
    int w = snprintf(out, n, "# lord-droid: the installed images' version (LordOS Settings > Android)\n"
                     "system=%llu %llu %lld.%09ld\nandroid=%s\n%s%s%s%s%s%s%s%s%s",
                     ino, size, mtime, nsec, android,
                     image[0] ? "image=" : "", image, image[0] ? "\n" : "",
                     lineage[0] ? "lineage=" : "", lineage, lineage[0] ? "\n" : "",
                     build[0] ? "build=" : "", build, build[0] ? "\n" : "");
    return w < 0 || (size_t)w >= n ? -1 : w;
}

pid_t droid_fork_stoppable(void) {
    pid_t p = fork();
    if (p == 0) {
        signal(SIGTERM, SIG_DFL);
        signal(SIGINT, SIG_DFL);
    }
    return p;
}

/* 1 when <dir><sub>/cgroup.freeze's first byte is '1' (no link followed) */
static int freeze_says(const char *dir, const char *sub) {
    char p[600], ch = 0;
    int k = snprintf(p, sizeof p, "%s%s/cgroup.freeze", dir, sub);
    if (k < 0 || (size_t)k >= sizeof p) return 0;
    int fd = open(p, O_RDONLY | O_CLOEXEC | O_NOFOLLOW | O_NONBLOCK);   /* a FIFO never holds root */
    if (fd < 0) return 0;
    struct stat st;
    int r = !fstat(fd, &st) && S_ISREG(st.st_mode) && read(fd, &ch, 1) == 1 && ch == '1';
    close(fd);
    return r;
}

int droid_paused_bits(const char *unit_cg) {
    struct stat st;
    if (!unit_cg || lstat(unit_cg, &st) || !S_ISDIR(st.st_mode)) return 0;
    int bits = freeze_says(unit_cg, "") ? DROID_PAUSED_UNIT : 0;
    char p[600];
    int k = snprintf(p, sizeof p, "%s/android", unit_cg);
    if (k > 0 && (size_t)k < sizeof p && !lstat(p, &st) && S_ISDIR(st.st_mode) && freeze_says(unit_cg, "/android"))
        bits |= DROID_PAUSED_CHILD;
    return bits;
}

int droid_child_thaw(const char *unit_cg) {
    char p[600];
    int k = snprintf(p, sizeof p, "%s/android", unit_cg ? unit_cg : "");
    if (!unit_cg || k < 0 || (size_t)k >= sizeof p) return -1;
    /* the directory opened once (never a link), the file under that fd; O_NONBLOCK and a regular file only */
    int dfd = open(p, O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
    if (dfd < 0) return -1;
    int fd = openat(dfd, "cgroup.freeze", O_WRONLY | O_CLOEXEC | O_NOFOLLOW | O_NONBLOCK);
    close(dfd);
    if (fd < 0) return -1;
    struct stat st;
    int ok = !fstat(fd, &st) && S_ISREG(st.st_mode) && write(fd, "0", 1) == 1;
    close(fd);
    return ok ? 0 : -1;
}
