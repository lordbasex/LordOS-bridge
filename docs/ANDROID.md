# Android apps on LordOS

Direction approved by the maintainer on 2026-12-06: **approach A**. Waydroid's Android images (LineageOS 20, Android
13) run in a **user-namespace container built by our own launcher `lord-droid`**, not in Waydroid's privileged LXC
container. Android is opt-in, "like Flatpak": nothing Android is installed or running until the person turns it on.
Each hook into LordOS (X1–X14, §6) still needs its own review before it is written.

The research behind this design (WSA community builds, Waydroid's source, Google Play licensing, Play Integrity, ARM
translators) is summarised here; the prototype's results are in §8.

## 1. Pieces and who owns them

| Piece | Repository | What it does |
|---|---|---|
| `lord-droid` | LordOS-bridge (`android/launcher/`), installed at `/usr/lib/lordos/bin/lord-droid` by the `lordos-bridge-android` package | root launcher run only by admin.c: verifies images, mounts them read-only, builds the namespaces, idmap, scope, seccomp, device filter, starts Android's init |
| `lord-droidd` | LordOS-bridge (`android/agent/`) | the person's host agent, sandboxed: talks binder through fds handed by admin.c; app list, launch, install from an fd, notifications, GSF id |
| image and translator catalog | LordOS-bridge (`store/`) | signed JSON: file name, size, SHA-256, publisher URL |
| F-Droid adapter | LordOS-bridge (`store/fdroid/`) | reads F-Droid's signed index-v2 in a sandboxed helper |
| `lordos-bridge` CLI | LordOS-bridge (`src/`) | `doctor`, `detect app.apk`, `android install <apk>` |
| admin.c verbs, `lord.android.*`, security-context socket, fsops entries, Store and Settings UI | LordOS (hooks, reviewed) | the minimal surface in LordOS |

LordOS-bridge ships as a signed Debian package from the LordOS APT repository, installed from the Store like Flatpak.

## 2. Turning Android on (the "like Flatpak" switch)

Settings → Android, and the Store's "Android apps" section, show one switch: **Turn on Android apps**.

1. Plan and install `lordos-bridge-android` (the Store's existing package job).
2. Choose the ARM translation profile (§5): none, General or Games. Default: none on Raspberry Pi; asked on PCs.
3. Load `binder_linux` with its three devices (X1).
4. Download and verify the VANILLA image (X11, X2).
5. First boot; F-Droid is the default store.

Turning it off stops Android. "Remove completely" deletes the images and the data (data to the Trash first).

## 3. Windows on lord-server

Waydroid's hardware composer is a Wayland client. In multi-window mode (`persist.waydroid.multi_windows=true`) every
Android task is its own `xdg_toplevel` with the title and app id `waydroid.<package>`. It uses `xdg_wm_base`,
`wl_subcompositor`, `zwp_linux_dmabuf_v1` (or `wl_shm`), `wp_viewporter`, `wp_presentation`,
`wp_fractional_scale_v1`, `zwp_pointer_constraints_v1`, `zwp_tablet_manager_v2` and `wl_data_device_manager`. lord-server
offers all of them. What LordOS adds (hook X9): a dedicated `wp_security_context` socket (engine `lordos.android`), so
lord-server treats the composer as a sandboxed client; windows grouped per `waydroid.<package>` in the Dock with the
app's icon (exported by the agent, re-encoded, size-limited); the theme's frame; audio as one app "Android".

## 4. Stores

Settings → Android → Stores:

- **F-Droid** (default): native in the LordOS Store, read from the signed index-v2; the F-Droid app itself optional.
- **Google Play**: only with the GAPPS image (§4.1); the Play Store app opens in its own window and the LordOS Store
  links to it. Google Play has no public catalog API, so the LordOS Store does not list Play apps.
- **Aurora Store** (GPL-3.0, from F-Droid): installable as an app, never featured; shown with a note that its anonymous
  login uses shared Google accounts against Google's terms and can stop working.
- **Other F-Droid-format repositories** (IzzyOnDroid and others, added by signed fingerprint): the same adapter.
- **Later: LordOS's own Android store**: an F-Droid-format repository signed with a LordOS key and served from
  lordos.org. Same adapter, so it costs a catalog, not new code.

### 4.1 Google Play, driven by the person

LordOS and LordBridge never ship, host or mirror Google's apps (docs/SECURITY.md). The flow:

1. Store → Android apps → card **Add Google Play** (off by default). It says: Google's apps belong to Google and are
   not part of LordOS; they come from the Waydroid project's GAPPS image; the device is not Play Protect certified;
   apps that need Play Integrity's device verdict (banking, Google Wallet, Netflix and other DRM video, many games with
   anti-cheat) will not work; you must register the device with your Google account. Buttons: Add Google Play / Not
   now.
