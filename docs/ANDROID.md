# Android apps on LordOS

Direction approved by the maintainer on 2026-12-06: **approach A**. Waydroid's Android images (LineageOS 20, Android
13) run in a **user-namespace container built by our own launcher `lord-droid`**, not in Waydroid's privileged LXC
container. Android is opt-in, "like Flatpak": nothing Android is installed or running until the person turns it on.
Each hook into LordOS was reviewed: X1–X30 and N2–N12 were approved by the maintainer on 2026-12-07, and S1–S7
(files between LordOS and Android, `docs/proto/android-share-dnd.md` on branch `feat/android-share`) the same day.

**Update 2026-12-07:** the MVP (stage A1) now targets our own image, `lordos-android` (LineageOS 23.2 / Android 16,
docs/ANDROID-IMAGE.md), instead of Waydroid's VANILLA image. TEST builds of it boot and run apps as LordOS windows;
the sections below that name Waydroid's LineageOS 20 images describe the prototype that came first. Stage status:
docs/PHASES.md.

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

### 3.1 Target experience (mockups approved by the maintainer, 2026-12-07)

Every surface the person sees is LordOS's; Android is never shown as a desktop or an emulator. The four mockups in
`docs/mockups/` (original LordOS art) are the target:

| Mockup | What it shows |
|---|---|
| [android-ux-1.png](mockups/android-ux-1.png) | The first Android app opened after power-on: a LordOS window with the crown and "Preparando las apps de Android…" (a progress bar, "Solo la primera vez después de encender · unos segundos") while the container boots, instead of any Android boot screen |
| [android-ux-2.png](mockups/android-ux-2.png) | Each Android app is its own LordOS window, with the theme's frame and the app's name as the title |
| [android-ux-3.png](mockups/android-ux-3.png) | The launcher has its own "Apps de Android" section; Android app icons carry a green "A" badge in the launcher and the Dock |
| [android-ux-4.png](mockups/android-ux-4.png) | The LordOS Store's "Apps de Android" section (§4): free, verified apps installed with one click, the line "Fuentes: F-Droid e IzzyOnDroid, verificadas con su firma. Android es una marca de Google LLC." |

Image side (docs/ANDROID-IMAGE.md §4, §7): LordOS's crown boot animation, Royal Flow wallpaper, accent #0A84FF and the
dark theme for Android's own dialogs, no setup wizard, no launcher and no store client in the image. LordOS side (still
to build): the loading window, the badge and the launcher section, window titles and icons from the app's label and
icon (never "Waydroid"; icons as in §3.2), and the Store section. Third-party apps keep their own names and logos (F-Droid's included);
they are never re-skinned as LordOS's.

### 3.2 Android app icons (maintainer's rule, 2026-12-07)

Each Android app shows its own icon, reshaped to LordOS's native icon format, with a small green "A" badge, in the
launcher, Search, the Dock and the window's title bar (multi-window: the same composed icon for the window as for its
Dock entry).

- **Source**: the app's own icon. For an adaptive icon, compose the background and foreground layers full-bleed
  (ignore the monochrome layer); for a legacy icon, use its bitmap.
- **Shape**: LordOS's native app icon format, the same as LordOS's own apps: the squircle (corner radius 0.225 of the
  size, as `LetterIcon` in LordOS `sdk/apps.js` and the bundled app icons), the same size grid, inner padding/safe
  zone and shadow. An adaptive icon's full-bleed layers fill the squircle (Android's own mask is not used); a legacy
  bitmap sits inside the safe zone on a plate. The badge is drawn like LordOS's other corner marks
  (`withTerminalMark`, `webProfileIcon`): bottom end corner, about 0.42 of the size, mirrored in right-to-left.
- **Approved mockup**: [android-ux-5-icons.png](mockups/android-ux-5-icons.png): the app's own icon in LordOS's
  squircle (0.225) with the native top gloss and shadow, the green "A" badge at 0.42, mixed with native icons in the
  launcher and the Dock.
- **Untrusted data**: APKs and their resources are untrusted. Icons are never parsed or rendered in `lord-server`.
  The preferred path needs no new host parser: Android's own PackageManager, inside the container (already the
  untrusted, sandboxed side), resolves the icon and an image-side agent draws the composed layers to a PNG of a fixed
  size; the host then accepts only that PNG through the existing checked path (`lord-droid-wm`: size and dimension
  limits, re-encoded by a sandboxed decoder that receives fds only, lord-media style) before LordOS applies its mask
  and badge. The image-side agent replaces Waydroid's icon export. On 23.2 the image runs Lineage's
  `org.lineageos.platform.internal.WayDroidService` (it publishes `waydroidplatform` and writes `/data/icons/<pkg>.png`),
  but it draws the icon through Android's mask at the drawable's own size; Waydroid's `id.waydro.server.WayDroidService`
  is listed but its class is not in `services.jar` (round 8 logcat: ClassNotFoundException at boot).
