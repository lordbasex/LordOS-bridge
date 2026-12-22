#!/bin/bash
# Reproducible lordos-android build. Release builds run ONLY on the dedicated build VM (docs/ANDROID-IMAGE.md §5).
# TEST builds (userdebug, test-keys) on a shared machine go through build-host.sh (§5.1), which calls this script's
# bootstrap/sync/patch steps under resource limits. It runs as an unprivileged build user that NEVER has the signing keys:
# it produces an unsigned target-files zip, and sign.sh (run as the separate signing user, §6) signs it,
# verifies that no AOSP/LineageOS test key is left, and only then writes the images.
#
#   BASE=lineage-23.2 ./build.sh bootstrap   once per base: fetch the pinned Waydroid fragments (sha256-checked,
#                                            manifests/waydroid.lock), sync, write manifests/$BASE.pinned.xml
#                                            -> read it and commit it before any build
#   BASE=lineage-23.2 ./build.sh sync        sync exactly manifests/$BASE.pinned.xml (every project at a SHA)
#   BASE=lineage-23.2 ./build.sh patch       apply Waydroid's and our patches
#   IMAGE_BUILD=26 BASE=lineage-23.2 ./build.sh build
#                                            m target-files-package -> $DIST/<base>-<date>-b<N>/unsigned-target_files.zip;
#                                            IMAGE_BUILD (required) is the image's own build number, digits with at most
#                                            one lowercase letter after them, 8 characters at most (26, 25b), carried in
#                                            the image as ro.lordos.image.build with the day as ro.lordos.image.date
#                                            (LordOS's Settings > Android: "Android 17 · LordOS (build 26)")
#   BASE=lineage-24.0 ./build.sh otatools    m otatools-package only -> $DIST/otatools-<base>/otatools.zip and its sha256:
#                                            for the tools user of docs/ANDROID-IMAGE.md §6 (its own tree, no keys)
#
# On the maintainer's PC a release build runs through build-host.sh release, which puts it under the resource limits.
# The otatools.zip in the dist dir is for reference only; sign.sh never runs it (it uses the signing side's own).
# BASE: lineage-20 (patch-validation only), lineage-23.2, lineage-24.0 (our port of Waydroid's 23.2 line, fragments from
# lordbasex/android_vendor_waydroid; see docs/ANDROID-IMAGE.md §11).
# Environment: TOP (default /srv/lordos-android/src-$BASE), DIST (default /srv/lordos-android/dist),
# LORDOS (LordOS checkout for branding), JOBS (default nproc), OUT_DIR (Android's own variable, default $TOP/out: another
# output folder, e.g. to keep a userdebug tree's incremental build while a user build runs).
set -euo pipefail
HERE=$(cd "$(dirname "$0")" && pwd)
BASE=${BASE:-lineage-23.2}
TOP=${TOP:-/srv/lordos-android/src-$BASE}
DIST=${DIST:-/srv/lordos-android/dist}
LORDOS=${LORDOS:-/srv/lordos-android/LordOS}
JOBS=${JOBS:-$(nproc)}
LOCK=$HERE/manifests/waydroid.lock
PINNED=$HERE/manifests/$BASE.pinned.xml
case $BASE in
    lineage-20) LOS_BRANCH=lineage-20.0 ;;
    lineage-23.2|lineage-24.*) LOS_BRANCH=$BASE ;;
    *) echo "unknown BASE $BASE" >&2; exit 2 ;;
esac

die() { echo "build.sh: $*" >&2; exit 1; }
# shellcheck source=recipe.sh
. "$HERE/recipe.sh"
need() { command -v "$1" >/dev/null || die "missing: $1"; }

