# store/

App and engine sources:

- `fdroid/`, `src/`, `js/`: the Android store backend (below).
- Engine catalogs (Wine builds, GE-Proton, Android images): signed JSON, one SHA-256 per file (stages A1 and W2).

## The Android store backend (prototype)

docs/ANDROID.md §4, hook X10. **`lordos-bridge-store`** is a command that answers in JSON; **`lordos-bridge-fdroid`**
is the sandboxed reader of F-Droid-format repositories (F-Droid, IzzyOnDroid, any other added by its key's
fingerprint). What LordOS needs to use it is in `docs/proto/store-lordos-needs.md`.

```
fdroid/     the reader: runs only inside lordos-bridge-fdroid (fdhelper.c), except fdline_parse (the trusted check)
  jar.c       entry.jar: strict ZIP, JAR manifest + .SF + PKCS#7, RSA against the pinned certificate's SHA-256
  apk.c       an APK's identity for --apk: package, versionCode, minSdk, signer certificate SHA-256 (self-contained)
  inflate.c   raw DEFLATE for the jar's entries
  json.c      strict JSON: validate once, then walk in place; duplicate keys refused where read
  fdindex.c   entry.json and index-v2.json → line index in the person's language; fdline_parse
  crypto.c    SHA-256 and RSA PKCS#1 v1.5, copied unchanged from LordOS server/src/pkg/crypto.c
src/        lordos-bridge-store: repositories, refresh, catalog, search, assets, APK download, droid backends (droid.h)
js/         androidstoremodel.js: the Store section's plain logic (becomes LordOS sdk/androidmodel.js)
tests/      fdroid_test.c (ASan+UBSan), store_cli_test.sh (end to end, offline), androidstoremodel_test.mjs,
            fdroid_fuzz.c (+ fuzz_driver.c), fakebin/waydroid, fixtures/ (recorded; gen/make-fixtures.sh rebuilds
            the test repository with a throwaway key, gen/make-apks.sh the APKs in fixtures/apks with throwaway
            certificates and their expected.txt)
```

### Build and run

```sh
make                                   # build/lordbridge, build/lordos-bridge-fdroid, build/lordos-bridge-store
make test                              # unit tests, the store end to end (offline, stub and fake Waydroid), the JS model
make fuzz && store/tests/make-seeds.sh /tmp/seeds && build/fdroid-fuzz-gcc 300 /tmp/seeds/*
make fuzz-libfuzzer                    # clang's libFuzzer, when libclang-rt-19-dev is installed

S=build/lordos-bridge-store            # state in ~/.cache/lordos-bridge/store (or --root DIR)
$S stores                              # F-Droid, IzzyOnDroid, Google Play (a window), Aurora (an app), LordOS (later)
$S repo-enable izzyondroid on
$S refresh                             # network: entry.jar, signature, index-v2.json by its signed hash
$S --lang es-AR search newpipe
$S --lang es-AR show org.schabi.newpipe
$S asset fdroid <icon path from show>
$S download org.schabi.newpipe         # the APK, size and SHA-256 checked against the signed index
$S --backend waydroid install org.schabi.newpipe     # stock Waydroid (MVP); also stub, adb, lord-droid
$S --backend waydroid installed
$S updates
```

Options: `--root DIR`, `--lang` (default from `LANG`), `--arch x86_64|arm64`, `--sdk 33`, `--translation
none|general|games`, `--beta`, `--offline DIR` (read `<DIR>/<repo id><path>` instead of the network),
`--backend stub|waydroid|adb|lord-droid`, `--adb-serial`, `--repo`, `--category`, `--version`, `--offset`, `--limit`.
Every answer is one JSON object: `{"ok":true,…}` or `{"ok":false,"error":"<code>","detail":"…"}` (exit status 1).

### The `--apk` mode (an APK's identity)

`lordos-bridge-fdroid --apk <the.apk` (LordOS: `lord-fdroid --apk`, mandatory before an install; decided 2026-12-08,
docs/ANDROID.md §4.2) prints exactly one line

```
P\t<package>\t<versionCode>\t<signer certificate sha256, 64 lowercase hex>\t<minSdk or -1>\n
```

and exits 0; on any refusal nothing on stdout, the reason on stderr, exit 3 (stdin isn't a regular file of 22 bytes
to 2 GiB), 4 (the sandbox) or 5 (the APK). The trusted side checks the line again (`fdline_parse`, type `P`) and
compares the three identities with the index's V line. versionCode is `versionCodeMajor << 32 | versionCode` (up to
2^63-1). The helper locks itself in first (no_new_privs + the seccomp allowlist), then reads only what it needs
through the open fd 0 with lseek + read: the end of central directory, the central directory (≤ 16 MiB), the APK
Signing Block (pairs ≤ 64, a v2/v3 value ≤ 2 MiB), AndroidManifest.xml (≤ 4 MiB inflated) and, without v2/v3, the
v1 PKCS#7 (≤ 1 MiB). The signer: v3 (0xf05368c0), else v2 (0x7109871a), else the one META-INF/*.RSA|DSA|EC; more
than one signer, a malformed signing block, two AndroidManifest.xml entries, an attribute whose resource id and name
disagree, or a value twice: refused. Signatures are not verified (Android does at install). Checked on 87 real APKs
from F-Droid and IzzyOnDroid (2026-12-08; v1-only, v2, v2+v3, 37 KB to 114 MB): package, versionCode and signer all
equal the index's V line (`signer.sha256`).

### Trust chain

1. `entry.jar` from the configured address (never the address inside the index), at most 1 MiB.
2. The helper, before parsing a byte, drops into no_new_privs + a seccomp allowlist (read, write, close, fstat,
   lseek, memory, exit): no open, socket, exec or fork. In LordOS it would use `sandbox_apply_helper()` instead.
3. The jar's PKCS#7 has one certificate whose SHA-256 must equal the pinned fingerprint (F-Droid `43238d51…9ccab`,
   IzzyOnDroid `3bf0d6ab…8937a`, or the one typed when adding a repository); RSA signature over the .SF (or its
   authenticated attributes); the .SF's manifest digest; the manifest's entry.json digest. SHA-256/512 only.
4. entry.json names index-v2.json's SHA-256 and size; an entry older than the last accepted one is a replay, refused.
   The floor is kept per repo id and pinned key in `floors/<id>.<fp>`, which repo-remove leaves, so a re-add under
   the same key keeps it; state from the older flat layout (`repos/<id>/state`) is carried over only when its cached
   entry.jar still verifies under the pinned key (the helper's `--entry` mode).
5. index-v2.json is fetched with that size as its cap, checked against that SHA-256, then read by the helper into
   lines; lordos-bridge-store checks every line again (`fdline_parse`) and needs the final `E` line naming the key.
6. Icons, screenshots and APKs: only paths the checked catalog names, fetched with the catalog's size as a cap, kept
   only when their SHA-256 matches. An APK the index says is over 2 GiB is listed as "too-big" and never fetched.
7. Waydroid backend: an install counts only when Android then reports the requested versionCode (`waydroid shell --
   dumpsys package`); a refused upgrade or downgrade, or no way to ask, is a failure and nothing is recorded.

Measured on 2026-12-06 (this PC): F-Droid's index (76.5 MB, 5094 apps) verified and read in 1.6 s; a full refresh of
F-Droid + IzzyOnDroid (91 MB downloaded) 17 s; a search over both 0.1 s. Fuzz: 4.5 million mutated inputs in 300 s,
no crash.
