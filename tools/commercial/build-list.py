#!/usr/bin/env python3
"""build-list.py — builds the Store's signed "Comerciales" list (docs/proto/store-commercial-design.md §2) from
tools/commercial/sources.json, re-verifying every entry against the vendor's server first. The output is UNSIGNED: the
release key holder signs it with tools/commercial/sign.sh.

  python3 -I tools/commercial/build-list.py --check <list.json>      (what sign.sh runs first)
  tools/commercial/run-sandboxed.sh --out <new empty dir> [--prev <last published list>] [--sequence N] [--only id,id]

run-sandboxed.sh runs this file twice, each time in bubblewrap (security review L6: the vendors' APKs are untrusted and
the build machine may hold the release key): --fetch-only (the network phase: rules and downloads into a scratch
directory; nothing in an APK is read) and --decode-only (no network, no $HOME, the fetched files and the sources read
only, a new output directory: the helper's verification, the pin, the icon decoded with PIL and rsvg-convert, the
list written). --decode-only refuses to run where it sees a network interface other than loopback. sign.sh refuses to
run inside either sandbox or under this tool; sign the list afterwards, from a shell of your own.

Why here (tools/commercial/, not docs/proto/commercial-tools/): this is the release tool that makes a published,
signed artifact, kept and run every time the list changes; docs/proto/commercial-tools/ holds the 2026-12-08 research
scripts that produced the draft and its evidence, left as they were.

Per entry, in order (any failure drops the entry and is reported; nothing is guessed):
 1. the static fields: id, one-line texts without control, bidi or invisible characters (lord-server's text_ok set), a
    summary in every Store language (LANGS, the LordOS assets/locales set), the package grammar, an exact https host, a printable path, the
    latest-version rule (1-2 steps, the closed regex dialect, rulecheck.py); a github.com rule step only on the pinned
    repo's releases/latest, releases/expanded_assets/{{1}} or releases.atom of a redirect: "github" entry (other rule
    hosts are taken as written in sources.json: choosing them is the curator's review, not checked here);
 2. the rule run exactly as stored (no redirect followed; for "location" the 3xx Location header), {{1}} / {{2}}
    substituted percent-encoded, the capture checked against [A-Za-z0-9._()+-]{1,80};
 3. the APK downloaded from the built URL (no redirect, except exactly one from github.com to the two GitHub asset
    hosts for a redirect: "github" entry) into a fresh directory under --scratch;
 4. the bridge's sandboxed reader, build/lordos-bridge-fdroid --apk-verify (full v2/v3/v3.1 signature and content
    digest verification, proof-of-rotation, ABIs), its output read with the same grammar as apk_vparse;
 5. the pin: the APK's SDK-37 signer (the one Android 17 binds) must be one of sources' signer.current, or (a rotation newer than the sources)
    its proof-of-rotation must start with the pinned lineage and every link from that lineage's last certificate (a
    current one; with lineage null, from a current certificate) up to it must have verified — a rotation never forks
    from the retired original — then the new certificate is added to current and the lineage, never replacing the
    original. Pins are never taken
    from a download (pin on first use happened when the sources were written, 2026-12-08, recorded in signer.basis).
    The same rule holds against --prev, the last published list: a rebuild can never swap a signer;
 6. package = the entry's, versionCode >= the sources' floor and >= --prev's floor, minSdk <= 37, x86_64 among the ABIs
    or no native code, size <= 2 GiB; max_size = 2 × today's size rounded up to a power of two (at least 1 MiB);
 7. the icon (apkicon.py): decoded from the APK's resources and re-encoded as a 96 × 96 palette PNG <= 16 KiB, base64;
    null with a note when it can't be made.
Steps 1-3 are --fetch-only's, 4-7 --decode-only's (which checks the APK's size and SHA-256 against the fetch record
and the URL against the entry first). The APKs stay in the wrapper's scratch directory until it ends (it deletes
them). Writes the list (deterministic bytes: fixed key order, indent 1, UTF-8) and <out>.report.json (review data never
published: versions seen, sizes, SHA-256s, hops, icon and pin notes, trademark citations status). Downloaded pages and
APKs are untrusted data: this runs under python3 -I, the pages are only matched by the closed regex dialect, and the
APKs are opened only in the decode sandbox."""
import argparse, base64, datetime, hashlib, json, os, re, shutil, subprocess, sys, urllib.parse
from concurrent.futures import ThreadPoolExecutor

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.normpath(os.path.join(HERE, '..', '..'))
sys.path.insert(0, HERE)
import apkicon, rulecheck

