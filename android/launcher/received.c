/* received.c — "Share → LordOS" from Android (docs/proto/android-share-dnd.md §9 "Received", hook S5).
 *
 * LordOSShareTarget (our image's share target "LordOS") copies what an Android app shares into its private outbox,
 * /data/data/org.lordos.share.target/files/outbox/<batch>/ in Android, one batch a share: files named "0".."19" and,
 * written last, the index (share_outbox_index). A batch folder gets its 32-hex name only once it is complete (it is
 * filled as ".tmp-<id>" and renamed). lord-droid's supervisor runs droid_received_run in a worker process every few
 * seconds while Android runs:
 *
 *   root, in the worker: walks the person's Android /data to the outbox one component at a time (O_NOFOLLOW at every
 *     step: everything there belongs to the container), opens each listed file (O_NOFOLLOW, O_NONBLOCK, regular files
 *     only, size checked with fstat and again while copying);
 *   the person, in a child of the worker (groups, gid and uid dropped, no_new_privs): opens ~/Android/Received
 *     (created 0700 if missing; never through a link), writes each file under a hidden temporary name (O_EXCL,
 *     O_NOFOLLOW, 0600), then gives it its cleaned name with renameat2(RENAME_NOREPLACE) — never overwriting:
 *     "name (2).ext" … on a clash;
 *   root again: removes the batch (dirfd-relative, nothing followed).
 *
 * Limits (§5): 20 files a batch, 2 GiB a file, 4 GiB a batch; a file over a limit is skipped. */
#include "droid.h"
#include "share.h"
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <grp.h>
#include <pwd.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/prctl.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

#define INDEX_MAX (SHARE_FILES_MAX * (SHARE_RAW_NAME_MAX + 8) + 64)
#define BATCHES_PER_RUN 8


void share_batch_close(ShareBatch *b) {
    for (int i = 0; i < SHARE_FILES_MAX; i++)
        if (b->fd[i] >= 0) { close(b->fd[i]); b->fd[i] = -1; }
    b->count = 0;
}

