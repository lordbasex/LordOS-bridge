# lordos-android: LordOS's own Android image

Status 2026-12-13: **built and working as TEST images.** LineageOS 23.2 (Android 16), `userdebug`, test-keys,
labelled "TEST — not for release", built on the build host (the maintainer's PC, 20 threads; §5).
- Round 14 boots faster and idles in less memory than Waydroid's VANILLA image (§4.1).
- Round 15 is 64-bit only and smaller (§4.2).
- Working: Android's own networking (§3.3), LordOS branding (§7), each app as its own freeform LordOS window
  (hwcomposer patches 0001–0010 under `patches/lineage-23.2/hardware/waydroid/`), copy and paste both ways,
  drag-resize, icons, file sharing.
- Signed releases go through `sign.sh` (§6). It is not yet run with our real keys.
- The Android 17 port (LineageOS 24.0) is in progress on its own branch (§11): first TEST image built 2026-12-13.

Status 2026-12-06 (kept for history): recipe written (build, pinned sources, fail-closed signing), not built yet.
Decision (maintainer, 2026-12-06): instead of a root action that loads Android's BPF programs (docs/ANDROID.md §9.2,
"Open: BPF" option a), LordOS builds its own Android image, patched to run in lord-droid's unprivileged user-namespace
container. `lordos-android` is the technical name (product, build target, image files, branch, directory). Recipe:
[`image/lordos-android/`](../image/lordos-android/).

## 1. What changes compared with Waydroid's images

| | Waydroid VANILLA (today, §9.2 of ANDROID.md) | lordos-android |
|---|---|---|
| Base | LineageOS 20 (Android 13), security patch level frozen at 2026-02-01 | latest LineageOS that runs in the container (§2) |
| ueventd | edited `ueventd.rc` bound over the image at start | patched in the image (128K netlink buffer) |
| bpfloader | edited `bpfloader.rc` bound over the image, `setprop bpf.progs_loaded 1` | no reboot on failure, BPF token or no-BPF mode (§3) |
| Routing | the supervisor adds `ip rule pref 9000` + a default route every 10 s | netd sets up its own routes (§3.3) |
| Packages | phone, SMS, Bluetooth stubs, gallery, music, browser, launcher… | only what a desktop container needs (§4) |
| Signing | Waydroid's / LineageOS test keys | our own keys, kept only on the build VM (§6) |
| Branding | LineageOS / Waydroid | LordOS crown boot animation, LordOS wallpaper and accent, "LordOS" model (§7) |

## 2. Which Android: evaluation and recommendation

Checked on 2026-12-06 against LineageOS's and Waydroid's public repositories and source.android.com.

| Base | Android | Security patches | Waydroid container tree | Kernel 6.12 (Debian 13) |
|---|---|---|---|---|
| LineageOS 20 | 13 | **ended** (last bump 2026-02-01, last commit 2026-02-02) | `lineage-20`, stable (what we run today) | works (measured) |
| LineageOS 21 | 14 | **ended** (branch idle since 2025-03) | none | — |
| LineageOS 22.2 | 15 | yes (2026-11-01 bump) | none | supported (`android16-6.12` is listed for 15/16/17) |
| LineageOS 23.2 | 16 | yes | `dev/lineage-23.2`, active (commits up to 2026-11-30) | supported |
| LineageOS 24.x | 17 (June 2026) | yes (current) | **none** (no upstream branch, no community fork found) | supported: Android 17 lists `android16-6.12` among its kernels (`android13-5.10`/`android12-5.10` drop at 17 QPR1) |

What matters for the container, per version:

- **Kernel.** The container uses the host's kernel, so Android sees Debian's 6.12, not a GKI kernel. Android 17
  still supports 6.12-based kernels. What a GKI kernel adds and Debian's does not (vendor hooks, some binder and
  memory-management extras) is already missing today on 13 and Waydroid copes; new Android 17 users of GKI-only
  features are the first thing to check on the first boot (`logcat`, `dmesg` from the supervisor).
- **Binder.** Debian loads `binder_linux` without binderfs; Android 16+ uses binder freeze notifications, which are
  in mainline 6.12. Waydroid's `dev/lineage-23.2` already runs on non-binderfs hosts.
- **BPF.** Since Android 14 the BPF loader is `netbpfload` inside the Tethering (Connectivity) APEX, and netd,
  ConnectivityService and the per-app firewall depend on its maps even more than on 13. Our fix (§3.2) moves from
  `system/bpf` to `packages/modules/Connectivity`; the idea is the same.
- **APEX / updatable modules.** No Google Play system updates in our image: every APEX is built by us, signed with
  our keys and updated with the image (§8). That also lets us patch the Connectivity APEX.
- **16 KB pages.** Only an ARM concern; x86_64 kernels and images stay 4 KB. Apps built 16 KB-aligned run fine on 4 KB.
- **App compatibility.** Play-distributed apps target recent SDKs and drop old Android over time; a 13 base already
  loses some. 17 gives the longest life.

**Recommendation: LineageOS 24 (Android 17) as the product base, reached in two builds.**

1. First build `BASE=lineage-23.2` with Waydroid's `dev/lineage-23.2` tree plus our patches. It isolates our container
   patches (§3) from a version port, and it is already a supported, patched Android 16.
2. Then port Waydroid's 23.2 device/vendor tree to `lineage-24.x` ourselves (a fork in a LordOS GitHub repository,
   pinned in `manifests/waydroid.lock` like Waydroid's own; creating it needs the maintainer's OK), and switch the product to 24.
   One major-version jump of a container device tree is mostly build flags, sepolicy and HAL interface versions.