LANGS = ('ar az bg bn ca de el en es fa fi fil fr hi hu id it ja ko lt ms nl pl pt ro ru sv sw th tr uk ur vi '
         'zh-Hans zh-Hant').split()
UA = 'Mozilla/5.0 (X11; Linux x86_64)'
GH, GH_ASSET = 'github.com', ('release-assets.githubusercontent.com', 'objects.githubusercontent.com')
# SDK: our Android image's (LineageOS 24.0, Android 17: ro.build.version.sdk=37); lists for 36 (Android 16, frozen)
# were never published
SDK, ARCH, ABI = 37, 'amd64', 'x86_64'
APK_MAX, PAGE_MAX, LIST_MAX = 2 << 30, 1 << 20, 256 << 10
ID_RE = re.compile(r'[a-z][a-z0-9]{0,23}')
HOST_RE = re.compile(r'(?=.{1,253}$)([a-z0-9]([a-z0-9-]{0,61}[a-z0-9])?\.)+[a-z]{2,63}')
PATH_RE = re.compile(r'/[A-Za-z0-9._~!$&\'()*+,;=:@%/{}?-]{0,1023}')
PKG_RE = re.compile(r'[A-Za-z][A-Za-z0-9_]*(\.[A-Za-z][A-Za-z0-9_]*)+')
HEX64 = re.compile(r'[0-9a-f]{64}')
# what lord-server's text_ok refuses (server/src/droidstore/acomm.c): C0, DEL, C1, the bidi marks, overrides and
# isolates (and U+061C), and the invisible or line-breaking characters (line/paragraph separators, zero-width space and
# joiners, word joiner and invisible operators, BOM, interlinear annotation, tags, Hangul fillers)
BAD_CHARS = re.compile('[\x00-\x1f\x7f-\x9f\u061c\u200e\u200f\u202a-\u202e\u2066-\u2069'
                       '\u2028\u2029\u200b-\u200d\u2060-\u2064\ufeff\ufff9-\ufffb\U000e0000-\U000e007f\u115f\u3164]')
ABIS = ('arm64-v8a', 'armeabi-v7a', 'armeabi', 'x86_64', 'x86', 'riscv64', 'mips', 'mips64')


class Drop(Exception):
    pass


def text_ok(s, n):
    return isinstance(s, str) and 0 < len(s) <= n and not BAD_CHARS.search(s) and s == s.strip()


