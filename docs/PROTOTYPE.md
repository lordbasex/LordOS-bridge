# Running the Android prototype (Waydroid MVP)

This is the quickest way to see Android apps on LordOS today: **stock Waydroid** driven by `lordos-bridge`, with the
F-Droid catalog read by `lordos-bridge-store`. It replaces nothing. Our own `lord-droid` launcher (an unprivileged
container, docs/ANDROID.md §7) takes its place once the LordOS hooks are approved.

> **Test virtual machines only.** Stock Waydroid runs a privileged LXC container as root and makes `/dev/binder` and
> the GPU render node world-writable for every user on the computer (docs/ANDROID.md §9). Never run it on a computer
> someone uses every day. `lordos-bridge` refuses the `waydroid` backend unless `LORDOS_BRIDGE_TEST_VM=1`.

## 1. The ready test VM

| | |
|---|---|
| Where | PROXMOX_HOST, VM **149 `lbr-mvp`** |
| Address | `192.168.0.41` (DHCP; check `ip neigh` on PROXMOX_HOST if it changes) |
| System | LordOS 0.8.9 install, updated to the 0.8.10~ws231 test packages; 4 cores, 6 GB RAM, virtio-gpu without 3D |
| User | `prueba`; the password is in the maintainer's private file a private file on the maintainer's machine, and the maintainer's ssh key works. sudo needs no password on this VM (test only). |
| Already done | Waydroid 1.6.3 installed and initialised (VANILLA image), `lordos-bridge` built in `~/lordos-bridge`, Catima installed from F-Droid |

Open the VM's console in Proxmox (or use the `screendump` helper), sign in on the LordOS lock screen if it is locked.

## 2. Run it (on the test VM, as `prueba`, in the LordOS Terminal or over ssh)

```sh
cd ~/lordos-bridge
LORDOS_BRIDGE_TEST_VM=1 sh prototype/waydroid-mvp/run-mvp.sh
```

What it does, step by step (re-running skips what is done; about 7 minutes the first time, 30 seconds after):

1. Installs Waydroid from `repo.waydro.id`. Only the pinned signing key goes into apt's keyring
   (`prototype/waydroid-mvp/clean-key.sh`).
2. `lordos-bridge android enable --backend waydroid`: binder, `waydroid init -s VANILLA` (Android 13, LineageOS 20,
   about 1 GB, checked by Waydroid against its OTA hash), container and session.
3. Software rendering when the GPU has no 3D (a virtual machine without virgl), and one window per app
   (`persist.waydroid.multi_windows=true`).
4. Turns off Android's on-screen keyboard (a hardware keyboard is there).
5. `lordos-bridge-store refresh`: F-Droid's signed index (entry.jar signature with F-Droid's pinned key, then
   index-v2 by its signed hash; parsed by the sandboxed `lordos-bridge-fdroid`), as the person. Then `search catima`
   and `--backend waydroid install me.hackerchick.catima`: the APK is checked against the SHA-256 in the signed
   index, `waydroid app install` runs as the person (as root, Waydroid says "session is stopped" and installs
   nothing), and the backend confirms Android's installed versionCode with `sudo -n /usr/bin/waydroid shell --
   dumpsys package <package>` (fixed argv; stock Waydroid's shell needs root). That sudo step happens only with
   `LORDOS_BRIDGE_TEST_VM=1` and passwordless sudo; without it the install is refused ("installed version can't be
   confirmed").
6. Opens Catima: it appears as **its own window on the LordOS desktop, with its icon in the Dock**.

Variables: `MVP_APP=<package>` and `MVP_SEARCH=<text>` choose another app; `MVP_FDROID_APP=1` also installs the
F-Droid client app (its APK checked with F-Droid's GPG key) so you can browse and install from inside Android.

## 3. Try more by hand

```sh
S=./build/lordos-bridge-store
$S search "notes"                          # JSON rows: id, name, summary, compat (native / needs ARM translation)
$S show org.fossify.notes                  # details, versions, permissions, anti-features
export LORDOS_BRIDGE_TEST_VM=1            # lets the waydroid backend confirm installs with `sudo -n waydroid shell`
$S --backend waydroid install org.fossify.notes
waydroid app launch org.fossify.notes      # a new LordOS window
$S --backend waydroid installed            # what Android has
$S --backend waydroid remove org.fossify.notes
./build/lordos-bridge android status --json
./build/lordos-bridge android disable --yes        # stops Android
```

Apps that ship only ARM code show `"compat":"needsTranslation"` and will not run (no translator on this VM; nothing
from Google or Intel is downloaded).

## 4. What you will see, and what is not there yet

Works (screenshots in `~/Pictures/LordOS QA/lordos-bridge-mvp/` on the maintainer's machine):

- Each Android app is its own window on lord-server, with its name in the menu bar and its icon in the Dock.
- Mouse, keyboard, maximise, paste from LordOS into Android, sound through PipeWire (one client "Waydroid"),
  network.
- F-Droid's catalog, search and install from the LordOS side (`lordos-bridge-store`).

Not yet:

- **LordOS's traffic lights**: Android draws its own caption bar (back, minimise, maximise, close). LordOS frames for
  Android windows are the `wm` prototype's work and need a LordOS change (docs/ANDROID.md §9, "What LordOS would
  need").
- **Launcher and Search**: Waydroid marks its entries `NoDisplay=true`; `lord-droid-wm` (branch `proto/wm`) writes
  proper entries.
- **The LordOS Store page**: the Store still shows "Android apps · Soon"; the page is a proposal
  (`docs/proto/store-lordos-needs.md`) that needs hooks X7, X11, X12 and X16.
- Copy from Android into LordOS was not tested; camera, location, notifications into LordOS are later stages.
- The firewall does not see Android as an app (Waydroid's NAT bridge); the product uses `pasta` instead.
- Software rendering is slow (F-Droid's own client takes about a minute to load its index on this VM).

## 5. Reset the VM

```sh
./build/lordos-bridge android disable --yes
sudo rm -rf /var/lib/waydroid ~/.local/share/waydroid ~/.cache/lordos-bridge ~/.config/lordos-bridge
```

Then run the script again from §2.
