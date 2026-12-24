#!/bin/bash
# build-host.sh: build a TEST lordos-android image on a shared machine (a person's desktop), with hard resource
# limits, per-step logs and a build record. It drives build.sh's steps for the source side and adds the steps a
# test build needs. Every step is idempotent and can be re-run after an interruption.
#
#   build-host.sh deps         check the host tools; prints the apt command for what is missing (never runs sudo)
#   build-host.sh swap PATH... replace files of a TEST image copy with freshly built ones (hot swap, see swap_)
#   build-host.sh repo-tool    fetch Google's `repo` launcher, verify its signature and pinned sha256
#   build-host.sh bootstrap    repo init + Waydroid fragments (sha256 from manifests/waydroid.lock) + sync,
#                              then write manifests/$BASE.pinned.xml (read it and commit it before `sync`)
#   build-host.sh sync         sync exactly the committed pinned manifest
#   build-host.sh patch        apply Waydroid's patches and patches/$BASE/ (build.sh patch)
#   build-host.sh build        bootanimation + lunch $PRODUCT-$VARIANT + images, then the build record; the image
#                              gets the next build number (IMAGE_BUILD, see below) as ro.lordos.image.build
#   build-host.sh release      the user (release) build, unsigned: build.sh build under this script's limits, in its own
#                              output folder ($OUT_USER), between checks of the recipe, of the source tree and of the
#                              result (recipe.sh, check-source-tree.py, tests/check-user-build.py), and a record -> $DIST/<base>-<day>-b<N>/ (no -TEST). sign.sh signs it (§6); never publish
#                              what is in there unsigned
#   build-host.sh make <targets>   m <targets> in the build scope (a quick check of one module)
#   build-host.sh test-boot    copy the images to a lord-droid test VM and run the boot checks (tests/boot-check.sh)
#   build-host.sh vm-import    copy the reference test VM's disks (a Proxmox snapshot of VM_SRC_ID) into $VM_DIR
#   build-host.sh vm-start     run that copy headless on this machine (KVM, no display, user network, ssh on
#                              127.0.0.1:$VM_SSH_PORT only); a running build is narrowed so the VM fits
#   build-host.sh vm-stop      shut the local test VM down (ACPI, then stop) and give the build its CPUs back
#   build-host.sh vm-status    whether it runs, its limits, ssh reachability
#   build-host.sh vm-pin-keys  pin the reference VM's ssh host keys for 127.0.0.1:$VM_SSH_PORT (vm-import does it)
#   build-host.sh stop         thaw and stop a running step's scope (never kill build processes by name)
#   build-host.sh status       steps done, durations, disk, running scopes, load
#   build-host.sh clean        remove $TOP/out (CLEAN_ALL=1 also removes the source tree and the dist dir)
#
# `build` makes VARIANT=userdebug (test-keys) only. Its outputs are named and labelled "TEST — not for release".
# `release` makes the unsigned user build; only sign.sh, run by the signing user, turns it into a release
# (docs/ANDROID-IMAGE.md §5–6).
# This script never creates, reads or stores signing keys.
#
# Environment (defaults in brackets):
#   BUILD_ROOT [/srv/lordos-android-build]   BASE [lineage-23.2]   VARIANT [userdebug]
#   IMAGE_BUILD [next]                            the image's own build number: digits, at most one lowercase letter
#                                                    after them, 8 characters at most (26, or 25b for a second build
#                                                    of 25). Default: one more than the highest number in the dist
#                                                    names ($DIST/*-b<N>[x], with or without -TEST) and
#                                                    $BUILD_ROOT/image-build-last.
#                                                    It goes into the image (ro.lordos.image.build, with the day as
#                                                    ro.lordos.image.date; LordOS shows "Android 17 · LordOS (build
#                                                    26)") and names the dist dir <base>-<variant>-<day>-b<N>-TEST.
#   TOP [$BUILD_ROOT/src-$BASE]  DIST [$BUILD_ROOT/dist]  LOGS [$BUILD_ROOT/logs]  LORDOS [LordOS checkout, for art]
#   OUT_USER [out-user]                           Android's OUT_DIR for `release`, in $TOP (siso, Android 17's ninja, takes
#                                                    no folder outside the tree): the userdebug build's out/ stays as it is
#   JOBS [10] SYNC_JOBS [8]                       parallel build / network jobs (m -jJOBS, also siso/ninja)
#   HIGHMEM_JOBS [2]                              high-memory jobs at once (r8 and other JVM jobs)
#   CPUSET [0-7,10-17]                            CPUs the heavy steps are pinned to (taskset)
#   CPU_QUOTA [1600%] MEM_HIGH [92G] MEM_MAX [100G] IO_WEIGHT [20]   the systemd user scope every heavy step runs in
#   GUARD_METRIC [psi-others] PSI_MAX [20] PSI_RESUME [10] MIN_AVAIL_GB [24]   guard: freeze the scope while the
#                                                    CPU pressure (PSI cpu some avg60, %) of everything but the build
#                                                    stays above PSI_MAX for 60 s or available RAM is under
#                                                    MIN_AVAIL_GB; thaw below PSI_RESUME (psi-system: whole system)
#   MAX_LOAD [16] RESUME_LOAD [12]                with GUARD_METRIC=loadavg: the same on the kernel's 1-min load
#   TEST_VM [lbr-droid] TEST_UID [1000]           test-boot target (ssh host with passwordless sudo, lord-droid installed);
#                                                    TEST_VM=local: the local test VM (vm-start), over 127.0.0.1
#   VM_DIR [$BUILD_ROOT/vm] VM_CPUS [8] VM_MEM [16G] VM_CPUSET [6-9,16-19] VM_SSH_PORT [2222]   local test VM
#   VM_SRC [PROXMOX_HOST] VM_SRC_ID [148]             where vm-import copies the reference VM from
#   VM_SRC_SSH [lbr-droid]                        the reference VM itself: vm-import pins its ssh host keys (the
#                                                    copy has the same) for 127.0.0.1:$VM_SSH_PORT
#   While the local test VM runs, a build gets CPUSET_VM [0-5,10-15], CPU_QUOTA_VM [1200%], JOBS_VM [8],
#   MEM_HIGH_VM [70G], MEM_MAX_VM [78G] instead (also applied live to a build that is already running).
set -euo pipefail
HERE=$(cd "$(dirname "$0")" && pwd)
REPO_TOP=$(cd "$HERE/../.." && pwd)
BASE=${BASE:-lineage-23.2}
BUILD_ROOT=${BUILD_ROOT:-/srv/lordos-android-build}
TOP=${TOP:-$BUILD_ROOT/src-$BASE}
DIST=${DIST:-$BUILD_ROOT/dist}
LOGS=${LOGS:-$BUILD_ROOT/logs}
STATE=$BUILD_ROOT/state/$BASE
OUT_USER=${OUT_USER:-out-user}
# Scope units carry the base, so that status/stop/retune of one base never touch another base's build
# running at the same time from another checkout (e.g. lineage-23.2 and lineage-24.0).
UNIT_PREFIX=lordos-android-$BASE
LORDOS=${LORDOS:-$(cd "$REPO_TOP/../LordOS" 2>/dev/null && pwd || echo /srv/lordos-android/LordOS)}
VARIANT=${VARIANT:-userdebug}
PRODUCT=lordos_android_x86_64
# Limits set explicitly in the environment are kept as they are, also while the local test VM runs
USER_LIMITS="${JOBS:+JOBS }${CPUSET:+CPUSET }${CPU_QUOTA:+CPU_QUOTA }${MEM_HIGH:+MEM_HIGH }${MEM_MAX:+MEM_MAX }"
# -j10, under nice 19 and idle I/O (scoped): a 24.0 build at -j18 put this desktop at load 110 on 20 cores with
# r8/d8 JVMs while LordOS suites with timing checks ran (coordinator, 2026-12-14); a slower build is fine.
# lunch_and also caps soong's Go threads (GOMAXPROCS) and the high-memory pool (r8 and other JVM jobs at once).
# -j8 while the local test VM runs.
JOBS=${JOBS:-10}
HIGHMEM_JOBS=${HIGHMEM_JOBS:-2}
SYNC_JOBS=${SYNC_JOBS:-8}
CPU_QUOTA=${CPU_QUOTA:-1600%}
MEM_HIGH=${MEM_HIGH:-92G}
MEM_MAX=${MEM_MAX:-100G}
IO_WEIGHT=${IO_WEIGHT:-20}
# The build's threads are pinned to these CPUs (taskset). Pinning, not only CPUQuota, is what keeps the load
# average honest: under a quota alone, Go (soong) and the JVM start a thread per host CPU, the throttled threads
# stay runnable and the 1-min load reached 73 with 12 CPUs' worth of work. Default: cores 0-7 with both
# hyperthreads (i9-10900: CPU n and n+10 share a core), leaving cores 8-9 (CPUs 8,9,18,19) to the person.
# Budget (maintainer, 2026-12-07): the build may use up to 80 % of the machine, 20 % stays for the OS: 16 of 20
# CPUs, CPUQuota 1600 %, -j16, MemoryHigh 92G / MemoryMax 100G of 125 GB, the guard's RAM stop at 24 GB.
# (2026-12-06 it was 12 CPUs 0-5,10-15, 1200 %, -j12, 56G/64G.)
CPUSET=${CPUSET:-0-7,10-17}
MAX_LOAD=${MAX_LOAD:-16}
RESUME_LOAD=${RESUME_LOAD:-12}
MIN_AVAIL_GB=${MIN_AVAIL_GB:-24}
TEST_VM=${TEST_VM:-lbr-droid}
VM_DIR=${VM_DIR:-$BUILD_ROOT/vm}
VM_CPUS=${VM_CPUS:-8}
VM_MEM=${VM_MEM:-16G}
VM_CPUSET=${VM_CPUSET:-6-9,16-19}
VM_SSH_PORT=${VM_SSH_PORT:-2222}
VM_SRC=${VM_SRC:-PROXMOX_HOST}
VM_SRC_ID=${VM_SRC_ID:-148}
VM_SRC_SSH=${VM_SRC_SSH:-lbr-droid}
VM_UNIT=lordos-android-testvm
VM_KEY=${VM_KEY:-$HOME/.ssh/id_ed25519}
CPUSET_VM=${CPUSET_VM:-0-5,10-15} CPU_QUOTA_VM=${CPU_QUOTA_VM:-1200%} JOBS_VM=${JOBS_VM:-8}
MEM_HIGH_VM=${MEM_HIGH_VM:-70G} MEM_MAX_VM=${MEM_MAX_VM:-78G}
# The guest's host keys are pinned by vm-import (StrictHostKeyChecking=yes): a process that takes the port
# before the VM does is refused, and vm_port_ours checks that the port belongs to the VM's qemu anyway.
VM_SSH=(-p "$VM_SSH_PORT" -i "$VM_KEY" -o BatchMode=yes -o ConnectTimeout=5 -o StrictHostKeyChecking=yes
        -o UserKnownHostsFile="$VM_DIR/known_hosts" -o GlobalKnownHostsFile=/dev/null)
