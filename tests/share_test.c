/* share_test.c — files between LordOS and Android apps (android/launcher/share.c, received.c): the arguments of
 * `share` / `share-targets`, LordOSShare's answers, the outbox index, the name cleaner (with a random loop) and the
 * move into a Received folder on temporary folders (links, FIFOs, limits, clashes, never overwriting). */
#include "../android/launcher/share.h"
#include "../android/launcher/droid.h"
#include <dirent.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

static int fails;
#define CHECK(x) do { if (!(x)) { fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #x); fails++; } } while (0)

static int utf8_valid(const char *s) {
    const unsigned char *p = (const unsigned char *)s;
    while (*p) {
        int l = *p < 0x80 ? 1 : *p >= 0xF0 ? 4 : *p >= 0xE0 ? 3 : *p >= 0xC2 ? 2 : 0;
        if (!l) return 0;
        for (int i = 1; i < l; i++) if ((p[i] & 0xC0) != 0x80) return 0;
        p += l;
    }
    return 1;
}

/* the invariants every cleaned name keeps */
static int name_sane(const char *s) {
    size_t n = strlen(s);
    if (n == 0 || n > SHARE_NAME_MAX || s[0] == '.' || s[0] == ' ' || strchr(s, '/') || !utf8_valid(s)) return 0;
    for (size_t i = 0; i < n; i++) if ((unsigned char)s[i] < 0x20 || s[i] == 0x7f) return 0;
    if (strstr(s, "\xe2\x80\xae") || strstr(s, "\xc2\x85")) return 0;    /* U+202E, U+0085 */
    return 1;
}

static void t_args(void) {
    CHECK(share_pkg_ok("org.fdroid.fdroid", SHARE_PKG_MAX));
    CHECK(share_pkg_ok("com.Example_1.app", SHARE_PKG_MAX));
    CHECK(!share_pkg_ok("single", SHARE_PKG_MAX));
    CHECK(!share_pkg_ok("a..b", SHARE_PKG_MAX));
    CHECK(!share_pkg_ok("a.b.", SHARE_PKG_MAX));
    CHECK(!share_pkg_ok("a.1b", SHARE_PKG_MAX));
    CHECK(!share_pkg_ok("a.b;reboot", SHARE_PKG_MAX));
    CHECK(!share_pkg_ok("-n.x", SHARE_PKG_MAX));
    CHECK(!share_pkg_ok(NULL, SHARE_PKG_MAX));
    char big[260];
    memset(big, 'a', sizeof big - 1);
    big[sizeof big - 1] = 0;
    big[1] = '.';
    CHECK(!share_pkg_ok(big, SHARE_PKG_MAX));
    big[SHARE_PKG_MAX] = 0;
    CHECK(share_pkg_ok(big, SHARE_PKG_MAX));

    CHECK(share_drop_id_ok("0123456789abcdef0123456789abcdef"));
    CHECK(!share_drop_id_ok("0123456789ABCDEF0123456789abcdef"));
    CHECK(!share_drop_id_ok("0123456789abcdef0123456789abcde"));
    CHECK(!share_drop_id_ok("0123456789abcdef0123456789abcdef0"));
    CHECK(!share_drop_id_ok("../../../../../../etc/passwd/xxxx"));
    CHECK(!share_drop_id_ok("0123456789abcdef0123456789abcde/"));
    CHECK(!share_drop_id_ok(""));
    CHECK(!share_drop_id_ok(NULL));

    CHECK(share_mime_ok("image/png"));
    CHECK(share_mime_ok("application/vnd.oasis.opendocument.text"));
    CHECK(share_mime_ok("application/octet-stream"));
    CHECK(share_mime_ok("text/x-c++src"));
    CHECK(!share_mime_ok("image/*"));
    CHECK(!share_mime_ok("*/*"));
    CHECK(!share_mime_ok("Image/png"));
    CHECK(!share_mime_ok("image"));
    CHECK(!share_mime_ok("image/"));
    CHECK(!share_mime_ok("/png"));
    CHECK(!share_mime_ok("image/png/x"));
    CHECK(!share_mime_ok("image/png,text/plain"));     /* the --esa separator */
    CHECK(!share_mime_ok("image/png "));
    CHECK(!share_mime_ok("-image/png"));
    CHECK(!share_mime_ok(NULL));
    char m[300];
    memset(m, 'a', 127);
    m[127] = '/';
    memset(m + 128, 'b', 127);
    m[255] = 0;
    CHECK(share_mime_ok(m));
    m[255] = 'b';
    m[256] = 0;
    CHECK(!share_mime_ok(m));
}

