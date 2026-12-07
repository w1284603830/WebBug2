# Disassemble FF2 XBE at a VA. usage: dis.py xbe va [count]
import sys, struct, capstone
d = open(sys.argv[1], 'rb').read()
base = struct.unpack_from('<I', d, 0x104)[0]; ns, sh = struct.unpack_from('<II', d, 0x11C)
secs = []
for i in range(ns):
    fl, va, vs, ra, rs, na = struct.unpack_from('<6I', d, sh - base + 0x38 * i); secs.append((va, vs, ra, rs))
def off(va):
    for sva, vs, ra, rs in secs:
        if sva <= va < sva + rs: return ra + va - sva
va = int(sys.argv[2], 16); n = int(sys.argv[3]) if len(sys.argv) > 3 else 40
md = capstone.Cs(capstone.CS_ARCH_X86, capstone.CS_MODE_32)
o = off(va)
for i, ins in enumerate(md.disasm(d[o:o + 16 * n], va)):
    if i >= n: break
    print('%08x  %-24s %s %s' % (ins.address, ins.bytes.hex(), ins.mnemonic, ins.op_str))
