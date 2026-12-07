# List call sites of a target VA in .text. usage: callers.py xbe target [max]
import sys, struct, capstone
d = open(sys.argv[1], 'rb').read(); tgt = int(sys.argv[2], 16); mx = int(sys.argv[3]) if len(sys.argv) > 3 else 20
base = struct.unpack_from('<I', d, 0x104)[0]; ns, sh = struct.unpack_from('<II', d, 0x11C)
hits = []
for i in range(ns):
    fl, va, vs, ra, rs, na = struct.unpack_from('<6I', d, sh - base + 0x38 * i)
    if not fl & 4: continue
    blob = d[ra:ra + rs]
    for j in range(len(blob) - 5):
        if blob[j] in (0xE8, 0xE9):
            if va + j + 5 + struct.unpack_from('<i', blob, j + 1)[0] == tgt: hits.append(va + j)
print(len(hits), 'call sites:', ' '.join('%08x' % h for h in hits[:mx]))