def check_static(e):
    if not ID_RE.fullmatch(e['id']):
        raise Drop('id')
    for k in ('name', 'vendor'):
        if not text_ok(e[k], 80):
            raise Drop(k)
    if e['trademark_owner'] is not None:
        ts = e.get('trademark_source')
        if not text_ok(e['trademark_owner'], 80) or not ts:
            raise Drop('trademark owner without a citation')
        if not text_ok(ts['quote'], 400) or not re.fullmatch(r'https://[\x21-\x7e]{1,300}', ts['url']) or \
                (ts['named'] is not None and not text_ok(ts['named'], 400)):
            raise Drop('trademark citation: quotes of 1-400 plain characters on one line, an https URL')
        if e['trademark_owner'] not in ts['quote'] + '\n' + (ts['named'] or ''):
            raise Drop('the trademark owner is named neither in the quote nor in the sentence naming the party')
    if set(e['summary']) != set(LANGS):
        raise Drop('summary languages: missing %s, extra %s' % (sorted(set(LANGS) - set(e['summary'])),
                                                                sorted(set(e['summary']) - set(LANGS))))
    for lang, t in e['summary'].items():
        if not text_ok(t, 160):
            raise Drop('summary %s' % lang)
    if not PKG_RE.fullmatch(e['package']) or len(e['package']) > 255:
        raise Drop('package')
    sg = e['signer']
    if not (1 <= len(sg['current']) <= 4) or not all(HEX64.fullmatch(c) for c in sg['current'] + [sg['original']]):
        raise Drop('signer')
    if sg['lineage'] is not None and (sg['lineage'][0] != sg['original'] or sg['lineage'][-1] not in sg['current']):
        raise Drop('signer lineage')
    if sg['lineage'] is None and sg['original'] != sg['current'][0]:
        raise Drop('signer original without a lineage')
    dl = e['download']
    if not HOST_RE.fullmatch(dl['host']) or not PATH_RE.fullmatch(dl['path']) or '..' in dl['path']:
        raise Drop('download host or path')
    if dl['redirect'] not in (None, 'github'):
        raise Drop('download redirect')
    repo = None
    if dl['redirect'] == 'github':
        m = re.fullmatch(r'/([A-Za-z0-9_.-]+)/([A-Za-z0-9_.-]+)/releases/download/.+', dl['path'])
        if dl['host'] != GH or not m:
            raise Drop('a github redirect outside a release download of a pinned repository')
        repo = '/%s/%s/' % m.groups()
    lt = e['latest']
    if lt['kind'] == 'rule':
        if not 1 <= len(lt['steps']) <= 2:
            raise Drop('rule steps')
        for i, st in enumerate(lt['steps']):
            why = rulecheck.dialect_ok(st['regex'])
            if why or (i == 0 and '{{1}}' in st['regex'] + st['path']):
                raise Drop('rule step %d: %s' % (i + 1, why or '{{1}} in step 1'))
            if st['source'] not in ('body', 'location') or not (0 < st['max'] <= PAGE_MAX):
                raise Drop('rule step %d source or max' % (i + 1))
            if not HOST_RE.fullmatch(st['host']) or not PATH_RE.fullmatch(st['path']) or '..' in st['path']:
                raise Drop('rule step %d host or path' % (i + 1))
            if st['host'] == GH:
                ok = repo and (st['path'] in (repo + 'releases/latest', repo + 'releases.atom') or
                               st['path'] == repo + 'releases/expanded_assets/{{1}}')
                if not ok:
                    raise Drop('rule step %d: a github.com page outside the pinned repository' % (i + 1))
        if re.search(r'\{\{2\}\}', dl['path']) and len(lt['steps']) != 2:
            raise Drop('{{2}} without a second step')
    elif lt['kind'] != 'fixed' or '{{' in dl['path']:
        raise Drop('latest kind')
    if e['gms'] not in ('none', 'push', 'required') or not text_ok(e['gms_reason'], 400):
        raise Drop('gms')


def curl(url, out, maxb, head=False):
    """one request, no redirect followed → (status, headers dict)"""
    hf = out + '.h'
    args = ['curl', '-sS', '--proto', '=https', '--max-time', '1800', '-A', UA, '-D', hf, '-o', out, '-w', '%{http_code}']
    args += ['-I'] if head else ['--max-filesize', str(maxb)]
    r = subprocess.run(args + [url], capture_output=True, text=True)
    code = int(r.stdout.strip() or 0)
    h = {}
    if os.path.exists(hf):
        for line in open(hf, 'rb').read().decode('latin-1').split('\r\n'):
            if ':' in line:
                k, v = line.split(':', 1)
                h[k.strip().lower()] = v.strip()
        os.unlink(hf)
    return code, h


def sub(t, caps):
    for i, c in enumerate(caps, 1):
        t = t.replace('{{%d}}' % i, urllib.parse.quote(c, safe="()+-._~!$&'*,;=:@"))
    return t


def run_rule(e, work):
    caps, hops = [], []
    for i, st in enumerate(e['latest'].get('steps', [])):
        url = 'https://%s%s' % (st['host'], sub(st['path'], caps))
        page = os.path.join(work, 'page%d' % i)
        code, h = curl(url, page, st['max'])
        hops.append('%d %s' % (code, url))
        if st['source'] == 'body':
            if code != 200:
                raise Drop('rule step %d: HTTP %d' % (i + 1, code))
            body = open(page, 'rb').read()
            if len(body) > st['max']:
                raise Drop('rule step %d: page over its max' % (i + 1))
        else:
            if code not in (301, 302, 303, 307, 308) or 'location' not in h:
                raise Drop('rule step %d: HTTP %d, no Location' % (i + 1, code))
            body = h['location'].encode('latin-1')
        if os.path.exists(page):
            os.unlink(page)
        m = rulecheck.apply(st['regex'], body, caps[0] if caps else None)
        if not m:
            raise Drop('rule step %d: no match' % (i + 1))
        caps.append(m[0])
    return caps, hops


