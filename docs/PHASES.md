# LordBridge stages

Android comes first (the maintainer's order, 2026-12-06), then Windows. Each stage ends with something a person can use
and check on a LordOS machine. Every **LordOS hook** below is a reviewed exception: it is written only after the LordOS
maintainer approves it and it is recorded in LordOS's `AGENTS.md`. Effort is in **agent-hours** (one coding agent
working), with the wall-clock time at our usual pace of several agents in parallel.

## Status 2026-12-07

- **A5, our own image, is built and works.** TEST images (LineageOS 23.2 / Android 16, `userdebug`, test-keys,
  labelled "TEST — not for release") were built on the build host, the maintainer's PC (20 threads), in 13 rounds.
  Results: boot to `sys.boot_completed` in 32–76 s; Android's native networking (netd clamps its uid-range rules to
  the user namespace's map, no supervisor route); LordOS branding (crown boot animation, `LordOSHome`, the trimmed
  package list, the LordOS accent); each Android app as its own freeform LordOS window with LordOS frames (hwcomposer
  patches 0001–0008); copy and paste both ways; drag-resize; 10 of 10 warm boots; app icons from `LordOSIconExport`;
  no printing. Round 13 is in test: an unexplained resize to 1278x647 is being debugged. The Android 17 fork (A5
  step 2) is on hold until the maintainer gives his OK.
- **A1 is in progress** and now targets our own image instead of Waydroid's VANILLA image. **Every hook X1–X30 and
  N2–N12 was approved on 2026-12-07** (X14, Google Play: installed only on the person's decision, never hosted by us;
  the legal analysis is in `docs/legal/`, and a lawyer's review is recommended). The Android lifecycle (end of this
  file) was approved the same day.
