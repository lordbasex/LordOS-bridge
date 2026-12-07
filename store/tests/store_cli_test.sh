#!/bin/sh
# store_cli_test.sh — lordos-bridge-store end to end on the recorded test repository, offline, with the stub Android:
# refresh (signature, entry, index hash), list, search, show, categories, asset, download, install, installed, updates,
# remove; and the refusals: a tampered APK, an asset the index doesn't name, an app that can't run here, a replayed
# older entry (also after an upgrade from the flat layout and after remove + re-add under the same key), a jar signed
# by another key, an index that doesn't match its entry. Run from the repository root after
# make. Needs python3 (only to read the JSON answers).
set -u
fx=store/tests/fixtures
bin=./build/lordos-bridge-store
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
mkdir -p "$tmp/off"
cp -r "$fx/testrepo" "$tmp/off/test"
fp=$(cat "$fx/fingerprint.txt")
S="$bin --root $tmp/state --offline $tmp/off --lang es-AR --arch x86_64"
ok=0; bad=0
# check <name> <python expression over j (the answer)> <command...>
check() {
    name=$1; expr=$2; shift 2
    out=$("$@" 2>"$tmp/err")
    if printf '%s' "$out" | python3 -I -c "import json,sys; j=json.loads(sys.stdin.read()); sys.exit(0 if ($expr) else 1)" 2>/dev/null; then
        ok=$((ok + 1))
    else
        bad=$((bad + 1)); echo "FAIL $name: $out $(cat "$tmp/err")" >&2
    fi
}

check "stores" "[s['id'] for s in j['stores']]==['fdroid','izzyondroid','google-play','aurora','lordos'] and j['stores'][1]['enabled']==False" $S stores
check "repo-add" "j['ok']" $S repo-add test https://test.example/repo "$fp" "Test repo"
check "repo-add refuses http" "not j['ok'] and j['error']=='usage'" $S repo-add t2 http://x.example/repo "$fp"
check "repo-add refuses a short fingerprint" "not j['ok']" $S repo-add t3 https://x.example/repo abcd
check "fdroid off for the test" "j['ok']" $S repo-enable fdroid off
check "refresh" "j['ok'] and j['repos'][0]['changed'] and j['failed']==0" $S refresh
check "refresh again: nothing changed" "j['ok'] and not j['repos'][0]['changed']" $S refresh test
check "list" "j['total']==7 and j['apps'][0]['id']=='org.example.hello' and j['apps'][0]['name']=='Hola'" $S list
check "list paged" "len(j['apps'])==2 and j['offset']==2" $S --offset 2 --limit 2 list
check "category filter" "[a['id'] for a in j['apps']]==['org.example.armgame','org.example.huge']" $S --category Games list
check "categories" "{c['id']:c['count'] for c in j['categories']}=={'Games':2,'Internet':1,'System':5}" $S categories
check "search" "[a['id'] for a in j['apps']]==['org.example.hello']" $S search hola
check "search by package" "j['total']==1 and j['apps'][0]['id']=='com.aurora.store' and j['apps'][0]['note']=='aurora-tos'" $S search aurora
check "show" "j['app']['description'].startswith('Hola mundo') and len(j['app']['screenshots'])==2 and j['app']['versionCode']==2" $S show org.example.hello
check "show --beta offers the beta" "j['app']['versionCode']==3" $S --beta show org.example.hello
check "arm-only on x86_64" "j['app']['compat']=='needs-translation'" $S show org.example.armgame
check "arm-only with a translation profile" "j['app']['compat']=='translation'" $S --translation general show org.example.armgame
check "arm-only on arm64" "j['app']['compat']=='native'" $S --arch arm64 show org.example.armgame
check "x86-only on arm64" "j['app']['compat']=='wont-run'" $S --arch arm64 show org.example.x86app
check "too new" "j['app']['compat']=='too-new'" $S show org.example.toonew
check "english fallback" "j['app']['name']=='Hello'" $S --lang de show org.example.hello
check "asset" "j['ok'] and j['size']==123" $S asset test /org.example.hello/en-US/icon.png
check "asset not in the index" "not j['ok'] and j['error']=='no-asset'" $S asset test /index-v2.json
check "download" "j['ok'] and j['versionCode']==2 and j['size']==40000" $S download org.example.hello
check "tampered APK refused" "not j['ok'] and j['error']=='download' and 'match' in j['detail']" $S download org.example.x86app
check "install refuses what can't run" "not j['ok'] and j['error']=='needs-translation'" $S install org.example.armgame
check "huge APK listed as too-big" "j['app']['compat']=='too-big' and j['app']['versions'][0]['size']==3<<30" $S show org.example.huge
check "huge APK never downloaded" "not j['ok'] and j['error']=='too-big'" $S download org.example.huge
check "huge APK never installed" "not j['ok'] and j['error']=='too-big'" $S install org.example.huge
check "huge APK by version too" "not j['ok'] and j['error']=='too-big'" $S --version 1 download org.example.huge
check "install refuses too new" "not j['ok'] and j['error']=='too-new'" $S install org.example.toonew
check "install (stub)" "j['ok'] and j['backend']=='stub'" $S --version 2 install org.example.hello
check "installed" "[a['id'] for a in j['apps']]==['org.example.hello'] and j['apps'][0]['versionCode']==2 and j['apps'][0]['fromStore']" $S installed
check "no update on stable" "j['updates']==[]" $S updates
check "update on beta" "[u['to'] for u in j['updates']]==[3]" $S --beta updates
check "remove" "j['ok']" $S remove org.example.hello
check "removed" "j['apps']==[]" $S installed
check "remove twice" "not j['ok']" $S remove org.example.hello
check "lord-droid backend not built yet" "not j['ok'] and 'unavailable' in j['detail']" $S --backend lord-droid --version 2 install org.example.hello
check "unknown backend" "not j['ok'] and j['error']=='backend'" $S --backend sh install org.example.hello
check "bad package name" "True" sh -c "$S show 'a;b' >/dev/null 2>&1; test \$? -eq 2 && echo '{}'"