def download(e, caps, work):
    dl = e['download']
    url = 'https://%s%s' % (dl['host'], sub(dl['path'], caps))
    apk = os.path.join(work, 'app.apk')
    code, h = curl(url, apk, APK_MAX)
    hops = ['%d %s' % (code, url)]
    if dl['redirect'] == 'github' and code == 302:
        loc = urllib.parse.urlsplit(h.get('location', ''))
        if loc.scheme != 'https' or loc.hostname not in GH_ASSET or loc.port not in (None, 443):
            raise Drop('github redirect to %s' % loc.hostname)
        if os.path.exists(apk):
            os.unlink(apk)
        code, h = curl(h['location'], apk, APK_MAX)
        hops.append('%d https://%s%s' % (code, loc.hostname, loc.path))
    if code != 200:
        raise Drop('download HTTP %d' % code)
    return apk, url, hops


def vparse(out):
    """the --apk-verify output, read with apk_vparse's grammar (store/fdroid/apk.h) → dict"""
    lines = out.split('\n')
    if not out.endswith('\n') or len(out) > 4096:
        raise Drop('verify output shape')
    lines = lines[:-1]
    p = lines[0].split('\t')
    if len(p) != 6 or p[0] != 'P' or not PKG_RE.fullmatch(p[1]) or not re.fullmatch(r'0|[1-9][0-9]{0,18}', p[2]) or \
            not HEX64.fullmatch(p[3]) or not re.fullmatch(r'-1|[1-9][0-9]{0,2}', p[4]):
        raise Drop('verify P line')
    lin = p[5].split(',') if p[5] else []
    chain, i = [], 1
    while i < len(lines) and lines[i].startswith('L\t'):
        f = lines[i].split('\t')
        if len(f) != 4 or f[1] != str(len(chain)) or not HEX64.fullmatch(f[2]) or f[3] not in '01' or len(f[3]) != 1:
            raise Drop('verify L line')
        chain.append((f[2], f[3] == '1'))
        i += 1
    flags = [v for _, v in chain]
    if flags != sorted(flags) or [c for c, v in chain if v] != lin or p[3] in [c for c, _ in chain]:
        raise Drop('verify lineage')
    if i + 2 != len(lines) or not lines[i].startswith('A\t'):
        raise Drop('verify A line')
    abis = lines[i][2:].split(',') if lines[i][2:] else []
    if any(a not in ABIS for a in abis) or abis != sorted(abis, key=ABIS.index) or len(set(abis)) != len(abis):
        raise Drop('verify ABIs')
    m = re.fullmatch(r'E\tverified\t(31|3|2)\t(0103|0104)', lines[i + 1])
    if not m:
        raise Drop('verify E line')
    return {'package': p[1], 'version_code': int(p[2]), 'signer': p[3], 'min_sdk': int(p[4]), 'chain': chain,
            'abis': abis, 'scheme': {'31': 'v3.1', '3': 'v3', '2': 'v2'}[m.group(1)], 'alg': m.group(2)}


