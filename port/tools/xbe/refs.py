# Find instructions in code sections referencing an address range. usage: refs.py xbe lo hi [sections...]
import sys, struct, re, collections, capstone
d = open(sys.argv[1], 'rb').read()
lo, hi = int(sys.argv[2], 16), int(sys.argv[3], 16)
want = sys.argv[4:] or ['.text']
base = struct.unpack_from('<I', d, 0x104)[0]; ns, sh = struct.unpack_from('<II', d, 0x11C)
md = capstone.Cs(capstone.CS_ARCH_X86, capstone.CS_MODE_32); md.skipdata = True
hexre = re.compile(r'0x[0-9a-f]+')
cnt = collections.Counter(); ex = collections.defaultdict(list)
for i in range(ns):
    fl, va, vs, ra, rs, na = struct.unpack_from('<6I', d, sh - base + 0x38 * i)
    name = d[na - base:d.index(b'\0', na - base)].decode()
    if name not in want: continue
    for a, size, mn, ops in md.disasm_lite(d[ra:ra + rs], va):
        for m in hexre.findall(ops):
            t = int(m, 16)
            if lo <= t < hi:
                cnt[t] += 1
                if len(ex[t]) < 3: ex[t].append('%08x %s %s' % (a, mn, ops))
for t in sorted(cnt): print('%08x %4d  %s' % (t, cnt[t], ' | '.join(ex[t])))
