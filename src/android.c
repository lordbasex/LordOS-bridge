/* android.c — see android.h. */
#include "android.h"
#include "backend.h"
#include "catalog.h"
#include "detect.h"
#include "fetch.h"
#include "runtimes.h"
#include "sha256.h"

#include <errno.h>
#include <fcntl.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#define UNCERTIFIED_URL "https://www.google.com/android/uncertified"

/* ---------- the pure state machine ---------- */

void lb_android_init(LbAndroid *a) {
    memset(a, 0, sizeof *a);
    a->state = LB_A_OFF;
    a->step = LB_STEP_PKG;
    snprintf(a->backend, sizeof a->backend, "lord-droid");
}

int lb_android_next(LbAndroid *a, LbEvent ev) {
    LbAndroid n = *a;
    switch (a->state) {
    case LB_A_OFF:
        if (ev == LB_EV_ENABLE) { n.state = LB_A_ENABLING; n.step = LB_STEP_PKG; n.error[0] = 0; }
        else if (ev == LB_EV_DISABLE) { /* already off */ }
        else if (ev == LB_EV_REMOVE) { n.state = LB_A_REMOVING; n.error[0] = 0; }
        else return -1;
        break;
    case LB_A_ENABLING:
        if (ev == LB_EV_ENABLE) n.error[0] = 0;                             /* resume at the same step */
        else if (ev == LB_EV_STEP_OK) {
            n.error[0] = 0;
            n.step = (LbStep)(a->step + 1);
            if (n.step >= LB_STEP_DONE) { n.step = LB_STEP_DONE; n.state = LB_A_ON; }
        } else if (ev == LB_EV_STEP_FAIL) { /* stay; error set by the caller */ }
        else if (ev == LB_EV_DISABLE) { n.state = LB_A_DISABLING; n.error[0] = 0; }
        else if (ev == LB_EV_REMOVE) { n.state = LB_A_REMOVING; n.error[0] = 0; }
        else return -1;
        break;
    case LB_A_ON:
        if (ev == LB_EV_ENABLE) { /* already on */ }
        else if (ev == LB_EV_DISABLE) { n.state = LB_A_DISABLING; n.error[0] = 0; }
        else if (ev == LB_EV_REMOVE) { n.state = LB_A_REMOVING; n.error[0] = 0; }
        else return -1;
        break;
    case LB_A_DISABLING:
        if (ev == LB_EV_STOPPED) { n.state = LB_A_OFF; n.step = LB_STEP_PKG; n.error[0] = 0; }
        else if (ev == LB_EV_STEP_FAIL || ev == LB_EV_DISABLE) { /* retry */ }
        else if (ev == LB_EV_REMOVE) n.state = LB_A_REMOVING;
        else return -1;                                                     /* ENABLE: finish turning off first */
        break;
    case LB_A_REMOVING:
        if (ev == LB_EV_REMOVED) {
            char b[16];
            memcpy(b, a->backend, sizeof b);
            LbProfile p = a->profile;
            lb_android_init(&n);
            memcpy(n.backend, b, sizeof b);
            n.profile = p;                                                  /* a preference, not data */
        } else if (ev == LB_EV_STEP_FAIL || ev == LB_EV_REMOVE) { /* retry */ }
        else return -1;
        break;
    }
    *a = n;
    return 0;
}

int lb_play_next(LbAndroid *a, LbPlayEvent ev) {
    LbPlay p = a->play, q;
    if (ev == LB_PE_REMOVE) {
        if (p == LB_P_NONE) return -1;
        a->play = LB_P_NONE;
        a->gsf[0] = 0;
        return 0;
    }
    if (a->state != LB_A_ON) return -1;
    switch (ev) {
    case LB_PE_CONSENT: q = p == LB_P_NONE ? LB_P_CONSENTED : p; break;     /* again = resume */
    case LB_PE_FETCHED: if (p != LB_P_CONSENTED) return -1; q = LB_P_FETCHED; break;
    case LB_PE_INSTALLED: if (p != LB_P_FETCHED) return -1; q = LB_P_INSTALLED; break;
    case LB_PE_GSF: if (p != LB_P_INSTALLED && p != LB_P_REGISTERING) return -1; q = LB_P_REGISTERING; break;
    case LB_PE_REGISTERED: if (p != LB_P_REGISTERING) return -1; q = LB_P_REGISTERED; break;
    default: return -1;
    }
    a->play = q;
    return 0;
}

static const char *const SN[] = {"off", "enabling", "on", "disabling", "removing"};
static const char *const STN[] = {"package", "binder", "images", "install", "translator", "boot", "done"};
static const char *const PN[] = {"none", "consented", "fetched", "installed", "registering", "registered"};
static const char *const TN[] = {"none", "general", "games"};

const char *lb_state_name(LbAState s) { return (unsigned)s < 5 ? SN[s] : "?"; }
const char *lb_step_name(LbStep s) { return (unsigned)s < 7 ? STN[s] : "?"; }
const char *lb_play_name(LbPlay p) { return (unsigned)p < 6 ? PN[p] : "?"; }
const char *lb_profile_name(LbProfile p) { return (unsigned)p < 3 ? TN[p] : "?"; }

