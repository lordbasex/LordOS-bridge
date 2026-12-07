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
#   5. F-Droid: APK downloaded from f-droid.org, its GPG signature checked, installed, allowed to install apps
#   6. open F-Droid as a LordOS window
set -eu

[ "${LORDOS_BRIDGE_TEST_VM:-}" = 1 ] || { echo "run-mvp: test VMs only; set LORDOS_BRIDGE_TEST_VM=1 on a test VM" >&2; exit 2; }
[ "$(id -u)" != 0 ] || { echo "run-mvp: run it as the desktop user, not root (it uses sudo where needed)" >&2; exit 2; }
BIN=${LORDOS_BRIDGE:-./build/lordos-bridge}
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

say "3. rendering"
soft=0
if ! ls /dev/dri/renderD* >/dev/null 2>&1; then soft=1
# a virtio GPU (virtual machines) has 3D only with virgl: debugfs says "virgl : yes"
elif sudo sh -c 'ls /sys/kernel/debug/dri/*/virtio-gpu-features' >/dev/null 2>&1 &&
     ! sudo sh -c 'grep -Eqs "^virgl +: yes" /sys/kernel/debug/dri/*/virtio-gpu-features'; then soft=1
fi
P=/var/lib/waydroid/waydroid_base.prop
if [ $soft = 1 ] && ! grep -q '^ro.hardware.egl=swiftshader' $P; then
    echo "no 3D GPU: software rendering (swiftshader)"
    sudo sed -i -e 's/^ro.hardware.gralloc=.*/ro.hardware.gralloc=default/' -e 's/^ro.hardware.egl=.*/ro.hardware.egl=swiftshader/' $P
    waydroid session stop || true
    sudo systemctl restart waydroid-container.service
    # restart the session the backend started (not `enable` again: `waydroid init -f` would rewrite the props)
    systemd-run --user --collect --unit=lordos-bridge-waydroid-session-2 --setenv=WAYLAND_DISPLAY \
        --setenv=XDG_RUNTIME_DIR /usr/bin/waydroid session start
else
    echo "GPU rendering (gbm + mesa)"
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

say "5. F-Droid"
if ! waydroid app list 2>/dev/null | grep -q 'packageName: org.fdroid.fdroid$'; then
    curl -fsSL -o "$WORK/F-Droid.apk" https://f-droid.org/F-Droid.apk
    curl -fsSL -o "$WORK/F-Droid.apk.asc" https://f-droid.org/F-Droid.apk.asc
    G="$WORK/gnupg"; mkdir -p "$G"; chmod 700 "$G"
    gpg --homedir "$G" -q --keyserver hkps://keys.openpgp.org --recv-keys "$FDROID_KEY_FPR"
    gpg --homedir "$G" --status-fd 1 --verify "$WORK/F-Droid.apk.asc" "$WORK/F-Droid.apk" 2>/dev/null |
        grep -q "VALIDSIG $FDROID_KEY_FPR" || { echo "run-mvp: F-Droid.apk signature check failed" >&2; exit 1; }
    waydroid app install "$WORK/F-Droid.apk"
    sleep 3
fi
adb_sh appops set org.fdroid.fdroid REQUEST_INSTALL_PACKAGES allow

say "6. opening F-Droid"
waydroid app launch org.fdroid.fdroid
echo "F-Droid opens as its own window. Search an app, Install, confirm Android's dialog; then open it from F-Droid"
echo "or with: waydroid app launch <package>."