int share_out_open(int outbox, const char *batch, ShareBatch *b) {
    memset(b, 0, sizeof *b);
    for (int i = 0; i < SHARE_FILES_MAX; i++) b->fd[i] = -1;
    if (!share_drop_id_ok(batch)) return -1;
    int dir = openat(outbox, batch, O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
    if (dir < 0) return -1;
    int fd = openat(dir, SHARE_OUT_INDEX, O_RDONLY | O_NOFOLLOW | O_NONBLOCK | O_CLOEXEC);
    struct stat st;
    char *text = NULL;
    size_t n = 0;
    if (fd >= 0 && !fstat(fd, &st) && S_ISREG(st.st_mode) && st.st_size > 0 && st.st_size <= INDEX_MAX) {
        text = malloc((size_t)st.st_size + 1);
        while (text && n < (size_t)st.st_size) {
            ssize_t r = read(fd, text + n, (size_t)st.st_size - n);
            if (r <= 0) break;
            n += (size_t)r;
        }
    }
    if (fd >= 0) close(fd);
    const char *raw[SHARE_FILES_MAX];
    int count = text && n == (size_t)st.st_size ? share_outbox_index(text, n, raw) : -1;
    if (count < 0) { free(text); close(dir); return -1; }
    unsigned long long total = 0;
    for (int i = 0; i < SHARE_FILES_MAX; i++) {
        if (!raw[i]) continue;
        char fname[16];
        snprintf(fname, sizeof fname, "%d", i);
        int f = openat(dir, fname, O_RDONLY | O_NOFOLLOW | O_NONBLOCK | O_CLOEXEC);
        if (f < 0) continue;
        if (fstat(f, &st) || !S_ISREG(st.st_mode) || (unsigned long long)st.st_size > SHARE_FILE_MAX ||
            total + (unsigned long long)st.st_size > SHARE_TOTAL_MAX) {
            close(f);
            continue;
        }
        fcntl(f, F_SETFL, 0);                           /* blocking reads from here on (a regular file) */
        total += (unsigned long long)st.st_size;
        b->fd[b->count] = f;
        share_name_clean(raw[i], strlen(raw[i]), b->name[b->count]);
        b->count++;
    }
    free(text);
    close(dir);
    return b->count;
}

/* copies src into a new hidden file of dir, at most limit bytes; the temporary name in tmp. 0, or -1 (nothing left) */
static int copy_new(int dir, int src, unsigned long long limit, char tmp[64], unsigned long long *copied) {
    static char buf[1 << 20];
    for (int t = 0; t < 100; t++) {
        snprintf(tmp, 64, ".lordos-received-%d-%d.part", (int)getpid(), t);
        int out = openat(dir, tmp, O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW | O_CLOEXEC, 0600);
        if (out < 0) {
            if (errno == EEXIST) continue;
            return -1;
        }
        unsigned long long n = 0;
        int ok = 1;
        for (;;) {
            ssize_t r = read(src, buf, sizeof buf);
            if (r < 0 && errno == EINTR) continue;
            if (r < 0) { ok = 0; break; }
            if (r == 0) break;
            n += (unsigned long long)r;
            if (n > limit) { ok = 0; break; }          /* grew past the limit while it was copied */
            for (ssize_t w = 0; w < r;) {
                ssize_t k = write(out, buf + w, (size_t)(r - w));
                if (k < 0 && errno == EINTR) continue;
                if (k <= 0) { ok = 0; break; }
                w += k;
            }
            if (!ok) break;
        }
        if (close(out)) ok = 0;
        if (!ok) { unlinkat(dir, tmp, 0); return -1; }
        *copied = n;
        return 0;
    }
    return -1;
}

/* tmp → name, never replacing anything: renameat2(RENAME_NOREPLACE), or link + unlink where the filesystem has no
 * RENAME_NOREPLACE. 0, -1 with errno EEXIST on a clash, -1 otherwise. */
static int place(int dir, const char *tmp, const char *name) {
    if (!renameat2(dir, tmp, dir, name, RENAME_NOREPLACE)) return 0;
    if (errno != EINVAL && errno != ENOSYS) return -1;
    if (linkat(dir, tmp, dir, name, 0)) return -1;
    unlinkat(dir, tmp, 0);
    return 0;
}

int share_received_write(ShareBatch *b, int dir, char saved[SHARE_FILES_MAX][SHARE_NAME_MAX + 1]) {
    int done = 0;
    unsigned long long budget = SHARE_TOTAL_MAX;
    for (int i = 0; i < b->count; i++) {
        char tmp[64];
        unsigned long long n = 0;
        unsigned long long limit = budget < SHARE_FILE_MAX ? budget : SHARE_FILE_MAX;
        if (copy_new(dir, b->fd[i], limit, tmp, &n)) continue;
        budget -= n;
        char name[SHARE_NAME_MAX + 1];
        snprintf(name, sizeof name, "%s", b->name[i]);
        int ok = !place(dir, tmp, name);
        for (unsigned k = 2; !ok && errno == EEXIST && k <= SHARE_NUMBER_MAX; k++)
            if (!share_name_numbered(b->name[i], k, name)) ok = !place(dir, tmp, name);
        if (!ok) { unlinkat(dir, tmp, 0); continue; }
        if (saved) snprintf(saved[done], SHARE_NAME_MAX + 1, "%s", name);
        done++;
    }
    return done;
}

int share_out_remove(int outbox, const char *batch) {
    if (!share_drop_id_ok(batch)) return -1;
    int dir = openat(outbox, batch, O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
    if (dir < 0) return -1;
    DIR *d = fdopendir(dir);
    if (!d) { close(dir); return -1; }
    struct dirent *e;
    while ((e = readdir(d)))
        if (strcmp(e->d_name, ".") && strcmp(e->d_name, ".."))
            if (unlinkat(dirfd(d), e->d_name, 0) && errno == EISDIR) unlinkat(dirfd(d), e->d_name, AT_REMOVEDIR);
    closedir(d);
    return unlinkat(outbox, batch, AT_REMOVEDIR);
}

/* the person's ~/Android/Received, as the person; created 0700 where missing; -1 if any step is a link or someone
 * else's */
int share_received_dir(const char *home, uid_t uid) {
    int h = open(home, O_RDONLY | O_DIRECTORY | O_CLOEXEC);
    if (h < 0) return -1;
    int fd = -1;
    static const char *const steps[] = { "Android", "Received" };
    for (int i = 0; i < 2; i++) {
        if (mkdirat(h, steps[i], 0700) && errno != EEXIST) { close(h); return -1; }
        fd = openat(h, steps[i], O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
        close(h);
        struct stat st;
        if (fd < 0 || fstat(fd, &st) || st.st_uid != uid) { if (fd >= 0) close(fd); return -1; }
        h = fd;
    }
    return fd;
}

int droid_shared_dir_open(const char *home, uid_t person) {
    int h = home && home[0] == '/' ? open(home, O_RDONLY | O_DIRECTORY | O_CLOEXEC) : -1;
    if (h < 0) return -1;
    if (mkdirat(h, DROID_SHARED_NAME, 0700) && errno != EEXIST) { close(h); return -1; }
    int fd = openat(h, DROID_SHARED_NAME, O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
    close(h);
    struct stat st;
    if (fd >= 0 && (fstat(fd, &st) || !S_ISDIR(st.st_mode) || st.st_uid != person ||
                    ((st.st_mode & 07777) != 0700 && fchmod(fd, 0700)) || fstat(fd, &st) ||
                    !droid_shared_dir_ok(st.st_mode, st.st_uid, person))) {
        close(fd);
        fd = -1;
    }
    return fd;
}

long droid_sweep_max_entries = DROID_SWEEP_ENTRIES;

/* chmod through an O_PATH fd's /proc link: the inode just checked, never a link swapped in by name */
static int fd_chmod(int fd, mode_t mode) {
    char p[64];
    snprintf(p, sizeof p, "/proc/self/fd/%d", fd);
    return chmod(p, mode);
}

/* one folder of the sweep; *left counts down the entries. Changed files, or -1 once a limit was reached (the rest of
 * the folder is still swept, a folder below the depth limit is closed to mode 0) */
static int sweep_dir(int dir, dev_t dev, int depth, long *left) {
    int changed = 0, limit = 0;
    int dup_fd = dup(dir);
    DIR *d = dup_fd >= 0 ? fdopendir(dup_fd) : NULL;
    if (!d) { if (dup_fd >= 0) close(dup_fd); return -1; }
    rewinddir(d);                                       /* a dup shares the offset: always from the start */
    struct dirent *e;
    while ((e = readdir(d))) {
        if (!strcmp(e->d_name, ".") || !strcmp(e->d_name, "..")) continue;
        if (--*left < 0) { limit = 1; break; }          /* too many entries: what is past the cap was not seen */
        int fd = openat(dir, e->d_name, O_PATH | O_NOFOLLOW | O_CLOEXEC);
        struct stat st;
        if (fd < 0) { limit = 1; continue; }
        if (fstat(fd, &st)) { close(fd); limit = 1; continue; }
        if (st.st_dev != dev) { close(fd); continue; }  /* another filesystem: never part of the bind */
        if (S_ISREG(st.st_mode) && (st.st_mode & (S_ISUID | S_ISGID | 0111))) {
            if (fd_chmod(fd, st.st_mode & 07777 & ~(mode_t)(S_ISUID | S_ISGID | 0111))) limit = 1;
            else changed++;
        } else if (S_ISDIR(st.st_mode)) {
            if (depth >= DROID_SWEEP_DEPTH) {
                fd_chmod(fd, 0);                        /* too deep to look into: closed, not skipped */
                limit = 1;
            } else {
                int sub = openat(dir, e->d_name, O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
                struct stat s2;
                int r = -1;
                if (sub >= 0 && !fstat(sub, &s2) && s2.st_dev == st.st_dev && s2.st_ino == st.st_ino)
                    r = sweep_dir(sub, dev, depth + 1, left);
                if (sub >= 0) close(sub);
                if (r < 0) limit = 1;
                else changed += r;
            }
        }
        close(fd);
    }
    closedir(d);
    return limit ? -1 : changed;
}

int droid_shared_sweep(int dir) {
    struct stat st;
    if (dir < 0 || fstat(dir, &st) || !S_ISDIR(st.st_mode)) return -1;
    long left = droid_sweep_max_entries;
    return sweep_dir(dir, st.st_dev, 1, &left);
}

int droid_shared_prepare(const char *home, uid_t person) {
    int fd = droid_shared_dir_open(home, person);
    if (fd >= 0 && droid_shared_sweep(fd) < 0) {
        fprintf(stderr, "lord-droid: ~/Android: the sweep of setuid, setgid and execute bits hit a limit (more than "
                        "%ld entries or %d levels); not shared with Android\n", droid_sweep_max_entries, DROID_SWEEP_DEPTH);
        close(fd);
        fd = -2;
    }
    return fd;
}

static int drop_to(uid_t uid, gid_t gid) {
    if (setgroups(1, &gid) || setresgid(gid, gid, gid) || setresuid(uid, uid, uid)) return -1;
    if (prctl(PR_SET_NO_NEW_PRIVS, 1, 0, 0, 0)) return -1;
    uid_t r, e, s;
    return getresuid(&r, &e, &s) || r != uid || e != uid || s != uid ? -1 : 0;
}

/* the outbox on the host: <data>/data/org.lordos.share.target/files/outbox, one component at a time, no links */
static int open_outbox(const DroidCfg *c) {
    int fd = open(c->data, O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
    static const char *const steps[] = { "data", SHARE_OUT_PKG, "files", "outbox" };
    for (size_t i = 0; fd >= 0 && i < sizeof steps / sizeof *steps; i++) {
        int n = openat(fd, steps[i], O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
        close(fd);
        fd = n;
    }
    return fd;
}

int droid_received_run(const DroidCfg *c) {
    struct passwd *pw = getpwuid(c->uid);
    if (!pw || pw->pw_dir[0] != '/') return -1;
    char home[512];
    if (snprintf(home, sizeof home, "%s", pw->pw_dir) >= (int)sizeof home) return -1;
    int outbox = open_outbox(c);
    if (outbox < 0) return 0;                          /* nothing shared yet (or no LordOSShareTarget) */
    DIR *d = fdopendir(outbox);
    if (!d) { close(outbox); return -1; }
    char batches[BATCHES_PER_RUN][SHARE_DROP_ID_LEN + 1];
    int nb = 0;
    struct dirent *e;
    while (nb < BATCHES_PER_RUN && (e = readdir(d)))
        if (share_drop_id_ok(e->d_name)) memcpy(batches[nb++], e->d_name, SHARE_DROP_ID_LEN + 1);
    int moved = 0, swept_bad = 0;
    for (int i = 0; i < nb; i++) {
        ShareBatch b;
        int kept = 0;
        if (share_out_open(dirfd(d), batches[i], &b) > 0) {
            pid_t p = fork();
            if (p == 0) {
                if (drop_to(c->uid, c->gid)) _exit(1);
                int dir = share_received_dir(home, c->uid);
                if (dir < 0) _exit(1);
                int n = share_received_write(&b, dir, NULL);
                /* the journal gets counts only, never the names of the person's files */
                fprintf(stderr, "lord-droid: received %d of %d file(s) from Android into ~/Android/Received\n", n, b.count);
                if (droid_shared_sweep(dir) < 0) {       /* the batch's files are 0600; the folder is swept anyway */
                    fprintf(stderr, "lord-droid: ~/Android/Received: the sweep hit a limit\n");
                    _exit(3);
                }
                _exit(n == b.count ? 0 : 2);
            }
            int st = 0;
            if (p > 0) waitpid(p, &st, 0);
            if (p > 0 && WIFEXITED(st) && WEXITSTATUS(st) == 3) swept_bad = 1;
            if (p < 0 || !WIFEXITED(st) || WEXITSTATUS(st) == 1) {
                /* nothing was written (no ~/Android/Received, a link there, ...): the batch stays for a later try */
                fprintf(stderr, "lord-droid: received: could not open ~/Android/Received; kept for later\n");
                kept = 1;
            } else {
                moved++;
            }
        }
        share_batch_close(&b);
        if (kept) { moved = -2; break; }
        share_out_remove(dirfd(d), batches[i]);        /* written, partly written or bad: one attempt, never a loop */
    }
    closedir(d);
    return swept_bad ? -3 : moved;
}

int droid_media_uid(const char *data, unsigned long *uid) {
    int d = data && data[0] == '/' ? open(data, O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC) : -1;
    int s = d >= 0 ? openat(d, "system", O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC) : -1;
    int f = s >= 0 ? openat(s, "packages.list", O_RDONLY | O_NOFOLLOW | O_NONBLOCK | O_CLOEXEC) : -1;
    if (d >= 0) close(d);
    if (s >= 0) close(s);
    struct stat st;
    if (f < 0 || fstat(f, &st) || !S_ISREG(st.st_mode) || st.st_size <= 0 || (unsigned long long)st.st_size > DROID_PKGLIST_MAX) {
        if (f >= 0) close(f);
        return -1;
    }
    size_t n = (size_t)st.st_size, got = 0;
    char *buf = malloc(n);
    while (buf && got < n) {
        ssize_t r = read(f, buf + got, n - got);
        if (r < 0 && errno == EINTR) continue;
        if (r <= 0) break;
        got += (size_t)r;
    }
    close(f);
    int rc = buf && got == n ? droid_pkglist_uid(buf, n, DROID_MEDIA_PKG, uid) : -1;
    free(buf);
    return rc;
}
