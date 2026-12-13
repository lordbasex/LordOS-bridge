#!/usr/bin/env python3
"""apkinfo.py APK -> JSON: package, versionCode, minSdk, ABIs, v2/v3/v3.1 signers (signature + content digest
verified), v3 proof-of-rotation lineage (each link verified), the certificate Android 16 (SDK 36) binds, GMS hints.
Untrusted input: run with python3 -I, from outside the APK's directory."""
import hashlib, json, struct, sys, zipfile
from cryptography import x509
from cryptography.hazmat.primitives import hashes
from cryptography.hazmat.primitives.asymmetric import padding, ec, rsa, dsa

V2, V3, V31 = 0x7109871a, 0xf05368c0, 0x1b93ad61
LINEAGE = 0x3ba06f8c
SDK = 36

def lp(b, o):
    n = struct.unpack_from('<I', b, o)[0]
    if o + 4 + n > len(b): raise ValueError('length past end')
    return b[o + 4:o + 4 + n], o + 4 + n

def lplist(b):
    out, o = [], 0
    while o < len(b):
        x, o = lp(b, o); out.append(x)
    return out

ALG = {0x0101: ('pss', hashes.SHA256(), 'sha256'), 0x0102: ('pss', hashes.SHA512(), 'sha512'),
       0x0103: ('pkcs1', hashes.SHA256(), 'sha256'), 0x0104: ('pkcs1', hashes.SHA512(), 'sha512'),
       0x0201: ('ec', hashes.SHA256(), 'sha256'), 0x0202: ('ec', hashes.SHA512(), 'sha512'),
       0x0301: ('dsa', hashes.SHA256(), 'sha256'),
       0x0421: ('pkcs1', hashes.SHA256(), 'verity'), 0x0423: ('ec', hashes.SHA256(), 'verity'),
       0x0425: ('dsa', hashes.SHA256(), 'verity')}

def verify(pub, alg, sig, data):
    kind, h, _ = ALG[alg]
    if kind == 'pss': pub.verify(sig, data, padding.PSS(padding.MGF1(h), h.digest_size), h)
    elif kind == 'pkcs1': pub.verify(sig, data, padding.PKCS1v15(), h)
    elif kind == 'ec': pub.verify(sig, data, ec.ECDSA(h))
    else: pub.verify(sig, data, h)

def keydesc(pub):
    if isinstance(pub, rsa.RSAPublicKey): return 'RSA-%d' % pub.key_size
    if isinstance(pub, ec.EllipticCurvePublicKey): return 'EC-' + pub.curve.name
    if isinstance(pub, dsa.DSAPublicKey): return 'DSA-%d' % pub.key_size
    return type(pub).__name__

def certinfo(der):
    c = x509.load_der_x509_certificate(der)
    return {'sha256': hashlib.sha256(der).hexdigest(), 'subject': c.subject.rfc4514_string(), 'key': keydesc(c.public_key()),
            'notBefore': c.not_valid_before_utc.strftime('%Y-%m-%d')}, c

def chunked(sections, hname):
    top = []
    for s in sections:
        for i in range(0, len(s), 1 << 20):
            ch = s[i:i + (1 << 20)]
            top.append(hashlib.new(hname, b'\xa5' + struct.pack('<I', len(ch)) + ch).digest())
    return hashlib.new(hname, b'\x5a' + struct.pack('<I', len(top)) + b''.join(top)).digest()

def lineage(val):
    ver = struct.unpack_from('<I', val, 0)[0]
    nodes, o, last, lastalg = [], 4, None, 0
    while o < len(val):
        node, o = lp(val, o)
        sd, p = lp(node, 0)
        flags, salg = struct.unpack_from('<II', node, p); p += 8
        sig, p = lp(node, p)
        der, q = lp(sd, 0)
        signed_alg = struct.unpack_from('<I', sd, q)[0]
        info, c = certinfo(der)
        if last is not None:
            verify(last.public_key(), lastalg, sig, sd)     # raises on a broken link
            if signed_alg != lastalg: raise ValueError('lineage algorithm mismatch')
        info['flags'] = flags; info['link_sigalg'] = hex(lastalg) if last is not None else None; info['next_sigalg'] = hex(salg)
        nodes.append(info)
        last, lastalg = c, salg
    return {'version': ver, 'nodes': nodes, 'links_verified': True}