# hostile repository answers
cp "$fx/jars/older.jar" "$tmp/off/test/entry.jar"
check "replayed older entry refused" "not j['ok'] and 'older' in j['repos'][0]['detail']" $S refresh test
cp "$fx/jars/otherkey.jar" "$tmp/off/test/entry.jar"
check "another key refused" "not j['ok'] and 'pinned' in j['repos'][0]['detail']" $S refresh test
cp "$fx/jars/good.jar" "$tmp/off/test/entry.jar"
printf ' ' >> "$tmp/off/test/index-v2.json"
rm -rf "$tmp/state2"
S2="$bin --root $tmp/state2 --offline $tmp/off"
$S2 repo-add test https://test.example/repo "$fp" >/dev/null
check "index not matching the entry refused" "not j['ok']" $S2 refresh test
check "the catalog stays as it was" "j['total']==7" $S list

# the waydroid backend, against store/tests/fakebin/waydroid (the test build looks there instead of /usr/bin)
W="env HOME=$tmp ./build/lordos-bridge-store-fakewd --root $tmp/state --offline $tmp/off --lang es-AR --backend waydroid"
check "waydroid: nothing installed" "j['ok'] and j['apps']==[]" $W installed
check "waydroid: Android refused it silently" "not j['ok'] and 'refused' in j['detail']" $W --version 2 install org.example.hello
echo "org.example.hello 2" > "$tmp/fake-next-package"
check "waydroid: install" "j['ok'] and j['backend']=='waydroid' and j['versionCode']==2" $W --version 2 install org.example.hello
check "waydroid: installed" "[a['id'] for a in j['apps']]==['org.example.hello'] and j['apps'][0]['versionCode']==2" $W installed
# a refused upgrade: the old version stays in Android, so the store must not report or record the new one
echo "org.example.hello 3" > "$tmp/fake-next-package"
touch "$tmp/fake-refuse"
check "waydroid: refused upgrade fails" "not j['ok'] and 'at versionCode 2, not 3' in j['detail']" $W --version 3 install org.example.hello
check "waydroid: refused upgrade not recorded" "[u['to'] for u in j['updates']]==[3]" $W --beta updates
rm -f "$tmp/fake-refuse"
check "waydroid: upgrade" "j['ok'] and j['versionCode']==3" $W --version 3 install org.example.hello
# a downgrade: Android keeps 3
echo "org.example.hello 2" > "$tmp/fake-next-package"
check "waydroid: downgrade refused" "not j['ok'] and 'at versionCode 3, not 2' in j['detail']" $W --version 2 install org.example.hello
check "waydroid: still 3 in the records" "j['apps'][0]['versionCode']==3" $W installed
# no root for waydroid shell: nothing can be confirmed, so nothing is reported or recorded
touch "$tmp/fake-noshell"
echo "org.example.armgame 7" > "$tmp/fake-next-package"
check "waydroid: unconfirmable install refused" "not j['ok'] and 'confirmed' in j['detail']" $W --translation general install org.example.armgame
check "waydroid: unconfirmed not recorded" "{a['id']:a['fromStore'] for a in j['apps']}=={'org.example.hello':True,'org.example.armgame':False}" $W installed
rm -f "$tmp/fake-noshell"
check "waydroid: remove" "j['ok']" $W remove org.example.hello
check "waydroid: remove again fails with waydroid's words" "not j['ok'] and 'not installed' in j['detail']" $W remove org.example.hello

