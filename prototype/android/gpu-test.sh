#!/bin/sh
# Android GPU test (docs/ANDROID.md §9.3): boots lord-droid with software rendering (SwiftShader) and with each
# render node given, measures SurfaceFlinger's GLES renderer and the frame times of a scrolling app, then removes
# everything it made. OFFSCREEN: lord-server is not involved. Android's windows go to a headless weston that runs
# as the person, on llvmpipe, in a user namespace whose /dev/dri is empty (it never opens a GPU node).
#
# Run as the person with sudo (SUDO_UID is the person):
#   sudo prototype/android/gpu-test.sh <lord-droid> <images dir> <weston dir> <out dir> [sw|renderD<n> ...]
# <images dir>: system.img + vendor.img (fetch-images.sh); <weston dir>: fetch-weston.sh's <dir>.
#
# What it changes as root, and undoes at the end:
#   - loads binder_linux (devices=binder,hwbinder,vndbinder) and ip6_tables ip6table_filter ip6table_mangle
#     ip6table_raw dummy, only those not loaded yet; unloads exactly those again
#   - /var/lib/lordos/android/images (root-owned copies of the images) and /var/lib/lordos/android/<uid>/data,
#     removed at the end (the whole /var/lib/lordos/android if it did not exist before)
#   - the transient unit lordos-android-<uid>.service (Nice=10), /run/lordos-android/<uid>
# It never touches card* nodes, the person's session, lord-server, the network configuration or sound.
set -u
LD=${1:?lord-droid}; IMG=${2:?images}; WD=${3:?weston dir}; OUT=${4:?out dir}; shift 4
MODES=${*:-sw}
U=${SUDO_UID:?run with sudo as the person}
P=$(id -nu "$U")
[ "$(id -u)" = 0 ] || { echo "needs root" >&2; exit 1; }
case "$LD" in /*) ;; *) LD=$(pwd)/$LD ;; esac
for m in $MODES; do case "$m" in sw|renderD1[2-9][0-9]|renderD2[0-5][0-9]) ;; *) echo "bad mode $m" >&2; exit 2;; esac; done
mkdir -p "$OUT" && chown "$U" "$OUT"
log() { echo "[$(date +%T)] $*" | tee -a "$OUT/summary.txt"; }
load_ok() { awk '{ exit !($1 < 16) }' /proc/loadavg; }
sh_() { "$LD" shell "$U" "$@" 2>/dev/null; }

VARDIR_EXISTED=0; [ -e /var/lib/lordos/android ] && VARDIR_EXISTED=1
LOADED=""
WPID=""
RT=""
cleanup() {
	log "cleanup"
	"$LD" stop "$U" >/dev/null 2>&1
	systemctl reset-failed "lordos-android-$U.service" >/dev/null 2>&1
	[ -n "$WPID" ] && kill "$WPID" 2>/dev/null
	pkill -u "$U" -f -- "--log=$OUT/weston.log" 2>/dev/null
	[ -n "$RT" ] && rm -rf "$RT"
	rm -rf "/var/lib/lordos/android/$U" /var/lib/lordos/android/images "/run/lordos-android/$U"
	rmdir /run/lordos-android 2>/dev/null
	[ "$VARDIR_EXISTED" = 0 ] && rm -rf /var/lib/lordos/android && rmdir /var/lib/lordos 2>/dev/null
	for m in $LOADED; do modprobe -r "$m" 2>/dev/null || log "could not unload $m (in use?)"; done
	chown -R "$U" "$OUT"
}
trap cleanup EXIT
trap 'exit 130' INT TERM

load_ok || { log "load average >= 16: not starting"; exit 1; }
# modules: only the ones missing, remembered so exactly those are unloaded afterwards
for m in binder_linux ip6_tables ip6table_filter ip6table_mangle ip6table_raw dummy; do
	lsmod | grep -q "^$m " && continue
	if [ "$m" = binder_linux ]; then modprobe binder_linux devices=binder,hwbinder,vndbinder || exit 1
	else modprobe "$m" || exit 1; fi
	LOADED="$m $LOADED"
done
[ -c /dev/binder ] && [ -c /dev/hwbinder ] && [ -c /dev/vndbinder ] || { log "binder_linux loaded without the three devices"; exit 1; }
install -d -m 0755 /var/lib/lordos/android/images
install -m 0644 -o root -g root "$IMG/system.img" "$IMG/vendor.img" /var/lib/lordos/android/images/

# the test compositor, as the person
RT=$(runuser -u "$P" -- mktemp -d /tmp/lord-droid-gpu-rt.XXXXXX)
L="$WD/root/usr/lib/x86_64-linux-gnu"; M="$L/libweston-14"
printf '[core]\nidle-time=0\n' > "$OUT/weston.ini"
runuser -u "$P" -- unshare -Urm sh -c '
	mount -t tmpfs -o size=4k,mode=755 none /dev/dri || exit 9
	exec env -i PATH=/usr/bin:/bin HOME="$1" XDG_RUNTIME_DIR="$1" LD_LIBRARY_PATH="$2:$2/weston" \
		LIBGL_ALWAYS_SOFTWARE=1 GALLIUM_DRIVER=llvmpipe \
		WESTON_MODULE_MAP="headless-backend.so=$3/headless-backend.so;gl-renderer.so=$3/gl-renderer.so;kiosk-shell.so=$2/weston/kiosk-shell.so" \
		nice -n 10 "$4" --config="$5/weston.ini" --backend=headless --renderer=gl --width=1280 --height=800 \
		--socket=wayland-t --shell=kiosk --log="$5/weston.log"' sh "$RT" "$L" "$M" "$WD/root/usr/bin/weston" "$OUT" &
WPID=$!
i=0; while [ ! -S "$RT/wayland-t" ] && [ $i -lt 50 ]; do sleep 0.2; i=$((i+1)); done
[ -S "$RT/wayland-t" ] || { log "weston did not start"; exit 1; }
runuser -u "$P" -- chmod 0666 "$RT/wayland-t"      # Android's hwcomposer connects as an unprivileged container uid

frames() { # $1 = package: scroll 30 times, then the frame stats
	sh_ "dumpsys gfxinfo $1 reset" >/dev/null
	for k in $(seq 1 15); do sh_ "input swipe 640 650 640 150 120"; sh_ "input swipe 640 150 640 650 120"; done
	sh_ "dumpsys gfxinfo $1"
}
for mode in $MODES; do
	load_ok || { log "load average >= 16: stopping"; exit 1; }
	gpu=""; [ "$mode" = sw ] || gpu="--gpu $mode"
	t0=$(date +%s.%N)
	# shellcheck disable=SC2086
	"$LD" start --nice 10 --display "$RT/wayland-t" $gpu "$U" || { log "$mode: start failed"; continue; }
	b=""
	while :; do
		e=$(echo "$(date +%s.%N) - $t0" | bc)
		[ "$(sh_ getprop sys.boot_completed)" = 1 ] && { b=$e; break; }
		[ "$(echo "$e > 300" | bc)" = 1 ] && break
		load_ok || { log "load average >= 16 during boot"; break; }
		sleep 1
	done
	log "$mode: boot_completed=${b:-never}s"
	if [ -n "$b" ]; then
		sleep 20
		sh_ "getprop" | grep -E 'ro.hardware.(egl|gralloc|vulkan)|gralloc.gbm.device' > "$OUT/$mode.props"
		sh_ "dumpsys SurfaceFlinger" > "$OUT/$mode.sf.txt"
		log "$mode: $(grep -m1 -E '^GLES:' "$OUT/$mode.sf.txt")"
		sfp=$(sh_ "pidof surfaceflinger")
		log "$mode: surfaceflinger render-node fds: $(sh_ "ls -l /proc/$sfp/fd" | grep -c /dev/dri)"
		sh_ "am start -W -n com.android.settings/.Settings" >/dev/null; sleep 4
		frames com.android.settings > "$OUT/$mode.gfxinfo.settings.txt"
		log "$mode: settings $(grep -E 'Total frames rendered|Janky frames:|^50th percentile|^90th percentile|^99th percentile|^50th gpu|^90th gpu' "$OUT/$mode.gfxinfo.settings.txt" | head -7 | tr '\n' ';')"
		sh_ "input keyevent KEYCODE_HOME"; sleep 2
	fi
	"$LD" logs "$U" > "$OUT/$mode.journal.txt" 2>&1
	"$LD" stop "$U" >/dev/null 2>&1
	i=0; while "$LD" status "$U" >/dev/null 2>&1 && [ $i -lt 30 ]; do sleep 1; i=$((i+1)); done
	systemctl reset-failed "lordos-android-$U.service" >/dev/null 2>&1
done
log "done; results in $OUT"