def scheme(val, v3, digests_cache, sections):
    signers = []
    for s in lplist(lp(val, 0)[0]):
        sd, o = lp(s, 0)
        mn = mx = None
        if v3: mn, mx = struct.unpack_from('<II', s, o); o += 8
        sigs, o = lp(s, o); pk, o = lp(s, o)
        dg, p = lp(sd, 0); certs, p = lp(sd, p)
        if v3: p += 8
        attrs, p = lp(sd, p)
        certl = lplist(certs)
        info, c = certinfo(certl[0])
        pub = c.public_key()
        from cryptography.hazmat.primitives import serialization
        if pub.public_bytes(serialization.Encoding.DER, serialization.PublicFormat.SubjectPublicKeyInfo) != pk:
            raise ValueError('public key != certificate key')
        okalg = None
        for x in lplist(sigs):
            alg = struct.unpack_from('<I', x, 0)[0]; sig, _ = lp(x, 4)
            if alg in ALG and ALG[alg][2] != 'verity':
                verify(pub, alg, sig, sd); okalg = alg
        if okalg is None: raise ValueError('no verifiable signature algorithm')
        digest_ok = False
        for x in lplist(dg):
            alg = struct.unpack_from('<I', x, 0)[0]; d, _ = lp(x, 4)
            if alg == okalg:
                hn = ALG[alg][2]
                if hn not in digests_cache: digests_cache[hn] = chunked(sections, hn)
                if digests_cache[hn] != d: raise ValueError('content digest mismatch')
                digest_ok = True
        if not digest_ok: raise ValueError('no content digest for the signature algorithm')
        ent = {'cert': info, 'sigalg': hex(okalg), 'digest_verified': True, 'ncerts': len(certl)}
        if v3: ent['sdk'] = [mn, mx]
        for a in lplist(attrs):
            aid = struct.unpack_from('<I', a, 0)[0]
            ent.setdefault('attrs', []).append(hex(aid))
            if aid == LINEAGE: ent['lineage'] = lineage(a[4:])
        signers.append(ent)
    return signers

def sigblock(path):
    with open(path, 'rb') as f: data = f.read()
    e = data.rfind(b'PK\x05\x06', max(0, len(data) - 65557))
    if e < 0: raise ValueError('no EOCD')
    cdsize, cdoff = struct.unpack_from('<II', data, e + 12)
    out = {}
    if data[cdoff - 16:cdoff] != b'APK Sig Block 42': return out, data
    size = struct.unpack_from('<Q', data, cdoff - 24)[0]
    b = cdoff - size - 8
    eocd = bytearray(data[e:]); struct.pack_into('<I', eocd, 16, b)
    sections = [data[:b], data[cdoff:e], bytes(eocd)]
    p, end, cache = b + 8, cdoff - 24, {}
    while p < end:
        ln, idv = struct.unpack_from('<QI', data, p)
        val = data[p + 12:p + 8 + ln]
        if idv in (V2, V3, V31):
            name = {V2: 'v2', V3: 'v3', V31: 'v3.1'}[idv]
            out[name] = scheme(val, idv != V2, cache, sections)
        else:
            out.setdefault('other_ids', []).append(hex(idv))
        p += 8 + ln
    return out, data

