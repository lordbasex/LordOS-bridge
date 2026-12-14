# Android apps in the LordOS Store: the build contract (2026-12-08)

The shared contract the bridge, LordOS core (C) and LordOS UI pieces were built against. Decisions:
docs/proto/store-install-design.md (option A, approved 2026-12-08 with hardenings (i) and (ii)).

## Decisions

- Closed admin.c actions `android-app-install <pkg> <versionCode> <size> <sha256>` and `android-app-remove <pkg>`
  run `/usr/lib/lordos/bin/lord-droid app <uid> install <pkg> <versionCode> <size> <sha256>` (APK on stdin) and
  `app <uid> remove <pkg>`.
- lord-server checks every APK with `lord-fdroid --apk` before anything goes to root: package and versionCode must
  equal the verified index's `V` line, and the `V` line's signer must equal the P line's signer (field 3) or one of
  its verified lineage certificates (field 6).
- (i) Root reads the person's APK exactly once into a private memfd while hashing, seals it
  (`F_SEAL_WRITE|F_SEAL_SHRINK|F_SEAL_GROW|F_SEAL_SEAL`), runs `lord-fdroid --apk` on that memfd (sandboxed, dropped
  to the person's uid; package and versionCode must equal the arguments) and hands the same sealed memfd to
  lord-droid, which hashes it again (exit 7 on a mismatch) and gives `cmd package install` only that fd (the TOCTOU
  fix of 2026-12-08).
- (ii) Install, update, remove and the repository switches need a real person's click in the Store: Hands, Alma
  and agents `'never'` (JS `handsDeny` and C `hands_native_guard`), refused outside the dispatch of a real person's
  input.
- The image's own apps are never removable (Android's system packages, `com.android.`, `org.lineageos.`,
  `org.lordos.`, `android`).
- Already approved (2026-12-07) and built with it: X10 `lord-fdroid` (libc only, LordOS `pkg/crypto.c` RSA,
  `sandbox_apply_helper()`), X11 `FQ_FDROID` (own connector and firewall row "Android store"; configured repository
  host only; caps entry.jar 1 MiB, index 512 MiB, assets 8 MiB, APK 2 GiB), X7 `lord.android.store.*`, X12
  (`~/.local/share/lordos/android` in `fsops_protected`).
- Only F-Droid (`https://f-droid.org/repo`) and IzzyOnDroid (`https://apt.izzysoft.de/fdroid/repo`), fingerprints
  from `store/src/store.c`, both on by default. No added repositories, Aurora, Google Play card, F-Droid client or
  other source.
- Compat: x86_64 or no native code, minSdk ≤ 37 (Android 17; 36 / Android 16 until 2026-12-14), APK ≤ 2 GiB; ARM-only apps "won't run" for now.

## lord-fdroid

- `lord-fdroid <cert sha256> <lang>`: stdin entry.jar, fd 3 index-v2.json → R/C/A/D/S/V lines, E last
  (store/fdroid/fdindex.h).
- `lord-fdroid --entry <cert sha256>`: stdin entry.jar → one N line.
- `lord-fdroid --apk`: stdin the APK → `P\t<package>\t<versionCode>\t<signer sha256>\t<minSdk or -1>\t<lineage>\n`,
  exit 0; exit 3 bad input, 4 sandbox, 5 refused. Signer: the one Android 17 (SDK 37) verifies — the v3.1 signer
  whose SDK range contains 37, else the v3 one, else v2, else v1 (more than one v2 signer, or two v3/v3.1 signers
  covering 37, refused). Lineage: empty, or up to 8 comma-separated SHA-256s (64 lowercase hex, distinct, never the
  signer), oldest first: the certificates older than the signer in its proof-of-rotation from which every link up to
  the signer verified (RSA PKCS#1 v1.5 SHA-256/512; DSA/ECDSA/PSS links stay unverified and cut the list there).
  Every other signer the APK carries (each v3.1 / v3 signer of any SDK range, the v2 signer, the v1 signer) must be
  field 3 or an older certificate of the chosen signer's proof-of-rotation (field 6, or behind a DSA/ECDSA/PSS link
  that Android verifies at install; such certificates are never matched against the index), or the APK is refused
  (exit 5). Matching rule: the index's signer must equal field 3 or one of field 6's certificates (store/README.md).

## lord-droid app verbs: exit codes

0 done; 1 failed; 2 bad arguments or stdin not a regular file of exactly `<size>`; 3 Android refused the install /
a system app on remove; 4 not confirmed; 5 Android not running or its launcher not up; 6 another install or remove
runs; 7 the APK's SHA-256 isn't `<sha256>`. `busy=install` in the state file while either verb runs.
admin.c answers: `android.installed`, `android.removed`, `android.installRefused`, `android.installUnconfirmed`,
`android.notRunning`, `android.busy`, `android.badArgs`, `android.apkMismatch`, `android.installFailed`,
`android.removeRefused`, `android.removeFailed`.

## lord.android.store.* (theme and Store realm only)

`available()`, `device()` → `{arch, sdk}`, `repos()`, `setRepo(id, on)` (person-only), `refresh()` → job,
`catalog()` → rows `{repo, id, name, summary, icon, categories, license, author, added, updated, source, web,
versions: [{code, name, minSdk, targetSdk, abis, size, added, anti, beta, permissions}]}`, `categories()`,
`description(repo, pkg)`, `screenshots(repo, pkg)` → count, `asset(repo, pkg, 'icon'|'shot', n)` → job (done
event carries `file`), `install(repo, pkg, versionCode)` → job or 0 + `lastError()`, `remove(pkg)`, `installed()` →
`{pkg: {versionCode, repo, at}}`, `lastError()`, `take()` → `[{job, kind, pkg, repo, state, phase, pct, file,
error}]`. Install phases: download, verify, waiting (for Android, ≤ 180 s), install. JS never passes a URL, hash,
size or path.

Error codes (strings `android.err.*` in all 35 locales): net, signature, replay, hash, apkMismatch, tooBig,
incompatible, unknownApp, notPerson, busy, notRunning, installRefused, installUnconfirmed, installFailed,
removeRefused, removeFailed, notInstalled, badArgs, noSpace, helperMissing.

## Who built what

- LordOS-bridge `feat/store-install`: `lord-droid app install|remove`, `store/fdroid/apk.c` (`--apk`), tests, fuzz,
  docs.
- LordOS `feat/android-store-core`: `server/src/droidstore/`, `FQ_FDROID`, the connector, `js_androidstore.c`, the
  admin actions, C tests.
- LordOS `feat/android-store-ui`: `sdk/` source and rules, `apps/store/` pages, Installed and Updates, 35 locales,
  model tests, headless scene.
- Integration on LordOS `feat/android-store`.
