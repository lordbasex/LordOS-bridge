# The Store's "Android apps": how an app gets into Android (design for review)

Status: **approved 2026-12-08 with hardenings (i) and (ii)** (option A; §5's answers below). It answers the one step
of the Store's Android section that the approved hooks did not cover: handing a verified APK to the person's Android
and taking it out again. Everything before that step (catalog, signature, download, hash) is already approved and is
listed in §1 so the whole path can be read in one place. The decision is recorded in docs/PHASES.md (X31, X10+, X6+)
and docs/ANDROID.md §4.2; the bridge side (`lord-droid app install|remove`, `--apk`) is built on `feat/store-install`.
Background: docs/proto/store-lordos-needs.md (2026-12-06
proposal), docs/PHASES.md A1 hooks, LordOS `AGENTS.md` "Android (stage A1)".

## 1. Each step of the section and the hook it needs

| Step | What runs | Hook | Approved | Recorded in LordOS AGENTS.md | Built in LordOS |
|---|---|---|---|---|---|
| Fetch `entry.jar`, `index-v2.json`, icons, screenshots | lord-fetch `FQ_FDROID` on a new connector `lordos-net-android` (firewall row "Android store"), configured repository host only, caps 1 MiB / 512 MiB / 8 MiB | X11 (store row) | yes, 2026-12-07 | no (AGENTS.md's "X11" entry is the image fetch `android-image-get`, a different thing) | no |
| Check the signature and read the index | `lord-fdroid`, the sandboxed reader (`sandbox_apply_helper()`, libc only, `pkg/crypto.c` RSA), fds in, lines out; `fdline_parse` again in lord-server; anti-rollback floor per repository and key | X10 | yes | no | no |
| Keep the verified cache and the pinned keys | `~/.local/share/lordos/android/store/` | X12 | yes | yes (the whole `~/.local/share/lordos/android` is in `fsops_protected`) | yes (the deny entry) |
| Browse, search, categories, app page, assets | `lord.android.store.*` (catalog, description, screenshots, stores, repos, refresh, asset, take) in `js_android.c`, theme/Store realm only | X7 (store row) | yes | no | no |
| Download the APK | lord-fetch `FQ_FDROID` `what=file`, cap 2 GiB, the size and SHA-256 taken from the checked catalog by lord-server, never from JS | X11 | yes | no | no |
| **Hand the APK to Android; remove an app** | **see §2** | X8 (`lord-droidd` install-from-fd) or X16 (stock `waydroid app install`, MVP only) | X8 yes but deferred with X4 ("no consumer yet"); X16 yes but our image has no Waydroid; **2026-12-08: option A (§3) approved with hardenings (i) and (ii)** | no | bridge side built (`lord-droid app install\|remove`, `--apk`); LordOS side in progress |
| Installed list, versions for Updates | `LordOSIconExport`'s `apps.list` carries a `versionCode:` line per app (`droidwm.h`), but `lord-droid-wm` skips it and LordOS has no read path for it (N4 is recorded for icons only) | none fits: a read-only `lord.android.store.installed()` over the exported list would be part of X7's "remove"/list, to confirm | partly (X7 names list/remove) | no | no |
| Open an installed app | the launcher entry `waydroid.<package>.desktop`, `lord.apps.launch` | X7 launch | yes | yes | wired, not working end to end on main: `lord-droid-wm` still execs `/usr/bin/waydroid` (packaging README, 8076713, "known gap"); launch/lifecycle fixes are in progress on `fix/android-amd64-droidwm` |

## 2. Why install was blocked (before the decision of 2026-12-08)

Since 2026-12-08 the verbs exist: `lord-droid app <uid> install|remove` (§3.3) and the `--apk` reader; the paragraphs
below describe the state that led to the decision.

`lord-droid` runs as root and refuses otherwise (`main.c`: "needs root (LordOS: admin.c android-start/stop)"); it is
not setuid and must not become so. The person's lord-server can reach it only through `admin.c`. The admin actions
recorded today are `android-binder`, `android-image-install`, `android-image-get`, `android-start`, `android-stop`,
`android-freeze`, `android-remove`, `android-mic` (`droid_act_*` in `server/src/droid/droid_admin.c`; the branch in progress adds none). None installs or removes an app. `lord-droid` has
no install verb either: its `app` verbs are `launch`, `share` and `share-targets`, and the Store prototype's
`lord-droid` backend (`store/src/droid.c` `ld_install`) answers "unavailable".

So the step needs one of:

- **(A) a closed install/remove verb on lord-droid, reached through two new admin.c actions**, or
- **(B) X4 + X8: `lord-droidd`**, the sandboxed agent talking binder through fds admin.c hands it, installing through
  PackageManager's session API. Approved, but a large piece (binder client, parcel parser and fuzz, PackageInstaller
  sessions), deferred in AGENTS.md.

X16 cannot be used: it is the stock Waydroid program, which LordOS does not install.

### 2.1 The same gap for launch and share

`lord-droid-wm launch|share` exec `LORD_DROID_PROG` (default `/usr/bin/waydroid`), and `lord-droid` refuses to run
without root. AGENTS.md records share and `share-targets` working on VM 148; how that run crossed into the container
is not written down (by hand as root is the likely answer) and should be checked. Launch is being fixed on
`fix/android-amd64-droidwm` (in progress). Whatever crossing is chosen for install should be the same one launch uses,
so this should be decided once.

## 3. Proposal (A): `android-app-install` / `android-app-remove`

Recommended for the MVP; B replaces it later without changing the Store or the JS API.

### 3.1 lord-server (the person)

1. `lord.android.store.install(repo, pkg, versionCode)` (X7): lord-server looks the version up in its own checked
   catalog; refuses it unless the ABI list fits x86-64 (or has no native code), `minSdk` ≤ the image's SDK (36,
   Android 16), it is not "too big", and Hands is not injecting (`hands_native_guard`, plus `handsDeny 'never'` on the
   button). JS gives no URL, size, hash or path.