- **New hooks S1–S7, approved 2026-12-07:** files between LordOS and Android (drops on Android windows and "Share
  with an Android app", copies kept in `~/Android/From LordOS`, Android's Share → `~/Android/Received`). The design
  is `docs/proto/android-share-dnd.md`, on branch `feat/android-share`.
- **LordOS side done (on LordOS branch `feat/android-apps-ux`, not yet in a release):** Android apps in the launcher's
  own category, the Store's Android section, squircle icons with the green A badge re-encoded through lord-media (N4,
  icons only), the loading window while Android starts; and a lord-server fix to the initial configure (a window
  maximized before it is mapped gets the work area's size).
- **A3 has a working prototype** on branch `a3/devices` (camera lent and returned through v4l2loopback, sensors over
  hwbinder; GNSS binds, an app's location fix not verified yet).

## Summary

Agent-h and wall-clock are for **what is left**, at our pace (several agents in parallel), as of 2026-12-07.

| Stage | What | LordOS hooks | Status 2026-12-07 | What's left | Agent-h left | Wall-clock left |
|---|---|---|---|---|---|---|
| **0** | repo, `lordos-bridge detect/doctor`, runtime layout | none | done | — | — | — |
| **A0 · Android spike** | stock Waydroid on a throwaway test VM; unprivileged-container proof | none | **done** (parts 1 and 2, ANDROID.md §9) | — | — | — |
| **A1 · Android MVP** | Android on x86-64 PCs from our own image (A5), own launcher, F-Droid in the Store, Google Play only on the person's decision | X1–X30, N2–N12, S1–S7: **all approved 2026-12-07** | **in progress**: launcher, WM, sound, clipboard, store and manager prototypes here; LordOS's Android apps UX on `feat/android-apps-ux` | write the approved hooks in LordOS (admin.c verbs, `lord.android.*`, `lord-droidd`, fsops entries, Settings → Android, the lifecycle, S1–S7), the `lordos-bridge-android` and image packages, F-Droid live in the Store, e2e on a test VM, Claude Security per feature | ~80 | 20–25 h over 2–3 days |
| **A2 · ARM apps** | translation profiles at install: General (libndk_translation) or Games (libhoudini), downloaded on the person's request, hash-pinned | X2 slot, X11 host, legal check | not started (manager prototype only) | the profiles against our 23.2 image, the extractor helper, the legal check | 25 | 6–8 h |
| **A8 · Own ARM translator** | LordOS's clean-room ARM64 → x86-64 translator (NativeBridge), default once it passes the compatibility bar | none new | research | everything | estimate after A1, measured | months |
| **A3 · Devices and privacy** | camera through a proxy, mic, location, sensors, per-app permissions mirror | X19–X26 (approved), X27–X28 (mic) | **prototype** on `a3/devices`: camera lend/return, sensors; GNSS binds | an app's location fix, camera preview with a GPU gralloc, the LordOS side, the per-app permission mirror | 30 | 8–10 h |
| **A4 · Raspberry Pi 5** | arm64 images, v3d GPU, 16 KB page question | kernel decision | not started | an arm64 build of our image, the page-size decision | 25+ | 8 h + kernel |
| **A5 · Own Android image** | `lordos-android`: LineageOS 23.2 (Android 16) now; Android 17 (LineageOS 24.x) later | none new | **built (TEST)**: rounds 1–13 on the build host, boots in 32–76 s, see above | round 13's resize bug, the measurements table, a release build signed with our own keys (sign.sh) and its package; the 24.x fork waits for the maintainer's OK | 15 (+ 24.x port) | 4–6 h, then ~1 h a month for security merges |
| **A6 · VM-grade isolation** | Android in a Machines-style microVM with per-app windows | QEMU display path | not needed (A0 part 2 said yes) | — | ~300 | ~2 weeks |
| **A7 · microG** | FOSS Google-services replacement, opt-in and off by default, from microG's own repository | X10+, X11+, X3+/X6+, M1–M7 and the three follow-ups: **approved 2026-12-08** (docs/proto/microg-eval.md) | **built**: image (M1, 0005, sepolicy) in round 15b; LordOS store source/job, M2, vending removal, account cleanup on `feat/microg-store`; **checked 2026-12-13** on the round-15b TEST image (gate, other key refused, check-in + push login) | a message delivered by push (needs an FCM sender), the card clicked on a desktop VM, M6 row (needs the container as a firewall app), §6 measurements | 20 | 5–7 h |
| **W1 · Wine** | `app add/run/stop`, a prefix per app, Manager app, "Open with LordBridge" | `lord.bridge.*` | not started (feasibility high) | everything | 50 | 12–15 h |
| **W2 · Versions** | `runtime install/use/remove`, per-app pins, recipes, winetricks verbs | signed catalog + downloader | runtime layout only (feasibility high) | everything else | 35 | 8–10 h |
| **W3 · Proton / games** | umu-run + GE-Proton outside Steam, DXVK/VKD3D, gamepads | none beyond W1/W2 | not started (feasibility medium-high) | everything | 45 | 10–12 h |
| **W4 · ARM64 x86** | FEX / Box64 on the Raspberry Pi 5 for x86 Linux and Wine | FEX packages | not started (feasibility medium) | everything | 40 | 10 h |
| **W5 · macOS** | Mach-O inspector; Darling for command-line tools only | none | research (GUI apps: no-go) | — | research | — |

## A0 · Android spike (prototype)

Deliverables: a page of screenshots and findings (docs/ANDROID.md, "Prototype"), a yes/no on each piece, and the
exact list of LordOS hooks. Runs only on a throwaway Proxmox test VM with LordOS test packages; stock Waydroid
from its official repository is acceptable there only to measure. Only F-Droid is installed; GApps, libhoudini and
libndk are not downloaded.

Part 2 (**done 2026-12-06, yes**: `lord-droid` boots the images to the home screen in a user-namespace container,
docs/ANDROID.md §9.2; open item: Android's BPF-based network stack, solved in our own image, A5): boot Waydroid's images in an **unprivileged** user-namespace container (`lxc.idmap` to a subuid
range, only binder and render nodes bind-mounted, no `chmod 777`, network through `pasta`). If it fails, A1 switches
to approach A6 (VM) or stops.

## A1 · Android MVP (x86-64, one Android per computer)

**Status 2026-12-07: in progress.** A1 now runs our own image (A5, LineageOS 23.2 / Android 16) instead of
Waydroid's VANILLA image (LineageOS 20 / Android 13). The launcher, WM, sound, clipboard, store and manager pieces
are prototyped in this repository; on the LordOS side the Android apps UX is on branch `feat/android-apps-ux`. Every
hook in this section (X1–X30, N2–N12) and S1–S7 was approved on 2026-12-07; each is written in LordOS and
recorded in its `AGENTS.md` as part of A1's remaining work. Left: see the summary table.

Deliverables:

1. `lord-droid` (C, in LordOS `server/src/droid/`): the root launcher started only through admin.c. Verifies the
   images against the signed list, mounts `system.img` and `vendor.img` read-only, builds the namespaces with an
   idmap, the scope `lordos-android-<uid>.scope`, seccomp, bounded capabilities, the device filter.
2. Network through `pasta`: one firewall row "Android", Monitor counters; no bridge, NAT, dnsmasq or root iptables.
3. lord-server identity: a dedicated `wp_security_context` socket (engine `lordos.android`), windows grouped per
   `waydroid.<package>` app id with the app's icon, theme frames, audio as one "Android" app (mic asks).
4. `lord-droidd`, the person's sandboxed host agent: binder only through fds handed by admin.c; list, launch,
   install-from-fd, uninstall, notifications into LordOS notifications, the GSF id for the Google flow.
5. Images: our own `lordos-android` image (A5) as a signed LordOS package; the signed catalog with Waydroid's
   images (name, size, SHA-256) and the sandboxed fetcher remain for the Google Play path only, used on the person's
   decision.
6. Store: "Android apps" live with F-Droid (signed index-v2, sandboxed parser), install/update/remove, "Installed",
   the "Add Google Play" card (off by default, person-driven, docs/ANDROID.md §4) and "Open Google Play".
7. Settings → Android: on/off, start on demand, the `~/Android` shared folder, storage, Remove Google Play, Remove
   Android (data to the Trash).
8. `lordos-bridge`: `doctor` reports binder, pasta and images; `detect app.apk` (ABIs, min SDK) feeds the Store's "will it
   run" label; `lordos-bridge android install <apk>` for the terminal.
9. Tests: launcher plan tests, admin refusal tests, binder client fuzz, F-Droid index parser tests and fuzz, a headless
   lord-server test with a fake `waydroid.*` client, e2e on a Proxmox test VM with screenshots, a Claude Security
   review per feature.

LordOS hooks (all approved by the maintainer on 2026-12-07; details in docs/ANDROID.md §6):

| # | Hook | Kind |
|---|---|---|
| X1 | admin.c `android-binder`: `modprobe binder_linux devices=binder,hwbinder,vndbinder`, nodes stay root 0600 | root action |
| X2 | admin.c `android-image-install <slot>`: image by fd, size + SHA-256 against the signed list | root action |
| X3 | admin.c `android-start` / `android-stop` (uid from the session): runs `lord-droid` with argv built in C; stop on logout | root action (2 verbs) |
| X4 | admin.c `android-binder-fds`: opens the binder nodes and hands the fds to `lord-droidd` (`admin_say_fd`) | root action |
| X5 | admin.c `android-remove`: deletes images and `/var/lib/lordos-bridge/android/<uid>` only | root action |
| X6 | `lord-droid`, a root launcher creating an unprivileged container (subuid range, scope, seccomp, device filter) | new root program |
| X7 | `lord.android.*` in lord-server: launch, install from the Store, remove, start, stop; ids checked in C | JS→program |
| X8 | `lord-droidd`: sandboxed helper allowed only `BINDER_*` ioctls on handed fds | helper with one ioctl family |
| X9 | a dedicated `wp_security_context` socket for Android, bind-mounted into the container | compositor |
| X10 | F-Droid index parser helper + signature check (own RSA verify, or a helper allowed OpenSSL) | parser + crypto |
| X11 | fetcher for `ota.waydro.id` (+ its mirror) and `f-droid.org`, fixed hosts, size caps | network path |
| X12 | `fsops_protected`: Android data, images, `waydroid.*` desktop entries; `~/Android` stays writable | deny list |
| X13 | dependencies: `passt` (already used by Machines), optionally libgbinder in `lord-droidd` only; no LXC, no Waydroid Python, no dnsmasq | dependency policy |
| X14 | the "Add Google Play" card: Google Play installed only on the person's decision, from its publisher, never hosted or shipped by us (approved 2026-12-07 after the legal analysis in `docs/legal/`; a lawyer's review is recommended before release) | product + legal decision |

Direction approved by the maintainer on 2026-12-06: approach A (Waydroid's Android images with our own `lord-droid`
launcher, not Waydroid's privileged LXC). It supersedes the 2026-11-22 "Android only as a Machines VM" decision. On
2026-12-07 the maintainer approved every hook X1–X30 and N2–N12, and our own image (A5) replaced Waydroid's images
as A1's target.

### What the prototypes added to the hook list (2026-12-06)

From `lordos-bridge android hooks` (proto/manager) and `docs/proto/store-lordos-needs.md` (proto/store). Approved
2026-12-07:

| # | Hook | Kind | Source |
|---|---|---|---|
| — | `pkg-install` of `lordos-bridge-android` through the Store's existing admin.c job (the package: `packaging/lordos-bridge-android/`, 2026-12-08; no maintainer scripts) | none new | manager |
| X2 slots | `system-vanilla`, `system-gapps`, `vendor`, `translator-general`, `translator-games`, `translator-none` | (X2) | manager |
| X5 | `android-remove data\|all`: data to the Trash first, then delete; images too for `all` | (X5) | manager |
| X8+ | `lord-droidd gsf-id`: a closed query for the Google Services Framework id (the Play flow) | (X8) | manager |
| X15 | `lord-droidx`: sandboxed helper that extracts translator files from the publisher's image (fds in, files out) | new helper | manager |
| — | open-in-default-browser for the fixed URL `https://www.google.com/android/uncertified` only | none new | manager |
| X10 | answered: the F-Droid helper links only libc and uses LordOS's own `pkg/crypto.c` RSA-PKCS#1 verify; no OpenSSL | (X10) | store |
| X11 | `lord-fetch` request `FQ_FDROID` on a new connector `lordos-net-android` (its own firewall row "Android store"); configured repository host only, no mirrors in the MVP; caps entry.jar 1 MiB, index 512 MiB, assets 8 MiB, APK 2 GiB | (X11) | store |
| X7 | `lord.android.store.*` (catalog, description, screenshots, stores, repos, refresh, asset, take) in a new `js_android.c`; `addRepo`/`removeRepo` person-only, refused while Hands injects | (X7) | store |
| X12 | `fsops_protected` += `~/.local/share/lordos/android/store/` (pinned repository keys, verified caches) | (X12) | store |
| X16 | **MVP only**: lord-server runs `/usr/bin/waydroid app install <its own cache path>` / `app remove <package>` with a fixed argv (the `waydroid` backend), a new closed "lord-server runs a program" exception like Flatpak E1; replaced by `lord-droidd` over its socket | JS→program | store |

From `proto/droid` (`lord-droid` boots the images unprivileged, docs/ANDROID.md §9.2), **approved 2026-12-07**:

| # | Hook | Kind |
|---|---|---|
| X1+ | `modprobe ip6_tables ip6table_filter ip6table_mangle ip6table_raw dummy` (fixed list, joins X1) | root action |
| X6+ | `lord-droid run` as root does only: loop devices and idmapped read-only image mounts, a private `/dev`, `/var/lib/lordos/android/<uid>/data`, uid/gid maps, cgroup delegation, nsfs bind mounts for pasta, one route rule in the container's netns | root program (X6) |
| X17 | the launcher binds **edited copies of two Android init files** over the image's: `ueventd.rc` (netlink buffer 128K instead of 16 MiB) and `bpfloader.rc` (no reboot when BPF can't load) | image modification |
| X18 | Android 13's BPF network stack (netd maps, per-app traffic stats, per-app blocking): (a) a closed root action loading the image's BPF objects into a bpffs bound into the container (untrusted ELF parsed by our loader, the kernel verifier as boundary), (b) BPF tokens with a patched image, or (c) keep the route-rule workaround (apps get network; no per-app stats or blocking inside Android). Prototype used (c); **decided:** our own image (A5), where netd clamps its uid-range rules to the user namespace's map and Android's networking works natively | decision |
| — | seccomp returns ENOSYS for `userfaultfd`; SYSLOG, SYS_MODULE, SYS_TIME kept in the container's bounding set (inside the user namespace only) | container policy (X6) |

From `proto/wm` (Android windows on lord-server, `docs/proto/wm-lordos-needs.md`), **N2–N12 approved 2026-12-07**:

| # | LordOS change | Kind |
|---|---|---|
| N1 | the UI hit test respects a toplevel's input region, so a display-sized transparent Android window stops taking clicks meant for windows under it (tested patch `docs/proto/patches/lordos-hit-input-region.patch`, `engine-test` green; being ported to 0.8.10 separately) | compositor fix |
| N2 | adopt engine `lordos.android` toplevels: real rectangle from subsurfaces + input region; frame moves/resizes become Android task moves via lord-droidd; Android's freeform caption hidden; traffic lights mapped (close → removeTask, minimize → moveTaskToBack, zoom → maximize task). Alternative: our own hwcomposer build | compositor + image |
| N3 | focus/stacking sync LordOS → Android: `wl_keyboard.enter` on every raise path, and lord-droidd calls `setFocusedTask` if the composer's own path fails (recheck on a clean boot) | compositor + agent |
| N4 | app identity from the security context: only engine `lordos.android` may use app ids `waydroid.<package>` (grammar in C); `.desktop` files and re-encoded icons written by lord-server from lord-droidd's data | compositor + deny list |
| N5 | the Dock uses hidden (`NoDisplay`) entries too for window icons and names | Dock |
| N6 | an "Android" tab or group in the launcher (`Categories=X-LordOS-Android`), every language | launcher + i18n |
| N7 | `waydroid.InputMethod` treated as a non-activating panel without a Dock entry; lord-droidd turns the soft keyboard off at first boot | compositor + agent |
| N8 | LordOS input methods into Android: an IME commit channel through lord-droidd to a small Android IME, or our own composer with text-input-v3 | agent / image |
| N9 | lord-droidd sets `persist.sys.keyboard_layout` from LordOS's layout (closed xkb → KeyCharacterMap map) | agent |
| N10 | `lord-droid` creates `/dev/input` (system:system 0775) before Android starts — **done** in `a1/audio-clipboard` (the four FIFOs are made and held open by the supervisor, docs/ANDROID.md §9.4) | launcher (X6) |
| N11 | minimize LordOS → Android: lord-droidd moves the task back; frame pacing must account for one client serving all Android windows (measure) | compositor + agent |
| N12 | one Android scale: the display the Android windows are on, shown per connector in Settings (SDK) | compositor + Settings |

From `a1/gpu` (docs/ANDROID.md §9.3): `lord-droid start --gpu renderD<n> <uid>` passes exactly one render node (never
`card*`, name checked, opened `O_NOFOLLOW` on the root side); without `--gpu`, software rendering. **Pending:** the
offscreen GPU test on the maintainer's computer (UHD 630 `renderD128`, RX 580 `renderD129`) was approved but needs
root for every step; `prototype/android/gpu-test.sh` waits for his sudo OK, and the numbers go into §9.3.

From `a3/devices` (camera lend/return, sensors and GNSS over hwbinder; `docs/proto/droid-devices.md`), **approved
2026-12-07**. Status: the camera lend/return through a dedicated v4l2loopback and the sensors (`lord-droidhal`,
ISensors) work end to end on the test VM; GNSS (IGnss) binds but no app location fix was verified yet.

| # | Hook | Kind |
|---|---|---|
| X19 | admin.c `android-camera lend\|return` (uid from the session): runs `lord-droid camera <uid> lend\|return` with argv built in C; lend checks the loopback by QUERYCAP (driver + card "LordOS Android <uid>" or the single shared "LordOS Android" + major 81), refuses one held by another person's container, `DeviceAllow` for that node only; the node is created from inside the container's mount namespace and handled only through a checked `O_PATH` fd; return resets the filter to the baseline and removes every node with that rdev from the container's `/dev`; never a host node bound, never a permission change on a host node ; a root-owned lease per loopback (`/run/lordos-android/camera-<maj>-<min>.lease`, 0600) decides who holds it, the lease and other units' `DeviceAllow` are the authority (another container's `/dev` is scanned only for the shared loopback, so another person can't deny you your own camera), every check fails closed, lend and return run under one exclusive flock; fds already open in Android can't be revoked through v4l2loopback (documented) | root action |
| X20 | v4l2loopback devices **"LordOS Android <uid>"**, one per person (or one "LordOS Android" on a single-person computer), e.g. from `lordos-studio-camera`'s conffile or its own Store item; LordOS opens them only after checking driver, card and major like `loopback_open` ; the shared device is refused when the computer has more than one person | package / module config |
| X21 | v4l2loopback's MJPEG `sizeimage` (w×h×4 → w×h×2): carry a one-line patch (own DKMS build on x86, the Pi build already from source) or upstream it, or patch the HAL in our own images (A5) | kernel module patch |
| X22 | lord-media job "android camera": the real camera's fd from lord-server (after the `camera` permission for app `android`, the "no camera" restriction, `capgate_video_open`), the loopback's fd, MJPEG out with `write()`; ioctls V4L2 class only; writes only while v4l2loopback reports a reader (Studio's hub pattern) | helper job (existing helper, new job) |
| X23 | Android as a **capture app**: the camera, sensors and location lend switches in Settings → Android are person-only and `'never'` for Hands (`CAPTURE_APPS` rules, `hands_capture_on_refused` for each switch, refused while an agent drives input); `--hands-qa` desktops never lend (capgate) | Hands / capture rules |
| X24 | capture indicator: a camera row when Android's cameraserver holds the loopback (`camera_scan_holders` already names readers by cgroup: `lordos-android-<uid>` → "Android"), a location row while Android's GNSS runs with a place lent, a "Turn off" on both that returns the device | indicator |
| X25 | **`lord-droidhal`**, a new sandboxed helper: hwbinder fd from admin.c (X4 extended to `hwbinder`), a socket to lord-server; seccomp allows only `BINDER_WRITE_READ`, `BINDER_VERSION`, `BINDER_SET_MAX_THREADS` (X8's filter), no paths, no network; parcels parsed as untrusted (parser tests + fuzz) | new helper |
| X26 | lord-server sends readings to `lord-droidhal` only while lent: accelerometer from `hw/accel.c`, ambient light from a new sysfs read (`in_illuminance_*` of an IIO light sensor, same rules as accel.c: sysfs only, no library), the lent place from `geo_lookup` of the chosen city (coarse, never a GPS or network lookup) | lord-server feature |

From `a1/audio-clipboard` (sound proxy, microphone switch, clipboard, input FIFOs; docs/ANDROID.md §9.4),
**approved 2026-12-07**:

| # | Hook | Kind |
|---|---|---|
| X27 | pwguard and the privacy indicator name a pulse client verified to live in `lordos-android-<uid>.service` the app `lordos:android` ("Android"), so "no microphone" and the indicator's Stop apply to it | compositor / privacy |
| X28 | admin.c `android-mic on\|off` (person-only) and the saved choice passed to `android-start`; the microphone is off by default | root action |
| X29 | lord-server accepts `set_selection` from a `lordos.android` client only while it has the keyboard (no background clipboard writes) | compositor |
| X30 | lord-server doesn't offer a sensitive selection (a password copied in LordOS) to `lordos.android` clients | compositor |
| — | `lord-droid` relays Android's PulseAudio connections through a filtering proxy running as the person (allowlist, own identity, default source only, no shared memory); part of X6 | root program (X6) |
| S1–S7 | files between LordOS and Android apps: drops on Android windows, "Share with an Android app", Share → LordOS (approved 2026-12-07; docs/proto/android-share-dnd.md, wire contract in its §9). Bridge side built: `lord-droid app <uid> share` / `share-targets`, `lord-droid-wm share` / `share-targets`, the supervisor's move into `~/Android/Received`, the image's LordOSShare + LordOSShareTarget | compositor, verb, image apps |

Store install and remove, **decided by the maintainer on 2026-12-08** (docs/proto/store-install-design.md, option A
with hardenings (i) and (ii); docs/ANDROID.md §4.2):

| # | Hook | Kind |
|---|---|---|
| X31 | admin.c `android-app-install <package> <versionCode> <size> <sha256>` and `android-app-remove <package>`: uid from the session, one at a time per person, the APK opened as the person from the protected store folder and copied once into a sealed memfd while hashed (the `--apk` check and pm use that same immutable copy); run `lord-droid app <uid> install <pkg> <versionCode> <size> <sha256>\|remove <pkg>` with argv built in C | root action (2 verbs) |
| X31 (i) | root re-verifies the staged APK in a sandbox before installing: size, SHA-256, then `lord-fdroid --apk` dropped to the person's uid (package and versionCode must equal the arguments) | root action |
| X31 (ii) | install / update / remove only from a real person's click: person-only, Hands `'never'` (JS and C), refused outside the dispatch of a real person's input event | JS→program |
| X10+ | `lord-fdroid --apk` (bridge `lordos-bridge-fdroid --apk`, `store/fdroid/apk.c`): the APK's package, versionCode and signer certificate SHA-256, mandatory in lord-server before any install; must equal the index's V line | parser |
| C7 (X10+) | `lord-fdroid --apk-verify` (bridge `lordos-bridge-fdroid --apk-verify`, `apk_verify`/`apk_vparse` in `store/fdroid/apk.c`; approved 2026-12-08, docs/proto/store-commercial-design.md): for the Store's commercial origin, where no index hash pins the APK: the SDK-36 signer's RSA PKCS#1 v1.5 SHA-256/512 signature and chunked content digest verified, stripping refused, proof-of-rotation, ABIs; same helper and sandbox | parser |
| X6+ | `lord-droid app <uid> install <package> <versionCode> <size>` (APK on stdin) and `app <uid> remove <package>`: `cmd package install -S <size> -i org.lordos.store` / `cmd package uninstall` in the container, fixed argv, no shell, the result confirmed from Android's package list; `busy=install` in the state file while they run; system apps and `com.android.*`, `org.lineageos.*`, `org.lordos.*` never removed | root program (X6) |

The signer and package check that was still open here is now built: `--apk` reads the APK Signing Block (v3.1 for SDK
36, then v3, then v2, with the proof-of-rotation's verified older certificates) or the v1 PKCS#7 and the binary AndroidManifest.xml in the same sandbox, and the trusted side compares all three
with the index. The image's own apps are never removable. Bridge side built on branch `feat/store-install`; to confirm
on the real image: `cmd package install -S` reading the APK from the stdin passed through `nsenter -a`, and Android
accepting `-i org.lordos.store` while no such package is installed.

The Waydroid MVP (docs/PROTOTYPE.md) uses stock Waydroid's privileged container on **test VMs only**; it needs none
of these hooks because it runs from a terminal with sudo.

## A2 · ARM apps on PCs: translation profiles

When Android is turned on, the person picks a translation profile (changeable later in Settings → Android):
**General apps** = libndk_translation (Google, from Google's official ChromeOS recovery image) or **Games** =
libhoudini (Intel; offered only once a publisher source we can pin is confirmed). Both are downloaded at the person's
request, SHA-256 pinned in our signed catalog, extracted by a sandboxed helper, installed by an X2 slot, and **never
shipped or hosted by us**. Per-app "needs ARM translation" labels from `lordos-bridge detect`. Not needed on the Raspberry
Pi. Same legal check as Google Play. Details: docs/ANDROID.md §5.1.

## A8 · LordOS's own ARM → x86-64 translator

Clean room only: no reverse engineering of libhoudini or libndk_translation (licences forbid it; it would taint our
code). We learn from QEMU user-mode TCG, AOSP's open-source Berberis (Apache-2.0), box64 and FEX-Emu designs, and
Android's public NativeBridge interface. Stages: (1) NativeBridge plug-in shell + interpreter for correctness tests;
(2) block JIT ARM64 → x86-64 with a corpus (CTS native tests, popular F-Droid apps); (3) thunks for libc, libm, GLES,
Vulkan; (4) games and general profiles; (5) the default when it passes the compatibility bar on an agreed app list.
A multi-month research project, estimated with measurements after A1 ships. Details: docs/ANDROID.md §5.2.

## A3 · Devices and privacy

**Status 2026-12-07: prototype** on branch `a3/devices`; hooks X19–X26 approved 2026-12-07. Left: an app's location
fix through GNSS, the camera preview (needs a GPU gralloc), the LordOS side of the hooks, the per-app permission mirror.

Prototype 2026-12-06 (docs/proto/droid-devices.md): the camera lent as a node of LordOS's own "LordOS Android"
v4l2loopback in Android's private `/dev` (listed, opened, evicted on return; preview needs a GPU gralloc), host-side
`ISensors@1.0` and `IGnss@1.0` HALs over hwbinder (`android/hal/droidhal.c`: sensors live in sensorservice; GNSS bound
by the framework, a fix to an app not yet verified). Hooks X19–X26, approved 2026-12-07.

Camera through a proxy with LordOS's `camera` permission (never the device node in the container), mic indicator,
location from LordOS's own provider, sensors, per-app network rules mapped to firewall rows, per-app permission mirror
in Settings → Privacy, "Open with" an Android app through a lent copy of the file.

## A4 · Raspberry Pi 5 / arm64

arm64 images (no translation), v3d GPU, and the page size: LordOS's Pi kernel uses 16 KB pages, Android 13 expects 4 KB.

## A5 · Newer Android: our own image (`lordos-android`)

**Built (TEST), 2026-12-07** (docs/ANDROID-IMAGE.md, `image/lordos-android/`). LineageOS 23.2 (Android 16) with
Waydroid's `dev/lineage-23.2` tree and our patches, `userdebug` with test-keys, built in 13 rounds on the build host
(decided: the maintainer's PC, 20 threads, under the limits of docs/ANDROID-IMAGE.md §5). What works:

- boot to `sys.boot_completed` in 32–76 s, 10 of 10 warm boots;
- Android's native networking: netd clamps its uid-range rules to the user namespace's map (no supervisor route);
- LordOS branding: crown boot animation, `LordOSHome` (no setup wizard), the trimmed package list, the LordOS accent;
- each Android app as its own freeform LordOS window with LordOS frames, through hwcomposer patches 0001–0008
  (roundtrips on a private queue, snapshot blit bounds, framed normal-size task cards, clipboard locked per offer,
  each task card its task's size, task HAL 1.2 `resizeTask` from the host, trampoline activities fitted, the first
  click delivered, no configure wait under the lock);
- copy and paste both ways, drag-resize of Android windows;
- app icons written by `LordOSIconExport` for the launcher; no printing (print stack removed).

Left: round 13 is in test (an unexplained resize to 1278x647 is being debugged); fill the measurements table
(docs/ANDROID-IMAGE.md §4); a release build signed with our own keys through `sign.sh` and its `lordos-android-image`
package. The monthly security merge is a standing cost (about 1 h a month at our pace).

**Android 17 (LineageOS 24.0): port in progress** (branch `image/lineage-24`, docs/ANDROID-IMAGE.md §11). Waydroid has no
lineage-24 line, so its 23.2 patches are rebased onto LineageOS 24.0 in our fork `lordbasex/android_vendor_waydroid`
(`lordos/lineage-24.0`, crediting WayDroid-ATV's Android 17 work); our own patches are in `patches/lineage-24.0/`. The
host-kernel check found no blocker for Debian's 6.12. The TEST image (build 14, 2026-12-13) passes every boot-check on
its own test VM, fresh and warm, with the same cases as 23.2: network, LordOS windows for F-Droid, Level, NewPipe and
VLC, the Store install chain, the busy-compositor, freezer and SystemUI cases, and the locale. Five Android 17 changes
needed new patches (legacy gralloc, the Connectivity ring buffers and Tethering kernel stats without BPF, the task HAL's
transaction codes, client surfaces). QA on LordOS continues; 23.2 stays the main image until that pass ends.

## A6 · VM-grade isolation

Android in a Machines-style microVM; per-app windows need a Wayland proxy over vsock or a QEMU with rutabaga
cross-domain (not in Debian 13's QEMU). The fallback if A0 part 2 said no; it said yes, so A6 is not planned.

## A7 · microG

Apache-2.0 replacement for Google services (push, maps, location API; not banking, Wallet, DRM or anti-cheat), offered
as an opt-in, off by default (approved by the maintainer 2026-12-08: extensions X10+, X11+, X3+/X6+ and exceptions
M1–M7 of docs/proto/microg-eval.md §5; the earlier "none new" in the table was wrong). It needs one image patch (M1):
LineageOS's built-in spoofing for microG works only on debuggable builds, ours gates it on `ro.lordos.microg`, which
lord-droid writes on every start (1 only with the person's saved choice, else 0).

1. M1 on a TEST image first: the property as lord-droid wrote it, its label, that no app uid can change it, then the
   patched framework: spoofing for microG's two packages with the gate on, refused with it off, never for GsfProxy
   (microG's key, not on the allowlist). `boot-check.sh --microg --microg-check yes|no` with microG's APKs and
   `tests/microg/SigProbe.java` built with d8 next to the images.
2. The store: microG's repository as a source (pinned `9BD06727…D14165`, only gms and vending), its hosts, the source
   binding (M2) and the signer special case (index-v2's `signer` lists Google's certificate for those two).
3. LordOS: admin.c `android-microg on|off` (M7), the card (M4), the background reason (M5), the network row (M6, needs
   Android's container as a firewall app), Google Play exclusion (M3, with X14).
4. e2e: push arriving with Android in the background, a Maps app, microG's Self-Check, removal leaving nothing; §6
   measurements; Claude Security on the patch and the verb.

## W1 · Wine (the first Windows stage)

1. `lordos-bridge app add <file.exe>` → an app id, a prefix in `prefixes/<id>`, the engine and version, the icon from the
   PE's resources (parsed like `detect`, in a sandbox).
2. `lordos-bridge app run <id>` → `posix_spawn` of wine with a fixed argv, `WINEPREFIX` set, in scope
   `lordos-bridge-<id>.scope` (its firewall row), Landlock limited to its prefix and the folders the person allowed.
3. LordOS: `lord.bridge.*` in lord-server (closed, checked), the Manager app, a `.desktop` per app so the Dock, Search
   and session restore treat it like any Linux app. Debian's `wine` from the Store.
4. Checks: Notepad++, 7-Zip, a .NET program, an MSI installer; logs redacted; uninstall leaves nothing.

Hook: `lord.bridge.*` runs `/usr/lib/lordos/bin/lordos-bridge` with fixed verbs (detect an fd, run/stop an app id, list
runtimes), arguments checked in C, no shell.

## W2–W5

- **W2 · Versions**: signed catalog of engine builds (SHA-256 each) and a sandboxed downloader into the home folder
  (a new network path, a hook). See docs/RUNTIMES.md.
- **W3 · Proton**: umu-run + GE-Proton outside Steam; Steam's own Proton games need nothing from LordBridge.
- **W4 · ARM64**: FEX / Box64 on the Raspberry Pi 5.
- **W5 · macOS**: research only; Darling runs command-line Mach-O, not GUI apps.

## Android lifecycle (approved by the maintainer 2026-12-07, stage 1)

- **On demand:** Android starts only when the person opens an Android app (Dock, launcher, search) or installs one from the Store; with no Android app used, the subsystem never starts.
- **First start feedback:** the app's Dock icon bounces and a "Starting Android…" notice shows until the first window appears.
- **Idle:** when the last Android window closes, the container is frozen (cgroup freezer: memory kept, no CPU) so reopening is instant; after N minutes idle (default 10, configurable) it is stopped and its memory freed.
- **Share exception:** a share the person started (Files' "Share with an Android app" sheet open, its pick being sent) keeps Android from being frozen, at most 10 minutes per hold, and thaws a paused Android; it never starts a stopped one (LordOS QA Round 15, SH-3).
- **Background exception:** per app "Keep Android running in the background" (for notifications); then Android stays running at low priority.
- **Visibility:** a menu-bar item while Android runs (with "Stop Android"), and an "Android" row in Monitor with its usage.
- **Stops** on logout; under memory pressure LordOS's memory protection limits Android before the desktop.