static void clean(const char *in, char *out) { share_name_clean(in, strlen(in), out); }

static void t_names(void) {
    char o[SHARE_NAME_MAX + 1];
    clean("photo.jpg", o); CHECK(!strcmp(o, "photo.jpg"));
    clean("a/b/c.txt", o); CHECK(!strcmp(o, "abc.txt"));
    clean("../../etc/passwd", o); CHECK(!strcmp(o, "etcpasswd"));
    clean(".bashrc", o); CHECK(!strcmp(o, "bashrc"));
    clean("/.ssh", o); CHECK(!strcmp(o, "ssh"));
    clean(" . .x", o); CHECK(!strcmp(o, "x"));
    clean("a\nb\tc\x7f" "d", o); CHECK(!strcmp(o, "abcd"));
    clean("evil\xe2\x80\xaegnp.exe", o); CHECK(!strcmp(o, "evilgnp.exe"));
    clean("x\xc2\x85y", o); CHECK(!strcmp(o, "xy"));                 /* C1 NEL */
    clean("bad\xff\xfe" "byte", o); CHECK(!strcmp(o, "badbyte"));
    clean("\xc0\xaf" "overlong", o); CHECK(!strcmp(o, "overlong"));
    clean("\xed\xa0\x80" "surrogate", o); CHECK(!strcmp(o, "surrogate"));
    clean("Résumé – 日本語 🎉.pdf", o); CHECK(!strcmp(o, "Résumé – 日本語 🎉.pdf"));
    clean("", o); CHECK(!strcmp(o, "file"));
    clean("....", o); CHECK(!strcmp(o, "file"));
    clean("/", o); CHECK(!strcmp(o, "file"));
    CHECK(share_name_clean(NULL, 5, o) == 4 && !strcmp(o, "file"));
    /* long: cut at a character boundary, the extension kept */
    char lng[1200] = "";
    for (int i = 0; i < 150; i++) strcat(lng, "ñ");
    strcat(lng, ".jpeg");
    clean(lng, o);
    CHECK(strlen(o) <= SHARE_NAME_MAX && name_sane(o));
    CHECK(strlen(o) >= SHARE_NAME_MAX - 1 && !strcmp(o + strlen(o) - 5, ".jpeg"));
    /* long with a "long extension": no extension kept, just cut */
    memset(lng, 'x', 400);
    lng[400] = 0;
    lng[10] = '.';
    clean(lng, o);
    CHECK(strlen(o) == SHARE_NAME_MAX && name_sane(o));
    /* NUL inside the bytes is dropped, not a terminator */
    CHECK(share_name_clean("a\0b", 3, o) == 2 && !strcmp(o, "ab"));

    char k[SHARE_NAME_MAX + 1];
    CHECK(!share_name_numbered("a.txt", 2, k) && !strcmp(k, "a (2).txt"));
    CHECK(!share_name_numbered("archive.tar.gz", 3, k) && !strcmp(k, "archive.tar (3).gz"));
    CHECK(!share_name_numbered("README", 10, k) && !strcmp(k, "README (10)"));
    CHECK(share_name_numbered("a", 1, k) < 0);
    CHECK(share_name_numbered("a", SHARE_NUMBER_MAX + 1, k) < 0);
    lng[0] = 0;
    for (int i = 0; i < 66; i++) strcat(lng, "語");
    strcat(lng, ".pdf");                                 /* 202 bytes before cleaning */
    clean(lng, o);
    CHECK(!share_name_numbered(o, 9999, k) && strlen(k) <= SHARE_NAME_MAX && name_sane(k) &&
          !strcmp(k + strlen(k) - 11, " (9999).pdf"));
    /* aliasing out with the input is allowed */
    snprintf(k, sizeof k, "x.png");
    CHECK(!share_name_numbered(k, 2, k) && !strcmp(k, "x (2).png"));

    /* random bytes: the invariants always hold */
    unsigned long long s = 0x9e3779b97f4a7c15ull;
    static const char pool[] = "./ \n\t\x7f" "a\xc3\xa9\xe2\x80\xae\xf0\x9f\x8e\x89\xff\xc2\x85\xed\xa0\x80";
    for (int it = 0; it < 200000; it++) {
        char in[600];
        s ^= s << 13; s ^= s >> 7; s ^= s << 17;
        size_t n = (size_t)(s % sizeof in);
        for (size_t i = 0; i < n; i++) {
            s ^= s << 13; s ^= s >> 7; s ^= s << 17;
            in[i] = (s & 1) ? (char)(s >> 8) : pool[(s >> 8) % (sizeof pool - 1)];
        }
        size_t l = share_name_clean(in, n, o);
        if (l != strlen(o) || !name_sane(o)) { CHECK(!"cleaned name sane"); break; }
        unsigned kk = 2 + (unsigned)(s % (SHARE_NUMBER_MAX - 1));
        if (share_name_numbered(o, kk, k) || !name_sane(k)) { CHECK(!"numbered name sane"); break; }
    }
}

