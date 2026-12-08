"""rulecheck.py FILE REGEX: apply a latest-version rule's regex (closed dialect, one capture) to FILE; print the first
capture. Dialect (store-commercial-design.md): literals, escaped metacharacters, [classes], {m,n} bounded repeats, ?,
one capture (...), (?:...) groups, \\1, ^ and $; no unescaped . * + |, no lookaround, no other escapes."""
import re, sys
pat = sys.argv[2]
bad = re.search(r'(?<!\\)[.*+|]|\(\?[^:]|\\[^.()\[\]{}?^$/\-1]', pat)
assert not bad, 'outside the dialect: %r' % bad.group(0)
r = re.compile(pat.encode())
assert r.groups == 1, 'one capture group'
m = [x.decode() for x in r.findall(open(sys.argv[1], 'rb').read())]
assert all(re.fullmatch(r'[A-Za-z0-9._()+-]{1,80}', x) for x in m), 'capture outside [A-Za-z0-9._()+-]{1,80}'
print('first:', m[0] if m else None, '| distinct:', sorted(set(m))[:6], 'count', len(m))