def axml(b):
    strings, resmap, res = [], [], {}
    o = 8
    while o < len(b):
        t, hs, sz = struct.unpack_from('<HHI', b, o)
        if sz < 8: break
        if t == 0x0001:
            cnt, _, flags, sstart, _ = struct.unpack_from('<IIIII', b, o + 8)
            utf8 = flags & 0x100
            offs = struct.unpack_from('<%dI' % cnt, b, o + hs)
            for so in offs:
                q = o + sstart + so
                if utf8:
                    n = b[q]; q += 2 if n & 0x80 else 1
                    n = b[q]; m = n
                    if n & 0x80: m = ((n & 0x7f) << 8) | b[q + 1]; q += 2
                    else: q += 1
                    strings.append(b[q:q + m].decode('utf-8', 'replace'))
                else:
                    n = struct.unpack_from('<H', b, q)[0]; q += 2
                    if n & 0x8000: n = ((n & 0x7fff) << 16) | struct.unpack_from('<H', b, q)[0]; q += 2
                    strings.append(b[q:q + 2 * n].decode('utf-16le', 'replace'))
        elif t == 0x0180:
            resmap = list(struct.unpack_from('<%dI' % ((sz - hs) // 4), b, o + hs))
        elif t == 0x0102:
            name = struct.unpack_from('<i', b, o + 20)[0]
            astart, asize, acount = struct.unpack_from('<HHH', b, o + 24)
            el = strings[name] if 0 <= name < len(strings) else ''
            for i in range(acount):
                a = o + 16 + astart + i * asize
                ans, an, araw, _, _, at, ad = struct.unpack_from('<iiiHBBI', b, a)
                rid = resmap[an] if 0 <= an < len(resmap) else 0
                nm = strings[an] if 0 <= an < len(strings) else ''
                sv = strings[araw] if 0 <= araw < len(strings) else None
                if el == 'manifest' and nm == 'package': res['package'] = sv
                if el == 'manifest' and rid == 0x0101021b: res['versionCode'] = ad if at != 3 else int(sv)
                if el == 'manifest' and rid == 0x0101021c: res['versionName'] = sv if sv is not None else ad
                if el == 'uses-sdk' and rid == 0x0101020c: res['minSdk'] = ad if at != 3 else sv
                if el == 'uses-sdk' and rid == 0x01010270: res['targetSdk'] = ad if at != 3 else sv
        o += sz
    gms = sorted({s for s in strings if any(k in s for k in (
        'com.google.firebase.MESSAGING_EVENT', 'com.google.android.c2dm', 'com.google.android.gms.version',
        'com.google.android.gms.permission', 'com.google.android.gms.auth', 'com.google.android.gms.maps',
        'com.google.android.geo.API_KEY', 'com.google.android.gms.wallet', 'com.google.android.play.core'))})
    return res, gms

def main(path):
    out = {'size': None}
    sig, data = sigblock(path)
    out['size'] = len(data); out['sha256'] = hashlib.sha256(data).hexdigest()
    out['signing'] = sig
    z = zipfile.ZipFile(path)
    abis = sorted({n.split('/')[1] for n in z.namelist() if n.startswith('lib/') and n.count('/') >= 2 and n.endswith('.so')})
    out['abis'] = abis
    out['v1'] = any(n.upper().startswith('META-INF/') and n.upper().endswith(('.RSA', '.EC', '.DSA')) for n in z.namelist())
    mi = z.getinfo('AndroidManifest.xml')
    if mi.file_size > 16 << 20: raise ValueError('manifest too big')
    man, gms = axml(z.read(mi))
    out['manifest'] = man; out['gms_strings'] = gms
    pick = None
    for name in ('v3.1', 'v3'):
        for s in sig.get(name, []):
            if s['sdk'][0] <= SDK <= s['sdk'][1]: pick = (name, s); break
        if pick: break
    if not pick and sig.get('v2'): pick = ('v2', sig['v2'][0])
    if pick:
        out['sdk36_signer'] = {'scheme': pick[0], 'sha256': pick[1]['cert']['sha256'],
                               'lineage': [n['sha256'] for n in pick[1].get('lineage', {}).get('nodes', [])]}
    print(json.dumps(out, indent=1))

if __name__ == '__main__':
    main(sys.argv[1])
