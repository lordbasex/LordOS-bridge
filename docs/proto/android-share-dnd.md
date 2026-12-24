# Files between LordOS and Android apps: drag and drop, and Share (design, for approval)

Status: **approved by the maintainer on 2026-12-07 (S1–S7, all of it), with the copies in `~/Android` (his choice,
the simpler variant of §3).** Not built yet. The hooks are not in the X1–X30 / N2–N12 list (docs/PHASES.md).

## 1. What the person gets

1. **LordOS → Android, drag:** drag one or more files from Files (or the desktop, or a Linux app that is not
   sandboxed) and drop them on an Android app's window (WhatsApp, Telegram, a mail client…). The app opens its own
   "send to…" screen with those files, exactly as if they had been shared from Android's gallery.
2. **LordOS → Android, menu:** Files → right-click → **Share with an Android app** → a list of the installed Android
   apps that accept that kind of file (with their LordOS icons) → the same "send to…" screen.
3. **Android → LordOS:** in any Android app, Share → **LordOS** (a share target our image adds). The file lands in
   `~/Android/Received/` and a LordOS notification offers "Show in Files". Dragging out of an Android window is not
   in this design (Android's drag data never leaves the container as host paths; see §7).

Nothing else of the home folder is ever visible to Android: the dropped or shared files are copies, made by
lord-server.

## 2. How a drop works (LordOS → Android)

```
Files ──drag (text/uri-list)──▶ lord-server ──▶ drop lands on a window whose client came in through
                                                  Android's security-context socket (X9: engine lordos.android)
   lord-server, not the hwcomposer, takes the drop:
   1. the drop gate (dndgate.c): a real release by the person; never an agent/Hands/remote/test hook
   2. each path: canonical, regular file, O_NOFOLLOW, inside the home or the person's mounts,
      not in fsops_protected (vault, settings, keys, .desktop, …); ≤ 20 files, ≤ 2 GB each, ≤ 4 GB a drop
   3. copy (never link, never a path handed on) into the per-person share inbox:
      ~/Android/From LordOS/<drop-id>/<clean name>   (= /sdcard/LordOS/From LordOS/ in Android)
   4. ask Android to share them with THAT window's package:
      lord.android path (X7) → lord-droid → in the container: LordOSShare
5. LordOSShare (our image's system app) exposes that drop's files through its own FileProvider (content://
   org.lordos.share/…, never file:// URIs), builds ACTION_SEND / ACTION_SEND_MULTIPLE with the files' MIME types,
   setPackage(<package>), FLAG_GRANT_READ_URI_PERMISSION, and starts it in that app's task.
6. The inbox folder is deleted when the app has read the files, or after 24 h, or when Android stops.
```

The Wayland drag itself never reaches the Android client: the hwcomposer keeps refusing data offers (hwcomposer
0004), so no host path or file descriptor reaches Android through Wayland.

## 3. Where the copies live, and who in Android can read them

**Decided (2026-12-07): the `~/Android` variant.** The copies go to `~/Android/From LordOS/<drop-id>/`, inside the
shared folder that already exists (`/sdcard/LordOS`), so no new mount (S3 is not needed). Trade-off accepted: any
Android app with storage access can read them until they are removed (after the app read them, 24 h, or Android
stopping). The two options considered:

- **Recommended: a private inbox.** `~/.local/share/lordos/android/inbox/` is bind-mounted **read-only** into the
  container at `/data/lordos/share-in`, readable only by Android's system uid with its own SELinux type, so only
  LordOSShare can open it; the receiving app gets a one-shot read grant on the URIs it was sent, nothing else. Other
  Android apps never see what was sent to WhatsApp.
- Alternative (simpler, less private): copy into `~/Android/Received-from-LordOS/`, which is `/sdcard/LordOS/…`
  in Android: every Android app with storage access could read it.

## 4. New hooks (each needs approval)

| # | Hook | Kind |
|---|---|---|
| S1 | lord-server takes drops on Android windows (identified only by the X9 security-context engine `lordos.android`, never by app_id) and copies the files under the drop gate and the limits of §2 | compositor + file copy |
| S2 | `~/Android/From LordOS/`: created by lord-server, cleaned (no links followed) after the read, 24 h or Android stopping; `lord.fs` may read it, only lord-server writes it | folder rule |
| S3 | ~~private inbox mount~~ not needed with the `~/Android` variant | — |
| S4 | a closed verb on the launch path (X7): `share <package> <drop-id>`; package checked by the package-name grammar and against Android's installed list; drop-id is lord-server's own random id, never a path | JS→program verb |
| S5 | LordOSShare in the image: FileProvider over `/sdcard/LordOS/From LordOS/<drop-id>` only, targeted SEND intents, URI grants only to the named package; a share target "LordOS" that writes received files through lord-droid to `~/Android/Received/` (size and count limits, clean names, no overwrite) | image system app |
| S6 | Files' menu "Share with an Android app": the list comes from Android's own query of SEND handlers for the MIME types (through LordOSShare), checked against the installed list | UI + query |
| S7 | Hands / agents: never drop into an Android window, never use "Share with an Android app" (`'never'` in the Hands rules; a drag by an agent is refused like any other agent drop) | Hands rule |

## 5. Limits and failure

- Per drop: ≤ 20 files, ≤ 2 GB each, ≤ 4 GB total, needs 2× that free; a folder dropped is refused ("drop files,
  not folders"). A file that changes while it is copied is refused.
- File names: Unicode kept, `/`, control characters and leading dots removed, ≤ 200 bytes, duplicates numbered.
- MIME type: from LordOS's own detection (content sniff), not from the name alone; unknown = `application/octet-stream`.
- If Android is not running: the drop is refused with a notification ("Android is off"); no auto-start from a drop.
- A share the person started (Files' "Share with an Android app") keeps Android awake while its sheet is open and while
  the pick is sent (30 s after it, for the app's share screen to map its window), and thaws a paused Android for it;
  it never starts a stopped one (LordOS QA Round 15, SH-3: a pick made after the idle pause only said "paused").
- If the app does not accept SEND for those types: notification "<App> can't receive these files", inbox removed.

## 6. Tests

- C: the drop gate for Android windows (agent drops, Flatpak sources, protected paths, links, folders, limits),
  the name cleaner (fuzzed), the inbox clean-up; `remote-fuzz`-style fuzz for the verb's arguments.
- Image: LordOSShare unit tests (grants only to the target package, only inbox paths, no traversal).
- e2e on the test VM: drag a picture from Files onto F-Droid's… (an app with a SEND handler, e.g. a test app in the
  TEST image) → its share screen opens with the picture; Share → LordOS from Android → `~/Android/Received/`.

## 7. Not in this design

- Dragging *out* of an Android window onto LordOS (would need the hwcomposer to export Android's ClipData as files;
  the Share → LordOS target covers the need).
- Folders, and live links to files (always copies).
- Sharing with Android apps by agents or Alma.

## 8. Estimate

About 3–4 h with agents in parallel (lord-server drop + copy + verb; lord-droid mount; LordOSShare in the image; Files
menu + strings in every language; tests and the e2e on the test VM).

## 9. Wire contract (frozen 2026-12-07, for the build)

Both sides check everything again; neither trusts the other's checks.

**Drop folder.** `~/Android/From LordOS/<drop-id>/` on the host = `/sdcard/LordOS/From LordOS/<drop-id>/` in Android.
`<drop-id>` is exactly 32 lowercase hex characters (128 random bits from lord-server's `getrandom`), never a path.
Only lord-server writes it: the copies (cleaned names, §5), then, last, the manifest `.lordos-share`, written as
`.lordos-share.tmp` and renamed:

```
lordos-share 1
<mime>\t<name>
…                          (1 to 20 lines; <mime> is LordOS's content sniff, `type/subtype`; <name> a file of this folder)
```

Android apps with storage access can write that folder too, so LordOSShare treats it as untrusted: names must match
a regular file directly in the folder (no `/`, no `..`, no leading dot, no link), the MIME must match
`[a-z0-9][a-z0-9!#$&^_.+-]{0,126}/[a-z0-9][a-z0-9!#$&^_.+-]{0,126}`, at most 20 entries, and a missing or bad
manifest refuses the share.

**The verb (S4), on the launch path.** lord-server runs, as the person, with a fixed argv, no shell, stdin `/dev/null`,
a minimal environment and a 30 s limit:

    /usr/lib/lordos/bin/lord-droid-wm share <package> <drop-id>

(the program must be a regular file owned by root and not writable by group or others). `lord-droid-wm` checks both
arguments again and runs `<prog> app share <package> <drop-id>`, as its `launch` runs `<prog> app launch <package>`;
`lord-droid app <uid> share <package> <drop-id>` starts LordOSShare's non-exported activity inside the container with
the two values as extras. Exit codes: `0` the app's share screen was started; `2` arguments refused; `3` Android is not
running; `4` the app has no SEND handler for those types (or isn't installed); anything else: failed.

**The S6 query.** For Files' "Share with an Android app":

    /usr/lib/lordos/bin/lord-droid-wm share-targets <mime> [<mime> …]       (1 to 8 types, the grammar above)

prints `lordos-share-targets 1` and then one package name per line (at most 64), the apps whose SEND (one type) or
SEND_MULTIPLE (several) handlers accept every given type, as Android's PackageManager answers through LordOSShare.
Exit `3` when Android is not running. lord-server keeps only lines that pass the package-name grammar and have a
`waydroid.<package>.desktop` entry (Android's installed list as LordOS knows it).

**Clean-up (S2).** lord-server removes a drop folder (dirfd-relative, no link followed, same filesystem only) when its
files are gone (LordOSShare removes each copy once the receiving app has read it to the end and closed it), after 24 h,
and when Android stops (its last `lordos.android` Wayland client is gone), and at its own start.

**Received (S5).** LordOSShare's share target "LordOS" (SEND / SEND_MULTIPLE, any type) copies what it is given into its
own private outbox; `lord-droid`'s supervisor moves each file to `~/Android/Received/` as the person (dirfd-relative,
`O_NOFOLLOW`, `O_EXCL`: never overwriting, `name (2).ext` on a clash), with §5's limits and name cleaning.

## 10. Built (bridge side, branch feat/android-share)

- `lord-droid app <uid> share <package> <drop-id>` and `app <uid> share-targets <mime>…` (android/launcher/main.c),
  reaching LordOSShare's non-exported receiver as Android's root through `cmd activity broadcast`: fixed argv, no
  shell; the answer is trusted only with its magic (android/launcher/share.c).
- `lord-droid-wm share` / `share-targets` (android/wm/main.c); the TEST shim's `app share` / `app share-targets`.
- The supervisor's move of LordOSShareTarget's outbox into `~/Android/Received/` (android/launcher/received.c).
- The image: LordOSShare (own uid: Android refuses URI grants from the system uid) and LordOSShareTarget (a separate
  package without permissions, so it reads only what the sender grants), apps/LordOSShare.
- Tests: tests/share_test.c, tests/share_cli_test.sh, tests/share_fuzz.c (`make fuzz`), and the JUnit tests of
  apps/LordOSShare (image/lordos-android/tests/share-unit.sh).
- The `~/Android` → `/sdcard/LordOS` bind (docs/ANDROID.md §7, X6; option (b) decided 2026-12-08): the person's own
  `~/Android`, opened as the person (one component from the home, `O_PATH | O_NOFOLLOW`, owner and mode checked),
  cloned alone, private, idmapped so that only the person's uid and gid show as Android's `media_rw` (1023), `nosuid`,
  `nodev`, `noexec`, on Android's lower path `/data/media/0/LordOS` (android/launcher/container.c `shared_tree`).
  `~/Android` is kept at mode 0700 (set on the fd when looser); a primary group shared with other accounts is not
  mapped (uid only); setuid, setgid and execute bits are swept off regular files under the whole `~/Android` ("From
  LordOS" included) as the person (fd-based, no links, one filesystem) before the bind, after Android stops and in
  every received batch. The sweep fails closed: past its entry cap, or a folder below 16 levels (set to mode 0), the
  bind is refused at start (logged), and a failed sweep of Received while Android runs stops Android.
  Not verified on a VM yet: MediaProvider's FUSE daemon reads the lower filesystem as its own app uid with the
  `media_rw` group (ProcessList, pass-through mount mode), so files the person keeps owner-only (0600/0700) may be
  refused, and its writes (its uid is not mapped) may fail with EOVERFLOW. prototype/android/share-e2e.sh checks both.
- `lord-droid status` prints `shared=on`, or `shared=off limit` (the sweep hit its cap, depth or an error),
  `shared=off refused` (no ~/Android of the person's own, or a link), `shared=off mapfail` (the idmapped bind
  failed), `shared=off firstboot` (Android's first boot: no packages.list yet, the next start shares it; by design,
  not a failure) or `shared=off lost` (the bind was up and Android's restart of its system services unmounted it: vold's
  reset unmounts its recursive copy of /data/media and the unmount propagates to ours; the supervisor looks every 3 s
  and at once when the services are back; the next start shares it again), after the `launcher=` line; the state
  file carries the same `shared=` line.

### 10.1 First run on the test VM (TEST image with LordOSShare hot-swapped, ShareProbe test app)

- Pass: Android boots with the bind (`shared=on`; Android's root sees /data/media/0/LordOS as 1023:1023 0700);
  share-targets lists a SEND handler; Share → LordOS lands in ~/Android/Received as the person's, 0600, same
  SHA-256 (also after a second start on the same /data).
- Fail, for a reason the uid map does not touch: apps never see the bind. vold bind-mounts /data/media into
  /mnt/pass_through/0/emulated with a plain MS_BIND (system/vold Utils.cpp `BindMount`, not recursive), and the FUSE
  daemon serves /storage/emulated from that copy, which has no submounts. An app's read of /sdcard/LordOS/<file>
  gives ENOENT, its write lands in the empty folder under the bind (hidden), and LordOSShare refuses every drop
  (`lstat failed: ENOENT`). The bind at /data/media/0/LordOS must therefore reach the pass-through copy too (a
  recursive bind in vold, an image patch, or a second attach after vold's) before the ids question can be tested.
