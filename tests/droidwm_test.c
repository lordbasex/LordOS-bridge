/* droidwm_test.c — unit tests and a small random fuzz for android/wm/droidwm.c */
#include "../android/wm/droidwm.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int fails;
#define CHECK(c) do { if (!(c)) { fprintf(stderr, "FAIL %s:%d %s\n", __FILE__, __LINE__, #c); fails++; } } while (0)

static void t_pkg(void) {
    CHECK(dw_pkg_ok("org.fdroid.fdroid"));
    CHECK(dw_pkg_ok("a.b"));
    CHECK(dw_pkg_ok("com.Example_1.app"));
    CHECK(!dw_pkg_ok("single"));
    CHECK(!dw_pkg_ok(".a.b"));
    CHECK(!dw_pkg_ok("a..b"));
    CHECK(!dw_pkg_ok("a.b."));
    CHECK(!dw_pkg_ok("a.1b"));
    CHECK(!dw_pkg_ok("a.b c"));
    CHECK(!dw_pkg_ok("a.b/../x"));
    CHECK(!dw_pkg_ok("a.b;rm"));
    CHECK(!dw_pkg_ok(""));
    CHECK(!dw_pkg_ok(NULL));
    char big[300];
    memset(big, 'a', sizeof big - 1);
    big[1] = '.';
    big[sizeof big - 1] = 0;
    CHECK(!dw_pkg_ok(big));
}

static void t_label(void) {
    char o[DW_LABEL_MAX + 1];
    CHECK(!strcmp(dw_label_clean("  F-Droid  ", "org.fdroid.fdroid", o, sizeof o), "F-Droid"));
    CHECK(!strcmp(dw_label_clean("a\nb\tc", "x.y", o, sizeof o), "abc"));
    CHECK(!strcmp(dw_label_clean("", "org.fdroid.fdroid", o, sizeof o), "fdroid"));
    CHECK(!strcmp(dw_label_clean("\xff\xfe", "x.y", o, sizeof o), "y"));
    CHECK(!strcmp(dw_label_clean("evil\xe2\x80\xaegnp.exe", "x.y", o, sizeof o), "evilgnp.exe"));   /* RLO dropped */
    CHECK(!strcmp(dw_label_clean("Café ✓", "x.y", o, sizeof o), "Café ✓"));
    char lng[600];
    for (int i = 0; i < 200; i++) memcpy(lng + 3 * i, "\xe2\x9c\x93", 3);
    lng[600 - 1] = 0;
    dw_label_clean(lng, "x.y", o, sizeof o);
    CHECK(strlen(o) <= DW_LABEL_MAX && strlen(o) % 3 == 0);
}

static const char LIST[] =
    "Name: F-Droid\npackageName: org.fdroid.fdroid\ncategories:\n\tandroid.intent.category.LAUNCHER\n"
    "Name: Settings\npackageName: com.android.settings\ncategories:\n\tandroid.intent.category.LAUNCHER\n"
    "Name: Evil\npackageName: ../../etc/x\ncategories:\n\tandroid.intent.category.LAUNCHER\n"
    "Name: Service\npackageName: org.example.svc\ncategories:\n"
    "Name: Line\\break\r\npackageName: org.example.slash\r\ncategories:\n\tandroid.intent.category.LAUNCHER\n";

