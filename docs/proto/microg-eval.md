# microG as an optional add-on for `lordos-android` (evaluation, stage A7)

Status 2026-12-08 (later the same day): **approved** by the maintainer as an opt-in, off by default, exactly as §5
proposes (X10+, X11+, X3+/X6+, M1–M7); being built on `feat/microg` (docs/PHASES.md A7). One refinement of P2 (§2.4):
when `ro.lordos.microg` is present it decides on every build type (so TEST userdebug images behave like release ones and
the off case is testable); without it upstream's debuggable rule stays. lord-droid writes the key on every start (0 or
1). The hosts of §1/M6, read from GmsCore v0.3.18.252432: `mtalk.google.com` (push, 5228/443),
`android.clients.google.com` (check-in, registration), `android.googleapis.com` and `accounts.google.com` (account);
check-in and push are off in microG until the person turns them on in microG's settings.

Original status: **research only.** Nothing here is built, installed or approved. Every hook in §5 is a proposal
for the maintainer's review. Base: our own image (LineageOS 23.2 / Android 16, x86_64, docs/ANDROID-IMAGE.md) in the
`lord-droid` container (docs/ANDROID.md). Sources are primary (LineageOS source and Gerrit, microG's GitHub and
F-Droid repository, Google's Play Integrity documentation) and are listed in §8. What was measured here is marked
as measured; everything else is marked as not measured.

**Summary.** microG works on our base with one image patch, not none: LineageOS 23.2's built-in spoofing for microG
is turned on only in debuggable builds (`userdebug`/`eng`), and our release image is `user`. The useful payoff is
push notifications (FCM) for apps that depend on them, plus maps and location APIs. Play Integrity gives nothing
usable in our container: banking, wallet, DRM and anti-cheat apps stay out, as with the GAPPS path. Recommended shape:
off by default; the person installs microG as normal apps from microG's own signed F-Droid repository (pinned key),
nothing shipped in our image except a small, opt-in-gated framework patch. It needs 7 new approvals and 3 extensions
of approved hooks (§5). PHASES.md's A7 row says "none new"; that is not right and should be corrected when this is
approved.

## 1. What microG would give us

microG Services (`com.google.android.gms`, Apache-2.0) re-implements parts of Google Play services; microG Companion
(`com.android.vending`) stands in for the Play Store package that some apps and libraries look for (what it
implements was not reviewed here). Apps built
against Google's client libraries call these package names and check their signature, which is why spoofing is
needed (§2).

| Area | With microG | Notes for LordOS |
|---|---|---|
| **Push (FCM / GCM)** | Works. microG lists Firebase Cloud Messaging as complete (Implementation Status). It keeps one connection to Google's push servers and wakes apps. | The main reason to offer it: apps that rely on FCM for notifications (many messaging and social apps; which ones exactly was not verified here) get them. **Push only arrives while the Android container runs**: with LordOS stopping Android on demand, push depends on the "Keep Android running in the background" exception (PHASES.md, background section). Notifications then reach LordOS through the existing notification path. |
| **Device registration** | Push through Google's servers implies registering this device with Google. Whether microG does a device check-in with no Google account, and to which hosts, was **not verified here** (read microG's source before writing the card). | Must be said on the card once verified. |
| **Google account sign-in** | "Partial" in microG's status; account auth works for many apps, Firebase Auth's GoogleSignIn/FirebaseUI does not. Signing in is optional. | §3.3. |
| **Location** | Fused location provider complete. LineageOS 23.2 lets the framework bind microG's location services even as a non-system app, when it carries the microG fake signature (`CurrentUserServiceSupplier`, same upstream feature). Network location sources are configured in microG's own settings. | In a PC container there is no GPS and no cell radio; whether Wi-Fi scan results reach Android in our container was not checked. Expect coarse or no location. Not measured. |
| **Maps API** | Maps v2 via the Mapbox build: "mostly" complete; v1 complete. | Apps that embed Google Maps get a working map view instead of failing (tile source not verified here). |
| **Play Integrity / SafetyNet** | "Mostly implemented, not crashing" in microG's status; device attestation runs Google's own DroidGuard code, which Google sends at run time. | **Does not help us in practice.** Google's verdict definitions: on Android 13+, `MEETS_DEVICE_INTEGRITY` needs hardware-backed proof of a locked bootloader and a certified image; even the optional `MEETS_BASIC_INTEGRITY` needs an attestation root provided by Google, and is returned only to Play-licensed apps. A container on a PC has neither. In /e/ community threads a user notes that passing Play Integrity is not a goal of microG (secondary source). **Banking, Google Wallet, Netflix-class DRM and anti-cheat games that check device integrity will not work.** Same honesty line as the Google Play card. Whether DroidGuard is off by default in microG's settings was not verified; we would keep it off. |
| **Wear, Fitness, Auto, Nearby, Geofencing, in-app updates** | "None" in microG's status. | Not offered. |
| **Exposure notifications, Cast (partial)** | Present. | Irrelevant here. |