def pin_check(signer, v, what):
    """the APK's signer against a pinned signer block → (new signer block, note) or Drop. Past a signer in current, a
    rotation must extend the block's lineage: the APK's chain starts with the whole lineage (compared by identity: an
    unverified DSA original is fine there) and every link from its last certificate, a current one, up to the signer
    verified; with lineage null (the original then current), every link from a current certificate. Never a fork from
    the retired original (with current [B], original A, lineage [A, B], a key X with a verified A→X is refused) or from
    an unrelated certificate (lord-server's ac_decide, the same rule)."""
    cur = list(signer['current'])
    if v['signer'] in cur:
        return dict(signer), 'pinned signer'
    chain = v['chain']
    certs = [c for c, _ in chain]
    lineage = signer['lineage']
    if lineage:
        if lineage[-1] not in cur or lineage[0] != signer['original']:
            raise Drop('the %s lineage is not [original, …, a current certificate]' % what)
        n = len(lineage)
        if len(chain) < n or certs[:n] != lineage or not chain[n - 1][1]:
            raise Drop('signer %s… is not the %s pin and its lineage does not extend the pinned one from its current '
                       'certificate with links that all verified' % (v['signer'][:16], what))
        anchor, at = lineage[-1], n - 1
    else:
        if signer['original'] not in cur:
            raise Drop('the %s original is not current and there is no lineage' % what)
        hits = [i for i, (c, ok) in enumerate(chain) if ok and c in cur]
        if not hits:
            raise Drop('signer %s… is not the %s pin and no verified lineage reaches it from a current certificate'
                       % (v['signer'][:16], what))
        at = hits[0]
        anchor, lineage = certs[at], [signer['original']]
        if anchor != signer['original']:
            raise Drop('a rotation from %s…, a current certificate other than the original, with no %s lineage: write '
                       'the lineage in the sources first' % (anchor[:16], what))
    if len(cur) >= 4:
        raise Drop('a rotation past four current certificates')
    # the new lineage: the pinned one, then what the APK's chain adds after the certificate it extends from
    new = dict(signer, current=cur + [v['signer']], lineage=lineage + certs[at + 1:] + [v['signer']])
    return new, 'ROTATION: %s… added to current through a verified lineage from %s…' % (v['signer'][:16], anchor[:16])


def cap(n):
    c = 1 << 20
    while c < 2 * n:
        c <<= 1
    return min(c, APK_MAX)


def sha256_file(path):
    h = hashlib.sha256()
    with open(path, 'rb') as f:
        for blk in iter(lambda: f.read(1 << 20), b''):
            h.update(blk)
    return h.hexdigest()


def fetch_entry(e, args):
    """the network phase for one entry: the rule run and the APK downloaded into <scratch>/<id>/app.apk; nothing in the
    APK is read (no zip, no image, no helper) → the fetch record"""
    work = os.path.join(args.scratch, e['id'])
    os.makedirs(work)
    rep = {'id': e['id']}
    try:
        check_static(e)
        caps, hops = run_rule(e, work)
        apk, url, dhops = download(e, caps, work)
        size = os.path.getsize(apk)
        if size > APK_MAX:
            raise Drop('over 2 GiB')
        for f in os.listdir(work):
            if f != 'app.apk':
                os.unlink(os.path.join(work, f))
        rep.update({'ok': True, 'captures': caps, 'url': url, 'hops': hops + dhops, 'size': size, 'sha256': sha256_file(apk)})
    except Drop as x:
        rep.update({'ok': False, 'why': str(x)})
    except (OSError, ValueError, KeyError, subprocess.SubprocessError, UnicodeDecodeError) as x:
        rep.update({'ok': False, 'why': 'error: %s' % x})
    if not rep['ok']:
        shutil.rmtree(work, ignore_errors=True)
    return rep


def fetched_ok(f, ids):
    """a fetch record from the network phase, read as untrusted data → the record, or Drop"""
    if not isinstance(f, dict) or f.get('id') not in ids or not isinstance(f.get('ok'), bool):
        raise Drop('fetch record shape')
    if not f['ok']:
        raise Drop('fetch: %s' % str(f.get('why', '?'))[:300])
    caps, hops = f.get('captures'), f.get('hops')
    if not isinstance(caps, list) or len(caps) > 2 or not all(isinstance(c, str) and re.fullmatch(r'[A-Za-z0-9._()+-]{1,80}', c) for c in caps) \
            or not isinstance(hops, list) or len(hops) > 4 or not all(isinstance(h, str) and len(h) < 2100 for h in hops) \
            or not isinstance(f.get('url'), str) or len(f['url']) > 2100 or not isinstance(f.get('size'), int) \
            or not 0 < f['size'] <= APK_MAX or not isinstance(f.get('sha256'), str) or not HEX64.fullmatch(f['sha256']):
        raise Drop('fetch record fields')
    return f