2. Downloads it (X11) into a sealed memfd, checks size and SHA-256 against the signed index.
3. **APK identity check (required; built: `store/fdroid/apk.c`):** `lord-fdroid --apk` (same helper, same sandbox, the memfd as
   fd 0) reads the APK's signing block (v2/v3/v3.1) and its binary `AndroidManifest.xml`, and prints the package name,
   `versionCode`, the SHA-256 of the signer certificate Android 16 verifies and the verified older certificates of
   its proof-of-rotation. lord-server refuses the APK unless package and versionCode equal the index (`packageName`,
   `versionCode`) and `manifest.signer.sha256` equals the signer or one of those older certificates. Without this, a repository could serve a correctly
   hashed APK that installs under another package name.
4. Writes it, `O_EXCL`, 0600, into `~/.local/share/lordos/android/store/apk/<package>_<versionCode>.apk` (protected by
   X12, so no page and no `lord.fs` caller can swap it), then asks admin.c (below). The file is removed when the
   answer comes, whatever it is.

### 3.2 admin.c (root), two closed actions

- **`android-app-install <package> <versionCode> <size> <sha256>`** (the session's uid only, fork, one at a time per
  person, lock shared with `android-start`/`android-remove`):
  - arguments: package by the package grammar (`droidicon_pkg_ok`, ≤ 200 bytes), versionCode 1..2^63-1, size
    1..2 GiB, sha256 64 lowercase hex;
  - opens `~/.local/share/lordos/android/store/apk/<package>_<versionCode>.apk` **as the person** (`setfsuid`, every
    component `O_NOFOLLOW`, `O_NONBLOCK`, regular file, owned by the person, size equal to `<size>`), exactly as
    `android-image-install` (X2) does; copies it once into a private memfd while hashing and seals it
    (`F_SEAL_WRITE|F_SEAL_SHRINK|F_SEAL_GROW|F_SEAL_SEAL`); refuses on a hash mismatch (this catches a swap between
    lord-server's check and root's open; root trusts the hash no more than the person, see §3.4). **TOCTOU fix
    (2026-12-08, automated security review):** the person's fd is read exactly once; the hash, the `--apk` check
    and pm all use that same sealed memfd, so nobody holding the person's file can change the bytes between check
    and install;
  - Android must be running (`android.notRunning` otherwise; the Store starts it on demand first through
    `android-start`, as launch does);
  - hardening (i): runs `lord-fdroid --apk` on the sealed memfd, sandboxed and dropped to the person's uid; its
    package and versionCode must equal the arguments (`android.apkMismatch` otherwise);
  - runs `/usr/lib/lordos/bin/lord-droid app <uid> install <package> <versionCode> <size> <sha256>` with argv built
    in C, the same sealed memfd as stdin, clean environment, 5 minutes. lord-droid uses a memfd sealed against
    write/shrink/grow as it is (anything else it copies into its own sealed memfd first), hashes those immutable
    bytes again, refuses a mismatch (exit 7, `android.apkMismatch`) and gives pm only that fd.
- **`android-app-remove <package>`**: same uid/lock/grammar; runs `lord-droid app <uid> remove <package>`.
- Answers: `OK android.installed` / `android.removed`, or a closed code: `android.installRefused` (Android refused:
  an older version, another signer, not enough space), `android.installUnconfirmed`, `android.notRunning`,
  `android.busy`, `android.apkMismatch` (lord-droid's exit codes map to the answers in the shared contract of
  2026-12-08: 0 OK, 2 `android.badArgs`, 3 `installRefused` / `removeRefused`, 4 `installUnconfirmed`, 5
  `notRunning`, 6 `busy`, else `installFailed` / `removeFailed`).