static int lookup(const char *const *t, int n, const char *s) {
    for (int i = 0; i < n; i++) if (!strcmp(t[i], s)) return i;
    return -1;
}

int lb_profile_parse(const char *s, LbProfile *p) {
    int i = s ? lookup(TN, 3, s) : -1;
    if (i < 0) return -1;
    *p = (LbProfile)i;
    return 0;
}

int lb_android_format(const LbAndroid *a, char *out, int n) {
    int k = snprintf(out, (size_t)n, "state %s\nstep %s\nbackend %s\ntranslator %s\ntranslator_installed %d\nplay %s\ngsf %s\n",
                     lb_state_name(a->state), lb_step_name(a->step), a->backend, lb_profile_name(a->profile),
                     a->translator_installed ? 1 : 0, lb_play_name(a->play), a->gsf[0] ? a->gsf : "-");
    if (k < 0 || k >= n) return -1;
    if (a->error[0]) {
        int m = snprintf(out + k, (size_t)(n - k), "error %s\n", a->error);
        if (m < 0 || m >= n - k) return -1;
    }
    return 0;
}

int lb_android_parse(const char *text, LbAndroid *a) {
    LbAndroid t;
    lb_android_init(&t);
    const char *p = text;
    while (*p) {
        const char *e = strchr(p, '\n');
        size_t len = e ? (size_t)(e - p) : strlen(p);
        char line[256];
        if (len >= sizeof line) return -1;
        memcpy(line, p, len);
        line[len] = 0;
        p += len + (e ? 1 : 0);
        if (!line[0]) continue;
        char *v = strchr(line, ' ');
        if (!v) return -1;
        *v++ = 0;
        int i;
        if (!strcmp(line, "state")) { if ((i = lookup(SN, 5, v)) < 0) return -1; t.state = (LbAState)i; }
        else if (!strcmp(line, "step")) { if ((i = lookup(STN, 7, v)) < 0) return -1; t.step = (LbStep)i; }
        else if (!strcmp(line, "backend")) { if (!lb_backend(v) || strlen(v) >= sizeof t.backend) return -1; snprintf(t.backend, sizeof t.backend, "%s", v); }
        else if (!strcmp(line, "translator")) { if ((i = lookup(TN, 3, v)) < 0) return -1; t.profile = (LbProfile)i; }
        else if (!strcmp(line, "translator_installed")) { if (strcmp(v, "0") && strcmp(v, "1")) return -1; t.translator_installed = v[0] == '1'; }
        else if (!strcmp(line, "play")) { if ((i = lookup(PN, 6, v)) < 0) return -1; t.play = (LbPlay)i; }
        else if (!strcmp(line, "gsf")) { if (strcmp(v, "-") && !lb_gsf_id_ok(v)) return -1; snprintf(t.gsf, sizeof t.gsf, "%s", strcmp(v, "-") ? v : ""); }
        else if (!strcmp(line, "error")) {
            for (const char *c = v; *c; c++) if ((unsigned char)*c < 0x20) return -1;
            snprintf(t.error, sizeof t.error, "%s", v);
        } else return -1;
    }
    /* cross-field rules: a state the program itself never writes is refused */
    if ((t.state == LB_A_ON) != (t.step == LB_STEP_DONE)) return -1;
    if (t.play != LB_P_NONE && t.state == LB_A_OFF && t.play < LB_P_INSTALLED) return -1;
    if ((t.play == LB_P_REGISTERING || t.play == LB_P_REGISTERED) && !t.gsf[0]) return -1;
    *a = t;
    return 0;
}

/* ---------- files ---------- */

static int conf_dirfd(void) {
    char data[1024], conf[1024];
    if (lb_dirs(data, sizeof data, conf, sizeof conf)) return -1;
    char parent[1024];
    snprintf(parent, sizeof parent, "%s", conf);
    char *sl = strrchr(parent, '/');
    if (sl && sl != parent) { *sl = 0; if (mkdir(parent, 0755) && errno != EEXIST) return -1; }
    return lb_private_dir(conf);
}

static int dl_dirfd(void) {
    char data[1024], conf[1024], p[1200];
    if (lb_dirs(data, sizeof data, conf, sizeof conf)) return -1;
    /* ~/.local and ~/.local/share may not exist on a fresh account */
    char parent[1024];
    snprintf(parent, sizeof parent, "%s", data);
    for (char *s = parent + 1; (s = strchr(s, '/')); s++) { *s = 0; if (mkdir(parent, 0755) && errno != EEXIST) return -1; *s = '/'; }
    int a = lb_private_dir(data);
    if (a < 0) return -1;
    close(a);
    snprintf(p, sizeof p, "%s/android", data);
    if ((a = lb_private_dir(p)) < 0) return -1;
    close(a);
    snprintf(p, sizeof p, "%s/android/downloads", data);
    return lb_private_dir(p);
}