def decode_entry(e, prev, f, args):
    """the decode phase for one entry (no network): the fetched APK checked against its fetch record, verified by the
    bridge's sandboxed reader, pinned, its icon decoded → (list entry, report) or (None, report)"""
    rep = {'id': e['id']}
    try:
        check_static(e)
        f = fetched_ok(f, {e['id']})
        caps, url, hops = f['captures'], f['url'], f['hops']
        if url != 'https://%s%s' % (e['download']['host'], sub(e['download']['path'], caps)):
            raise Drop('fetch record URL is not the one the entry builds')
        apk = os.path.join(args.fetched, e['id'], 'app.apk')
        size = os.path.getsize(apk)
        if size != f['size'] or size > APK_MAX:
            raise Drop('APK size is not the fetched one')
        sha = sha256_file(apk)
        if sha != f['sha256']:
            raise Drop('APK SHA-256 is not the fetched one')
        with open(apk, 'rb') as fh:
            r = subprocess.run([args.helper, '--apk-verify'], stdin=fh, capture_output=True, timeout=600)
        if r.returncode:
            raise Drop('--apk-verify refused: %s' % r.stderr.decode('utf-8', 'replace').strip())
        v = vparse(r.stdout.decode('ascii'))
        if v['package'] != e['package']:
            raise Drop('package %s' % v['package'])
        signer, note = pin_check(e['signer'], v, 'sources')
        if prev:
            signer2, note2 = pin_check(prev['signer'], v, 'previous list')
            if note2.startswith('ROTATION') and not note.startswith('ROTATION'):
                note += '; ' + note2
        floor = max(e['version_code_floor'], prev['version_code_floor'] if prev else 0)
        if v['version_code'] < floor:
            raise Drop('versionCode %d below the floor %d' % (v['version_code'], floor))
        if v['min_sdk'] > SDK:
            raise Drop('minSdk %d' % v['min_sdk'])
        if v['abis'] and ABI not in v['abis']:
            raise Drop('no %s code (%s)' % (ABI, ','.join(v['abis'])))
        png, inote = apkicon.icon(apk, 96)
        out = {
            'id': e['id'], 'name': e['name'], 'vendor': e['vendor'],
            'trademark_owner': e['trademark_owner'],
            'trademark_source': {'url': e['trademark_source']['url'], 'quote': e['trademark_source']['quote'],
                                 'named': e['trademark_source']['named']} if e['trademark_owner'] else None,
            'summary': {k: e['summary'][k] for k in LANGS},
            'package': e['package'],
            'signer': {'current': signer['current'], 'original': signer['original'], 'lineage': signer['lineage']},
            'download': {'host': e['download']['host'], 'path': e['download']['path'], 'redirect': e['download']['redirect']},
            'latest': e['latest'],
            'version_code_floor': v['version_code'],
            'max_size': cap(size),
            'gms': e['gms'], 'gms_reason': e['gms_reason'],
            'icon': base64.b64encode(png).decode() if png else None,
        }
        rep.update({'ok': True, 'captures': caps, 'url': url, 'hops': hops, 'size': size, 'sha256': sha,
                    'version_code': v['version_code'], 'min_sdk': v['min_sdk'], 'abis': v['abis'], 'scheme': v['scheme'],
                    'alg': v['alg'], 'signer': v['signer'], 'chain': v['chain'], 'pin': note,
                    'pin_basis': e['signer'].get('basis'), 'icon': inote, 'icon_bytes': len(png) if png else 0,
                    'trademark': ('owner cited: %s' % e['trademark_source']['url']) if e['trademark_owner'] else
                    ('no trademark line; vendor cited: %s' % e['vendor_source']['url'] if e.get('vendor_source') else
                     'no trademark line; nothing cited')})
        return out, rep
    except Drop as x:
        rep.update({'ok': False, 'why': str(x)})
        return None, rep
    except (OSError, ValueError, KeyError, subprocess.SubprocessError, UnicodeDecodeError) as x:
        rep.update({'ok': False, 'why': 'error: %s' % x})
        return None, rep


def no_network():
    """True when this process sees no network interface but loopback (the decode sandbox: bwrap --unshare-net)"""
    try:
        lines = open('/proc/net/dev').read().split('\n')[2:]
    except OSError:
        return False
    return [l.split(':')[0].strip() for l in lines if ':' in l] == ['lo']


