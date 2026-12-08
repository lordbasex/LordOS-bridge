# Running a TEST lordos-android image on the maintainer's computer (checklist)

Status: **plan only, nothing here has been run on his computer.** It needs the coordinator's go-ahead and the
maintainer told first: Android's windows appear in his own LordOS session while it runs. Images are TEST builds
(userdebug, test-keys, "TEST — not for release"). The test VM procedure is [droid-howto.md](droid-howto.md); this is
the same thing, made reversible, for a computer someone uses every day.

## 1. What changes on the computer

Everything below is removed again by §5. Nothing goes in `/etc`, no package is installed (no apt, no dpkg), the
network and sound configuration are not touched, `~/Machines` and the Machines app are not touched.

| What | Where | Lifetime | Size |
|---|---|---|---|
| Kernel modules `binder_linux` (devices=binder,hwbinder,vndbinder), `ip6_tables ip6table_filter ip6table_mangle ip6table_raw dummy` | kernel (modprobe, not in `/etc/modules-load.d`) | until unloaded or reboot | — |
| The launcher `lord-droid-image` (built from branch image/build-23.2) | `/usr/local/sbin/lord-droid-image`, root 0755 | until removed | ~0.2 MB |
| TEST images `system.img`, `vendor.img` | `/var/lib/lordos/android/images/`, root 0644 | until removed | 2.4 GB + 0.6 GB |
| Android's data for uid 1000 | `/var/lib/lordos/android/1000/` (host uids 0x40000000+) | until removed | grows to ~1–2 GB |
| Transient unit `lordos-android-1000.service` (systemd-run; holds the container, its cgroup, `lordos-net-android.scope` with pasta) | systemd, runtime only | until `stop` | ~3.3 GB RAM while running |
| Wayland security-context socket for Android | `/run/lordos-android/1000/` (root 0700), registered in lord-server through his own connection | until `stop` | — |
| Sound: one PipeWire client "Android" through lord-droid's filtering proxy (client only, no config, mic refused) | his pipewire-pulse | until `stop` | — |
| Only if step 4.5 is run: one launcher entry per Android app and checked icon copies | `~/.local/share/applications/waydroid.<package>.desktop`, `~/.local/share/lordos/android/icons/` | until removed | a few KB per app |

Not used: Waydroid, LXC, any privileged container, loop/device-mapper nodes beyond what lord-droid opens itself in
its own namespace, the GPU (the first run is software rendering; `--gpu` is a later, separate step).

## 2. Before (checks only, change nothing)

Run as him, read-only. Stop and report if any check fails.

```sh
uname -r                                    # Debian 6.12 kernel (binder_linux is a module there)
modinfo binder_linux >/dev/null && echo ok  # the module exists
lsmod | grep -E '^binder_linux' || echo "binder not loaded (expected)"
df -BG --output=avail /var/lib | tail -1    # at least 8 GB free
free -g | awk '/Mem:/{print $7 " GB available"}'   # at least 6 GB available
systemctl is-active waydroid-container 2>/dev/null || echo "no waydroid (expected)"
sudo test -e /var/lib/lordos/android && echo "EXISTS: back it up first (§2.1)" || echo "no android dir (expected)"
systemctl list-units --all 'lordos-android-*' --no-legend   # nothing
findmnt -rn -o TARGET | grep -c /var/lib/lordos/android    # 0
```

### 2.1 Only if `/var/lib/lordos/android` already exists

Move it aside whole, record that you did, and put it back in §5.3:

```sh
sudo mv /var/lib/lordos/android /var/lib/lordos/android.before-test-$(date +%Y%m%d)
```

## 3. Install (all reversible, §5)

From the build host, with the TEST images and their `SHA256SUMS` (`dist/latest-lineage-23.2-TEST/`):

```sh
# copy to his computer (into his home, then root installs them)
rsync -a --sparse lordos-android-TEST-system.img lordos-android-TEST-vendor.img SHA256SUMS <pc>:lordos-android-test/
rsync -a --exclude build --exclude .git <worktree>/ <pc>:lbr-image/
# on his computer
cd ~/lordos-android-test && sha256sum -c SHA256SUMS
cd ~/lbr-image && make build/lord-droid
sudo install -m 0755 build/lord-droid /usr/local/sbin/lord-droid-image
sudo install -d -m 0755 /var/lib/lordos/android/images
sudo install -m 0644 ~/lordos-android-test/lordos-android-TEST-system.img /var/lib/lordos/android/images/system.img
sudo install -m 0644 ~/lordos-android-test/lordos-android-TEST-vendor.img /var/lib/lordos/android/images/vendor.img
sudo modprobe binder_linux devices=binder,hwbinder,vndbinder
sudo sh -c 'for m in ip6_tables ip6table_filter ip6table_mangle ip6table_raw dummy; do modprobe $m; done'
```