TEST_SSH_OPTS=()
if [ "$TEST_VM" = local ]; then TEST_VM=prueba@127.0.0.1; TEST_SSH_OPTS=("${VM_SSH[@]}"); fi
tssh() { ssh "${TEST_SSH_OPTS[@]}" "$@"; }
# The local port is the VM's only if the process listening on it is the qemu of our unit
vm_port_ours() {
    local main owner
    main=$(systemctl --user show -p MainPID --value "$VM_UNIT.service" 2>/dev/null)
    owner=$(ss -Hltnp "sport = :$VM_SSH_PORT" 2>/dev/null | grep -o 'pid=[0-9]*' | head -1 | cut -d= -f2)
    [ -n "$main" ] && [ "$main" != 0 ] && [ "$owner" = "$main" ]
}
# The pinned host keys of the reference VM, under the name ssh uses for the local port
vm_pin_keys() {
    ssh -o BatchMode=yes "$VM_SRC_SSH" 'cat /etc/ssh/ssh_host_*_key.pub' \
        | awk -v h="[127.0.0.1]:$VM_SSH_PORT" 'NF >= 2 {print h, $1, $2}' > "$VM_DIR/known_hosts.new"
    [ -s "$VM_DIR/known_hosts.new" ] || die "no host keys from $VM_SRC_SSH"
    mv -f "$VM_DIR/known_hosts.new" "$VM_DIR/known_hosts"
    echo "pinned $(wc -l < "$VM_DIR/known_hosts") host keys of $VM_SRC_SSH for [127.0.0.1]:$VM_SSH_PORT"
}
trsync() { rsync -e "ssh ${TEST_SSH_OPTS[*]}" "$@"; }
vm_running() { systemctl --user is-active -q "$VM_UNIT.service"; }
# The local test VM is ours: while it runs, the build gets the *_VM limits (except those set explicitly)
BASE_CPUSET=$CPUSET BASE_CPU_QUOTA=$CPU_QUOTA BASE_MEM_HIGH=$MEM_HIGH BASE_MEM_MAX=$MEM_MAX
if vm_running; then
    for v in JOBS CPUSET CPU_QUOTA MEM_HIGH MEM_MAX; do
        case " $USER_LIMITS " in *" $v "*) ;; *) eval "$v=\$${v}_VM" ;; esac
    done
fi
TEST_UID=${TEST_UID:-1000}
LABEL="TEST — not for release"

# Google's repo launcher. A move is a reviewed commit: fetch the new one, check the signature, record its sha256.
REPO_VERSION=2.71
REPO_SHA256=05f571deafd6ed6da0d20fa707dde29aa5624dbf35553d697a40dbdd4c8d178a
REPO_KEY_FPR=8BB9AD793E8E6153AF0F9A4416530D5E920F5C65     # "Repo Maintainer <repo@android.kernel.org>"

# Host packages (Debian 13). The AOSP tree brings its own JDK, clang, flex/bison/m4, make and ninja.
# Waydroid's Mesa is built with meson outside soong (external/mesa3d/android/mesa3d_cross.mk calls the host's
# meson, ninja, bison, flex, glslangValidator and python3 with mako).
DEPS_PKGS="git git-lfs python3 curl zip unzip rsync gnupg imagemagick librsvg2-bin libxml2-utils openssh-client meson ninja-build python3-mako glslang-tools bison flex"
DEPS_CMDS="git git-lfs python3 curl zip unzip rsync gpg convert rsvg-convert xmllint ssh scp systemd-run meson ninja glslangValidator bison flex"

export PATH=$BUILD_ROOT/bin:$PATH
mkdir -p "$LOGS" "$STATE"

die() { echo "build-host.sh: $*" >&2; exit 1; }