preflight() {
    need repo; need git; need curl; need python3; need rsvg-convert; need convert; need zip
    local mem disk
    mem=$(awk '/MemTotal/{print int($2/1048576)}' /proc/meminfo)
    mkdir -p "$(dirname "$TOP")"
    disk=$(df -BG --output=avail "$(dirname "$TOP")" | tail -1 | tr -dc 0-9)
    echo "build VM: $(nproc) cores, ${mem} GB RAM, ${disk} GB free"
    [ "$mem" -ge 30 ] || echo "warning: under 32 GB RAM; use JOBS<=8 and 32 GB swap" >&2
    [ "$disk" -ge 300 ] || die "need >= 300 GB free for $BASE"
    # The build user must never be able to read the signing keys (docs/ANDROID-IMAGE.md §6).
    [ -z "${LORDOS_ANDROID_KEYS:-}" ] || die "LORDOS_ANDROID_KEYS is set for the build user; keys belong to the signing user only"
    for d in /srv/lordos-android/keys /home/lordos-sign/keys; do
        ! ls "$d" >/dev/null 2>&1 || die "the build user can read $d; fix its owner/mode (signing user, 0700)"
    done
}

# Waydroid's manifest fragments at the pinned commit, each checked against the lock; never its generator script.
fetch_fragments() {
    local dest=$1 n=0
    mkdir -p "$dest"
    while read -r base commit sdk file sum repo; do
        [ "$base" = "$BASE" ] || continue
        # Sixth column: the GitHub repository holding the fragments (default Waydroid's; lineage-24.0 uses our
        # port, lordbasex/android_vendor_waydroid). Only owner/name characters are accepted.
        repo=${repo:-waydroid/android_vendor_waydroid}
        [[ $repo =~ ^[A-Za-z0-9_.-]+/[A-Za-z0-9_.-]+$ ]] || die "bad repository in $LOCK: $repo"
        [[ $commit =~ ^[0-9a-f]{40}$ ]] || die "not a commit SHA in $LOCK: $commit"
        curl -fsSL "https://raw.githubusercontent.com/$repo/$commit/manifest_scripts/manifests-$sdk/$file" \
            -o "$dest/$file.tmp"
        echo "$sum  $dest/$file.tmp" | sha256sum -c --quiet - || { rm -f "$dest/$file.tmp"; die "sha256 mismatch: $file"; }
        mv "$dest/$file.tmp" "$dest/$file"
        n=$((n + 1))
    done < <(grep -v '^#' "$LOCK")
    [ "$n" -eq 3 ] || die "no complete lock entry for $BASE in $LOCK"
}

bootstrap() {
    mkdir -p "$TOP" && cd "$TOP"
    [ -d .repo ] || repo init -u https://github.com/LineageOS/android.git -b "$LOS_BRANCH" --git-lfs --depth=1
    rm -rf .repo/local_manifests
    fetch_fragments .repo/local_manifests
    repo sync -c -j"$JOBS" --no-clone-bundle --no-tags --optimized-fetch --force-sync
    # This is the one step that follows branches. Its result is the reviewed pin every later build uses.
    repo manifest -r -o "$PINNED"
    echo "wrote $PINNED: read it (remotes, new projects), commit it, then: build.sh sync patch build"
}

sync() {
    [ -f "$PINNED" ] || die "no $PINNED: run bootstrap, review and commit the pinned manifest first"
    git -C "$HERE" diff --quiet -- "$PINNED" && git -C "$HERE" ls-files --error-unmatch "$PINNED" >/dev/null 2>&1 \
        || die "$PINNED is not committed as reviewed"
    if grep -E '<project ' "$PINNED" | grep -vqE 'revision="[0-9a-f]{40}"'; then
        die "$PINNED has a project without a commit SHA"
    fi
    mkdir -p "$TOP" && cd "$TOP"
    # a new tree (a tools user's, a dedicated release tree): only the manifest repository; the pin decides the rest
    [ -d .repo ] || repo init -u https://github.com/LineageOS/android.git -b "$LOS_BRANCH" --git-lfs --depth=1
    rm -rf .repo/local_manifests      # the pinned manifest is complete; fragments would duplicate projects
    # The pin becomes the checkout's active manifest (not `repo sync -m`, which is for that one run): later repo
    # commands, such as `repo info` in Waydroid's apply-patches.sh, must know the Waydroid projects too.
    # Patched projects (Waydroid's commits, our applied diffs) go back to a clean state first; the sync then
    # moves every project to its pinned SHA, and `patch` applies everything again exactly once.
    [ -d .repo/projects ] && repo forall -c 'git am --abort >/dev/null 2>&1; git reset -q --hard' || true
    cp "$PINNED" ".repo/manifests/lordos-pinned-$BASE.xml"
    repo init -m "lordos-pinned-$BASE.xml" >/dev/null
    repo sync -c -j"$JOBS" --no-clone-bundle --no-tags --optimized-fetch --force-sync
    rm -f .lordos-waydroid-patched      # the sync put every project back on the pin: patch again
}