static void t_answers(void) {
    char d[256];
    int code = -9;
    const char *ok = "Broadcasting: Intent { act=org.lordos.share.action.SHARE flg=0x10400010 (has extras) }\n"
                     "Broadcast completed: result=0, data=\"lordos-share 1\"\n";
    CHECK(!share_am_result(ok, strlen(ok), &code, d, sizeof d) && code == 0 && !strcmp(d, "lordos-share 1"));
    CHECK(share_exit_code(1, code, d) == 0);
    const char *nh = "Broadcast completed: result=4, data=\"lordos-share 1\"\n";
    CHECK(!share_am_result(nh, strlen(nh), &code, d, sizeof d) && share_exit_code(1, code, d) == 4);
    const char *ar = "Broadcast completed: result=2, data=\"lordos-share 1\"\n";
    CHECK(!share_am_result(ar, strlen(ar), &code, d, sizeof d) && share_exit_code(1, code, d) == 2);
    /* nobody answered (LordOSShare missing): result 0 without the magic is a failure */
    const char *none = "Broadcasting: Intent { }\nBroadcast completed: result=0\n";
    CHECK(!share_am_result(none, strlen(none), &code, d, sizeof d) && code == 0 && d[0] == 0);
    CHECK(share_exit_code(1, code, d) == SHARE_EXIT_FAILED);
    const char *three = "Broadcast completed: result=3, data=\"lordos-share 1\"\n";
    CHECK(!share_am_result(three, strlen(three), &code, d, sizeof d) && share_exit_code(1, code, d) == SHARE_EXIT_FAILED);
    const char *neg = "Broadcast completed: result=-1, data=\"lordos-share 1\"\n";
    CHECK(!share_am_result(neg, strlen(neg), &code, d, sizeof d) && code == -1 && share_exit_code(1, code, d) == 1);
    CHECK(share_am_result("garbage", 7, &code, d, sizeof d) < 0);
    CHECK(share_am_result("Broadcast completed: result=x", 29, &code, d, sizeof d) < 0);
    CHECK(share_am_result("Broadcast completed: result=99999999999", 39, &code, d, sizeof d) < 0);
    const char *unterminated = "Broadcast completed: result=0, data=\"lordos-share 1\n";
    CHECK(share_am_result(unterminated, strlen(unterminated), &code, d, sizeof d) < 0);
    CHECK(share_exit_code(0, 0, SHARE_RESULT_MAGIC) == SHARE_EXIT_FAILED);
    char small[4];
    CHECK(share_am_result(ok, strlen(ok), &code, small, sizeof small) < 0);

    /* share-targets: multi-line data, filtered again */
    const char *tg = "Broadcasting: Intent { }\nBroadcast completed: result=0, data=\"lordos-share-targets 1\n"
                     "org.telegram.messenger\ncom.example.mail\nbad pkg\n../x\norg.telegram.messenger\n\ncom.k9\"\n";
    static char data[8192], out[8192];
    CHECK(!share_am_result(tg, strlen(tg), &code, data, sizeof data) && code == 0);
    CHECK(share_targets_filter(data, out, sizeof out) == 3);
    CHECK(!strcmp(out, "lordos-share-targets 1\norg.telegram.messenger\ncom.example.mail\ncom.k9\n"));
    CHECK(share_targets_filter("lordos-share-targets 1", out, sizeof out) == 0 && !strcmp(out, "lordos-share-targets 1\n"));
    CHECK(share_targets_filter("lordos-share-targets 2\na.b", out, sizeof out) < 0);
    CHECK(share_targets_filter("lordos-share-targets 1x", out, sizeof out) < 0);
    CHECK(share_targets_filter("lordos-share 1", out, sizeof out) < 0);
    /* at most SHARE_TARGETS_MAX lines */
    size_t o = (size_t)snprintf(data, sizeof data, "lordos-share-targets 1\n");
    for (int i = 0; i < SHARE_TARGETS_MAX + 30; i++) o += (size_t)snprintf(data + o, sizeof data - o, "org.app%d.x\n", i);
    CHECK(share_targets_filter(data, out, sizeof out) == SHARE_TARGETS_MAX);
    CHECK(share_targets_filter(data, out, 40) < 0);
}

