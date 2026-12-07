#!/bin/sh
# android_cli_test.sh — `lordos-bridge android …` end to end, on a throwaway HOME, against tests/fixture_server.py on
# 127.0.0.1. Only made-up bytes are downloaded. Privileged steps are the lord-droid stubs (their calls are logged and
# checked); the waydroid backend runs only in dry-run mode. Run from the repository root: sh tests/android_cli_test.sh
set -u
BIN=${BIN:-./build/lordos-bridge-test}
REL=${REL:-./build/lordos-bridge}
T=$(mktemp -d /tmp/lb-cli-test-XXXXXX)
SRV=$T/srv
mkdir -p "$SRV"
fails=0
checks=0
ok() { checks=$((checks + 1)); }
bad() { checks=$((checks + 1)); fails=$((fails + 1)); echo "FAIL: $*" >&2; }
expect() { if eval "$2"; then ok; else bad "$1"; fi; }

python3 tests/fixture_server.py "$SRV" "$T/requests.log" > "$T/port" 2>"$T/server.err" &
PID=$!
trap 'kill $PID 2>/dev/null; rm -rf "$T"' EXIT INT TERM
i=0
while [ ! -s "$T/port" ] && [ $i -lt 100 ]; do i=$((i + 1)); python3 -c 'import time; time.sleep(0.05)'; done
PORT=$(cat "$T/port")
[ -n "$PORT" ] || { echo "fixture server did not start" >&2; cat "$T/server.err" >&2; exit 1; }
U="http://127.0.0.1:$PORT"
meta() { cat "$SRV/$1.meta"; }   # "<size> <sha256>"
sz() { meta "$1" | cut -d' ' -f1; }
sh256() { meta "$1" | cut -d' ' -f2; }

catalog() { # $1 = path for vanilla's first URL (mirror list: $1 then /vanilla.zip), $2 = vanilla sha override
    vs=${2:-$(sh256 vanilla.zip)}
    cat > "$T/catalog" <<EOF
entry system-vanilla system-vanilla any $(sz vanilla.zip) $vs fixture-vanilla.zip
url $U$1
host 127.0.0.1
entry vendor vendor any $(sz vendor.zip) $(sh256 vendor.zip) fixture-vendor.zip
url $U/vendor.zip
host 127.0.0.1
entry system-gapps system-gapps any $(sz gapps.zip) $(sh256 gapps.zip) fixture-gapps.zip
url $U/gapps.zip
host 127.0.0.1
entry translator-general translator-general any $(sz translator-general.bin) $(sh256 translator-general.bin) fixture-translator-general.bin
url $U/translator-general.bin
host 127.0.0.1
entry translator-games translator-games any 0 - fixture-translator-games.bin
EOF
}

fresh() {
    H=$T/home$1
    rm -rf "$H"; mkdir -p "$H"
    export HOME="$H" XDG_CONFIG_HOME= XDG_DATA_HOME=
    unset XDG_CONFIG_HOME XDG_DATA_HOME
    export LORDOS_BRIDGE_STUB_LOG="$H/hooks.log" LORDOS_BRIDGE_CATALOG="$T/catalog" LORDOS_BRIDGE_NO_BROWSER=1
    unset LORDOS_BRIDGE_STUB_FAIL LORDOS_BRIDGE_STUB_GSF_ID LORDOS_BRIDGE_DRYRUN LORDOS_BRIDGE_TEST_VM LORDOS_BRIDGE_ARCH
    : > "$T/requests.log"
    DL=$H/.local/share/lordos-bridge/android/downloads
}
st() { "$BIN" android status --json 2>/dev/null | python3 -c "import json,sys; d=json.load(sys.stdin); print($1)"; }

catalog /vanilla.zip

# 1. fresh status: off, valid JSON, actions
fresh 1
expect "status off" '[ "$(st "d[\"state\"]")" = off ]'
expect "actions when off" '[ "$(st "\",\".join(d[\"actions\"])")" = "enable,remove" ]'
expect "games not offered without a pin" '[ "$(st "d[\"translator\"][\"offered\"][\"games\"]")" = False ]'

# 2. enable without confirmation (no tty, no --yes): refused, nothing downloaded
expect "enable needs confirmation" '! "$BIN" android enable </dev/null >/dev/null 2>&1'
expect "nothing fetched without consent" '[ ! -s "$T/requests.log" ]'
expect "still off" '[ "$(st "d[\"state\"]")" = off ]'

