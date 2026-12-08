#!/bin/sh
# rule.sh <page-url> <regex> [max-bytes] [location]: fetch the page with no redirect followed; apply the regex (Python re,
# one capture group) to the body (or, with "location", to the Location header of a 3xx). Prints the first capture and
# how many distinct captures there are.
set -u
T=<scratch>
d=$(mktemp -d "$T/pages/rule.XXXXXX")
max=${3:-1048576}
code=$(curl -sS --proto '=https' -A 'Mozilla/5.0 (X11; Linux x86_64)' --max-filesize "$max" -D "$d/h" -o "$d/b" -w '%{http_code}' "$1")
echo "HTTP $code, $(wc -c < "$d/b") bytes"
src=$d/b
if [ "${4:-}" = location ]; then grep -i '^location:' "$d/h" | sed 's/^[Ll]ocation: *//' | tr -d '\r' > "$d/loc"; src=$d/loc; cat "$d/loc"; fi
cd /tmp && python3 -I -c '
import re,sys
b=open(sys.argv[1],"rb").read()
r=re.compile(sys.argv[2].encode())
assert r.groups==1, "one capture group"
m=[x.decode() for x in r.findall(b)]
print("first:", m[0] if m else None, "| distinct:", sorted(set(m))[:8], "count", len(m))
' "$src" "$2"
rm -rf "$d"