static void t_index(void) {
    const char *name[SHARE_FILES_MAX];
    char a[] = "lordos-share-out 1\n0\tphoto.jpg\n1\t\n19\tlast one.pdf\n";
    CHECK(share_outbox_index(a, strlen(a), name) == 3);
    CHECK(name[0] && !strcmp(name[0], "photo.jpg") && name[1] && !name[1][0] && !name[2] && !strcmp(name[19], "last one.pdf"));
    char b[] = "lordos-share-out 1\n0\ta\n0\tb\n";
    CHECK(share_outbox_index(b, strlen(b), name) < 0);
    char c[] = "lordos-share-out 1\n01\ta\n";
    CHECK(share_outbox_index(c, strlen(c), name) < 0);
    char d[] = "lordos-share-out 1\n20\ta\n";
    CHECK(share_outbox_index(d, strlen(d), name) < 0);
    char e[] = "lordos-share-out 1\n0\ta";
    CHECK(share_outbox_index(e, strlen(e), name) < 0);
    char f[] = "lordos-share-out 2\n0\ta\n";
    CHECK(share_outbox_index(f, strlen(f), name) < 0);
    char g[] = "lordos-share-out 1\n-1\ta\n";
    CHECK(share_outbox_index(g, strlen(g), name) < 0);
    char h[] = "lordos-share-out 1\n";
    CHECK(share_outbox_index(h, strlen(h), name) == 0);
    char z[] = "lordos-share-out 1\n0\ta\0b\n";
    CHECK(share_outbox_index(z, sizeof z - 1, name) < 0);
}

static void put(int dir, const char *name, const char *text) {
    int fd = openat(dir, name, O_WRONLY | O_CREAT | O_TRUNC, 0600);
    if (fd < 0 || write(fd, text, strlen(text)) != (ssize_t)strlen(text)) { CHECK(!"write fixture"); }
    if (fd >= 0) close(fd);
}
static int has(int dir, const char *name, const char *text) {
    char b[256] = "";
    int fd = openat(dir, name, O_RDONLY | O_NOFOLLOW);
    if (fd < 0) return 0;
    ssize_t r = read(fd, b, sizeof b - 1);
    close(fd);
    return r >= 0 && (size_t)r == strlen(text) && !memcmp(b, text, (size_t)r);
}
static int count_entries(int dir) {
    int fd = dup(dir);
    DIR *d = fdopendir(fd);
    int n = 0;
    struct dirent *e;
    while (d && (e = readdir(d))) if (strcmp(e->d_name, ".") && strcmp(e->d_name, "..")) n++;
    if (d) closedir(d);
    return n;
}