static int load(LbAndroid *a) {
    lb_android_init(a);
    int d = conf_dirfd();
    if (d < 0) { fprintf(stderr, "lordos-bridge: can't open the settings folder (~/.config/lordos-bridge, mode 0700, yours)\n"); return -1; }
    int fd = openat(d, "android.state", O_RDONLY | O_NOFOLLOW | O_CLOEXEC);
    close(d);
    if (fd < 0) return errno == ENOENT ? 0 : -1;
    char buf[2048];
    ssize_t n = read(fd, buf, sizeof buf - 1);
    close(fd);
    if (n < 0 || n == (ssize_t)sizeof buf - 1) return -1;
    buf[n] = 0;
    if (lb_android_parse(buf, a)) {
        fprintf(stderr, "lordos-bridge: ~/.config/lordos-bridge/android.state is damaged; not using it. "
                        "`lordos-bridge android disable --remove` resets it.\n");
        lb_android_init(a);
        return -2;
    }
    return 0;
}

static int save(const LbAndroid *a) {
    char buf[2048];
    if (lb_android_format(a, buf, sizeof buf)) return -1;
    int d = conf_dirfd();
    if (d < 0) return -1;
    unlinkat(d, "android.state.tmp", 0);
    int fd = openat(d, "android.state.tmp", O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW | O_CLOEXEC, 0600);
    int ok = fd >= 0 && write(fd, buf, strlen(buf)) == (ssize_t)strlen(buf) && !fsync(fd);
    if (fd >= 0) close(fd);
    ok = ok && !renameat(d, "android.state.tmp", d, "android.state");
    close(d);
    if (!ok) fprintf(stderr, "lordos-bridge: could not save the Android state\n");
    return ok ? 0 : -1;
}

/* ---------- helpers ---------- */

static const char *host_arch(void) {
#ifdef LB_TESTING
    const char *f = getenv("LORDOS_BRIDGE_ARCH");
    if (f && (!strcmp(f, "x86_64") || !strcmp(f, "arm64"))) return f;
#endif
    return lb_arch_name(lb_host_arch());
}

static int confirm(int yes) {
    if (yes) return 1;
    if (!isatty(0)) { fprintf(stderr, "lordos-bridge: this needs your confirmation; run it in a terminal or add --yes\n"); return 0; }
    fprintf(stderr, "Type yes to continue: ");
    char line[16];
    if (!fgets(line, sizeof line, stdin)) return 0;
    line[strcspn(line, "\r\n")] = 0;
    return !strcmp(line, "yes") || !strcmp(line, "y");
}

static void progress(uint64_t have, uint64_t total, void *ud) {
    int *last = ud;
    int pct = total ? (int)(have * 100 / total) : 0;
    if (pct != *last && isatty(2)) { fprintf(stderr, "\r  %3d%%  %llu / %llu MB", pct, (unsigned long long)(have >> 20), (unsigned long long)(total >> 20)); *last = pct; }
    if (have == total && isatty(2)) fputc('\n', stderr);
}

static int fail(LbAndroid *a, const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(a->error, sizeof a->error, fmt, ap);
    va_end(ap);
    fprintf(stderr, "lordos-bridge: %s\n", a->error);
    return -1;
}

/* download and verify one entry (our fetcher); 0 ok */
static int fetch_entry(LbAndroid *a, const LbEntry *e) {
    int d = dl_dirfd();
    if (d < 0) return fail(a, "can't open the download folder (~/.local/share/lordos-bridge/android/downloads, 0700)");
    LbTransport t = lb_transport_curl();
    int last = -1, which;
    fprintf(stderr, "  %s: %s (%llu MB) from %s\n", e->id, e->file, (unsigned long long)(e->size >> 20), e->publisher);
    LbFetchErr r = lb_fetch(&t, e, d, progress, &last, &which);
    close(d);
    if (r) return fail(a, "%s: %s", e->id, lb_fetch_err_text(r));
    fprintf(stderr, "  %s: verified (SHA-256 %.16s…)\n", e->id, e->sha256);
    return 0;
}

static const LbEntry *entry(LbAndroid *a, const char *id) {
    const LbEntry *e = lb_catalog_find(id, host_arch());
    if (!e) fail(a, "%s: no image for %s in the catalog yet", id, host_arch());
    return e;
}

/* hand a verified file to the backend's install hook */
static int install_entry(LbAndroid *a, const LbBackend *b, const LbEntry *e) {
    if (!b->uses_fetcher) return b->image_install(e, -1) ? fail(a, "%s: install failed", e->slot) : 0;
    int d = dl_dirfd();
    if (d < 0) return fail(a, "can't open the download folder");
    LbFetchErr err;
    int fd = lb_open_verified(e, d, &err);                      /* verified again right before use */
    close(d);
    if (fd < 0) return fail(a, "%s: %s", e->id, err == LB_F_IO ? "not downloaded yet" : lb_fetch_err_text(err));
    int rc = b->image_install(e, fd);
    close(fd);
    return rc ? fail(a, "%s: install failed", e->slot) : 0;
}

static const char *translator_id(LbProfile p) { return p == LB_T_GAMES ? "translator-games" : "translator-general"; }