- **Implementation** (branch `image/icon-export`): `LordOSIconExport` in the image writes, per launchable app,
  `/data/lordos/icons/<pkg>.png` (256x256 RGBA, adaptive layers full-bleed with the 72dp viewport filling the square,
  legacy bitmaps fitted and centred) and then `apps.list` (the `waydroid app list` text after the line
  `# lordos-icon-export 1`, with `activity:`, `iconShape:`, `versionCode:` and `iconCrc:` per app). Package changes and
  locale changes rewrite them (debounced 1 s; unchanged files are left alone). The person's session cannot open
  `/var/lib/lordos/android/<uid>` (0700): on test VMs `waydroid-shim` copies the list and icons with `sudo cat`; in the
  product (decision B, approved 2026-12-08) the root supervisor hands them over: `lord-droid-wm sync|watch` asks the
  person's control socket (`/run/lordos-android/<uid>/ctl.sock`, `android/launcher/ctlproto.h`) for `list` and `icon`,
  which root reads from Android's `/data/lordos/icons` as Android's system uid, no link followed, only the exporter's
  format; `--list FILE` reads a copy. Icons must pass `dw_png_check_export` (exact size, 8-bit
  RGBA, not interlaced) on top of `dw_png_check`. Entries run `lord-droid-wm launch <pkg>`, and `info`, `share`,
  `share-targets`, `apply-settings`, `resize` (hook N2) and `stop` go through the same socket, every argument checked
  again on the root side. `stop <pkg>` (approved 2026-12-14) is `am force-stop --user 0 <pkg>`: LordOS asks it when the
  person closed an app's last window and chose that app in Settings → Android's "Stop when its window closes" (opt-in:
  a force-stopped app gets no push until it is opened again, so a messenger is never silenced by default; "Run in the
  background" wins; both lists are LordOS's and enforced in lord-server; the socket trusts any process of the
  person's, as for `launch`), because
  removing the task leaves its services running (VLC's audio). The root side refuses a package not in Android's app
  list, `android`, `org.lordos.*`, Android's core (`com.android.systemui`, `launcher3`, `phone`, `shell`) and microG's
  own (`com.google.android.gms`, `com.android.vending`), and a
  paused or not-ready Android (nothing is asked of a frozen init); caps word `app-stop`. **Still open:** the re-encode in a sandbox (item N4 in
  docs/proto/wm-lordos-needs.md): `lord-media` is driven only by lord-server, so it lands with lord-server writing the
  entries; the bridge has no approved way to call it.
  **Needs the maintainer's approval** if the icon must instead come from the APK on the host (a new parsing capability:
  resources.arsc, binary XML and adaptive-icon drawables in a sandboxed helper such as lordos-bridge-store's).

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

### 4.2 Installing and removing from the Store (maintainer's decision, 2026-12-08)

Option A of docs/proto/store-install-design.md, **with both hardenings**:

- Two new closed admin.c actions, `android-app-install <package> <versionCode> <size> <sha256>` and
  `android-app-remove <package>` (uid from the session, one at a time per person), run
  `lord-droid app <uid> install <package> <versionCode> <size> <sha256>` (stdin: admin.c's sealed memfd copy of the
  APK, the one `lord-fdroid --apk` checked; lord-droid hashes it again and gives pm only that immutable fd) and
  `lord-droid app <uid> remove <package>`. Exit codes: 0 done, 1 failed, 2 arguments refused, 3 Android refused it
  (install) or a system app (remove), 4 not confirmed, 5 Android not running, 6 another install/remove running,
  7 the APK's SHA-256 isn't the one asked for.
  `lord-droid` runs `cmd package install -S <size> -i org.lordos.store` / `cmd package uninstall` inside the
  container with a fixed argv and no shell, and an install counts only when Android then lists exactly the
  requested versionCode. While either runs, the state file carries `busy=install`, so the lifecycle never freezes or
  stops Android mid-install.
- **An app that closes as it opens**: `lord-droid app <uid> launch <package>` (what a launcher entry's
  `lord-droid-wm launch` reaches through the control socket) watches the app's process for 3 s after Android shows
  it. Gone by then (VLC's own service crash on a cold start, LordOS QA 2026-12-14, C-1), the launch exits 5 and the
  state file carries `launch_failed=<package> <unix seconds>` until the next launch, so LordOS can show "the app
  didn't open" instead of waiting for a window. No new root verb: the same file LordOS reads for
  `lord.android.state`.
- **The installed image's version**: at every start, lord-droid reads `system/build.prop` and
  `system/product/etc/build.prop` from the system image it just mounted (as root, before Android runs; never through a
  link, 64 KiB at most) and writes `/var/lib/lordos/android/images/.image-info` (root's, 0644, by rename):
  `system=<inode> <size> <mtime>` of that `system.img`, `android=` (`ro.build.version.release`), `image=`
  (`ro.lordos.image.build`: LordOS's own build number of the image, digits with at most one lowercase letter after
  them, 8 characters at most, e.g. `26` or `25b`), `lineage=` (`ro.lineage.build.version`, kept for diagnostics only)
  and `build=` (the image build's day: `ro.lordos.image.date`, else the date in `ro.lineage.version` for an image built
  before that property), each value checked (`droid_image_info`; versions digits and dots, `image=` by
  `droid_image_build_ok`, the day 8 digits; anything else is left out). The image is ours, so LordOS names it with
  our name, never LineageOS's (LineageOS asks unofficial builds not to use its name as the product name):
  Settings → Android shows "Android 17 · LordOS (build 26)", or "Android 17 · LordOS" for a record without `image=`
  (images built before 2026-12-20: b24, b25, b25b); LineageOS and AOSP are credited in About. It shows it while Android is stopped too, and
  shows nothing when the stamp no longer matches the image (replaced since). No new root verb; the file goes with
  the images on "Remove Android" for everyone. An image never started since the update has no record yet.
- **No crash or ANR dialogs of Android's own**: LordOSHome sets `hide_error_dialogs` at every start. Android's
  dialogs are system windows with no task, so on a repeated crash "X keeps stopping" was drawn inside another app's
  LordOS window and raised that app over LordOS's notice (Store e2e, 2026-12-14). Now a crash closes the app as
  "Close app" would (LordOS's notice with Retry tells the person), and an app that stops responding is closed by
  Android when its dialog would have shown (about 5 s after the input it did not answer): the person sees its window
  stop responding, then close. Until then the person can close it from LordOS as any window.
- **`lord-fdroid --apk` is mandatory** in lord-server before anything goes to root: the APK's package, versionCode
  and signer certificate SHA-256 must equal the verified index's V line. The signer is the one Android 16 verifies
  (v3.1 for SDK 36, else v3, else v2, else v1); the index's signer may also equal one of the older certificates of
  its proof-of-rotation whose links verified (a rotated app). The reader is `store/fdroid/apk.c` (see store/README.md).
- **`lord-fdroid --apk-verify`** (exception C7, approved 2026-12-08) replaces that check for the commercial origin
  (official vendor APKs, no index hash): the same identity plus the signer's own signature and content digest verified
  (RSA PKCS#1 v1.5 SHA-256/512 only), stripping refused, ABIs listed; lord-server then applies the pinned signer of the
  signed list (docs/proto/store-commercial-design.md §4, store/README.md).
- **(i)** root re-reads the staged APK and verifies it in a sandbox before the install: size and SHA-256, then
  `lord-fdroid --apk` run sandboxed as the person; its package and versionCode must equal the action's arguments.
- **(ii)** install, update and remove need a real person's click in the Store: person-only, Hands `'never'` (JS and
  C), and refused unless the call happens while a real person's input event is dispatched (no synthetic, agent or
  remote input).
- The image's own apps are never removable (Android's system packages, and the fixed namespaces `com.android.*`,
  `org.lineageos.*`, `org.lordos.*`).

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

All approved by the maintainer on 2026-12-07, with the additions listed in docs/PHASES.md (X15–X30, N2–N12, S1–S7).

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
  LordOS pauses only Android's own child cgroup (`lordos-android-<uid>.service/android/cgroup.freeze`, 2026-12-14),
  never the whole unit: systemd 257 refuses to stop a frozen unit (~90 s at reboot). The supervisor stays awake and
  thaws Android before any stop; `lord-droid stop` also thaws either pause first.
- Devices as new inodes in a private `/dev` plus the cgroup device filter: `binder`, `hwbinder`, `vndbinder`, one
  render node the person can open (`renderD*` only, never `card*`; §9.3), `/dev/fuse`. Never cameras, uinput, uevents, or a permission change on a host node.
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

Run on 2026-12-06 on a throwaway Proxmox test VM (VM 147, clone of a clean LordOS 0.8.9 install updated to the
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

Part 2: the same images in an unprivileged user-namespace container, §9.2.

### 9.2 Unprivileged container: `lord-droid` (part 2, 2026-12-06)

**Result: yes.** Waydroid's VANILLA LineageOS 20 images boot to the home screen (Trebuchet focused, user 0
`RUNNING_UNLOCKED`, `sys.boot_completed=1`) in a user-namespace container started by our own launcher, with no LXC,
no Waydroid Python and no privileged container. Code: `android/launcher/` (C, libc and kernel headers only), tests in
`tests/droid_test.c`, how to run it in [docs/proto/droid-howto.md](proto/droid-howto.md). Test VM: Proxmox VM 148
`lbr-droid` (4 vCPU, 6 GB, LordOS 0.8.10~ws231, kernel 6.12.117+deb13, headless lord-server 1280x800, no GPU).

How it is built (docs/ANDROID.md §7, as implemented):

- A transient unit `lordos-android-<uid>.service` (systemd-run): `Delegate=yes`, `MemoryMax`, `TasksMax`,
  `DevicePolicy=closed` with `DeviceAllow` only for the three binder nodes, `/dev/fuse`, ptys, `/dev/net/tun` (pasta)
  and the loop devices (the launcher's own mounts), `LimitMEMLOCK=1G`, `LimitRTPRIO=10`, `LimitNICE=40` (hard limits
  Android's init raises to and cannot raise itself). Inside it: `supervisor/`, `android/` (delegated to the
  container's root) and `lordos-net-android.scope` (pasta; the name the LordOS firewall maps to `lordos:android`).
- Namespaces user, mount, pid, ipc, uts, net, cgroup. Android uids 0..0xFFFFF map to host uids from 0x40000000 (+1 Mi
  per person, uid 1000..2023); the user namespace is created with effective uid = that base, so pasta (run as the
  base uid, nothing else on the host) can join it without host privilege.
- `system.img` and `vendor.img`: loop devices (`LOOP_CONFIGURE`, read-only, autoclear) mounted with the new mount API
  (`fsopen`/`fsmount`), read-only, `nodev`, **idmapped** through the container's user namespace (`mount_setattr`), so
  the images stay byte-for-byte Waydroid's and their root-owned files are root inside, an unprivileged uid outside.
- **Mount propagation: private both ways.** The container's mount namespace is made private (`MS_REC|MS_PRIVATE`)
  before anything is mounted, and every bind of a host path (`/data`, `waydroid.prop`, the patched init files, the
  Wayland and sound sockets) is made private with `mount_setattr` while still detached: `open_tree(OPEN_TREE_CLONE)`
  of a shared host mount is a peer of it, so without this Android's own mounts under `/data` (vold binds
  `/data/data` on `/data/user/0` every boot, and init re-shares its tree with `mount rootfs rootfs / shared rec`)
  appeared in the host's namespace (measured on the test VM: 21 stacked binds on
  `/var/lib/lordos/android/<uid>/data/user/0`, `shared:1`, the host `/` peer group). Before Android starts the
  supervisor reads the container's mountinfo and refuses to go on if any mount is shared or a slave; Android's later
  `shared` mounts are then peer groups of the container's own. Private, not slave: nothing the host mounts later is
  meant to reach Android (a future `~/Android` → `/sdcard/LordOS` bind decides its own propagation, private by
  default). `lord-droid stop` and the supervisor's exit check that nothing is left mounted under
  `/var/lib/lordos/android/<uid>` or `/run/lordos-android/<uid>` (`tests/droid_mountprop_vm.sh` on the test VM).
- `/dev` is a private tmpfs mounted from the host's namespace (so its nodes work) with only null, zero, full, random,
  urandom, tty, fuse, ptmx→pts and **new inodes** for binder, hwbinder and vndbinder (the host's own nodes stay root
  0600; no permission change on any host node). `/dev/kmsg` is a FIFO the supervisor reads into the journal.
- Android's first-stage init cannot run in a user namespace (it `mknod`s `/dev/kmsg` etc. and chmods
  `/proc/cmdline`, each failure fatal). The launcher prepares the same tree (devpts, `/dev/socket`, `/mnt`,
  `/debug_ramdisk`, `/second_stage_resources`, proc with `hidepid=2,gid=readproc`, sysfs) and execs
  `/system/bin/init second_stage`.
- Bounding set without `SYS_RAWIO`, `SYS_BOOT`, `MAC_ADMIN`, `MAC_OVERRIDE`. Without `SYS_BOOT`, AOSP init runs in
  its container mode: SIGTERM shuts Android down cleanly (`lord-droid stop` measured clean every time).
  `SYS_MODULE`, `SYS_TIME` and `SYSLOG` must stay in the bounding set: zygote gives system_server `SYS_MODULE` and
  `SYS_TIME` and logd asks for `SYSLOG`, and a capset outside the bounding set kills them. In a user namespace they
  are inert against the host, and the seccomp filter refuses the calls.
- Seccomp (no `no_new_privs`, so Android's file capabilities keep working; init is root in its namespace): kexec,
  modules, `open_by_handle_at`, iopl/ioperm, swap, syslog, acct, quotactl, clock setting, vhangup → EPERM;
  `userfaultfd`, io_uring, perf_event_open, lookup_dcookie, x32 → ENOSYS (ART aborts on EPERM from userfaultfd); any
  other architecture than x86_64/i386 kills the process. Landlock is not used: Android needs its whole root, and the
  host's files are not in its mount tree anyway.
- Two of the image's init files are replaced by edited copies bound over them (see "what breaks").
- Wayland: lord-server's **wp_security_context_v1** (engine `lordos.android`, app id `android`). The launcher makes the
  listening socket (root 0700 directory, socket 0666, reachable only through the container's bind mount at
  `/run/xdg/wayland-0`), and a child running as the person hands it to lord-server over the wire protocol (no
  libwayland). lord-server shows Android's window ("Waydroid", 1280x800) and treats it as a sandboxed client.
- Network: pasta (`--config-net -I eth0 --dhcp-dns`, IPv4, no port forwards) as the container's base uid. Android's
  DHCP client gets the address, gateway and DNS; `ping f-droid.org` works from inside Android.
- pasta opens the container's user and network namespaces at `/proc/<pid>/ns/{user,net}`, where `<pid>` is the
  container's first process: the names Debian's AppArmor profile for pasta (package `passt`,
  `/etc/apparmor.d/usr.bin.pasta`) lets it read. Up to 0.0.4 the launcher bound those two files under
  `/run/lordos-android/<uid>/ns`, which the profile refuses ("Couldn't open user namespace: Permission denied"), so
  **Android had no network wherever Debian's `apparmor` package was installed**. A Debian 13 has it by default; the
  LordOS image doesn't bring it, but Debian's kernel packages recommend it. Nothing of AppArmor's is changed: pasta
  runs under Debian's own profile, in enforce mode.
  The kernel lets the base uid open the two files only once that process is Android's init (until its `execve` it is a
  copy of the root launcher, not dumpable: about 50 ms on the test VM), so pasta's process waits for that, as the base
  uid, up to 30 s, before it becomes pasta. The binds are gone, so nothing is mounted under `/run/lordos-android/<uid>`.
  `tests/droid_net_vm.sh` checks the network and its isolation on a test VM, with AppArmor on or off.
- The gateway is **not** the host's loopback: pasta's default maps traffic to the gateway address onto the host's
  127.0.0.1, which would let any app reach every service listening there (ssh `-L` forwards, a local LLM server,
  CUPS, debug ports). The launcher passes `--no-map-gw --map-host-loopback none` (`droid_pasta_argv` in
  `plan.c`, checked by `tests/droid_test.c`). DNS: DHCP announces the host's nameservers; when the host only has a
  loopback resolver (systemd-resolved, dnsmasq), queries sent to `169.254.0.53` (`--dns-forward`) go to the host's
  first nameserver, the one way into the host's loopback, like LordOS Machines' Shared network. Measured on the test
  VM (passt 0.0~git20250503): a listener on the host's 127.0.0.1 answered Android at the gateway address before the
  change and is refused after; DNS, ping and outgoing TCP still work (that VM's resolvers are public, so DHCP
  announced them directly). With a loopback-only `resolv.conf` (`nameserver 127.0.0.53`), the same arguments make
  pasta announce `169.254.0.53` (checked with `pasta -d` on the development machine; without the change it
  announced the gateway).

Measured on the VM (4 vCPU, software rendering, `prototype/android/measure.sh`):

| | launcher process up | `sys.boot_completed` | home focused |
|---|---|---|---|
| first successful boot (`/data` left by earlier failed attempts) | 55 s | — | — |
| cold page cache | 38 s | 71 s | 73 s |
| warm, run 2 | 26 s | 57 s | 58 s |
| warm, run 3 | 29 s | 53 s | 53 s |

The supervisor's own measurement over five later boots, without the script's polling: 22.6–49.4 s to the launcher
process (the VM shares a busy Proxmox host). Container
setup (namespaces, mounts, Wayland socket) takes 0.02–0.14 s. Memory 60 s after boot: 1277 MiB in the cgroup
(599 MiB anonymous, 554 MiB page cache of the images), peak 1366 MiB, ~1040 tasks; Android reports 3.9 GB total RAM
(it sees the VM's memory, not the cgroup limit). Idle CPU after boot: under 1 % of one core.

What breaks, and what was done about it:

| Problem | Cause | Now | Proper fix |
|---|---|---|---|
| First-stage init aborts | mknod/chmod refused in a user namespace | launcher prepares the tree, starts `second_stage` | keep (documented AOSP behaviour) |
| ueventd exits 4×, Android reboots | asks for a 16 MiB netlink buffer; past `rmem_max` needs `SO_RCVBUFFORCE` (CAP_NET_ADMIN on the host) | edited `ueventd.rc` (128K) bound over the image's | keep, or raise `net.core.rmem_max` (global sysctl; not proposed) |
| bpfloader fails, `reboot_on_failure` | `bpf(2)` needs CAP_SYS_ADMIN/CAP_BPF in the host's namespace | edited `bpfloader.rc`: no reboot, `setprop bpf.progs_loaded 1` | see "Open: BPF" |
| netd can't add eth0 to its network (`networkAddInterface` EINVAL), no routes | Android 13's netd needs its BPF maps | the supervisor adds `ip rule pref 9000 lookup 999` + an on-link default route via pasta inside the container's netns (re-applied every 10 s) | see "Open: BPF" |
| no DNS | pasta sends DNS in DHCP only with `--dhcp-dns` | `--dhcp-dns` | keep |
| `ip6tables-restore: unable to initialize table` | ip6 tables modules not loaded; a user namespace can't load modules | `modprobe` by hand | admin.c, fixed module list (X1) |
| `cannot find interface dummy0` | `dummy` module | `modprobe dummy` | same |
| zygote → system_server abort | seccomp returned EPERM for `userfaultfd` | ENOSYS | keep |
| logd, zygote capset failures | bounding set dropped SYSLOG / SYS_MODULE / SYS_TIME | kept in the bounding set | keep |
| oom_score_adj -1000, ioprio, task profiles, cgroup v1 controllers, perf_event_open, wake alarms | need host privileges | logged, harmless | — |
| no audio | no PulseAudio socket passed | the filtering sound proxy (§9.4) | keep |
| no pointer or keyboard ("Failed to open pipe to InputFlinger") | no `/dev/input` in the private `/dev` | the launcher makes `/dev/input` and the four FIFOs and holds them open (§9.4) | keep |
| camera, sensors | no host-side services | — | A3 |

**Open: BPF.** Android 13's network stack (netd, ConnectivityService traffic accounting, the per-app firewall,
clatd) uses BPF programs that only a process with CAP_BPF/CAP_SYS_ADMIN in the host's namespace can load. Waydroid
works because its container is privileged. Options, none taken yet: (a) a closed root action that loads the image's
BPF objects into a bpffs bound into the container (untrusted ELF parsed by our own loader; the verifier becomes the
boundary; needs review); (b) BPF tokens (kernel 6.9+, Debian's 6.12 has them) — but Android's loader does not pass
tokens, so it would need a patched image; (c) keep the route rule above (apps get the network, but Android has no
per-app traffic stats or per-app network blocking; the LordOS firewall still sees one row for all of Android). For
the MVP (c) is enough; (a) or our own LineageOS build is the long-term answer. Decided 2026-12-06: our own image,
`lordos-android` ([ANDROID-IMAGE.md](ANDROID-IMAGE.md)).

Privileged steps the prototype needs (each becomes a closed `admin.c` action, docs/PHASES.md A1):

1. `modprobe binder_linux devices=binder,hwbinder,vndbinder` (X1).
2. `modprobe ip6_tables ip6table_filter ip6table_mangle ip6table_raw dummy` (fixed list; joins X1). The VM already
   had the IPv4 `iptable_*` and `xt_*` modules from the LordOS firewall.
3. `lord-droid start/stop <uid>` as root (X3): the unit above; `lord-droid run` does, as root: the loop devices and
   idmapped mounts, the private `/dev` nodes, `/var/lib/lordos/android/<uid>/data` (owned by the mapped `system`
   uid), the uid/gid maps, cgroup delegation, the namespaces pasta opens (`/proc/<pid>/ns`), the route rule in the container's
   netns. Nothing else on the host changes.
4. Images root-owned in `/var/lib/lordos/android/images` (X2).

### 9.3 GPU acceleration: the render node (stage A1, 2026-12-06)

**Status: prepared, not measured yet.** The maintainer approved (2026-12-06) one test on his own computer
(Intel UHD 630 on `renderD128`, i915; AMD RX 580 on `renderD129`, amdgpu), offscreen only. Every step of it needs
root (loading `binder_linux`, `lord-droid start`), so it waits for him to run the commands below; numbers go in
the table at the end of this section.

**What Waydroid's vendor image brings** (MAINLINE `lineage-20.0-20261022`, read with `debugfs` from the image file):
Mesa's Gallium driver in one library (`lib64/libgallium_dri.so`, with `libLLVM22.so`, `libdrm_amdgpu`,
`libdrm_intel`, `libdrm_radeon`), `lib64/egl/libEGL_mesa.so` + `libGLESv{1_CM,2}_mesa.so` (and ANGLE),
`hw/gralloc.minigbm_gbm_mesa.so` + `android.hardware.graphics.mapper@4.0-impl.minigbm_gbm_mesa.so`, the older
`hw/gralloc.gbm.so`, `hw/vulkan.{radeon,intel,intel_hasvk,lvp,virtio}.so`, and `hw/hwcomposer.waydroid.so`. So radeonsi
(RX 580) and iris (UHD 630) are both in the image; nothing has to be added to it.

**How lord-droid passes the GPU** (`android/launcher/`, unit tests in `tests/droid_test.c`):

- `lord-droid start --gpu renderD<n> <uid>`: the person names one node; there is no "all GPUs" and no default.
  Without `--gpu`, software rendering (`gralloc=default`, `egl=swiftshader`), as before.
- **Only render nodes, never `card*`.** The name must be `renderD128`..`renderD255` (exactly three digits, so no
  `renderD0128`, no paths). As root the launcher opens `/dev/dri` with `O_PATH|O_DIRECTORY|O_NOFOLLOW`, the node with
  `O_PATH|O_NOFOLLOW` (it never opens the GPU itself), and checks on that descriptor: a character device, major 226,
  minor equal to the name's number (a `card1` renamed or linked as `renderD129` fails: its minor is 1), and the
  kernel's own name for that device number in `/sys/dev/char/226:<n>/uevent` must be `DEVNAME=dri/renderD<n>`.
  A render node gives GPU command submission and buffer allocation only: no modesetting, no DRM master, no access to
  the screen; the kernel isolates each open file's GPU memory.
- **The person's own access decides.** A child that drops to the person (their groups, `setresgid`/`setresuid`)
  reopens that same inode through `/proc/self/fd/<n>` with `O_RDWR`, then closes it; if the kernel refuses (mode,
  `render` group, logind's ACL), Android gets no GPU and does not start. Android never gets a GPU its person could
  not use.
- **No change on the host node.** The container's private `/dev` tmpfs gets a new inode `dri/renderD<n>` (0666,
  owned by the container's root) with that device number, as for binder. The host's `/dev/dri/renderD<n>` keeps
  `root:render 0660`; Waydroid's `chmod 777` is never done.
- **The device filter allows that one node.** The transient unit gets `DeviceAllow=/dev/dri/renderD<n> rwm` (systemd
  resolves it to `c 226:<n>`) under `DevicePolicy=closed`; every other DRM node, `card*` included, stays refused by
  the cgroup even if something inside made a node for it.
- **Per session.** The node exists only in the container's `/dev`, which disappears when Android stops; nothing is
  remembered on the host. In LordOS (admin.c `android-start`, X3) lord-server will open the chosen render node as the
  person and pass the descriptor with `SCM_RIGHTS`; the root side then does the same `fstat`/sysfs checks on the
  received descriptor instead of the name and the reopen-as-the-person step (holding it proves the access). The node
  to offer is the one lord-server itself renders on, or one the person picks in Settings → Android; never chosen by
  Android or by an app.
- Properties (`/vendor/waydroid.prop`): `ro.hardware.gralloc=minigbm_gbm_mesa` (Waydroid's current choice; `--gralloc
  gbm` selects the older HAL for comparison), `ro.hardware.egl=mesa`, `gralloc.gbm.device=/dev/dri/renderD<n>`, and
  `ro.hardware.vulkan` from the node's kernel driver: `amdgpu` → `radeon` (RADV), `i915`/`xe` → `intel` (ANV, Gen 9 and
  later; Gen 7/8 would need `intel_hasvk`), nothing for other drivers.

**The offscreen test** (`prototype/android/gpu-test.sh`, `prototype/android/fetch-weston.sh`): lord-server is not
involved. `lord-droid start --display <socket>` (test only) binds a Wayland socket that the person owns (checked on
the root side: a socket, owned by the person, `o+w`) at the container's `/run/xdg/wayland-0` instead of handing a
`wp_security_context` socket to lord-server. The compositor is Debian's weston 14, unpacked into a directory (not
installed), run as the person, headless, GL renderer on **llvmpipe**, inside `unshare -Urm` with an empty tmpfs on
`/dev/dri`: verified on the maintainer's computer that it opens no DRM node (only `/dev/udmabuf`, which llvmpipe uses
for its buffers) and still offers `zwp_linux_dmabuf_v1` v3, which Waydroid's hwcomposer needs for gralloc buffers
(weston's pixman renderer does not offer it). A nested headless lord-server was tried first and rejected for this
test: even with `LORD_GPU=0` and another `$HOME` it opens both render nodes, reads the person's
`~/.config/lordos/settings.json` and connects to `lord-netperm` and the system bus.

For each mode (`sw`, `renderD129`, `renderD128`) the script boots Android with `--nice 10` (the unit's `Nice=`),
waits for `sys.boot_completed`, records `dumpsys SurfaceFlinger`'s `GLES:` line (the RenderEngine's GL vendor and
renderer), counts SurfaceFlinger's open `/dev/dri` descriptors, scrolls Settings 30 times with `input swipe` and keeps
`dumpsys gfxinfo com.android.settings` (frames, janky frames, 50th/90th/99th percentile frame time, GPU percentiles).
It refuses to start or go on while the load average is 16 or more. At the end it stops Android, kills weston, removes
`/var/lib/lordos/android` (if it was not there before), `/run/lordos-android/<uid>`, and unloads exactly the modules
it loaded.

Root steps for the maintainer (nothing else needs root; images and weston are already prepared as the person in
`/var/tmp/lord-droid-gpu/`, the images SHA-256-checked against Waydroid's OTA list):

```sh
cd <worktree>                                   # a1/gpu, after `make build/lord-droid`
sudo prototype/android/gpu-test.sh "$PWD/build/lord-droid" /var/tmp/lord-droid-gpu/images \
     /var/tmp/lord-droid-gpu/weston /var/tmp/lord-droid-gpu/out sw renderD129 renderD128
```

What that one command does as root, all undone at the end: `modprobe binder_linux devices=binder,hwbinder,vndbinder`
and `modprobe ip6_tables ip6table_filter ip6table_mangle ip6table_raw dummy` (only the missing ones; `modprobe -r` of
the same ones afterwards); root-owned copies of the two images in `/var/lib/lordos/android/images`; three boots of
the transient unit `lordos-android-1000.service` (§9.2: loop devices, idmapped mounts, private `/dev`, pasta); and
`runuser` to start weston as the person. It does not take DRM master, does not open `card*`, does not touch
lord-server, the session, `~/Machines`, the network configuration or sound. Android's network goes through pasta as
in §9.2 (outbound only, no port forwards).

| mode | boot_completed | SurfaceFlinger `GLES:` | SF `/dev/dri` fds | Settings scroll: frames / janky / p50 / p90 / p99 |
|---|---|---|---|---|
| `sw` (SwiftShader) | pending | pending | pending | pending |
| `renderD129` (RX 580, radeonsi) | pending | pending | pending | pending |
| `renderD128` (UHD 630, iris) | pending | pending | pending | pending |

Open questions the run answers: whether minigbm's buffers on amdgpu/i915 are importable by the llvmpipe compositor
(if they are not, Android still renders on the GPU and the `GLES:` line and gfxinfo still answer, but the hwcomposer
may log failed imports; the product does not have this problem because lord-server imports dmabufs on the GPU), and
whether `Nice=10` with `LimitNICE=40` is enough to keep Android's priorities from hurting the desktop.

### 9.4 Sound, microphone, clipboard and input (stage A1, 2026-12-06)

Tested on VM 148 `lbr-droid` with `lord-droid start --multiwin 1000` (branch `a1/audio-clipboard`). The VM had no
sound card: a PipeWire null sink ("Test speaker") and a null source ("Test mic") stood in for them; the session's
default sink and source were LordOS's noise-reduction filter on top of them. Apps from F-Droid, downloaded and
hash-checked by `lordos-bridge-store download`: Metronome (`com.bobek.metronome` 2.3.0) and Fossify Voice Recorder
(`org.fossify.voicerecorder` 1.7.5). Screenshots: `~/Pictures/LordOS QA/lordos-bridge-a1/` on the maintainer's machine.

#### How Waydroid does it, and why we don't

Waydroid's audio HAL (`audio.primary.waydroid.so`) is ALSA's PulseAudio plugin over libpulse inside the vendor
image; it connects to `$PULSE_RUNTIME_PATH/native`, from the property `waydroid.pulse_runtime_path`. Waydroid binds
the person's `pulse/native` socket into the container. That socket is the whole PulseAudio API: whoever reaches it
can load modules (`module-loopback`, `module-native-protocol-tcp`), record any source including the monitor of what
other apps play, move, mute or kill other apps' streams, change the system volume, and set its own name. In
Waydroid's container every Android app could reach it (no SELinux in a container like ours).

#### What lord-droid does: a filtering proxy (`android/launcher/pulse.h`, `pulsefilter.c`, `pulseproxy.c`)

- The launcher makes a socket of its own, `run/pulse/native` (root 0700 directory, socket 0666), bound into the
  container at `/run/pulse/native`; `/run/pulse` is `system:audio 0750`, so only Android's `system` uid and the
  `audio` group (the HAL) reach it, not apps. `waydroid.pulse_runtime_path=/run/pulse`.
- A child of the supervisor relays each connection to the person's `/run/user/<uid>/pulse/native`. It runs as the
  person (it has to reach their socket), not dumpable, `no_new_privs`, with a seccomp allowlist (no open, no exec,
  `socket()` only for AF_UNIX), in the service's `supervisor/` cgroup, killed with the supervisor. It runs in a mount
  namespace whose root is a tmpfs holding only the person's socket (at `/native`) and a network namespace of its
  own, so a parser bug can reach pipewire-pulse and nothing else of the person's (no other socket in
  `/run/user/<uid>`, no abstract sockets). That socket is opened **as the person** (`O_PATH|O_NOFOLLOW`, checked to be
  a socket the person owns) and handed to root over a socketpair for the bind mount: root never resolves a path in
  the person's runtime directory.
- Packet by packet (PulseAudio's 20-byte descriptor + tagstruct; frames capped at 1 MiB, each command parsed whole
  with bounds checks):
  - **Handshake**: AUTH must come first; protocol ≥ 13; the shm and memfd flags are cleared both ways, so no shared
    memory and no srbchannel: every byte passes through the filter; a server packet that starts one ends the
    connection; fds sent with a packet are dropped (recv without a control buffer).
  - **Identity**: SET_CLIENT_NAME is replaced, whatever Android sends: `application.name=Android`,
    `application.id=org.lordos.android`, `application.icon_name=android`, `application.process.id=<the proxy's pid>`,
    `application.process.binary=lord-droid`. Stream properties are an **allowlist**: `media.name`, `media.title` and
    a plain-word `media.role`; everything else is dropped, so no `application.*` / `window.*` (pipewire-pulse merges
    a stream's keys over the client's) and no routing key (`target.object`, `node.*`, `stream.capture.sink`,
    `media.class`, `pipewire.*`) that could point a recording at a monitor or another app's output.
  - **Allowlist**: create/delete its own playback stream, its own stream controls (cork, flush, trigger, prebuf,
    drain, buffer attributes, rate, name), latency queries, server info, sink lookup/info. Record stream, source
    lookup/info: only while the microphone is allowed. Everything else (modules, other clients' streams, volumes,
    defaults, sample cache, subscriptions, card profiles, extensions, proplist updates, a second AUTH) is answered
    `PA_ERR_ACCESS` by the proxy and never reaches the server.
  - **Devices**: a playback's sink and a recording's source (index and name) are replaced by "the default", and a
    recording's `direct_on_input` by "none", so Android can't pick a monitor, another app's stream or another sink.
- **Microphone, off by default.** `run/mic` (root-owned) holds `0` or `1`; the proxy keeps a read-only fd opened
  before dropping root and re-reads it every second. `lord-droid start --mic` starts with it allowed;
  `lord-droid mic-on|mic-off <uid>` flips it while Android runs. Turning it off closes every connection that
  recorded (the HAL reconnects; its next recording is refused). In LordOS this becomes the person-only switch
  Settings → Android → Microphone (an `android-start` argument plus an `android-mic on|off` verb, both admin.c).
- Waydroid's HAL leaves a connection behind after every failed input open, and retries several times a second while
  an app records with the microphone off. The proxy keeps at most 32 connections and, when full, closes the one quiet
  the longest (a playing stream is never quiet).
- **Nothing waits on the proxy** (LordOS QA 2026-12-14, "stop failed"): a refused command is answered in the same
  pass of the relay loop (measured under its seccomp filter by `tests/pulse_relay_test.c`: well under a millisecond,
  also while the server has not answered the handshake), and the connection to the server is non-blocking: a server
  whose accept queue is full makes the new client's connection close at once instead of stalling the one-threaded
  relay for every client. The proxy logs why a client ended (client or server left, bad packet, microphone taken
  back, too many connections) with its times when a command was refused or the handshake was never answered, and a
  handshake the server took over 1 s to answer. On the Android side every wait of the pulse plugin has a deadline
  (image patch external/alsa-plugins 0001: 2 s connect, 2 s stream state, 5 s operation) and the HAL's capture open
  gives up after 2.5 s in all (hardware/waydroid 0023), then records silence as with the microphone off.

Measured:

| | Result |
|---|---|
| Playback | Metronome's ticks reach the default sink (captured from its monitor: one click every 0.8 s, peaks present). PipeWire shows **one client "Android"** (`application.id org.lordos.android`, pid = the proxy) with one stream "Android" (`ALSA Playback`, S16LE stereo 48 kHz). |
| Latency | Android's mixer and HAL buffer 1024 frames (21.3 ms); pulse `tlength` 4096 bytes (21.3 ms); PipeWire node latency 1024/48000 (21.3 ms): **~64 ms of buffering** on the path. The app's own AudioTrack timestamps put write → output at **72–113 ms**. No underruns; the VM was overloaded (load 9, 2 GB after ballooning, 34 % I/O wait), so this is an upper bound. |
| Microphone off | Voice Recorder's recording: the proxy refuses CREATE_RECORD_STREAM, the HAL logs `start_input_stream failed` and the app records silence; no capture stream exists in PipeWire. |
| Microphone on | A capture stream "Android" (`ALSA Capture`, 16 kHz) linked to the default source; LordOS's **microphone indicator lights** in the menu bar. |
| Turning it off | `mic-off` → the capture stream is gone in **1.4 s** (the proxy's one-second check plus the HAL's reconnect). |
| Refused commands | 23 kinds tested in `tests/pulse_test.c`; on the VM the HAL never needed one outside the allowlist for playback. |

#### Clipboard

Waydroid's hwcomposer (`hwcomposer.waydroid.so`) serves the HIDL `vendor.waydroid.clipboard@1.0::IWaydroidClipboard`
and speaks the standard `wl_data_device`: Android's ClipboardService calls `sendClipboardData` when something is
copied (the hwcomposer offers it as a `wl_data_source` with `text/plain;charset=utf-8` and calls `set_selection`) and
`getClipboardData` when an Android app pastes (the last selection lord-server offered it). No Waydroid Python, no
`wl-clipboard` on the host. Nothing in the launcher was needed.

| | Result |
|---|---|
| Android → LordOS | **Works.** Text copied in Markor's search field reached the session clipboard (`RP_CLIP 'LordOSclip123'` on the session's remote socket, `prototype/android/clip.py watch`) and pasted into LordOS's Terminal. |
| LordOS → Android, Android not focused | **Not delivered**: a text set on the session clipboard while no Android window had the keyboard did not reach Android; a paste there gave Android's own last copy. lord-server offers the selection only to the client with the keyboard and an offer is good only for that generation while focused, so Android can't read the clipboard in the background. |
| LordOS → Android, focused | Worked in the A0 run (§9, pasted into F-Droid's search). Not re-run here: during this run lord-server showed no Android window (the hwcomposer committed only 1x1 buffers, a window issue being worked on separately). |
| Size | lord-server reads a selection up to 16 MiB (`CLIP_MAX`); Android's ClipboardService has its own Binder transaction limit (~1 MB). |

What LordOS's rules don't yet cover for Android (hooks, below): lord-server accepts `set_selection` from any client
without checking focus or the serial, so a **background Android app** that copies (Android lets background apps
write the clipboard) replaces the person's clipboard; and a text marked sensitive in LordOS (a password copied from
Passwords) is offered to Android like to any focused client.

#### Input FIFOs

Waydroid's hwcomposer writes the Wayland input it receives into FIFOs in `/dev/input` (`wl_touch_events`,
`wl_keyboard_events`, `wl_pointer_events`, `wl_tablet_events`), which Android's InputFlinger reads; without
`/dev/input` it logs "Failed to open pipe to InputFlinger" and Android gets no input (found by the wm agent). The
launcher now makes `/dev/input` (`system` 0775) and the four FIFOs (`system` 0660) in the private `/dev` before init.
Measured trap: Android's init scans `/dev/input` at `KeychordInit` and opens every entry read-only; on a FIFO without
a writer that open **blocks init itself** and Android hangs (seen twice, both with pre-made FIFOs and with the
hwcomposer making them). The supervisor therefore keeps each FIFO open read-write for Android's lifetime: init's open
returns, the evdev ioctl fails, init closes it; InputFlinger still reads everything (the supervisor never reads).
Boot with them: launcher up in 20.7 s.

#### LordOS-side hooks this needs (proposals, each for review)

| # | Hook | Why |
|---|---|---|
| X27 | pwguard + the privacy indicator: a PipeWire/pulse client whose verified pid (pipewire-pulse's `application.process.id`, checked like a Flatpak's: the process holds that many pulse connections) lives in `/system.slice/lordos-android-<uid>.service/` (root-owned) is the app `lordos:android`, named "Android" | today LordOS shows "Un programa desconocido" for Android's microphone and can't turn it off from the popover (screenshot 05); with this, "no microphone" in Settings → Privacy applies to Android like to any app, and the popover's Stop calls `android-mic off` |
| X28 | admin.c `android-mic on\|off` (uid from the session; writes `/run/lordos-android/<uid>/mic`) and `android-start` carrying the person's saved choice; the switch is person-only (Hands can't flip it) | the person's microphone permission for Android, off by default |
| X29 | lord-server: accept `set_selection` from a sandboxed client (security-context engine set, as `lordos.android`) only while it has the keyboard, or within a short time of its last input serial | stops background Android apps from overwriting the clipboard |
| X30 | lord-server: don't offer a selection marked sensitive (`term_clipboard_sensitive`) to `lordos.android` clients | passwords copied in LordOS stay out of Android |
| — | nothing new for the sound socket itself: the proxy is part of `lord-droid` (X6); it runs as the person, not root | |

Files between LordOS and Android apps (drag and drop, "Share with an Android app", Share → LordOS) are hooks S1–S7,
approved 2026-12-07: docs/proto/android-share-dnd.md (§9 is the wire contract). They need the `~/Android` →
`/sdcard/LordOS` bind (§7, X6) in `lord-droid`'s container.
