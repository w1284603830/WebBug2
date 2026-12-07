# Where the XBE stores given 32-bit float/int constants in its data sections, and how many instructions in the code
# sections reference each such address (absolute memory operand or immediate push/mov of the address).
# usage: const_refs.py xbe [value ...]   values like 0.0333333 (float), i:30 (int32); default: frame-rate suspects
import re
import struct
import sys
from collections import defaultdict

import capstone

d = open(sys.argv[1], 'rb').read()
base = struct.unpack_from('<I', d, 0x104)[0]
ns, sh = struct.unpack_from('<II', d, 0x11C)
secs = []
for i in range(ns):
    fl, va, vs, ra, rs, na = struct.unpack_from('<6I', d, sh - base + 0x38 * i)
    secs.append((d[na - base:d.index(b'\0', na - base)].decode(), fl, va, vs, ra, rs))

want = sys.argv[2:] or ['0.0333333', '0.0166667', '30', '60', '0.0333', '29.97', '59.94', 'i:30', 'i:60', '0.5', '2']
targets = {}
for w in want:
    if w.startswith('i:'):
        targets[struct.pack('<i', int(w[2:]))] = w
    else:
        targets[struct.pack('<f', float(w))] = w
# floats within float32 rounding of 1/30 and 1/60 as other compilers write them
for v in (1 / 30, 1 / 60):
    b = struct.pack('<f', v)
    targets.setdefault(b, repr(v))

where = defaultdict(list)  # address -> label
for name, fl, va, vs, ra, rs in secs:
    if fl & 4 and name not in ('.data',):
        continue
    blob = d[ra:ra + rs]
    for key, label in targets.items():
        for m in re.finditer(re.escape(key), blob):
            if m.start() % 4 == 0:
                where[va + m.start()].append(label)

md = capstone.Cs(capstone.CS_ARCH_X86, capstone.CS_MODE_32)
md.skipdata = True
refs = defaultdict(list)
addr_set = set(where)
for name, fl, va, vs, ra, rs in secs:
    if not fl & 4 or name == '.data':
        continue
    blob = d[ra:ra + rs]
    for a, size, mn, ops in md.disasm_lite(blob, va):
        for h in re.findall(r'0x[0-9a-f]+', ops):
            v = int(h, 16)
            if v in addr_set:
                refs[v].append((a, mn, ops, name))
by_label = defaultdict(list)
for a, labels in where.items():
    by_label[labels[0]].append(a)
for label in want + [repr(1 / 30), repr(1 / 60)]:
    if label not in by_label:
        continue
    addrs = sorted(by_label[label])
    used = [(a, len(refs[a])) for a in addrs if refs[a]]
    print('%-22s %4d copies in data, %3d referenced by code: %s' % (label, len(addrs), len(used),
          ', '.join('0x%x(%d)' % u for u in sorted(used, key=lambda u: -u[1])[:8])))
