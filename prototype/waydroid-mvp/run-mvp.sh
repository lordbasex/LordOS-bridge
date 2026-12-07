#!/bin/sh
# run-mvp.sh — the Waydroid-based MVP on a TEST VIRTUAL MACHINE running LordOS (docs/PROTOTYPE.md).
#
# TEST VMs ONLY. Stock Waydroid runs a privileged LXC container as root and makes /dev/binder and the GPU render node
# world-writable (docs/ANDROID.md §9). Never run this on a computer someone uses every day.
#
# Run it as the desktop user, in the LordOS Terminal or over ssh, from the repository root after `make`:
#   LORDOS_BRIDGE_TEST_VM=1 sh prototype/waydroid-mvp/run-mvp.sh
#
# Steps (each prints what it does; re-running skips what is done):
#   1. install Waydroid from its official repository (repo.waydro.id), key fingerprint checked
#   2. lordos-bridge android enable --backend waydroid   (binder, VANILLA image, container, session, multi-window)
#   3. software rendering when the GPU has no 3D (virtio-gpu without virgl, no render node)
#   4. turn off Android's on-screen keyboard (a hardware keyboard is there)
#   5. the store: lordos-bridge-store refresh (F-Droid's signed index), search, install APP (default Catima)
#      with --backend waydroid, and open it as a LordOS window
#   6. optional (MVP_FDROID_APP=1): the F-Droid client app itself (APK GPG-checked with F-Droid's key)
set -eu

[ "${LORDOS_BRIDGE_TEST_VM:-}" = 1 ] || { echo "run-mvp: test VMs only; set LORDOS_BRIDGE_TEST_VM=1 on a test VM" >&2; exit 2; }
[ "$(id -u)" != 0 ] || { echo "run-mvp: run it as the desktop user, not root (it uses sudo where needed)" >&2; exit 2; }
BIN=${LORDOS_BRIDGE:-./build/lordos-bridge}
STORE=${LORDOS_BRIDGE_STORE:-./build/lordos-bridge-store}
APP=${MVP_APP:-me.hackerchick.catima}
case $APP in *[!A-Za-z0-9._]*|"") echo "run-mvp: bad package name" >&2; exit 2;; esac
[ -x "$BIN" ] || { echo "run-mvp: $BIN missing; run make first" >&2; exit 2; }
export XDG_RUNTIME_DIR="${XDG_RUNTIME_DIR:-/run/user/$(id -u)}"
export WAYLAND_DISPLAY="${WAYLAND_DISPLAY:-wayland-0}"
[ -S "$XDG_RUNTIME_DIR/$WAYLAND_DISPLAY" ] || { echo "run-mvp: no LordOS session ($XDG_RUNTIME_DIR/$WAYLAND_DISPLAY); sign in on the desktop first" >&2; exit 2; }

WAYDROID_KEY_FPR=7CE0331F71E0A238BB1002D70E406D181DCEE19C   # repo.waydro.id signing key (checked 2026-12-06)
FDROID_KEY_FPR=37D2C98789D8311948394E3E41E7044E1DBA2E89     # F-Droid's release key
WORK="${HOME}/.cache/lordos-bridge-mvp"
mkdir -p "$WORK"
say() { printf '\n== %s\n' "$*"; }
adb_sh() { sudo waydroid shell -- "$@"; }

say "1. Waydroid from its official repository"
if ! command -v waydroid >/dev/null 2>&1; then
    . /etc/os-release
    curl -fsSL https://repo.waydro.id/waydroid.gpg -o "$WORK/waydroid.gpg"
    # keep ONLY the pinned key: apt trusts every key in a signed-by file, so extra keys must not get in
    sh "$(dirname "$0")/clean-key.sh" "$WORK/waydroid.gpg" "$WORK/waydroid-clean.gpg" "$WAYDROID_KEY_FPR" ||
        { echo "run-mvp: the downloaded Waydroid key is not the pinned one" >&2; exit 1; }
    sudo install -m 0644 "$WORK/waydroid-clean.gpg" /usr/share/keyrings/waydroid.gpg
    echo "deb [signed-by=/usr/share/keyrings/waydroid.gpg] https://repo.waydro.id/ ${VERSION_CODENAME} main" |
        sudo tee /etc/apt/sources.list.d/waydroid.list >/dev/null
    sudo apt-get update -q
    sudo DEBIAN_FRONTEND=noninteractive apt-get install -y -q waydroid
fi
waydroid --version

say "2. lordos-bridge android enable --backend waydroid"
if [ "$("$BIN" android status --json | python3 -I -c 'import json,sys; print(json.load(sys.stdin).get("state",""))')" != on ]; then
    "$BIN" android enable --backend waydroid --yes
fi

