# Every instruction in the XBE's code sections whose mnemonic (or "mnemonic operands" text) matches a regex, with
# the start of its function (the nearest preceding run of int3 padding) and the section.
# usage: find_insn.py xbe REGEX [section ...]     e.g. find_insn.py default.xbe "^rdtsc" .text
import re
import struct
import sys

import capstone

d = open(sys.argv[1], 'rb').read()
pat = re.compile(sys.argv[2])
only = set(sys.argv[3:])
base = struct.unpack_from('<I', d, 0x104)[0]
ns, sh = struct.unpack_from('<II', d, 0x11C)
md = capstone.Cs(capstone.CS_ARCH_X86, capstone.CS_MODE_32)
md.skipdata = True
for i in range(ns):
    fl, va, vs, ra, rs, na = struct.unpack_from('<6I', d, sh - base + 0x38 * i)
    name = d[na - base:d.index(b'\0', na - base)].decode()
    if not fl & 4 or (only and name not in only):
        continue
    blob = d[ra:ra + rs]
    for a, size, mn, ops in md.disasm_lite(blob, va):
        text = mn + (' ' + ops if ops else '')
        if not pat.search(text):
            continue
        o = a - va
        while o > 1 and not (blob[o - 1] == 0xCC and blob[o - 2] == 0xCC):
            o -= 1
        print('%08x  fn %08x  %-8s %s' % (a, va + o, name, text))