KEYS = ['id', 'name', 'vendor', 'trademark_owner', 'trademark_source', 'summary', 'package', 'signer', 'download', 'latest',
        'version_code_floor', 'max_size', 'gms', 'gms_reason', 'icon']


def check_list(path):
    """--check: a built list, as the signer sees it before signing → 0, or exits with why"""
    data = open(path, 'rb').read()
    doc = json.loads(data)
    errs = []
    if len(data) > LIST_MAX:
        errs.append('%d bytes, over the %d-byte fetch cap' % (len(data), LIST_MAX))
    if list(doc) != ['format', 'kind', 'arch', 'sdk', 'sequence', 'updated', 'expires', 'entries', 'revoked']:
        errs.append('top-level keys %s' % list(doc))
    if doc.get('format') != 1 or doc.get('kind') != 'lordos-android-commercial' or doc.get('arch') != ARCH or doc.get('sdk') != SDK:
        errs.append('format / kind / arch / sdk')
    if not isinstance(doc.get('sequence'), int) or doc['sequence'] < 1:
        errs.append('sequence')
    if not doc['entries'] or len(doc['entries']) > 128:
        errs.append('entry count')
    ids, pkgs = set(), set()
    for e in doc['entries']:
        try:
            if list(e) != KEYS:
                raise Drop('keys %s' % list(e))
            check_static(e)
            if e['id'] in ids or e['package'] in pkgs:
                raise Drop('repeated id or package')
            ids.add(e['id'])
            pkgs.add(e['package'])
            if e['trademark_owner'] and list(e['trademark_source']) != ['url', 'quote', 'named']:
                raise Drop('trademark citation keys')
            if not (1 << 20 <= e['max_size'] <= APK_MAX) or e['version_code_floor'] < 0:
                raise Drop('max_size or floor')
            if e['icon'] is not None:
                png = base64.b64decode(e['icon'], validate=True)
                if len(png) > apkicon.MAX_BYTES or png[:8] != b'\x89PNG\r\n\x1a\n' or png[16:24] != bytes([0, 0, 0, 96, 0, 0, 0, 96]):
                    raise Drop('icon')
        except (Drop, KeyError, TypeError, ValueError) as x:
            errs.append('%s: %s' % (e.get('id'), x))
    if errs:
        sys.exit('refused:\n  ' + '\n  '.join(errs))
    print('%s: %d entries, sequence %d, %d bytes: ok' % (path, len(doc['entries']), doc['sequence'], len(data)))
    return 0


