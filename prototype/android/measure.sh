#!/bin/sh
# Test VM only. Boot-time and memory measurement for lord-droid: N starts (the first after dropping the page cache),
# each timed to the launcher process, sys.boot_completed=1 and Trebuchet focused; then memory after 60 s and idle CPU.
# Usage: sudo measure.sh <uid> [runs]
set -u
U=${1:?uid}; N=${2:-3}
cg() { sed -n 's/^cgroup=//p' /run/lordos-android/$U/state; }
for i in $(seq 1 "$N"); do
	lord-droid stop "$U" >/dev/null 2>&1
	[ "$i" = 1 ] && { sync; echo 3 > /proc/sys/vm/drop_caches; }
	t0=$(date +%s.%N); lord-droid start "$U" >/dev/null 2>&1
	l=""; b=""; h=""
	while :; do
		t=$(date +%s.%N); e=$(echo "$t - $t0" | bc)
		[ -z "$l" ] && lord-droid status "$U" 2>/dev/null | grep -q launcher=up && l=$e
		[ -z "$b" ] && [ "$(lord-droid shell "$U" getprop sys.boot_completed 2>/dev/null)" = 1 ] && b=$e
		[ -z "$h" ] && lord-droid shell "$U" "dumpsys window" 2>/dev/null | grep -q 'mFocusedApp=.*launcher3' && h=$e
		[ -n "$l" ] && [ -n "$b" ] && [ -n "$h" ] && break
		[ "$(echo "$e > 240" | bc)" = 1 ] && break
		sleep 0.5
	done
	echo "run $i: launcher_process=${l}s boot_completed=${b}s home_focused=${h}s"
done
sleep 60
C=$(cg)
echo "after 60 s: memory.current=$(( $(cat $C/memory.current) / 1048576 )) MiB peak=$(( $(cat $C/memory.peak) / 1048576 )) MiB anon=$(( $(awk '/^anon /{print $2}' $C/memory.stat) / 1048576 )) MiB file=$(( $(awk '/^file /{print $2}' $C/memory.stat) / 1048576 )) MiB pids=$(cat $C/pids.current)"
lord-droid shell "$U" "dumpsys meminfo" 2>/dev/null | grep -E 'Total (PSS|RAM)|Used RAM' | head -3
u0=$(awk '/^usage_usec/{print $2}' $C/cpu.stat); sleep 30; u1=$(awk '/^usage_usec/{print $2}' $C/cpu.stat)
echo "idle CPU over 30 s: $(( (u1 - u0) / 300000 ))% of one core"
