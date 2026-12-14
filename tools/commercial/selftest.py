#!/usr/bin/env python3
"""selftest.py — offline checks of build-list.py's decisions (no network): the pin rule (a pinned signer, a verified
rotation extending the pinned lineage from its current certificate, a fork from the retired original, an unverified or
unrelated one), the --apk-verify output reader against the helper's real output on the
vapks fixtures, and the static checks. Run from the repository root after make: python3 -I tools/commercial/selftest.py
(run-sandboxed.sh and sign.sh's guard: sh tools/commercial/sandbox-test.sh)"""
import importlib.util, json, os, subprocess, sys

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.normpath(os.path.join(HERE, '..', '..'))
spec = importlib.util.spec_from_file_location('bl', os.path.join(HERE, 'build-list.py'))
bl = importlib.util.module_from_spec(spec)
sys.path.insert(0, HERE)
spec.loader.exec_module(bl)

fails = 0
def check(name, cond):
    global fails
    if not cond:
        fails += 1
        print('FAIL', name)

A, B, C, D = ('a' * 64), ('b' * 64), ('c' * 64), ('d' * 64)
pin = {'current': [B], 'original': A, 'lineage': [A, B]}
v = lambda signer, chain: {'signer': signer, 'chain': chain}
s, note = bl.pin_check(pin, v(B, [(A, True)]), 'sources')
check('pinned signer', s['current'] == [B] and note == 'pinned signer')
s, note = bl.pin_check(pin, v(C, [(A, True), (B, True)]), 'sources')
check('verified rotation adds the new certificate', s['current'] == [B, C] and s['lineage'] == [A, B, C] and s['original'] == A)
for name, chain in (('unverified link', [(A, False), (B, False)]), ('unrelated', [(D, True)]), ('no lineage', [])):
    try:
        bl.pin_check(pin, v(C, chain), 'sources')
        check(name + ' refused', False)
    except bl.Drop:
        pass
s, note = bl.pin_check({'current': [A], 'original': A, 'lineage': None}, v(B, [(A, True)]), 'sources')
check('first rotation of a never-rotated app', s['current'] == [A, B] and s['lineage'] == [A, B])
s, note = bl.pin_check(pin, v(C, [(A, False), (B, True)]), 'sources')
check('a rotation from the current certificate behind an unverified (DSA) original', s['current'] == [B, C] and s['lineage'] == [A, B, C])
s, note = bl.pin_check({'current': [B, C], 'original': A, 'lineage': [A, B, C]}, v(D, [(A, True), (B, True), (C, True)]), 'sources')
check('a second rotation extends the lineage', s['current'] == [B, C, D] and s['lineage'] == [A, B, C, D])
# security review M1: a fork from the retired original (current [B], original A, lineage [A, B]; X signed with A→X)
for name, signer, chain in (('a fork from the retired original', C, [(A, True)]),
                            ('a lineage that leaves the pinned one', C, [(A, True), (D, True)]),
                            ('a lineage without the original', C, [(B, True)]),
                            ('an unverified link from the current certificate', C, [(A, True), (B, False)])):
    try:
        bl.pin_check(pin, v(signer, chain), 'sources')
        check(name + ' refused', False)
    except bl.Drop:
        pass
try:
    bl.pin_check({'current': [B, C], 'original': A, 'lineage': [A, B, C]}, v(D, [(A, True), (B, True)]), 'sources')
    check('a fork from an older current certificate refused', False)
except bl.Drop:
    pass

helper = os.path.join(ROOT, 'build', 'lordos-bridge-fdroid')
fx = os.path.join(ROOT, 'store', 'tests', 'fixtures', 'vapks')
n = 0
for line in open(os.path.join(fx, 'expected.txt')):
    f, kind, _ = line.rstrip('\n').split('\t', 2)
    if kind != 'ok':
        continue
    with open(os.path.join(fx, f), 'rb') as fh:
        out = subprocess.run([helper, '--apk-verify'], stdin=fh, capture_output=True).stdout.decode()
    try:
        r = bl.vparse(out)
        check(f + ' read', r['package'] == 'org.example.verified')
        n += 1
    except bl.Drop as x:
        check('%s read: %s' % (f, x), False)
check('every accepted fixture read', n >= 13)
for bad in ('P\torg.a.b\t1\t%s\t21\t\nA\t\n' % A, 'P\torg.a.b\t1\t%s\t21\t%s\nA\t\nE\tverified\t2\t0103\n' % (A, B)):
    try:
        bl.vparse(bad)
        check('bad output refused', False)
    except bl.Drop:
        pass

src = json.load(open(os.path.join(HERE, 'sources.json')))['entries']
for e in src:
    try:
        bl.check_static(e)
    except bl.Drop as x:
        check('%s static: %s' % (e['id'], x), False)
e = json.loads(json.dumps(src[0]))
e['summary'].pop('fil')
try:
    bl.check_static(e)
    check('a missing language refused', False)
except bl.Drop:
    pass
e = json.loads(json.dumps(src[0]))
e['name'] = 'Sig‮nal'
try:
    bl.check_static(e)
    check('a bidi control refused', False)
except bl.Drop:
    pass
# the characters lord-server's text_ok refuses (security review L4), in a name, a vendor and a summary; neighbours pass
for cp in (0x85, 0x9f, 0x061c, 0x200e, 0x202e, 0x2066, 0x2028, 0x2029, 0x200b, 0x200c, 0x200d, 0x2060, 0x2064, 0xfeff,
           0xfff9, 0xfffb, 0xe0000, 0xe0001, 0xe007f, 0x115f, 0x3164):
    for field in ('name', 'vendor', 'summary'):
        e = json.loads(json.dumps(src[0]))
        if field == 'summary':
            e['summary']['pt'] = 'Um' + chr(cp) + 'app'
        else:
            e[field] = 'Sig' + chr(cp) + 'nal'
        try:
            bl.check_static(e)
            check('U+%04X in %s refused' % (cp, field), False)
        except bl.Drop:
            pass
for cp in (0x2027, 0x202f, 0x200a, 0x2070, 0xfffc, 0xe0080, 0x3165, 0xf1):
    check('U+%04X accepted' % cp, bl.text_ok('Sig' + chr(cp) + 'nal', 80))

# the list's sdk is the one whose signer the helper reads (apk.h APK_SDK): Android 17 (37) since 2026-12-14; a list for
# Android 16 (36, frozen) names the certificates that SDK binds and is refused by --check
import re, tempfile
sdk_h = re.search(r'#define APK_SDK +([0-9]+)', open(os.path.join(ROOT, 'store', 'fdroid', 'apk.h')).read())
check('build-list SDK %d equals apk.h APK_SDK %s' % (bl.SDK, sdk_h and sdk_h.group(1)), sdk_h and int(sdk_h.group(1)) == bl.SDK == 37)
committed = os.path.join(ROOT, 'docs', 'proto', 'commercial', 'commercial-amd64.json')
doc = json.load(open(committed))
check('the committed list says sdk %s' % doc.get('sdk'), doc.get('sdk') == bl.SDK)
for other in (36, 38):
    d2 = dict(doc, sdk=other)
    with tempfile.NamedTemporaryFile('w', suffix='.json', delete=False) as t:
        json.dump(d2, t, ensure_ascii=False, indent=1)
    try:
        bl.check_list(t.name)
        check('a list for sdk %d refused' % other, False)
    except SystemExit as x:
        check('a list for sdk %d refused for its sdk' % other, 'sdk' in str(x))
    finally:
        os.unlink(t.name)
print('commercial selftest: %d failed' % fails)
sys.exit(1 if fails else 0)