static int translator_apply(LbAndroid *a, const LbBackend *b) {
    if (a->profile == LB_T_NONE) {
        if (a->translator_installed && b->translator_clear()) return fail(a, "could not clear the translator");
        a->translator_installed = 0;
        return 0;
    }
    if (!b->supports_translators) return fail(a, "the %s backend has no ARM translator support", b->name);
    const LbEntry *e = entry(a, translator_id(a->profile));
    if (!e) return -1;
    if (!e->size || !lb_sha256_hex_ok(e->sha256)) return fail(a, "the %s profile is not offered yet (%s)", lb_profile_name(a->profile), e->note);
    if (fetch_entry(a, e)) return -1;
    int d = dl_dirfd();
    LbFetchErr err;
    int fd = d >= 0 ? lb_open_verified(e, d, &err) : -1;
    if (d >= 0) close(d);
    if (fd < 0) return fail(a, "%s: not verified", e->id);
    int rc = b->extract_translator(e, fd) || b->image_install(e, fd);
    close(fd);
    if (rc) return fail(a, "%s: install failed", e->id);
    a->translator_installed = 1;
    return 0;
}

static int run_step(LbAndroid *a, const LbBackend *b) {
    const char *sys = a->play >= LB_P_INSTALLED ? "system-gapps" : "system-vanilla";
    switch (a->step) {
    case LB_STEP_PKG: return b->pkg_install() ? fail(a, "installing lordos-bridge-android failed") : 0;
    case LB_STEP_BINDER: return b->binder() ? fail(a, "loading binder failed") : 0;
    case LB_STEP_IMAGES: {
        if (!b->uses_fetcher) return 0;
        const LbEntry *s = entry(a, sys), *v = entry(a, "vendor");
        if (!s || !v) return -1;
        return fetch_entry(a, s) || fetch_entry(a, v) ? -1 : 0;
    }
    case LB_STEP_INSTALL: {
        const LbEntry *s = entry(a, sys), *v = entry(a, "vendor");
        if (!s || !v) return -1;
        return install_entry(a, b, s) || install_entry(a, b, v) ? -1 : 0;
    }
    case LB_STEP_TRANSLATOR:
        if (a->profile == LB_T_NONE || a->translator_installed) return 0;
        return translator_apply(a, b);
    case LB_STEP_BOOT:
        if (b->start()) return fail(a, "starting Android failed");
        return b->binder_fds() ? fail(a, "handing binder to lord-droidd failed") : 0;
    case LB_STEP_DONE: return 0;
    }
    return -1;
}

/* ---------- commands ---------- */

static int has(int argc, char **argv, const char *f) {
    for (int i = 0; i < argc; i++) if (!strcmp(argv[i], f)) return 1;
    return 0;
}
static const char *opt(int argc, char **argv, const char *f) {
    for (int i = 0; i + 1 < argc; i++) if (!strcmp(argv[i], f)) return argv[i + 1];
    return NULL;
}

static int cmd_enable(int argc, char **argv) {
    LbAndroid a;
    if (load(&a) == -1) return 1;
    const char *bn = opt(argc, argv, "--backend"), *tp = opt(argc, argv, "--translator");
    if (bn) {
        if (!lb_backend(bn)) { fprintf(stderr, "lordos-bridge: unknown backend %s (lord-droid or waydroid)\n", bn); return 2; }
        if (a.state != LB_A_OFF && strcmp(bn, a.backend)) { fprintf(stderr, "lordos-bridge: Android is %s with the %s backend; turn it off first\n", lb_state_name(a.state), a.backend); return 1; }
        snprintf(a.backend, sizeof a.backend, "%s", bn);
    }
    const LbBackend *b = lb_backend(a.backend);
    int arm = !strcmp(host_arch(), "arm64");
    if (tp) {
        LbProfile p;
        if (lb_profile_parse(tp, &p)) { fprintf(stderr, "lordos-bridge: translator is none, general or games\n"); return 2; }
        if (arm && p != LB_T_NONE) { fprintf(stderr, "lordos-bridge: this computer is arm64: ARM apps run natively, no translator needed\n"); return 2; }
        if (p != a.profile) a.translator_installed = 0;
        a.profile = p;
    }
    if (a.state == LB_A_ON) { printf("Android is already on (%s backend).\n", a.backend); return 0; }
    if (a.state == LB_A_OFF) {
        printf("Turn on Android apps (%s backend)\n"
               "  - installs lordos-bridge-android, loads Android's binder driver\n"
               "  - downloads Android 13 (LineageOS 20, from the Waydroid project, about 1 GB), checked against a pinned SHA-256\n"
               "  - ARM translation profile: %s%s\n"
               "  Nothing from Google is downloaded. F-Droid is the default store.\n",
               a.backend, lb_profile_name(a.profile), arm ? " (arm64: not needed)" : "");
        if (!arm && !tp) printf("  (choose one with --translator none|general|games; you can change it later)\n");
        if (a.profile != LB_T_NONE) {
            const LbEntry *e = lb_catalog_find(translator_id(a.profile), host_arch());
            if (e) printf("  The %s profile downloads %s's files (%s) at your request: %s\n", lb_profile_name(a.profile), e->publisher, e->licence, e->note);
        }
        if (!confirm(has(argc, argv, "--yes"))) return 1;
    }
    if (lb_android_next(&a, LB_EV_ENABLE)) { fprintf(stderr, "lordos-bridge: Android is %s; finish that first (run `lordos-bridge android disable%s` again)\n", lb_state_name(a.state), a.state == LB_A_REMOVING ? " --remove" : ""); return 1; }
    save(&a);
    while (a.state == LB_A_ENABLING) {
        fprintf(stderr, "step %s\n", lb_step_name(a.step));
        if (run_step(&a, b)) {
            lb_android_next(&a, LB_EV_STEP_FAIL);
            save(&a);
            fprintf(stderr, "Android stays off. Run `lordos-bridge android enable` again to resume from step \"%s\".\n", lb_step_name(a.step));
            return 1;
        }
        lb_android_next(&a, LB_EV_STEP_OK);
        save(&a);
    }
    printf("Android is on.\n");
    return 0;
}

