#!/bin/sh
# get.sh <id> <url>: download into a fresh empty dir, recording each hop (no automatic redirects), then run the bridge's
# --apk reader and apkinfo.py, store results in commtools/results/<id>.*, delete the APK.
set -u
T=<scratch>
id=$1; url=$2
d=$T/comm/$id
rm -rf "$d"; mkdir -p "$d" "$T/commtools/results"
R=$T/commtools/results/$id
: > "$R.hops"
i=0
while [ $i -lt 6 ]; do
  i=$((i+1))
  code=$(curl -sS --proto '=https' -A 'Mozilla/5.0 (X11; Linux x86_64)' -D "$d/h" -o "$d/app.apk" -w '%{http_code}' "$url")
  echo "$code $url" >> "$R.hops"
  case $code in
    30[1278]) loc=$(grep -i '^location:' "$d/h" | tail -1 | sed 's/^[Ll]ocation: *//' | tr -d '\r')
              case $loc in /*) loc="$(echo "$url" | sed 's#^\(https://[^/]*\).*#\1#')$loc";; esac
              url=$loc;;
    200) break;;
    *) echo "HTTP $code" >> "$R.hops"; break;;
  esac
done
grep -i '^content-type:' "$d/h" | tail -1 >> "$R.hops"
ls -l "$d/app.apk" | awk '{print "bytes " $5}' >> "$R.hops"
/srv/github/LordOS-bridge-wt-sinstall/build/lordos-bridge-fdroid --apk < "$d/app.apk" > "$R.bridge" 2>&1; echo "exit $?" >> "$R.bridge"
cd /tmp && python3 -I "$T/commtools/apkinfo.py" "$d/app.apk" > "$R.json" 2> "$R.err"
rm -rf "$d"
cat "$R.hops"; cat "$R.bridge"
python3 -I -c '
import json,sys
try: j=json.load(open(sys.argv[1]))
except Exception as e: print("parser failed:", open(sys.argv[2]).read()[-400:]); sys.exit()
m=j["manifest"]; s=j.get("sdk36_signer",{})
print("pkg",m.get("package"),"vc",m.get("versionCode"),m.get("versionName"),"min",m.get("minSdk"),"abis",j["abis"])
print("sdk36", s, "schemes", [k for k in j["signing"]])
for k,v in j["signing"].items():
  if k=="other_ids": print("other", v); continue
  for x in v: print(" ",k,x["cert"]["sha256"],x.get("sdk"),x["cert"]["key"],x["cert"]["subject"][:60],"lin" if "lineage" in x else "")
print("gms", j["gms_strings"])
' "$R.json" "$R.err"
E=/srv/github/LordOS-bridge-wt-sinstall/docs/proto/commercial-evidence
mkdir -p "$E"
{ echo "date $(date -u +%Y-%m-%dT%H:%MZ)"; sed 's/?.*//' "$R.hops"; } > "$E/$id.hops"
cp "$R.bridge" "$E/$id.bridge"; [ -s "$R.json" ] && cp "$R.json" "$E/$id.json"; [ -s "$R.err" ] && cp "$R.err" "$E/$id.err"
true