static void t_move(void) {
    char tmpl[] = "/tmp/share-test-XXXXXX";
    const char *tmpdir = getenv("TMPDIR");
    char root[512];
    if (tmpdir && tmpdir[0] == '/') { snprintf(root, sizeof root, "%s/share-test-XXXXXX", tmpdir); }
    else snprintf(root, sizeof root, "%s", tmpl);
    if (!mkdtemp(root)) { CHECK(!"mkdtemp"); return; }
    int top = open(root, O_RDONLY | O_DIRECTORY);
    CHECK(top >= 0 && !mkdirat(top, "outbox", 0700) && !mkdirat(top, "home", 0700));
    int outbox = openat(top, "outbox", O_RDONLY | O_DIRECTORY);
    const char *id = "00112233445566778899aabbccddeeff";
    CHECK(!mkdirat(outbox, id, 0700));
    int b = openat(outbox, id, O_RDONLY | O_DIRECTORY);
    put(b, "0", "first");
    put(b, "1", "second");
    put(top, "secret", "do not copy");
    char lk[600];
    snprintf(lk, sizeof lk, "%s/secret", root);
    CHECK(!symlinkat(lk, b, "2"));                       /* a link: never followed */
    CHECK(!mkfifoat(b, "3", 0600));                     /* a FIFO: never opened for reading (no hang) */
    int big = openat(b, "4", O_WRONLY | O_CREAT, 0600);  /* sparse, past 2 GiB: skipped */
    CHECK(big >= 0 && !ftruncate(big, (off_t)SHARE_FILE_MAX + 1));
    close(big);
    put(b, "5", "unlisted");
    put(b, SHARE_OUT_INDEX, "lordos-share-out 1\n0\t.hidden/../report.txt\n1\treport.txt\n2\tlink\n3\tfifo\n4\tbig\n6\tmissing\n");

    ShareBatch sb;
    CHECK(share_out_open(outbox, id, &sb) == 2);
    CHECK(!strcmp(sb.name[0], "hidden..report.txt") && !strcmp(sb.name[1], "report.txt"));
    CHECK(share_out_open(outbox, "../outbox", &sb) < 0);

    /* the Received folder: a link at ~/Android is refused */
    char home[600];
    snprintf(home, sizeof home, "%s/home", root);
    int h = openat(top, "home", O_RDONLY | O_DIRECTORY);
    CHECK(!symlinkat(root, h, "Android"));
    CHECK(share_received_dir(home, getuid()) < 0);
    CHECK(!unlinkat(h, "Android", 0));
    CHECK(share_received_dir(home, getuid() + 1) < 0);   /* not the person's */
    int recv = share_received_dir(home, getuid());
    CHECK(recv >= 0);
    struct stat st;
    CHECK(recv >= 0 && !fstat(recv, &st) && (st.st_mode & 0777) == 0700);
    put(recv, "report.txt", "already here");

    CHECK(share_out_open(outbox, id, &sb) == 2);
    char saved[SHARE_FILES_MAX][SHARE_NAME_MAX + 1];
    CHECK(share_received_write(&sb, recv, saved) == 2);
    share_batch_close(&sb);
    CHECK(!strcmp(saved[0], "hidden..report.txt") && !strcmp(saved[1], "report (2).txt"));
    CHECK(has(recv, "report.txt", "already here"));     /* never overwritten */
    CHECK(has(recv, "report (2).txt", "second"));
    CHECK(has(recv, "hidden..report.txt", "first"));
    CHECK(count_entries(recv) == 3);                    /* no temporary file left */
    int sf = openat(recv, "hidden..report.txt", O_RDONLY);
    CHECK(sf >= 0 && !fstat(sf, &st) && (st.st_mode & 0777) == 0600);
    if (sf >= 0) close(sf);

    /* the same batch again: numbered further */
    CHECK(share_out_open(outbox, id, &sb) == 2);
    CHECK(share_received_write(&sb, recv, saved) == 2);
    share_batch_close(&sb);
    CHECK(!strcmp(saved[1], "report (3).txt") && !strcmp(saved[0], "hidden..report (2).txt"));

    CHECK(!share_out_remove(outbox, id));
    CHECK(faccessat(outbox, id, F_OK, AT_SYMLINK_NOFOLLOW) < 0);
    CHECK(has(top, "secret", "do not copy"));           /* the link's target survives the clean-up */
    /* a bad index refuses the batch */
    CHECK(!mkdirat(outbox, id, 0700));
    b = openat(outbox, id, O_RDONLY | O_DIRECTORY);
    put(b, "0", "x");
    put(b, SHARE_OUT_INDEX, "lordos-share-out 1\n0\tx");
    CHECK(share_out_open(outbox, id, &sb) < 0);
    CHECK(!share_out_remove(outbox, id));
    close(b);
    close(recv);
    close(h);
    close(outbox);
    close(top);
    char cmd[700];
    snprintf(cmd, sizeof cmd, "rm -rf '%s'", root);
    if (system(cmd)) CHECK(!"cleanup");
}

