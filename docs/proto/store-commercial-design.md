# The Store's "Comerciales" origin: official vendor APKs (design for review, 2026-12-08)

Status: **design approved 2026-12-08 (C1–C8, questions 1–13); bridge side built 2026-12-13; retargeted to Android 17
(SDK 37, LineageOS 24.0, the only image) 2026-12-14, §4.1:** `--apk-verify` (C7,
store/fdroid/apk.c, store/README.md) and the list tool `tools/commercial/` (build-list.py, sign.sh); the unsigned
list is `docs/proto/commercial/commercial-amd64.json` (+ `.report.json`, review data never published). The LordOS
side (lord-server, lord-fetch, the Store UI) is built separately. Rules and decisions a–f: [commercial-candidates.md](commercial-candidates.md)
(binding). The install path reused: [store-install-design.md](store-install-design.md), [android-store-contract.md](android-store-contract.md).
Data: [commercial-list.draft.json](commercial-list.draft.json) (28 entries for amd64, re-verified 2026-12-08),
evidence per app in `commercial-evidence/` (hops, the bridge's `--apk` line, our parser's full output), tools in
`commercial-tools/`.

## 1. What it is

A third origin in the Store's Android section, next to F-Droid and IzzyOnDroid: a short list LordOS curates of apps
whose vendor publishes an APK on its own server. LordOS never hosts the APK. The list says, per app: where to download it
(host and path, pinned), which certificate it must be signed with, and how to find the newest version. The list itself
is signed with the LordOS release key, like the desktop styles catalog.

## 2. The signed list

`https://lordos.org/android/commercial-<arch>.json` + `.json.sig` (base64 Ed25519 over the exact bytes, release key;
`tools/release/sign-android-commercial.sh`, a copy of `sign-themes-catalog.sh`). One file per architecture (d): amd64
now, arm64 later. lord-server verifies it in C with the compiled-in key (`codesig_release_key`), as `themecat.c` does,
before anything reads it, and keeps the last good copy in `~/.local/share/lordos/android/store/commercial/` (X12,
already in `fsops_protected`).

Top level: `format` 1 (other values refused), `kind` `"lordos-android-commercial"` (binds the signature to this
purpose), `arch` (must equal the machine's), `sdk` 37 (our Android image's, LineageOS 24.0 / Android 17; 36 until
2026-12-14, never published, §4.1), `sequence` (accepted only when higher than the highest accepted,
or equal with the same bytes), `updated`, `expires` (+90 days; after it the list is still used, marked out of date),
`entries` (≤ 128), `revoked` (optional: `{package, sha256}` of an APK to refuse).

Per entry (the draft also carries `observed`, `proof` and `notes`: review fields the list tool drops before signing):