## 4. Run and check

Tell him first: windows will open in his session for a few minutes.

1. `sudo lord-droid-image start --native-route --multiwin 1000`; wait for `sudo lord-droid-image shell 1000 getprop sys.boot_completed` = 1 (first boot ~40–65 s).
2. `sudo lord-droid-image status 1000` (memory, pids); `ip route` on the host is unchanged (pasta works in its own namespace).
3. F-Droid (test app only, its APK GPG-checked on the build host): `sudo lord-droid-image shell 1000 'cat > /data/local/tmp/F-Droid.apk' < F-Droid.apk`, `sudo lord-droid-image shell 1000 pm install -r /data/local/tmp/F-Droid.apk`, then `sudo lord-droid-image app 1000 launch org.fdroid.fdroid`: one normal-size LordOS window with its Dock icon.
4. Same checks as on the VM: a second app (`... app 1000 launch com.android.documentsui`) gets its own window inside the screen; one click on the window behind raises it and acts; copy/paste both ways; drag a corner to resize; networking (F-Droid's repository index loads).
5. Optional, only with his OK (it writes in his home): copy Android's icon export out (root reads it; it belongs to Android's uids), hand the copy to him, and sync as him, so nothing in his home is root-owned:
   `d=$(mktemp -d) && sudo cp /var/lib/lordos/android/1000/data/lordos/icons/* "$d"/ && sudo chown -R "$(id -u):$(id -g)" "$d" && lord-droid-wm sync --list "$d/apps.list"`; report its written/refused counts, then `rm -rf "$d"`.
6. Screenshots with LordOS's own screenshot tool; save them under `~/Pictures/LordOS QA/`.
7. Note: RAM (`status`), boot time, anything odd in `sudo lord-droid-image logs 1000`.

## 5. Uninstall and rollback

### 5.1 Stop

```sh
sudo lord-droid-image stop 1000            # clean shutdown, SIGKILL after 15 s
systemctl list-units --all 'lordos-android-*' --no-legend   # must be empty
```

### 5.2 Remove

```sh
# known lord-droid issue: Android's mounts under /data can leak into the host's mount namespace; unmount them first
findmnt -rn -o TARGET | awk 'index($0, "/var/lib/lordos/android/") == 1' | sort -r | while read -r t; do sudo umount -l "$t"; done
sudo rm -rf /var/lib/lordos/android            # images and Android's data
sudo rm -f /usr/local/sbin/lord-droid-image
sudo rm -rf /run/lordos-android
sudo modprobe -r ip6table_raw ip6table_mangle ip6table_filter ip6_tables dummy binder_linux 2>/dev/null || true   # or leave them to the next reboot
rm -rf ~/lordos-android-test ~/lbr-image
# only if 4.5 was run:
rm -f ~/.local/share/applications/waydroid.*.desktop && rm -rf ~/.local/share/lordos/android
```

`modprobe -r` may refuse while something still holds a module (then a reboot clears it); nothing else depends on them.

### 5.3 Put back what was there

If §2.1 moved an existing directory: `sudo mv /var/lib/lordos/android.before-test-<date> /var/lib/lordos/android`.

### 5.4 Verify the computer is as before

```sh
test -e /usr/local/sbin/lord-droid-image || echo ok
sudo test -e /var/lib/lordos/android && echo "present (only if 2.1 restored it)" || echo ok
findmnt -rn -o TARGET | grep -c /var/lib/lordos/android      # 0
systemctl list-units --all 'lordos-android-*' --no-legend     # empty
ls ~/.local/share/applications | grep -c '^waydroid\.'       # 0
pactl list clients short | grep -ci android                   # 0
ip route; ip -6 route                                          # same as before the run
```

## 6. Risks and how they are contained

| Risk | Containment |
|---|---|
| Android uses ~3.3 GB RAM and CPU at boot | unit limits (`MemoryMax`, `TasksMax`); run when he is not doing heavy work; `stop` frees it all |
| A leaked mount keeps `/var/lib/lordos/android` busy | the `umount -l` loop in §5.2; a reboot also clears it |
| A window misbehaves in his session | `sudo lord-droid-image stop 1000` closes every Android window at once |
| His sound | Android is a PipeWire client only; nothing is configured; the microphone is refused (no `--mic`, no `mic-on`) |
| His network | pasta in the container's own network namespace; no host route, firewall rule or DNS change |
| GPU driver | not used on the first run (software rendering); `--gpu renderD128` is a separate, later test with his OK |
| Signing | TEST images only; no release key is created, read or stored |
