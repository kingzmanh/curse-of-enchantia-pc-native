"""Finds the code addresses the game keeps in jump/call tables and adds the ones not yet
recompiled to tools/extra_mz.txt.  A table is any word array the code indexes with
cs:[reg + base] or [reg + base] and then jumps or calls through.  Entries are read until the
table reaches code one of its own entries points at, or a word that cannot be a code address.
Run after recompmz.py; repeat until it adds nothing."""
import re, glob, struct, os, sys
here = os.path.dirname(os.path.abspath(__file__)); root = os.path.dirname(here)
img = open(os.path.join(root, 'src/gen/image.bin'), 'rb').read()[0x10:]
CODE_END, DS = 0xf310, 0xf310
src = {f: open(f).read() for f in glob.glob(os.path.join(root, 'src/gen/gen_*.c'))}
insn = {}                       # address -> text, from the recompiler's own decode (always aligned)
for t in src.values():
    for a, s in re.findall(r'/\* 1:([0-9a-f]+) ([^*]*)\*/', t): insn[int(a, 16)] = s.strip()
have = set(int(x, 16) for x in re.findall(r'cu_01_([0-9a-f]{4})', open(os.path.join(root, 'src/gen/functab.c')).read()))
addrs = sorted(insn)
tables = set()                  # (segment, base)
for i, a in enumerate(addrs):
    s = insn[a]
    m = re.search(r'word ptr (cs:)?\[(?:bx|si|di|bp)(?: \+ (?:bx|si|di) )?\s*([+-]) (0x[0-9a-f]+)\]', s)
    if not m: continue
    base = int(m.group(3), 16) * (1 if m.group(2) == '+' else -1) & 0xffff
    seg = 'cs' if m.group(1) else 'ds'
    if s.startswith(('jmp', 'call')): tables.add((seg, base)); continue
    r = re.match(r'mov (\w+), word ptr', s)
    if r:                        # loaded into a register that is jumped/called through soon after
        for b in addrs[i + 1:i + 6]:
            if re.match(r'(jmp|call) ' + r.group(1) + r'\b', insn[b]): tables.add((seg, base)); break
new = set()
for seg, base in sorted(tables):
    off = base if seg == 'cs' else DS + base
    vals = []
    for k in range(512):
        p = off + 2 * k
        if p + 2 > len(img) or p in vals or (seg == 'cs' and p >= CODE_END): break
        v = struct.unpack_from('<H', img, p)[0]
        if v == 0 or v == 0xffff: continue
        if v < 0x1a or v >= CODE_END: break
        vals.append(v)
    add = [v for v in vals if v not in have]
    new |= set(add)
    print('%s:%04x  %d entries, %d new' % (seg, base, len(vals), len(add)))
known = set(int(x, 16) for x in open(os.path.join(here, 'extra_mz.txt')).read().split())
out = sorted(new - known)
with open(os.path.join(here, 'extra_mz.txt'), 'a') as f:
    for v in out: f.write('%x\n' % v)
print('added', len(out))