# Our device tree is copied into the source tree, not symlinked: the build's product lookup does not follow a
# symlinked directory ("Cannot locate config makefile for product"). Re-run before each build.
copy_device() {
    [ -L "$TOP/device/lordos" ] && rm -f "$TOP/device/lordos"
    mkdir -p "$TOP/device/lordos"
    rsync -a --delete "$HERE/device/lordos/" "$TOP/device/lordos/"
    if [ -f "$HERE/bootanimation/out/bootanimation.zip" ]; then
        mkdir -p "$TOP/device/lordos/lordos_android_x86_64/media"
        cp "$HERE/bootanimation/out/bootanimation.zip" "$TOP/device/lordos/lordos_android_x86_64/media/"
    fi
}

# prebuilts/mesa-tools keeps libLLVM in chunks (GitHub's file size limit); its wrappers join and check them
# (sha256) on first use. Android 17 runs the build with a read-only source tree, where that write fails
# ("mktemp: Read-only file system" from mesa_clc), so the library is joined here, before the build, by the
# wrapper itself; the build then only reads it.
mesa_tools() {
    local dir=$TOP/prebuilts/mesa-tools sum lib
    [ -x "$dir/mesa_clc" ] || return 0
    "$dir/mesa_clc" --version >/dev/null 2>&1 || true
    for sum in "$dir"/root/lib64/*.sha256; do
        [ -e "$sum" ] || continue
        lib=${sum%.sha256}
        [ "$(sha256sum "$lib" 2>/dev/null | cut -d' ' -f1)" = "$(cut -d' ' -f1 "$sum")" ] \
            || die "prebuilts/mesa-tools: ${lib##*/} could not be joined and checked"
    done
}

patch() {
    cd "$TOP"
    set +u; source build/envsetup.sh >/dev/null; set -u
    # Waydroid's patches (code from vendor/extra at the pinned SHA). Its script reports a conflict and goes on;
    # a conflict is accepted only for a patch listed in patches/$BASE/waydroid-replaced.txt, i.e. one we carry
    # ported onto the current upstream in patches/$BASE/ (applied below).
    local wlog allowed=$HERE/patches/$BASE/waydroid-replaced.txt bad=0
    # Waydroid's script is not idempotent: its "already applied" check matches author date + subject in a
    # format some patches do not keep, so a second run tries them again and reports conflicts. It runs once
    # per sync (the marker is removed by sync); our own patches below are idempotent.
    if [ -f .lordos-waydroid-patched ]; then
        echo "Waydroid patches already applied since the last sync"
        copy_device; apply_ours; return 0
    fi
    wlog=$(mktemp)
    apply-waydroid-patches 2>&1 | sed 's/\x1b\[[0-9;]*m//g; s/\x1b(B//g' | tee "$wlog" || true
    for c in $(sed -n 's/^ *Setting \(.*\) as Conflicts$/\1/p' "$wlog"); do
        if [ -f "$allowed" ] && grep -qxF "$c" "$allowed"; then echo "replaced by our port: $c"
        else echo "Waydroid patch does not apply and has no port: $c" >&2; bad=1; fi
    done
    if grep -q '^error: project .* not found' "$wlog"; then echo "Waydroid patches name a project that is not checked out" >&2; bad=1; fi
    rm -f "$wlog"
    [ $bad -eq 0 ] || die "Waydroid patches: see above"
    touch .lordos-waydroid-patched
    copy_device
    apply_ours
}

# Our patches of one project form a stack (later ones may change lines earlier ones added), so they are
# checked as a stack, not one by one: the project's working tree is compared with HEAD plus its first k
# patches, in a scratch index (nothing is written to the project to compare). All applied: nothing to do.
# The first k applied: the rest are applied. Anything else (other local changes, a patch that no longer
# applies to HEAD) stops with a message instead of guessing.
apply_ours() {
    local dir=$HERE/patches/$BASE proj
    cd "$TOP"
    [ -d "$dir" ] || { echo "no patches for $BASE yet" >&2; return 0; }
    for proj in $(cd "$dir" && find . -name '*.patch' -printf '%h\n' | sed 's|^\./||' | sort -u); do
        apply_stack "$proj" "$dir/$proj"
    done
}