## 2. Signature spoofing on LineageOS 23.2

### 2.1 What upstream has (read in our pinned 23.2 tree and on Gerrit)

LineageOS carries "Allow signature spoofing for microG Companion/Services"
(Change-Id `I8fc82ed266a2cc59636b662c7ea7e29c94f509b5`, authors luk1337 and Jonathan Klee). Gerrit shows it merged
on 18.1, 19.1, 20.0 and 21.0 on 2024-02-25, 22.0 on 2024-10-26, 22.2 on 2025-03-27, 23.1 on 2025-12-27,
**23.2 on 2026-01-14** and 24.0 on 2026-09-09. On 23.2 it is in `frameworks/base` at our pinned revision
(`ComputerEngine.isMicrogSigned` / `generateFakeSignature`, `AppsFilterImpl`, `CurrentUserServiceSupplier`); on
24.0 it moved to `core/java/com/android/internal/content/MicrogUtils.java` with the same rules, so any patch of ours
must be ported at the 24.x move.

The rules, all of which must hold:

1. the build is debuggable: `isDebuggable()` is a JNI function returning true only when compiled with
   `-DANDROID_DEBUGGABLE` (`product_variables.debuggable` in `services/core/jni/Android.bp`), i.e. `userdebug`/`eng`;
2. the package name is exactly `com.google.android.gms` or `com.android.vending`;
3. the package's real signing certificate is exactly microG's ("NOGAPPS Project", SHA-256
   `9bd06727e62796c0130eb6dab39b73157451582cbd138e86c468acc395d14165`, hard-coded);
4. the app's `fake-signature` meta-data equals the hard-coded Google certificate (SHA-256
   `f0fd6c5b410f25cb25c3b53346c8972fae30f8ee7411df910480ad6b2d60db83`). Only that one certificate can be faked.

Then `PackageInfo.signatures`/`signingInfo` report the Google certificate to every app, the two packages may be
force-queryable, and the location framework accepts microG's providers even when not a system app. No permission,
no user prompt, no system-app requirement. Nothing else can spoof anything.

### 2.2 What this means for us

- **TEST images (`userdebug`)**: spoofing already works today with no change. That is also why our TEST images are
  not a valid proxy for release behaviour here.
- **Release images (`user`, build.sh `lunch …-user`)**: rule 1 fails, **spoofing is off**, microG installs but apps
  don't see it as Play services. **We need an image patch.** There is no runtime switch upstream.

### 2.3 How lineage-for-microG does it

lineageos4microg's builder (`docker-lineage-cicd`, Dockerfile at commit `97e8aecb`, 2026-11-22):

- `SIGNATURE_SPOOFING="no"` by default: the comment says LineageOS 18.1–21.0 and up have built-in spoofing for
  microG and custom patches are not required (older options "yes"/"restricted" remain for old branches);
- `BUILD_TYPE="userdebug"` as the builder's default (their published builds were not checked), which is what makes
  the built-in spoofing work;
- `USER_BUILD_SPOOFING="no"` by default; when "yes" it applies `android_frameworks_base-user_build.patch`
  (Rasmus Moorats, 2024-04-09): it **deletes the `isDebuggable()` check** and nothing else;
- microG ships **inside the image** from `android_vendor_partner_gms`: GmsCore as a `/product` **priv-app**, with
  `privapp-permissions-com.google.android.gms.xml` (DUMP, INSTALL_LOCATION_PROVIDER, LOCATION_HARDWARE,
  UPDATE_APP_OPS_STATS, INTERACT_ACROSS_USERS, START_ACTIVITIES_FROM_BACKGROUND, CHANGE_DEVICE_IDLE_TEMP_WHITELIST,
  …), default permissions, and a sysconfig that puts it in the power-save and data-saver allowlists.

### 2.4 Options for our patch