# The image's own build number (IMAGE_BUILD above); the same rule as lord-droid's (droid_image_build_ok)
image_build_ok() { [[ $1 =~ ^[0-9]+[a-z]?$ ]] && [ ${#1} -le 8 ]; }
[ -z "${IMAGE_BUILD:-}" ] || image_build_ok "$IMAGE_BUILD" || die "IMAGE_BUILD '$IMAGE_BUILD': digits, at most one lowercase letter after them, 8 characters at most"
IMAGE_BUILD=${IMAGE_BUILD:-} IMAGE_DATE=
# one more than the highest number already used: the dist names (-b24-, -b25b-) and the last collected build
next_image_build() {
    local max=0 n d
    for d in "$DIST"/*-b[0-9]* "$BUILD_ROOT/image-build-last"; do
        [ -e "$d" ] || continue
        if [ -f "$d" ]; then n=$(head -c 16 "$d" | tr -d '\n'); else n=${d##*-b}; n=${n%-TEST}; fi
        image_build_ok "$n" || continue
        n=${n%[a-z]}
        [ $((10#$n)) -gt $max ] && max=$((10#$n))
    done
    echo $((max + 1))
}
# shellcheck source=recipe.sh
. "$HERE/recipe.sh"
say() { printf '%(%F %T)T %s\n' -1 "$*"; }

# Run one step: a log under $LOGS with a timestamp on every line, a .done marker with start/end/rc.
step() {
    local name=$1; shift
    local log=$LOGS/$(date +%Y%m%d-%H%M%S)-$name.log t0 rc
    t0=$(date +%s)
    say "step $name: log $log"
    set +e
    ( "$@" ) 2>&1 | while IFS= read -r l; do printf '%(%F %T)T %s\n' -1 "$l"; done > "$log"
    rc=${PIPESTATUS[0]}
    set -e
    printf 'start=%s end=%s rc=%s log=%s\n' "$t0" "$(date +%s)" "$rc" "$log" > "$STATE/$name.last"
    [ "$rc" -eq 0 ] && cp "$STATE/$name.last" "$STATE/$name.done"
    say "step $name: rc=$rc in $(( ($(date +%s) - t0) / 60 )) min"
    [ "$rc" -eq 0 ] || { tail -30 "$log" >&2; die "step $name failed (rc=$rc), see $log"; }
}

# A heavy command inside a transient user scope with the limits, plus the load/RAM guard watching it.
scoped() {
    local unit=$UNIT_PREFIX-$1-$$; shift
    guard "$unit" &
    local g=$!
    set +e
    systemd-run --user --scope -q --unit="$unit" -p CPUQuota="$CPU_QUOTA" -p MemoryHigh="$MEM_HIGH" \
        -p MemoryMax="$MEM_MAX" -p IOWeight="$IO_WEIGHT" taskset -c "$CPUSET" nice -n 19 ionice -c3 "$@"
    local rc=$?
    set -e
    kill "$g" 2>/dev/null; wait "$g" 2>/dev/null || true
    return $rc
}
# What the guard measures (GUARD_METRIC):
#   psi-others (default)  CPU pressure of everything but the build: the highest PSI "cpu some avg60" among
#                  system.slice (the LordOS session: lordos.service, lord-server) and the person's own user and
#                  session cgroups, leaving out the build's scope. Freeze above PSI_MAX % for 60 s, thaw below
#                  PSI_RESUME %.
#   psi-system     the same thresholds on the whole system's PSI (/proc/pressure/cpu).
#   loadavg        the kernel's 1-min load average against MAX_LOAD / RESUME_LOAD.
# Why: the load average also counts tasks waiting on disk. Soong's scan of the tree on the build HDD (the
# person's system is on NVMe) put about 200 threads in D state and the load at 73 while CPU pressure was 0.4 %.
# The whole-system PSI is mostly the build's own threads waiting for its 12 pinned CPUs: 12-25 % for the build
# against 0.00-0.17 % for the person's session, sampled 2026-12-06. Approved by the maintainer 2026-12-07.
# Low RAM (< MIN_AVAIL_GB) freezes at once with every metric.
GUARD_METRIC=${GUARD_METRIC:-psi-others}
PSI_MAX=${PSI_MAX:-20}
PSI_RESUME=${PSI_RESUME:-10}
psi60() { sed -n 's/^some avg10=[0-9.]* avg60=\([0-9.]*\).*/\1/p' "$1" 2>/dev/null; }
# The cgroups whose CPU pressure counts: system.slice, then the person's cgroups one level down, except that
# app.slice (which holds the build's scope) is replaced by its children without the build.
others_cgroups() {
    local skip=$1 u=/sys/fs/cgroup/user.slice/user-$(id -u).slice d s c
    echo /sys/fs/cgroup/system.slice
    for d in "$u"/*/; do
        d=${d%/}
        if [ "${d##*/}" = "user@$(id -u).service" ]; then
            for s in "$d"/*/; do
                s=${s%/}
                if [ "${s##*/}" = app.slice ]; then
                    for c in "$s"/*/; do
                        c=${c%/}
                        case ${c##*/} in "$skip"|"$VM_UNIT.service") ;; *) echo "$c" ;; esac   # ours
                    done
                else echo "$s"; fi
            done
        else echo "$d"; fi
    done
}
guard_value() {
    case $GUARD_METRIC in
        loadavg) cut -d' ' -f1 /proc/loadavg ;;
        psi-system) psi60 /proc/pressure/cpu ;;
        *) others_cgroups "$1" | while read -r c; do psi60 "$c/cpu.pressure"; done | sort -g | tail -1 ;;
    esac
}
guard() {
    local unit=$1.scope frozen=0 high=0 v avail sp= hi lo
    if [ "$GUARD_METRIC" = loadavg ]; then hi=$MAX_LOAD lo=$RESUME_LOAD; else hi=$PSI_MAX lo=$PSI_RESUME; fi
    # The sleep must die with the guard: it holds the step's log pipe open otherwise.
    # A scope must never be left frozen when the guard goes (frozen units can't even be stopped).
    trap '[ -n "$sp" ] && kill "$sp" 2>/dev/null; [ $frozen -eq 1 ] && systemctl --user thaw "$unit" 2>/dev/null; exit 0' TERM
    while sleep 30 & sp=$!; wait "$sp"; do
        systemctl --user is-active -q "$unit" 2>/dev/null || { [ $frozen -eq 0 ] && continue; }
        v=$(guard_value "$unit")
        avail=$(awk '/MemAvailable/{print int($2/1048576)}' /proc/meminfo)
        # "stays" above the limit: two samples in a row (60 s); low RAM freezes at once
        if awk -v l="$v" -v m="$hi" 'BEGIN{exit !(l>m)}'; then high=$((high + 1)); else high=0; fi
        if [ $frozen -eq 0 ] && { [ $high -ge 2 ] || [ "$avail" -lt "$MIN_AVAIL_GB" ]; }; then
            systemctl --user freeze "$unit" 2>/dev/null && frozen=1 && echo "guard: FROZE $unit ($GUARD_METRIC $v, loadavg $(cut -d' ' -f1 /proc/loadavg), ${avail} GB available)"
        elif [ $frozen -eq 1 ] && awk -v l="$v" -v m="$lo" 'BEGIN{exit !(l<m)}' && [ "$avail" -ge "$MIN_AVAIL_GB" ]; then
            systemctl --user thaw "$unit" 2>/dev/null; frozen=0; high=0; echo "guard: thawed $unit ($GUARD_METRIC $v, ${avail} GB available)"
        fi
    done
}

deps() {
    local miss=0 c
    for c in $DEPS_CMDS; do
        if command -v "$c" >/dev/null; then printf '  ok       %s\n' "$c"; else printf '  MISSING  %s\n' "$c"; miss=1; fi
    done
    if python3 -c 'import mako' 2>/dev/null; then echo "  ok       python3 mako"; else echo "  MISSING  python3 mako"; miss=1; fi
    echo "packages: $(dpkg-query -W -f='${Package}=${Version} ' $DEPS_PKGS 2>/dev/null)"
    if [ $miss -ne 0 ]; then
        echo "install with (needs the machine owner's OK; this script never runs sudo):"
        echo "  sudo apt install $DEPS_PKGS"
        return 1
    fi
    local mem disk
    mem=$(awk '/MemTotal/{print int($2/1048576)}' /proc/meminfo)
    mkdir -p "$BUILD_ROOT"
    disk=$(df -BG --output=avail "$BUILD_ROOT" | tail -1 | tr -dc 0-9)
    echo "host: $(nproc) threads, ${mem} GB RAM, ${disk} GB free in $BUILD_ROOT; limits: $CPU_QUOTA CPU, $MEM_MAX RAM, -j$JOBS"
    [ "$disk" -ge 300 ] || die "need >= 300 GB free in $BUILD_ROOT"
}