static void t_list(void) {
    DwApp a[8];
    int bad = 0, n = dw_applist_parse(LIST, sizeof LIST - 1, a, 8, &bad);
    CHECK(n == 4);
    CHECK(bad == 1);
    CHECK(!strcmp(a[0].pkg, "org.fdroid.fdroid") && !strcmp(a[0].label, "F-Droid") && a[0].launcher);
    CHECK(!strcmp(a[2].pkg, "org.example.svc") && !a[2].launcher);
    CHECK(!strcmp(a[3].pkg, "org.example.slash"));
    CHECK(!dw_pkg_hidden(a[1].pkg) && !dw_pkg_hidden(a[0].pkg));
    n = dw_applist_parse(LIST, sizeof LIST - 1, a, 1, &bad);
    CHECK(n == 1);

    char out[4096];
    int l = dw_desktop_render(&a[3], "/usr/lib/lordos/bin/lord-droid-wm", "/home/p/.local/share/lordos/android/icons/x.png", 0, out, sizeof out);
    CHECK(l > 0 && (size_t)l == strlen(out));
    CHECK(strstr(out, "Name=Line\\\\break\n"));
    CHECK(strstr(out, "Exec=/usr/lib/lordos/bin/lord-droid-wm launch org.example.slash\n"));
    CHECK(strstr(out, "StartupWMClass=waydroid.org.example.slash\n"));
    CHECK(!strstr(out, "NoDisplay"));
    CHECK(dw_desktop_render(&a[3], "/usr/bin/waydroid", "rel/icon.png", 0, out, sizeof out) < 0);
    CHECK(dw_desktop_render(&a[3], "/usr/bin/way droid", "", 0, out, sizeof out) < 0);
    CHECK(dw_desktop_render(&a[3], "/usr/bin/waydroid", "/a/../b.png", 0, out, sizeof out) < 0);
    CHECK(dw_desktop_render(&a[3], "/usr/bin/waydroid", "", 1, out, 80) < 0);
    l = dw_desktop_render(&a[3], "/usr/bin/waydroid", "", 1, out, sizeof out);
    CHECK(l > 0 && strstr(out, "NoDisplay=true\n") && !strstr(out, "Icon="));
    CHECK(!strstr(out, "waydroid app") && !strstr(out, "Actions="));
    /* Android's Settings: visible, named "Android settings" (+ es, pt) */
    l = dw_desktop_render(&a[1], "/usr/lib/lordos/bin/lord-droid-wm", "", dw_pkg_hidden(a[1].pkg), out, sizeof out);
    CHECK(l > 0 && strstr(out, "Name=Android settings\nName[es]=Ajustes de Android\nName[pt]=Configurações do Android\n") &&
          !strstr(out, "NoDisplay") && strstr(out, "Exec=/usr/lib/lordos/bin/lord-droid-wm launch com.android.settings\n"));
    /* private space ("Add" on the maintainer's PC) and the IME stay out of the launcher */
    CHECK(dw_pkg_hidden("com.android.privatespace") && dw_pkg_hidden("com.android.inputmethod.latin"));
    /* the export's versionCode reaches the entry (Settings → Android shows it); junk is dropped */
    static const char V[] = "# lordos-icon-export 1\nName: A\npackageName: org.a.b\nversionCode: 1234\nName: B\npackageName: org.b.c\n"
                            "versionCode: 12x\nName: C\npackageName: org.c.d\nversionCode: 99999999999999999999\n";
    DwApp v[4];
    CHECK(dw_applist_parse(V, sizeof V - 1, v, 4, &bad) == 3 && v[0].version == 1234 && v[1].version == -1 && v[2].version == -1);
    CHECK(dw_desktop_render(&v[0], "/usr/lib/lordos/bin/lord-droid-wm", "", 0, out, sizeof out) > 0 && strstr(out, "X-LordOS-Android-Version=1234\n"));
    CHECK(dw_desktop_render(&v[1], "/usr/lib/lordos/bin/lord-droid-wm", "", 0, out, sizeof out) > 0 && !strstr(out, "X-LordOS-Android-Version"));
}

static size_t mkpng(unsigned char *b, uint32_t w, uint32_t h, int type, int depth) {
    static const unsigned char sig[8] = { 0x89, 'P', 'N', 'G', '\r', '\n', 0x1A, '\n' };
    size_t o = 0;
    memcpy(b, sig, 8); o = 8;
    unsigned char ihdr[25] = { 0, 0, 0, 13, 'I', 'H', 'D', 'R', (unsigned char)(w >> 24), (unsigned char)(w >> 16), (unsigned char)(w >> 8), (unsigned char)w,
                               (unsigned char)(h >> 24), (unsigned char)(h >> 16), (unsigned char)(h >> 8), (unsigned char)h, (unsigned char)depth, (unsigned char)type, 0, 0, 0, 0, 0, 0, 0 };
    memcpy(b + o, ihdr, 25); o += 25;
    unsigned char idat[14] = { 0, 0, 0, 2, 'I', 'D', 'A', 'T', 1, 2, 0, 0, 0, 0 };
    memcpy(b + o, idat, 14); o += 14;
    unsigned char iend[12] = { 0, 0, 0, 0, 'I', 'E', 'N', 'D', 0xAE, 0x42, 0x60, 0x82 };
    memcpy(b + o, iend, 12); o += 12;
    return o;
}