static void clear_downloads(void) {
    int d = dl_dirfd();
    if (d < 0) return;
    int n;
    const LbEntry *e = lb_catalog_all(&n);
    for (int i = 0; i < n; i++) {
        if (!lb_file_name_ok(e[i].file)) continue;
        char part[160];
        snprintf(part, sizeof part, "%s.part", e[i].file);
        unlinkat(d, e[i].file, 0);                 /* unlinkat never follows a symlink: it removes the link itself */
        unlinkat(d, part, 0);
    }
    close(d);
}

static int cmd_disable(int argc, char **argv) {
    LbAndroid a;
    int lr = load(&a);
    if (lr == -1) return 1;
    int rm = has(argc, argv, "--remove");
    const LbBackend *b = lb_backend(a.backend);
    if (!rm && a.state == LB_A_OFF) { printf("Android is already off.\n"); return 0; }
    if (rm) {
        printf("Remove Android completely: Android's data goes to the Trash, then the images, the translator and Google Play (if added) are deleted.\n");
        if (!confirm(has(argc, argv, "--yes"))) return 1;
    }
    if (lb_android_next(&a, rm ? LB_EV_REMOVE : LB_EV_DISABLE)) return 1;
    save(&a);
    if (a.state == LB_A_DISABLING) {
        if (b->stop()) { fail(&a, "stopping Android failed"); lb_android_next(&a, LB_EV_STEP_FAIL); save(&a); return 1; }
        lb_android_next(&a, LB_EV_STOPPED);
        save(&a);
        printf("Android is off. Its images and data are kept; `enable` turns it on again.\n");
        return 0;
    }
    /* removing */
    if (b->stop() || b->remove("all")) { fail(&a, "removing Android failed"); lb_android_next(&a, LB_EV_STEP_FAIL); save(&a); return 1; }
    clear_downloads();
    lb_android_next(&a, LB_EV_REMOVED);
    save(&a);
    printf("Android was removed. Its data is in the Trash.\n");
    return 0;
}

static int cmd_image(int argc, char **argv) {
    LbAndroid a;
    lb_android_init(&a);
    if (argc < 1 || (strcmp(argv[0], "fetch") && strcmp(argv[0], "verify"))) {
        fprintf(stderr, "usage: lordos-bridge android image fetch|verify [system-vanilla|vendor]\n");
        return 2;
    }
    const char *ids[2] = {"system-vanilla", "vendor"};
    int nid = 2;
    if (argc >= 2) {
        if (!strcmp(argv[1], "system-gapps")) { fprintf(stderr, "lordos-bridge: Google Play's image comes only through `lordos-bridge android play setup`\n"); return 2; }
        if (strcmp(argv[1], "system-vanilla") && strcmp(argv[1], "vendor")) { fprintf(stderr, "lordos-bridge: image is system-vanilla or vendor\n"); return 2; }
        ids[0] = argv[1];
        nid = 1;
    }
    for (int i = 0; i < nid; i++) {
        const LbEntry *e = entry(&a, ids[i]);
        if (!e) return 1;
        if (!strcmp(argv[0], "fetch")) { if (fetch_entry(&a, e)) return 1; continue; }
        int d = dl_dirfd();
        LbFetchErr err;
        int fd = d >= 0 ? lb_open_verified(e, d, &err) : -1;
        if (d >= 0) close(d);
        if (fd < 0) { printf("%s: %s\n", e->id, d < 0 ? "no download folder" : err == LB_F_IO ? "not downloaded" : lb_fetch_err_text(err)); return 1; }
        close(fd);
        printf("%s: verified\n", e->id);
    }
    return 0;
}

static void say_register(const char *gsf) {
    printf("\nRegister this computer with Google\n"
           "  Android ID (GSF ID): %s\n"
           "  1. On Google's page, sign in with your own Google account.\n"
           "  2. Paste the ID above and press Register.\n"
           "  3. Wait a few minutes, then run `lordos-bridge android play registered`.\n"
           "  Opening %s in your browser…\n", gsf, UNCERTIFIED_URL);
}

