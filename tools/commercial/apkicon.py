"""apkicon.py — the launcher icon of an APK as a small, clean PNG for the signed commercial list (decision C9 / question
9 of docs/proto/store-commercial-design.md: "a small icon extracted from the APK into the signed list").

  icon(apk_path, size=96) -> (png bytes, note)   or (None, why)

How: the manifest's <application android:icon> (else android:roundIcon) resource id, resolved through resources.arsc
(resource paths are often obfuscated, so never by file name) over every configuration. A bitmap (PNG / WebP) of the
highest density wins. If there is none (only an adaptive icon), the adaptive icon's background and foreground layers
are resolved the same way (a bitmap, a colour, or a vector drawable rendered with rsvg-convert from a minimal
VectorDrawable → SVG translation), composited, cropped to the 72 dp the launcher shows of the 108 dp layers, and masked
to a rounded square. The result is always re-encoded from pixels (never the vendor's bytes): RGBA, size × size,
palette-quantised, at most MAX_BYTES.

The APK is untrusted: run under python3 -I, from outside its directory; sizes are capped (entries, pixels)."""
import io, math, re, struct, subprocess, tempfile, zipfile

from PIL import Image, ImageDraw

MAX_BYTES = 16384
ENTRY_MAX = 32 << 20
ARSC_MAX = 128 << 20
PIXELS_MAX = 4096 * 4096
Image.MAX_IMAGE_PIXELS = PIXELS_MAX

A_ICON, A_ROUND = 0x01010002, 0x0101052c
A_DRAWABLE = 0x01010199
A_VW, A_VH, A_W, A_H = 0x01010402, 0x01010403, 0x01010155, 0x01010159
A_PATHDATA, A_FILLCOLOR, A_STROKECOLOR, A_STROKEWIDTH = 0x01010405, 0x01010404, 0x01010406, 0x01010407
A_FILLALPHA, A_STROKEALPHA, A_FILLTYPE, A_ALPHA = 0x010104cc, 0x010104cb, 0x0101051e, 0x0101031f
A_ROT, A_PX, A_PY, A_SX, A_SY, A_TX, A_TY = 0x01010326, 0x010101b5, 0x010101b6, 0x01010324, 0x01010325, 0x0101045a, 0x0101045b
G_ANGLE, G_TYPE, G_SX, G_SY, G_EX, G_EY = 0x010101a0, 0x010101a1, 0x01010510, 0x01010511, 0x01010512, 0x01010513
G_START, G_END, G_CENTER, G_ICOLOR, G_IOFFSET = 0x0101019d, 0x0101019e, 0x0101020b, 0x010101a5, 0x01010514
T_REF, T_ATTR, T_STRING, T_FLOAT, T_DIMEN, T_INTDEC, T_INTHEX, T_BOOL = 0x01, 0x02, 0x03, 0x04, 0x05, 0x10, 0x11, 0x12
T_COLOR = (0x1c, 0x1d, 0x1e, 0x1f)


class Bad(Exception):
    pass


def u16(b, o): return struct.unpack_from('<H', b, o)[0]
def u32(b, o): return struct.unpack_from('<I', b, o)[0]


def strpool(b, o):
    """a ResStringPool chunk at o → list of str"""
    hs, sz = u16(b, o + 2), u32(b, o + 4)
    cnt, flags, sstart = u32(b, o + 8), u32(b, o + 16), u32(b, o + 20)
    if cnt > 1 << 20 or o + hs + 4 * cnt > o + sz:
        raise Bad('string pool')
    utf8 = flags & 0x100
    out = []
    for i in range(cnt):
        q = o + sstart + u32(b, o + hs + 4 * i)
        if q >= o + sz:
            out.append('')
            continue
        if utf8:
            n = b[q]; q += 2 if n & 0x80 else 1
            n = b[q]
            if n & 0x80:
                n = ((n & 0x7f) << 8) | b[q + 1]; q += 2
            else:
                q += 1
            out.append(b[q:q + n].decode('utf-8', 'replace'))
        else:
            n = u16(b, q); q += 2
            if n & 0x8000:
                n = ((n & 0x7fff) << 16) | u16(b, q); q += 2
            out.append(b[q:q + 2 * n].decode('utf-16le', 'replace'))
    return out