repo_tool() {
    local bin=$BUILD_ROOT/bin gh=$BUILD_ROOT/gnupg
    mkdir -p "$bin" && install -d -m 0700 "$gh"
    if [ -x "$bin/repo" ] && echo "$REPO_SHA256  $bin/repo" | sha256sum -c --quiet - 2>/dev/null; then
        echo "repo $REPO_VERSION already in $bin (sha256 ok)"; return 0
    fi
    curl -fsSL https://storage.googleapis.com/git-repo-downloads/repo -o "$bin/repo.new"
    curl -fsSL https://storage.googleapis.com/git-repo-downloads/repo.asc -o "$bin/repo.asc"
    # The key is the one the launcher itself carries; we accept it only by its full fingerprint.
    python3 -I -c 'import re,sys; print("\n".join(re.findall(r"-----BEGIN PGP PUBLIC KEY BLOCK-----.*?-----END PGP PUBLIC KEY BLOCK-----", open(sys.argv[1]).read(), re.S)))' \
        "$bin/repo.new" | GNUPGHOME=$gh gpg -q --import 2>/dev/null
    GNUPGHOME=$gh gpg --status-fd 1 --verify "$bin/repo.asc" "$bin/repo.new" 2>/dev/null | grep -q "VALIDSIG $REPO_KEY_FPR" \
        || { rm -f "$bin/repo.new"; die "repo launcher: no valid signature by $REPO_KEY_FPR"; }
    echo "$REPO_SHA256  $bin/repo.new" | sha256sum -c --quiet - \
        || die "repo launcher: signature ok but sha256 is not the pinned one (a new release?): $(sha256sum "$bin/repo.new" | cut -d' ' -f1); review and move REPO_SHA256"
    chmod 0755 "$bin/repo.new" && mv "$bin/repo.new" "$bin/repo"
    echo "repo $REPO_VERSION installed in $bin (signature + sha256 ok)"
}

# build.sh with this host's paths; its preflight checks disk and that no signing key is readable.
bsh() { env TOP="$TOP" DIST="$DIST" LORDOS="$LORDOS" BASE="$BASE" PATH="$PATH" JOBS="$1" "$HERE/build.sh" "${@:2}"; }

bootstrap() { scoped bootstrap env TOP="$TOP" DIST="$DIST" LORDOS="$LORDOS" BASE="$BASE" PATH="$PATH" JOBS="$SYNC_JOBS" "$HERE/build.sh" bootstrap; }
sync_() { scoped sync env TOP="$TOP" DIST="$DIST" LORDOS="$LORDOS" BASE="$BASE" PATH="$PATH" JOBS="$SYNC_JOBS" "$HERE/build.sh" sync; }
patch_() { bsh "$JOBS" patch; }

# lunch inside the build scope; the commands that follow run with the product's environment.
lunch_and() {
    scoped "$1" bash -c "
        set -eo pipefail
        cd '$TOP'
        source build/envsetup.sh >/dev/null
        # Android 14+ lunch takes <product>-<release>-<variant>; LineageOS names its release config here.
        source vendor/lineage/vars/aosp_target_release
        lunch $PRODUCT-\$aosp_target_release-$VARIANT >/dev/null
        # LineageOS turns on its board config (kernel variables its soong modules need) only for products named
        # lineage_*; ours is not, so say it is a Lineage build of this device.
        export LINEAGE_BUILD=lordos_android_x86_64
        # the image's own build number and day (lordos_android_x86_64.mk); empty outside build_ (a make of one module)
        export LORDOS_IMAGE_BUILD='$IMAGE_BUILD' LORDOS_IMAGE_DATE='$IMAGE_DATE'
        # the machine stays usable (see JOBS): soong's Go threads and the high-memory pool (r8 and the other
        # JVM jobs that run many threads each); no _JAVA_OPTIONS (every java would print it, some steps parse that)
        export GOMAXPROCS=$JOBS NINJA_HIGHMEM_NUM_JOBS=$HIGHMEM_JOBS
        echo \"OUT=\$OUT\" > '$STATE/out.env'
        $2
    "
}