# 3. enable with an injected failure at binder, then resume
export LORDOS_BRIDGE_STUB_FAIL=X1:android-binder
expect "enable fails at binder" '! "$BIN" android enable --yes >/dev/null 2>&1'
expect "stuck at binder" '[ "$(st "d[\"state\"]+\"/\"+d[\"step\"]")" = enabling/binder ]'
expect "error recorded" '[ -n "$(st "d[\"error\"]")" ]'
unset LORDOS_BRIDGE_STUB_FAIL
expect "enable resumes" '"$BIN" android enable --yes >/dev/null 2>&1'
expect "on" '[ "$(st "d[\"state\"]")" = on ]'
expect "pkg-install ran once" '[ "$(grep -c "pkg-install" "$LORDOS_BRIDGE_STUB_LOG")" = 1 ]'
expect "hook order" '[ "$(cut -d" " -f2 "$LORDOS_BRIDGE_STUB_LOG" | tr "\n" " ")" = "pkg-install X1:android-binder X1:android-binder X2:android-image-install X2:android-image-install X3:android-start X4:android-binder-fds " ]'
expect "vanilla installed by fd with its pin" 'grep -q "X2:android-image-install system-vanilla $(sh256 vanilla.zip) $(sz vanilla.zip) fd=yes" "$LORDOS_BRIDGE_STUB_LOG"'
expect "images verified on disk" 'cmp -s "$DL/fixture-vanilla.zip" "$SRV/vanilla.zip" && cmp -s "$DL/fixture-vendor.zip" "$SRV/vendor.zip"'
expect "download folder private" '[ "$(stat -c %a "$DL")" = 700 ] && [ "$(stat -c %a "$H/.config/lordos-bridge")" = 700 ]'
expect "state file private" '[ "$(stat -c %a "$H/.config/lordos-bridge/android.state")" = 600 ]'
expect "no GApps fetched by enable" '! grep -q gapps "$T/requests.log"'
expect "enable when on is a no-op" '"$BIN" android enable --yes 2>/dev/null | grep -q "already on"'
expect "backend switch while on refused" '! "$BIN" android enable --backend waydroid --yes >/dev/null 2>&1'

# 4. Google Play: needs consent; the GSF id is validated; Google's page is opened (recorded)
expect "play setup needs consent" '! "$BIN" android play setup </dev/null >/dev/null 2>&1'
expect "no GApps without consent" '! grep -q gapps "$T/requests.log"'
export LORDOS_BRIDGE_STUB_GSF_ID='android_id|12345'
expect "a bad GSF id is not shown" '! "$BIN" android play setup --yes >"$T/out" 2>&1 && ! grep -q 12345 "$T/out"'
expect "GApps fetched after consent" 'grep -q "GET /gapps.zip" "$T/requests.log"'
expect "play installed, waiting for id" '[ "$(st "d[\"play\"][\"state\"]")" = installed ]'
expect "gapps installed with data wiped first" 'grep -n "" "$LORDOS_BRIDGE_STUB_LOG" | grep -A3 "X5:android-remove data" | grep -q "system-gapps"'
export LORDOS_BRIDGE_STUB_GSF_ID=3987654321234567890
expect "play setup shows the id" '"$BIN" android play setup --yes >"$T/out" 2>/dev/null && grep -q 3987654321234567890 "$T/out"'
expect "uncertified page opened" 'grep -q "open-url https://www.google.com/android/uncertified" "$LORDOS_BRIDGE_STUB_LOG"'
expect "registering" '[ "$(st "d[\"play\"][\"state\"]+\" \"+d[\"play\"][\"gsf_id\"]")" = "registering 3987654321234567890" ]'
expect "action play-registered offered" 'st "\",\".join(d[\"actions\"])" | grep -q play-registered'
expect "play registered" '"$BIN" android play registered >/dev/null 2>&1 && [ "$(st "d[\"play\"][\"state\"]")" = registered ]'
expect "play remove back to vanilla" '"$BIN" android play remove --yes >/dev/null 2>&1 && [ "$(st "d[\"play\"][\"state\"]")" = none ] && [ ! -e "$DL/fixture-gapps.zip" ] && tail -3 "$LORDOS_BRIDGE_STUB_LOG" | grep -q "system-vanilla"'
expect "play setup again (resumes to registering)" 'LORDOS_BRIDGE_STUB_GSF_ID=3987654321234567890 "$BIN" android play setup --yes >/dev/null 2>&1 && "$BIN" android play registered >/dev/null 2>&1'
unset LORDOS_BRIDGE_STUB_GSF_ID

