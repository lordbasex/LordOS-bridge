/* share.h — files between LordOS and Android apps (docs/proto/android-share-dnd.md; §9 is the wire contract).
 *
 * Pure logic, unit-tested in tests/share_test.c and fuzzed in tests/share_fuzz.c:
 *   - the arguments of `lord-droid app <uid> share <package> <drop-id>` and `... share-targets <mime>...`,
 *   - what LordOSShare answers through `cmd activity broadcast` (its result code and data),
 *   - the outbox LordOSShareTarget fills for "Share → LordOS" and the file names those files get in
 *     ~/Android/Received/ (cleaned and numbered, never overwriting).
 * The I/O that moves received files into the person's home is in received.c. */
#ifndef LORD_DROID_SHARE_H
#define LORD_DROID_SHARE_H
#include <stddef.h>
#include <stdint.h>
#include <sys/types.h>

#define SHARE_PKG_MAX        200          /* like lord-droid-wm: desktop ids are waydroid.<package>.desktop */
#define SHARE_DROP_ID_LEN    32           /* 128 random bits from lord-server, lowercase hex */
#define SHARE_MIME_MAX       255          /* 127 + '/' + 127 */
#define SHARE_TYPES_MAX      8            /* share-targets takes 1 to 8 types (§9) */
#define SHARE_TARGETS_MAX    64           /* share-targets prints at most 64 packages (§9) */
#define SHARE_FILES_MAX      20           /* §5: per drop / per received batch */
#define SHARE_FILE_MAX       (2ull << 30) /* 2 GiB a file */
#define SHARE_TOTAL_MAX      (4ull << 30) /* 4 GiB a batch */
#define SHARE_NAME_MAX       200          /* bytes of a cleaned file name */
#define SHARE_RAW_NAME_MAX   1024         /* bytes of a display name in the outbox's index (cleaned later) */
#define SHARE_NUMBER_MAX     9999         /* "name (2).ext" .. "name (9999).ext"; past that the file is refused */

/* Exit codes of `share` (§9) */
#define SHARE_EXIT_OK        0
#define SHARE_EXIT_FAILED    1
#define SHARE_EXIT_ARGS      2
#define SHARE_EXIT_OFF       3
#define SHARE_EXIT_NOHANDLER 4

/* LordOSShare's broadcast interface (non-exported receiver; only root and the system uid reach it) */
#define SHARE_COMPONENT      "org.lordos.share/.ShareReceiver"
#define SHARE_ACTION         "org.lordos.share.action.SHARE"
#define SHARE_ACTION_TARGETS "org.lordos.share.action.TARGETS"
#define SHARE_RESULT_MAGIC   "lordos-share 1"
#define SHARE_TARGETS_MAGIC  "lordos-share-targets 1"
/* LordOSShareTarget's outbox: Android's /data/data/<pkg>/files/outbox, read on the host under the person's Android
 * /data; complete batches are folders named by 32 lowercase hex, each with files "0".."19" and the index */
#define SHARE_OUT_PKG        "org.lordos.share.target"
#define SHARE_OUT_INDEX      "index"
#define SHARE_OUT_MAGIC      "lordos-share-out 1"

/* An Android package name: two or more dot-separated segments [A-Za-z][A-Za-z0-9_]*, 3..max bytes. */
int share_pkg_ok(const char *p, size_t max);
/* exactly SHARE_DROP_ID_LEN characters [0-9a-f] */
int share_drop_id_ok(const char *s);
/* type/subtype, each [a-z0-9][a-z0-9!#$&^_.+-]{0,126} (§9) */
int share_mime_ok(const char *s);

/* A file name for ~/Android/Received/ from untrusted bytes: Unicode kept; '/', control characters (C0, DEL, C1),
 * bidirectional and invisible format characters, NUL and invalid UTF-8 removed; then leading dots and spaces
 * removed; at most SHARE_NAME_MAX bytes, cut at a character boundary and keeping a short extension; "file" when
 * nothing is left. out needs SHARE_NAME_MAX + 1 bytes. Returns the length. */
size_t share_name_clean(const char *in, size_t n, char out[SHARE_NAME_MAX + 1]);
/* "stem (k).ext" from a cleaned name, still at most SHARE_NAME_MAX bytes (the stem is shortened at a character
 * boundary). k in 2..SHARE_NUMBER_MAX. 0, or -1 for a bad k. */
int share_name_numbered(const char *clean, unsigned k, char out[SHARE_NAME_MAX + 1]);

/* `cmd activity broadcast` output: the last "Broadcast completed: result=<n>[, data="<data>"]" line. Copies data (empty
 * if none) into data (dn bytes, NUL-terminated). 0, or -1 when there is no such line, the number is bad or the data
 * does not fit. */
int share_am_result(const char *out, size_t len, int *code, char *data, size_t dn);
/* The exit code of `share` from LordOSShare's answer: its code is trusted only with the magic as data, and only
 * 0, 2 and 4 pass through; anything else is SHARE_EXIT_FAILED. */
int share_exit_code(int found, int code, const char *data);
/* share-targets: LordOSShare's data ("lordos-share-targets 1" then one package a line) into out: the same header, then
 * each line that passes share_pkg_ok, without duplicates, at most SHARE_TARGETS_MAX. Count, or -1 for a bad header or
 * when out is too small. */
int share_targets_filter(const char *data, char *out, size_t on);

/* The outbox index ("lordos-share-out 1" then "<i>\t<display name>" lines, i in 0..SHARE_FILES_MAX-1, each once,
 * no leading zeros). Edits text in place; name[i] points at entry i's raw name or is NULL. Count, or -1. */
int share_outbox_index(char *text, size_t len, const char *name[SHARE_FILES_MAX]);

/* received.c: the outbox → ~/Android/Received (I/O; tests/share_test.c runs it on temporary folders) */
typedef struct {
    int count;
    int fd[SHARE_FILES_MAX];                          /* opened by root, read by the person's child */
    char name[SHARE_FILES_MAX][SHARE_NAME_MAX + 1];   /* cleaned */
} ShareBatch;
/* opens a complete batch of the outbox (dirfd): its index and every listed regular file within the limits. The count
 * (fds in b), or -1 for a bad batch. Close with share_batch_close. */
int share_out_open(int outbox, const char *batch, ShareBatch *b);
void share_batch_close(ShareBatch *b);
/* writes b's files into dir (the person's Received folder): hidden temporary name, then the cleaned name, numbered on
 * a clash, never replacing a file; limits re-checked while copying. saved (may be NULL) gets the final names. Count. */
int share_received_write(ShareBatch *b, int dir, char saved[SHARE_FILES_MAX][SHARE_NAME_MAX + 1]);
/* removes a batch folder of the outbox (its entries, then itself; dirfd-relative, nothing followed) */
int share_out_remove(int outbox, const char *batch);
/* ~/Android/Received for uid, made 0700 where missing; refuses links and folders uid does not own. fd or -1. */
int share_received_dir(const char *home, uid_t uid);

#endif
