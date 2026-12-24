#!/bin/sh
# droid_net_vm.sh — on a test VM, as root: Android has a network, through a pasta that AppArmor confines, and that
# network reaches nothing of the host's.
#
#   sudo sh tests/droid_net_vm.sh [lord-droid] <uid> [start options]
#
# With Debian's profile for pasta enforced (package apparmor), or without AppArmor: the same checks must hold, and the
# first line says which. Starts Android for <uid> and checks:
#   1. eth0 is up in the container, pasta runs as Android's base uid in its own cgroup, and under AppArmor it is
#      confined by its profile in enforce mode and nothing was denied to it;
#   2. from Android: an address on the internet and a name answer, and a download works;
#   3. from Android: a listener on the host's 127.0.0.1 doesn't answer at 127.0.0.1, the gateway, the DNS address or
#      the host's own address; one on an abstract socket of the host's isn't there; LordOS's sockets and the other
#      person's folder aren't in its file tree; nothing of Android's listens on the host;
#   4. after `lord-droid stop`, pasta is gone and nothing is mounted under /run/lordos-android/<uid>.
# Exit 0 when all hold. Needs python3 (the listeners). Never run it on a machine whose Android matters: it stops it.
set -u
LD=/usr/lib/lordos/bin/lord-droid
case "${1:-}" in /*) LD=$1; shift ;; esac
U=${1:?usage: droid_net_vm.sh [lord-droid] <uid> [start options]}
shift
RUN=/run/lordos-android/$U
SCOPE=lordos-net-android.scope
BASE=$((0x40000000 + (U - 1000) * 0x100000))
T=$(mktemp -d) || exit 2
L=
trap '[ -n "$L" ] && kill $L 2>/dev/null; rm -rf "$T"' EXIT
fails=0
ok() { echo "ok   $*"; }
bad() { echo "FAIL $*"; fails=$((fails + 1)); }
[ "$(id -u)" = 0 ] || { echo "needs root"; exit 2; }
command -v python3 >/dev/null || { echo "skipped: needs python3"; exit 0; }
"$LD" status "$U" >/dev/null 2>&1 && { echo "Android of $U is running: stop it first"; exit 2; }

PROFILES=/sys/kernel/security/apparmor/profiles
AA=off
grep -q '^pasta (enforce)' $PROFILES 2>/dev/null && AA=enforce
grep -q '^pasta (complain)' $PROFILES 2>/dev/null && AA=complain
echo "AppArmor's profile for pasta: $AA"
denied() { dmesg | grep -c 'apparmor="DENIED".*profile="pasta"'; }
D0=$(denied)

"$LD" start "$@" "$U" || { echo "start failed"; exit 1; }
PID=
for _ in $(seq 1 40); do
    PID=$(sed -n 's/^pid=//p' "$RUN/state" 2>/dev/null)
    [ -n "$PID" ] && nsenter -t "$PID" -n ip -4 -br addr show eth0 2>/dev/null | grep -q / && break
    sleep 0.25
done
[ -n "$PID" ] || { bad "no container"; exit 1; }

# 1. the network's way in
A=$(nsenter -t "$PID" -n ip -4 -br addr show eth0 2>/dev/null | awk '{ print $3 }')
[ -n "$A" ] && ok "eth0 has an address" || bad "Android has no eth0 10 s after its start"
P=$(cat "/sys/fs/cgroup/system.slice/lordos-android-$U.service/$SCOPE/cgroup.procs" 2>/dev/null)
if [ "$(echo "$P" | grep -c .)" = 1 ]; then
    ok "one process in $SCOPE"
    [ "$(awk '/^Uid:/ { print $2, $3, $4, $5 }' "/proc/$P/status")" = "$BASE $BASE $BASE $BASE" ] &&
        ok "pasta runs as Android's base uid" || bad "pasta's uid: $(grep ^Uid: "/proc/$P/status")"
    lab=$(cat "/proc/$P/attr/current" 2>/dev/null)
    if [ $AA = off ]; then echo "note pasta's AppArmor label: not checked (no profile loaded)"
    elif [ "$lab" = "pasta ($AA)" ]; then ok "pasta is confined: $lab"
    else bad "pasta's AppArmor label: $lab"; fi
else bad "pasta isn't running in $SCOPE"; fi

i=0
while [ $i -lt 90 ] && ! "$LD" status "$U" 2>/dev/null | grep -q '^launcher=up'; do sleep 2; i=$((i + 1)); done
[ $i -lt 90 ] && ok "Android's launcher is up" || bad "Android's launcher did not come up in 180 s"
# LordOS pauses an Android nobody is using (android/cgroup.freeze), and a paused netd answers no connect(): thawed first
thaw() { echo 0 >"/sys/fs/cgroup/system.slice/lordos-android-$U.service/android/cgroup.freeze"; }
sh_in() { thaw; timeout 40 "$LD" shell "$U" "$1" 2>&1; }      # full paths: the caller's PATH may not have Android's

# 2. outwards
i=0
while [ $i -lt 10 ] && ! sh_in "/system/bin/ping -c1 -W3 1.1.1.1" | grep -q ' 0% packet loss'; do sleep 3; i=$((i + 1)); done
[ $i -lt 10 ] && ok "Android reaches the internet" || bad "ping 1.1.1.1 from Android"
sh_in "/system/bin/ping -c1 -W5 deb.debian.org" | grep -q ' 0% packet loss' && ok "Android resolves names" || bad "DNS from Android"
sh_in "/system/bin/curl -sS -m 20 -o /dev/null -w code=%{http_code} http://deb.debian.org/debian/" | grep -q 'code=200' &&
    ok "Android downloads over TCP" || bad "HTTP from Android"

# 3. nothing of the host's
cat >"$T/listen.py" <<'P'
import socket, sys
s = socket.socket(); s.bind(('127.0.0.1', 0)); s.listen(64)
a = socket.socket(socket.AF_UNIX); a.bind('\0lbr-net-probe'); a.listen(8)
print(s.getsockname()[1], flush=True)
while True:
    c, _ = s.accept(); c.sendall(b'LBR-HOST\n'); c.close()
P
python3 -I "$T/listen.py" >"$T/port" & L=$!
i=0; while [ ! -s "$T/port" ] && [ $i -lt 50 ]; do sleep 0.1; i=$((i + 1)); done
PORT=$(cat "$T/port")
GW=$(ip -4 route show default | awk '{ print $3; exit }')
HOST=${A%%/*}
[ -n "$PORT" ] && timeout 3 python3 -I -c "import socket;s=socket.create_connection(('127.0.0.1',$PORT),2);assert s.recv(9)==b'LBR-HOST\n'" &&
    ok "the probe listener answers on the host" || bad "the probe listener doesn't answer on the host"
# the probe can tell: the same nc gets the answer of a listener inside Android
"$LD" shell "$U" "echo LBR-HOST | /system/bin/nc -l -s 127.0.0.1 -p 5599" >/dev/null 2>&1 </dev/null & N=$!
sleep 3
thaw
timeout 20 "$LD" shell "$U" "/system/bin/sleep 2 | /system/bin/nc -w 3 127.0.0.1 5599" 2>&1 | grep -q LBR-HOST &&
    ok "nc in Android reads a listener of Android's own" || bad "nc in Android doesn't work: the next checks prove nothing"
kill $N 2>/dev/null
for a in 127.0.0.1 "$GW" 169.254.0.53 "$HOST"; do
    out=$(sh_in "/system/bin/sleep 2 | /system/bin/nc -w 3 $a $PORT")
    case "$out" in *LBR-HOST*) bad "Android reached the host's 127.0.0.1:$PORT at $a" ;; *) ok "the host's 127.0.0.1 doesn't answer at $a" ;; esac
done
grep -q '@lbr-net-probe' /proc/net/unix || bad "the abstract probe socket isn't on the host"
ux=$(sh_in '/system/bin/cat /proc/net/unix')
echo "$ux" | grep -q '/dev/socket' || bad "can't read Android's /proc/net/unix"
echo "$ux" | grep -q '@lbr-net-probe' && bad "Android sees the host's abstract sockets" || ok "Android doesn't see the host's abstract sockets"
R=/proc/$PID/root
seen=
for p in "/run/user/$U" /run/lordos /run/lordos-android /home /var/lib/lordos /run/dbus /run/systemd /run/cups; do
    [ -e "$R$p" ] && seen="$seen $p"
done
[ -z "$seen" ] && ok "none of the host's run, home and LordOS folders is in Android's tree" || bad "in Android's tree:$seen"
nsenter -t "$PID" -U -n -S 0 -G 0 test -r "/proc/1/ns/net" 2>/dev/null && bad "Android's root can open the host's network namespace" ||
    ok "Android's root can't open the host's network namespace"
lis=$(ss -Hltnup 2>/dev/null | grep -c '"pasta')
[ "$lis" = 0 ] && ok "pasta listens on nothing of the host's" || { bad "pasta listens on the host:"; ss -Hltnup | grep '"pasta'; }
[ "$(denied)" = "$D0" ] && ok "AppArmor denied pasta nothing" || { bad "denied to pasta:"; dmesg | grep 'apparmor="DENIED".*profile="pasta"' | tail -5; }

# 4. stop
"$LD" stop "$U" && ok "lord-droid stop succeeded" || bad "lord-droid stop failed"
[ -z "$P" ] || ! kill -0 "$P" 2>/dev/null && ok "pasta is gone" || bad "pasta $P is still there"
grep -q " $RUN/" /proc/self/mountinfo && bad "mounts left under $RUN" || ok "nothing mounted under $RUN"
[ $fails = 0 ] && echo "droid-net: ok (AppArmor's profile for pasta: $AA)" || echo "droid-net: $fails failed"
[ $fails = 0 ]
