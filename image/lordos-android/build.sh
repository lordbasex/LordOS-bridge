#!/bin/bash
# Reproducible lordos-android build. Runs ONLY on the dedicated build VM (docs/ANDROID-IMAGE.md §5),
# never on the maintainer's machine.
#
#   BASE=lineage-20   ./build.sh sync|patch|keys|build|all     (validation base: Waydroid's stable tree)
#   BASE=lineage-23.2 ./build.sh ...                           (Waydroid's dev/lineage-23.2 tree)
#   BASE=lineage-24.0 ./build.sh ...                           (needs our port of the Waydroid tree:
#                                                               WD_BRANCH, WD_MANIFEST_SCRIPT)
#
# Environment: TOP (source tree, default /srv/lordos-android/src-$BASE), KEYS (default
# /srv/lordos-android/keys), LORDOS (LordOS checkout for branding), JOBS (default nproc).
set -euo pipefail
HERE=$(cd "$(dirname "$0")" && pwd)
BASE=${BASE:-lineage-20}
TOP=${TOP:-/srv/lordos-android/src-$BASE}
KEYS=${KEYS:-/srv/lordos-android/keys}
LORDOS=${LORDOS:-/srv/lordos-android/LordOS}
JOBS=${JOBS:-$(nproc)}
case $BASE in
    lineage-20)   LOS_BRANCH=lineage-20.0; WD_BRANCH=lineage-20 ;;
    lineage-23.2) LOS_BRANCH=lineage-23.2; WD_BRANCH=dev/lineage-23.2 ;;
    lineage-24.*) LOS_BRANCH=$BASE; WD_BRANCH=${WD_BRANCH:?no upstream Waydroid tree for $BASE: set WD_BRANCH and WD_MANIFEST_SCRIPT of our port} ;;
    *) echo "unknown BASE $BASE" >&2; exit 2 ;;
esac

need() { command -v "$1" >/dev/null || { echo "missing: $1" >&2; exit 1; }; }

preflight() {
    need repo; need git; need curl; need python3; need rsvg-convert; need convert; need zip
    local mem disk
    mem=$(awk '/MemTotal/{print int($2/1048576)}' /proc/meminfo)
    disk=$(df -BG --output=avail "$(dirname "$TOP")" | tail -1 | tr -dc 0-9)
    echo "build VM: $(nproc) cores, ${mem} GB RAM, ${disk} GB free"
    [ "$mem" -ge 30 ] || echo "warning: under 32 GB RAM; use JOBS<=8 and 32 GB swap" >&2
    [ "$disk" -ge 300 ] || { echo "need >= 300 GB free for $BASE" >&2; exit 1; }
}

sync() {
    mkdir -p "$TOP" && cd "$TOP"
    [ -d .repo ] || repo init -u https://github.com/LineageOS/android.git -b "$LOS_BRANCH" --git-lfs --depth=1
    repo sync build/make
    # Waydroid's device/vendor trees and extra projects (Apache-2.0) are fetched by Waydroid's own
    # manifest generator for the chosen branch, never copied into this MIT repository. For a base
    # Waydroid has no tree for, WD_MANIFEST_SCRIPT points at our port's generator.
    local gen=${WD_MANIFEST_SCRIPT:-https://raw.githubusercontent.com/waydroid/android_vendor_waydroid/$WD_BRANCH/manifest_scripts/generate-manifest.sh}
    curl -fsSL "$gen" -o .repo/lordos-wd-generate-manifest.sh
    sha256sum .repo/lordos-wd-generate-manifest.sh    # recorded in the build log
    bash .repo/lordos-wd-generate-manifest.sh
    repo sync -c -j"$JOBS" --no-clone-bundle --no-tags --optimized-fetch --force-sync
    repo manifest -r -o "$HERE/manifests/$BASE-$(date +%Y%m%d).xml"   # record the exact revisions built
}

patch() {
    cd "$TOP"
    source build/envsetup.sh >/dev/null
    apply-waydroid-patches || true
    ln -sfn "$HERE/device/lordos" device/lordos
    local dir=$HERE/patches/$BASE
    [ -d "$dir" ] || { echo "no patches for $BASE yet" >&2; return 0; }
    for p in $(cd "$dir" && find . -name '*.patch' | sort); do
        proj=$(dirname "${p#./}")
        if git -C "$proj" apply --check --reverse "$dir/$p" 2>/dev/null; then echo "already: $p"; continue; fi
        git -C "$proj" apply "$dir/$p" && echo "applied: $p"
    done
}

keys() { "$HERE/keys/make-keys.sh" "$TOP" "$KEYS"; }

build() {
    "$HERE/bootanimation/make-bootanimation.sh" "$LORDOS"
    cd "$TOP"
    source build/envsetup.sh >/dev/null
    export LORDOS_ANDROID_KEYS=$KEYS
    lunch lordos_android_x86_64-user
    local t0=$(date +%s)
    m -j"$JOBS" systemimage vendorimage
    echo "build time: $(( ($(date +%s) - t0) / 60 )) min"
    local out=/srv/lordos-android/out/$BASE-$(date +%Y%m%d)
    mkdir -p "$out"
    cp "$OUT/system.img" "$out/lordos-android-system.img"
    cp "$OUT/vendor.img" "$out/lordos-android-vendor.img"
    (cd "$out" && ls -l && sha256sum lordos-android-*.img > SHA256SUMS)
}

case ${1:-all} in
    sync) preflight; sync ;; patch) patch ;; keys) keys ;; build) build ;;
    all) preflight; sync; patch; keys; build ;;
    *) echo "usage: $0 sync|patch|keys|build|all" >&2; exit 2 ;;
esac