| Option | What | For | Against |
|---|---|---|---|
| P1 | lineage-for-microG's patch: drop `isDebuggable()` | upstream-tested, 4 lines | spoofing for microG's key is always live in every LordOS image, even for people who never opt in |
| **P2 (recommended)** | replace `isDebuggable()` with "debuggable **or** `ro.lordos.microg` is true"; `lord-droid` writes `ro.lordos.microg=1` into `/vendor/waydroid.prop` only when the person opted in | spoofing stays dead unless the person asked; rules 2–4 unchanged | ours to carry and port (24.x `MicrogUtils`); the property needs a `property_contexts` entry readable by system_server, and the read must happen in a place that is allowed early in boot. **To verify on a TEST build** before it is a design: whether a `ro.*` property from `waydroid.prop` is accepted at that point and with what SELinux label |
| P3 | build release images as `userdebug` | no patch | out of the question: a debuggable release image (adb root, debug properties) |

P2 keeps the package allowlist and the exact real-certificate match: the patch only widens *when* the upstream rule
applies, never *what* it accepts.

## 3. Licence, trademarks, Google account

### 3.1 Licence

microG GmsCore (including the Companion, now built from the same repository) is Apache-2.0 (GitHub licence
metadata and README). Redistribution is allowed with the licence and NOTICE kept. The licence is not the obstacle.

### 3.2 Shipping it vs. letting the person fetch it

| | We ship microG in the image or our APT/catalog | The person installs it from microG's repo (recommended) |
|---|---|---|
| Licence | allowed (Apache-2.0 obligations on us) | none on us |
| Trademarks | microG installs under Google's package names and imitates Google's API surface, and presents a Google certificate; when we distribute it, we become a distributor of software that impersonates Google's package identity. Projects that ship it (CalyxOS, /e/OS, iodéOS, lineage-for-microG) have done so for years without a known takedown, but that is not a licence. Apache-2.0 §6 grants no trademark rights. | the same software, but installed on the person's decision from its publisher, the posture already approved for Google Play (X14) and translators |
| Updates and security fixes | ours to track and ship (microG had "several vulnerabilities, including high-severity ones" fixed in 0.3.17, Sept 2026) | microG's own repo; our catalog only pins the key |
| Image size | +~113 MB in every image | 0 in the image |

Our UI must not use Google's marks beyond plain factual reference ("works with apps that need Google Play
services"), must name microG as a third-party project, and say it is not made by or affiliated with Google or
LordOS. The questions in `docs/legal/google-play-notice.md` §"Questions for the lawyer" should get one more:
"may LordOS offer an opt-in card that installs microG from its publisher, and what wording is safe?".

### 3.3 Google account

Optional. microG can sign in a Google account so apps can use Google sign-in. The person's credentials go to Google
through microG's login flow. Signing a Google account into a non-certified device through an unofficial client may
be against Google's terms, and Google can flag or lock accounts it finds suspicious; reports of this exist but no
rate is published. The card says: push works without an account; signing in is your choice and your risk with Google.
microG and Google Play (X14) are **mutually exclusive**: both claim `com.google.android.gms` and
`com.android.vending`.

## 4. Security

### 4.1 What runs with what privilege

In the recommended shape, microG runs as **two normal user apps** in the Android container. Android denies their
signature/privileged permissions (DUMP, INSTALL_LOCATION_PROVIDER, UPDATE_APP_OPS_STATS, INTERACT_ACROSS_USERS,
LOCATION_HARDWARE, START_ACTIVITIES_FROM_BACKGROUND, CHANGE_DEVICE_IDLE_TEMP_WHITELIST: all requested in its manifest,
read from the repo's index-v2) because it is not a priv-app. What it still gets is **trust**: every app that talks to
"Google Play services" talks to microG, so it sees FCM tokens and push payloads (the content of end-to-end-encrypted
apps stays encrypted), Google account tokens if the person signs in, and location requests. Running-time permissions
(location, notifications, battery-optimisation exemption) are granted by the person in Android's dialogs or microG's
Self-Check, not by us.

On the host, nothing new runs with privilege: no root action touches microG, and the APKs pass only through the
paths already reviewed for F-Droid apps (signed index, SHA-256 per file, `lord-droidd` install by fd).

Not as priv-app is a deliberate cost: battery allowlisting and some background starts are weaker; push may be
delayed by Doze. Measure before considering a priv-app variant (that would be a new image slot or overlay, and
redistribution, §3.2).

### 4.2 Update channel and keys (verified)

- microG's F-Droid repository: `https://microg.org/fdroid/repo` (the index says its address is
  `https://repo.microg.org/fdroid/repo`), fingerprint `9BD06727…D14165`. It serves `entry.jar`, `index-v1.jar` and
  `index-v2.json` (all dated 2026-11-12), so our X10 index-v2 adapter can read it.
- `entry.jar` is signed by `NOGAPPS.RSA`, certificate "C=DE, O=NOGAPPS Project", SHA-256 `9bd06727…d14165`
  (checked here with openssl).