### 3.3 lord-droid (LordOS-bridge), two verbs

- **`app <uid> install <package> <versionCode> <size>`**: stdin is the APK (a regular file of exactly `<size>` bytes).
  Enters the container (`nsenter -t <pid> -a`, the same as `app launch`) and runs `/system/bin/cmd package install -S
  <size> -i org.lordos.store` with stdin (what `/system/bin/pm` runs, without its shell wrapper; both flags to confirm
  on our image), fixed argv, **no shell** (unlike `app launch`'s `sh -c`). Then confirms with `cmd package list
  packages --show-versioncode <package>` that exactly `versionCode:<versionCode>` is installed; anything else is a
  failure (the README's rule 7). Exit codes: 0 done, 1 failed, 2 bad arguments, 3 Android said Failure, 4 not
  confirmed, 5 Android not running, 6 another install/remove running (a per-person lock). Writes `busy=install`
  into its state file while it runs (and `<run>/busy`, which the supervisor's own rewrites of the state file copy),
  so the lifecycle never freezes or stops Android mid-install (the reader is on LordOS `fix/android-amd64-droidwm`).
- **`app <uid> remove <package>`**: refuses (exit 3) Android's system packages (`list packages -s`) and the fixed
  namespaces; `cmd package uninstall <package>`, fixed argv; confirms the package is gone. Same busy line and codes.
- The installer name `org.lordos.store` marks Store-installed apps, so "Remove" in the Store is offered only for them
  and for apps the person installed from a terminal later, never for the image's own apps (refused in C by a fixed
  list as well: `com.android.*`, `org.lineageos.*`, `org.lordos.*`).

### 3.4 What this gives and what it does not

- The person's uid gains one new power: putting an APK it chose into its **own** Android. A process running as the
  person can already download any APK; what it could not do before is install it without a click in Android. So the
  root side does not try to re-verify F-Droid's signature (it would need the whole index parser as root): the trust
  decision stays in lord-server, and root only guarantees the shape (grammar, size, hash, own file, own Android,
  no shell). **This is the residual risk for the maintainer to accept or refuse.** Hardening options: (i) a second
  copy of `lord-fdroid --apk` run by root, sandboxed, comparing the package name only; (ii) require the Store window
  to be focused by the person's real input when the job starts (`wl_pointer_person`, as drops do).
- Never: an APK path or URL from JS, an APK from `~/Android` or anywhere but the protected folder, a shell command
  with the package in it, installing into another person's Android, removing the image's own apps, an agent or
  Hands starting an install (`'never'`, refused in C).

## 3.5 Store → Installed and Store → Updates (maintainer, 2026-12-08)

Installed gets a chip "Android apps N" next to LordOS / Debian / Flathub / PWA; each row the green-A icon
(`<Image src="android:<package>">`, built), the version, and Open / Update / Remove. Updates lists Android apps whose
installed versionCode is below the newest compatible one in the verified catalog. Needs: the installed list with
versionCodes (§1, not built: read `apps.list`'s `versionCode:` lines in lord-server, the file already passes
`lord-droid-wm`'s checks, read-only, no new crossing), Update = install of the newer version (§3), Remove (§3.2). So
Installed can list and Open with what is approved; Update and Remove wait for the same decision as Install.

## 4. What is needed to build the section once decided

LordOS: `server/src/droidstore/` (`fdline.c`, the reader moved in as `lord-fdroid`), lord-fetch `FQ_FDROID`
(`fetch/fdroidget.c`) and the connector `NC_ANDROID` (`sec/netconn.h`, firewall row "Android store"), `ui/js_android.c`
`store.*`, `sdk/android.js` wired to it (the abstraction already exists), `apps/store/androidpages.js` grown into
browse / search / categories / app page / Installed / Updates, 35 locales, AGENTS.md entries for X7 (store), X10,
X11 (store) and the decision here. LordOS-bridge: `lord-droid app install|remove`, `fdroid --apk`, tests (parser +
fuzz for the manifest and signing-block reader, admin refusal tests, a headless Store scene with a fake source).

Estimate at our pace: browse and app page (X7/X10/X11/X12) 6–8 agent-hours; install/remove by (A) 3–4 more; (B)
instead 15–20.

## 5. Questions for the maintainer (answered 2026-12-08)

Answers: (1) A now; (2) A **with both hardenings (i) and (ii)**, the image's apps never removable, `lord-fdroid --apk`
mandatory; (3) see the LordOS Store plan.

1. Install by (A) now, (B) later? Or wait for (B)?
2. If (A): accept the residual risk in §3.4 as written, or add hardening (i) and/or (ii)?
3. Should the browse half (and Store → Installed listing + Open) (catalog, app page, everything in §1 that is approved) be built and shipped in ws235 with
   the Install button shown as "Coming soon", or wait until install works?