# a removed repo leaves nothing behind but its anti-replay floor (floors/<id>.<fp>, kept for a re-add under the same
# key), and the same id under another key never inherits its catalog or its floor; a catalog is used only when its
# final E line names the key pinned now
cp "$fx/testrepo/index-v2.json" "$tmp/off/test/index-v2.json"
cp "$fx/jars/good.jar" "$tmp/off/test/entry.jar"
st3=$tmp/state3
S3="$bin --root $st3 --offline $tmp/off --lang es-AR --arch x86_64"
fp2=$(printf 'a%.0s' $(seq 64))
exists() { if [ -e "$1" ]; then echo '{"e":true}'; else echo '{"e":false}'; fi; }
check "re-add: first key" "j['ok']" $S3 repo-add test https://test.example/repo "$fp"
check "re-add: refresh" "j['ok']" $S3 refresh test
check "re-add: state kept by id and key" "j['e']" exists "$st3/repos/test/$fp/state"
check "re-add: listed" "j['total']==7" $S3 list
check "re-add: remove" "j['ok']" $S3 repo-remove test
check "re-add: remove deletes repos/<id>" "not j['e']" exists "$st3/repos/test"
check "re-add: another key" "j['ok']" $S3 repo-add test https://test.example/repo "$fp2"
check "re-add: nothing of the old key listed" "j['total']==0" $S3 list
check "re-add: the old key's jar refused" "not j['ok'] and 'pinned' in j['repos'][0]['detail']" $S3 refresh test
$S3 repo-remove test >/dev/null
check "re-add: the first key again" "j['ok']" $S3 repo-add test https://test.example/repo "$fp"
check "re-add: nothing listed before a refresh" "j['total']==0" $S3 list
cp "$fx/jars/older.jar" "$tmp/off/test/entry.jar"
check "re-add under the same key keeps the anti-replay floor" "not j['ok'] and 'older' in j['repos'][0]['detail']" $S3 refresh test
cp "$fx/jars/good.jar" "$tmp/off/test/entry.jar"
check "re-add: refresh" "j['ok']" $S3 refresh test
# a stale catalog under the new key's folder (repos.tsv edited by hand): its E line names the old key, so it is ignored
mkdir -p "$st3/repos/test/$fp2"
cp "$st3/repos/test/$fp/catalog-es-AR.lines" "$st3/repos/test/$fp2/"
sed -i "s/$fp/$fp2/" "$st3/repos.tsv"
check "catalog bound to the pinned key" "j['total']==0" $S3 list
check "refresh drops the other key's state" "not j['ok']" $S3 refresh test
check "refresh drops the other key's state (gone)" "not j['e']" exists "$st3/repos/test/$fp"
# an existing repos/<id>/ with no repos.tsv row (removed by an older version) is cleared on repo-add
sed -i "/^test\t/d" "$st3/repos.tsv"
mkdir -p "$st3/repos/test/old" "$tmp/outside"; : > "$st3/repos/test/state"; : > "$tmp/outside/keep"
ln -s "$tmp/outside" "$st3/repos/test/link"
check "re-add over leftovers" "j['ok']" $S3 repo-add test https://test.example/repo "$fp"
check "leftovers gone" "not j['e']" exists "$st3/repos/test"
check "a link was removed, not followed" "j['e']" exists "$tmp/outside/keep"