def axml(b):
    """binary XML → list of (depth, element name, {resid or name: (type, data, raw string)})"""
    if len(b) < 8 or u16(b, 0) != 3:
        raise Bad('not binary XML')
    strings, rmap, out, depth, o = [], [], [], 0, u16(b, 2)
    end = min(len(b), u32(b, 4))
    while o + 8 <= end:
        t, hs, sz = u16(b, o), u16(b, o + 2), u32(b, o + 4)
        if sz < 8 or o + sz > end:
            break
        if t == 0x0001:
            strings = strpool(b, o)
        elif t == 0x0180:
            rmap = [u32(b, o + hs + 4 * i) for i in range((sz - hs) // 4)]
        elif t == 0x0102:
            name = u32(b, o + 16 + 4)
            ast, asz, acnt = u16(b, o + 16 + 8), u16(b, o + 16 + 10), u16(b, o + 16 + 12)
            attrs = {}
            for i in range(min(acnt, 256)):
                a = o + 16 + ast + i * asz
                an, araw = u32(b, a + 4), u32(b, a + 8)
                at, ad = b[a + 15], u32(b, a + 16)
                key = rmap[an] if an < len(rmap) and rmap[an] else (strings[an] if an < len(strings) else an)
                attrs[key] = (at, ad, strings[araw] if araw < len(strings) else None)
            out.append((depth, strings[name] if name < len(strings) else '', attrs))
            depth += 1
        elif t == 0x0103:
            depth -= 1
        o += sz
    return out


class Arsc:
    """resources.arsc → resolve(resid) = [(density, sdk, (type, data))] for every configuration"""

    def __init__(self, b):
        self.b, self.values, self.vals = b, [], {}
        if u16(b, 0) != 2:
            raise Bad('not a resource table')
        o, end = u16(b, 2), len(b)
        while o + 8 <= end:
            t, sz = u16(b, o), u32(b, o + 4)
            if sz < 8 or o + sz > end:
                break
            if t == 0x0001:
                self.values = strpool(b, o)
            elif t == 0x0200:
                self.package(o, sz)
            o += sz

    def package(self, po, psz):
        b = self.b
        pid, hs = u32(b, po + 8), u16(b, po + 2)
        o = po + hs
        while o + 8 <= po + psz:
            t, chs, sz = u16(b, o), u16(b, o + 2), u32(b, o + 4)
            if sz < 8 or o + sz > po + psz:
                break
            if t == 0x0201:
                self.typechunk(pid, o, chs, sz)
            o += sz

    def typechunk(self, pid, o, hs, sz):
        b = self.b
        tid, flags, count, estart = b[o + 8], b[o + 9], u32(b, o + 12), u32(b, o + 16)
        c = o + 20
        density, sdk = u16(b, c + 14), u16(b, c + 24)
        sparse, off16 = flags & 1, flags & 2
        idx = o + hs
        offs = []
        if sparse:
            for i in range(count):
                e = u32(b, idx + 4 * i)
                offs.append((e & 0xffff, (e >> 16) * 4))
        elif off16:
            for i in range(count):
                v = u16(b, idx + 2 * i)
                if v != 0xffff:
                    offs.append((i, v * 4))
        else:
            for i in range(count):
                v = u32(b, idx + 4 * i)
                if v != 0xffffffff:
                    offs.append((i, v))
        for ei, eo in offs:
            p = o + estart + eo
            if p + 8 > o + sz:
                continue
            esize, eflags = u16(b, p), u16(b, p + 2)
            if eflags & 0x0008:                       # compact: key u16 in size, type in flags' high byte, data inline
                val = (eflags >> 8, u32(b, p + 4))
            elif eflags & 0x0001:                     # a map (style, array): not an icon
                continue
            else:
                v = p + esize
                if v + 8 > o + sz:
                    continue
                val = (b[v + 3], u32(b, v + 4))
            rid = (pid << 24) | (tid << 16) | ei
            self.vals.setdefault(rid, []).append((density, sdk, val))

    def resolve(self, rid, depth=0):
        """every (density, sdk, (type, data)) of rid, references followed (at most 8 deep)"""
        out = []
        for d, s, (t, v) in self.vals.get(rid, []):
            if t == T_REF and depth < 8:
                out += [(d if d else d2, max(s, s2), val) for d2, s2, val in self.resolve(v, depth + 1)]
            else:
                out.append((d, s, (t, v)))
        return out

    def string(self, i):
        return self.values[i] if i < len(self.values) else None


def zread(z, name, cap=ENTRY_MAX):
    try:
        info = z.getinfo(name)
    except KeyError:
        raise Bad('no %s' % name)
    if info.file_size > cap:
        raise Bad('%s too large' % name)
    return z.read(info)


def density_rank(d):
    if d in (0xfffe, 0xffff):                         # anydpi / nodpi
        return 10000
    return d or 160


def is_bitmap(z, path):
    """a PNG or WebP by its first bytes (resource paths may have no extension)"""
    if not path or path.endswith('.xml'):
        return False
    try:
        with z.open(path) as f:
            h = f.read(12)
    except (KeyError, OSError, zipfile.BadZipFile):
        return False
    return h[:8] == b'\x89PNG\r\n\x1a\n' or (h[:4] == b'RIFF' and h[8:12] == b'WEBP')


def bitmaps(z, arsc, cands):
    return sorted([(density_rank(d), arsc.string(v)) for d, _, (t, v) in cands if t == T_STRING and
                   is_bitmap(z, arsc.string(v))], reverse=True)


def load_bitmap(z, path):
    im = Image.open(io.BytesIO(zread(z, path)))
    if im.width * im.height > PIXELS_MAX or im.width > 4096 or im.height > 4096:
        raise Bad('bitmap too large')
    im.load()
    return im.convert('RGBA')


def argb(v):
    return ((v >> 16) & 255, (v >> 8) & 255, v & 255, (v >> 24) & 255)


def fnum(t, d):
    if t == T_FLOAT:
        return struct.unpack('<f', struct.pack('<I', d))[0]
    if t == T_DIMEN:                                  # complex: mantissa << 8 | radix << 4 | unit
        mant = (d & 0xffffff00) - (1 << 32 if d & 0x80000000 else 0)
        return mant * (1.0 / (1 << 8), 1.0 / (1 << 15), 1.0 / (1 << 23), 1.0 / (1 << 31))[(d >> 4) & 3] * (1 << 8) / 256
    if t in (T_INTDEC, T_INTHEX):
        return float(d)
    raise Bad('not a number')


FRAMEWORK_COLORS = {0x0106000b: 0xffffffff, 0x0106000c: 0xff000000, 0x0106000d: 0x00000000}   # android.R.color white, black, transparent


def color_of(arsc, t, d):
    if t in T_COLOR:
        return argb(d)
    if t == T_REF and d in FRAMEWORK_COLORS:
        return argb(FRAMEWORK_COLORS[d])
    if t == T_REF:
        for _, _, (t2, d2) in arsc.resolve(d):
            if t2 in T_COLOR:
                return argb(d2)
    return None


def gradient_svg(z, arsc, rid, gid):
    """a fill colour that is a <gradient> resource → an SVG linearGradient element (id gid), or Bad (radial, sweep)"""
    xs = [arsc.string(v) for _, _, (t, v) in arsc.resolve(rid) if t == T_STRING and (arsc.string(v) or '').endswith('.xml')]
    if not xs:
        raise Bad('an unresolvable fill')
    ev = axml(zread(z, xs[0]))
    if not ev or ev[0][1] != 'gradient':
        raise Bad('a fill that is neither a colour nor a gradient')
    g = ev[0][2]
    if G_TYPE in g and g[G_TYPE][1] != 0:
        raise Bad('a radial or sweep gradient')
    num = lambda k: fnum(*g[k][:2]) if k in g else 0.0
    stops = []
    for depth, name, at in ev[1:]:
        if depth == 1 and name == 'item' and G_ICOLOR in at:
            c = color_of(arsc, *at[G_ICOLOR][:2])
            if not c:
                raise Bad('a gradient stop colour')
            stops.append((fnum(*at[G_IOFFSET][:2]) if G_IOFFSET in at else 0.0, c))
    if not stops:
        cs = [color_of(arsc, *g[k][:2]) if k in g else None for k in (G_START, G_CENTER, G_END)]
        if not cs[0] or not cs[2]:
            raise Bad('a gradient without colours')
        stops = [(0.0, cs[0])] + ([(0.5, cs[1])] if cs[1] else []) + [(1.0, cs[2])]
    st = ''.join('<stop offset="%g" stop-color="rgb(%d,%d,%d)" stop-opacity="%g"/>' % (o, c[0], c[1], c[2], c[3] / 255)
                 for o, c in stops)
    return ('<linearGradient id="%s" gradientUnits="userSpaceOnUse" x1="%g" y1="%g" x2="%g" y2="%g">%s</linearGradient>'
            % (gid, num(G_SX), num(G_SY), num(G_EX), num(G_EY), st))


def vector_png(z, arsc, path, px):
    """a binary VectorDrawable (or an animated-vector's drawable, unanimated) → PNG px × px: paths with solid or
    linear-gradient fills and strokes, groups with transforms; anything else → Bad"""
    ev = axml(zread(z, path))
    if ev and ev[0][1] == 'animated-vector' and A_DRAWABLE in ev[0][2] and ev[0][2][A_DRAWABLE][0] == T_REF:
        xs = [arsc.string(v) for _, _, (t, v) in arsc.resolve(ev[0][2][A_DRAWABLE][1])
              if t == T_STRING and (arsc.string(v) or '').endswith('.xml')]
        ev = axml(zread(z, xs[0])) if xs else None
    if not ev or ev[0][1] != 'vector':
        raise Bad('not a vector')
    root = ev[0][2]
    vw, vh = fnum(*root[A_VW][:2]), fnum(*root[A_VH][:2])
    if not (0 < vw < 10000 and 0 < vh < 10000):
        raise Bad('viewport')
    svg = ['<svg xmlns="http://www.w3.org/2000/svg" width="%d" height="%d" viewBox="0 0 %g %g">' % (px, px, vw, vh)]
    stack = [0]
    npaths = 0
    for depth, name, at in ev[1:]:
        while len(stack) > 1 and depth <= stack[-1]:
            svg.append('</g>')
            stack.pop()
        if name == 'group':
            g = lambda k, dflt: fnum(*at[k][:2]) if k in at else dflt
            tx, ty, sx, sy, rot, pxv, pyv = g(A_TX, 0), g(A_TY, 0), g(A_SX, 1), g(A_SY, 1), g(A_ROT, 0), g(A_PX, 0), g(A_PY, 0)
            svg.append('<g transform="translate(%g %g) translate(%g %g) rotate(%g) scale(%g %g) translate(%g %g)">'
                       % (tx, ty, pxv, pyv, rot, sx, sy, -pxv, -pyv))
            stack.append(depth)
        elif name == 'path':
            if A_PATHDATA not in at or at[A_PATHDATA][2] is None:
                raise Bad('path without data')
            d = at[A_PATHDATA][2]
            if not re.fullmatch(r'[0-9MmLlHhVvCcSsQqTtAaZzEe.,+\- \n\t]{1,65536}', d):
                raise Bad('odd path data')
            fill = color_of(arsc, *at[A_FILLCOLOR][:2]) if A_FILLCOLOR in at else None
            stroke = color_of(arsc, *at[A_STROKECOLOR][:2]) if A_STROKECOLOR in at else None
            grad = None
            if A_FILLCOLOR in at and fill is None:
                if at[A_FILLCOLOR][0] != T_REF:
                    raise Bad('an unresolvable fill')
                grad = 'g%d' % npaths
                svg.append('<defs>%s</defs>' % gradient_svg(z, arsc, at[A_FILLCOLOR][1], grad))
            fa = fnum(*at[A_FILLALPHA][:2]) if A_FILLALPHA in at else 1.0
            sa = fnum(*at[A_STROKEALPHA][:2]) if A_STROKEALPHA in at else 1.0
            sw = fnum(*at[A_STROKEWIDTH][:2]) if A_STROKEWIDTH in at else 0.0
            rule = 'evenodd' if A_FILLTYPE in at and at[A_FILLTYPE][1] == 1 else 'nonzero'
            f = 'none' if not fill else 'rgb(%d,%d,%d)" fill-opacity="%g' % (fill[0], fill[1], fill[2], fill[3] / 255 * fa)
            if grad:
                f = 'url(#%s)" fill-opacity="%g' % (grad, fa)
            s = 'none' if not stroke or sw <= 0 else 'rgb(%d,%d,%d)" stroke-opacity="%g" stroke-width="%g' % (
                stroke[0], stroke[1], stroke[2], stroke[3] / 255 * sa, sw)
            svg.append('<path d="%s" fill="%s" stroke="%s" fill-rule="%s"/>' % (d, f, s, rule))
            npaths += 1
        elif name in ('clip-path',):
            raise Bad('clip-path')
    svg += ['</g>'] * (len(stack) - 1) + ['</svg>']
    if not npaths:
        raise Bad('no paths')
    with tempfile.TemporaryDirectory() as t:
        src = t + '/v.svg'
        open(src, 'w').write(''.join(svg))
        r = subprocess.run(['rsvg-convert', '-w', str(px), '-h', str(px), src], capture_output=True, timeout=30)
        if r.returncode:
            raise Bad('rsvg-convert failed')
        return Image.open(io.BytesIO(r.stdout)).convert('RGBA')


def layer(z, arsc, at, px):
    """an adaptive icon layer (its android:drawable) → RGBA px × px"""
    if A_DRAWABLE not in at:
        raise Bad('a layer without a drawable')
    t, d, _ = at[A_DRAWABLE]
    c = color_of(arsc, t, d)
    if c:
        return Image.new('RGBA', (px, px), c)
    if t != T_REF:
        raise Bad('layer value')
    cands = arsc.resolve(d)
    bms = bitmaps(z, arsc, cands)
    if bms:
        return load_bitmap(z, bms[0][1]).resize((px, px), Image.LANCZOS)
    cols = [argb(v) for _, _, (tt, v) in cands if tt in T_COLOR]
    if cols:
        return Image.new('RGBA', (px, px), cols[0])
    xs = [arsc.string(v) for _, _, (tt, v) in cands if tt == T_STRING and (arsc.string(v) or '').endswith('.xml')]
    for x in xs:
        return vector_png(z, arsc, x, px)
    raise Bad('layer unresolved')


def adaptive(z, arsc, path, size):
    ev = axml(zread(z, path))
    if not ev or ev[0][1] != 'adaptive-icon':
        raise Bad('not an adaptive icon (%s)' % (ev[0][1] if ev else 'empty'))
    big = size * 3 // 2 * 2                            # render the 108 dp layers at 3 × size, crop the middle 72 dp
    img = Image.new('RGBA', (big, big), (0, 0, 0, 0))
    got = 0
    for depth, name, at in ev:
        if depth == 1 and name in ('background', 'foreground'):
            img.alpha_composite(layer(z, arsc, at, big))
            got += 1
    if not got:
        raise Bad('adaptive icon without layers')
    m = big * 18 // 108
    img = img.crop((m, m, big - m, big - m))
    mask = Image.new('L', img.size, 0)
    ImageDraw.Draw(mask).rounded_rectangle((0, 0, img.width - 1, img.height - 1), radius=img.width * 0.22, fill=255)
    img.putalpha(Image.composite(img.getchannel('A'), mask, mask))
    return img


def encode(img, size):
    img = img.convert('RGBA').resize((size, size), Image.LANCZOS)
    for colors in (256, 128, 64, 32):
        q = img.quantize(colors=colors, method=Image.Quantize.FASTOCTREE)
        buf = io.BytesIO()
        q.save(buf, 'PNG', optimize=True)
        if len(buf.getvalue()) <= MAX_BYTES:
            return buf.getvalue(), colors
    raise Bad('over %d bytes even at 32 colours' % MAX_BYTES)


def icon(path, size=96):
    try:
        z = zipfile.ZipFile(path)
        man = axml(zread(z, 'AndroidManifest.xml'))
        app = [at for depth, name, at in man if depth == 1 and name == 'application']
        if not app:
            raise Bad('no <application>')
        arsc = Arsc(zread(z, 'resources.arsc', ARSC_MAX))
        notes = []
        for key in (A_ICON, A_ROUND):
            if key not in app[0] or app[0][key][0] != T_REF:
                continue
            cands = arsc.resolve(app[0][key][1])
            bms = bitmaps(z, arsc, cands)
            if bms:
                png, colors = encode(load_bitmap(z, bms[0][1]), size)
                return png, 'bitmap %s (density %d), %d colours' % (bms[0][1], bms[0][0], colors)
            for d, s, (t, v) in cands:
                p = arsc.string(v) if t == T_STRING else None
                if p and p.endswith('.xml'):
                    try:
                        png, colors = encode(adaptive(z, arsc, p, size), size)
                        return png, 'adaptive icon %s rendered, %d colours' % (p, colors)
                    except Bad as e:
                        notes.append('%s: %s' % (p, e))
        return None, 'no usable icon (%s)' % ('; '.join(notes) or 'no icon resource')
    except (Bad, KeyError, struct.error, IndexError, zipfile.BadZipFile, OSError, ValueError) as e:
        return None, 'icon not extracted: %s' % e


if __name__ == '__main__':
    import sys
    png, note = icon(sys.argv[1])
    print(note, len(png) if png else 0)
    if png and len(sys.argv) > 2:
        open(sys.argv[2], 'wb').write(png)
