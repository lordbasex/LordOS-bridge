# LordBridge stages

Android comes first (the maintainer's order, 2026-12-06), then Windows. Each stage ends with something a person can use
and check on a LordOS machine. Every **LordOS hook** below is a reviewed exception: it is written only after the LordOS
maintainer approves it and it is recorded in LordOS's `AGENTS.md`. Effort is in **agent-hours** (one coding agent
working), with the wall-clock time at our usual pace of several agents in parallel.

## Summary

| Stage | What | LordOS hooks | Feasibility | Agent-h | Wall-clock |
|---|---|---|---|---|---|
| **0** | repo, `lordos-bridge detect/doctor`, runtime layout | none | done | — | — |
| **A0 · Android spike** | stock Waydroid on a throwaway test VM: windows on lord-server, GPU, input, clipboard, audio; unprivileged-container proof | none | **done (part 1), see ANDROID.md** | 15 | 6 h |
| **A1 · Android MVP** | Android 13 on x86-64 PCs, own launcher, F-Droid in the Store, guided Google Play | X1–X14 | medium | ~140 | 30–40 h over 3–4 days |
| **A2 · ARM apps** | translation profiles at install: General (libndk_translation) or Games (libhoudini), downloaded on the person's request, hash-pinned | X2 slot, X11 host, legal check | medium | 25 | 6–8 h |
| **A8 · Own ARM translator** | LordOS's clean-room ARM64 → x86-64 translator (NativeBridge), default once it passes the compatibility bar | none new | research | estimate after A1, measured | months |
| **A3 · Devices and privacy** | camera through a proxy, mic, location, sensors, per-app permissions mirror | camera proxy, location provider | medium | 45 | 10–12 h |
| **A4 · Raspberry Pi 5** | arm64 images, v3d GPU, 16 KB page question | kernel decision | medium-low | 25+ | 8 h + kernel |
| **A5 · Own Android image** | `lordos-android`: Android 17 (LineageOS 24.x) via 23.2, our own signing; recipe written, not built (needs a build host and a signing-machine decision) | none new | medium | 30 + build host / ongoing | — |
| **A6 · VM-grade isolation** | Android in a Machines-style microVM with per-app windows | QEMU display path | low-medium | ~300 | ~2 weeks |
| **A7 · microG** | FOSS Google-services replacement | none new | medium | 20 | 5 h |
| **W1 · Wine** | `app add/run/stop`, a prefix per app, Manager app, "Open with LordBridge" | `lord.bridge.*` | **high** | 50 | 12–15 h |
| **W2 · Versions** | `runtime install/use/remove`, per-app pins, recipes, winetricks verbs | signed catalog + downloader | **high** | 35 | 8–10 h |
| **W3 · Proton / games** | umu-run + GE-Proton outside Steam, DXVK/VKD3D, gamepads | none beyond W1/W2 | medium-high | 45 | 10–12 h |
| **W4 · ARM64 x86** | FEX / Box64 on the Raspberry Pi 5 for x86 Linux and Wine | FEX packages | medium | 40 | 10 h |
| **W5 · macOS** | Mach-O inspector; Darling for command-line tools only | none | low (GUI apps: no-go) | research | — |

## A0 · Android spike (prototype)

Deliverables: a page of screenshots and findings (docs/ANDROID.md, "Prototype"), a yes/no on each piece, and the
exact list of LordOS hooks. Runs only on a throwaway Proxmox test VM with LordOS test packages; stock Waydroid
from its official repository is acceptable there only to measure. Only F-Droid is installed; GApps, libhoudini and
libndk are not downloaded.

