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
  apk.c       an APK's identity for --apk: package, versionCode, minSdk, signer certificate SHA-256 (self-contained);
              --apk-verify: the same plus the signer's signature and content digest, ABIs (apk_verify / apk_vparse)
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
P\t<package>\t<versionCode>\t<signer certificate sha256, 64 lowercase hex>\t<minSdk or -1>\t<lineage>\n
```

and exits 0; on any refusal nothing on stdout, the reason on stderr, exit 3 (stdin isn't a regular file of 22 bytes
to 2 GiB), 4 (the sandbox) or 5 (the APK). The trusted side checks the line again (`fdline_parse`, type `P`: exactly
5 fields) and compares the identities with the index's V line. versionCode is `versionCodeMajor << 32 | versionCode`
(up to 2^63-1). The helper locks itself in first (no_new_privs + the seccomp allowlist), then reads only what it
needs through the open fd 0 with lseek + read: the end of central directory, the central directory (≤ 16 MiB), the
APK Signing Block (pairs ≤ 64, a v2/v3/v3.1 value ≤ 2 MiB), AndroidManifest.xml (≤ 4 MiB inflated) and, when there
is one, the v1 PKCS#7 (≤ 1 MiB).

**The signer** (field 3) is the certificate Android 17 (SDK 37) verifies: the v3.1 (0x1b93ad61, key rotation for SDK
33+) signer whose `[minSdk, maxSdk]` contains 37, else the v3 (0xf05368c0) signer whose range contains 37, else v2's
(0x7109871a), else the one META-INF/*.RSA|DSA|EC. A v3/v3.1 list may hold up to 8 signers (one per SDK range; signed
and unsigned ranges equal; two covering 37 refused); v2 exactly one. A v2/v3/v3.1 ID twice is refused unless both
values are the same bytes (WhatsApp 2.26 ships its v3.1 entry twice; Android reads the first). A v3.2 entry (0x70e1c89f, the
hybrid ML-DSA scheme) is refused: Android 17 verifies it before v3.1 (flag `apk_pqc_hybrid_signing`, enabled read-only
in our LineageOS 24.0 image) and would bind its signer, which this reader can't verify (since 2026-12-14).

**The lineage** (field 6): when the chosen v3/v3.1 signer carries a proof-of-rotation (attribute 0x3ba06f8c), the
SHA-256s of the certificates older than the signer, oldest first, comma-separated, at most 8 — only those from which
every link up to the signer verified. A link is verified when it is RSA PKCS#1 v1.5 with SHA-256 or SHA-512 (Android
IDs 0x0103, 0x0104, 0x0421) with an RSA key of 1024 to 8192 bits; a link with another algorithm (DSA, ECDSA,
RSA-PSS) stays unverified, so it and everything older are left out (WhatsApp's DSA original: empty lineage). Refused:
a wrong link signature, a link whose signed algorithm isn't its parent's, a certificate twice, over 8 older
certificates, a lineage version other than 1, two lineage attributes, a last certificate that isn't the signer's.
Empty when there is no lineage.

**Every signer agrees**: an APK can carry other signers than the one Android 17 verifies (each v3.1 and v3 signer of
any SDK range, the v2 signer, the v1 signer). Every one of them is read (every v3.1 / v3 / v2 entry present, and the
v1 signature even beside a signing block, exactly one file) and its certificate must be the chosen signer's (field 3)
or one of the older certificates in the chosen signer's proof-of-rotation; otherwise the APK is refused (exit 5, "a
signer certificate (…) that is neither the signer's nor in its lineage"). So an APK can't name one key for Android
17 and an unrelated one for other SDK ranges or schemes. Only the chosen signer's lineage counts: another signer's
own lineage, or a key newer than the chosen signer (a v3.1 range starting after 37), doesn't make it acceptable.

For this check only, the proof-of-rotation's older certificates count whether or not their link was verified here
(field 6 keeps only the verified ones, and only field 6 is matched against the index). Why: Android verifies every
link, DSA, ECDSA and RSA-PSS included, when it installs the APK (ApkSigningBlockUtils.verifyProofOfRotationStruct)
and refuses the APK if one fails; and apksig compares the v1/v2 signer with the lineage's certificates by their bytes
(V3_SIG_PAST_SIGNERS_MISMATCH). An older signer reached through a link not checked here is one Android itself checks
before installing. A link whose algorithm ID Android doesn't define, or whose algorithm the parent's key can't make
(RSA, EC, DSA), is refused, as Android refuses it.

**Matching rule for callers**: the index's signer (V line, F-Droid's `signer.sha256`, which for a rotated app may be
the original or the current certificate) matches when it equals field 3 or one of field 6's certificates. Package and
versionCode must be equal as before.

More than one v2 signer, a malformed signing block, two AndroidManifest.xml entries, an attribute whose resource id
and name disagree, or a value twice: refused. The APK's own signatures are not verified (Android does at install);
only the proof-of-rotation links are (so a signer can still name any certificate as its own; Android refuses that
at install when it checks the signer's signature). Before every signer was checked: on 87 real APKs from F-Droid and
IzzyOnDroid (2026-12-08; v1-only, v2, v2+v3, 37 KB to 114 MB): package, versionCode and signer all equal the index's V
line (`signer.sha256`); and on Signal 8.37.3 and AnyDesk 9.1.0 (v3.1, 2026-12-08): field 3 and field 6 equal
docs/proto/commercial-tools/apkinfo.py's `sdk36_signer`. WhatsApp 2.26.48.75 too: its v1, v2 and v3 (SDK 24-32) signer
is its original DSA certificate, in the v3.1 signer's proof-of-rotation but behind a DSA link not verified here, so it
passes the every-signer check and stays out of field 6 (empty). With every signer checked (2026-12-08): the same P
lines on Signal, AnyDesk, WhatsApp and 16 F-Droid APKs (all v1+v2+v3 by one key); no v1-only, v2/v3-only, IzzyOnDroid
or multi-v1-file real APK tried since, only fixtures.

### The `--apk-verify` mode (the Store's commercial origin)

`lordos-bridge-fdroid --apk-verify <the.apk` (LordOS: `lord-fdroid --apk-verify`, exception C7 of
docs/proto/store-commercial-design.md, approved 2026-12-08) is for APKs no index hash pins: everything `--apk`
checks, plus the full verification of the signer Android 17 binds (v3.1, else v3, else v2; v1-only refused; a v3.2 entry refused):

- the signature algorithm Android itself would check (the best-ranked supported record: chunked SHA-512 > verity
  SHA-256 > chunked SHA-256, first of a rank) must be RSA PKCS#1 v1.5 SHA-256 (0x0103) or SHA-512 (0x0104); RSA-PSS,
  ECDSA, DSA or a verity algorithm there → refused (never a weaker record verified instead); an algorithm twice, or
  digest records not naming the signature records' algorithms in the same order → refused;
- the signer's public key field is its certificate's subjectPublicKeyInfo byte for byte, RSA 1024–8192 bits, and the
  signature verifies over the signed data;
- the content digest it signed, chunked (1 MiB, `0xa5`/`0x5a` prefixes) over the bytes before the signing block, the
  central directory, and the end record with its CD offset replaced by the block's offset; streamed through fd 0;
- a v3 signer with the rotation-min-SDK attribute (0x559f8b02) and no v3.1 block → refused (stripped);
- the proof-of-rotation as `--apk` reads it; the native ABIs (`lib/<abi>/<name>.so`, the closed list).

Output (read back on the trusted side by `apk_vparse`, which takes exactly this and nothing more):

```
P\t<package>\t<versionCode>\t<signer sha256>\t<minSdk or -1>\t<lineage>\n   (the --apk P line, unchanged)
L\t<i>\t<sha256>\t<0|1>\n     per certificate older than the signer, oldest first, i = 0, 1, …; 1 = every link from
                              it up to the signer verified (the flag-1 lines are a tail and equal P's lineage field)
A\t<abi,…>\n                 arm64-v8a, armeabi-v7a, armeabi, x86_64, x86, riscv64, mips, mips64 in that order; empty
                              when there is no native code
E\tverified\t<31|3|2>\t<0103|0104>\n
```

Exit status as `--apk`. Tests: `store/tests/fixtures/vapks` (gen/make-vapks.sh: real openssl signatures, digests and
links; 13 accepted with their exact output, 19 refusals), content digest vectors across chunk boundaries, every
filler-signed `--apk` fixture refused, the parser's refusals; fuzz targets 7 (an APK) and 8 (the output alone).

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