2. The GAPPS image is downloaded from Waydroid's OTA (`ota.waydro.id`), its SHA-256 pinned in our signed catalog
   (Waydroid's OTA publishes only a hash over TLS). Android's data starts fresh; the person is told before.
3. On first boot `lord-droidd` reads the GSF id through a closed query and LordOS shows a notification "Register this
   computer with Google": the id with a Copy button and "Open Google's page" (`https://www.google.com/android/uncertified`,
   fixed URL, the default browser).
4. "I registered it" restarts Android; Play Store signs in. Settings → Android → "Remove Google Play" goes back to
   VANILLA.

A short legal check is recommended before the card is published. The VANILLA image with F-Droid raises no such
question.

## 5. ARM translation

Waydroid's images are x86_64 only and include no translator; ARM-only apps (most games, some popular apps) fail
without one. On the Raspberry Pi 5 (arm64) ARM apps run natively and no translator is needed.

### 5.1 Translation profiles (MVP)

When Android is turned on, the person picks a **translation profile**, like an optimised template. It can be changed
later in Settings → Android.

| Profile | Translator | Strength | Source |
|---|---|---|---|
| **None** | — | smallest, only x86_64 apps | — |
| **General apps** | libndk_translation (Google) | reported faster on AMD; arm64 + armv7 | Google's official ChromeOS recovery image (`dl.google.com`), pinned board, version and SHA-256 |
| **Games** | libhoudini (Intel) | broader game compatibility (community reports, unverified) | the publisher's own image only; offered only once a source we can pin is confirmed |

Both are **downloaded at the person's request, hash-pinned, never shipped or hosted by us**. Extraction of the
translator files from the downloaded image runs in a sandboxed helper (fds in, files out; the image's filesystem is
parsed as untrusted data); each extracted file's SHA-256 is checked against our signed list before a root install
action (an X2 slot) puts it in place. The community `waydroid_script` downloads both from third-party mirrors without
hashes; we do not use it. The Store labels each app "native", "needs ARM translation" (from `lordos-bridge detect` on the
APK's `lib/` ABIs, or F-Droid's `nativecode` field) or "won't run". Same legal check as Google Play.

### 5.2 LordOS's own ARM → x86-64 translator (later; default once it is good enough)

A research project after the MVP, measured before it is estimated.

- **Clean room only.** No reverse engineering of libhoudini or libndk_translation: their licences forbid it and it would
  taint our code. We learn from open projects and public documents: QEMU user-mode TCG (ARM→x86 reference and
  correctness), Google's open-source **Berberis** translator in AOSP (Apache-2.0, and how a translator integrates with
  Android's native bridge), **box64** and **FEX-Emu** (the opposite direction, but their JIT, IR, dispatch, syscall
  and thunk designs), and Android's public **NativeBridge** interface (`libnativebridge`) that every translator plugs
  into.
- Stages:
  1. A NativeBridge plug-in shell and an interpreter, for correctness tests.
  2. A block JIT ARM64 → x86-64 with a test corpus (CTS native tests, popular F-Droid apps).
  3. Thunks for hot libraries (libc, libm, GLES, Vulkan) so they run natively.
  4. A games profile (fast paths, larger code cache) and a general profile.
  5. It becomes the **default** when it passes the compatibility bar on an agreed app list; the downloaded profiles
     stay as options.

## 6. LordOS hooks (each reviewed before it is written)

