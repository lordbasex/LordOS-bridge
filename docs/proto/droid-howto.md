# lord-droid on the test VM (HOWTO)

For agents and people working on the test VM only. `lord-droid` is the prototype launcher in `android/launcher/`
(docs/ANDROID.md §7, §8). Never run it on a person's computer.

## The VM

- Proxmox VM **148 `lbr-droid`** on your Proxmox host (`PROXMOX_HOST`) (4 vCPU, 6 GB, balloon min 2 GB): a clone of VM 128's snapshot `base-08963` with
  the ws231 test packages (`lordos 0.8.10~ws231`). LordOS runs a **headless** lord-server session (1280x800) for user
  `prueba` (uid 1000); there is no physical screen in this VM, so `qm monitor ... screendump` shows nothing.
- `ssh "$LBR_VM"`: set `LBR_VM` to the VM's ssh destination, e.g. `LBR_VM=prueba@192.168.0.40` (an example
  address) or an ssh alias such as `lbr-droid` in `~/.ssh/config` (user `prueba`, key login, passwordless sudo for
  this test VM only, in `/etc/sudoers.d/90-lbr-droid-test`).
- Source copy: `~/lbr` (rsync of the worktree); installed binary: `/usr/local/sbin/lord-droid`.
- Images: `/var/lib/lordos/android/images/{system,vendor}.img` (root 0644), Waydroid's official VANILLA
  `lineage-20.0-20260927` system and MAINLINE `lineage-20.0-20261022` vendor, SHA-256 checked against
  `ota.waydro.id` (`prototype/android/fetch-images.sh`). No GApps, no ARM translator.

### Packages added to our test VMs

| VM | Added | Why |
|---|---|---|
| 151 `lbr-devices` (2026-12-13) | `openjdk-21-jre-headless` and `apksigner`, with apt's automatic dependencies: `default-jre`, `default-jre-headless`, `openjdk-21-jre`, `java-common`, `ca-certificates-java`, `libapksig-java`, `libatk-wrapper-java`, `libatk-wrapper-java-jni`, `fonts-dejavu-extra` | the end-to-end run of `image/lordos-android/sign.sh` with throwaway TEST keys (the releasetools' signapk needs a JRE; sign.sh checks for Debian's apksigner). The keys and the signing home were deleted after the run |

## Start, stop, look

```sh
ssh "$LBR_VM"
sudo modprobe binder_linux devices=binder,hwbinder,vndbinder   # once per boot (future admin.c X1)
sudo sh -c 'for m in ip6_tables ip6table_filter ip6table_mangle ip6table_raw dummy; do modprobe $m; done'  # once per boot
sudo lord-droid start 1000              # add --multiwin for one Wayland window per Android app, --mic to allow the mic
sudo lord-droid mic-on 1000             # allow Android's microphone while it runs (off by default); mic-off takes it back
sudo lord-droid status 1000             # running, launcher, memory, pids
sudo lord-droid logs 1000               # supervisor + Android's kernel log ([android] lines)
sudo lord-droid shell 1000 logcat -d    # any command inside Android (root shell; test VM only)
sudo lord-droid shell 1000              # interactive Android shell
sudo lord-droid stop 1000               # SIGTERM to Android's init (clean shutdown), then SIGKILL after 15 s
```

The first boot (empty `/data`) takes about a minute to the launcher; later boots 20–40 s (see docs/ANDROID.md §8).
Android's data is in `/var/lib/lordos/android/1000/data` (host uids 0x40000000 + Android uid). To start from a clean
Android: `sudo lord-droid stop 1000 && sudo rm -rf /var/lib/lordos/android/1000/data`.

Rebuilding after a change in the worktree (from the development machine):

```sh
rsync -a --delete --exclude build --exclude .git ./ "$LBR_VM":lbr/
ssh "$LBR_VM" 'cd lbr && make build/lord-droid && sudo install -m 0755 build/lord-droid /usr/local/sbin/lord-droid'
```

## Windows (for the window-management work)

- Android's hardware composer (Waydroid's, `vendor.hwcomposer-2-1`, running as Android uid 1000 = host uid
  0x400003e8) connects to `/run/xdg/wayland-0` inside the container. That is a **wp_security_context** socket:
  `lord-droid` creates it in `/run/lordos-android/1000/wl/` (root 0700), hands it to lord-server through the
  person's own connection with engine `lordos.android`, app id `android`, instance `0`, and bind-mounts it into the
  container. lord-server therefore treats every Android client as sandboxed (secctx.c: no privileged globals).
- Default mode: one window titled "Waydroid" (lord-server log: `wayland: Waydroid: buffer 1x1 for 1280x800 logical`,
  in `/var/log/lordos/users/prueba/compositor.log`). `--multiwin` sets `persist.waydroid.multi_windows=true`: each Android task
  becomes its own `xdg_toplevel` with app id `waydroid.<package>`.
- Software rendering (`ro.hardware.gralloc=default`, `ro.hardware.egl=swiftshader`): this VM has no render node.
  `--gpu renderD<n>` gives Android that one render node (never `card*`; checked on the root side, the person must be
  able to open it) and switches to minigbm_gbm_mesa/mesa; docs/ANDROID.md §9.3. The GPU test runs offscreen with
  `--display <socket>` (a headless weston the person runs) and `prototype/android/gpu-test.sh`.
- Input: the launcher makes `/dev/input` and the hwcomposer's four FIFOs and keeps them open (docs/ANDROID.md §9.4);
  no need for `mkinput.sh` any more.
- Sound: Android's audio HAL reaches the person's pipewire-pulse only through lord-droid's filtering proxy
  (`/run/pulse/native` inside; one PipeWire client "Android"). The microphone is refused until `mic-on`. The VM has
  no sound card: create a null sink/source for tests with
  `pw-cli create-node adapter '{ factory.name=support.null-audio-sink node.name=lbr-test-sink media.class=Audio/Sink object.linger=true audio.position=[FL FR] }'`
  (and `media.class=Audio/Source/Virtual` for a microphone), then record the sink's monitor with
  `pw-record --target <default sink> -P '{ stream.capture.sink=true }' out.wav`.
- Clipboard: both ways through the standard `wl_data_device` (Waydroid's hwcomposer); nothing host-side.
  `sudo python3 -I prototype/android/clip.py /run/user/1000/lordos/remote.sock watch:20` prints the session clipboard
  as it changes, `set:TEXT` sets it (root: the session's remote socket refuses other users).
- Shared VM: take `flock /tmp/lbr-droid.lock` around a stop/start and leave a line in `~/COORD-*.txt`.

## What is privileged (future LordOS admin.c actions)

| Step | Now (test VM) | Future |
|---|---|---|
| `modprobe binder_linux devices=binder,hwbinder,vndbinder` | by hand | X1 `android-binder` |
| `modprobe ip6_tables ip6table_filter ip6table_mangle ip6table_raw dummy` (netd's tables; a user namespace can't load modules) | by hand | part of X1 (fixed list) |
| `lord-droid start/stop` as root: systemd unit, loop + idmapped mounts, device nodes, cgroup delegation, uid map, pasta | `sudo` | X3 `android-start` / `android-stop` running `lord-droid run` with argv built in C |
| image files owned by root in `/var/lib/lordos/android/images` | `chown` by hand | X2 `android-image-install` |