static void t_png(void) {
    unsigned char b[128];
    uint32_t w, h;
    size_t n = mkpng(b, 192, 192, 6, 8);
    CHECK(!dw_png_check(b, n, &w, &h) && w == 192 && h == 192);
    CHECK(dw_png_check(b, n - 12, &w, &h));                 /* no IEND */
    n = mkpng(b, 4096, 4096, 6, 8);
    CHECK(dw_png_check(b, n, &w, &h));
    n = mkpng(b, 0, 10, 6, 8);
    CHECK(dw_png_check(b, n, &w, &h));
    n = mkpng(b, 64, 64, 6, 4);
    CHECK(dw_png_check(b, n, &w, &h));
    n = mkpng(b, 500, 10, 6, 8);
    CHECK(dw_png_check(b, n, &w, &h));                      /* aspect */
    n = mkpng(b, 64, 64, 3, 8);
    b[8 + 25] = 0x7f;                                       /* IDAT length far past the end */
    CHECK(dw_png_check(b, n, &w, &h));
    CHECK(dw_png_check(b, 5, &w, &h));
}

/* LordOSIconExport's apps.list (image/lordos-android/.../LordOSIconExport, AppsList.java): the parser must read it as
 * it reads `waydroid app list`, skipping the extra per-app lines, and recognise the first line */
static const char EXPORT_LIST[] =
    DW_EXPORT_MAGIC
    "Name: F-Droid\npackageName: org.fdroid.fdroid\nactivity: org.fdroid.fdroid.views.main.MainActivity\n"
    "iconShape: adaptive\nversionCode: 1021050\niconCrc: 3a1f00c2\ncategories:\n\tandroid.intent.category.LAUNCHER\n\n"
    "Name: Notes packageName: evil.pkg\npackageName: org.fossify.notes\nactivity: org.fossify.notes.activities.MainActivity\n"
    "iconShape: legacy\nversionCode: 7\niconCrc: 00000000\ncategories:\n\tandroid.intent.category.LAUNCHER\n\n";