- The Companion APK `com.android.vending-84022636.apk` (downloaded for inspection only) carries the **same**
  certificate in both its v1 `CERT.RSA` and its v2 signing block (both extracted and hashed here). GmsCore's APK
  (108 MB) was not downloaded; its file SHA-256 is pinned by the signed index
  (`1094fa60…f382` for 252432036). The GitHub release assets also carry `.asc` OpenPGP signatures (not checked).
- **One key signs the repository index and the APKs**, and it is the same certificate LineageOS hard-codes
  (§2.1, rule 3). A stolen microG key would let an attacker ship a "microG" that every app trusts as Play services,
  on every LineageOS-based system; that risk exists for every microG user, and our pin does not reduce it.
- **Observed quirk:** index-v2's `manifest.signer.sha256` for `com.google.android.gms` and `com.android.vending` is
  `f0fd6c5b…db83`, the *Google* certificate that microG fakes, not the real `9bd0…` certificate in the APK
  (GsfProxy's entry shows `9bd0…`). We did not establish why. Consequence: the still-open store item "check that the
  APK's own signer matches the index" (PHASES.md, A1) would refuse both packages. For these two names the check must
  compare the APK's real signer with the pinned `9bd0…`, never with the index's `signer` field.

### 4.3 Attack surface added

- Android side: a large app (~108 MB, Kotlin/Java plus native libraries) holding a persistent TLS connection to
  Google's push servers and parsing Google's protocol buffers; microG fixed high-severity bugs in 2026 (0.3.17). If
  the person enables device attestation, Google's DroidGuard bytecode executes inside microG's process. All of it is
  inside the container, behind the container's namespaces, seccomp and device filter.
- Framework patch (P2): widens when an existing rule applies; the rule still demands microG's exact certificate.
  Review point: the property must be settable only by `lord-droid`'s prop file, never by an app (`ro.` semantics +
  SELinux label).
- Host side: one more fixed host for the existing fetcher; the existing index-v2 parser on one more repository.
  No new parser. New root code: one closed admin.c verb that saves the choice (M7), the same shape as X28.

## 5. How it fits LordOS (hooks to approve)

