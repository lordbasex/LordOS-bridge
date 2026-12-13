#!/bin/sh
# sandbox-test.sh — offline checks of run-sandboxed.sh and sign.sh's guard (security review L6), on the bridge's
# synthetic vapks fixtures (test keys, no vendor APK, no network):
#   - the decode phase in its sandbox builds a one-entry list from a prepared fetch directory (a verified rotation added
#     to current) and sees no network, no $HOME and no writable input;
#   - an APK that isn't the fetched one (another SHA-256) is dropped;
#   - --decode-only outside the sandbox (a network interface here) refuses;
#   - sign.sh refuses inside a bubblewrap sandbox, with the build's marker in its environment and under a process named
#     build-list.py; from a plain shell it signs (a throwaway key, CODE_PUB) and the signature verifies.
# Run from the repository root after make: sh tools/commercial/sandbox-test.sh
set -u
here=$(cd "$(dirname "$0")" && pwd)
repo=$(cd "$here/../.." && pwd)
fx=$repo/store/tests/fixtures/vapks
for t in bwrap python3 openssl; do command -v $t >/dev/null || { echo "commercial sandbox test: skipped: needs $t"; exit 0; }; done
[ -x "$repo/build/lordos-bridge-fdroid" ] || { echo "commercial sandbox test: skipped: needs build/lordos-bridge-fdroid"; exit 0; }
l64=
[ -e /usr/lib64 ] && l64="--symlink usr/lib64 /lib64"
# shellcheck disable=SC2086
bwrap --unshare-all --ro-bind /usr /usr --symlink usr/bin /bin --symlink usr/lib /lib $l64 true 2>/dev/null ||
    { echo "commercial sandbox test: skipped: needs bwrap to run here (user namespaces)"; exit 0; }
T=$(mktemp -d "${TMPDIR:-/tmp}/commercial-sandbox-test.XXXXXX")
trap 'rm -rf "$T"' EXIT
fails=0
ok() { if [ "$1" -eq 0 ]; then :; else fails=$((fails + 1)); echo "FAIL $2"; fi; }

# a sources file with one entry (the real first entry, its package and signer changed to the fixtures') and a fetch
# directory as the network phase leaves it
mkdir -p "$T/fetch/fixture"
cp "$fx/v31-rotated.apk" "$T/fetch/fixture/app.apk"
python3 -I - "$here/sources.json" "$T" <<'EOF'
import hashlib, json, os, sys
src, t = sys.argv[1], sys.argv[2]
e = json.load(open(src))['entries'][0]
o = '9f02f89c088547b11aa28b82793930d42b6b6891572f8b143fab922251b43f75'
e.update({'id': 'fixture', 'package': 'org.example.verified', 'version_code_floor': 1,
          'signer': {'current': [o], 'original': o, 'lineage': None, 'basis': 'test'},
          'download': {'host': 'downloads.example.org', 'path': '/app.apk', 'redirect': None}, 'latest': {'kind': 'fixed'}})
json.dump({'entries': [e]}, open(os.path.join(t, 'sources.json'), 'w'))
apk = os.path.join(t, 'fetch', 'fixture', 'app.apk')
rec = {'id': 'fixture', 'ok': True, 'captures': [], 'url': 'https://downloads.example.org/app.apk', 'hops': ['200 x'],
       'size': os.path.getsize(apk), 'sha256': hashlib.sha256(open(apk, 'rb').read()).hexdigest()}
json.dump({'date': '2026-12-13', 'entries': [rec]}, open(os.path.join(t, 'fetch', 'fetch.json'), 'w'))
rec['sha256'] = '0' * 64
os.makedirs(os.path.join(t, 'fetch2', 'fixture'))
os.link(apk, os.path.join(t, 'fetch2', 'fixture', 'app.apk'))
json.dump({'date': '2026-12-13', 'entries': [rec]}, open(os.path.join(t, 'fetch2', 'fetch.json'), 'w'))
EOF

sh "$here/run-sandboxed.sh" --fetched "$T/fetch" --sources "$T/sources.json" --out "$T/out" --date 2026-12-13 >"$T/log" 2>&1
rc=$?
ok $rc "the decode phase in its sandbox: $(tail -3 "$T/log")"
python3 -I - "$T/out/commercial-amd64.json" <<'EOF'
import json, sys
d = json.load(open(sys.argv[1]))
e = d['entries']
assert len(e) == 1 and e[0]['package'] == 'org.example.verified', e
assert e[0]['signer']['current'][-1] == '800a64a7d8a24097dd1bfb1ac013ba0b6da3d9d8f0f3d14f783ffed79e830fea', e[0]['signer']
assert e[0]['signer']['lineage'] == ['9f02f89c088547b11aa28b82793930d42b6b6891572f8b143fab922251b43f75', e[0]['signer']['current'][-1]]
EOF
ok $? "the list built in the sandbox (one entry, the verified rotation added)"