build_() {
    [ "$VARIANT" = userdebug ] || die "build-host.sh builds TEST images only (VARIANT=userdebug); release builds use build.sh + sign.sh"
    [ -z "${LORDOS_ANDROID_KEYS:-}" ] || die "LORDOS_ANDROID_KEYS is set; this host never uses signing keys"
    IMAGE_BUILD=${IMAGE_BUILD:-$(next_image_build)}
    IMAGE_DATE=$(date +%Y%m%d)
    image_build_ok "$IMAGE_BUILD" || die "image build number '$IMAGE_BUILD' is not valid"
    # a number names one image: a second build of the same sources is 25b, never a second 25
    ! compgen -G "$DIST/*-b$IMAGE_BUILD-TEST" > /dev/null || die "build $IMAGE_BUILD is already in $DIST; set IMAGE_BUILD=${IMAGE_BUILD%[a-z]}b (or the next letter)"
    echo "image build $IMAGE_BUILD ($IMAGE_DATE)"
    "$HERE/bootanimation/make-bootanimation.sh" "$LORDOS"
    bsh "$JOBS" copy-device       # after the art: the overlay's wallpaper is generated into device/
    bsh "$JOBS" mesa-tools        # join prebuilts/mesa-tools' libLLVM before the read-only build (build.sh)
    # 1. everything, plus the host tools that unpack APEX payloads
    lunch_and build "m -j$JOBS systemimage vendorimage simg2img deapexer debugfs_static fsck.erofs"
    # the number reached the image (product/etc/build.prop, what lord-droid reads); else collect would name nothing
    grep -qxF "ro.lordos.image.build=$IMAGE_BUILD" "$(sed -n 's/^OUT=//p' "$STATE/out.env")/system/product/etc/build.prop" \
        || die "ro.lordos.image.build=$IMAGE_BUILD is not in the built product/etc/build.prop"
    # 2. flattened APEXes (docs/ANDROID-IMAGE.md §3.5): payloads unpacked next to each .apex in the staging tree
    #    and added to each image's file list, then the two images packed again with the build's own build_image
    #    call and the image_info files step 1 wrote. Not with m: Kati regenerates on every m in LineageOS 24.0 and
    #    rewrites file_list.txt, which would drop the payloads again (the image then had no flattened APEX).
    lunch_and flatten "python3 -I '$HERE/flatten-apex.py' \"\$OUT\" \"\$ANDROID_HOST_OUT\" &&
        for img in system vendor; do
            d=\"\$OUT/obj/PACKAGING/\${img}_intermediates\"
            [ -f \"\$d/\${img}_image_info.txt\" ] && [ -f \"\$d/file_list.txt\" ] || { echo \"no \$img image info in \$d\" >&2; exit 1; }
            dst=\"\$d/\$img.img\"; [ \$img = vendor ] && dst=\"\$OUT/vendor.img\"
            rm -f \"\$dst\"
            PATH=\"\$ANDROID_HOST_OUT/bin:\$PWD/system/extras/ext4_utils:\$PATH\" \"\$ANDROID_HOST_OUT/bin/build_image\" \\
                --input-directory-filter-file \"\$d/file_list.txt\" \"\$OUT/\$img\" \"\$d/\${img}_image_info.txt\" \"\$dst\" \"\$OUT/system\" || exit 1
        done &&
        cp \"\$OUT/obj/PACKAGING/system_intermediates/system.img\" \"\$OUT/system.img\""
    collect
}

# The unsigned release build (user variant). The keys are never here: build.sh refuses to run if it can read them.
release_() {
    local out r rec
    [ -z "${LORDOS_ANDROID_KEYS:-}" ] || die "LORDOS_ANDROID_KEYS is set; this host's build user never uses signing keys"
    recipe_require "$HERE" || die "a release is built from a committed recipe"
    # built from an export of the commit: a file git does not know cannot reach the image even if the check missed it
    rec=$BUILD_ROOT/recipe/$(git -C "$HERE" rev-parse --short=12 HEAD)-$(date +%Y%m%d-%H%M%S)
    recipe_export "$HERE" "$rec" || die "cannot export the recipe to $rec"
    IMAGE_BUILD=${IMAGE_BUILD:-$(next_image_build)}
    ! compgen -G "$DIST/*-b$IMAGE_BUILD" > /dev/null && ! compgen -G "$DIST/*-b$IMAGE_BUILD-TEST" > /dev/null \
        || die "build $IMAGE_BUILD is already in $DIST; set IMAGE_BUILD=${IMAGE_BUILD%[a-z]}b (or the next letter)"
    echo "image build $IMAGE_BUILD (user, unsigned)"
    # (step runs this without errexit: every failure is handled here)
    env TOP="$TOP" DIST="$DIST" LORDOS="$LORDOS" BASE="$BASE" PATH="$PATH" JOBS="$JOBS" "$rec/build.sh" patch || die "the source tree is not the pin plus our patches"
    scoped release env TOP="$TOP" DIST="$DIST" LORDOS="$LORDOS" BASE="$BASE" PATH="$PATH" JOBS="$JOBS" OUT_DIR="$OUT_USER" \
        IMAGE_BUILD="$IMAGE_BUILD" GOMAXPROCS="$JOBS" NINJA_HIGHMEM_NUM_JOBS="$HIGHMEM_JOBS" "$rec/build.sh" build \
        || die "the user build failed"
    out=$(compgen -G "$DIST/$BASE-[0-9]*-b$IMAGE_BUILD") && [ -d "$out" ] || die "no $DIST/$BASE-<day>-b$IMAGE_BUILD"
    echo "$IMAGE_BUILD" > "$BUILD_ROOT/image-build-last"
    r=$out/BUILD-RECORD.txt
    {
        echo "# lordos-android build record — user build, UNSIGNED — not for release until sign.sh signs it"
        echo "date: $(date -Is)"
        echo "product: $PRODUCT-user  base: $BASE  image build: $IMAGE_BUILD"
        record_recipe "$rec"
        record_host
        echo "source tree: $TOP ($(sed -n '1s/^# source tree: //p' "$out/SOURCES.txt"))"
        echo "out: $TOP/$OUT_USER"
        echo "outputs:"
        (cd "$out" && for f in *.zip; do echo "  $f  $(stat -c %s "$f") bytes  sha256 $(sha256sum "$f" | cut -d' ' -f1)"; done)
    } > "$r"
    cat "$r"
}

# Any make targets in the build scope, for a quick check of one module: build-host.sh make apexd
make_() { lunch_and make "m -j$JOBS $*"; }

# Raw ext4 images (lord-droid loop-mounts them), the TEST label and the build record next to them.
collect() {
    local OUT out f ib id
    OUT=$(sed -n 's/^OUT=//p' "$STATE/out.env")
    # named after the build number and day the image itself carries (product/etc/build.prop, what lord-droid reads)
    ib=$(sed -n 's/^ro\.lordos\.image\.build=//p' "$OUT/system/product/etc/build.prop" 2>/dev/null | head -1)
    id=$(sed -n 's/^ro\.lordos\.image\.date=//p' "$OUT/system/product/etc/build.prop" 2>/dev/null | head -1)
    image_build_ok "$ib" || ib=
    [[ $id =~ ^[0-9]{8}$ ]] || id=$(date +%Y%m%d)
    out=$DIST/$BASE-$VARIANT-$id${ib:+-b$ib}-TEST
    mkdir -p "$out"
    for f in system vendor; do
        if file -b "$OUT/$f.img" | grep -qi "android sparse"; then
            "$TOP/out/host/linux-x86/bin/simg2img" "$OUT/$f.img" "$out/lordos-android-TEST-$f.img"
        else
            cp --sparse=always "$OUT/$f.img" "$out/lordos-android-TEST-$f.img"
        fi
        # ext4 superblock magic 0xEF53 at byte 1080, with extents (Android's ext4 has no journal, so file(1)
        # names it "ext2 ... (extents)"; lord-droid mounts it as ext4)
        [ "$(od -A n -t x2 -j 1080 -N 2 "$out/lordos-android-TEST-$f.img" | tr -d ' ')" = ef53 ] \
            && file -b "$out/lordos-android-TEST-$f.img" | grep -q extents || die "$f.img is not ext4 (lord-droid needs ext4)"
    done
    check_flattened "$OUT" "$out"
    # boot-check's probes go into the test /data at test time, never into an image (build.sh checks the release
    # target-files the same way)
    python3 -I "$HERE/tests/check-no-test-apps.py" "$OUT/system" "$OUT/vendor" "$OUT/product" "$OUT/system_ext" \
        || die "a test probe is in the TEST image"
    echo "$LABEL: $PRODUCT-$VARIANT, test-keys, built on a shared host by build-host.sh" > "$out/README-TEST.txt"
    record "$out" "$OUT"
    ln -sfn "$out" "$DIST/latest-$BASE-TEST"
    [ -z "$ib" ] || echo "$ib" > "$BUILD_ROOT/image-build-last"
    echo "images in $out${ib:+ (image build $ib)}"
}

# Every APEX that flatten-apex.py unpacked must be inside the image (the build packs only the files named in
# its file list; a stale list would leave them out and apexd would find no payload at boot).
check_flattened() {
    local OUT=$1 out=$2 dfs=$TOP/out/host/linux-x86/bin/debugfs_static d rel img inimg n=0
    for d in "$OUT"/system/apex/*/ "$OUT"/system/system_ext/apex/*/ "$OUT"/system/product/apex/*/ "$OUT"/vendor/apex/*/; do
        [ -f "$d/lordos-apex-file" ] || continue
        rel=${d#"$OUT"/}; rel=${rel%/}
        case $rel in
            system/*) img=system; inimg=/$rel ;;          # system-as-root: the image holds /system
            vendor/*) img=vendor; inimg=/${rel#vendor/} ;;
            *) continue ;;
        esac
        "$dfs" -R "stat $inimg/apex_manifest.pb" "$out/lordos-android-TEST-$img.img" 2>/dev/null | grep -q '^Inode:' \
            || die "$img.img has no $inimg/apex_manifest.pb (flattened APEX left out of the image file list)"
        n=$((n + 1))
    done
    [ "$n" -gt 0 ] || die "no flattened APEX in $OUT (did flatten-apex.py run?)"
    echo "flattened APEXes in the images: $n"
}

# The lines both records share: what was built from what, where and under which limits.
# record_recipe [exported recipe]: a release names the commit it was exported from and hashes the files that were built;
# without an argument (TEST builds) the live checkout, saying so when it is not what is committed.
record_recipe() {
    local d=${1:-$HERE} c
    if [ $# -gt 0 ]; then c="$(cat "$d/.recipe-commit") (exported to $d)"
    else c="$(git -C "$HERE" rev-parse HEAD) ($(git -C "$HERE" rev-parse --abbrev-ref HEAD))$([ -z "$(recipe_dirty "$HERE")" ] || echo ' +uncommitted changes')"; fi
    echo "recipe: LordOS-bridge $c"
    echo "pinned manifest: $(sha256sum "$d/manifests/$BASE.pinned.xml" 2>/dev/null | cut -d' ' -f1)"
    echo "waydroid.lock: $(sha256sum "$d/manifests/waydroid.lock" | cut -d' ' -f1)"
    echo "patches/$BASE: $( (cd "$d/patches/$BASE" 2>/dev/null && find . -name '*.patch' | sort | xargs -r sha256sum) | sha256sum | cut -d' ' -f1)"
}
record_host() {
    echo "host: $(uname -srm); $(. /etc/os-release; echo "$PRETTY_NAME"); $(nproc) threads; $(awk '/MemTotal/{print int($2/1048576)}' /proc/meminfo) GB RAM"
    echo "limits budget: up to 80 % of the machine for the build, 20 % for the OS (maintainer, 2026-12-07; before: 12 CPUs, 1200 %, -j12, 56G/64G)"
    echo "limits: CPUs $CPUSET, CPUQuota=$CPU_QUOTA MemoryHigh=$MEM_HIGH MemoryMax=$MEM_MAX IOWeight=$IO_WEIGHT -j$JOBS nice 19 ionice idle; guard $GUARD_METRIC (psi>$PSI_MAX% / load>$MAX_LOAD) or avail<${MIN_AVAIL_GB}G"
    echo "tools: repo $REPO_VERSION ($REPO_SHA256); $(git --version); $(python3 --version)"
    echo "packages: $(dpkg-query -W -f='${Package}=${Version} ' $DEPS_PKGS 2>/dev/null)"
}

record() {
    local out=$1 OUT=$2 r=$1/BUILD-RECORD.txt s
    {
        echo "# lordos-android build record — $LABEL"
        echo "date: $(date -Is)"
        echo "product: $PRODUCT-$VARIANT  base: $BASE  keys: AOSP/LineageOS test-keys"
        echo "image build: $(sed -n 's/^ro\.lordos\.image\.build=//p' "$OUT/system/product/etc/build.prop" 2>/dev/null | head -1)  day: $(sed -n 's/^ro\.lordos\.image\.date=//p' "$OUT/system/product/etc/build.prop" 2>/dev/null | head -1)"
        record_recipe
        echo "build fingerprint: $(grep -h '^ro.system.build.fingerprint=' "$OUT/system/build.prop" 2>/dev/null | cut -d= -f2)"
        echo "security patch: $(grep -h '^ro.build.version.security_patch=' "$OUT/system/build.prop" 2>/dev/null | cut -d= -f2)"
        record_host
        echo "durations (min):"
        # last run of each step (a build whose collect failed has no .done but did build the images)
        for s in "$STATE"/*.last; do
            [ -f "$s" ] || continue
            . <(sed 's/ /\n/g' "$s" | grep -E '^(start|end|rc)=')
            echo "  $(basename "$s" .last): $(( (end - start) / 60 )) (rc=$rc)"
        done
        echo "source tree: $(du -sh --exclude=out "$TOP" 2>/dev/null | cut -f1); out/: $(du -sh "$TOP/out" 2>/dev/null | cut -f1)"
        echo "outputs:"
        (cd "$out" && for f in *.img; do echo "  $f  $(stat -c %s "$f") bytes  $(du -h "$f" | cut -f1) on disk"; done)
    } > "$r"
    (cd "$out" && sha256sum *.img > SHA256SUMS)
    cat "$r" "$out/SHA256SUMS"
}

# F-Droid's own APK, accepted only with a valid signature by F-Droid's release key (primary fingerprint).
FDROID_KEY_FPR=37D2C98789D8311948394E3E41E7044E1DBA2E89
fdroid_apk() {
    local d=$BUILD_ROOT/fdroid gh=$BUILD_ROOT/gnupg
    mkdir -p "$d" && install -d -m 0700 "$gh"
    curl -fsSL https://f-droid.org/F-Droid.apk -o "$d/F-Droid.apk.new"
    curl -fsSL https://f-droid.org/F-Droid.apk.asc -o "$d/F-Droid.apk.asc"
    curl -fsSL "https://keys.openpgp.org/vks/v1/by-fingerprint/$FDROID_KEY_FPR" | GNUPGHOME=$gh gpg -q --import 2>/dev/null
    GNUPGHOME=$gh gpg --status-fd 1 --verify "$d/F-Droid.apk.asc" "$d/F-Droid.apk.new" 2>/dev/null \
        | grep -qE "VALIDSIG .* $FDROID_KEY_FPR\$" || die "F-Droid.apk: no valid signature by $FDROID_KEY_FPR"
    mv "$d/F-Droid.apk.new" "$d/F-Droid.apk"
}

# Hot swap for TEST iterations: copy the latest TEST images to $DIST/hotswap-$BASE-TEST (once, or again with
# SWAP_FRESH=1) and replace files in that copy with the ones the last `make <module>` left in $OUT, keeping each
# file's mode, owner and extended attributes (SELinux label, file capabilities). debugfs edits the ext4 image as a
# file: no root, no loop device. Then: IMAGES=$DIST/hotswap-$BASE-TEST build-host.sh test-boot. TEST images only;
# the full build stays the confirmation.
#   build-host.sh swap system/bin/netd vendor/lib64/foo.so ...     (paths as under $OUT; PATH=FILE for another source;
#   a new file takes its attributes from another file of its directory)
# A missing directory (a new app's folder, e.g. /priv-app/LordOSShare) is made with the mode, owner and labels of
# another directory beside it; one level only.
swap_dir_() {
    local img=$1 d=$2 tmp=$3 sib st mode uid gid ea cmds=$3/dcmds
    SWAP_NEWDIR_FROM=
    "$dfs" -R "stat $d" "$img" 2>/dev/null | grep -q '^Inode:' && return 0
    sib=$("$dfs" -R "ls -p $(dirname "$d")" "$img" 2>/dev/null | awk -F/ '$3 ~ /^0?40/ && $6 != "." && $6 != ".." {print $6; exit}')
    [ -n "$sib" ] || die "swap: $d is new and $(dirname "$d") has no folder to take its attributes from"
    st=$("$dfs" -R "stat $(dirname "$d")/$sib" "$img" 2>/dev/null)
    mode=$(echo "$st" | sed -n 's/.*Mode: *\([0-7]*\).*/\1/p' | head -1)
    uid=$(echo "$st" | sed -n 's/^User: *\([0-9]*\) *Group: *\([0-9]*\).*/\1/p')
    gid=$(echo "$st" | sed -n 's/^User: *\([0-9]*\) *Group: *\([0-9]*\).*/\2/p')
    { echo "mkdir $d"; echo "sif $d mode 040$mode"; echo "sif $d uid $uid"; echo "sif $d gid $gid"; } > "$cmds"
    for ea in $(echo "$st" | sed -n 's/^  \([a-z.]*\) (.*/\1/p'); do
        "$dfs" -R "ea_get -f $tmp/d-$ea $(dirname "$d")/$sib $ea" "$img" >/dev/null 2>&1 || die "swap: cannot read $ea of $(dirname "$d")/$sib"
        echo "ea_set -f $tmp/d-$ea $d $ea" >> "$cmds"
    done
    "$dfs" -w -f "$cmds" "$img" >/dev/null 2>"$tmp/err" || die "swap: debugfs mkdir $d: $(cat "$tmp/err")"
    "$dfs" -R "stat $d" "$img" 2>/dev/null | grep -q '^Inode:' || die "swap: $d was not made"
    SWAP_NEWDIR_FROM=$(dirname "$d")/$sib
    echo "swap: made $d (mode $mode, $uid:$gid, attributes from $SWAP_NEWDIR_FROM)"
}

swap_() {
    local OUT dfs=$TOP/out/host/linux-x86/bin/debugfs_static src=$DIST/latest-$BASE-TEST hs=${SWAP_DIR:-$DIST/hotswap-$BASE-TEST}
    local p f img inimg st mode uid gid ea cmds tmp srcattr
    [ $# -gt 0 ] || die "swap: name the files, as paths under the product out dir (system/bin/netd ...)"
    OUT=$(sed -n 's/^OUT=//p' "$STATE/out.env")
    [ -x "$dfs" ] || die "no $dfs (build debugfs_static first)"
    if [ ! -f "$hs/lordos-android-TEST-system.img" ] || [ "${SWAP_FRESH:-0}" = 1 ]; then
        mkdir -p "$hs"
        for f in system vendor; do cp --sparse=always --reflink=auto "$src/lordos-android-TEST-$f.img" "$hs/"; done
        cp "$src/SHA256SUMS" "$hs/" 2>/dev/null || true
        echo "TEST — not for release (hot-swapped copy of $(readlink -f "$src"))" > "$hs/TEST-NOT-FOR-RELEASE.txt"
    fi
    tmp=$(mktemp -d)
    for p in "$@"; do
        f=$OUT/$p; srcattr=
        case $p in *=*) f=${p#*=}; p=${p%%=*} ;; esac     # PATH=FILE: put a given file at PATH (still under system/ or vendor/)
        [ -f "$f" ] || die "swap: $f is not a file"
        case $p in
            system/*) img=system; inimg=/$p ;;
            vendor/*) img=vendor; inimg=/${p#vendor/} ;;
            *) die "swap: $p is neither under system/ nor vendor/" ;;
        esac
        img=$hs/lordos-android-TEST-$img.img
        swap_dir_ "$img" "$(dirname "$inimg")" "$tmp"
        st=$("$dfs" -R "stat $inimg" "$img" 2>/dev/null) || true
        local rmcmd="rm $inimg"
        if ! echo "$st" | grep -q '^Inode:'; then
            # a new file: it takes mode, owner and labels from another file of its directory (same kind of file)
            local sib sd=$(dirname "$inimg")
            sib=$("$dfs" -R "ls -p $sd" "$img" 2>/dev/null | awk -F/ '$3 ~ /^100/ {print $6; exit}')
            if [ -z "$sib" ] && [ -n "${SWAP_NEWDIR_FROM:-}" ]; then   # a folder swap_dir_ just made: its model's files
                sd=$SWAP_NEWDIR_FROM
                sib=$("$dfs" -R "ls -p $sd" "$img" 2>/dev/null | awk -F/ '$3 ~ /^100/ {print $6; exit}')
            fi
            [ -n "$sib" ] || die "swap: $inimg is new and $(dirname "$inimg") has no file to take its attributes from"
            st=$("$dfs" -R "stat $sd/$sib" "$img" 2>/dev/null)
            rmcmd=""
            echo "swap: $inimg is new; attributes from $sd/$sib"
            local srcattr="$sd/$sib"
        fi
        mode=$(echo "$st" | sed -n 's/.*Mode: *\([0-7]*\).*/\1/p' | head -1)
        uid=$(echo "$st" | sed -n 's/^User: *\([0-9]*\) *Group: *\([0-9]*\).*/\1/p')
        gid=$(echo "$st" | sed -n 's/^User: *\([0-9]*\) *Group: *\([0-9]*\).*/\2/p')
        cmds=$tmp/cmds; : > "$cmds"
        [ -n "$rmcmd" ] && echo "$rmcmd" >> "$cmds"
        echo "write $f $inimg" >> "$cmds"
        echo "sif $inimg mode 0100$mode" >> "$cmds"
        echo "sif $inimg uid $uid" >> "$cmds"
        echo "sif $inimg gid $gid" >> "$cmds"
        for ea in $(echo "$st" | sed -n 's/^  \([a-z.]*\) (.*/\1/p'); do
            "$dfs" -R "ea_get -f $tmp/$ea ${srcattr:-$inimg} $ea" "$img" >/dev/null 2>&1 || die "swap: cannot read $ea of ${srcattr:-$inimg}"
            echo "ea_set -f $tmp/$ea $inimg $ea" >> "$cmds"
        done
        "$dfs" -w -f "$cmds" "$img" >/dev/null 2>"$tmp/err" || die "swap: debugfs failed on $inimg: $(cat "$tmp/err")"
        st=$("$dfs" -R "stat $inimg" "$img" 2>/dev/null)
        echo "$st" | grep -q "Size: *$(stat -c %s "$f")\$" || die "swap: $inimg has the wrong size after the write (image full?)"
        echo "swapped $inimg in $(basename "$img") (mode $mode, $uid:$gid, $(echo "$st" | grep -c '^  [a-z]') xattrs)"
    done
    ( cd "$hs" && sha256sum lordos-android-TEST-system.img lordos-android-TEST-vendor.img > SHA256SUMS )
    echo "images: $hs (IMAGES=$hs build-host.sh test-boot)"
}

# The test VM keeps Waydroid's images and /data for the other agents: boot-check.sh moves them aside under the
# VM's lock and puts them back. lord-droid from this branch (it has --native-route) is installed beside the
# others as /usr/local/sbin/lord-droid-image; the shared /usr/local/sbin/lord-droid is not touched.
test_boot() {
    local img=${IMAGES:-$DIST/latest-$BASE-TEST}
    if [ "${TEST_SSH_OPTS[*]}" != "" ]; then
        vm_running || die "the local test VM is not running (build-host.sh vm-start)"
        vm_port_ours || die "port $VM_SSH_PORT is not the local test VM's (another process listens on it)"
    fi
    [ -f "$img/lordos-android-TEST-system.img" ] || die "no TEST images in $img"
    fdroid_apk
    local need
    need=$(( ( $(stat -c %s "$img/lordos-android-TEST-system.img") + $(stat -c %s "$img/lordos-android-TEST-vendor.img") ) * 2 / 1073741824 + 2 ))
    tssh "$TEST_VM" "mkdir -p ~/lordos-android-test ~/lbr-image && a=\$(df -BG --output=avail / | tail -1 | tr -dc 0-9) && [ \$a -ge $need ] || { echo \"test VM: \${a} GB free, need $need GB (images in ~ and in the images dir)\" >&2; exit 1; }"
    trsync -a --delete --exclude build --exclude .git "$REPO_TOP/" "$TEST_VM:lbr-image/"
    tssh "$TEST_VM" 'cd ~/lbr-image && make build/lord-droid >/dev/null && sudo install -m 0755 build/lord-droid /usr/local/sbin/lord-droid-image && sudo install -D -m 0644 image/lordos-android/tests/lordos-ui.py /usr/local/lib/lordos-android-test/lordos-ui.py'
    trsync -a --sparse "$img/lordos-android-TEST-system.img" "$img/lordos-android-TEST-vendor.img" "$img/SHA256SUMS" \
        "$BUILD_ROOT/fdroid/F-Droid.apk" "$HERE/tests/boot-check.sh" "$TEST_VM:lordos-android-test/"
    # Nivel (F-Droid, org.woheller69.level 3.5, fetched and checked against the signed index with
    # lordos-bridge-store download): a SurfaceView app; it crashed the composer before hwcomposer 0011
    # NewPipe 0.29.3 (same source and check) crashed it the same way (LordOS QA 2026-12-13)
    # VLC 3.7.2 (same source and check): the app QA's long-drag resize ended short with (boot-check drag case)
    for a in org.woheller69.level-35 org.schabi.newpipe-1017 org.videolan.vlc-13070208; do
        [ -f "$BUILD_ROOT/fdroid/$a.apk" ] && trsync -a "$BUILD_ROOT/fdroid/$a.apk" "$TEST_VM:lordos-android-test/"
    done
    # Two runs by default: the goal (netd routes by itself, --native-route, first boot) and, so a routing failure
    # does not hide the other results, the same image with the supervisor's route (second boot). TEST_ARGS
    # replaces both with one run.
    local runs=${TEST_ARGS:-"|--warm --route-fixup"} r rc=0
    local IFS_=$IFS; IFS='|'
    for r in $runs; do
        IFS=$IFS_
        echo "== boot-check $r"
        tssh "$TEST_VM" "cd ~/lordos-android-test && sha256sum -c --quiet SHA256SUMS && flock /tmp/lbr-droid.lock sudo sh boot-check.sh $TEST_UID $r" \
            | tee "$img/boot-check-$(date +%Y%m%d-%H%M%S).txt" || rc=1
        IFS='|'
    done
    IFS=$IFS_
    trsync -a "$TEST_VM:lordos-android-test/results-*" "$img/" || true
    return $rc
}

status() {
    echo "base $BASE  tree $TOP  dist $DIST"
    for s in "$STATE"/*.last; do [ -f "$s" ] && echo "  $(basename "$s" .last): $(cat "$s")"; done
    df -h --output=used,avail "$BUILD_ROOT" | tail -1 | sed 's/^/  disk used\/free: /'
    du -sh "$BUILD_ROOT" 2>/dev/null | sed 's/^/  build root: /'
    systemctl --user list-units --no-legend "$UNIT_PREFIX-*" 2>/dev/null | sed 's/^/  running: /'
    echo "  load: $(cut -d' ' -f1-3 /proc/loadavg); available RAM: $(awk '/MemAvailable/{print int($2/1048576)}' /proc/meminfo) GB"
}

# Stop a running heavy step: thaw first (systemd refuses to stop a frozen unit), then stop the scope.
stop_() {
    local u
    for u in $(systemctl --user list-units --no-legend --plain "$UNIT_PREFIX-*" | awk '{print $1}'); do
        systemctl --user thaw "$u" 2>/dev/null || true
        systemctl --user stop "$u" && echo "stopped $u"
    done
}

clean() {
    rm -rf "$TOP/out" "$STATE"/build.* "$STATE/out.env"
    if [ "${CLEAN_ALL:-0}" = 1 ]; then rm -rf "$TOP" "$DIST" "$STATE"; fi
    status
}

# ---- local test VM: a copy of the reference VM, headless on this machine ----
# The copy keeps the reference VM's system, its person (uid 1000, autologin desktop), lord-droid and the
# binder module setup; it runs with no display and user-mode networking (no bridge, nothing changes in the
# host's network), ssh forwarded on 127.0.0.1 only. Its files stay in $VM_DIR (sparse raw disk).
vm_import() {
    local snap=lordos_local_copy
    mkdir -p "$VM_DIR"
    [ ! -e "$VM_DIR/disk.raw" ] || die "$VM_DIR/disk.raw exists (move it away to import again)"
    ssh "$VM_SRC" "qm snapshot $VM_SRC_ID $snap --description 'temporary: disk copy for a local test VM (build-host.sh vm-import), removed after the copy' && lvchange -ay -K pve/snap_vm-$VM_SRC_ID-disk-0_$snap pve/snap_vm-$VM_SRC_ID-disk-1_$snap"
    ssh "$VM_SRC" "dd if=/dev/pve/snap_vm-$VM_SRC_ID-disk-0_$snap bs=1M status=none" > "$VM_DIR/efivars.raw"
    ssh "$VM_SRC" "dd if=/dev/pve/snap_vm-$VM_SRC_ID-disk-1_$snap bs=4M status=none" \
        | dd of="$VM_DIR/disk.raw" bs=4M conv=sparse iflag=fullblock status=none
    ssh "$VM_SRC" "qm delsnapshot $VM_SRC_ID $snap"
    vm_pin_keys
    echo "imported VM $VM_SRC_ID from $VM_SRC into $VM_DIR"
}

# Narrow (or widen back) a build that is already running, live: its scope's CPUs, quota and memory
retune_build() {
    local s
    for s in $(systemctl --user list-units --type=scope --state=active --no-legend "$UNIT_PREFIX-*" | awk '{print $1}'); do
        systemctl --user set-property --runtime "$s" AllowedCPUs="$1" CPUQuota="$2" MemoryHigh="$3" MemoryMax="$4" \
            && echo "build scope $s: CPUs $1, CPUQuota $2, MemoryHigh $3, MemoryMax $4"
    done
}

vm_start() {
    [ -f "$VM_DIR/disk.raw" ] && [ -f "$VM_DIR/efivars.raw" ] || die "no VM in $VM_DIR (build-host.sh vm-import)"
    if vm_running; then vm_status; return 0; fi
    [ -c /dev/kvm ] && [ -w /dev/kvm ] || die "/dev/kvm is not usable by $(id -un)"
    retune_build "$CPUSET_VM" "$CPU_QUOTA_VM" "$MEM_HIGH_VM" "$MEM_MAX_VM"
    systemctl --user reset-failed "$VM_UNIT.service" 2>/dev/null || true
    systemd-run --user -q --unit="$VM_UNIT" -p CPUQuota=$((VM_CPUS * 100))% -p MemoryMax=$(( ${VM_MEM%G} + 2 ))G \
        -p IOWeight=20 -p Nice=5 \
        taskset -c "$VM_CPUSET" qemu-system-x86_64 -name lordos-android-testvm -enable-kvm -machine q35 -cpu host \
        -smp "$VM_CPUS" -m "$VM_MEM" \
        -drive if=pflash,format=raw,readonly=on,file=/usr/share/OVMF/OVMF_CODE_4M.fd \
        -drive if=pflash,format=raw,file="$VM_DIR/efivars.raw" \
        -device virtio-scsi-pci,id=scsi0 \
        -drive file="$VM_DIR/disk.raw",if=none,id=d0,format=raw,cache=writeback,discard=unmap \
        -device scsi-hd,drive=d0,bus=scsi0.0 \
        -netdev user,id=n0,hostfwd=tcp:127.0.0.1:"$VM_SSH_PORT"-:22 -device virtio-net-pci,netdev=n0 \
        -vga std -display none -audio none -serial file:"$VM_DIR/serial.log" \
        -qmp unix:"$VM_DIR/qmp.sock",server=on,wait=off
    local i
    [ -s "$VM_DIR/known_hosts" ] || vm_pin_keys
    for i in $(seq 1 60); do
        vm_port_ours && ssh "${VM_SSH[@]}" prueba@127.0.0.1 true 2>/dev/null && break
        sleep 3
    done
    vm_port_ours || die "port $VM_SSH_PORT is not the local test VM's (another process listens on it)"
    # once per guest boot, as on the reference VM (docs/proto/droid-howto.md): binder devices, loop for the images
    ssh "${VM_SSH[@]}" prueba@127.0.0.1 'sudo -n modprobe loop && sudo -n modprobe binder_linux devices=binder,hwbinder,vndbinder' \
        || echo "guest: could not load loop/binder_linux" >&2
    vm_status
}

vm_stop() {
    if vm_running; then
        local i
        python3 -I - "$VM_DIR/qmp.sock" <<'PY' || true
import json, socket, sys
s = socket.socket(socket.AF_UNIX)
s.settimeout(5)
s.connect(sys.argv[1])
s.recv(4096)
for cmd in ("qmp_capabilities", "system_powerdown"):
    s.sendall(json.dumps({"execute": cmd}).encode())
    s.recv(4096)
PY
        for i in $(seq 1 60); do vm_running || break; sleep 2; done
        if vm_running; then systemctl --user stop "$VM_UNIT.service"; fi
        echo "local test VM stopped"
    else echo "local test VM not running"; fi
    systemctl --user reset-failed "$VM_UNIT.service" 2>/dev/null || true
    # a build that was narrowed for the VM gets its own limits back
    retune_build "$BASE_CPUSET" "$BASE_CPU_QUOTA" "$BASE_MEM_HIGH" "$BASE_MEM_MAX"
}

vm_status() {
    if vm_running; then
        echo "local test VM: running ($VM_CPUS vCPU on CPUs $VM_CPUSET, $VM_MEM, ssh -p $VM_SSH_PORT prueba@127.0.0.1)"
        if vm_port_ours; then
            ssh "${VM_SSH[@]}" prueba@127.0.0.1 'echo "  guest: $(uname -r), $(uptime -p)"' 2>/dev/null || echo "  (ssh not answering yet)"
        else echo "  port $VM_SSH_PORT is not held by the VM's qemu"; fi
    else echo "local test VM: stopped"; fi
}

case ${1:-} in
    deps) deps ;;
    repo-tool) step repo-tool repo_tool ;;
    bootstrap) deps >/dev/null && step bootstrap bootstrap ;;
    sync) deps >/dev/null && step sync sync_ ;;
    patch) step patch patch_ ;;
    build) deps >/dev/null && step build build_ ;;
    release) deps >/dev/null && step release release_ ;;
    collect) step collect collect ;;
    make) shift; deps >/dev/null && step make make_ "$@" ;;
    swap) shift; swap_ "$@" ;;
    test-boot) step test-boot test_boot ;;
    vm-import) step vm-import vm_import ;;
    vm-start) vm_start ;;
    vm-stop) vm_stop ;;
    vm-status) vm_status ;;
    vm-pin-keys) mkdir -p "$VM_DIR" && vm_pin_keys ;;
    status) status ;;
    stop) stop_ ;;
    clean) clean ;;
    *) sed -n '2,30p' "$0" >&2; exit 2 ;;
esac