/* ~/Android for the idmapped bind, opened as the person: made 0700 when missing, never a link, only the person's */
static void t_shared_dir(void) {
    char root[512];
    const char *tmpdir = getenv("TMPDIR");
    snprintf(root, sizeof root, "%s/shared-test-XXXXXX", tmpdir && tmpdir[0] == '/' ? tmpdir : "/tmp");
    if (!mkdtemp(root)) { CHECK(!"mkdtemp"); return; }
    char home[600], other[600];
    snprintf(home, sizeof home, "%s/home", root);
    snprintf(other, sizeof other, "%s/elsewhere", root);
    CHECK(!mkdir(home, 0700) && !mkdir(other, 0700));
    int fd = droid_shared_dir_open(home, getuid());     /* missing: made 0700 */
    struct stat st;
    CHECK(fd >= 0 && !fstat(fd, &st) && S_ISDIR(st.st_mode) && (st.st_mode & 0777) == 0700);
    if (fd >= 0) close(fd);
    CHECK(droid_shared_dir_open(home, getuid() + 1) < 0);   /* not that person's */
    char p[700];
    snprintf(p, sizeof p, "%s/Android", home);
    CHECK(!chmod(p, 0755));
    fd = droid_shared_dir_open(home, getuid());             /* looser modes: set to 0700 on the fd */
    CHECK(fd >= 0 && !stat(p, &st) && (st.st_mode & 07777) == 0700);

    /* the sweep: files written through the mount lose setuid, setgid and execute bits; links are not followed */
    int a = fd;
    CHECK(!mkdirat(a, "sub", 0755) && !mkdirat(a, "From LordOS", 0700));
    static const struct { const char *name; mode_t mode, want; } fx[] = {
        { "suid", 04755, 0644 }, { "sgid", 02755, 0644 }, { "exec", 0755, 0644 }, { "plain", 0644, 0644 },
        { "sub/deep", 06711, 0600 }, { "From LordOS/copy", 04700, 0600 },   /* lord-server's folder: swept too */
    };
    for (size_t i = 0; i < sizeof fx / sizeof *fx; i++) {
        int f = openat(a, fx[i].name, O_WRONLY | O_CREAT, 0600);
        CHECK(f >= 0 && !fchmod(f, fx[i].mode));
        if (f >= 0) close(f);
    }
    char outside[700];
    snprintf(outside, sizeof outside, "%s/tool", other);
    int f = open(outside, O_WRONLY | O_CREAT, 0755);
    if (f >= 0) { CHECK(!fchmod(f, 04755)); close(f); }
    CHECK(!symlinkat(outside, a, "link"));
    CHECK(!symlinkat(other, a, "dirlink"));
    CHECK(droid_shared_sweep(a) == 5);
    for (size_t i = 0; i < sizeof fx / sizeof *fx; i++)
        CHECK(!fstatat(a, fx[i].name, &st, AT_SYMLINK_NOFOLLOW) && (st.st_mode & 07777) == fx[i].want);
    CHECK(!stat(outside, &st) && (st.st_mode & 07777) == 04755);   /* behind a link: untouched */
    CHECK(droid_shared_sweep(a) == 0);                              /* nothing left; a second run reads again */
    CHECK(droid_shared_sweep(-1) < 0);

    /* fails closed past the entry cap: a setuid file the sweep can't reach refuses the bind */
    f = openat(a, "zz-suid", O_WRONLY | O_CREAT, 0600);
    if (f >= 0) { CHECK(!fchmod(f, 04755)); close(f); }
    droid_sweep_max_entries = 3;
    CHECK(droid_shared_sweep(a) < 0);
    CHECK(droid_shared_prepare(home, getuid()) == -2);             /* status: shared=off limit */
    droid_sweep_max_entries = DROID_SWEEP_ENTRIES;
    int pf = droid_shared_prepare(home, getuid());
    CHECK(pf >= 0 && !fstatat(a, "zz-suid", &st, AT_SYMLINK_NOFOLLOW) && (st.st_mode & 07777) == 0644);
    if (pf >= 0) close(pf);

    /* fails closed below the depth limit: that folder is closed to mode 0, not skipped */
    char chain[700] = "deep";
    CHECK(!mkdirat(a, "deep", 0700));
    for (int i = 2; i <= DROID_SWEEP_DEPTH; i++) {
        size_t l = strlen(chain);
        snprintf(chain + l, sizeof chain - l, "/d%d", i);
        CHECK(!mkdirat(a, chain, 0700));
    }
    char bottom[760];
    snprintf(bottom, sizeof bottom, "%s/hidden", chain);
    f = openat(a, bottom, O_WRONLY | O_CREAT, 0600);
    if (f >= 0) { CHECK(!fchmod(f, 04755)); close(f); }
    CHECK(droid_shared_sweep(a) < 0);
    CHECK(!fstatat(a, chain, &st, AT_SYMLINK_NOFOLLOW) && (st.st_mode & 07777) == 0);
    CHECK(droid_shared_prepare(home, getuid()) == -2);
    CHECK(!fchmodat(a, chain, 0700, 0));                            /* reopened for the clean-up */
    if (fd >= 0) close(fd);
    char rm[800];
    snprintf(rm, sizeof rm, "rm -rf '%s'/*", p);
    if (system(rm)) CHECK(!"empty Android");
    CHECK(!rmdir(p) && !symlink(other, p));
    CHECK(droid_shared_dir_open(home, getuid()) < 0);       /* a link: refused, never followed */
    CHECK(droid_shared_prepare(home, getuid()) == -1);      /* status: shared=off refused, not limit */
    CHECK(!unlink(p));
    f = open(p, O_WRONLY | O_CREAT, 0600);
    if (f >= 0) close(f);
    CHECK(droid_shared_dir_open(home, getuid()) < 0);       /* a file */
    CHECK(droid_shared_dir_open("relative", getuid()) < 0);
    CHECK(droid_shared_dir_open(NULL, getuid()) < 0);
    char cmd[700];
    snprintf(cmd, sizeof cmd, "rm -rf '%s'", root);
    if (system(cmd)) CHECK(!"cleanup");
}