static int cmd_play(int argc, char **argv) {
    LbAndroid a;
    if (load(&a)) return 1;
    const LbBackend *b = lb_backend(a.backend);
    if (argc < 1) { fprintf(stderr, "usage: lordos-bridge android play setup|registered|remove [--yes]\n"); return 2; }
    int yes = has(argc, argv, "--yes");
    if (!strcmp(argv[0], "remove")) {
        if (a.play == LB_P_NONE) { printf("Google Play is not added.\n"); return 0; }
        if (a.state != LB_A_ON) { fprintf(stderr, "lordos-bridge: turn on Android first, so its data can be cleared too\n"); return 1; }
        printf("Remove Google Play: Android's data goes to the Trash and Android starts again without Google's apps.\n");
        if (!confirm(yes)) return 1;
        const LbEntry *v = entry(&a, "system-vanilla");
        if (!v || b->stop() || b->remove("data") || (b->uses_fetcher && fetch_entry(&a, v)) || install_entry(&a, b, v) || b->start()) { save(&a); return 1; }
        if (b->uses_fetcher) {                    /* the GAPPS image is not kept */
            const LbEntry *g = lb_catalog_find("system-gapps", host_arch());
            int d = g ? dl_dirfd() : -1;
            if (d >= 0) { char part[160]; snprintf(part, sizeof part, "%s.part", g->file); unlinkat(d, g->file, 0); unlinkat(d, part, 0); close(d); }
        }
        lb_play_next(&a, LB_PE_REMOVE);
        a.error[0] = 0;
        save(&a);
        printf("Google Play was removed.\n");
        return 0;
    }
    if (!strcmp(argv[0], "registered")) {
        if (a.play == LB_P_REGISTERED) { printf("Already registered.\n"); return 0; }
        if (a.play != LB_P_REGISTERING) { fprintf(stderr, "lordos-bridge: run `lordos-bridge android play setup` first\n"); return 1; }
        if (b->stop() || b->start()) { fail(&a, "restarting Android failed"); save(&a); return 1; }
        lb_play_next(&a, LB_PE_REGISTERED);
        a.error[0] = 0;
        save(&a);
        printf("Android restarted. Open the Play Store and sign in.\n");
        return 0;
    }
    if (strcmp(argv[0], "setup")) { fprintf(stderr, "usage: lordos-bridge android play setup|registered|remove [--yes]\n"); return 2; }
    if (a.state != LB_A_ON) { fprintf(stderr, "lordos-bridge: turn on Android first: lordos-bridge android enable\n"); return 1; }
    if (a.play == LB_P_REGISTERED) { printf("Google Play is set up.\n"); return 0; }
    if (a.play == LB_P_NONE) {
        printf("Add Google Play\n"
               "  Google's apps (Play Store, Play Services) belong to Google and are not part of LordOS.\n"
               "  They come from the Waydroid project's GAPPS image (about 1.2 GB), checked against a pinned SHA-256.\n"
               "  This computer is not Play Protect certified: apps that need it (banking, Google Wallet, Netflix and\n"
               "  other protected video, many games with anti-cheat) will not work.\n"
               "  You register this computer with your own Google account on Google's page; LordOS never sees your password.\n"
               "  Android's data starts fresh: apps already installed in Android are removed (their data goes to the Trash).\n");
        if (!confirm(yes)) { printf("Not now. Nothing was downloaded.\n"); return 1; }
        lb_play_next(&a, LB_PE_CONSENT);
        save(&a);
    }
    const LbEntry *g = entry(&a, "system-gapps");
    if (!g) { save(&a); return 1; }
    if (a.play == LB_P_CONSENTED) {
        if (b->uses_fetcher && fetch_entry(&a, g)) { save(&a); return 1; }
        lb_play_next(&a, LB_PE_FETCHED);
        a.error[0] = 0;
        save(&a);
    }
    if (a.play == LB_P_FETCHED) {
        if (b->stop() || b->remove("data") || install_entry(&a, b, g) || b->start()) { save(&a); return 1; }
        lb_play_next(&a, LB_PE_INSTALLED);
        a.error[0] = 0;
        save(&a);
    }
    char raw[128] = "";
    if (b->gsf_id(raw, sizeof raw)) { fail(&a, "could not read the Android ID yet; wait a minute after Android starts and run `play setup` again"); save(&a); return 1; }
    if (!lb_gsf_id_ok(raw)) { fail(&a, "the Android ID that came back is not a number; not shown"); save(&a); return 1; }
    memcpy(a.gsf, raw, strlen(raw) + 1);                         /* ≤ 20 digits, checked above */
    lb_play_next(&a, LB_PE_GSF);
    a.error[0] = 0;
    save(&a);
    say_register(a.gsf);
    if (lb_open_url(UNCERTIFIED_URL)) printf("  (could not open a browser; open the address above yourself)\n");
    return 0;
}