apply_stack() {
    local proj=$1 pdir=$2 idx patches=() paths=() trees=() cur k n f
    mapfile -t patches < <(find "$pdir" -maxdepth 1 -name '*.patch' | sort)
    n=${#patches[@]}
    idx=$(mktemp "${TMPDIR:-/tmp}/lordos-index.XXXXXX")
    # trees[k] = HEAD + the first k patches; paths = every file the patches touch (also files they create)
    GIT_INDEX_FILE=$idx git -C "$proj" read-tree HEAD
    trees[0]=$(GIT_INDEX_FILE=$idx git -C "$proj" write-tree)
    for ((k = 1; k <= n; k++)); do
        f=${patches[k-1]}
        GIT_INDEX_FILE=$idx git -C "$proj" apply --cached "$f" 2>/dev/null \
            || { rm -f "$idx"; die "$proj: ${f##*/} does not apply on top of HEAD and the patches before it"; }
        trees[k]=$(GIT_INDEX_FILE=$idx git -C "$proj" write-tree)
        mapfile -t -O "${#paths[@]}" paths < <(git -C "$proj" apply --numstat "$f" | cut -f3-)
    done
    # The working tree as a tree: tracked changes, plus the files the patches touch (untracked new files)
    GIT_INDEX_FILE=$idx git -C "$proj" read-tree HEAD
    GIT_INDEX_FILE=$idx git -C "$proj" add -u
    # (only paths that exist: one a patch deletes is a tracked file, which add -u already records, and a
    # pathspec that matches nothing would make git add refuse all of them)
    local present=()
    for f in "${paths[@]}"; do [ -e "$proj/$f" ] && present+=("$f"); done
    [ ${#present[@]} -eq 0 ] || GIT_INDEX_FILE=$idx git -C "$proj" add -A -- "${present[@]}"
    cur=$(GIT_INDEX_FILE=$idx git -C "$proj" write-tree)
    rm -f "$idx"
    for ((k = n; k >= 0; k--)); do [ "$cur" = "${trees[k]}" ] && break; done
    [ "$k" -ge 0 ] || die "$proj: local changes that are not our patches (or a partly applied one); clean it first"
    [ "$k" -eq "$n" ] && { echo "already: $proj ($n)"; return 0; }
    for ((; k < n; k++)); do
        git -C "$proj" apply "${patches[k]}" && echo "applied: $proj/${patches[k]##*/}"
    done
}

# lunch for the user build; every variable the build reads is set here
lunch_user() {
    cd "$TOP"
    # (envsetup.sh's functions, lunch and m included, read variables that are not set: -u stays off after this)
    set +u; source build/envsetup.sh >/dev/null
    # Signing happens only in sign.sh; BoardConfig.mk refuses a user build that does not say so.
    export LORDOS_ANDROID_SIGNING=target-files
    # The build's user and host names go into ro.build.user/ro.build.host and, with no BUILD_NUMBER, into every
    # fingerprint ("eng.<user>"): fixed names, so an image says nothing about the machine it was built on.
    export BUILD_USERNAME=lordos BUILD_HOSTNAME=lordos-android
    local aosp_target_release=""
    [ -f vendor/lineage/vars/aosp_target_release ] && source vendor/lineage/vars/aosp_target_release
    # Android 14+ lunch takes <product>-<release>-<variant> (LineageOS 20 still takes <product>-<variant>)
    lunch lordos_android_x86_64${aosp_target_release:+-$aosp_target_release}-user
    # LineageOS turns on its board config (kernel variables its soong modules need) only for products named
    # lineage_*; ours is not, so say it is a Lineage build of this device.
    export LINEAGE_BUILD=lordos_android_x86_64
}

# Soong's otatools-package (Android 16 on); older trees left otatools.zip in $OUT
find_otatools() {
    local ota=$OUT/otatools.zip
    [ -f "$ota" ] || ota=$(ls -t "${OUT_DIR:-out}"/soong/.intermediates/build/make/tools/otatools_package/otatools-package/*/gen/otatools.zip 2>/dev/null | head -1)
    [ -n "$ota" ] && [ -f "$ota" ] || die "no otatools.zip (neither \$OUT nor Soong's otatools-package)"
    printf '%s\n' "$ota"
}

# The signing side's tools (§6), built by a user that is neither the image's build user nor the signing user
otatools() {
    local t0 out ota
    recipe_require "$HERE" || die "the signing side's tools are built from a committed recipe"
    copy_device
    mesa_tools
    source_check
    lunch_user
    t0=$(date +%s)
    m -j"$JOBS" otatools-package
    echo "build time: $(( ($(date +%s) - t0) / 60 )) min"
    ota=$(find_otatools)
    out=$DIST/otatools-$BASE
    mkdir -p "$out"
    cp "$ota" "$out/otatools.zip"
    (cd "$out" && sha256sum otatools.zip | tee otatools.sha256)
    echo "otatools in $out"
}

# The tree is the pin plus Waydroid's and our patches, project by project, and nothing else (check-source-tree.py)
source_check() {
    python3 -I "$HERE/check-source-tree.py" --base "$BASE" --jobs "$JOBS" ${1:+--report "$1"} "$TOP" "$HERE" \
        || die "the source tree is not the reviewed pin plus our patches (see above); use a tree of its own for releases"
}

build() {
    local ib=${IMAGE_BUILD:-}
    [[ $ib =~ ^[0-9]+[a-z]?$ ]] && [ ${#ib} -le 8 ] \
        || die "IMAGE_BUILD='$ib': the image's build number is required (digits, at most one lowercase letter, 8 characters at most)"
    recipe_require "$HERE" || die "a release is built from a committed recipe"
    "$HERE/bootanimation/make-bootanimation.sh" "$LORDOS"
    copy_device
    mesa_tools
    source_check
    lunch_user
    # the image's own build number and day (lordos_android_x86_64.mk)
    export LORDOS_IMAGE_BUILD=$ib LORDOS_IMAGE_DATE
    LORDOS_IMAGE_DATE=$(date +%Y%m%d)
    export BUILD_NUMBER=$LORDOS_IMAGE_DATE.$ib
    local t0 out ota
    t0=$(date +%s)
    # (-k: a long build names every error it has, not only the first; it still fails)
    # (once more after a failure: the linker crashed once on a host tool, 2026-12-22, and linked the same inputs five times
    # in a row afterwards. An error in the sources fails again.)
    m -k -j"$JOBS" target-files-package otatools-package || m -k -j"$JOBS" target-files-package otatools-package
    echo "build time: $(( ($(date +%s) - t0) / 60 )) min"
    out=$DIST/$BASE-$LORDOS_IMAGE_DATE-b$ib
    mkdir -p "$out"
    # again, now that everything was read: nobody edited the tree while it was being built
    source_check "$out/SOURCES.txt"
    # what the tree really holds (Waydroid's commits included), not a copy of the pin
    (cd "$TOP" && repo manifest -r --no-local-manifests -o "$out/manifest.xml") || die "repo manifest -r failed"
    gate_target_files "$HERE" "$(ls -t "$OUT"/obj/PACKAGING/target_files_intermediates/*-target_files*.zip | head -1)" "$out" "$ib" \
        || die "not a release candidate"
    ota=$(find_otatools)
    cp "$ota" "$out/otatools.zip"
    (cd "$out" && sha256sum unsigned-target_files.zip otatools.zip > unsigned.sha256)
    echo "unsigned target-files in $out; the signing user runs: sign.sh $out $BASE"
}

case ${1:-} in
    bootstrap) preflight; bootstrap ;;
    sync) preflight; sync ;;
    patch) patch ;;
    copy-device) copy_device ;;
    mesa-tools) mesa_tools ;;
    build) preflight; build ;;
    otatools) preflight; otatools ;;
    *) echo "usage: $0 bootstrap|sync|patch|build|otatools" >&2; exit 2 ;;
esac