def main():
    if len(sys.argv) == 3 and sys.argv[1] == '--check':
        return check_list(sys.argv[2])
    ap = argparse.ArgumentParser()
    mode = ap.add_mutually_exclusive_group(required=True)
    mode.add_argument('--fetch-only', action='store_true', help='the network phase (run-sandboxed.sh runs it)')
    mode.add_argument('--decode-only', action='store_true', help='the decode phase, no network (run-sandboxed.sh)')
    ap.add_argument('--sources', default=os.path.join(HERE, 'sources.json'))
    ap.add_argument('--out', default=os.path.join(ROOT, 'docs', 'proto', 'commercial', 'commercial-amd64.json'))
    ap.add_argument('--scratch', help='--fetch-only: an existing empty directory for the APKs and fetch.json')
    ap.add_argument('--fetched', help='--decode-only: the --fetch-only scratch directory (read only)')
    ap.add_argument('--prev')
    ap.add_argument('--helper', default=os.path.join(ROOT, 'build', 'lordos-bridge-fdroid'))
    ap.add_argument('--sequence', type=int)
    ap.add_argument('--date', default=datetime.datetime.now(datetime.timezone.utc).strftime('%Y-%m-%d'))
    ap.add_argument('--only')
    ap.add_argument('--jobs', type=int, default=4)
    args = ap.parse_args()
    src = json.load(open(args.sources))['entries']
    ids = [e['id'] for e in src]
    if len(set(ids)) != len(ids) or len({e['package'] for e in src}) != len(src) or len(src) > 128:
        sys.exit('ids or packages repeat, or over 128 entries')
    if args.only:
        src = [e for e in src if e['id'] in args.only.split(',')]
    if args.fetch_only:
        if not args.scratch or not os.path.isdir(args.scratch) or os.listdir(args.scratch):
            sys.exit('--scratch must be an existing empty directory')
        with ThreadPoolExecutor(max_workers=args.jobs) as ex:
            reps = list(ex.map(lambda e: fetch_entry(e, args), src))
        for r in reps:
            print('%-15s %s' % (r['id'], ('fetched %d bytes' % r['size']) if r['ok'] else 'DROPPED: ' + r['why']))
        open(os.path.join(args.scratch, 'fetch.json'), 'w').write(json.dumps({'date': args.date, 'entries': reps}, indent=1) + '\n')
        return 0 if all(r['ok'] for r in reps) else 1
    # the decode phase reads the vendors' APKs (zip, resources, images, rsvg-convert): only without a network, which
    # run-sandboxed.sh gives it (no $HOME, read-only inputs, an empty output directory)
    if not no_network():
        sys.exit('--decode-only reads untrusted APKs: run it through tools/commercial/run-sandboxed.sh (no network here)')
    if not os.access(args.helper, os.X_OK):
        sys.exit('no %s: build it first (make build/lordos-bridge-fdroid)' % args.helper)
    if not args.fetched or not os.path.isdir(args.fetched):
        sys.exit('--fetched must be the --fetch-only directory')
    fetch = json.load(open(os.path.join(args.fetched, 'fetch.json')))
    fmap = {}
    for f in fetch.get('entries', []) if isinstance(fetch, dict) else []:
        if isinstance(f, dict) and f.get('id') in ids and f['id'] not in fmap:
            fmap[f['id']] = f
    prev, prevmap = None, {}
    if args.prev:
        prev = json.load(open(args.prev))
        if prev.get('kind') != 'lordos-android-commercial' or prev.get('arch') != ARCH:
            sys.exit('--prev is not an %s commercial list' % ARCH)
        prevmap = {e['id']: e for e in prev['entries']}
    seq = args.sequence if args.sequence is not None else (prev['sequence'] + 1 if prev else 1)
    if prev and seq <= prev['sequence']:
        sys.exit('sequence %d is not above the previous %d' % (seq, prev['sequence']))
    with ThreadPoolExecutor(max_workers=args.jobs) as ex:
        res = list(ex.map(lambda e: decode_entry(e, prevmap.get(e['id']), fmap.get(e['id'], {'id': e['id'], 'ok': False, 'why': 'not fetched'}), args), src))
    entries = [o for o, _ in res if o]
    report = [r for _, r in res]
    day = datetime.date.fromisoformat(args.date)
    doc = {'format': 1, 'kind': 'lordos-android-commercial', 'arch': ARCH, 'sdk': SDK, 'sequence': seq,
           'updated': day.isoformat() + 'T00:00:00Z', 'expires': (day + datetime.timedelta(days=90)).isoformat() + 'T00:00:00Z',
           'entries': entries, 'revoked': []}
    data = (json.dumps(doc, indent=1, ensure_ascii=False) + '\n').encode()
    os.makedirs(os.path.dirname(args.out), exist_ok=True)
    for r in report:
        print('%-15s %s' % (r['id'], ('ok  %s %s %s; icon: %s' % (r['scheme'], r['version_code'], r['pin'], r['icon'])) if r['ok']
                            else 'DROPPED: ' + r['why']))
    print('%d of %d entries, list %d bytes (cap %d)' % (len(entries), len(src), len(data), LIST_MAX))
    rep = {'built': args.date, 'sequence': seq, 'list_bytes': len(data), 'list_cap': LIST_MAX, 'entries': report}
    open(args.out + '.report.json', 'w').write(json.dumps(rep, indent=1, ensure_ascii=False) + '\n')
    open(args.out, 'wb').write(data)
    if len(data) > LIST_MAX:
        print('WARNING: the list is over the %d-byte fetch cap of design §3 (FQ_ACOMM "list")' % LIST_MAX)
        return 3
    return 0 if len(entries) == len(src) else 1


if __name__ == '__main__':
    sys.exit(main())
