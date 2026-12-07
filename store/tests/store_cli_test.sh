#!/bin/sh
# store_cli_test.sh — lordos-bridge-store end to end on the recorded test repository, offline, with the stub Android:
# refresh (signature, entry, index hash), list, search, show, categories, asset, download, install, installed, updates,
# remove; and the refusals: a tampered APK, an asset the index doesn't name, an app that can't run here, a replayed
# older entry, a jar signed by another key, an index that doesn't match its entry. Run from the repository root after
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

# a removed repo leaves nothing behind, and the same id under another key never inherits its catalog or its
# anti-replay state; a catalog is used only when its final E line names the key pinned now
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
cp "$fx/jars/older.jar" "$tmp/off/test/entry.jar"
check "re-add: no anti-replay state left from before" "j['ok']" $S3 refresh test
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

echo "store-cli-test: $ok ok, $bad failed"
[ "$bad" -eq 0 ]
