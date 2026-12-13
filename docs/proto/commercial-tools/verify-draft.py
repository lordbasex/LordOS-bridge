#!/usr/bin/env python3
"""verify-draft.py LIST.json SCRATCH: runs every entry's latest-version rule exactly as stored (dialect check, steps in
order, {{1}} substitution), builds the download URL from download.path, and asks for its headers only (no redirect
followed, one GitHub hop checked by hand): the status must be 200 (or one 302 to the GitHub asset hosts) and the
Content-Length must equal observed.size (same-day run) or be reported as changed. Pages are untrusted: run with
python3 -I from outside SCRATCH; the pages are kept in SCRATCH only while matched."""
import json, os, re, subprocess, sys, urllib.parse
sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), '..', '..', '..', 'tools', 'commercial'))
import rulecheck

UA = 'Mozilla/5.0 (X11; Linux x86_64)'
GH_ASSET = ('release-assets.githubusercontent.com', 'objects.githubusercontent.com')

def fetch(url, maxb, scratch, head=False):
    hf, bf = os.path.join(scratch, 'h'), os.path.join(scratch, 'b')
    for f in (hf, bf):
        if os.path.exists(f): os.unlink(f)
    args = ['curl', '-sS', '--proto', '=https', '-A', UA, '-D', hf, '-o', bf, '-w', '%{http_code}']
    args += ['-I'] if head else ['--max-filesize', str(maxb)]
    code = subprocess.run(args + [url], capture_output=True, text=True).stdout.strip()
    hdr = open(hf, 'rb').read().decode('latin-1') if os.path.exists(hf) else ''
    body = open(bf, 'rb').read() if os.path.exists(bf) and not head else b''
    h = {}
    for line in hdr.split('\r\n'):
        if ':' in line:
            k, v = line.split(':', 1); h[k.strip().lower()] = v.strip()
    return int(code or 0), h, body

def sub(t, caps):
    for i, c in enumerate(caps, 1):
        t = t.replace('{{%d}}' % i, urllib.parse.quote(c, safe="()+-._~!$&'*,;=:@"))
    return t

def main(lst, scratch):
    d = json.load(open(lst))
    bad = 0
    for e in d['entries']:
        caps, ok, note = [], True, ''
        if e['latest']['kind'] == 'rule':
            for st in e['latest']['steps']:
                url = 'https://%s%s' % (st['host'], sub(st['path'], caps))
                code, h, body = fetch(url, st['max'], scratch)
                src = (h.get('location', '') + '\n').encode() if st['source'] == 'location' else body
                if (st['source'] == 'body') != (code == 200): ok, note = False, 'step %s HTTP %d' % (url, code); break
                m = rulecheck.apply(st['regex'], src, caps[0] if caps else None)
                if not m: ok, note = False, 'no match on ' + url; break
                caps.append(m[0])
        dl = e['download']
        url = 'https://%s%s' % (dl['host'], sub(dl['path'], caps))
        if ok:
            code, h, _ = fetch(url, 0, scratch, head=True)
            if dl['redirect'] == 'github' and code == 302:
                loc = urllib.parse.urlsplit(h.get('location', ''))
                if loc.scheme != 'https' or loc.hostname not in GH_ASSET: ok, note = False, 'redirect to ' + str(loc.hostname)
                else: code, h, _ = fetch(h['location'], 0, scratch, head=True)
            elif code != 200: ok, note = False, 'download HTTP %d' % code
            if ok and code == 200:
                size = int(h.get('content-length', -1))
                note = 'size %s' % ('= observed' if size == e['observed']['size'] else '%d (observed %d: a newer file?)' % (size, e['observed']['size']))
            elif ok: ok, note = False, 'download HTTP %d' % code
        bad += not ok
        print('%-15s %-4s caps=%s %s\n                %s' % (e['id'], 'ok' if ok else 'FAIL', caps, note, url))
    print('failures:', bad)
    return bad

if __name__ == '__main__':
    sys.exit(1 if main(sys.argv[1], sys.argv[2]) else 0)