static void t_export_list(void) {
    DwApp a[8];
    int bad = 0, n = dw_applist_parse(EXPORT_LIST, sizeof EXPORT_LIST - 1, a, 8, &bad);
    CHECK(n == 2 && bad == 0);
    CHECK(!strcmp(a[0].pkg, "org.fdroid.fdroid") && !strcmp(a[0].label, "F-Droid") && a[0].launcher);
    /* a label that looks like a key on the same line stays a label */
    CHECK(!strcmp(a[1].pkg, "org.fossify.notes") && !strcmp(a[1].label, "Notes packageName: evil.pkg") && a[1].launcher);
    CHECK(dw_applist_is_export(EXPORT_LIST, sizeof EXPORT_LIST - 1));
    CHECK(!dw_applist_is_export(LIST, sizeof LIST - 1));
    CHECK(!dw_applist_is_export(EXPORT_LIST, 5));
    CHECK(!dw_applist_is_export(NULL, 0));
    /* an image without the two lines: absent (-1), and the entry says nothing (LordOS: may notify) */
    CHECK(a[0].notify == -1 && a[0].push == -1);
    char out[2048];
    CHECK(dw_desktop_render(&a[0], "/usr/lib/lordos/bin/lord-droid-wm", "", 0, out, sizeof out) > 0);
    CHECK(!strstr(out, "X-LordOS-Android-Notifications") && !strstr(out, "X-LordOS-Android-Push"));
    /* LordOSIconExport's notifications: and push: lines (plan A, 2026-12-14) */
    static const char L2[] = DW_EXPORT_MAGIC
        "Name: Signal\npackageName: org.thoughtcrime.securesms\nversionCode: 5\nnotifications: granted\npush: yes\n"
        "categories:\n\tandroid.intent.category.LAUNCHER\n\n"
        "Name: VLC\npackageName: org.videolan.vlc\nnotifications: denied\npush: no\ncategories:\n\tandroid.intent.category.LAUNCHER\n\n"
        "Name: Odd\npackageName: com.odd.app\nnotifications: Granted\npush: yes please\nnotifications:\n\n"
        "Name: Last\npackageName: com.last.app\npush: no\n";
    n = dw_applist_parse(L2, sizeof L2 - 1, a, 8, &bad);
    CHECK(n == 4 && bad == 0);
    CHECK(a[0].notify == 1 && a[0].push == 1 && a[0].version == 5 && a[0].launcher);
    CHECK(a[1].notify == 0 && a[1].push == 0 && a[1].launcher);
    CHECK(a[2].notify == -1 && a[2].push == -1);                 /* anything but the exact words: absent */
    CHECK(a[3].notify == -1 && a[3].push == 0);                   /* each line on its own; a new entry starts fresh */
    CHECK(dw_desktop_render(&a[0], "/usr/lib/lordos/bin/lord-droid-wm", "", 0, out, sizeof out) > 0);
    CHECK(strstr(out, "\nX-LordOS-Android-Notifications=granted\n") && strstr(out, "\nX-LordOS-Android-Push=yes\n"));
    CHECK(dw_desktop_render(&a[1], "/usr/lib/lordos/bin/lord-droid-wm", "", 0, out, sizeof out) > 0);
    CHECK(strstr(out, "\nX-LordOS-Android-Notifications=denied\n") && strstr(out, "\nX-LordOS-Android-Push=no\n"));
    CHECK(dw_desktop_render(&a[3], "/usr/lib/lordos/bin/lord-droid-wm", "", 0, out, sizeof out) > 0);
    CHECK(!strstr(out, "Notifications=") && strstr(out, "\nX-LordOS-Android-Push=no\n"));
}

static void t_png_export(void) {
    unsigned char b[128];
    size_t n = mkpng(b, DW_EXPORT_DIM, DW_EXPORT_DIM, 6, 8);
    CHECK(!dw_png_check_export(b, n));
    n = mkpng(b, 192, 192, 6, 8);
    CHECK(dw_png_check_export(b, n));                       /* passes dw_png_check, not the exporter's size */
    n = mkpng(b, DW_EXPORT_DIM, DW_EXPORT_DIM, 6, 16);
    CHECK(dw_png_check_export(b, n));                       /* 16-bit */
    n = mkpng(b, DW_EXPORT_DIM, DW_EXPORT_DIM, 2, 8);
    CHECK(dw_png_check_export(b, n));                       /* RGB, no alpha */
    n = mkpng(b, DW_EXPORT_DIM, DW_EXPORT_DIM, 3, 8);
    CHECK(dw_png_check_export(b, n));                       /* palette */
    n = mkpng(b, DW_EXPORT_DIM, DW_EXPORT_DIM, 6, 8);
    b[28] = 1;                                              /* Adam7 */
    CHECK(dw_png_check_export(b, n));
    n = mkpng(b, DW_EXPORT_DIM, DW_EXPORT_DIM, 6, 8);
    CHECK(dw_png_check_export(b, n - 12));                  /* no IEND */
    CHECK(dw_png_check_export(b, 5));
    CHECK(dw_png_check_export(NULL, 0));
}

static void fuzz(void) {
    srand(1);
    static char buf[4096];
    DwApp a[16];
    char out[8192];
    for (int it = 0; it < 200000; it++) {
        size_t n = (size_t)(rand() % (int)sizeof buf);
        for (size_t i = 0; i < n; i++) {
            int r = rand() % 16;
            buf[i] = r == 0 ? '\n' : r == 1 ? '\t' : r < 4 ? "Name: packageName: categories:."[rand() % 31] : (char)rand();
        }
        int bad, k = dw_applist_parse(buf, n, a, 16, &bad);
        for (int i = 0; i < k; i++) {
            if (!dw_pkg_ok(a[i].pkg)) { fprintf(stderr, "FAIL fuzz pkg\n"); fails++; }
            int l = dw_desktop_render(&a[i], "/usr/bin/waydroid", "", 0, out, sizeof out);
            if (l > 0) {
                /* exactly the expected number of lines: no injected keys */
                int lines = 0;
                for (int j = 0; j < l; j++) lines += out[j] == '\n';
                if (lines != (strcmp(a[i].pkg, "com.android.settings") ? 9 : 11)) { fprintf(stderr, "FAIL fuzz lines %d\n", lines); fails++; }
            }
        }
        uint32_t w, h;
        dw_png_check((unsigned char *)buf, n, &w, &h);
        dw_png_check_export((unsigned char *)buf, n);
        dw_state_ready(buf, n);                                        /* the state file is root's, but read as untrusted */
    }
}