# upgrade from the flat layout of earlier versions (repos/<id>/state and entry.jar): the floor is carried into
# repos/<id>/<fp>/ when the flat entry.jar verifies under the key pinned now, and reset only when it doesn't
good_ts=1796000000000
good_sha=$(python3 -I -c "import hashlib,sys; print(hashlib.sha256(open(sys.argv[1],'rb').read()).hexdigest())" "$fx/testrepo/index-v2.json")
# flat <root> <jar or -> <state line or -> : a fresh root with test pinned to $fp and the given flat layout
flat() {
    rm -rf "$1"
    $bin --root "$1" --offline "$tmp/off" repo-add test https://test.example/repo "$fp" >/dev/null
    mkdir -p "$1/repos/test"
    [ "$2" = - ] || cp "$2" "$1/repos/test/entry.jar"
    [ "$3" = - ] || printf '%s\n' "$3" > "$1/repos/test/state"
}
st4=$tmp/state4
S4="$bin --root $st4 --offline $tmp/off --lang es-AR --arch x86_64"
flat "$st4" "$fx/jars/good.jar" "$good_ts $good_sha"
cp "$fx/jars/older.jar" "$tmp/off/test/entry.jar"
check "upgrade: the flat floor is kept (older entry refused)" "not j['ok'] and 'older' in j['repos'][0]['detail']" $S4 refresh test
check "upgrade: the flat state is gone" "not j['e']" exists "$st4/repos/test/state"
check "upgrade: the flat entry.jar is gone" "not j['e']" exists "$st4/repos/test/entry.jar"
check "upgrade: the floor moved under the key" "j['e']" exists "$st4/repos/test/$fp/state"
check "upgrade: and stays (older refused again)" "not j['ok'] and 'older' in j['repos'][0]['detail']" $S4 refresh test
cp "$fx/jars/good.jar" "$tmp/off/test/entry.jar"
check "upgrade: the same entry is fine" "j['ok'] and j['repos'][0]['timestamp']==$good_ts" $S4 refresh test
# the flat state alone, without its entry.jar, can't be tied to a key: not carried
flat "$st4" - "$good_ts $good_sha"
cp "$fx/jars/older.jar" "$tmp/off/test/entry.jar"
check "upgrade: a flat state without its entry.jar isn't carried" "j['ok']" $S4 refresh test
# a flat entry.jar signed by another key: the floor starts over, the flat files still go
flat "$st4" "$fx/jars/otherkey.jar" "99999999999999 $good_sha"
check "upgrade: another key's flat floor is reset" "j['ok']" $S4 refresh test
check "upgrade: another key's flat state is gone" "not j['e']" exists "$st4/repos/test/state"
# hostile flat state: ignored, never followed; a verified flat entry.jar still sets the floor
flat "$st4" "$fx/jars/good.jar" -
printf 'garbage\n' > "$st4/repos/test/state"
check "upgrade: unparseable flat state ignored, the entry's floor kept" "not j['ok'] and 'older' in j['repos'][0]['detail']" $S4 refresh test
mkdir -p "$tmp/outside2"; printf '99999999999999 %s\n' "$good_sha" > "$tmp/outside2/state"
flat "$st4" "$fx/jars/good.jar" -
ln -s "$tmp/outside2/state" "$st4/repos/test/state"
cp "$fx/jars/good.jar" "$tmp/off/test/entry.jar"
check "upgrade: a linked flat state isn't followed" "j['ok']" $S4 refresh test
check "upgrade: the link's target is untouched" "j['e']" exists "$tmp/outside2/state"
flat "$st4" - "$good_ts $good_sha"
ln -s "$PWD/$fx/jars/good.jar" "$st4/repos/test/entry.jar"
cp "$fx/jars/older.jar" "$tmp/off/test/entry.jar"
check "upgrade: a linked flat entry.jar isn't read" "j['ok']" $S4 refresh test
# a flat layout removed before any refresh still leaves its floor for a re-add under the same key
flat "$st4" "$fx/jars/good.jar" "$good_ts $good_sha"
check "upgrade: remove before a refresh" "j['ok']" $S4 repo-remove test
check "upgrade: re-add" "j['ok']" $S4 repo-add test https://test.example/repo "$fp"
check "upgrade: the removed flat floor is kept" "not j['ok'] and 'older' in j['repos'][0]['detail']" $S4 refresh test
cp "$fx/jars/good.jar" "$tmp/off/test/entry.jar"
# no helper to check the flat entry.jar with: nothing is forgotten, and a later run still carries the floor
mkdir -p "$tmp/nohelper"; cp "$bin" "$tmp/nohelper/"
flat "$st4" "$fx/jars/good.jar" "$good_ts $good_sha"
cp "$fx/jars/older.jar" "$tmp/off/test/entry.jar"
check "upgrade: no helper, refresh fails" "not j['ok']" "$tmp/nohelper/lordos-bridge-store" --root "$st4" --offline "$tmp/off" refresh test
check "upgrade: no helper, the flat state stays" "j['e']" exists "$st4/repos/test/state"
check "upgrade: no helper, the flat entry.jar stays" "j['e']" exists "$st4/repos/test/entry.jar"
check "upgrade: no helper, repo-remove refused" "not j['ok']" "$tmp/nohelper/lordos-bridge-store" --root "$st4" --offline "$tmp/off" repo-remove test
check "upgrade: with the helper back, the floor is carried" "not j['ok'] and 'older' in j['repos'][0]['detail']" $S4 refresh test
cp "$fx/jars/good.jar" "$tmp/off/test/entry.jar"

echo "store-cli-test: $ok ok, $bad failed"
[ "$bad" -eq 0 ]
