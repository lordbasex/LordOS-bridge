#!/bin/sh
# droid_mountprop_vm.sh — on a test VM, as root: Android's mounts never reach the host's mount namespace.
#
#   sudo sh tests/droid_mountprop_vm.sh [lord-droid] <uid> [start options, e.g. --no-net]
#
# Starts Android for <uid>, waits for its launcher, then checks:
#   1. no mount of the container is shared with or a slave of a host peer group (mountinfo IDs);
#   2. the host has no mount under /var/lib/lordos/android/<uid> and, under /run/lordos-android/<uid>, only the
#      launcher's two nsfs binds for pasta (ns/user, ns/net);
#   3. active probe: inside Android (lord-droid shell) a tmpfs and a bind under /data, the way vold binds
#      /data/data on /data/user/0; neither appears on the host;
#   4. after `lord-droid stop` (which runs its own leftover check), nothing is mounted under either directory.
# Exit 0 when all hold. Never run it on a machine whose Android matters: it stops that person's Android.
set -u
LD=/usr/local/sbin/lord-droid
case "${1:-}" in /*) LD=$1; shift ;; esac
U=${1:?usage: droid_mountprop_vm.sh [lord-droid] <uid> [start options]}
shift
DATA=/var/lib/lordos/android/$U/data
RUN=/run/lordos-android/$U
T=$(mktemp -d) || exit 2
trap 'rm -rf "$T"' EXIT
fails=0
ok() { echo "ok   $*"; }
bad() { echo "FAIL $*"; fails=$((fails + 1)); }
[ "$(id -u)" = 0 ] || { echo "needs root"; exit 2; }

host_points() {     # mount points under DATA or RUN on the host (mountinfo field 5)
    awk -v d="$DATA" -v r="$RUN" '{ p = $5; if (p == d || index(p, d "/") == 1 || p == r || index(p, r "/") == 1) print p }' \
        /proc/self/mountinfo
}
peer_ids() {        # shared:N and master:N IDs of a mountinfo file
    awk '{ for (i = 7; i <= NF && $i != "-"; i++) if ($i ~ /^(shared|master):/) { split($i, a, ":"); print a[2] } }' "$1" |
        sort -u
}

"$LD" status "$U" >/dev/null 2>&1 && { echo "Android of $U is running: stop it first"; exit 2; }
before=$(host_points)
[ -z "$before" ] || { echo "leftover mounts before the test (reboot the VM or clean them):"; echo "$before"; exit 2; }

"$LD" start "$@" "$U" || { echo "start failed"; exit 1; }
up=0
for _ in $(seq 1 90); do
    if "$LD" status "$U" 2>/dev/null | grep -q '^launcher=up'; then up=1; break; fi
    sleep 2
done
[ $up = 1 ] && ok "Android's launcher is up" || bad "Android's launcher did not come up in 180 s"
sleep 10            # vold and init finish their /data binds
PID=$("$LD" status "$U" | sed -n 's/^container_pid=//p')
[ -n "$PID" ] || { bad "no container pid"; "$LD" stop "$U"; exit 1; }

# 1. peer groups
peer_ids /proc/self/mountinfo >"$T/host"
peer_ids /proc/"$PID"/mountinfo >"$T/cont"
common=$(comm -12 "$T/host" "$T/cont")
n=$(grep -c . /proc/"$PID"/mountinfo)
if [ -z "$common" ]; then ok "no container mount ($n) shares a peer group with the host"
else bad "peer groups shared with the host: $(echo $common)"; grep -E " (shared|master):($(echo $common | tr ' ' '|'))( |$)" /proc/"$PID"/mountinfo | head; fi
grep -q '/data/user/0 ' /proc/"$PID"/mountinfo && ok "Android bound /data/user/0 (the original leak's trigger ran)" ||
    echo "note Android has not bound /data/user/0 yet; the probe below covers it"

# 2. host mounts while running
now=$(host_points | grep -vxF "$RUN/ns/user" | grep -vxF "$RUN/ns/net")
[ -z "$now" ] && ok "host: only the nsfs binds under $RUN, nothing under $DATA" || { bad "host mounts while running:"; echo "$now"; }

# 3. active probe from inside Android
"$LD" shell "$U" 'mkdir -p /data/local/tmp/mpsrc /data/local/tmp/mpbind /data/local/tmp/mptmp &&
    mount -t tmpfs mpprobe /data/local/tmp/mptmp && mount -o bind /data/local/tmp/mpsrc /data/local/tmp/mpbind &&
    grep -cE "mptmp|mpbind" /proc/self/mountinfo' >"$T/probe" 2>&1
inside=$(tail -1 "$T/probe")
[ "$inside" = 2 ] && ok "probe: Android mounted a tmpfs and a bind under /data" || bad "probe could not mount inside: $(cat "$T/probe")"
if grep -qE 'mptmp|mpbind|mpprobe' /proc/self/mountinfo; then bad "probe mounts reached the host:"; grep -E 'mptmp|mpbind|mpprobe' /proc/self/mountinfo
else ok "probe mounts stayed in the container"; fi

# 4. stop
"$LD" stop "$U" && ok "lord-droid stop (with its leftover check) succeeded" || bad "lord-droid stop failed"
sleep 1
after=$(host_points)
[ -z "$after" ] && ok "host: nothing mounted under $DATA or $RUN after stop" || { bad "left after stop:"; echo "$after"; }
[ $fails = 0 ] && echo "droid-mountprop: ok" || echo "droid-mountprop: $fails failed"
[ $fails = 0 ]