| # | Hook | Kind |
|---|---|---|
| X1 | admin.c `android-binder`: `modprobe binder_linux devices=binder,hwbinder,vndbinder` (fixed path and args), nodes stay root 0600 | root action |
| X2 | admin.c `android-image-install <slot>`: a downloaded image (or extracted translator) by fd, size + SHA-256 against the signed list, into `/var/lib/lordos-bridge/android/images/` | root action |
| X3 | admin.c `android-start` / `android-stop` (uid from the caller's session, never a path argument): runs `/usr/lib/lordos/bin/lord-droid` with argv built in C; stop also on logout and user switch | root action (2 verbs) |
| X4 | admin.c `android-binder-fds`: opens the binder nodes and hands the fds to the person's `lord-droidd` (`admin_say_fd` precedent) | root action |
| X5 | admin.c `android-remove`: deletes images and `/var/lib/lordos-bridge/android/<uid>` only, no links followed | root action |
| X6 | `lord-droid`: a root launcher that creates an unprivileged container (subuid range for `lordos-android`, scope, seccomp, device filter) | new root program |
| X7 | `lord.android.*` in lord-server: launch package, install from the Store, remove, start, stop; ids checked in C (package-name grammar), no shell, no caller paths (Flatpak E1 precedent) | JS→program |
| X8 | `lord-droidd`: sandboxed helper allowed only `BINDER_WRITE_READ` / `BINDER_VERSION` ioctls on the handed fds (seccomp argument filter); binder replies parsed as untrusted data | helper with one ioctl family |
| X9 | a dedicated `wp_security_context` socket for Android (engine `lordos.android`), created by lord-server and bind-mounted into the container | compositor |
| X10 | F-Droid index parser helper and its signature check (own RSA-PKCS#1 verify, or a named helper allowed to link OpenSSL) | parser + crypto |
| X11 | fetcher for `ota.waydro.id` (+ its mirror), `f-droid.org` and `dl.google.com` (translator profile only), fixed hosts, size caps | network path |
| X12 | `fsops_protected`: Android data, images, the `waydroid.*` desktop entries; `~/Android` stays writable | deny list |
| X13 | dependencies: `passt` (already used by Machines), optionally libgbinder linked by `lord-droidd` only; no LXC, no Waydroid Python, no dnsmasq | dependency policy |
| X14 | "Add Google Play" and the translation profiles: downloads of third-party proprietary files on the person's request | product + legal decision |

## 7. Container design (lord-droid)

- Namespaces: user (idmap of Android's uids 0–65535 to a dedicated subuid range per person), mount, pid, ipc, uts,
  net, cgroup.
- `system.img` and `vendor.img` loop-mounted read-only; Android `/data` in `/var/lib/lordos-bridge/android/<uid>/` (owned by
  the mapped uids).
- Scope `lordos-android-<uid>.scope` (root-owned): memory and pids limits; the freezer suspends Android when idle.
- Devices by bind mount plus the cgroup device filter: `binder`, `hwbinder`, `vndbinder`, the render node, `/dev/fuse`
  if needed. Never cameras, uinput, uevents, or a permission change on a host node.
- Capabilities bounded (never `sys_module`, `sys_rawio`, `sys_boot`); seccomp from Waydroid's list, tightened.
- Network through `pasta` started in the Android scope: the firewall sees one row `lordos:android`.
- One shared folder: `~/Android` bind-mounted to `/sdcard/LordOS`; nothing else of the home folder.
- Binder is global in Debian's kernel (no binderfs): one Android per computer; a user switch freezes or stops it.

## 8. Prior art (reading references only)

These projects are **read for ideas only**. No code, scripts or assets are copied from them: their licences are not
compatible with this MIT repository, and the WSA images they build on belong to Microsoft.

| Project | Ideas taken (not code) |
|---|---|
| [MustardChef/WSABuilds](https://github.com/MustardChef/WSABuilds) | Google added only as a separate variant on the person's request (the "NoGApps" build is the default); start on first use and suspend when idle; one launcher entry and one window per Android app |
| [wesmar/wsa-next](https://github.com/wesmar/wsa-next) | components fetched by the installer and verified by hash, nothing proprietary in the repository; Google's parts obtained by a step the person runs; a guided one-time "register this device with Google" notice with the id ready to copy; per-app windows, Start menu entries, notifications and clipboard integration; host services talking to Android over one narrow channel; no root offered to apps |
| [Waydroid](https://waydro.id) ([source](https://github.com/waydroid/waydroid)) | its Android images and Android-side HALs are used as-is (approach A); its root side (privileged LXC, `chmod 777` on host nodes, NAT bridge) is used only on throwaway test VMs (the `waydroid` backend, §9) |

## 9. Prototype (stage A0, part 1: stock Waydroid on lord-server)

Run on 2026-12-06 on a throwaway PROXMOX_HOST VM (VM 147, clone of a clean LordOS 0.8.9 install updated to the
0.8.10~ws231 test packages; 4 cores, 4 GB RAM; virtio-gpu **without 3D**, because the Proxmox host has no render node).
Stock Waydroid 1.6.3 from its official repository (`repo.waydro.id`, `trixie main`, key
`7CE0331F71E0A238BB1002D70E406D181DCEE19C`). Only F-Droid was installed in Android (its APK checked with F-Droid's
GPG key `37D2C98789D8311948394E3E41E7044E1DBA2E89`). No GApps, libhoudini or libndk were downloaded. Screenshots:
`~/Pictures/LordOS QA/lordos-bridge-mvp/` on the maintainer's machine.

| Area | Result |
|---|---|
| binder | Debian's `binder_linux` loads with `devices=binder,hwbinder,vndbinder`; nodes created root 0600. No binderfs. |
| Images | VANILLA (LineageOS 20) download: 847 MB system + 190 MB vendor (2 min 17 s); on disk 1.83 GB + 0.56 GB. |
| GPU | Default `ro.hardware.gralloc=gbm` + `egl=mesa` on a virtio-gpu without 3D: **surfaceflinger aborts** ("output buffer not gpu writeable"). With `ro.hardware.gralloc=default` and `ro.hardware.egl=swiftshader` (software rendering) Android boots in **~38 s**. Real GPUs (AMD/Intel) not tested yet. |
| Windows | Multi-window mode (`persist.waydroid.multi_windows=true`): **each Android app is its own window on lord-server**, with a Dock entry and the app's name in the menu bar. No compositor change was needed. |
| Frames | The window has Android's own caption bar (back, minimise, maximise, close), not LordOS's traffic lights; in some apps it overlaps the app's own header (Catima's banner). Maximise works and the app reflows. |
| Dock icons | Calculator showed a generic letter icon; F-Droid and Catima showed their real icons. |
| `.desktop` entries | Waydroid writes `~/.local/share/applications/waydroid.<package>.desktop` with **`NoDisplay=true`**, `Icon=` an absolute path in the home folder, `Exec=waydroid app launch <package>`. LordOS's launcher and Search hide them. |
| Pointer | Clicks work (Calculator 7 − 8 = −1). |
| Keyboard | Hardware keys work (9 × 6 = 54, typing in F-Droid search). Android's on-screen keyboard first opened **as its own window** over the desktop; `settings put secure show_ime_with_hard_keyboard 0` hides it, and `ime disable com.android.inputmethod.latin/.LatinIME` removes the stray "InputMethod" Dock entry its empty surface still made. |
| Store MVP | On a second clean VM (149 `lbr-mvp`), `prototype/waydroid-mvp/run-mvp.sh` ran end to end: Waydroid from its repository, `lordos-bridge android enable --backend waydroid`, `lordos-bridge-store refresh` (F-Droid's signed index), `install me.hackerchick.catima` and `org.fossify.notes`, each opened as its own window with its icon in the Dock; typing into Fossify Notes works. `waydroid app install` must run as the session's user (as root it reports "session is stopped" and installs nothing), while `waydroid shell` needs root. Launching right after an install can race Android's registration (a short wait fixes it). |
| Clipboard | LordOS → Android works (pasted into F-Droid's search). Android → LordOS not tested yet. |
| Audio | Works: Android's stream appears in PipeWire as one client "Waydroid" through the bind-mounted `pulse/native` socket. |
| Network | Works (ping, F-Droid index) through Waydroid's `waydroid0` bridge with NAT: LordOS's per-app firewall does not see it as an app. |
| F-Droid | `waydroid app install` of the verified APK; the index loads (slow under software rendering); installing an app needs "install unknown apps" for F-Droid (`appops set org.fdroid.fdroid REQUEST_INSTALL_PACKAGES allow`, then Android's own confirmation). Catima installed, appeared in `waydroid app list`, launched as a LordOS window with its icon in the Dock. |
| Memory | Container cgroup ~3.0 GB (1.5 GB anonymous) with three apps open; the VM had 1.5 GB available of 3.8 GB. |

Security findings (why Waydroid's root side stays test-only, docs/SECURITY.md §3):

- After `waydroid container start`, `/dev/binder` became **0666** and `/dev/dri/renderD128` **0777**, host-wide.
- The LXC config keeps `sys_admin`, `net_admin`, `sys_ptrace`, `mknod`, `dac_override` and others, with no idmap; it
  relies on an AppArmor profile (`lxc-waydroid`), and installing Waydroid pulled in AppArmor and LXC.
- Network goes through a root-managed bridge with NAT, outside LordOS's per-app firewall rows.

What LordOS would need (proposals; each a hook to review, §6):

1. Show Android apps in the launcher, Search and the Dock with their icons: either accept Waydroid-style entries
   (`waydroid.*`, `NoDisplay=true`, absolute icon path) through a LordBridge-specific rule, or have `lord-droidd`
   write normal entries with icons copied into a protected folder (X12). Match windows by app id `waydroid.<package>`.
2. LordOS frames for Android windows: ask Android to drop its caption (Waydroid's `persist.waydroid.*` window
   properties or a patched composer in our image builds) and let the theme draw traffic lights; map close to Android's
   "finish task".
3. Turn off Android's on-screen keyboard when a hardware keyboard exists (set at first boot by the agent).
4. Rendering choice at first boot: GPU (gbm/mesa) when a 3D render node exists, software (swiftshader) otherwise.
5. The rest is the A1 list: binder load (X1), the unprivileged container (X6) instead of Waydroid's chmod and
   capabilities, network through `pasta` so the firewall sees "Android" (X13), audio already works through PipeWire.

Part 2 (still open): the same images in an unprivileged user-namespace container (the `droid` prototype branch).