# what the decode sandbox sees: only loopback, no $HOME, the inputs read only
# shellcheck disable=SC2086
out=$(bwrap --unshare-all --die-with-parent --clearenv --setenv HOME /nonexistent --ro-bind /usr /usr --symlink usr/bin /bin \
    --symlink usr/lib /lib $l64 --proc /proc --dev /dev --tmpfs /tmp --ro-bind "$T/fetch" /in /bin/sh -c \
    'cut -d: -f1 /proc/net/dev | tail -n +3 | tr -d " "; [ -e "'"$HOME"'" ] && echo home; touch /in/x 2>/dev/null && echo writable' 2>&1)
[ "$out" = lo ]
ok $? "the decode sandbox's view: '$out'"

# an APK that isn't the one fetched
sh "$here/run-sandboxed.sh" --fetched "$T/fetch2" --sources "$T/sources.json" --out "$T/out2" --date 2026-12-13 >"$T/log2" 2>&1
grep -q "DROPPED: APK SHA-256 is not the fetched one" "$T/log2" && python3 -I -c "import json,sys; sys.exit(len(json.load(open('$T/out2/commercial-amd64.json'))['entries']))"
ok $? "another APK than the fetched one dropped: $(grep fixture "$T/log2")"

# --decode-only outside the sandbox
if [ "$(cut -d: -f1 /proc/net/dev | tail -n +3 | tr -d ' ' | tr '\n' ' ')" != "lo " ]; then
    python3 -I "$here/build-list.py" --decode-only --sources "$T/sources.json" --fetched "$T/fetch" --out "$T/out3/l.json" >"$T/log3" 2>&1
    [ $? -ne 0 ] && grep -q "run-sandboxed.sh" "$T/log3" && [ ! -e "$T/out3" ]
    ok $? "--decode-only refused outside the sandbox: $(cat "$T/log3")"
fi

# sign.sh's guard, with a throwaway key on a copy of the built list
openssl genpkey -algorithm ed25519 -out "$T/k.pem" 2>/dev/null && openssl pkey -in "$T/k.pem" -pubout -out "$T/pub.pem" 2>/dev/null
cp "$T/out/commercial-amd64.json" "$T/list.json"
bwrap --unshare-all --die-with-parent --ro-bind / / --tmpfs /tmp --bind "$T" "$T" --proc /proc --dev /dev \
    --setenv CODE_PUB "$T/pub.pem" sh "$here/sign.sh" "$T/list.json" "$T/k.pem" >"$T/s1" 2>&1
[ $? -ne 0 ] && grep -q "refused" "$T/s1" && [ ! -e "$T/list.json.sig" ]
ok $? "sign.sh refused inside bubblewrap: $(cat "$T/s1")"
LORDOS_COMMERCIAL_DECODE=1 CODE_PUB=$T/pub.pem sh "$here/sign.sh" "$T/list.json" "$T/k.pem" >"$T/s2" 2>&1
[ $? -ne 0 ] && grep -q "refused" "$T/s2" && [ ! -e "$T/list.json.sig" ]
ok $? "sign.sh refused with the build's marker: $(cat "$T/s2")"
printf '#!/bin/sh\nCODE_PUB=%s sh %s %s %s\n' "$T/pub.pem" "$here/sign.sh" "$T/list.json" "$T/k.pem" > "$T/build-list.py"
sh "$T/build-list.py" >"$T/s3" 2>&1
[ $? -ne 0 ] && grep -q "refused" "$T/s3" && [ ! -e "$T/list.json.sig" ]
ok $? "sign.sh refused under a process named build-list.py: $(cat "$T/s3")"
CODE_PUB=$T/pub.pem sh "$here/sign.sh" "$T/list.json" "$T/k.pem" >"$T/s4" 2>&1
rc=$?
[ $rc -eq 0 ] && [ -s "$T/list.json.sig" ] && grep -q "signature verified" "$T/s4"
ok $? "sign.sh signs from a plain shell: $(cat "$T/s4")"

echo "commercial sandbox test: $fails failed"
[ $fails -eq 0 ]