3. Fall back to 23.2 (16) if 24 hits a host-kernel feature Debian's 6.12 lacks; 22.2 (15) has no advantage over 23.2
   (both patched, 23.2 has Waydroid's tree), so it is not a target.

Effort, at agent pace, **once a build host exists** (§5): first sync ~1–3 h (bandwidth); a full
`systemimage vendorimage` build ~2–4 h on 16 cores/64 GB (~4–6 h on 32 GB with fewer jobs), incremental 10–40 min.
23.2 + our patches to a boot in the container: ~1 day of wall-clock (3–5 build cycles). The 24 port: ~1.5–3 more
days (porting, 4–8 build cycles). LineageOS 20 is kept only as the patch-validation base the recipe already supports
(`patches/lineage-20/`), because it is the one that boots today; it is not to be shipped (no security patches).

## 3. Container patches

### 3.1 ueventd
`uevent_socket_rcvbuf_size 16M` needs `SO_RCVBUFFORCE` past `net.core.rmem_max`, i.e. CAP_NET_ADMIN in the host's
namespace. Patched to 128K (`patches/lineage-20/system/core/0001-ueventd-container-rcvbuf.patch`). Same line in
16/17 (`system/core/rootdir/ueventd.rc`).

### 3.2 BPF loader
Patch `bpfloader.rc` (13) / the `netbpfload` service (14+): drop `reboot_on_failure`, drop the write to the host-wide
`unprivileged_bpf_disabled` sysctl (`patches/lineage-20/system/bpf/0001-bpfloader-rc-container.patch`). Then, in the
loader (C++, written on the build VM against the real tree):

1. **BPF token (preferred).** Kernel 6.9+ (Debian's 6.12 has it) lets a privileged process create a bpffs whose
   superblock belongs to the container's user namespace with `delegate_cmds`, `delegate_maps`, `delegate_progs` and
   `delegate_attachs` set; inside the container, `BPF_TOKEN_CREATE` on that bpffs gives a token that `BPF_MAP_CREATE`
   and `BPF_PROG_LOAD` accept. The loader opens `/sys/fs/bpf`, creates the token and passes `token_fd` /
   `BPF_F_TOKEN_FD`. Cgroup programs attach to the container's own delegated cgroup subtree only. Host side, this
   needs **one new privileged step** in `lord-droid run` (create the bpffs with a fixed, minimal delegation list for
   the program types Android's network stack uses: cgroup_skb, cgroup_sock, cgroup_sock_addr, sched_cls,
   socket_filter; tracing types are not delegated). That is a new exception (admin.c / X3) and needs the maintainer's review. Risk to weigh: the BPF
   verifier becomes reachable from the container's root (historically a source of kernel bugs), limited by the
   delegation masks.
2. **No-BPF mode (fallback, no host change).** If `BPF_TOKEN_CREATE` fails, the loader sets
   `lordos.bpf.mode=none` and `bpf.progs_loaded=1` and exits 0. netd / Connectivity then skip their BPF maps
   (`TrafficController`, `BpfHandler`, clat BPF offload) behind that property, and use the iptables paths that the
   container's own network namespace allows (CAP_NET_ADMIN over its netns is ours):
   - **per-app blocking**: `xt_owner` (`-m owner --uid-owner`) chains in the container's netns (the pre-BPF
     `fw_standby`/`fw_dozable`/`fw_powersave` design),
   - **per-app accounting**: per-uid counters (one rule per uid in a `lordos_acct` chain, read by netd's stats
     provider) instead of the `stats_map`.
   Both work only inside the container's netns and never touch the host's tables.

### 3.3 Native routing (no supervisor route workaround)
On 13, netd's `networkAddInterface` returns EINVAL for eth0, so no per-network table is filled and the supervisor
adds `ip rule pref 9000` + a default route by hand. The path is `NetworkController::addInterfaceToNetwork` →
`PhysicalNetwork::addInterface` → `RouteController::addInterfaceToPhysicalNetwork` → `modifyPhysicalNetwork`
(`ip rule` with fwmark/uid ranges + `iptables -t mangle` incoming-mark rule) → clsact qdisc (non-fatal). The EINVAL
has not been pinned to one call yet; the first boot of our build runs with netd's verbose logging to find it
(candidates: the mangle rule when a table is missing, an `ip rule` attribute the netns refuses, or a BPF map write
on the same path in Connectivity). The fix goes in netd / Connectivity, and the supervisor's route loop is then
removed from `android/launcher/`. Goal check (§9): `ip rule` and `ip route show table eth0` inside the container
show netd's own rules, `ping` and F-Droid's index work, and the supervisor log shows no route re-apply.

### 3.4 init, capabilities, seccomp
First-stage init stays skipped (the launcher prepares the tree and starts `second_stage`, documented AOSP behaviour).
In the image: drop `write` commands to host-wide `/proc/sys` paths from the rc files (they fail harmlessly now, but
each is noise in the log), keep `SYS_MODULE`/`SYS_TIME`/`SYSLOG` requests unchanged (the launcher's bounding set keeps
them inert), and teach ART to treat `userfaultfd` ENOSYS as "no uffd GC" (already the case; the launcher's seccomp
answer stays ENOSYS).

### 3.5 APEX activation (found on the first 23.2 boot, 2026-12-07)

**Observed** on VM 148, in both runs (with and without `--native-route`). `apexd-bootstrap` waited 20 s for
`/dev/loop-control` (`No such file or directory`), and then every APEX failed with
`DM_DEV_CREATE failed for [...]: Bad file descriptor`, because there is no `/dev/device-mapper` either.
`apexd-bootstrap` is `reboot_on_failure`, so init shut Android down
(`reboot,bootloader,bootstrap-apexd-failed`). lord-droid's `/dev` holds neither node; it creates only null, zero,
full, random, urandom, tty, fuse, the binder nodes, kmsg and an optional render node. The boot never reached
netd, HOME or the network.

**From the 16 tree** (`system/apex/apexd/apexd.cpp`). A pre-installed APEX is mounted from a loop device over
the `.apex` payload. The dm-verity wrapper is skipped for pre-installed APEXes (they sit on the verified
system partition), but loop is always used. There is no flattened-APEX code left in apexd or the build system:
no `flatten` anywhere under `system/apex/apexd`. Android 13 images (Waydroid's lineage-20) ship flattened
APEXes as plain directories, which is why they boot in lord-droid.

**Inferred, not tested.** Even with the nodes added, a user namespace cannot configure loop devices (loop and
device-mapper ioctls need CAP_SYS_ADMIN in the host's namespace), and Waydroid works only because its LXC
container is privileged. Adding the nodes to the container would be a security change that needs the
maintainer's review, so it was not tried. If this holds, it applies to every Android 14+ base, 17 included.

Options:
1. **Host-side activation in lord-droid.** This is a new privileged step and needs the maintainer's review
   (admin.c/X3 exception). Before starting Android, the root side reads each `/system/apex/*.apex` of the
   verified image. It loop-mounts the payload read-only and idmapped, like `system.img`, at
   `/apex/<name>@<version>` and `/apex/<name>`, writes `/apex/apex-info-list.xml`, and apexd's bootstrap is
   patched to accept that tree. dm-verity is not needed, because apexd itself skips it for pre-installed APEXes.
   Cost: about 40 more loop devices per start, and root-side parsing of the APEX zip header (fixed-format data
   from the verified image).
2. **Image-only flattened mode (no host change).** At build time the payloads are unpacked into
   `/system/apex/<name>/` directories, and apexd gets a flattened activation (bind mounts, no loop) ported from
   Android 13's apexd, which still had one. This is a port, not a revert, and the patch must be carried on every
   base. Updatable-APEX features are lost, and we do not use them: LordOS updates the image as a whole (§8).
3. Not recommended: a privileged container (Waydroid's model).

Recommendation: (2), because it keeps the container unprivileged with no new exception. Estimate at agent pace:
1–2 days (port the flattened path into apexd 16, build-time unpacking, 3–5 incremental builds of 30–60 min).
(1) is smaller in code but adds a root-side step.

**Done: option (2)** (apexd patch `0001-apexd-flattened-payloads`, `ro.lordos.apex.flattened`). Payloads are
unpacked in two places, with the same result:
- TEST images: `build-host.sh build` runs `flatten-apex.py` on `$OUT`.
- Signed releases: `sign.sh` runs `signing/flatten_target_files.py` on the signed target-files, after the
  signature checks and before the images are made (§6). It unpacks the signed payloads, not the build's.

A release whose image holds any `.apex` without its unpacked payload fails in `sign.sh` and is never written.

## 4. What is removed, and why

Removed by `LordOSSlim` (`device/lordos/lordos_android_x86_64/Android.mk`, `LOCAL_OVERRIDES_PACKAGES`). To re-add one,
delete its name there and rebuild. Module names were re-checked against LineageOS 23.2's `installed-files.txt`
(2026-12-07) and are checked again on each base move. Names that 23.2 no longer builds stay in the list (harmless).

| Removed | Why | Re-add when |
|---|---|---|
| Dialer, Contacts, Messaging, Stk, CellBroadcastReceiver(Module), CarrierConfig, EmergencyInfo, SimAppDialog, CarrierDefaultApp, CallLogBackup | no modem, SIM or phone number in a desktop container; `config_voice_capable`/`config_sms_capable` false, `ro.radio.noril=1` | never for calls; Contacts if apps need a contacts UI (the ContactsProvider stays) |
| Bluetooth, BluetoothMidiService | LordOS handles Bluetooth on the host; Android has no adapter (Waydroid already removes them) | a future host BT bridge |
| NfcNci, Tag | no NFC hardware | never |
| Gallery2/Glimpse, Eleven/Music, Recorder, Jelly, Etar/Calendar, Aperture/Camera2, AudioFX | LordOS has its own photos, music, browser, calendar, camera and audio apps; the providers (Media, Calendar) stay | an app that needs the stock intent handler and has no alternative |
| Updater | the image is updated by LordOS as a package (§8), not over the air | never |
| Trebuchet, Launcher3(QuickStep) | LordOS's Dock and launcher show Android apps; replaced by `LordOSHome`, an empty HOME activity Android needs to finish booting | never (LordOSHome stays) |
| LiveWallpapersPicker, LiveWallpapers, MagicSmokeWallpapers, ThemePicker, WallpaperPicker2, Backgrounds | the wallpaper is LordOS's own, fixed | never |
| PrintSpooler, PrintRecommendationService, BuiltInPrintService | printing goes through LordOS; Android's print stack is idle code | an app that must print from Android (first check that PrintManager tolerates its absence on the first boot) |
| LatinIME | LordOS provides input (hardware keyboard and the LordOS IME); the MVP already had to disable it | if an Android app needs an on-screen IME before the LordOS IME bridge exists |
| LineageCustomizer, Profiles, Seedvault, SpareParts, Terminal | setup wizard, profiles, backup and debug tools not used in a container | never (backup is LordOS's) |
| LineageSetupWizard (overridden by `LordOSHome`, which marks the device set up on its first start; AOSP's `Provision` cannot stand in, the wizard's own overrides remove it too) | LordOS sets the device up; the wizard's "Welcome to LineageOS" blocked HOME and every app start | never |
| DeskClock, ExactCalculator, Twelve (music), Camelot (PDF), PhotoTable, BasicDreams, EasterEgg, AvatarPicker | LineageOS 23.2 user apps and screensavers; LordOS has its own clock, calculator, music, PDF and photo apps | an app that needs the stock intent handler |
| WaydroidUpdater, DeviceAsWebcam (overridden by `LordOSHome`: a Soong module LordOSSlim's Make overrides do not reach) | the image is updated by LordOS (§8); a container has no USB gadget to act as a webcam | never |

Kept: framework, SystemUI (needed for windows and notifications), Settings, PackageInstaller and
PermissionController, WebView, DocumentsUI and the external storage provider, MediaProvider, Calendar/Contacts
providers, LineageParts (LineageSettingsProvider depends on it; LiveDisplay and Trust have no HAL here and do
nothing), the audio, graphics (gralloc/mesa/swiftshader) and Wayland HALs we bridge, the camera and sensor HAL stubs
(feature XMLs stay until our bridge exists, then they are replaced). **Fonts and locales are kept**: apps render text
in any language, and the CJK fonts are the main size cost but removing them breaks content, not chrome.

Added: `LordOSIconExport` (`device/.../apps/LordOSIconExport`), a persistent platform-signed app with no activity
that writes each launchable app's icon (256x256 RGBA PNG, drawn as in ANDROID.md §3.2) and `apps.list` into
`/data/lordos/icons` for `lord-droid-wm` (`--list`). It runs as the system uid only to write under `/data`, requests
no permission and opens no socket. Lineage's own `WayDroidService` keeps writing `/data/icons`; we do not read it.

Measurements to fill on the first build (target: smaller and faster than Waydroid VANILLA):

| | Waydroid VANILLA (LineageOS 20, Android 13) | lordos-android TEST, round 13 (LineageOS 23.2, Android 16) |
|---|---|---|
| Download (system + vendor) | 847 + 190 MB (zip) | about 1091 + 200 MB (gzip -6 of the images; no download format chosen yet) |
| On disk | 1.83 + 0.56 GB | 2.58 + 0.64 GB |
| Boot to `sys.boot_completed`, warm, same VM | 12.4, 12.6, 11.9 s (earlier run: 12.9, 12.4 s) | 14.9, 24.2, 15.5 s |
| Memory 60 s after boot, nothing launched (service cgroup `memory.current`) | 1782, 1781, 1796 MiB (earlier run: 1796, 1782 MiB) | 1987, 1904, 1973 MiB |

Method (2026-12-08): the local test VM (8 vCPU, 16 GB, no GPU, software rendering), the same `lord-droid` build for
both images, `--multiwin` (ours also `--native-route`), each image's own warm `/data`; per boot: stop, start, time until
`sys.boot_completed` is 1, then 60 s with nothing launched, then the service cgroup's `memory.current`. The host's disk was
quiet (IO pressure "full" under 0.2 %). The first boot after swapping images is not counted (VANILLA's was 19.2 s and
2686 MiB). The older VANILLA figures (55 s, 1277 MiB) were taken on VM 148 (4 vCPU, 6 GB, balloon) and are not comparable.
Result: the image is not yet smaller or faster than VANILLA: about 3 s slower to boot and about 190 MiB (11 %) more memory,
on a newer Android (16 against 13). With F-Droid and DocumentsUI open the cgroup reads 3.2–3.3 GB after a first boot and
2.4 GB after a warm one (boot-check).

### 4.1 Round 14: lighter and faster (each change with what it saves)

Profile (2026-12-08, local test VM, warm boot, 60 s idle; `dumpsys meminfo`, boot events, SystemServerTiming):
our image ran 95 processes (1611 MiB PSS) against VANILLA's 87 (1389 MiB). Boot lost 7.2 s in system_server's
`WaitForDisplay`, waiting for SurfaceFlinger to precompile its shader cache.

| Change | Where | Saving (measured) |
|---|---|---|
| `service.sf.prime_shader_cache=0`: SurfaceFlinger no longer compiles 140 shaders at boot (10 s with SwiftShader) | product properties | WaitForDisplay 7229 ms -> 16 ms |
| 64-bit only: `ro.zygote=zygote64`, `ro.product.product.cpu.abilist64=x86_64` (no 32-bit zygote; ABI list `x86_64`) | product properties | 32-bit zygote 137 MB PSS with no children, SecondaryZygotePreload 979 ms; cgroup 60 s after boot 1988 -> about 1700 MiB |
| No Bluetooth: `android.hardware.bluetooth` and `bluetooth_le` declared unavailable (`lordos-no-bluetooth.xml`), the simulated Bluetooth HAL left out (Waydroid device patch 0003: device.mk and VINTF manifest) | product permissions, device patch | Bluetooth app 31 MB and HAL 16 MB PSS; cgroup 1700 -> 1654 MiB |
| Mainline apps inside APEXes disabled once by LordOSHome (`TRIM_PACKAGES`, keyed on `lordos_trim_applied`): Health Connect controller, RKP app, AdServices, OnDevicePersonalization, FederatedCompute | LordOSHome (CHANGE_COMPONENT_ENABLED_STATE, privapp allowlist, `<queries>` for package visibility) | with the next row, cgroup 1654 -> 1552–1610 MiB (3 boots) |
| Left out of the image: DeviceDiagnostics (15 MB PSS, 15 MB apk), SimpleSettingsConfig and SimpleDeviceConfig (9.5 + 9.4 MB PSS) | LordOSSlim | see the previous row |
| SystemUI compiled `speed-profile` instead of `speed` (tried at run time) | — | none: with no profile it falls back to `verify`, idle memory unchanged; not done |

Without the ABI list, `ro.zygote=zygote64` alone made system_server retry the secondary zygote's socket for
60 s and restart (tried and rejected). 32-bit-only x86 apps no longer install; ARM apps never could. An init rc running
`cmd package disable` after boot was tried first: its shell exited with status 6 within 2 ms, so LordOSHome does it.
Hot-swap note: with a warm `/data`, Android keeps its parse of a swapped APK in `/data/system/package_cache`; clear
it before the boot that should see the new APK.

Result (2026-12-08, full build of image/build-23.2 with these changes plus the share apps and the vold
pass-through patch; same VM and method as §4: warm boots, time to `sys.boot_completed`, the service cgroup's
`memory.current` 60 s after boot, IO pressure under 0.2 % during the runs):

| | Warm boot | RAM 60 s after boot |
|---|---|---|
| lordos-android, round 14 | 8.3 / 8.3 / 7.3 s | 1641 / 1688 / 1695 MiB |
| Waydroid VANILLA | 12.9 / 13.0 / 13.1 s | 1803 / 1790 / 1792 MiB |
| lordos-android, round 13 (§4) | 14.9 / 24.2 / 15.5 s | 1987 / 1904 / 1973 MiB |

Both goals are met: boot is about 37 % faster than VANILLA and idle memory about 110–150 MiB lower. The round 13
24.2 s boot was not seen again in a quiet window; each boot's event timeline is now kept, so a slow one can be
explained. System image 2562 MB (round 13: 2578).

Still open, disk only: every pre-installed APEX is shipped twice (`.apex` 437 MB, unpacked payload 431 MB; apexd
still checks the `.apex`, so dropping it is a verification-design change that needs approval), WebView carries a
32-bit library (144 MB), `/system/lib` (127 MB) is only for 32-bit code (a 64-bit-only build drops it: Waydroid's
board sets `TARGET_2ND_ARCH`, so this is a full rebuild), ringtones and alarms take 35 MB.

### 4.2 Round 15: smaller on disk (2026-12-13)

| Change | Where | Saving (measured) |
|---|---|---|
| 64-bit only: Waydroid's `x86_64_only` product (`core_64_bit_only.mk`) and no second arch in our board. The x86_64 board's Mesa drivers stay (Waydroid's x86_64_only board drops radeonsi and i915) | product inherit, `BoardConfig.mk` | no `/system/lib` (128 MB), no `/vendor/lib` (287 MB, mostly 32-bit Mesa), no 32-bit binaries in the APEXes |
| The camera provider 2.7 external service builds 64-bit when there is no 32-bit arch (`compile_multilib: "prefer32"`). Same service, rc and behaviour as round 14 | `hardware/interfaces` patch 0001 | (needed for the line above) |
| WebView keeps only its 64-bit library (`strip_unused_jni_arch`). Re-signed with the build's default certificate, as before | `external/chromium-webview/patches` patch 0001 | `lib/x86` of the APK, 144 MB |
| One ringtone and one alarm, the defaults (Ring_Synth_04, Hassium). Every notification and UI sound stays | `BoardConfig.mk` filters the copy list | about 170 files, 35 MB |

Images: system 2562 → 2045 MB (−517 MB), vendor 634 → 342 MB (−292 MB), 809 MB less in all.

Also in round 15:
- the share apps and vold patches 0001 and 0002;
- microG M1 (frameworks/base 0001, the `ro.lordos.microg` property label, init 0005);
- hwcomposer 0009 (closing a window no longer crashes the composer) and 0010.

32-bit-only x86 apps no longer install (since round 14 they could not start anyway).

APEX payloads are still shipped twice (437 + 431 MB). The single-copy design waits for approval:
`docs/proto/apex-single-copy.md`.

## 5. Build host

**Decided 2026-12-07: the build host is the maintainer's PC** (20 threads), running the TEST builds under hard
limits so the desktop stays usable. The analysis below (2026-12-06) is why the Proxmox host was ruled out.

AOSP/LineageOS needs, per base: **~300–400 GB** of disk (sources ~120–180 GB with `--depth=1`, output ~100–150 GB,
ccache 30–50 GB), **32 GB RAM** recommended (16 GB + 32 GB swap and `JOBS=8` works but is slow; 64 GB is comfortable),
and **16+ cores**. Debian 13 or Ubuntu LTS guest, `repo`, `git-lfs`, `openjdk`, the usual AOSP host packages,
`librsvg2-bin`, `imagemagick`, `zip`.

Our Proxmox host (`PROXMOX_HOST`) on 2026-12-06 (checked, nothing changed): 16 cores, load average 30; **31 GB RAM with 27 GB used, 3 GB
free and 5 of 7 GB swap used** by the running test VMs (128, 131, 135, 136, 146, 148, 149, 150 and 106, which is not
ours); `local-lvm` thin pool 794 GB with **303 GB physically free** and the pool already overcommitted by the VMs'
virtual sizes; root filesystem 93 % full. A 300+ GB build VM would push the thin pool to ~100 %, and a full pool
corrupts every VM on it; and there is no RAM for a 16–32 GB VM. **The build cannot run there now.** Options:

1. Add to the Proxmox host a dedicated SSD (≥ 1 TB, its own storage, not `local-lvm`) and +32 GB RAM (64 GB total), then a
   build VM: 16 vCPU, 32 GB RAM, 500 GB disk on the new SSD.
2. A separate build machine (bare metal or cloud): 16–32 cores, 64 GB RAM, 500 GB SSD. The signing keys then live
   on that machine only (§6); the maintainer decides which machine holds them.
3. Not recommended: stopping most test VMs and building on `local-lvm`; the thin pool stays the problem.

### 5.1 Test builds on a shared machine (`build-host.sh`)

Approved 2026-12-06: TEST images (`userdebug`, AOSP/LineageOS test-keys, labelled "TEST — not for release") may be
built on the maintainer's desktop, under hard limits, until the build host above exists. Release builds keep the
build.sh + sign.sh path. `image/lordos-android/build-host.sh` is the one entry point, and every step is idempotent:

```sh
cd image/lordos-android
./build-host.sh deps          # checks tools; prints `sudo apt install …` for what is missing (never runs sudo)
./build-host.sh repo-tool     # Google's repo launcher: signature by 8BB9AD79…920F5C65 + pinned sha256
./build-host.sh bootstrap     # repo init + Waydroid fragments (waydroid.lock) + sync, writes manifests/$BASE.pinned.xml
git add manifests/$BASE.pinned.xml && git commit -s   # after reading it (remotes, new projects)
./build-host.sh sync          # exactly the committed pin
./build-host.sh patch         # Waydroid's patches + patches/$BASE/
./build-host.sh build         # bootanimation, lunch lordos_android_x86_64-userdebug, system + vendor images,
                              # raw ext4 copies + BUILD-RECORD.txt + SHA256SUMS in
                              # $DIST/<base>-userdebug-<date>-b<N>-TEST (N: the image build number, below)
./build-host.sh test-boot     # VM 148 lbr-droid: tests/boot-check.sh under /tmp/lbr-droid.lock
./build-host.sh release       # the user (release) build, UNSIGNED, for sign.sh (§6); see "Release builds" below
./build-host.sh status        # steps, durations, disk, running scopes, load
```

- **Release builds** (`build-host.sh release`, 2026-12-22). `build.sh build` under this script's limits:
  `lunch …-user`, `target-files-package`, `otatools-package`, into its own output folder (`$TOP/out-user`; the
  userdebug build's `out/` stays as it is) and `$DIST/<base>-<day>-b<N>/`, with no `-TEST`: `unsigned-target_files.zip`,
  `otatools.zip` (reference only, §6), `manifest.xml`, `SOURCES.txt`, `CHECKS.txt`, `unsigned.sha256` and
  `BUILD-RECORD.txt`. The build's user, host and number are fixed names (`lordos`, `lordos-android`, `<day>.<N>`), so the
  image says nothing about the machine or the person who built it. What must hold before the target-files gets the
  name `sign.sh` takes (`recipe.sh`, tests in `tests/test_release_gate.py`):
  1. **The recipe is a commit.** Changed, staged, untracked and hidden files under `image/lordos-android` are refused,
     and so are ignored files under `patches/` and `device/` except the generated wallpaper. The build then runs from
     a `git archive` export of `HEAD` in `$BUILD_ROOT/recipe/`, and the record names that commit and hashes those files.
  2. **The source tree is the pin plus our patches** (`check-source-tree.py`, before the build and again after it).
     The files each project must have are worked out from the pinned commit, Waydroid's patches in `vendor/extra`'s pinned
     commit and ours, in a scratch repository, and every file in the tree is compared with that list by its raw bytes,
     mode and link target. A file nothing accounts for fails, wherever it is.
  3. **The result is a release build** (`tests/check-user-build.py`): type `user` in every partition, not debuggable, adb
     off by default and asking for authorization, no debug-only file (`su`, `remount`, our TEST log buffer), no
     boot-check probe, the image build number, microG's gate not preset, and no APK or APEX that
     `sign.sh` has no key of ours for. Until it passes the zip is called `unsigned-target_files.zip.unchecked`; a refused one
     is removed. `sign.sh` runs the same check on its own copy before it needs any key.

  **What this does not protect against:** a compromised build user. Whoever runs the build can edit the check, the git
  objects it reads, the files between its two runs, the compiler's output or the finished zip. The checks catch what a
  person or a tool left behind by mistake; trust assumption 2 (§6) stays as it is until a second, independent build
  can be compared with this one.

- **Image build number** (2026-12-20). Every image carries LordOS's own build number and day in its product
  partition: `ro.lordos.image.build` and `ro.lordos.image.date` (`lordos_android_x86_64.mk`, from the
  `LORDOS_IMAGE_BUILD`/`LORDOS_IMAGE_DATE` that `build-host.sh build` exports into the build). lord-droid records it
  as `image=` and LordOS's Settings → Android shows "Android 17 · LordOS (build 26)": the image is ours, so it says
  our name and never LineageOS's (LineageOS's trademark policy asks unofficial builds not to use its name as the
  product name; About credits LineageOS and AOSP). The number is `IMAGE_BUILD` (digits, at most one lowercase letter
  after them, 8 characters at most); by default one more than the highest `-b<N>` in the dist names and
  `$BUILD_ROOT/image-build-last`. A second build of the same sources takes the letter (`IMAGE_BUILD=25b`); a number
  already in `$DIST` is refused. `collect` names the dist directory from the number the image itself carries, so
  the `-b<N>` is no longer added by hand (b24, b25 and b25b were renamed by hand and have no property: LordOS shows
  "Android 17 · LordOS" for them). The first image with the property is the next 24.0 build, **b26**. A release build
  (`build.sh build`) requires `IMAGE_BUILD`. A `build-host.sh make <targets>` exports neither, so a hot-swapped
  `build.prop` from such a make has no number. The dist and image file names keep their `lineage-24.0-…`/
  `lordos-android-TEST-…` names: they are build-host paths, never shown to people.
- **Limits.** The maintainer's budget (2026-12-07) is up to 80 % of the machine for the build and 20 % for the
  OS. Every heavy step runs in a transient systemd user scope (`CPUQuota=1600%`, `MemoryHigh=92G`,
  `MemoryMax=100G` of 125 GB, `IOWeight=20`, nice 19, ionice idle) with `-j10` (was `-j16`/`-j18` until
  2026-12-14, when a 24.0 build's r8/d8 JVMs put the desktop at load 110 on 20 cores while LordOS suites with
  timing checks ran; a slower build is fine), `GOMAXPROCS=10` for soong and `NINJA_HIGHMEM_NUM_JOBS=2` for the
  high-memory pool (r8 and the other JVM jobs that run many threads each). Any script that starts a build
  (`state/tools/build-*.sh`) goes through `build-host.sh`, or runs `nice -n 19 ionice -c 3 … m -j10` with the
  same two variables. Pinned with `taskset` to CPUs
  0-7,10-17. On the i9-10900, CPU n and n+10 share a core, so cores 8-9 (CPUs 8, 9, 18, 19) stay entirely free
  for the person. The first runs on 2026-12-06 used 12 CPUs (0-5,10-15), 1200 %, `-j12` and 56G/64G. A quota alone
  is not enough: soong (Go) and the JVM start one thread per host CPU, and the throttled threads pile up. A guard
  freezes the scope (`systemctl --user freeze`) when the CPU pressure of everything except the build stays above
  20 % for 60 s, and thaws it under 10 %. That pressure is the highest PSI `cpu some avg60` among `system.slice`
  (the LordOS session: lordos.service, lord-server) and the person's user and session cgroups, leaving out the
  build's own scope. Available RAM below 24 GB freezes at once. These are env variables (`GUARD_METRIC`,
  `PSI_MAX`, `PSI_RESUME`, `MIN_AVAIL_GB`, `CPUSET`; see the script header). `GUARD_METRIC=psi-system` uses the
  whole system's PSI and `GUARD_METRIC=loadavg` the kernel's 1-minute load (above 16 freezes, under 12 thaws).
  Both were tried first and replaced with the maintainer's OK (2026-12-07):
  - The load average also counts tasks waiting on disk. Soong's scan of the tree on the build HDD put about 200
    threads in D state and the load at 73 while CPU pressure was 0.4 %.
  - The whole-system PSI is mostly the build's own threads queueing for its 12 pinned CPUs: 12–25 % for the
    build against 0.00–0.17 % for the person's session, sampled once a minute.

  Each rule froze a build that took no CPU from anyone.
- **Logs and record.** Each step writes `$BUILD_ROOT/logs/<time>-<step>.log` with a timestamp on every line and a
  `state/<base>/<step>.done` marker. The build record next to the images lists the recipe commit, the pinned
  manifest's and patches' hashes, the fingerprint and security patch, host, limits, tool and package versions,
  per-step durations, output sizes and sha256s.
- **Host packages** (Debian 13): `git git-lfs python3 curl zip unzip rsync gnupg imagemagick librsvg2-bin
  libxml2-utils openssh-client meson ninja-build python3-mako glslang-tools bison flex`. The tree brings its own
  JDK, clang and make/ninja for soong. Waydroid's Mesa is the exception: it is built with the host's meson, ninja,
  bison, flex, glslangValidator and python3-mako. On 2026-12-06 the maintainer's machine was missing `zip`,
  `imagemagick` and `libxml2-utils`, which were installed with his OK. The Mesa tools were found missing on
  2026-12-07, at 49 % of the first build. Mesa's NVIDIA Vulkan driver (NVK) would also need a Rust toolchain
  with Android targets, so the TEST image leaves it out (`BoardConfig.mk`).
- **test-boot** moves Waydroid's images and the VM person's Android `/data` aside and always puts them back (also
  on failure). If Android was running, it is restarted with `--multiwin`. The step writes to `~/COORD-droid.txt` and
  refuses to run while `~/COORD-droid-busy` exists. It installs this branch's lord-droid as
  `/usr/local/sbin/lord-droid-image` and starts it with `--native-route` (no supervisor route fixup). It checks
  boot, HOME, netd's own routing, ping/DNS, F-Droid (its APK is gpg-checked against F-Droid's key
  37D2C987…1DBA2E89) and idle RAM.

## 6. Signing keys and the signing step

Signing **fails closed** and the keys never sit where fetched code runs unprotected:

- **Two users on the build host.** The build user (`build.sh`) runs the whole fetched Android tree (its build
  scripts, Waydroid's `apply-waydroid-patches`, prebuilt tools) and **never has the keys**: `build.sh` refuses to run
  if `LORDOS_ANDROID_KEYS` is set or a key directory is readable to it. It produces an unsigned
  `target-files` zip plus `otatools.zip`. The signing user (`lordos-sign`, keys in `/home/lordos-sign/keys`, 0700) runs
  `sign.sh`.
- **How build 26 (`17.0+b26`, the first release) was signed.** On 2026-12-23 the maintainer decided not to use the VM
  described below: the keys were made and the image was signed on the maintainer's PC, with the reviewed `make-keys.sh` and
  `sign.sh` (commit 9eb3459) and the tools user's `otatools.zip`. Signing ran as the same user that builds, so the rule of
  two users did **not** hold for this build. The keys are to move into an encrypted volume, open only while signing.
  `sign.sh` ran all of its checks and they passed. The SHA-256 fingerprints of the public certificates are in
  `image/lordos-android/signing/b26-fingerprints.txt`.
- **The signing user lives in its own VM** (prepared on 2026-12-23, not used so far), a local QEMU/KVM guest on his PC used
  for nothing else. The build user, the desktop and the tools user are on the host; the keys exist only inside the
  guest's disk.
  - Debian 13 from the netinst image, checked against Debian's CD signing key. The root filesystem is on LUKS, with no
    swap. `/boot` (kernel, initramfs and GRUB) is not encrypted. The person types the user's password and the disk
    passphrase in the installer; neither is in the preseed file.
  - The installer is the only run with a network (QEMU user networking). Keys and signing run with `-nic none`, and the
    guest script refuses to go on if any interface other than `lo` exists. No guest agent, shared folder, ssh, clipboard
    channel, QEMU monitor, snapshot or saved state; `dump-guest-core=off`, no core dumps, and the VM's memory is never
    swapped by the host (`MemorySwapMax=0`).
  - Inputs come on a read-only disk: the unsigned target-files and its records, the tools user's `otatools.zip` with its
    hash, and this repository as a git bundle at one commit. The guest compares the zip, the otatools and the commit with
    values installed in it, or asks the person to compare them with the guide of a newer version.
  - Outputs leave on a second disk: the two images, `SHA256SUMS`, `INPUTS`, the public fingerprints, the log, and the
    keys' backup, encrypted (AES-256, PBKDF2 with 600,000 rounds) and compared with the keys after being opened again.
    Guest and host both refuse the disk if it holds any other file, and the guest looks for lines of the private keys in
    every file on it.
  - **What it doesn't protect against:** a compromised host while the VM runs or before it. Whoever controls the
    maintainer's account or root can read the guest's memory, see what is typed in the terminal, or change `/boot` or the
    inputs. While the VM is off, its disk is useless without the passphrase. A separate computer that never has a network is
    stronger.
- **Keys** (`keys/make-keys.sh`, openssl only, no code from the Android tree): RSA-4096 APK keys `releasekey`,
  `platform`, `shared`, `media`, `networkstack`, `sdk_sandbox`, `bluetooth`, `nfc` (the NFC APEX's APK), private parts encrypted PKCS#8
  (AES-256) under one passphrase typed at the prompt; and for **every APEX the build lists** in
  `META/apexkeys.txt`, a container key (same form) and an AVB payload key (`.pem`; avbtool needs it unencrypted, so
  it relies on the 0700 directory and the encrypted volume). Never committed (`.gitignore`), and outside the
  signing VM they exist only in the encrypted backup; the SHA-256 fingerprints are printed and go into this document after the
  first build. Backups (encrypted, offline) are the maintainer's call; losing the platform key forces a `/data` wipe.
- **`sign.sh <dist dir> <base>`** (signing user only) treats everything from the build side as data, never as code:
  - **Tools:** `sign_target_files_apks`, `avbtool` and `img_from_target_files` come from the signing side's own
    `otatools.zip` (`/home/lordos-sign/otatools/<base>/otatools.zip`), built from the same reviewed, committed
    pinned manifest on the signing VM, or by a tools user with no key access. It must match the sha256 the signing
    user recorded out of band in `/home/lordos-sign/trusted/otatools-<base>.sha256` (owned by the signing user,
    0700 directory). A tools zip inside the build's dist directory is refused. The build's own `otatools.zip` is
    never run. The passphrase file sits in a private tmpfs directory, is read only by these trusted tools, and is
    deleted as soon as signing ends.
  - **A release build only:** `tests/check-user-build.py` runs on the private, sanitized copy before a key is looked for
    or the passphrase asked, so a userdebug build, a preset debug property, a test probe or a presigned app stops here
    whatever the build side said.
  - **No TOCTOU:** the unsigned target-files and the tools are copied into a private work directory (mode 0700, in
    the signing user's home) first. Signing, verification and image creation use only those copies, and the
    build's dist directory is only read. Zips are extracted by a small Python extractor that refuses `..` and
    absolute paths and writes symlink entries as plain files.
  - **The target-files are configuration too.** The releasetools read `META/misc_info.txt` (tool paths such as
    `avb_avbtool` and `ext_mkuserimg`, plus extra tool arguments), device extensions (`META/releasetools.py`,
    `tool_extensions`) and a per-APEX `sign_tool` in `META/apexkeys.txt`. Any of these would run build-side code
    as the signing user. `signing/sanitize_target_files.py` therefore rebuilds the private copy before any tool
    reads it:
    - partition trees are kept as data, and no entry may sit beneath a symlink entry;
    - `IMAGES/`, `OTA/`, every `.py` file and anything named releasetools are dropped;
    - `META/` keeps only an allowlist of data files;
    - `misc_info.txt` is rewritten from `signing/misc_info.allow`. An unknown key aborts the run. Values are
      type-checked, paths must be relative with no `..`, and `*_args` may only use `--prop`,
      `--hash_algorithm`, `--rollback_index`, `--os_version`, `--os_patch_level` and `--header_version`.
      `avb_enable` must be false (the signing side has no AVB keys yet), the tool keys are forced to the trusted
      otatools names, and `tool_extensions` is removed;
    - `apexkeys.txt` loses `sign_tool`, and its key paths must be plain relative names;
    - unpacked APEX payload trees (`<PART>/apex/<dir>/…`, left in `$OUT` by a TEST flatten) and their
      `META/*filesystem_config.txt` lines are dropped. Only the signed APEXes are unpacked, in the next step.

    The first real build will name the `misc_info` keys still missing from the allowlist; each gets a reviewed
    line. Tests: `python3 -I image/lordos-android/tests/test_signing.py` (79 cases, among them: a malicious `misc_info`, a
    planted `releasetools.py`, `sign_tool`, symlink write-through, traversal, image tampering, the sandboxes (a
    step that tries to write into `otatools/bin` or our digest list, a link planted at `signed.zip`, fresh scratch
    dirs, hidden keys, read-only paths, the public-key sandbox, no otatools call outside a sandbox) and the zip
    extractor (link destinations and sources refused); and for the flattening: build-side payload trees and
    their `fs_config` lines dropped, flatten then check passes, a payload tree planted in the input refused, a
    changed entry, a file added outside a payload tree, an unflattened APEX, an `fs_config` line with capabilities,
    setuid, another owner or an extra path, an original line changed, a tree named `.x`, `..`/`.`/empty parts, an
    entry beneath an added or original symlink, fifo/device/socket entries, the image-tree check, link versus file
    in the zip comparison, the system-as-root root against `ROOT/` (match, extra root entry, changed root file, no
    `ROOT/`, `ROOT/` holding `system/` entries); and on a real ext4 image, owner, setuid, capability and
    missing-line differences, root entries against the root `fs_config`, and a missing root `fs_config`; and on
    hand-made debugfs output: a duplicate name, a second capability result, v3, wrong-magic, effective-flag and
    inheritable capabilities, unsafe names, a fake empty slot, and extra, missing or reordered commands).
  - **Sandboxes (bubblewrap, no network, clean environment, `/tmp` and `/dev/shm` empty):**
    `sign_target_files_apks` sees a RAM copy of the keys (tmpfs, deleted right after) and the password file, and
    nothing else of the signing home. The copy is read-write because the releasetools chmod every file they zip,
    the OTA certificate included. Whatever the step does to it is thrown away, and the certificates `sign.sh`
    accepts are read from the real key directory, which no sandbox ever mounts.
    `apksigner` checks, `add_img_to_target_files`, `img_from_target_files`, `avbtool info_image` and `debugfs` run
    with no keys, no trusted hashes and no passphrase; each gets its own fresh scratch dir as its only writable
    place. `avbtool extract_public_key` runs in its own sandbox with only that APEX payload key (read-only) and a
    fresh scratch dir. The password file is deleted as soon as signing ends.
  - **Nothing a sandbox can write is run, trusted or written through afterwards** (`signing/sandbox.sh`). The
    trusted otatools are extracted outside every writable place and bound read-only into every sandbox; the
    signing shell's own `PATH` stays the system directories (`/usr/bin:/bin:/usr/sbin:/sbin`) and the otatools
    are on `PATH` only inside the sandboxes.
    The shell takes a step's output only as a regular file (never a link), writes only into paths that don't
    exist yet, and extracts zips with `signing/extract_zip.py` (no links created or followed, a link destination
    refused). The signed target-files is moved out of the signing step's dir before any no-key step runs; the
    signature checks, the reference tree for the image comparison and the signed target-files that is installed
    all come from that copy, which those steps see read-only at most (`add_img_to_target_files -a`, which rewrites
    its zip, gets a copy in its scratch dir). Our certificate digests live in a directory no sandbox sees.
  - **Flattened APEXes, from the signed APEXes (§3.5).** lord-droid cannot loop-mount an APEX payload, so a
    release image needs every pre-installed payload unpacked next to its `.apex`, exactly as the TEST build does in
    `$OUT` (`flatten-apex.py`). After the signature checks, `signing/flatten_target_files.py` runs in a no-key
    sandbox on a copy of the verified signed target-files. It uses the trusted otatools' `deapexer` to unpack
    each `.apex`/`.capex` under `SYSTEM/apex`, `SYSTEM/system_ext/apex`, `SYSTEM/product/apex`, `VENDOR/apex` (and
    the other partitions' `apex/`) into `<dir>/<manifest name>/`, adds `lordos-apex-file`, and appends each new
    path's line to the partition's `META/*filesystem_config.txt`. The lines come from the otatools' `fs_config`
    reading the image's own `etc/fs_config_{dirs,files}`, which is how the build writes those files, so modes
    and owners match the TEST image. The shell then checks the result with `signing/check_flattened.py zip`:
    - every entry of the verified zip is there with the same bytes and type;
    - the only additions are payload trees next to an APEX whose `lordos-apex-file` names it, each with an
      `apex_manifest.pb`;
    - every APEX has exactly one such tree;
    - the appended `fs_config` lines name exactly the added paths, as uid 0, gid root or shell, mode 0755 or
      0644 and no capabilities;
    - added entries get the same path checks the sanitizer gives the original ones: tree names are plain names
      (`^[A-Za-z0-9_@+-][A-Za-z0-9_.@+-]*$`, never `.` or `..`), no `..`, `.` or empty parts, nothing beneath a
      symlink entry (added or original), and only files, directories and symlinks.

    Anything else stops the release.

    The images are built from that checked zip.
  - **Images are verified, not trusted.** `IMAGES/` from the build is dropped. After the signature checks, the
    images are rebuilt from the verified signed copy. Each `system.img`/`vendor.img` must be ext4 (an erofs check
    is not written yet, so erofs fails closed) and must carry no AVB footer (no AVB is configured). It is then
    extracted with `debugfs rdump` and compared file by file (bytes and symlink targets) with the
    `SYSTEM/`/`VENDOR/` tree of the checked zip (`signing/compare_image_tree.py --zip`). The tree is read straight
    from the zip, so a symlink is compared as a symlink. The extractor writes links as plain files, and the old
    tree comparison would have failed on the 279 symlinks of `/system`. Only `lost+found` may exist in the image
    alone. Our `system.img` is system-as-root. Its root entries beside `system/` (`adb_keys`, `apex`, `bin`,
    `config`, `data`, `init`, …) are compared with the zip's `ROOT/` tree (`--root`), and their metadata with
    `META/root_filesystem_config.txt`. Before this, every root entry failed the comparison, so no release
    `system.img` could have passed. A root entry not in `ROOT/` fails, and so does a missing root
    `fs_config`. A `ROOT/` that itself holds `system/` entries is refused.
    `debugfs rdump` keeps neither owners nor xattrs, so `signing/check_image_meta.py` compares those
    separately. A sandboxed debugfs lists every directory and reads every file's `security.capability`, and each
    entry's uid, gid, permission bits (setuid included) and capability mask must equal its line in the checked
    zip's `fs_config`. An entry without a line fails, and so does a directory or file debugfs did not report on.
    debugfs's output is not trusted as free-form text. Its command echoes must be exactly the generated command
    list, in order. Every listed name must be a plain name, appearing once, with one capability result per file.
    An unused slot is skipped only with inode 0 and an empty name. A capability xattr must be exactly 20 bytes
    of revision 2, with the effective flag set exactly when the mask is non-zero and no inheritable bits.
    Then `check_flattened.py tree` checks the extracted image itself: **any `.apex` or `.capex` left without its
    payload tree fails the release.** A `system.img` with no flattened APEX at all fails too.
  - **Fails closed:** it stops before writing any image if a base key or any APEX's container or payload key is
    missing; if the passphrase does not open them; or if, after `sign_target_files_apks -o -d <keys>
    --extra_apks/--extra_apex_payload_key <each APEX>`, any APK, APEX or CAPEX has a signer certificate that is not
    ours (allowlist of our certificates plus `signing/presigned-allow.txt`, empty on purpose), any APEX payload
    public key differs from ours, `ro.build.tags` is not `release-keys`, `test-keys` appears in a build.prop, or an
    OTA certificate is not ours.
  - **Outputs** go only into a new directory `/home/lordos-sign/out/<base>-<time>/` (created with `mkdir`, so it
    fails if the directory already exists; parent 0700 and the signing user's). Files are written with `install`:
    `lordos-android-system.img`, `lordos-android-vendor.img`, the signed target-files, `SHA256SUMS` and `INPUTS`
    (the hashes of the unsigned input and of the tools). Publishing reads from there.
- **`BoardConfig.mk`** refuses (`$(error …)`) a `user` build that does not declare
  `LORDOS_ANDROID_SIGNING=target-files` (the normal path, signed later by `sign.sh`) or `inline` with every base key
  present in `LORDOS_ANDROID_KEYS`. There is no silent fallback to the AOSP test keys. `userdebug`/`eng` builds may
  use test keys and are never published.
- **The signing side's `otatools`** come from `build.sh otatools`, run by a third user (`lordos-tools`) that is neither the
  build user nor the signing user, in its own source tree: `sync`, `patch`, `otatools`. It runs the same recipe and
  source-tree checks and writes `$DIST/otatools-<base>/otatools.zip`. The signing user copies that file and records its
  sha256 in `trusted/otatools-<base>.sha256`.
- **Rehearsals of the first 24.0 user build (b26).** Without keys (2026-12-22): sanitizing, the release check, the
  releasetools' own repacking, flattening the 41 APEXes, building both images and the file, owner, mode and capability
  comparisons (7,952 entries of `system.img`), in about 10 min with 20 GB of work files. With throwaway
  keys (2026-12-23), in a test copy of the signing VM, from a fresh install to the collected output: 105 keys, the
  encrypted backup reopened and compared, 123 APK/APEX signers and 41 payload keys checked, images compared, no key on
  the output disk. Creating the keys took 40 s and `sign.sh` 21 min. The TEST-signed image (`release-keys`) boots in the
  local VM. Its keys, images and VM were deleted, and nothing signed with them was published. Android 17's
  releasetools pack with the host's `zip`, so `sign.sh` checks for it, for `unzip` and for `java` first. Their otatools
  also bring an `apksigner` whose output differs from Debian's; `sign.sh` calls Debian's by its path (the first complete
  attempt read every APK as unsigned and stopped, as it should).
- **Remaining trust assumptions** (accepted, written down):
  1. The pinned manifest is the root of trust. Whoever reviews and commits `manifests/<base>.pinned.xml` vouches
     for the sources. Both the image and the signing side's `otatools` are built from them, so a malicious
     upstream commit inside the pin reaches both.
  2. The build user decides what goes into the image. `sign.sh` checks who signed what, not what the code does. A
     compromised build user can produce a harmful image that verifies and gets our signature; only review and
     a reproducible rebuild (a second, independent build of the same pin compared file by file, planned) catch
     that. The recipe, source-tree and result checks of `build-host.sh release` (§5.1) run as that same user: they stop
     mistakes, not that user.
  3. The trusted `otatools` hash is only as good as how it was recorded: from a build on the signing VM or by a
     user with no access to the build user's files, never copied from the build's dist directory.
  4. `apksigner` (Debian's package, sandboxed) and `openssl` parse untrusted APKs and certificates during
     verification. `sign_target_files_apks` parses the sanitized but still build-made APKs and APEXes while it
     holds the keys (sandboxed: keys read-only, no network, no other file of the signing home).
  7. The `misc_info` allowlist and the argument flags are a judgement of which settings are pure data. Each
     addition is reviewed against how the releasetools use that key.
  5. The APEX payload keys are unencrypted `.pem` files (avbtool needs them that way). They rely on the 0700
     directory and the encrypted volume.
  6. The passphrase is typed by a person at each signing run. The signing host's root can read it and the keys.

## 7. Branding and the Android trademark

The target experience, with the approved mockups, is docs/ANDROID.md §3.1.

- Boot animation: `bootanimation/make-bootanimation.sh` renders LordOS's crown (`assets/brand/crown.svg`, original
  LordOS art) on the LordOS dark background, fade-in + glow loop. No Android robot, no Google or LineageOS marks.
- Settings → About: `PRODUCT_BRAND`/`MANUFACTURER`/`MODEL` = "LordOS". The LineageOS version line and the licences
  screen stay (attribution).
- Wallpaper: LordOS's "Royal Flow" signature wallpaper as the framework default (generated at build time, not
  committed). Accent: LordOS's default accent `#0A84FF`, set by `LordOSHome` on its first start through
  `theme_customization_overlay_packages` (with the dark theme), so Material You does not derive it from the
  wallpaper and Android's own dialogs, permission prompts and notifications use LordOS's accent. A choice already
  saved is kept.
- No setup wizard (LineageSetupWizard is overridden, LordOSHome marks the device set up) and no app client in
  the image: no launcher, no F-Droid client. Apps come from the LordOS Store's "Apps de Android" section
  (`store/`, docs/ANDROID.md §4); the boot test installs F-Droid's client only as a test app.
- Trademark (Google's brand guidelines): "Android" is Google's trademark. `lordos-android` stays a technical name
  (package, image files, product id) and is not shown as a product name. User-facing text says "Apps de Android en
  LordOS" / "Android apps on LordOS" (the guidelines allow "for Android"/"runs Android apps" style descriptive use;
  the word is not combined into a product name, and is marked "Android is a trademark of Google LLC" on the site).
  We must not claim "Android compatible" or "certified" (that requires passing Google's compatibility program),
  must not use Google Play, Google or the Android robot logos in our UI or art (the robot is CC-BY, but the
  maintainer chose original art only), and must not imply Google's endorsement.

## 8. Updates and monthly security merges

- Every month after the Android Security Bulletin (first Monday), LineageOS bumps its security string on the active
  branch (seen on 22.2/23.2/24: "Bump Security String to 2026-11-01", with the CVE table). Our build VM then:
  `build.sh bootstrap` (the only step that follows branches) → review the diff of the new
  `manifests/<base>.pinned.xml` (every project at a commit SHA) and commit it → `build.sh sync` (refuses an
  uncommitted pin or a project without a SHA) → `build.sh patch` (our patches must apply cleanly; a failure is fixed the same day)
  → `build.sh build` (unsigned target-files) → `sign.sh <dist> <base>` as the signing user (§6) → boot test in the container (§9) → publish `lordos-android-system.img`/`-vendor.img` in the
  LordOS APT repository as a package (`lordos-android-image`, signed with the APT key as every other package, by the
  maintainer). lord-droid swaps images on the next Android start; `/data` stays.
- Supply chain: Waydroid's manifest generator script is **not** run. `build.sh bootstrap` downloads only its three
  manifest fragments from an immutable commit of `waydroid/android_vendor_waydroid`, each checked against the
  sha256 in `manifests/waydroid.lock` (pinned 2026-12-06: lineage-20 at `4dced17d`, dev/lineage-23.2 at `d671dd12`);
  a mismatch aborts. The fragments still name branches, so bootstrap ends by writing the fully pinned manifest,
  which a person reviews and commits; every build syncs only that file. Moving a pin is a reviewed commit.
- Waydroid's tree: follow its branch for our base by moving the pin; for 24 our fork rebases on Waydroid's changes
  when they appear.
- Major Android versions: evaluate when LineageOS ships the next base; move after it boots in the container.
- WebView: Chromium-based WebView is part of the image and updated only with it; a WebView CVE outside the monthly
  cycle gets an out-of-band image.

## 9. Verification (to run once built)

On VM 148 `lbr-droid`, honouring `/tmp/lbr-droid.lock`: replace the images under lord-droid with ours, start, and
check `sys.boot_completed`, home focused, `ip rule`/`ip route` from netd (no supervisor route), `ping` and F-Droid's
index from inside, per-app blocking (`cmd connectivity` / netd firewall chain for one uid) and per-uid counters, the
boot animation, About, wallpaper and accent; then measure §4's table with `prototype/android/measure.sh`.

## 10. Troubleshooting

These are the failures hit on the first lineage-23.2 build (2026-12-06, `build-host.sh`) and how each was fixed.
Each step's full log is under `$BUILD_ROOT/logs/<time>-<step>.log`.

| Symptom | Cause | Fix |
|---|---|---|
| `repo` prints "A new version of repo (2.74) is available" | the launcher in `$BUILD_ROOT/bin` is pinned at 2.71; `repo` itself (in `.repo/repo`) is the current one | harmless. To move the pin, fetch the new launcher, check that its signature is by the Repo Maintainer key, and update `REPO_SHA256` in a reviewed commit |
| Google's download page publishes no sha256 for `repo` any more | — | `repo-tool` checks `repo.asc` against the Repo Maintainer key (fingerprint `8BB9AD79…920F5C65`, carried by the launcher itself) and our recorded sha256 |
| `apply-waydroid-patches`: `error: project external/libva-utils not found` (also llvm-project, gmmlib, media-driver) | `repo sync -m <pin>` uses the pin for that run only; `repo info` in Waydroid's script then reads LineageOS's default manifest, which lacks Waydroid's projects | `build.sh sync` installs the pin as the active manifest (`.repo/manifests/lordos-pinned-$BASE.xml` + `repo init -m`) |
| Waydroid `system/core/0020-ashmem-Fallback-...` "Conflicts" | LineageOS's `libcutils/ashmem-dev.cpp` gained memfd seal checks (b/498720726) after Waydroid's patch was written | ported in `patches/lineage-23.2/system/core/0002-ashmem-readlink-eperm-fallback.patch` and listed in `waydroid-replaced.txt`; `build.sh patch` fails on any other Waydroid conflict |
| A second `build-host.sh patch` re-applies Waydroid's patches on top of themselves ("Applying" for patches already in, then "does not apply" for the rest) | `apply-waydroid-patches` detects an applied patch by author date + subject in the git log, and that check misses on a second run | `build.sh` runs Waydroid's patches once per sync (marker `.lordos-waydroid-patched`, removed by `sync`). `sync` first resets every project (`git reset --hard`) and then checks out the pin. To recover a double-patched tree, run `sync` and then `patch` |
| `Invalid lunch combo: lordos_android_x86_64-userdebug` | Android 14+ lunch takes `<product>-<release>-<variant>` | the release comes from `vendor/lineage/vars/aosp_target_release` (`bp4a`) |
| `Cannot locate config makefile for product "lordos_android_x86_64"` | the product lookup does not follow a symlinked `device/lordos` | `build.sh copy-device` rsyncs the device tree into the source tree (run by `patch` and before each build) |
| `unknown variable '$(TARGET_KERNEL_PLATFORM_TARGET)'` in `vendor/lineage/build/soong/Android.bp` | LineageOS includes `BoardConfigLineage.mk` only when lunch sees a `lineage_*` product (`LINEAGE_BUILD`) | `export LINEAGE_BUILD=lordos_android_x86_64` after lunch |
| kati: `includes non-existent modules in PRODUCT_PACKAGES: RemovePackages` | Waydroid's `device/waydroid/waydroid/Android.mk` includes its module makefiles only for `TARGET_DEVICE` `waydroid_*` | our device `Android.mk` includes `device/waydroid/waydroid/*/Android.mk` |
| The guard freezes the build while the CPU is idle (load 73, CPU PSI 0.4 %) | the load average counts tasks waiting on disk; soong's scan of the tree on the HDD had about 200 threads in D state | the guard watches the CPU pressure (PSI) of everything but the build, and RAM, with the maintainer's OK; `GUARD_METRIC=psi-system` / `loadavg` keep the earlier rules |
| whole-system PSI 12–25 % while the person's session is at 0 %, so the guard froze the build | the build's own threads queue for its 12 pinned CPUs | `psi-others`: the PSI of every cgroup except the build's scope |
| 1-minute load near 70 with `CPUQuota` alone | soong (Go) and the JVM start one thread per host CPU; throttled threads stay runnable | heavy steps run under `taskset -c 0-5,10-15` (`CPUSET`) |
| `systemctl --user stop`: "Cannot perform operation on frozen unit" | a step was stopped while the guard had its scope frozen | `systemctl --user thaw <unit>` first; the guard now thaws on exit |
| `llvm22-min-tblgen: error while loading shared libraries: libncurses.so.5` | Waydroid's `external/llvm-project` (android-generic, for Mesa) links host tools with `-lncurses`, which resolves to ncurses 5 from the prebuilt glibc 2.17 sysroot. Debian 13 has no libncurses5 | `patches/lineage-23.2/external/llvm-project/0001-host-tools-without-ncurses.patch` drops `-lncurses`, which is unused since LLVM 19 no longer calls `setupterm()` |
| `meson: command not found` at `MESON_MESA3D/.build.timestamp` (49 % of the build) | Waydroid's Mesa is built by `external/mesa3d/android/mesa3d_cross.mk` with the host's meson, ninja, bison, flex, glslangValidator and python3-mako, outside soong's hermetic tools | `build-host.sh deps` now lists these packages. NVK (nouveau Vulkan, Rust) is dropped so that no Rust toolchain is needed: it is removed from `BOARD_MESA3D_VULKAN_DRIVERS`, and `vulkan.nouveau` from Waydroid's `device.mk` (`patches/lineage-23.2/device/waydroid/waydroid/0001-no-nvk.patch`; kati otherwise fails with "non-existent modules in PRODUCT_PACKAGES: vulkan.nouveau") |
| Mesa's meson: `Unable to detect linker` / `ld.lld: not found` | `mesa3d_cross.mk` writes an `ld.lld` wrapper that runs `ld.lld` from PATH, i.e. a host lld | `patches/lineage-23.2/external/mesa3d/0001-prebuilt-ld-lld.patch` runs the prebuilt clang's own `ld.lld` |
| First boot: `apexd-bootstrap: Failed to pre-allocate loop devices ... /dev/loop-control`, then `DM_DEV_CREATE failed for [com.android.crashrecovery]: Bad file descriptor`, then `reboot,bootloader,bootstrap-apexd-failed` | the container has no `/dev/loop-control` or `/dev/device-mapper`; Android 14+ (no flattened APEXes) needs loop devices to mount APEXes, which (inferred) a user namespace cannot configure anyway | flattened APEXes in the image (§3.5): `flatten-apex.py` unpacks the payloads and our apexd patch bind-mounts them (`ro.lordos.apex.flattened=true`) |
| Waydroid's 23.2 board builds `system.img` as erofs | — | our `BoardConfig.mk` sets ext4, because lord-droid and `sign.sh` accept ext4 only |
| Android 16 has no `system/etc/init/bpfloader.rc`; lord-droid's edit of it failed | netbpfload runs from the Tethering APEX | lord-droid edits that file only when it exists. Waydroid's base-patches-36 already let netbpfload/netd run without `bpf(2)` |
| The images built after `flatten-apex.py` are the same size and have no `/system/apex/<name>/` folders | `build_image.py` packs only the files named in `obj/PACKAGING/<image>_intermediates/file_list.txt` (`--input-directory-filter-file`), so files added to the staging tree by hand are left out. system_ext sits in the system image here (`out/system/system_ext`), so `out/system_ext/apex` does not exist | `flatten-apex.py` adds every unpacked entry to the system or vendor file list and also scans `system/system_ext` and `system/product`. `collect` checks with `debugfs_static` that each unpacked APEX's `apex_manifest.pb` is in the image, and fails otherwise |
| init: `cannot set attribute for keystore2: setrlimit(8, {rlim_cur=18446744073709551615, ...}) failed: Operation not permitted`, then `critical process 'keystore2' exited 4 times before boot completed` | init.rc lowers init's own memlock limit to 64 KiB (soft and hard); in lord-droid's user namespace init has no CAP_SYS_RESOURCE over the host, so a service's `rlimit memlock` above that (keystore2: unlimited, netd: 1 GiB) fails, and init aborts the service before it runs (exit status 6, no log line of its own) | `patches/lineage-23.2/system/core/0003-init-rlimit-clamp-in-userns.patch`: on EPERM init clamps the service's limit to the hard limit it has and logs `setrlimit(8) clamped to the hard limit 65536`. The hard limit is not widened |
| `lord-droid shell` early in boot: `nsenter: failed to execute /system/bin/sh: No such file or directory`, and an empty `logcat` | Android 16's apexd-bootstrap mounts the bootstrap APEXes on `/bootstrap-apex`, which only the bootstrap mount namespace sees as `/apex`; init's own namespace has an empty `/apex` until apexd's second stage, so nothing that needs the runtime APEX's linker runs there | not a fault. `tests/boot-check.sh` reads logcat from inside logd's namespaces (`live_logcat`) every 3 s during boot and keeps the last copy as `logcat-live.txt` |
| `reboot,bpfloader-failed` after `Error when loading /system/etc/bpf/bpfRingbufProg.bpf: Operation not permitted` | the platform loader (`system/bpf/loader/bpfloader.rs`) panics on a `critical` program and on `mkdir /sys/fs/bpf/vendor`; in the user namespace `bpf(2)` is refused and no bpffs can be mounted. Waydroid's no-bpf patch covers only the legacy C++ part | `patches/lineage-23.2/system/bpf/0001-bpfloader-no-bpffs-in-container.patch`: when `/sys/fs/bpf` is not a bpffs, the loader logs and goes on without the programs |
| netd crashes in a loop (`sys.init.updatable_crashing=1`); tombstone in `DnsProxyListener::DnsProxyListener()`, `resolveIsUidNetworkingBlockedFn: ADnsHelper_init failed No such file or directory` | the resolver aborts when the tethering module's BPF maps are missing; there are none without bpf | `patches/lineage-23.2/packages/modules/DnsResolver/0001-no-bpf-maps-no-uid-blocking.patch`: on ENOENT, DNS runs without per-uid networking blocks (that firewall needs the same BPF maps, so it does not exist in the container anyway) |
| aconfigd: `Failed to initialize platform storage in post-fs: failed to copy file ... to /metadata/aconfig/maps/system.package.map` | `/metadata` is part of the read-only system image in the container | open: flags fall back to their built-in values; not a boot blocker so far |
| boot-check: `rm: cannot remove .../data.lordos-image-test/user/0: Device or resource busy` | Android's `/data/data` → `/data/user/0` bind reached the host's mount namespace (lord-droid bug, fixed on fix/droid-mount-propagation 42979c6: container binds are made private) | merged into image/build-23.2; `boot-check.sh` also lazily unmounts anything left under its own TEST data directory and moves directories with `mv -T` |
| Native routing: no internet for apps (ping and DNS fail) while ConnectivityService shows eth0 validated as the default network; netd logs `Error adding IPv4 rule: Invalid argument` and `failed to add users on interface eth0 of netId 100` | lord-droid's user namespace maps only uids 0..1048575, and the kernel refuses a fib rule whose uid range names an unmapped uid; netd's per-app default-network rules cover 0-4294967294, so they are never created and every unmarked socket falls through to `unreachable` | `patches/lineage-23.2/system/netd/0001-uid-rules-clamped-to-userns-map.patch`: `modifyIpRule` clamps uid ranges to the highest uid in `/proc/self/uid_map` (a range wholly outside it matches nobody and is skipped). Checked on the local test VM: ping and DNS work with `--native-route`, no supervisor route |
| system_server aborts at `systemReady`: `Signature\|privileged permissions not in privileged permission allowlist: {org.lordos.home ...}` | a privileged app's signature\|privileged permissions must be allowlisted | `privapp-permissions-org.lordos.home.xml` (prebuilt_etc, required by LordOSHome) |
| AOSP `Provision` in `PRODUCT_PACKAGES` but not installed | LineageSetupWizard's `overrides` still remove it, even though the wizard is itself overridden by LordOSHome | LordOSHome marks the device set up itself (`device_provisioned`, `user_setup_complete`) |
| Multi-window: no Android window ever appears in the LordOS session although the app runs (`waydroid.open_windows=0`) | Waydroid's hwcomposer stays in closed mode until `waydroid.active_apps` names an app | `lord-droid app <uid> launch <package>` sets it and starts the app (boot-check uses it) |
| Multi-window: LordOSHome shows as a full-screen "Home" window over the apps | the hwcomposer reads `waydroid.blacklist_apps` once, when it opens; a value set later is ignored | `waydroid.blacklist_apps=org.lordos.home` in the product's properties |
| Multi-window: an app opens as a window the size of the whole display, although `display_settings.xml` makes the display freeform (`cmd window get-display-windowing-mode` = freeform) | Android 16 keeps the DefaultTaskDisplayArea fullscreen and puts freeform tasks in a "Desk" root task; a plain `am start` lands fullscreen while no desk is active, and entering the desk by default needs desktop-experience aconfig flags that are off | `lord-droid app launch` starts the app with `am start --windowingMode 5`: it joins the desk with its own size (921x576 on a 1280x800 display) and windows it opens follow it; no settings or flags needed (checked on a fresh /data) |
| Multi-window: right after a boot, an app runs but gets no LordOS window (a relaunch later works) | `android.software.print` was still declared with PrintSpooler trimmed away, so PrintManagerService waited for a spooler bind on system_server's shared `android.bg` thread, and WayDroidService queued its task events there behind it: the hwcomposer heard of no task for 20 s or more | `lordos-no-printing.xml` (`<unavailable-feature name="android.software.print"/>`, product/etc/permissions) and lineage-sdk 0001: WayDroidService's task events, HAL resync and window-mode work run on their own `WayDroidTasks` thread |
| Multi-window: a second app opens as a window bigger than the screen | an app whose launcher activity opens its real activity in a new task (a trampoline, e.g. DocumentsUI): the task first draws at the desk's placement, then Android gives it the display's bounds, or nearly | hwcomposer 0008: a new card's frames are watched for 5 s, and the first wider or taller than 90 % of the display, or past it, gets one resize to 72 % of the display, centred; never again, so a window the person maximizes later stays maximized. boot-check opens DocumentsUI and fails on any freeform window past the display or over 90 % of it |
| Multi-window: the first click on a window that is not in front only raises it; the app shows the press but never the click | the press made the hwcomposer move Android's focus (setFocusedTask), and a gesture that starts during the TO_FRONT transition that follows is lost; besides, `wl_pointer.enter`'s position was ignored, so a click with no motion before it went to where the pointer last was | hwcomposer 0008: such a press waits until Android reports the task focused (at most 300 ms) plus 150 ms, then goes in; the enter position goes to Android as a motion. Checked both ways between F-Droid and DocumentsUI: one click raises the window and acts |
| Multi-window: after a warm boot no new window ever appears and every card freezes (about 1 boot in 5) | lock inversion: hwc_set held windowsMutex while window::create waited (roundtrip on 0001's private queue) for a card's initial configure, which only the Wayland thread dispatches; with two cards created in one hwc_set (a restored task and a launched one), the first card's configure handler parked on windowsMutex and the second card's configure sat queued behind it | hwcomposer 0008: hwc_set creates task cards without waiting; a card takes no buffer (layers or its background) until its configure is acked, and the configure handler asks for a frame (want_frame). The full-UI window, created without the lock, still waits. 10 warm boots: F-Droid's own window every time, 9 of them with two cards created in one hwc_set, no hwc_set stuck in two stack dumps 3 s apart |
| Tests: on the QEMU display (not the headless one) both test windows end up 1278x647 and the window check fails | not Android: the LordOS session sizes a new Linux window it has no saved place for on that display to the work area, and the hwcomposer passes the host's configure on to Android as a task resize (by design: the person and the session decide a window's size). Round 12 ran on the headless display, where the windows had saved places | hwcomposer 0008 logs "task N: the host asked for WxH"; boot-check accepts a large window only when the session sized it, still fails any window past the display and any that Android itself opened over 90 % of it, and now exits non-zero when any check fails |
| A launch right after boot does nothing: `lord-droid app launch` prints "no launcher activity" (3 warm boots in 10) | just after `sys.boot_completed` the package manager can still answer "No activity found" for an app installed in /data | `lord-droid app launch` retries the launcher-activity lookup for at most 10 s (20 tries, 0.5 s apart). 10 warm boots: F-Droid launched and got its own window every time |
| Tests: the hwcomposer's lines are missing from logcat a minute after boot | logd's 256 KiB buffer; logd ignores `ro.logd.size` on a debuggable build unless `ro.hardware.type` is automotive or desktop | TEST (userdebug) images run `logcat -G 8M` once logd is up (`lordos-test-logd.rc`, PRODUCT_PACKAGES_DEBUG); user builds keep the default |
| LordOS's accent not used by Android's dialogs | SystemUI writes its own `theme_customization_overlay_packages` (colours from the wallpaper) before HOME runs | LordOSHome applies LordOS's look once, keyed on its own `lordos_look_applied` flag |
| boot-check hangs right after "started" | `screencap` blocks until SurfaceFlinger is up | screenshots run under `timeout` |
| Multi-window: closing an app's window sometimes crashes the composer (`hwcomposer.waydroid.so snapshot_inactive_app_window()+37`, null dereference), and surfaceflinger, zygote and system_server restart (ws235, ws237: 1 close in 2) | the card being frozen to a snapshot had no layers any more (its task had just closed) and the function read `window->layers[0]` first | hwcomposer 0009 (23.2 and 24.0): no snapshot for a window without layers. Built and tested in round 15: boot-check closes five app windows per run with the composer, surfaceflinger and system_server keeping their pids and no tombstone. Until then lord-droid sets `launcher_s` back to -1 while system_server is down, so LordOS sees Android as not ready during the restart |
| Multi-window: an app opened from LordOS runs but never gets a window; NewPipe (ws237) showed its first-run permission dialog (`GrantPermissionsActivity`) on top, `waydroid.active_apps` followed it to `com.android.permissioncontroller`, and nothing mapped | most likely Android was asleep (to confirm on the VM): `am start`'s `LaunchState UNKNOWN`, the task's `isSleeping=true`; asleep, SurfaceFlinger composes nothing and the hwcomposer gets no layer to map (WayDroidService wakes the device before its own launches; `lord-droid app launch` did not). `active_apps` following the foreground task is normal: any package name means per-task windows, the windows are keyed by task, not by that value | `lord-droid app launch`, `info` and `share` run `cmd power wakeup` before starting the activity. And hwcomposer 0010 (23.2 and 24.0, **not built yet**): a card is named after its task's app (WMS's taskCreated), not after the first of its windows to draw: a layer is named `TID:<task>#<package>/<activity>` by its own window, so a dialog of another package drawing first named the card `waydroid.com.android.permissioncontroller`, which LordOS matches to no app. To confirm on the VM: NewPipe's first launch shows its permission dialog in a window with app id `waydroid.org.schabi.newpipe` (`dumpsys power \| grep mWakefulness` = Awake right after) |

## 11. lineage-24.0 (Android 17) port

Approved 2026-12-07: port lordos-android from LineageOS 23.2 (Android 16) to LineageOS 24.0 (Android 17), in
parallel. 23.2 stays the main image until 24.0 passes the same tests (§9, `tests/boot-check.sh`). Status: patches
ported, sources synced, **not built yet**.

### 11.1 Where Waydroid stands on 24

Checked 2026-12-07. LineageOS's `lineage-24.2` branch is still the same commit as `lineage-24.0`, so the base is
`lineage-24.0`, with the 2026-12-01 security string.

- **Waydroid** (`waydroid/*`) has no 24 branch. Its newest line is `dev/lineage-23.2`, with `manifests-36` and
  `base-patches-36`, and it is still active (task streams, the task HAL and the multi-window hwcomposer that our
  hwcomposer 0001–0008 build on).
- **WayDroid-ATV** (`WayDroid-ATV/*`) has a `lineage-24.0` port (`android_vendor_waydroid@ea47f8f3`,
  `manifests-37`, `base-patches-37`, 2026-10-10). It is a different line:
  - It replaces seven LineageOS projects with its own forks (frameworks/base, av and native,
    hardware/interfaces, system/core, system/vold and Settings) instead of patching them. On 2026-12-07 those forks
    were behind `lineage-24.0` by 87 (frameworks/base), 22 (Settings), 12 (av), 5 (native), 4 (vold), 3
    (hardware/interfaces) and 1 (system/core) commits, so they lack the November and December security merges.
  - Its hardware/waydroid is a slimmer `lineage-23.0` tree without Waydroid's task scene, which our hwcomposer
    patches need.
  - Its WayDroidService is in frameworks/waydroid, while ours is in lineage-sdk.

**Decision (maintainer, 2026-12-07):** we port Waydroid's own `dev/lineage-23.2` line onto stock LineageOS 24.0,
which is current on security. We borrow WayDroid-ATV's Android 17 fixes, credited in each patch and here. One fork
holds the port: `github.com/lordbasex/android_vendor_waydroid`, branch `lordos/lineage-24.0` (Waydroid's vendor
repository, which is GPL-3.0 with the Navotpala GPL exception, see its `LICENSES/`. The fork is public and carries
every change, so the source stays available as the licence asks; each patch keeps its author). Device and hardware
changes stay as our patches (`patches/lineage-24.0/`), as on 23.2.

### 11.2 The fork: `base-patches-37` and `manifests-37`

`base-patches-37` is Waydroid's `base-patches-36` re-made against LineageOS 24.0. Each project is rebuilt
twice: once at its lineage-23.2 pin with every 36 patch applied as a commit, and once at 24.0. Then each commit
is cherry-picked onto 24.0 in order. Git's 3-way merge places each hunk by its ancestry, not by nearby text. The
first of these that works is used:

1. a clean cherry-pick, exported with its author, date and message;
2. Waydroid's own patch applied with fuzz, but only when the function around each hunk is the same as in the
   original (or a hand check shows it is);
3. WayDroid-ATV's version of the same patch: its `base-patches-37` file, or the commit with the same subject in
   its 24.0 fork;
4. a hand port, noted in the patch message (`[lordos: rebased onto LineageOS 24.0: …]`).

Fuzz alone is not trusted. On the first pass it put hunks into the wrong place several times:
- `#if 0` around the wrong lines of ashmem;
- Waydroid's pixel formats into Codec2Mapper's APV level table;
- a release-fence merge into the middle of a call's argument list;
- the status bar's callback removal into the privacy-indicator code.

The 3-way pass caught each of them.

Left out:

| Patch | Why |
|---|---|
| system/core 0020 (ashmem EPERM fallback) | replaced by our `system/core/0002`, as on 23.2 |
| system/core 0019 (do not check for ashmem-on-memfd kernel support) | Android 17 no longer has that check; memfd is chosen by `sys.use_memfd`, which lord-droid sets to true |
| system/memory/libdmabufheap 0001 (export the BufferAllocator destructor) | LineageOS 24.0 already defines it out of line |

Kept although unused here: frameworks/native 0014, 0018 and 0024 (host AIDL services through
`/dev/host_binder`). They serve Halium hosts, which have an Android servicemanager of their own. lord-droid creates
no `/dev/host_binder`, so they stay inert, as they are in the 23.2 image. 0014 is WayDroid-ATV's A17 port, which ATV
itself later reverted only because the changed signatures break Magisk modules.

`manifests-37` is Waydroid's `manifests-36` with:

- `vendor/extra` from our fork;
- the Android 17 branches WayDroid-ATV uses for minigbm and libdrm (`lineage-24.0`), android-crates-io
  (`android17-release`), ndk_translation (`17arm64`) and gapps (`cinnamonbun`). The last two are not built into our
  image;
- LineageOS's own TvSettings (Waydroid's `lineage-23.2` copy has no 24 branch, and we are not a TV product).

WayDroid-ATV's `houdini` project is not added. `apply-patches.sh` selects `base-patches-37`.

Pinned in `manifests/waydroid.lock` (sixth column: the repository) at `c0da873b` of
`lordbasex/android_vendor_waydroid`, branch `lordos/lineage-24.0` (created 2026-12-08, public). 214 of Waydroid's
217 patches are carried: 176 picked cleanly, 12 with verified fuzz, 11 from WayDroid-ATV, 9 by hand, 6 unchanged
external pins. Every one applies without fuzz to the lineage-24.0 checkout (`git apply` on a scratch index). The placement check reads C, C++ and Java function context only, so the build
found one more misplaced hunk: native 0015's header library had gone into `libsurfaceflingerflags`, which Android 17
also builds for Windows (Soong: "missing variant os:windows"). It is ported by hand; every other fuzz hunk in an
`Android.bp`, JSON or XML file was checked by reading its enclosing module and property.
The first compile found five more, each ported in the fork: base 0013 (`rc` unused, now an error), base 0020
(`shouldShowWindowDecor` is `shouldCreateWindowDecor`; SystemUI's status bar controller lost its main executor),
Connectivity 0002 (the `AF_KEY` stub also left one socket open per call: it now closes it), lineage-sdk 0016 (task
snapshots moved to `ITaskSnapshotManager`, called directly so system_server keeps no client snapshot cache) and
Settings 0001 (WayDroid-ATV's 24.0 copy, with the preference purpose string 17 requires). The second compile found one more: system/core 0001
leaves init's `selinux_check_access_lock` without users, now an error (marked `[[maybe_unused]]`). The third: native 0028's
direct-layer check used `RoundedCornerState::hasRoundedCorners()`, which 17 replaced by separate radii; SurfaceFlinger-drawn
corners are now `hasSfDrawnRadius()`.

### 11.3 Our patches on 24.0

Every `patches/lineage-23.2/` patch has a `patches/lineage-24.0/` copy, made on top of 24.0 plus `base-patches-37`:

| Patch | On 24.0 |
|---|---|
| system/core 0001 ueventd, 0003 rlimit; netd 0001; Connectivity 0001; lineage-sdk 0001 | apply as is |
| system/core 0002 ashmem readlink EPERM | rewritten: Android 17 has no `has_memfd_support()`; memfd is chosen by `use_memfd()` (`sys.use_memfd`). On EPERM with memfd in use, the name check is skipped and the new seal check (b/498720726: `F_GET_SEALS`, sealed against grow and shrink) decides, which is stricter than 23.2's "assume memfd" |
| device/waydroid 0001–0002, hardware/waydroid 0001–0012, llvm-project 0001, mesa3d 0001 | unchanged: same Waydroid and upstream pins as 23.2 |
| system/core 0004 metadata tmpfs | context moved; placement checked (first `on early-init` in init.rc) |
| system/core 0006 (new, 2026-12-22) | our 24.0 port of Waydroid's system/core 0021 (`waydroid-preinit` first) had landed in the wrong function, and `argv` does not exist there. Only the ramdisk's and recovery's init compile that file and only `target-files-package` builds them, so the first user build found it; the block is back at the start of `FirstStageMain`. `system.img` and `vendor.img` do not change |
| vendor/extra 0001, external/mesa3d 0002 (new, 2026-12-22) | `target-files` packs the whole staging folder, while the TEST images hold only the build's file list. Four files are made outside that list: an empty `etc/permissions/pc.xml` (Waydroid's init then mounts the real one over it and Android declares `android.hardware.type.pc`), Mesa's two `*_drv_video.so` links (VA-API decoding) and a stamp. The first user image had them and no TEST image ever did, so the two patches stop making them: what was tested is what is released. Turning on the PC feature or VA-API is a separate change, with its own tests |
| system/bpf 0001 | rewritten: `bpfloader.rs` builds its program list at run time (`get_file_vec`); same rule (no bpffs: no panic) |
| DnsResolver 0001 | rewritten: Android 17 calls `ADnsHelper_init()` in the `DnsProxyListener` constructor and aborts on any error. On ENOENT (no BPF maps) it now logs once and `isUidNetworkingBlocked` answers "not blocked", as on 23.2. Fuzz had put the 23.2 hunk into the wrong function |
| system/apex 0001 flattened payloads | `apex_database.cpp` now resolves mounts from a `MountInfo`; the flattened check stays after the temp-mount check (fuzz had moved it before) |
| system/vold 0001 pass-through bind recursive (from 23.2, the ~/Android share) | applies unchanged; `BindMount`'s new `recursive` argument defaults to false, so 24.0's other callers are unchanged |
| system/vold 0002 AppFuse without SELinux labels; hardware/interfaces 0001 camera provider 2.7 prefer32 (from 23.2) | apply to the 24.0 pin unchanged; 24.0 is 64-bit-only too (shared device tree, round 15), so the camera service needs prefer32 here as well |
| frameworks/base 0002 no binder freezer, 0003 no recent tasks restored at boot (from 23.2, QA B1/B10) | apply unchanged on top of 0001 (microG); Android 17's only `BINDER_FREEZE`/`GET_FROZEN_INFO` callers are still `Freezer`'s three methods (its natives are private), so the freezer stays off for good |
| external/wayland 0001 client waits for a full socket (its final form: the wait is in `wl_connection_write`, `queue` and `put_fd`); hardware/waydroid 0012 display error wakes the reconnect (from 23.2, QA B9) | apply unchanged |
| frameworks/base 0004 wmshell without a desk; external/alsa-lib 0001 plugin dir on every 64-bit ABI; hardware/waydroid 0013 input region only when it changes, 0014 SHM copy bounded by its source, 0015 bootstrap window freed on the dispatch thread (from 23.2 rounds 15d–15e) | apply unchanged |
| frameworks/base 0005 no desks restored at boot (from 23.2 round 15d) | hand port: 24.0's `DesktopRepositoryInitializerImpl.initialize()` tests only the persistence flag; the same early return is forced |
| frameworks/base 0006 transparent first activity stays freeform (from 23.2 round 15f) | hand port: 24.0's `DesktopModeCompatPolicy` also exempts privileged apps (behind a flag) and keeps a device-config ignore list; only platform-signed transparent stacks leave the desktop, the ignore list still applies |
| hardware/waydroid 0016 window size logged on a task resize (from 23.2 round 15f) | as is |
| hardware/waydroid 0017 no card after a task is removed (from 23.2 round 15f) | as is; the 24.0-only lights stub and task HAL codes are now 0019 and 0020. The device's `persist.waydroid.reconnect_on_close=false` and `debug.stagefright.c2-poolmask=0xd0000` apply unchanged: 24.0's hwcomposer reads the same property, and Codec2's allocator ids (ION 0x10, BUFFERQUEUE 0x12, BLOB 0x13) are the same on 17 |
| external/stagefright-plugins 0001 ByteBuffer decoding gets YUV (from 23.2 round 15f) | as is: 24.0's stagefright-plugins is the same commit as 23.2's |
| hardware/waydroid 0018 audio capture silence when it cannot open, lineage-sdk 0002 no container manager or DMA-BUF warnings (from 23.2 round 15i) | as is |
| frameworks/av 0001 (new, 24.0 only) | Android 17 maps every linear block through `C2DmaBufAllocator::Map` when the device has no ION, and that refuses a BLOB (gralloc) handle with `C2_BAD_VALUE`: with the BLOB pool the device selects (no DMA-BUF system heap in the container), no app could read a codec's output (`readView.error()=22`; MediaRecorder, SoundPool and ByteBuffer MediaCodec failed on build 15). Only a DMA-BUF handle goes through it now; any other allocation maps itself, as on 16 |
| hardware/waydroid 0021 (new, 24.0 only) | Android 17 animates a task resize, and the hwcomposer gave each frame's size to the LordOS window, which answered with configures of its own: a long drag could end short (VLC, 9 of 20 drags in QA on build 16) and at rest the size could cycle by 1 px (922x404, 923x405, 924x406). Sizes are now told apart by cause, not by value: while the host's request is in flight (until Android reaches it, at most 1.5 s plus 150 ms of stability) the window keeps the host's size and no animation frame is reported; a size Android makes itself (an app's own resize) is reported once it has been still for 150 ms. The host's newest request always replaces the one in flight. If Android settles elsewhere, the host's size is asked once more; a size Android refuses twice is accepted and not asked again |
| hardware/waydroid 0022 (new, 24.0 only) | with the microphone not lent, the audio HAL's silent capture (0018) still logged `Error setting HW params.` and the other `start_input_stream` errors about once a second while an app recorded. They are verbose-only while the stream is silent; a real device error still logs |
| hardware/waydroid 0023 (new; ported to 23.2 as its 0019) | closing a window from LordOS asks Android to remove its task, and the handler then locked `windowsMutex` through the window. Android's `taskRemoved` can come first on another thread and, for a task without a connection of its own, frees the window at once: the composer died with SIGSEGV in `xdg_toplevel_handle_close` (boot-check on 24.0 build 17, 4th of 5 closes from LordOS). The handler copies the task and app IDs before `removeTask`, locks through the display it already holds, and erases the window only if it is still the one in the table |
| hardware/waydroid 0024 (new; 23.2 has the same code) | `hwc_set` creates the SystemDialog and InputMethod windows (and every window without per-task connections) with `windowsMutex` held, then waits for the first configure, which the connection's dispatch thread delivers. That thread can itself be waiting for `windowsMutex` in another window's handler (`attach_pending_stream_buffer`). The configure then never came, the composer hung, SurfaceFlinger blocked behind it and system_server's watchdog killed it (boot-check on 24.0 build 18: a SystemDialog made right after seven apps opened under a stopped compositor). The wait now ends after a second, and the window goes on unconfigured, as windows made with `sync_configure=false` already do |
| hardware/waydroid 0025 windows freed on their dispatch thread, 0026 clipboard transfers bounded with no SIGPIPE (from 23.2 round 15j, its 0020 and 0021) | as is. A window taken out of the table is freed from a `wl_display.sync` callback on its connection's dispatch thread, so no handler of it is running then; the clipboard has one 2 s read deadline overall and non-blocking writes with a deadline, and SIGPIPE is blocked (host test `tests/clipio-test.sh`) |
| hardware/waydroid 0027 capture open has one deadline, external/alsa-plugins 0001 every pulse wait has a deadline (from 23.2, its 0023 and alsa-plugins 0001; not built on 23.2, which is frozen) | as is. `start_input_stream` gives up after 2.5 s in all, retries included, and every mainloop wait of the ALSA pulse plugin has a deadline (2 s connect, 2 s stream state, 5 s operation, then `-ETIMEDOUT`): a capture opened while the microphone was being taken back could block the HAL for about 10 s |
| hardware/waydroid 0028 (new, 24.0 only) | when the focused task goes away (an app crashes or is closed), Android moves its focus to another task, and the composer asked LordOS to raise that task's window: the next Android app came up over whatever the person was using, after every crash (boot-check on 24.0 build 21, "crash three times with another app open": DocumentsUI raised three times, with Android's error dialogs already off). The first focus change within a second of the focused task's removal raises nothing, and a raise whose token comes back after LordOS already activated the window is not sent |
| hardware/waydroid 0029 (new; 23.2 has the same code) | a scene layer's crop was checked against the size Android gives for the layer, but the buffer the subsurface holds can be smaller while an app resizes its SurfaceView (Nivel: a 432x499 buffer under a 500x576 crop). LordOS then ended the connection ("wp_viewport ... source rectangle is outside the buffer") and every window was made again (boot-check on 24.0 build 21, Nivel for 300 s: four reconnects). The viewport source is cut to the attached buffer, as SurfaceFlinger clips such a crop |
| hardware/waydroid 0030, frameworks/base 0007, device/waydroid 0004 (new, 24.0 only; Round 13 E-2) | in Lyricistant (a WebView app) every paste after a copy or a panel pick in LordOS gave an old text, while Markor got the new one. The composer only stored the host's selection; ClipboardService took it lazily when an app read the clipboard, assigning `primaryClip` with no timestamp and no `onPrimaryClipChanged`, and WebView keeps the clip it read until told it changed. Now the composer serves `vendor.waydroid.clipboard@1.1` (`setCallback`, system uid only) and hands each new host text (one that differs from the last either side set) to ClipboardService before it handles the connection's next event, waiting at most 500 ms on a worker thread with no lock held; keys that `read_selection`'s roundtrip dispatched meanwhile are held and sent after it. ClipboardService adopts the text like any new clip (timestamp, URI grants revoked, notified uids reset, listeners told) without sending it back; the lazy read stays as the fallback (host test `tests/clipnotify-test.sh`). Checked on the test VM with three copies in a row from a LordOS text field, each pasted into Lyricistant by Ctrl+V: build 24 pasted the first text three times, build 25b each new one; the composer logs only lengths |
| vendor/lineage 0001 (new, 24.0 only) | Android 17 turns on `com.android.window.flags.use_client_surface`: each window creates its own layer, named `VRI-<title>`. The multi-window hwcomposer finds a window's task in the `TID:<task>#` prefix that WindowStateAnimator gives the surfaces it creates, so apps whose layers are all window surfaces (F-Droid, VLC) got no LordOS window; Level kept one only through its SurfaceView's TID name (LordOS QA 2026-12-13). The flag is off in LineageOS's cp2a value set: windows keep server-side surfaces as on 16 |
| packages/modules/Connectivity 0003 (new, 24.0 only) | Android 17's `BpfCoordinator.collectAndSendKernelStatsMetrics` reads `.val` of a kernel stats map value; without BPF the map is 0001's empty in-memory one and `getValue()` gives null. The NullPointerException crash-looped `com.android.networkstack.process` (about 5000 times per run), so eth0 never got an address. Missing keys now report nothing |
| hardware/waydroid 0020 (new, 24.0 only) | the task HAL calls `IActivityTaskManager` through a hand-written proxy with fixed transaction codes. Android 17 removed `startActivityWithConfig` and `isTaskMoveAllowedOnDisplay` before them, so every code moved down by two: with 23.2's codes, focusing a window from LordOS (`setFocusedTask`, 20) removed its task, closing one (`removeTask`, 22) only listed tasks, and `resizeTask` (49) hit another method. Codes now 18, 20, 21, 47 |
| device/waydroid 0003, hardware/waydroid 0019 (new, 24.0 only) | Android 17 removes the compatibility matrices for levels 3–6 and the HIDL `light@2.0` and `memtrack@1.0`. The device manifests go to level 7; lights and memtrack use AOSP's AIDL example services; the HIDL lights stub is deleted (Soong parses every `Android.bp`). Every other HIDL HAL of the device is still allowed at level 7 and is kept. After WayDroid-ATV's d98aa4a and f7e616f (SupeChicken666), limited to what Android 17 requires |

Device: `BoardConfig.mk` adds `prebuilts/mesa-tools` to `BUILD_BROKEN_SRC_DIR_RW_ALLOWLIST`. Android 17's
read-only source tree otherwise stops Mesa's meson build (WayDroid-ATV, "Suppress EROFS error when building Mesa on
A17"). WayDroid-ATV's other device change, the A17 GApps fingerprint, does not apply: our product clears
`BUILD_FINGERPRINT`.

Image packaging is unchanged: build/make 24.0 still builds `system.img` from make's `file_list.txt` for
non-`aosp_*` products, so `flatten-apex.py` works as on 23.2.

### 11.4 Host kernel (Debian 13, 6.12)

No static blocker. `kernel/configs` at `android-17.0.0_r1` adds requirements only for `android-6.18`, and its base
config has no line that the 6.12 one (Android 16) lacks. `android16-6.12` stays supported until 2029-07. Runtime
use of newer kernel features is proven only by the first boot.

One change is known: Connectivity's `nativeSynchronizeKernelRCU` opens an `AF_KEY` socket. Waydroid's
base-patches-36 already stubs it out, and it is kept in 37.

Connectivity's netd library has new kernel-version branches in 24.0: on kernels 6.1 to 6.17 it attaches an L4S
`sock_ops` program and tests the `TCP_ANDROID_L4S` socket option. That option is implemented by Android's own BPF
programs, not by the kernel, and the whole path runs inside `BpfHandler::init`, which in the container fails before
it (no BPF) and is not fatal there (Waydroid's Connectivity patch). Not a host-kernel requirement.

### 11.5 Build and test

`BASE=lineage-24.0 build-host.sh bootstrap|sync|patch|build|test-boot`, tree `src-lineage-24.0`, under the same
limits as §5.1. Scope units now carry the base (`lordos-android-lineage-24.0-<step>-<pid>`), so `status`, `stop`
and `retune` of one base never touch the other base's build. Test VM: a new VM of ours on the Proxmox host,
`lordos-android-l24`, a full clone of the lord-droid test VM setup, stopped when idle (`TEST_VM=<its ssh name>`).

**First TEST build, 2026-12-13.** `lineage-24.0-userdebug-20261213-TEST`: Android 17, security patch 2026-12-01,
`system.img` 2.2 GB, `vendor.img` 336 MB, 41 flattened APEXes checked in the images. It includes microG (M1) and
every 23.2 patch ported so far. Getting there took seven compile rounds (§11.2 lists the ports), plus one change to
the image step: in 24.0 every `m` regenerates Kati's ninja and rewrites `file_list.txt`, so `build-host.sh` now
packs the two images with the build's own `build_image` call right after `flatten-apex.py`, not with a second `m`.

**First boot test (VM `lordos-android-l24`, no GPU): FAIL.**

| Symptom | Cause | Fix |
|---|---|---|
| `sys.boot_completed` never set; SurfaceFlinger and the composer abort with `gralloc-mapper is missing` | Android 17's libui refuses gralloc 2/3 at device API level 36+; without a GPU lord-droid uses the software gralloc (`ro.hardware.gralloc=default`), whose only mapper is HIDL 2.0 | `BoardConfig.mk` sets LineageOS's `libui:legacy_gralloc`, which keeps 2/3 as a fallback; with a GPU, minigbm's mapper 5/4 is still tried first |
| (second test, after the gralloc fix) system_server aborts on every start in `LocalNetEventHandler::GetRingbuf()` while ConnectivityService starts | Android 17's new BPF ring buffers (local network access, loopback access) are opened unconditionally, and `BpfRingbuf`'s constructor aborts when the pinned map is missing; there is no BPF in the container | `packages/modules/Connectivity` 0002: no map, no ring buffer (events off); with BPF nothing changes |
| first start after the VM boots: `lord-droid: no free loop device` | the loop module loads on the first `/dev/loop-control` use, and devtmpfs creates `/dev/loopN` a moment later, after lord-droid's retries | lord-droid's `droid_loop_acquire` backs off on ENOENT (bridge main); it holds on this VM with no `modprobe loop` first, on every run since |

**Boot-check passes, 2026-12-13 (build 12).** With Connectivity 0003 and hardware/waydroid 0020 (numbered 0014 in build 12), `--multiwin` fresh
and warm pass every check: boot, cgroups, HOME, no task restore, network (table eth0, ping, DNS, f-droid.org),
F-Droid and DocumentsUI windows, closing five windows, Level and NewPipe, a busy compositor, the freezer, and a window
after a composer crash. Before them (build 11) Android 17 booted to HOME and opened windows, but had no network and
closed Level's window one second after it opened.

| Symptom (build 11) | Cause | Fix |
|---|---|---|
| no `table eth0` route, no ping, no F-Droid | `com.android.networkstack.process` crash-looped (NPE in Tethering's kernel stats metrics) | Connectivity 0003 |
| Level's window closed one second after it opened | the task HAL's `setFocusedTask` used `removeTask`'s transaction code on 17 | hardware/waydroid 0020 |

**Store install, end to end.** On the TEST image left running: `lordos-bridge-store refresh` and `download` (size and
SHA-256 against F-Droid's signed index), `lordos-bridge-fdroid --apk` (identity matches), then what admin.c's
`android-app-install` runs, `lord-droid app <uid> install <pkg> <versionCode> <size> <sha256>` with the APK on stdin.
Binary Eye 184 installed at that versionCode and opened in a freeform window. (The test VM has no LordOS, so admin.c
itself is not in the chain.)

**Timed boots, same VM (8 vCPU, no GPU), lord-droid from bridge main.**

| Image | first boot (`sys.boot_completed`) | warm start |
|---|---|---|
| 23.2 round 15d | 47.7 s | 20.5 s |
| 24.0 build 11 (network stack crash-looping) | 64.0 s | 17.8 s |
| 24.0 build 12 | 51.1 s, 45.3 s | 19.5 s, 17.6 s |
| 23.2 round 15d (second run) | 40.5 s | — |
| 24.0 build 14 | 48.6 s | 17.9 s |

Single runs with mixed boot-check options (`--early`, `--locale`, `--multiwin`): the same 23.2 image took 47.7 s and
40.5 s, a spread as wide as any gap between the images, so the table shows no measured difference between 16 and 17
once 24.0's network stack stopped crash-looping (build 11's 64 s).

**First user build, 2026-12-22 (build 26, unsigned).** Made by `build-host.sh release` (§5.1). In a local headless VM
(software rendering) it boots in about 20 s on a fresh `/data`, and boot-check passes with microG's gate off (microG keeps its
own certificate) and on (only its two packages show Google's). In the fresh run one case failed: "crash three times with another
app open", where the composer asked the host to raise the other app twice after an empty `SystemDialog` window; it passed
in the next two runs and in 12 of 12 repeats, and b25b showed the raises in 2 of 12 repeats, so it is an open composer
problem, not one of the user build. `ro.debuggable=0`, `adbd` is stopped and
`adbroot_service` answers that adb root is not supported; its idle daemon is still in the image. boot-check runs on a
user build because it enters the container as root (`lord-droid shell`), not through adb. What a user build can't do:
`adb root`, `remount`, `run-as` and debuggers on release apps, `strace`, `sqlite3`, `procmem` and the other debug-only
tools, and the 8 MiB log buffer (long cases can lose old log lines). `build-host.sh swap` works on TEST images only.

**Not covered yet on 24.0.** The sound and microphone cases skip on the test VM (no ShareProbe.apk there and no
sound server in its session), so ALSA 0001 is unverified on 24.0 until QA on a real LordOS. The task HAL codes:
`setFocusedTask` (Level stays open) and `resizeTask` (Android logs resizeTask transitions) are exercised by boot-check;
`removeTask` and `removeAllVisibleRecentTasks` are fixed by reading Android 17's AIDL only (boot-check closes with
`am stack remove`), so QA closes windows from LordOS.

**Locale.** With `lord-droid start --locale es-AR`, both 23.2 and 24.0 ran in es-AR (the global configuration is
`[es_AR]`, from `persist.sys.locale`), but `Settings.System.system_locales` stayed null at the first boot and at the
next start, on both: Android writes it only on a foreground user switch or a locale change by the person. lord-droid
now writes it once Android is ready, when it is null (never over a list the person set), with `cmd settings`
(the `settings` script finds `cmd` by PATH, which the supervisor's systemd PATH lacks). `boot-check --locale <tag>`
checks all three; it passes on 23.2 round 15d and 24.0 build 14.

**No LordOS window for most apps (QA on LordOS, build 12).** F-Droid and VLC opened as Android tasks but never as
LordOS windows; Level did. The cause was Android 17's client surfaces (vendor/lineage 0001 above). boot-check had
missed it because it checked only Android's freeform task; it now also requires the hwcomposer's toplevel for
F-Droid's task ("F-Droid toplevel"). Build 14 passes it fresh and warm, and VLC, installed through the Store chain,
opens as a LordOS window.

### 11.6 arm64 (plan; not in this release)

Android ships on PCs (amd64) only in this release; arm64 comes in a later one. Neither the 23.2 nor the 24.0 image has
been built for arm64: our product is `lordos_android_x86_64` only. What arm64 needs:

- **Product.** A `lordos_android_arm64` product: ours, on Waydroid's `waydroid_arm64_only` board (64-bit only, as on
  x86_64). Its Mesa list already has the Raspberry Pi 5's drivers (gallium `v3d` and `vc4`, Vulkan `broadcom`).
- **Scripts.** `build.sh` and `build-host.sh` name the product (`lordos_android_x86_64`, also in `LINEAGE_BUILD` and in
  the boot animation's device folder); they take it as a parameter.
- **Tree and patches.** The same `src-lineage-24.0` tree and the same patches: every one in §11.3 is
  architecture-neutral, and alsa-lib 0001 already covers `lib64` on every 64-bit ABI. A second product has its own
  out folder in the same tree.
- **Build.** Cross-compiled on the same x86-64 build host, no arm64 machine needed. Estimate: 3–5 h for the first
  build at `-j10` (a first 24.0 x86_64 build took 136 min at the old, higher limits), about 40 min for an incremental
  one; about 120 GB more disk.
- **Host.** The LordOS Raspberry Pi kernel (6.18, `rpi-2712`) has binder and binderfs built in. It uses **16 KB
  pages** (`CONFIG_ARM64_16K_PAGES`). Android 17's own arm64 userspace is 16 KB-ready, but apps whose native
  libraries are aligned to 4 KB need Android's page-size compatibility mode, and the reports of Waydroid on a Pi 5 are
  with 4 KB kernels. This is tested on a real Pi 5 before any claim; there is no arm64 test VM.
- **lord-droid** is built and tested on arm64 too.