| Field | Rule |
|---|---|
| `id` | `[a-z][a-z0-9]{0,23}`, unique |
| `name`, `vendor`, `trademark_owner` | one line ≤ 80, no control, bidi or invisible characters (U+2028/2029, U+200B–200D, U+2060–2064, U+FEFF, U+FFF9–FFFB, tags U+E0000–E007F, U+115F, U+3164; the same in `summary`); `trademark_owner` may be null (no trademark line) |
| `summary` | `{lang: text}` for every Store language (≤ 160 each); the list tool refuses a missing language (not in the draft yet) |
| `package` | the package grammar (`droidicon_pkg_ok`), unique |
| `signer.current` | 1–4 certificate SHA-256s: the certificate Android 17 (SDK 37) binds (§4.1). Install is allowed when the APK's SDK-37 signer is one of these |
| `signer.original` | the first certificate of the lineage (equal to `current[0]` when the app never rotated) |
| `signer.lineage` | null, or the full verified chain `[original, …, current]` as seen at list-build time (Signal, WhatsApp, Wire; AnyDesk pending) |
| `download.host` | one exact host name, https, port 443 |
| `download.path` | one exact path; may contain the placeholders `{{1}}` and `{{2}}`, replaced by the rule's captures (§2.1) |
| `download.redirect` | null (no 3xx followed: the URL must answer 200 directly, decision (c)), or `"github"` (b): only when `host` is `github.com` and the path is `/<org>/<repo>/releases/download/…` of the pinned repo; exactly one 302 to `https://release-assets.githubusercontent.com/…` or `https://objects.githubusercontent.com/…` (printable path, query allowed: GitHub signs it), checked by lord-server (`tf_redirect_ok`, reused from FQ_THEMES) |
| `latest` | `{"kind":"fixed"}` or `{"kind":"rule","steps":[…]}` (§2.1) |
| `version_code_floor` | the lowest versionCode accepted (today's verified value) |
| `max_size` | the APK cap for this entry (≤ 2 GiB); the draft uses 2× today's size rounded up to a power of two |
| `gms`, `gms_reason` | `"none"`, `"push"` (works; notifications need Google services), `"required"` (the task's `needs_gms`, made three-valued); the reason names what the manifest declares and our judgement |
| `trademark_source` | null when `trademark_owner` is null, else `{url, quote, named}`: the vendor's own legal page, the exact trademark sentence on it, and (null, or) the page's exact sentence naming the party that sentence calls "we" / "the Company" / "Tor"; the owner appears in `quote` or `named` (fetched 2026-12-13, verbatim after tag stripping and whitespace collapsing). Every entry of the 2026-12-13 list names an owner: where a vendor publishes no trademark statement at all, `quote` is the sentence of its own legal, imprint or terms page naming its legal entity, and `named` says, in LordOS's words, that no trademark statement exists and which pages were checked |
| `icon` | null, or base64 of a PNG decoded from the APK's own launcher icon (resolved through resources.arsc) and re-encoded: 96 × 96, RGBA palette, ≤ 16 KiB (question 9: approved, with the trademark line) |

Key order is fixed (`id`, `name`, `vendor`, `trademark_owner`, `trademark_source`, `summary`, `package`, `signer`,
`download`, `latest`, `version_code_floor`, `max_size`, `gms`, `gms_reason`, `icon`); the file is UTF-8 JSON, indent 1,
built by `tools/commercial/build-list.py` (through `run-sandboxed.sh`, §2.2) and checked by its `--check` before
`tools/commercial/sign.sh` signs it.
`summary` has exactly the 35 LordOS UI languages (`assets/locales`). Pins (question 7, approved): signers without a
vendor-published fingerprint were pinned on first use when the list's sources were written (2026-12-08,
`tools/commercial/sources.json` `signer.basis`); the tool never takes a pin from a download: a different signer is
accepted only through a proof-of-rotation that extends the pinned lineage from its current certificate (§4.3; then
added to `current` and `lineage`, the original kept), and the same holds against the previous published list.

### 2.1 The latest-version rule (decision (e))

A closed rule, data only: 1 or 2 steps; each step is `{host, path, source, regex, max}`:

- `host`/`path`: exact, a pinned query allowed (Wikipedia's `?C=M;O=D`, the folder index sorted newest first); step 2's
  path may contain `{{1}}` (step 1's capture, percent-encoded outside RFC 3986 `pchar`). A page host is the vendor's
  own, or `github.com` for a `redirect: "github"` entry (`/<org>/<repo>/releases/latest`,
  `/releases/expanded_assets/{{1}}`, `/releases.atom` of the pinned repo only). `expanded_assets` is the fragment
  GitHub's release page loads, **not a documented API**: if GitHub changes it, those entries show "no update
  information" (fail closed), nothing worse. `api.github.com` is not used (unauthenticated rate limits).
- `source`: `"body"` (status 200, body ≤ `max`, ≤ 1 MiB) or `"location"` (status 301/302/303/307/308, the `Location`
  header; no body read).
- `regex`: a closed dialect, the subset the C side implements (a bounded backtracking matcher, no library): literals;
  `\` + one of `.()[]{}?^$/-`; `[…]` classes of literals and ranges; `{n}` or `{m,n}` with n ≤ 64; `?`; exactly one
  capture group `(…)`; `(?:…)`; `\1`; `^` and `$`. No unescaped `.`, `*`, `+`, `|`, no lookaround, no other escape;
  pattern ≤ 400 bytes; step 2's regex may contain the placeholder `{{1}}` (not a valid repeat, so it can't be confused
  with one), replaced by step 1's capture with every metacharacter escaped. The **first** match wins.
  `tools/commercial/rulecheck.py` is the reference checker.
- The capture must match `[A-Za-z0-9._()+-]{1,80}`; anything else is "no update information".

Applied **inside lord-fetch** (sandboxed): lord-fetch returns only the capture, never the page. lord-server checks the
capture again, builds the download URL from `download.path`, and checks host and path again before asking for it.

`fixed` (WhatsApp, the three Proton files, TeamViewer ×2, Briar, Surfshark; AnyDesk pending): the URL never changes.
"Is there an update?" is one request for the headers only (lord-fetch closes after them): `Content-Length` +
`Last-Modified` (+ `ETag` when present) compared with what was recorded at the last install; a change shows "Update
available", and the version is known only after the download (from the APK). The eight fixed entries and AnyDesk all
answered both headers on 2026-12-08.

Every rule **exactly as stored in the draft** was run on 2026-12-08 by `commercial-tools/verify-draft.py`: the dialect
check, the steps in order with `{{1}}` substituted, the download URL built from `download.path`, its headers asked (one
GitHub hop checked by hand): 28/28 answered 200 with the Content-Length of the APK verified that day. Why two steps: Proton Mail, Thunderbird, Wire and Element X name the asset with
something the tag doesn't contain (`7.12.4(19338)` → `ProtonMail-7.12.4_19338.apk`, `THUNDERBIRD_26_0` →
`thunderbird-26.0.apk`, build number, versionCode). Decision (e) said "fixed page + fixed regex"; **the second step is
an extension to approve** (question 2), otherwise those four leave the list.

### 2.2 Building the list: two sandboxes, then signing apart (security review L6, 2026-12-13)

The list tool decodes the vendors' APKs (zip, `resources.arsc`, PNG/WebP with PIL, vector drawables with
`rsvg-convert`) on a machine that may hold the release key. So it never runs unsandboxed:
`tools/commercial/run-sandboxed.sh --out <new dir> [--prev <last list>]` runs `build-list.py` twice in bubblewrap:

1. **fetch** (`--fetch-only`, network): each rule and the APK download into a scratch directory; nothing in an APK is
   read. It sees `/usr`, the TLS and DNS files of `/etc`, the tool read only and the scratch directory; no `$HOME`.
2. **decode** (`--decode-only`, `--unshare-net`: loopback only, no user namespace inside): each APK checked against its
   fetch record (size, SHA-256, the URL the entry builds), `lordos-bridge-fdroid --apk-verify` (itself sandboxed), the
   pin rule (§4.3), the icon, the list written. It sees `/usr`, `/etc/fonts`, the tool, the sources, the helper and the
   fetched files read only, and writes only the new output directory; no `$HOME`, so no key. `--decode-only` refuses
   to run where it sees any network interface but loopback.

`sign.sh` refuses inside either sandbox (their environment marker, PID 1 `bwrap`) and under the build (a parent
process that is `build-list.py`, `apkicon.py`, `run-sandboxed.sh` or `bwrap`): the release key holder reviews the
list and its report and signs it afterwards from a shell of their own. `tools/commercial/sandbox-test.sh` checks all
of this offline on the bridge's synthetic fixtures (the decode sandbox's view, a swapped APK dropped, the unsandboxed
decode refused, `sign.sh` refused three ways and signing with a throwaway key from a plain shell).

## 3. Fetching: a new lord-fetch job `FQ_ACOMM`

FQ_FDROID can't take it: its hosts are two compiled-in repositories and its paths come from a verified index. FQ_THEMES
can't either (lordos.org and two GitHub repos, compiled in). Minimal design: **one new job on the existing Android store
connector** (`NC_ANDROID_STORE`, `lordos-net-android-store.scope`, firewall app `lordos:android-store`, "Android
store", as `sec/netconn.h` names it; AGENTS.md's text says `lordos-net-android`, to align), no new connector, no new
firewall row.

```
FQ_ACOMM {"what":"list"}                         GET https://lordos.org/android/commercial-<arch>.json   ≤ 256 KiB
         {"what":"sig"}                          GET …/commercial-<arch>.json.sig                       ≤ 128 B
         {"what":"page","host","path","source","regex","max"}   one rule step → {"capture":"…"} (or "nomatch")
         {"what":"head","host","path"}           a fixed entry's headers → {"length","modified","etag"}
         {"what":"apk","host","path","max"}      the body streamed into the fd given (O_EXCL 0600 file in store/apk/)
         + fds: a TCP socket lord-server connected through NC_ANDROID_STORE to that host:443; for "apk" also the
           output file
FR_ACOMM / FR_REDIRECT {"location"} (only "apk" on github.com; lord-server checks it and asks again, once) / FR_ERR
```

- lord-fetch checks the shape again (https host grammar, printable path ≤ 1024, no `..`, caps, the dialect, `what`);
  lord-server checks every request against the **verified list** (exact host and path from the entry, the rule's
  steps in order). Neither JS nor a page ever supplies a host, path or URL.
- No cookie, no query string of ours (only a pinned one from the list), fixed User-Agent, no identifier; TLS by
  `conn_tls(c, NULL, …)` against the CA bundle `net_init` loads, no pin, as FQ_FDROID does (`fetch/fetch.c`).
- **The main new exception:** for the first time lord-fetch talks to hosts that are not compiled into LordOS but come from a
  data file — one signed with the release key and pinned per entry. Today's list needs 21 vendor hosts plus GitHub: updates.signal.org,
  www.whatsapp.com, download.torproject.org, dist.torproject.org, protonvpn.com, proton.me, protonmail.com,
  pkgs.tailscale.com, dl.teamviewer.com, releases.wikimedia.org, briarproject.org, mullvad.net, cdn.mullvad.net,
  vivaldi.com, downloads.vivaldi.com, download.wireguard.com, downloads.surfshark.com, joplinapp.org,
  master.download.kiwix.org, product-details.mozilla.org, archive.mozilla.org, github.com (+ its two asset hosts).
  The alternative (hosts compiled into C, a LordOS release per new vendor) is safer against a stolen release key but
  slower; the release key already decides which code runs, so the list adds no new trust root. Question 1.

**Every new exception, numbered (all need the maintainer's approval):**

| # | What | Widens |
|---|---|---|
| C1 | lord-fetch connects to hosts taken from a release-signed list, not compiled in (§3) | X11 store |
| C2 | the list's own fixed address `lordos.org/android/commercial-<arch>.json(.sig)` (as FQ_THEMES' catalog) | X11 store |
| C3 | a regex matcher of the closed dialect inside lord-fetch, applied to vendor pages; only the capture comes back (§2.1) | decision (e) |
| C4 | the second rule step (Proton Mail, Thunderbird, Wire, Element X) | decision (e) ("fixed page + fixed regex") |
| C5 | GitHub HTML (`releases/latest` Location, `expanded_assets`, `releases.atom`) as rule sources for pinned repos, not only the download redirect | decision (b) |
| C6 | a headers-only request for fixed-URL update checks | X11 store |
| C7 | `lord-fdroid --apk-verify`: full v2/v3/v3.1 verification, lineage, ABIs (§4.2) | X10 |
| C8 | the origin `commercial` in `lord.android.store.*` (`repos`, `setRepo`, `catalog`) and `install('commercial', pkg, 0)` (0 = the latest) | X7 store |

Not changed: `android-app-install` / `android-app-remove` and their root checks, lord-droid, X12's folder, the
person-only rule. AGENTS.md's existing **"Never: another repository or source (WhatsApp and other proprietary apps are
not on F-Droid; any other source is a separate decision)"** must be amended (it is that separate decision), not only
appended to.

## 4. Trust and verification

### 4.1 Which certificate Android binds (finding)

**Retargeted to Android 17 (2026-12-14).** LordOS ships one Android image, LineageOS 24.0 (Android 17,
`ro.build.version.sdk=37`, read from the 24.0 TEST image's build.prop); 23.2 (Android 16, SDK 36) is frozen. So the
list says `sdk` 37, `signer.current` is the certificate SDK 37 binds, `APK_SDK` (bridge and LordOS apk.h), the list
tool's `SDK` and lord-server's `AC_SDK` are 37, and minSdk ≤ 37. Android 17's `ApkSignatureSchemeV3Verifier` (24.0
tree) picks, in order: **v3.2** (`0x70e1c89f`, hybrid classical + ML-DSA, when the flag `apk_pqc_hybrid_signing` is on:
`ENABLED`, read-only, in the `cp2a` release our image is built from), then the v3.1 signer whose `[minSdk, maxSdk]`
contains the platform SDK, then v3, then v2. The reader can't verify ML-DSA, so an APK carrying a v3.2 entry is
**refused** (fail closed; none of the 28 carries one, 2026-12-14). The rebuilt list (sequence 1: nothing was ever
published, lordos.org/android/commercial-amd64.json answered 404) re-verified all 28 entries at SDK 37 through
`run-sandboxed.sh`, and the same fetched bytes were decoded again by the SDK-36 tool and helper of `main`: the bound
signer, its verified lineage and so `signer.current` are the same for every entry at 36 and 37, and the two lists are
identical but for `sdk`. Why: the only v3.1 blocks are Signal's and WhatsApp's, both `[33, max]`; every v3 range is
`[24, max]` or `[28, max]` (Wire), or `[24, 32]` beside a v3.1; the rest are v2 only. A vendor that later splits a v3.1
range at 36/37 would show up as a pin failure at list-build time (the tool never takes a pin from a download). The
text below is the 2026-12-08 finding on Android 16; it holds unchanged for 17.


Three of the apps (Signal, WhatsApp, AnyDesk) carry a **v3.1 block** (ID `0x1b93ad61`, SDK 33+) with the rotated
certificate, and a v3 block (SDK 24–32) plus v2 with the original. Android 16 verifies and binds the v3.1 signer.
**The bridge's `store/fdroid/apk.c` (`--apk`) reads only v3 and v2, so it prints the original certificate for these
three** (checked: `commercial-evidence/{signal,whatsapp,anydesk}.bridge` vs `.json`). Wire rotated inside v3 (SDK 28+)
and is read correctly. This also matters for the F-Droid path (an index whose signer is the rotated certificate would
never match); **to pass to whoever owns `apk.c` on the F-Droid/Izzy side** (not done by this work).

**Fixed in the bridge (feat/store-install, 2026-12-08):** `--apk` now prints the SDK-36 signer (v3.1, else v3, else v2,
else v1) and a 6th field, the older certificates of its proof-of-rotation whose links up to the signer all verified
(RSA PKCS#1 v1.5 SHA-256/512; DSA/ECDSA/PSS links unverified). Re-run on the same APKs: Signal `4be4f6cd…` / lineage
`29f34e5f…`, AnyDesk `c4f5781d…` / `74dc8452…`, WhatsApp `fb920d38…` / empty (DSA link). The F-Droid matching rule:
the index signer equals field 3 or one of field 6's (store/README.md).

### 4.2 `lord-fdroid --apk-verify` (X10 extended, same helper, same sandbox, libc + `pkg/crypto.c`)

A new mode; the `P` line of `--apk` keeps its own format (since 2026-12-08: the SDK-36 signer, SDK-37 since 2026-12-14, then a 6th field with
the verified older lineage certificates; §4.1), which the F-Droid path compares with the index. Stdin the APK, then:

1. Signing block: v2 (`0x7109871a`), v3 (`0xf05368c0`), v3.1 (`0x1b93ad61`); the signer SDK 37 binds is the v3.1
   signer whose `[minSdk,maxSdk]` contains 37, else the v3 one, else v2 (36 until 2026-12-14). More than one signer
   covering 37 → refused. A v3.2 entry (`0x70e1c89f`, which Android 17 verifies first) → refused (§4.1).
   A v3 signer carrying the rotation-min-SDK attribute `0x559f8b02` with no v3.1 block → refused (stripping).
2. **Full verification of that signer** (today `--apk` only reads the claimed certificate, which is fine when the
   index hash pins the bytes, but there is no hash here): the public key equals the certificate's; the signature over
   the signed data (RSA PKCS#1 v1.5 SHA-256 `0x0103` / SHA-512 `0x0104`; every SDK-36 signer of the 28 entries + AnyDesk
   uses one of those two, `crypto.c` already has `rsa_verify`, SHA-256 and SHA-512); the chunked content digest over
   the three APK sections (1 MiB chunks, `0xa5`/`0x5a` prefixes, EOCD's CD offset replaced). Other algorithms → refused
   (fail closed; RSA-PSS/ECDSA can be added when an entry needs them).
3. **Proof-of-rotation** (attribute `0x3ba06f8c` in the chosen v3/v3.1 signed data): version, then nodes
   `{signedData{cert, sigAlg}, flags, sigAlg, signature}`; each node's signed data must verify with the previous node's
   key and algorithm, each node's `signedData.sigAlg` must equal the previous node's `sigAlg`, the last certificate must
   be the signer's. Link algorithms seen: Signal `0x0103`, AnyDesk `0x0104`, Wire `0x0103`, **WhatsApp `0x0301`
   (DSA-SHA256, the original key is DSA-1024)** — crypto.c has no DSA.
4. Manifest (as today: package, versionCode, minSdk) and the native ABIs (`lib/<abi>/*.so` names from the central
   directory).

Output (as built, 2026-12-13; store/README.md): the unchanged `--apk` P line
`P\t<pkg>\t<versionCode>\t<sdk37 signer sha256>\t<minSdk or -1>\t<verified lineage,>`, then `L\t<i>\t<sha256>\t<0|1>`
per certificate older than the signer (oldest first; 1 = every link from it up to the signer verified — the flag-1
lines are a tail equal to the P line's 6th field), `A\t<abi,…>` (closed list, fixed order, empty for no native code)
and `E\tverified\t<31|3|2>\t<0103|0104>`. The trusted side reads it with `apk_vparse` (apk.h), never `fdline_parse`
(whose `A` and `E` are other records). Built beyond the list above: the signature checked is the one Android ranks
best (an RSA-PSS SHA-512 record beside a PKCS#1 SHA-256 one is refused, not skipped); digest and signature records must
name the same algorithms in the same order. Our Python parser (`commercial-tools/apkinfo.py`, `cryptography`) does all
of the above and verified every signature, digest and lineage link of the 36 APKs downloaded today.

### 4.3 lord-server's decision (decision (a))

Accept only when: package = entry; SDK-37 signer ∈ `signer.current`, **or** (a rotation newer than the list) the APK's
proof-of-rotation starts with the list's whole `lineage` (compared by identity) **and** every link from that lineage's
last certificate (a `current` one) up to the signer verified; with `lineage` null (then `original` ∈ `current`), every
link from a `current` certificate up to the signer verified. A new rotation always extends from a current certificate:
never a fork from the retired `original` alone (security review M1, 2026-12-13: with `current` [B], `original` A,
`lineage` [A, B], a key X with a verified link A→X was accepted; now refused), never an unrelated certificate. A link whose algorithm lord-fdroid can't verify (WhatsApp's DSA link) counts as unverified, so an unpinned
future WhatsApp certificate is refused until the list adds it (fail closed; no DSA code needed now). Also: versionCode ≥
`version_code_floor` and ≥ the installed one (no downgrade), minSdk ≤ 37, `x86_64` in the ABIs or none, size ≤
`max_size`, not in `revoked`.

### 4.4 "SHA-256 recorded at fetch", plainly

There is no hash in the list because the files move. The trust is: **TLS to the pinned host + the pinned signer
(verified cryptographically by lord-fdroid, then again by Android) + the package + the checks above on a sealed copy.**
lord-server hashes the downloaded file (through its own fd, after lord-fetch exits) and that hash then binds every later
step (admin.c's memfd, lord-droid's re-hash) to exactly the bytes that were checked — it proves nothing about which
release they are. What that implies:

- A compromised vendor host (or its CDN) can serve any **genuinely signed** build: an older one (stopped by the floor and
  "≥ installed"), a withheld update (freeze: we can't see it), or a build only some people get. It cannot serve a build
  signed by another key.
- A stolen or misused **vendor signing key** is not stopped — the same as Google Play or F-Droid's developer-signed apps.
- Two people may install different bytes of "the same version"; LordOS can't audit what was served. The hash, host
  chain and size are logged in `installed.tsv` (and shown in the app page's details) so a person can compare.
- LordOS can react only by list update: `revoked`, a higher floor, removing the entry.

### 4.5 Install path (unchanged after the check)

`install('commercial', pkg, 0)` (0: "the latest"; X7 signature unchanged) → rule → download (§3) → hash → `--apk-verify`
→ §4.3 → `store/apk/<pkg>_<versionCode>.apk` (O_EXCL 0600) → `android-app-install <pkg> <versionCode> <size> <sha256>`
**unchanged**: root reads once into a sealed memfd, its hardening (i) runs `lord-fdroid --apk` and compares package and
versionCode (the P line's signer is not compared there, so the v3.1 issue doesn't affect root), lord-droid re-hashes,
`cmd package install -i org.lordos.store`, confirms the versionCode. Person-only (ii), as F-Droid. Android itself then
verifies the signature, refuses another signer over an installed app, refuses a downgrade.

## 5. UI

- The Android section's origin chips: **F-Droid · IzzyOnDroid · Comerciales** (`android.origin.commercial`: es
  "Comerciales", en "Commercial", pt "Comerciais"; every Store language), with its switch in the repository list
  (`setRepo('commercial', on)`). Default: question 4.
- App page: name, vendor ("Official app by {vendor}"), "Downloaded from {host}, the vendor's own server. LordOS doesn't
  host or change it." and the trademark line `t('android.comm.trademark', {name, owner})` ("{name} is a trademark of
  {owner}. LordOS is not affiliated with {owner}."), shown only when `trademark_owner` is set.
- Badges: `gms: "push"` → "Notifications need Google services"; `"required"` → "Needs Google services" (with microG
  installed: "microG may provide them", not promised). Judged from each manifest's push components and the apps'
  known behaviour (`gms_reason`); **not tested on our image** (no app in the draft is `"required"`; 4 are `"push"`:
  Proton Mail, Session, Wire, Element X).
- Version: a rule entry shows "Latest: {capture}" (display only; the real version comes from the APK); a fixed entry
  "Version known after download". Installed / Updates: as F-Droid (Update when the rule's version differs, or a fixed
  entry's headers changed).
- Icon: question 9. Summary: from the list, per language.

## 6. AGENTS.md text to add (under "Android apps in the Store")

> - **Comerciales (official vendor APKs; maintainer 2026-12-08, decisions a–f; LordOS-bridge
>   `docs/proto/store-commercial-design.md`):** a list signed with the release key
>   (`lordos.org/android/commercial-<arch>.json` + `.sig`, `kind` `lordos-android-commercial`, sequence + expiry,
>   verified in C before use) names per app the package, the pinned signer (current certificates and lineage), one
>   exact download host and path, and a closed latest-version rule (≤ 2 steps of fixed host/path + a regex of the closed
>   dialect, applied inside lord-fetch, one capture of `[A-Za-z0-9._()+-]`). **C1–C6 `FQ_ACOMM`** on the Android
>   store connector: only hosts and paths of the verified list; no redirect, except one from `github.com` release
>   downloads of the entry's pinned repo to `release-assets.githubusercontent.com` / `objects.githubusercontent.com`;
>   APK ≤ the entry's `max_size` ≤ 2 GiB, pages ≤ 1 MiB. **C7 `lord-fdroid --apk-verify`:** full v2/v3/v3.1
>   verification (RSA PKCS#1 v1.5 SHA-256/512), the SDK-36 signer, proof-of-rotation links verified, ABIs. lord-server
>   installs only when package, signer (pinned, or a verified rotation that extends the pinned lineage from a current
>   certificate, never a fork from the retired original), versionCode ≥ floor and
>   ≥ installed, minSdk and ABI pass; then the unchanged `android-app-install`. **Never:** a mirror (APKMirror, APKPure,
>   Aptoide, Uptodown, Google Play, Aurora), a URL/host/regex from JS or from a page, LordOS hosting an APK, a tokened
>   CDN redirect, code in a rule.
>
> and the existing line becomes: "**Never:** another repository or source than F-Droid, IzzyOnDroid, microG's repository (approved 2026-12-08),
> and the signed Comerciales list; an F-Droid client or a re-skin of it; an APK path or URL from JS;
> …" (the rest unchanged).

## 7. Security review checklist

1. The list: signature before parsing; `kind`, `arch`, `format`; rollback (sequence) and freeze (expires); fuzz the parser.
2. Every lord-fetch request rebuilt from the verified list by lord-server and re-checked in lord-fetch; no host/path from JS.
3. Redirects: none for `redirect: null`; for github exactly one hop to the two asset hosts; never to another host.
4. The regex matcher: bounded (n ≤ 64, pattern ≤ 400 B, body ≤ 1 MiB, step budget, no catastrophic backtracking),
   fuzzed; capture charset re-checked in lord-server; substitution can't add `/`, `%2f`, `..`, `?`, `#`.
5. `--apk-verify`: digests over the right sections, signature, key = certificate, lineage links, v3.1 selection,
   stripping refusal, one signer per SDK, sizes; fuzz corpus from the 36 evidence APKs' signing blocks (not the APKs).
6. §4.3 decision order; floor and no-downgrade; `revoked`.
7. TOCTOU: the file lord-fetch wrote is hashed by lord-server through its own fd after lord-fetch exits; that hash
   travels to admin.c (unchanged sealed-memfd path).
8. Person-only and Hands `'never'` for install/update/remove and the origin switch.
9. Privacy: one request per page/APK, no identifier; update checks only when the Store's Updates page is opened or the
   person presses Refresh (as the themes catalog), never at login.
10. The UI never shows a URL as a link to click (the host only, as text).

## 8. Tests

- C: the list parser + signature (fixtures signed with a test key; bad kind/arch/sequence/expired; fuzz).
- The rule matcher: every rule of the draft against saved page fixtures (`tests/fixtures/acomm/`, the pages of
  2026-12-08, not the APKs); dialect refusals; capture charset; `{1}` escaping.
- `--apk-verify`: unit fixtures built with apksigner-like test keys (v2, v3, v3.1 + lineage, stripped v3.1, bad digest,
  bad link, two signers for SDK 36) — generated in the test, no vendor APK in the repo; cross-checked against
  `commercial-tools/apkinfo.py` on the real APKs during development only.
- FQ_ACOMM over a plain socket (as `fdroid_fetch_test`): redirect allowed/refused, caps, headers-only `head`.
- `android_model_test.mjs`: the origin, badges, trademark line, fixed vs rule updates; the Store's headless scene.
- On the VM: install Signal (v3.1), WhatsApp (v3.1 + DSA lineage), Wire (v3 rotation), Tor Browser (plain v3) end to
  end; update over an installed older version; refuse a downgrade.

## 9. Questions for the maintainer

1. FQ_ACOMM with hosts from the signed list (recommended) or hosts compiled into C?
2. The second rule step (Proton Mail, Thunderbird, Wire, Element X) — approve, or drop those four?
3. Fixed-URL updates detected by headers (WhatsApp, Proton ×3, TeamViewer ×2, Briar, Surfshark) — OK?
4. The "Comerciales" origin on or off by default?
5. Files not linked from a vendor product page but with a vendor-published signer: Firefox (archive.mozilla.org),
   Brave and Bitwarden (their own GitHub orgs) — included on the fingerprint per (f); and Tailscale (its own package
   index, no published fingerprint). Keep?
6. Proton VPN from protonvpn.com/download/ProtonVPN.apk (same bytes as the linked GitHub asset, no GitHub exception
   needed) — OK?
7. Signers without a vendor-published fingerprint are pinned on first use at list-build time (Tor, Tailscale,
   TeamViewer, Briar, Mullvad, Vivaldi, WireGuard, Thunderbird, RustDesk, Joplin, Kiwix, Jellyfin, Wire; Session and
   NewPipe matched in the earlier research, not re-proven today) — accept?
8. AnyDesk: the APK checks out but anydesk.com refuses automated fetches; confirm the download link in a browser?
9. Icons: none (generic Android icon), or a small icon extracted from the APK into the signed list (trademark use)?
10. Trademark owners in the draft are our reading of each vendor's site (RustDesk's company in particular): confirm
    before signing.
11. Kiwix from `master.download.kiwix.org` (the origin behind kiwix's mirror redirector, answers directly), and Wikipedia
    from the folder index (not a product page): OK?
12. Orbot is left out because the vendor's `orbot-latest.apk` is a release candidate today; add it when it is stable,
    or accept the vendor's "latest" as is?
13. Exceptions C1–C8 (§3): approve each.
