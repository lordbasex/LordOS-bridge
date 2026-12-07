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

## 8. Prototype (stage A0)

Filled in from the test VM run; see below.