static int cmd_translator(int argc, char **argv) {
    LbAndroid a;
    if (load(&a)) return 1;
    LbProfile p;
    if (argc < 2 || strcmp(argv[0], "set") || lb_profile_parse(argv[1], &p)) {
        fprintf(stderr, "usage: lordos-bridge android translator set games|general|none [--yes]\n");
        return 2;
    }
    if (!strcmp(host_arch(), "arm64") && p != LB_T_NONE) { fprintf(stderr, "lordos-bridge: this computer is arm64: ARM apps run natively, no translator needed\n"); return 2; }
    const LbBackend *b = lb_backend(a.backend);
    if (p != LB_T_NONE) {
        const LbEntry *e = lb_catalog_find(translator_id(p), host_arch());
        printf("ARM translation profile \"%s\"\n", lb_profile_name(p));
        if (e) printf("  %s — %s\n  %s\n", e->publisher, e->licence, e->note);
        printf("  The files are downloaded from their publisher at your request and checked against a pinned SHA-256;\n"
               "  LordOS never ships or hosts them. Some apps (anti-cheat, some Vulkan games) fail anyway.\n");
        if (!confirm(has(argc, argv, "--yes"))) return 1;
    }
    if (p != a.profile) a.translator_installed = 0;
    LbProfile old = a.profile;
    a.profile = p;
    if (a.state != LB_A_ON) {
        save(&a);
        printf("Saved: profile %s, applied when Android is turned on.\n", lb_profile_name(p));
        return 0;
    }
    if (p == LB_T_NONE && old != LB_T_NONE) a.translator_installed = 1;       /* so translator_apply clears the slot */
    if (translator_apply(&a, b)) { a.profile = old; save(&a); return 1; }
    if (b->stop() || b->start()) { fail(&a, "restarting Android failed"); save(&a); return 1; }
    a.error[0] = 0;
    save(&a);
    printf("ARM translation profile: %s.\n", lb_profile_name(p));
    return 0;
}

/* ---------- status (also the JSON API for LordOS Settings) ---------- */

static void js(const char *s) {
    putchar('"');
    for (; *s; s++) {
        unsigned char c = (unsigned char)*s;
        if (c == '"' || c == '\\') printf("\\%c", c);
        else if (c < 0x20) printf("\\u%04x", c);
        else putchar(c);
    }
    putchar('"');
}

static int offered(const LbEntry *e) { return e && e->size && lb_sha256_hex_ok(e->sha256) && e->nurl; }

static void actions(const LbAndroid *a, const char *out[], int *n) {
    int k = 0;
    switch (a->state) {
    case LB_A_OFF: out[k++] = "enable"; out[k++] = "remove"; break;
    case LB_A_ENABLING: out[k++] = "enable"; out[k++] = "disable"; out[k++] = "remove"; break;
    case LB_A_ON:
        out[k++] = "disable"; out[k++] = "remove";
        if (a->play == LB_P_REGISTERING) out[k++] = "play-registered";
        if (a->play != LB_P_REGISTERED) out[k++] = "play-setup";
        if (a->play != LB_P_NONE) out[k++] = "play-remove";
        out[k++] = "translator-set";
        break;
    case LB_A_DISABLING: out[k++] = "disable"; out[k++] = "remove"; break;
    case LB_A_REMOVING: out[k++] = "remove"; break;
    }
    *n = k;
}