Product shape: **off by default.** A card **"microG (push notifications without Google Play)"** in Store → Android
apps and in Settings → Android, beside "Add Google Play", with the honest list from §1 (works: push, maps, location
API; doesn't: banking/wallet/DRM/anti-cheat; contacts Google for push; optional Google account). Turning it on:
install both packages from microG's repo, set the flag, restart Android. Turning it off: remove both packages, clear
the flag, restart Android. Updates arrive like any F-Droid-source app in the Store, from the pinned repo only.

### 5.1 Extensions of approved hooks

| # | Extends | What |
|---|---|---|
| X10+ | X10 (F-Droid index adapter) | microG's repo as a built-in source with the pinned fingerprint `9BD06727…D14165`, listed in our signed catalog; shows only `com.google.android.gms` and `com.android.vending` (GsfProxy is for old Android and not needed) |
| X11+ | X11 (fetcher, fixed hosts) | add `microg.org` and `repo.microg.org`, same size caps (GmsCore ~109 MB) |
| X3+/X6+ | X3 `android-start`, X6 `lord-droid` | `android-start` passes the saved microG choice (`--microg`, as it passes X28's microphone choice); `lord-droid` writes `ro.lordos.microg=1` into `waydroid.prop` only then |

### 5.2 New exceptions

| # | Hook | Kind |
|---|---|---|
| M1 | Image patch in `frameworks/base` (P2, §2.4): microG spoofing in `user` builds only when `ro.lordos.microg` is true, plus its `property_contexts`/sepolicy entry; upstream rules 2–4 unchanged; ported to `MicrogUtils` for 24.x | image change to a security rule |
| M2 | Source binding: the package names `com.google.android.gms` and `com.android.vending` are installable only from the microG source; refused from F-Droid, IzzyOnDroid, any added repo and `lordos-bridge android install`; checked in C. Trust chain: the index signed by the pinned key, then the file's SHA-256 from that index; on the device, framework rule 3 (§2.1) is the certificate check (a wrongly signed APK installs but is never trusted as Play services). No host-side APK signer check is added for this; when the store's still-open signing-block reader lands (its own review), it must apply the §4.2 special case for these two names | install policy |
| M3 | Mutual exclusion with Google Play (X14): the microG card is refused while the GAPPS image is active and vice versa; switching removes the other side first (X14's flow already wipes Android data) | product rule |
| M4 | The microG card and its notice (es/en/pt), off by default, person-only (not Hands-drivable, like X14), with the §3 wording; removal in Settings → Android | product + legal |
| M5 | microG as a supported reason for "Keep Android running in the background" (push), with the battery/RAM cost shown | product rule on an approved-in-principle item |
| M6 | microG's network traffic to Google (hosts to be listed from microG's source; not verified here) from the container: a row in the firewall/network view naming it, no host-side proxying | network visibility |
| M7 | admin.c `android-microg on\|off` (person-only, uid from the session): saves the choice root-side for X3+; it takes effect at the next `android-start` (a read-only property is read at boot); off by default. Same shape as X28 `android-mic`. The choice must not be writable by the person's session directly, because it switches on a signature-trust rule | root action |

Not proposed: shipping microG in the image or our repositories; a priv-app slot; lord-droidd verbs that grant
microG's permissions automatically; DroidGuard on by our choice.

## 6. Size, memory, boot

Measured (download only, from the GitHub release and the repo index, 2026-12-08):

| Item | Size |
|---|---|
| `com.google.android.gms-252432036.apk` (0.3.18.252432, 2026-11-12) | 108,520,063 B (~103.5 MiB); native libraries for arm64-v8a, armeabi-v7a, x86, x86_64 in one APK |
| `com.android.vending-84022636.apk` | 4,212,484 B |
| Added to the `lordos-android` image | 0 (option P2 adds only a few lines of Java and one property context) |

**Not measured:** installed size (APK in `/data/app` plus dexopt output), RAM and boot cost. Plan, with the exact
method of docs/ANDROID-IMAGE.md §4.1 on the same test VM: a TEST image (where spoofing already works), three warm
boots each with and without microG installed (and with push registered for one app): time to
`sys.boot_completed`, the service cgroup's `memory.current` 60 s after boot, `dumpsys meminfo` PSS of microG's
processes, `du` of its `/data/app` and `/data/data`; then the same with "keep running in the background" for an hour
to see the idle cost of the push connection. microG starts after `BOOT_COMPLETED`, so it should not delay
`sys.boot_completed` itself; that too is to be measured, not assumed.

## 7. Recommendation

Go, as an opt-in card, in this order once approved: (1) M1 on a TEST build first, proving the property gate and that
a `user` build spoofs only with it set; (2) X10+/X11+/M2 in the store;
(3) measurements of §6; (4) M3–M7 and the card; (5) e2e: WhatsApp-class push arriving with Android in the
background, a Maps-using app, microG Self-Check green, then removal leaving nothing; Claude Security on the patch and
the store changes. Estimate at our pace: about 5–7 h after approval, plus the legal question of §3.2. Keep the
expectation clear everywhere: microG brings notifications and maps, not banking.

## 8. Sources

- LineageOS Gerrit, Change-Id `I8fc82ed266a2cc59636b662c7ea7e29c94f509b5` (branches and merge dates above):
  https://review.lineageos.org/q/I8fc82ed266a2cc59636b662c7ea7e29c94f509b5
- LineageOS `android_frameworks_base`, lineage-23.2, commit `23c0a5c` "Allow signature spoofing for microG
  Companion/Services": https://github.com/LineageOS/android_frameworks_base/commit/23c0a5c ; read in our pinned tree
  at `9267ac4a5` (`ComputerEngine.java`, `AppsFilterImpl.java`, `CurrentUserServiceSupplier.java`,
  `services/core/jni/com_android_server_pm_ComputerEngine.cpp`, `services/core/jni/Android.bp`) and lineage-24.0
  (`MicrogUtils.java`).
- lineageos4microg `docker-lineage-cicd` (Dockerfile, `src/legacy-build.sh`,
  `src/signature_spoofing_patches/android_frameworks_base-user_build.patch`):
  https://github.com/lineageos4microg/docker-lineage-cicd ; `android_vendor_partner_gms` (GmsCore priv-app,
  privapp permissions, sysconfig): https://github.com/lineageos4microg/android_vendor_partner_gms
- microG GmsCore: releases https://github.com/microg/GmsCore/releases (v0.3.18.252432, 2026-11-12; v0.3.17, 2026-09-29
  with the security fixes); wiki pages Downloads, Signature Spoofing, Implementation Status:
  https://github.com/microg/GmsCore/wiki ; licence Apache-2.0 (repository metadata and README).
- microG F-Droid repository: https://microg.org/fdroid/repo (`entry.jar`, `index-v2.json`), fingerprint from the
  Downloads wiki page, verified against `entry.jar` and a downloaded Companion APK.
- Google, Play Integrity verdicts: https://developer.android.com/google/play/integrity/verdicts
- Community reports on microG and Play Integrity (secondary, for context only): /e/ community forum threads on
  attestation failures; Android Authority on UnifiedAttestation.