Part 2 (**done 2026-12-06, yes**: `lord-droid` boots the images to the home screen in a user-namespace container,
docs/ANDROID.md §9.2; open item: Android's BPF-based network stack): boot Waydroid's images in an **unprivileged** user-namespace container (`lxc.idmap` to a subuid
range, only binder and render nodes bind-mounted, no `chmod 777`, network through `pasta`). If it fails, A1 switches
to approach A6 (VM) or stops.

## A1 · Android MVP (x86-64, Android 13, one Android per computer)

Deliverables:

1. `lord-droid` (C, in LordOS `server/src/droid/`): the root launcher started only through admin.c. Verifies the
   images against the signed list, mounts `system.img` and `vendor.img` read-only, builds the namespaces with an
   idmap, the scope `lordos-android-<uid>.scope`, seccomp, bounded capabilities, the device filter.
2. Network through `pasta`: one firewall row "Android", Monitor counters; no bridge, NAT, dnsmasq or root iptables.
3. lord-server identity: a dedicated `wp_security_context` socket (engine `lordos.android`), windows grouped per
   `waydroid.<package>` app id with the app's icon, theme frames, audio as one "Android" app (mic asks).
4. `lord-droidd`, the person's sandboxed host agent: binder only through fds handed by admin.c; list, launch,
   install-from-fd, uninstall, notifications into LordOS notifications, the GSF id for the Google flow.
5. Images: signed catalog with Waydroid's VANILLA and GAPPS x86_64 images (name, size, SHA-256), sandboxed fetcher.
6. Store: "Android apps" live with F-Droid (signed index-v2, sandboxed parser), install/update/remove, "Installed",
   the "Add Google Play" card (off by default, person-driven, docs/ANDROID.md §4) and "Open Google Play".
7. Settings → Android: on/off, start on demand, the `~/Android` shared folder, storage, Remove Google Play, Remove
   Android (data to the Trash).
8. `lordos-bridge`: `doctor` reports binder, pasta and images; `detect app.apk` (ABIs, min SDK) feeds the Store's "will it
   run" label; `lordos-bridge android install <apk>` for the terminal.
9. Tests: launcher plan tests, admin refusal tests, binder client fuzz, F-Droid index parser tests and fuzz, a headless
   lord-server test with a fake `waydroid.*` client, e2e on a Proxmox test VM with screenshots, a Claude Security
   review per feature.

LordOS hooks (each to be approved; details in docs/ANDROID.md §6):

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
| X14 | the "Add Google Play" card downloading Waydroid's GAPPS image on request | product + legal decision |

Direction approved by the maintainer on 2026-12-06: approach A (Waydroid's Android images with our own `lord-droid`
launcher, not Waydroid's privileged LXC). It supersedes the 2026-11-22 "Android only as a Machines VM" decision. Each
hook X1–X14 still needs its own review before it is written in LordOS; until then the launcher and the manager are
developed and tested in this repository, on test VMs, and the LordOS side stays a proposal.

### What the prototypes added to the hook list (2026-12-06)

From `lordos-bridge android hooks` (proto/manager) and `docs/proto/store-lordos-needs.md` (proto/store). Still
proposals, each for review:

| # | Hook | Kind | Source |
|---|---|---|---|
| — | `pkg-install` of `lordos-bridge-android` through the Store's existing admin.c job | none new | manager |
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

From `proto/droid` (`lord-droid` boots the images unprivileged, docs/ANDROID.md §9.2), **pending approval**:

| # | Hook | Kind |
|---|---|---|
| X1+ | `modprobe ip6_tables ip6table_filter ip6table_mangle ip6table_raw dummy` (fixed list, joins X1) | root action |
| X6+ | `lord-droid run` as root does only: loop devices and idmapped read-only image mounts, a private `/dev`, `/var/lib/lordos/android/<uid>/data`, uid/gid maps, cgroup delegation, nsfs bind mounts for pasta, one route rule in the container's netns | root program (X6) |
| X17 | the launcher binds **edited copies of two Android init files** over the image's: `ueventd.rc` (netlink buffer 128K instead of 16 MiB) and `bpfloader.rc` (no reboot when BPF can't load) | image modification |
| X18 | Android 13's BPF network stack (netd maps, per-app traffic stats, per-app blocking): (a) a closed root action loading the image's BPF objects into a bpffs bound into the container (untrusted ELF parsed by our loader, the kernel verifier as boundary), (b) BPF tokens with a patched image, or (c) keep the route-rule workaround (apps get network; no per-app stats or blocking inside Android). Prototype uses (c) | decision |
| — | seccomp returns ENOSYS for `userfaultfd`; SYSLOG, SYS_MODULE, SYS_TIME kept in the container's bounding set (inside the user namespace only) | container policy (X6) |

From `proto/wm` (Android windows on lord-server, `docs/proto/wm-lordos-needs.md`), **pending approval**:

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

From `a3/devices` (camera lend/return, sensors and GNSS over hwbinder; `docs/proto/droid-devices.md`), **pending
approval**. Status: the camera lend/return through a dedicated v4l2loopback and the sensors (`lord-droidhal`,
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
**pending approval**:

| # | Hook | Kind |
|---|---|---|
| X27 | pwguard and the privacy indicator name a pulse client verified to live in `lordos-android-<uid>.service` the app `lordos:android` ("Android"), so "no microphone" and the indicator's Stop apply to it | compositor / privacy |
| X28 | admin.c `android-mic on\|off` (person-only) and the saved choice passed to `android-start`; the microphone is off by default | root action |
| X29 | lord-server accepts `set_selection` from a `lordos.android` client only while it has the keyboard (no background clipboard writes) | compositor |
| X30 | lord-server doesn't offer a sensitive selection (a password copied in LordOS) to `lordos.android` clients | compositor |
| — | `lord-droid` relays Android's PulseAudio connections through a filtering proxy running as the person (allowlist, own identity, default source only, no shared memory); part of X6 | root program (X6) |
| S1–S7 | files between LordOS and Android apps: drops on Android windows, "Share with an Android app", Share → LordOS (approved 2026-12-07; docs/proto/android-share-dnd.md, wire contract in its §9). Bridge side built: `lord-droid app <uid> share` / `share-targets`, `lord-droid-wm share` / `share-targets`, the supervisor's move into `~/Android/Received`, the image's LordOSShare + LordOSShareTarget | compositor, verb, image apps |

Still open in the store: checking that the APK's own package name and signer match the index
(`manifest.signer.sha256`) before handing it to Android (an APK signing-block reader in the same sandbox). Today the
SHA-256 from the signed index pins the exact file and Android refuses an update signed by another key.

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

Prototype 2026-12-06 (docs/proto/droid-devices.md): the camera lent as a node of LordOS's own "LordOS Android"
v4l2loopback in Android's private `/dev` (listed, opened, evicted on return; preview needs a GPU gralloc), host-side
`ISensors@1.0` and `IGnss@1.0` HALs over hwbinder (`android/hal/droidhal.c`: sensors live in sensorservice; GNSS bound
by the framework, a fix to an app not yet verified). Proposed hooks X19–X26.

Camera through a proxy with LordOS's `camera` permission (never the device node in the container), mic indicator,
location from LordOS's own provider, sensors, per-app network rules mapped to firewall rows, per-app permission mirror
in Settings → Privacy, "Open with" an Android app through a lent copy of the file.

## A4 · Raspberry Pi 5 / arm64

arm64 images (no translation), v3d GPU, and the page size: LordOS's Pi kernel uses 16 KB pages, Android 13 expects 4 KB.

## A5 · Newer Android: our own image (`lordos-android`)

Recipe written, **not built** (docs/ANDROID-IMAGE.md, `image/lordos-android/`): pinned sources, our container patches,
and a separate fail-closed signing step (sanitised target-files, sandboxed signer, image verification; tests in
`image/lordos-android/tests/test_signing.py`). Target: **Android 17 (LineageOS 24.x), reached via LineageOS 23.2
(Android 16)** first with Waydroid's `dev/lineage-23.2` tree, then our own port to 24.x; fall back to 23.2 if 24 needs a
host-kernel feature Debian's 6.12 lacks. A monthly patch cadence is a standing cost.

**24.0 port (in progress, branch `image/lineage-24`):** Waydroid has no lineage-24 line, so its 23.2 patches were rebased
onto LineageOS 24.0 in our fork `lordbasex/android_vendor_waydroid` (`lordos/lineage-24.0`, crediting WayDroid-ATV's
Android 17 work), and our own patches are in `patches/lineage-24.0/` (docs/ANDROID-IMAGE.md §11). The host-kernel check
found no blocker for Debian's 6.12. Next: the first test build and boot-check on its own test VM. 23.2 stays the main
image until 24.0 passes the same tests.

**Pending decisions:** a build host (our Proxmox host has no room today: ~300–400 GB disk, 32 GB RAM, 16+ cores per base;
options: a dedicated SSD + RAM on the Proxmox host, or a separate build machine) and **where the signing keys live** (a
separate signing VM or machine, chosen by the maintainer). Nothing is built or signed until he decides.

## A6 · VM-grade isolation

Android in a Machines-style microVM; per-app windows need a Wayland proxy over vsock or a QEMU with rutabaga
cross-domain (not in Debian 13's QEMU). The fallback if A0 part 2 says no.

## A7 · microG

Apache-2.0 replacement for Google services, for people who want no Google; needs signature spoofing in the image.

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
- **Background exception:** per app "Keep Android running in the background" (for notifications); then Android stays running at low priority.
- **Visibility:** a menu-bar item while Android runs (with "Stop Android"), and an "Android" row in Monitor with its usage.
- **Stops** on logout; under memory pressure LordOS's memory protection limits Android before the desktop.