/* droid_media_uid: <data>/system/packages.list, each component without links */
static void t_media_uid(void) {
    char root[] = "/tmp/share-test-pl-XXXXXX", p[200], q[200];
    if (!mkdtemp(root)) { CHECK(!"mkdtemp"); return; }
    unsigned long u = 0;
    CHECK(droid_media_uid(root, &u) < 0);                                   /* first boot: no system/ */
    snprintf(p, sizeof p, "%s/system", root);
    CHECK(!mkdir(p, 0700));
    CHECK(droid_media_uid(root, &u) < 0);                                   /* no packages.list yet */
    snprintf(p, sizeof p, "%s/system/packages.list", root);
    FILE *f = fopen(p, "w");
    if (f) { fputs("com.android.providers.media.module 10068 0 /data/user/0/x media:privapp 3007 0 36 1 @system\n", f); fclose(f); }
    CHECK(!droid_media_uid(root, &u) && u == 10068);
    CHECK(droid_media_uid("relative", &u) < 0 && droid_media_uid(NULL, &u) < 0);
    /* a link anywhere is refused: the file, system/, /data itself */
    snprintf(q, sizeof q, "%s/system/real.list", root);
    CHECK(!rename(p, q) && !symlink("real.list", p));
    CHECK(droid_media_uid(root, &u) < 0);
    CHECK(!unlink(p) && !rename(q, p));
    snprintf(p, sizeof p, "%s/system", root);
    snprintf(q, sizeof q, "%s/sys2", root);
    CHECK(!rename(p, q) && !symlink("sys2", p));
    CHECK(droid_media_uid(root, &u) < 0);
    CHECK(!unlink(p) && !rename(q, p));
    snprintf(q, sizeof q, "%s-link", root);
    CHECK(!symlink(root, q));
    CHECK(droid_media_uid(q, &u) < 0);
    CHECK(!droid_media_uid(root, &u));                                      /* back as it was */
    /* a FIFO in its place is refused without blocking */
    snprintf(p, sizeof p, "%s/system/packages.list", root);
    CHECK(!unlink(p) && !mkfifo(p, 0600));
    CHECK(droid_media_uid(root, &u) < 0);
    unlink(q);
    unlink(p);
    snprintf(p, sizeof p, "%s/system", root);
    rmdir(p);
    rmdir(root);
}

int main(void) {
    t_shared_dir();
    t_media_uid();
    t_args();
    t_names();
    t_answers();
    t_index();
    t_move();
    if (fails) { fprintf(stderr, "share-test: %d failure(s)\n", fails); return 1; }
    puts("share-test: ok");
    return 0;
}