static int cmd_status(int argc, char **argv) {
    LbAndroid a;
    int lr = load(&a);
    if (lr == -1) return 1;
    const char *arch = host_arch();
    int arm = !strcmp(arch, "arm64");
    int d = dl_dirfd();
    if (!has(argc, argv, "--json")) {
        printf("Android: %s (%s backend)%s%s\n", lb_state_name(a.state), a.backend,
               a.state == LB_A_ENABLING ? ", next step " : "", a.state == LB_A_ENABLING ? lb_step_name(a.step) : "");
        if (a.error[0]) printf("  last error: %s\n", a.error);
        printf("  ARM translation: %s%s\n", arm ? "not needed (arm64)" : lb_profile_name(a.profile), !arm && a.profile != LB_T_NONE ? (a.translator_installed ? ", installed" : ", not installed yet") : "");
        printf("  Google Play: %s%s%s\n", lb_play_name(a.play), a.gsf[0] ? ", Android ID " : "", a.gsf);
        if (d >= 0) close(d);
        return 0;
    }
    printf("{\"schema\":1,\"state\":\"%s\",\"step\":\"%s\",\"backend\":", lb_state_name(a.state), lb_step_name(a.step));
    js(a.backend);
    printf(",\"state_file_ok\":%s,\"error\":", lr == 0 ? "true" : "false");
    js(a.error);
    printf(",\"host_arch\":");
    js(arch);
    printf(",\"translator\":{\"needed\":%s,\"profile\":\"%s\",\"installed\":%s,\"offered\":{\"general\":%s,\"games\":%s}}",
           arm ? "false" : "true", lb_profile_name(a.profile), a.translator_installed ? "true" : "false",
           !arm && offered(lb_catalog_find("translator-general", arch)) ? "true" : "false",
           !arm && offered(lb_catalog_find("translator-games", arch)) ? "true" : "false");
    printf(",\"play\":{\"state\":\"%s\",\"gsf_id\":", lb_play_name(a.play));
    js(a.gsf);
    printf(",\"register_url\":\"" UNCERTIFIED_URL "\"}");
    printf(",\"images\":[");
    int n, first = 1;
    const LbEntry *e = lb_catalog_all(&n);
    for (int i = 0; i < n; i++) {
        if (strcmp(e[i].arch, arch) && strcmp(e[i].arch, "any")) continue;
        uint64_t have = 0, part = 0;
        if (d >= 0 && lb_file_name_ok(e[i].file)) {
            struct stat st;
            char pn[160];
            if (!fstatat(d, e[i].file, &st, AT_SYMLINK_NOFOLLOW) && S_ISREG(st.st_mode)) have = (uint64_t)st.st_size;
            snprintf(pn, sizeof pn, "%s.part", e[i].file);
            if (!fstatat(d, pn, &st, AT_SYMLINK_NOFOLLOW) && S_ISREG(st.st_mode)) part = (uint64_t)st.st_size;
        }
        printf("%s{\"id\":", first ? "" : ",");
        js(e[i].id);
        printf(",\"file\":");
        js(e[i].file);
        printf(",\"size\":%llu,\"sha256\":", (unsigned long long)e[i].size);
        js(e[i].sha256);
        printf(",\"offered\":%s,\"downloaded\":%s,\"partial_bytes\":%llu,\"publisher\":", offered(&e[i]) ? "true" : "false",
               have && have == e[i].size ? "true" : "false", (unsigned long long)part);
        js(e[i].publisher);
        printf(",\"note\":");
        js(e[i].note);
        printf("}");
        first = 0;
    }
    if (d >= 0) close(d);
    const char *acts[8];
    int na;
    actions(&a, acts, &na);
    printf("],\"actions\":[");
    for (int i = 0; i < na; i++) printf("%s\"%s\"", i ? "," : "", acts[i]);
    printf("]}\n");
    return 0;
}

static int cmd_hooks(void) {
    printf("Future LordOS hooks this command stands in for (docs/ANDROID.md §6; each needs the maintainer's approval):\n"
           "  pkg-install                Store's existing admin.c job: lordos-bridge-android (not new)\n"
           "  X1  android-binder         admin.c: modprobe binder_linux devices=binder,hwbinder,vndbinder\n"
           "  X2  android-image-install  admin.c: <slot> by fd, size + SHA-256 rechecked as root\n"
           "                             slots: system-vanilla, system-gapps, vendor, translator-general, translator-games, translator-none\n"
           "  X3  android-start / -stop  admin.c: /usr/lib/lordos/bin/lord-droid, uid from the session\n"
           "  X4  android-binder-fds     admin.c: binder fds to the person's lord-droidd\n"
           "  X5  android-remove data|all  admin.c: data to the Trash, then delete (images too for \"all\")\n"
           "  X8  lord-droidd gsf-id     sandboxed agent: closed query for the Google Services Framework id\n"
           "  X11 fetcher                fixed hosts (SourceForge mirrors of Waydroid's OTA, dl.google.com), size caps\n"
           "  X14 GApps / translators    product + legal decision before the cards are published\n"
           "  lord-droidx                sandboxed helper extracting translator files (fds in, files out)\n"
           "  open-url                   LordOS's open-in-default-browser, fixed URL only\n");
    return 0;
}

int lb_android_main(int argc, char **argv) {
#ifdef LB_TESTING
    const char *cat = getenv("LORDOS_BRIDGE_CATALOG");
    if (cat && lb_catalog_load_file(cat)) { fprintf(stderr, "lordos-bridge: bad fixture catalog\n"); return 2; }
#endif
    if (argc >= 1 && !strcmp(argv[0], "enable")) return cmd_enable(argc - 1, argv + 1);
    if (argc >= 1 && !strcmp(argv[0], "disable")) return cmd_disable(argc - 1, argv + 1);
    if (argc >= 1 && !strcmp(argv[0], "status")) return cmd_status(argc - 1, argv + 1);
    if (argc >= 1 && !strcmp(argv[0], "image")) return cmd_image(argc - 1, argv + 1);
    if (argc >= 1 && !strcmp(argv[0], "play")) return cmd_play(argc - 1, argv + 1);
    if (argc >= 1 && !strcmp(argv[0], "translator")) return cmd_translator(argc - 1, argv + 1);
    if (argc >= 1 && !strcmp(argv[0], "hooks")) return cmd_hooks();
    fprintf(stderr, "usage: lordos-bridge android enable [--backend lord-droid|waydroid] [--translator none|general|games] [--yes]\n"
                    "                            disable [--remove] [--yes]\n"
                    "                            status [--json]\n"
                    "                            image fetch|verify [system-vanilla|vendor]\n"
                    "                            play setup|registered|remove [--yes]\n"
                    "                            translator set games|general|none [--yes]\n"
                    "                            hooks\n");
    return 2;
}
