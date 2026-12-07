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
| Where | your Proxmox host (`PROXMOX_HOST`), VM **149 `lbr-mvp`** |
| Address | `$LBR_VM`, e.g. `192.168.0.41` (example address; DHCP: check `ip neigh` on the Proxmox host if it changes) |
| System | LordOS 0.8.9 install, updated to the 0.8.10~ws231 test packages; 4 cores, 6 GB RAM, virtio-gpu without 3D |
| User | `prueba`; the password is kept privately by the maintainer, outside the repository, and key login works. sudo needs no password on this VM (test only). |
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

- **LordOS's traffic lights**: Android draws its own caption bar (back, minimise, maximise, close). Every Android
  window is a display-sized transparent toplevel with the app as subsurfaces, so LordOS frames need lord-server to
  "adopt" it (proposal N2 in docs/PHASES.md).
- **Clicking a LordOS window under an Android window does not focus it** (the display-sized Android window takes the
  click). Raise it from the Dock instead. The fix is proposal N1, a tested patch for lord-server
  (`docs/proto/patches/lordos-hit-input-region.patch`), being ported to LordOS 0.8.10 separately.
- **Launcher and Search**: apps you install appear (with their icons); Android's own system apps are hidden because
  Waydroid marks them `NoDisplay=true`. `lord-droid-wm sync` writes complete entries with checked icons (§4.1).
- **The LordOS Store page**: the Store still shows "Android apps · Soon"; the page is a proposal
  (`docs/proto/store-lordos-needs.md`) that needs hooks X7, X11, X12 and X16.
- LordOS input methods (accents through compose, CJK) do not reach Android (N8); the keyboard layout name is guessed by
  Waydroid ("Spanish (Latin American)" becomes Spain's layout, N9).
- Camera, location and notifications into LordOS are later stages. Copy from Android into LordOS worked in the `wm`
  prototype (Markor → Terminal); not retested on this VM.
- The firewall does not see Android as an app (Waydroid's NAT bridge); the product uses `pasta` instead.
- Software rendering is slow (F-Droid's own client takes about a minute to load its index on this VM).

### 4.1 Things the prototypes learned the hard way

- **Multi-window has to be in Waydroid's base properties.** `waydroid prop set persist.waydroid.multi_windows true`
  only works while a session runs, and `waydroid init -f` rewrites `/var/lib/waydroid/waydroid_base.prop`. Without it
  Android opens full-screen with its own navigation bar. `run-mvp.sh` appends the line to the base props after init and
  restarts the container; never re-run `enable` after that (it would init again).
- **Nothing is drawn until the host says which apps are active** (`waydroid.active_apps`). Waydroid's
  `app launch` sets it; `prototype/android/waydroid-shim` does the same for `lord-droid`.
- **`/dev/input` must exist before Android starts.** Keys and pointer reach Android through FIFOs in
  `/dev/input/wl_*_events`; without the directory the composer logs "Failed to open pipe to InputFlinger" and Android
  gets no input. Stock Waydroid creates it; `lord-droid` must too (N10).
- **The on-screen keyboard.** Android's default (`show_ime_with_hard_keyboard=1`) maps the soft keyboard as its own
  window `waydroid.InputMethod`: it takes focus and a Dock entry and covers the bottom of the screen. `run-mvp.sh` sets
  it to 0 and disables the AOSP keyboard (`lord-droid-wm settings` does the same); hardware typing keeps working (N7).
- **`waydroid app install` must run as the session's user** (as root it says "session is stopped" and installs
  nothing), while `waydroid shell` needs root.
- **Focus can drift**: in the `wm` run, keys and clicks once went to the task Android had focused, not the one LordOS
  raised (N3); to be rechecked on a clean boot.

## 5. Reset the VM

```sh
./build/lordos-bridge android disable --yes
sudo rm -rf /var/lib/waydroid ~/.local/share/waydroid ~/.cache/lordos-bridge ~/.config/lordos-bridge
```

Then run the script again from §2.
