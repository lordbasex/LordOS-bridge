#!/bin/sh
# wm_sync_test.sh: after a sync that wrote or removed entries, the folder's time is later than every entry's (LordOS reads
# the list again only when that time changes: a read in the same clock step as the last write kept the old list); a sync
# that changes nothing leaves it alone.
set -eu
cd "$(dirname "$0")/.."
t=$(mktemp -d); trap 'rm -r "$t"' EXIT
export HOME="$t" XDG_DATA_HOME="$t/share"; unset LORD_DROID_CTL || true
l="$t/apps.list"; d="$t/share/applications"; fail=0
app() { printf 'Name: %s\npackageName: %s\nversionCode: 1\ncategories:\n\tandroid.intent.category.LAUNCHER\n' "$1" "$2"; }
ns() { stat -c %.9Y "$1" | tr -d .; }
ok() { if [ "$1" = 1 ]; then echo "ok $2"; else echo "FAIL $2"; fail=1; fi; }
after() { m=$(ns "$d"); r=1; for f in "$d"/*.desktop; do [ "$(ns "$f")" -lt "$m" ] || r=0; done; ok $r "$1"; }
{ echo '# lordos-icon-export 1'; app A org.a.b; } > "$l"
./build/lord-droid-wm sync --list "$l" > /dev/null 2>&1; after 'first app: the folder is later than its entry'
i=0; while [ $i -lt 20 ]; do
    i=$((i + 1)); app "N$i" "org.n.a$i" >> "$l"; ./build/lord-droid-wm sync --list "$l" > /dev/null 2>&1
done; after '20 apps, one at a time'
ok "$([ "$(ls "$d" | wc -l)" = 21 ] && echo 1 || echo 0)" '21 entries'
b=$(ns "$d"); sleep 0.05; ./build/lord-droid-wm sync --list "$l" > /dev/null 2>&1; ok "$([ "$(ns "$d")" = "$b" ] && echo 1 || echo 0)" 'nothing changed: the time stays'
{ echo '# lordos-icon-export 1'; app A org.a.b; } > "$l"; ./build/lord-droid-wm sync --list "$l" > /dev/null 2>&1
ok "$([ "$(ls "$d" | wc -l)" = 1 ] && [ "$(ns "$d")" -gt "$b" ] && echo 1 || echo 0)" 'removed: the time moves'
exit $fail
