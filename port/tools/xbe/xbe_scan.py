# -*- coding: utf-8 -*-
"""Read-only survey of Fatal Frame 2's default.xbe for the PC port (run with python -I from outside work/audit).
   usage: genma_scan.py <default.xbe> [--json out.json]
   Prints: sections (flags), TLS directory, fs: accesses by displacement (capstone, per instruction),
   entry points into each SDK library section from outside it (rel32 call/jmp targets, code immediates,
   data dwords), so every way into D3D/DSOUND/XPP/XGRPH can be hooked."""
import sys, struct, json, re, collections

import capstone

LIBS = ('D3D', 'D3DX', 'XGRPH', 'DSOUND', 'XMV', 'XPP')
SKIP_CODE = ('.rdata', '.data', 'BINKDATA', 'DOLBY')     # not code (DOLBY is the APU DSP image)


def load(path):
    d = open(path, 'rb').read()
    base = struct.unpack_from('<I', d, 0x104)[0]
    ns, sh = struct.unpack_from('<II', d, 0x11C)
    secs = []
    for i in range(ns):
        o = sh - base + 0x38 * i
        fl, va, vs, ra, rs, na = struct.unpack_from('<6I', d, o)
        name = d[na - base:d.index(b'\0', na - base)].decode()
        secs.append(dict(name=name, flags=fl, va=va, vs=vs, ra=ra, rs=rs))
    return d, base, secs


def main():
    path = sys.argv[1]
    d, base, secs = load(path)
    out = {}
    def sec_of(va):
        for s in secs:
            if s['va'] <= va < s['va'] + max(s['vs'], s['rs']): return s['name']
        return None
    print('sections:')
    for s in secs:
        f = s['flags']
        print('  %-9s va %08x vs %7x raw %7x  %s%s%s%s' % (s['name'], s['va'], s['vs'], s['rs'], 'W' if f & 1 else '-', 'P' if f & 2 else '-',
                                                     'X' if f & 4 else '-', ' inserted' if f & 8 else ''))
    tls = struct.unpack_from('<I', d, 0x12C)[0]
    def rd(va, n):
        for s in secs:
            if s['va'] <= va < s['va'] + s['rs']: return d[s['ra'] + va - s['va']:s['ra'] + va - s['va'] + n]
        if base <= va < base + 0x1000: return d[va - base:va - base + n]
        return None
    if tls:
        st, en, idx, cb, zf, ch = struct.unpack('<6I', rd(tls, 24))
        print('TLS dir %08x: raw %08x..%08x (%d bytes) index@%08x callbacks@%08x zerofill %d' % (tls, st, en, en - st, idx, cb, zf))
    md = capstone.Cs(capstone.CS_ARCH_X86, capstone.CS_MODE_32); md.skipdata = True
    mdd = capstone.Cs(capstone.CS_ARCH_X86, capstone.CS_MODE_32); mdd.detail = True
    lib_ranges = {s['name']: (s['va'], s['va'] + s['rs']) for s in secs if s['name'] in LIBS}
    def lib_of(t):
        for n, (a, b) in lib_ranges.items():
            if a <= t < b: return n
        return None
    calls = collections.defaultdict(lambda: collections.defaultdict(set))   # lib -> target -> {kinds}
    callers = collections.defaultdict(set)
    fs = collections.Counter(); fs_sites = collections.defaultdict(list)
    hexre = re.compile(r'0x[0-9a-f]+')
    for s in secs:
        if not (s['flags'] & 4) or s['name'] in SKIP_CODE or s['name'].startswith('$$'): continue
        code = d[s['ra']:s['ra'] + s['rs']]
        for (a, size, mn, ops) in md.disasm_lite(code, s['va']):
            raw = code[a - s['va']:a - s['va'] + size]
            if b'\x64' in raw[:3] and 'fs:' in ops:
                ins = next(mdd.disasm(raw, a), None)
                if ins:
                    for op in ins.operands:
                        if op.type == capstone.x86.X86_OP_MEM and op.mem.segment == capstone.x86.X86_REG_FS:
                            key = ('[%s]' % ins.reg_name(op.mem.base)) if op.mem.base else '%#x' % (op.mem.disp & 0xFFFFFFFF)
                            fs[key] += 1; fs_sites[key].append((a, s['name']))
            if mn in ('call', 'jmp') or (mn.startswith('j') and size >= 5):
                if ops.startswith('0x'):
                    t = int(ops, 16); L = lib_of(t)
                    if L and L != s['name']: calls[L][t].add(mn); callers[t].add(a)
                continue
            for m in hexre.findall(ops):
                t = int(m, 16); L = lib_of(t)
                if L and L != s['name'] and t >= 0x10000: calls[L][t].add('imm:' + mn); callers[t].add(a)
    for s in secs:                                       # dwords in data sections pointing into a library
        if s['flags'] & 4 and s['name'] not in SKIP_CODE: continue
        blob = d[s['ra']:s['ra'] + s['rs']]
        for i in range(0, len(blob) - 3, 4):
            t = struct.unpack_from('<I', blob, i)[0]; L = lib_of(t)
            if L: calls[L][t].add('data:' + s['name']); callers[t].add(s['va'] + i)
    print('fs: accesses (by displacement / base register):')
    for k, n in sorted(fs.items(), key=lambda x: -x[1]):
        print('  fs:%-8s %4d   e.g. %s' % (k, n, ', '.join('%08x(%s)' % x for x in fs_sites[k][:4])))
    print('entry points into SDK sections from outside:')
    for L in LIBS:
        if L not in calls: print('  %-7s none' % L); continue
        ts = calls[L]
        kinds = collections.Counter(k.split(':')[0] for v in ts.values() for k in v)
        print('  %-7s %4d targets  (%s)' % (L, len(ts), ', '.join('%s %d' % kv for kv in kinds.items())))
    out = {L: {('%08x' % t): sorted(k) for t, k in sorted(calls[L].items())} for L in calls}
    out['_fs'] = {k: ['%08x' % a for a, _ in v] for k, v in fs_sites.items()}
    out['_sections'] = secs
    if '--json' in sys.argv:
        p = sys.argv[sys.argv.index('--json') + 1]
        json.dump(out, open(p, 'w'), indent=1)
        print('wrote', p)


if __name__ == '__main__':
    main()