/* waiting for an Android that is starting (ws237: launch 40 ms after android-start, 23 s before the launcher) */
static void t_wait(void) {
    const char *up = "pid=1234\nstarted=100.000\nlauncher_s=23.41\ncgroup=/x/android\nrender=\nshared=on\n";
    const char *starting = "pid=1234\nstarted=100.000\nlauncher_s=-1.00\ncgroup=/x/android\n";
    CHECK(dw_state_ready(up, strlen(up)) == 1);
    CHECK(dw_state_ready(starting, strlen(starting)) == 0);
    CHECK(dw_state_ready("pid=1\n", 6) == 0);                         /* no launcher_s line yet */
    CHECK(dw_state_ready("", 0) == 0);
    CHECK(dw_state_ready(NULL, 0) == -1);
    CHECK(dw_state_ready("launcher_s=0.00\n", 16) == 1);
    CHECK(dw_state_ready("launcher_s=7", 12) == 1);                     /* no final newline */
    CHECK(dw_state_ready("launcher_s=\n", 12) == 0);
    CHECK(dw_state_ready("launcher_s=abc\n", 15) == 0);
    CHECK(dw_state_ready("launcher_s=1.2.3\n", 17) == 0);
    CHECK(dw_state_ready("launcher_s=nan\n", 15) == 0);
    CHECK(dw_state_ready("xlauncher_s=5\n", 14) == 0);                 /* exact key only */
    CHECK(dw_state_ready("launcher_s=5", 5) == 0);                      /* the length bounds the read */
    CHECK(dw_state_ready("busy=install\nlauncher_s=3.00\n", 28) == 1);

    /* frozen: "not running" at once, whatever else */
    CHECK(dw_wait_step(1, 1, 0, 1) == DW_WAIT_OFF);
    CHECK(dw_wait_step(1, 1, 1, 1) == DW_WAIT_OFF);
    /* ready, or the state can't be read: the request goes, its answer decides */
    CHECK(dw_wait_step(0, 1, 1, 1) == DW_WAIT_CALL);
    CHECK(dw_wait_step(0, 1, -1, 1) == DW_WAIT_CALL);
    CHECK(dw_wait_step(0, 1, 1, 0) == DW_WAIT_CALL);
    /* starting: wait while time remains, then "not running" */
    CHECK(dw_wait_step(0, 1, 0, 1) == DW_WAIT_POLL);
    CHECK(dw_wait_step(0, 1, 0, 0) == DW_WAIT_OFF);
    /* no unit (stopped): no waiting, the request answers at once as before */
    CHECK(dw_wait_step(0, 0, 0, 1) == DW_WAIT_CALL);
    CHECK(dw_wait_step(0, 0, 1, 1) == DW_WAIT_CALL);

    CHECK(dw_wait_again(1, 0, 1, 1) == 1);
    CHECK(dw_wait_again(0, 0, 1, 1) == 0);                              /* an answer is taken as it is */
    CHECK(dw_wait_again(1, 1, 1, 1) == 0);                              /* paused meanwhile */
    CHECK(dw_wait_again(1, 0, 0, 1) == 0);                              /* stopped meanwhile */
    CHECK(dw_wait_again(1, 0, 1, 0) == 0);                              /* time is up */
}

int main(void) {
    t_pkg();
    t_label();
    t_list();
    t_png();
    t_png_export();
    t_export_list();
    t_wait();
    fuzz();
    if (fails) { fprintf(stderr, "%d failures\n", fails); return 1; }
    puts("droidwm: all tests passed");
    return 0;
}
