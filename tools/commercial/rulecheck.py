"""rulecheck.py: the latest-version rule's closed regex dialect (store-commercial-design.md 2.1).

  dialect_ok(pattern) -> None or the reason it is refused
  apply(pattern, body, cap1=None) -> list of captures (pattern's {{1}} replaced by cap1, escaped)
  CLI: rulecheck.py FILE REGEX [CAP1]  prints the first capture

Dialect: literals; backslash + one of . ( ) [ ] { } ? ^ $ / - ; [classes] of literals and ranges; {n} or {m,n} with
n <= 64; ?; exactly one capture (...); (?:...); \\1; ^ and $; the placeholder {{1}} (step 2 only). No unescaped . * + |,
no lookaround, no other escape; at most 400 bytes. The capture must match [A-Za-z0-9._()+-]{1,80}."""
import re, sys

CAPTURE = re.compile(r'[A-Za-z0-9._()+-]{1,80}')

def dialect_ok(p):
    if len(p.encode()) > 400: return 'over 400 bytes'
    q = p.replace('{{1}}', '')
    i, groups, n = 0, 0, len(q)
    while i < n:
        c = q[i]
        if c == '\\':
            if i + 1 >= n or q[i + 1] not in '.()[]{}?^$/-1': return 'escape \\%s' % q[i + 1:i + 2]
            i += 2; continue
        if c in '.*+|': return 'unescaped %s' % c
        if c == '[':
            j = i + 1
            while j < n and q[j] != ']':
                if q[j] == '\\': j += 1
                j += 1
            if j >= n: return 'unclosed class'
            i = j + 1; continue
        if c == '{':
            m = re.match(r'\{([0-9]{1,2})(?:,([0-9]{1,2}))?\}', q[i:])
            if not m: return 'bad repeat at %d' % i
            lo, hi = int(m.group(1)), int(m.group(2) or m.group(1))
            if hi > 64 or lo > hi: return 'repeat {%d,%d}' % (lo, hi)
            i += m.end(); continue
        if c == '}': return 'stray }'
        if c == '(':
            if q.startswith('(?:', i): i += 3; continue
            if q.startswith('(?', i): return 'group (?'
            groups += 1
        i += 1
    if groups != 1: return '%d capture groups (exactly one)' % groups
    return None

def apply(p, body, cap1=None):
    why = dialect_ok(p)
    if why: raise ValueError('outside the dialect: ' + why)
    if '{{1}}' in p:
        if cap1 is None: raise ValueError('{{1}} without a step-1 capture')
        p = p.replace('{{1}}', re.escape(cap1))
    out = [x.decode() for x in re.compile(p.encode()).findall(body)]
    for x in out:
        if not CAPTURE.fullmatch(x): raise ValueError('capture outside the charset: %r' % x)
    return out

if __name__ == '__main__':
    m = apply(sys.argv[2], open(sys.argv[1], 'rb').read(), sys.argv[3] if len(sys.argv) > 3 else None)
    print('first:', m[0] if m else None, '| distinct:', sorted(set(m))[:6], 'count', len(m))
