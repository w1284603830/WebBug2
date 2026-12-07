# Every instruction in .text that references one of the given addresses, with the start of its function (the nearest
# preceding run of int3 padding). usage: refs_all.py xbe addr [addr...]
import struct
import sys

import capstone

d = open(sys.argv[1], 'rb').read()
want = {int(a, 16) for a in sys.argv[2:]}
base = struct.unpack_from('<I', d, 0x104)[0]
ns, sh = struct.unpack_from('<II', d, 0x11C)
md = capstone.Cs(capstone.CS_ARCH_X86, capstone.CS_MODE_32)
md.skipdata = True
for i in range(ns):
    fl, va, vs, ra, rs, na = struct.unpack_from('<6I', d, sh - base + 0x38 * i)
    if d[na - base:d.index(b'\0', na - base)] != b'.text':
        continue
    blob = d[ra:ra + rs]
    for a, size, mn, ops in md.disasm_lite(blob, va):
        hit = [w for w in want if ('0x%x' % w) in ops]
        if not hit:
            continue
        o = a - va
        while o > 1 and not (blob[o - 1] == 0xCC and blob[o - 2] == 0xCC):
            o -= 1
        print('%08x  fn %08x  %s %s' % (a, va + o, mn, ops))