# 5. translators: general from the (fixture) pinned source; games refused without a pin; arm64 never
expect "translator general" '"$BIN" android translator set general --yes >/dev/null 2>&1'
expect "extracted by lord-droidx then installed" 'grep -q "lord-droidx:extract translator-general fd=yes" "$LORDOS_BRIDGE_STUB_LOG" && grep -q "X2:android-image-install translator-general" "$LORDOS_BRIDGE_STUB_LOG"'
expect "translator installed" '[ "$(st "d[\"translator\"][\"profile\"]+str(d[\"translator\"][\"installed\"])")" = generalTrue ]'
expect "games refused (no pin)" '! "$BIN" android translator set games --yes >"$T/out" 2>&1 && grep -q "not offered" "$T/out"'
expect "profile unchanged after refusal" '[ "$(st "d[\"translator\"][\"profile\"]")" = general ]'
expect "translator none clears the slot" '"$BIN" android translator set none >/dev/null 2>&1 && grep -q "translator-none" "$LORDOS_BRIDGE_STUB_LOG"'
expect "unknown profile" '! "$BIN" android translator set houdini >/dev/null 2>&1'
expect "arm64 needs no translator" '! LORDOS_BRIDGE_ARCH=arm64 "$BIN" android translator set general --yes >/dev/null 2>&1'

# 6. turn off (kept), then remove completely
expect "disable" '"$BIN" android disable >/dev/null 2>&1 && [ "$(st "d[\"state\"]")" = off ]'
expect "images kept when off" '[ -f "$DL/fixture-vanilla.zip" ]'
expect "play kept when off" '[ "$(st "d[\"play\"][\"state\"]")" = registered ]'
expect "remove needs consent" '! "$BIN" android disable --remove </dev/null >/dev/null 2>&1'
expect "remove" '"$BIN" android disable --remove --yes >/dev/null 2>&1'
expect "removed: off, no play, no downloads" '[ "$(st "d[\"state\"]+d[\"play\"][\"state\"]")" = offnone ] && [ -z "$(ls -A "$DL")" ]'
expect "X5 all called" 'grep -q "X5:android-remove all" "$LORDOS_BRIDGE_STUB_LOG"'

# 7. the downloader against bad servers (image fetch)
fresh 2
catalog /redirect-evil
expect "redirect to another host refused" '! "$BIN" android image fetch system-vanilla >"$T/out" 2>&1 && grep -q "redirect" "$T/out"'
expect "evil host never contacted (one request)" '[ "$(grep -c GET "$T/requests.log")" = 1 ]'
catalog /redirect-localhost
expect "redirect to another name of this host refused" '! "$BIN" android image fetch system-vanilla >/dev/null 2>&1'
catalog /redirect-ok
expect "redirect on an allowed host followed" '"$BIN" android image fetch system-vanilla >/dev/null 2>&1 && grep -q "mirror=1" "$T/requests.log"'
fresh 3
catalog /missing.zip
printf 'url %s\n' "$U/vanilla.zip" > "$T/extra"
sed -i "/^url $(printf '%s' "$U" | sed 's/[\/&]/\\&/g')\/missing.zip/r $T/extra" "$T/catalog"
expect "second mirror used after a 404" '"$BIN" android image fetch system-vanilla >/dev/null 2>&1 && [ -f "$DL/fixture-vanilla.zip" ]'
fresh 4
catalog /truncate/vanilla.zip
expect "truncated download fails" '! "$BIN" android image fetch system-vanilla >"$T/out" 2>&1 && grep -q "stopped early" "$T/out"'
expect "partial kept for resume" '[ -s "$DL/fixture-vanilla.zip.part" ] && [ ! -e "$DL/fixture-vanilla.zip" ]'
catalog /vanilla.zip
expect "resumed with Range" '"$BIN" android image fetch system-vanilla >/dev/null 2>&1 && grep -q "GET /vanilla.zip bytes=" "$T/requests.log" && cmp -s "$DL/fixture-vanilla.zip" "$SRV/vanilla.zip"'
expect "verify" '"$BIN" android image verify system-vanilla | grep -q verified'
printf 'x' | dd of="$DL/fixture-vanilla.zip" bs=1 seek=100 conv=notrunc 2>/dev/null
expect "tampered file fails verify" '! "$BIN" android image verify system-vanilla >/dev/null 2>&1'
fresh 5
catalog /wrongsize/vanilla.zip
expect "wrong size refused" '! "$BIN" android image fetch system-vanilla >"$T/out" 2>&1 && grep -q "pinned size" "$T/out"'
fresh 6
catalog /vanilla.zip 0000000000000000000000000000000000000000000000000000000000000000
expect "bad hash refused and deleted" '! "$BIN" android image fetch system-vanilla >"$T/out" 2>&1 && grep -q "mismatch" "$T/out" && [ -z "$(ls -A "$DL")" ]'
fresh 7
catalog /vanilla.zip
mkdir -p "$H/.local/share/lordos-bridge/android" && chmod 700 "$H/.local/share/lordos-bridge" "$H/.local/share/lordos-bridge/android"
ln -s "$T" "$DL"
expect "download folder as a symlink refused" '! "$BIN" android image fetch system-vanilla >/dev/null 2>&1 && [ ! -e "$T/fixture-vanilla.zip.part" ]'
fresh 8
mkdir -p "$DL" && chmod 700 "$H/.local/share/lordos-bridge" "$H/.local/share/lordos-bridge/android" "$DL"
echo keep > "$T/victim"
ln -s "$T/victim" "$DL/fixture-vanilla.zip.part"
expect "symlinked .part refused" '! "$BIN" android image fetch system-vanilla >/dev/null 2>&1 && [ "$(cat "$T/victim")" = keep ]'
expect "gapps not fetchable by image fetch" '! "$BIN" android image fetch system-gapps >/dev/null 2>&1'