say "3. rendering and one window per app"
soft=0
if ! ls /dev/dri/renderD* >/dev/null 2>&1; then soft=1
# a virtio GPU (virtual machines) has 3D only with virgl: debugfs says "virgl : yes"
elif sudo sh -c 'ls /sys/kernel/debug/dri/*/virtio-gpu-features' >/dev/null 2>&1 &&
     ! sudo sh -c 'grep -Eqs "^virgl +: yes" /sys/kernel/debug/dri/*/virtio-gpu-features'; then soft=1
fi
P=/var/lib/waydroid/waydroid_base.prop
changed=0
if [ $soft = 1 ]; then
    echo "no 3D GPU: software rendering (swiftshader)"
    if ! grep -q '^ro.hardware.egl=swiftshader' $P; then
        sudo sed -i -e 's/^ro.hardware.gralloc=.*/ro.hardware.gralloc=default/' -e 's/^ro.hardware.egl=.*/ro.hardware.egl=swiftshader/' $P
        changed=1
    fi
else
    echo "GPU rendering (gbm + mesa)"
fi
# multi-window in the base props: `waydroid prop set` only works while a session runs, and is lost on restart
if ! grep -q '^persist.waydroid.multi_windows=true' $P; then
    echo persist.waydroid.multi_windows=true | sudo tee -a $P >/dev/null
    changed=1
fi
if [ $changed = 1 ]; then
    waydroid session stop || true
    sudo systemctl restart waydroid-container.service
    # restart the session the backend started (not `enable` again: `waydroid init -f` would rewrite the props)
    systemd-run --user --collect --unit=lordos-bridge-waydroid-session-2 --setenv=WAYLAND_DISPLAY \
        --setenv=XDG_RUNTIME_DIR /usr/bin/waydroid session start
fi

echo "waiting for Android to boot…"
i=0
until [ "$(adb_sh getprop sys.boot_completed 2>/dev/null | tr -d '\r')" = 1 ]; do
    i=$((i + 1)); [ $i -lt 90 ] || { echo "run-mvp: Android did not boot in 3 minutes (waydroid log: ~/.local/share/waydroid/waydroid.log, sudo waydroid logcat)" >&2; exit 1; }
    sleep 2
done
echo "booted"

say "4. Android's on-screen keyboard off (hardware keyboard)"
adb_sh settings put secure show_ime_with_hard_keyboard 0
# otherwise the AOSP keyboard's (empty) surface still gets its own "InputMethod" Dock entry
adb_sh ime disable com.android.inputmethod.latin/.LatinIME >/dev/null 2>&1 || true

say "5. the LordOS-side store backend: F-Droid's signed index, search, install $APP"
"$STORE" refresh
"$STORE" search "${MVP_SEARCH:-catima}" | head -c 1200; echo
if ! waydroid app list 2>/dev/null | grep -q "packageName: $APP\$"; then
    # `waydroid app install` runs as the person (the session's user); the backend confirms Android's versionCode
    # with `sudo -n waydroid shell` because LORDOS_BRIDGE_TEST_VM=1 (stock Waydroid's shell needs root)
    "$STORE" --backend waydroid install "$APP"
fi
waydroid app list | grep -B1 "packageName: $APP\$"
echo "opening $APP"
sleep 4   # Android finishes registering a just-installed app before its launcher intent resolves
waydroid app launch "$APP"

if [ "${MVP_FDROID_APP:-0}" = 1 ]; then
say "6. the F-Droid client app (optional)"
if ! waydroid app list 2>/dev/null | grep -q 'packageName: org.fdroid.fdroid$'; then
    curl -fsSL -o "$WORK/F-Droid.apk" https://f-droid.org/F-Droid.apk
    curl -fsSL -o "$WORK/F-Droid.apk.asc" https://f-droid.org/F-Droid.apk.asc
    G="$WORK/gnupg"; mkdir -p "$G"; chmod 700 "$G"
    gpg --homedir "$G" -q --keyserver hkps://keys.openpgp.org --recv-keys "$FDROID_KEY_FPR"
    # the signature is made by a subkey: VALIDSIG's last field is the primary key's fingerprint
    gpg --homedir "$G" --status-fd 1 --verify "$WORK/F-Droid.apk.asc" "$WORK/F-Droid.apk" 2>/dev/null |
        grep -Eq "^\[GNUPG:\] VALIDSIG [0-9A-F]{40} .* $FDROID_KEY_FPR\$" || { echo "run-mvp: F-Droid.apk signature check failed" >&2; exit 1; }
    waydroid app install "$WORK/F-Droid.apk"
    sleep 3
fi
adb_sh appops set org.fdroid.fdroid REQUEST_INSTALL_PACKAGES allow
waydroid app launch org.fdroid.fdroid
fi
echo "done: $APP is open as its own LordOS window (Dock entry with its icon)."