# 8. a damaged state file is not trusted
fresh 9
mkdir -p "$H/.config/lordos-bridge" && chmod 700 "$H/.config/lordos-bridge"
printf 'state on\nstep images\n' > "$H/.config/lordos-bridge/android.state"
expect "damaged state: play refused" '! "$BIN" android play setup --yes >/dev/null 2>&1'
expect "damaged state flagged" '[ "$(st "d[\"state_file_ok\"]")" = False ]'

# 9. waydroid backend (stock Waydroid, test VMs only): dry run, and refused without LORDOS_BRIDGE_TEST_VM
fresh 10
export LORDOS_BRIDGE_DRYRUN=1
expect "waydroid enable (dry run)" '"$BIN" android enable --backend waydroid --yes >/dev/null 2>&1 && [ "$(st "d[\"state\"]+d[\"backend\"]")" = onwaydroid ]'
expect "waydroid init VANILLA" 'grep -q "waydroid run sudo waydroid init -f -s VANILLA" "$LORDOS_BRIDGE_STUB_LOG"'
expect "waydroid: our fetcher unused" '[ ! -s "$T/requests.log" ]'
expect "waydroid: session start" 'grep -q "waydroid session start" "$LORDOS_BRIDGE_STUB_LOG"'
export LORDOS_BRIDGE_STUB_GSF_ID=1234567
expect "waydroid play setup (dry run)" '"$BIN" android play setup --yes >"$T/out" 2>/dev/null && grep -q 1234567 "$T/out" && grep -q "init -f -s GAPPS" "$LORDOS_BRIDGE_STUB_LOG" && grep -q "gservices.db" "$LORDOS_BRIDGE_STUB_LOG"'
expect "waydroid: no translators" '! "$BIN" android translator set general --yes >/dev/null 2>&1'
unset LORDOS_BRIDGE_DRYRUN LORDOS_BRIDGE_STUB_GSF_ID
fresh 11
if [ ! -x /usr/bin/waydroid ]; then
    expect "waydroid backend refused when Waydroid is missing" '! "$BIN" android enable --backend waydroid --yes >/dev/null 2>&1'
fi
mkdir -p "$H/.config/lordos-bridge" && chmod 700 "$H/.config/lordos-bridge"
printf 'state on\nstep done\nbackend waydroid\n' > "$H/.config/lordos-bridge/android.state"
expect "waydroid commands need LORDOS_BRIDGE_TEST_VM=1" '! "$BIN" android disable >"$T/out" 2>&1 && grep -q "test virtual machines only" "$T/out"'
expect "unknown backend" '! "$BIN" android enable --backend lxc --yes >/dev/null 2>&1'

# 10. the release build ignores the fixture catalog and the arch override
fresh 12
expect "release build uses the built-in pins" '"$REL" android status --json | grep -q 053552725bf4ae25e2d3f7e6f1947203294aa9d73dc17fe1f3abe646e5d3bd8a'
expect "release build: translators not offered" '"$REL" android status --json | grep -q "\"offered\":{\"general\":false,\"games\":false}"'

echo "android-cli-test: $checks checks, $fails failed"
[ $fails -eq 0 ]
