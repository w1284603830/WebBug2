"""Spider-Man 2 (Xbox) script files (.t0C, resource type 12 "script"): disassembler and cross references.

Read from the interpreter sub_29BEE0 (work\\ida\\task_gameini). An instruction is a 16-bit word
    op << 9 | mode << 4 | type
followed by a 32-bit operand (high half first) for modes 1 2 3 8 9 10 11 17, a 16-bit one for modes 4 5 6 7 15 16.
Modes seen: 1 immediate (num as float), 3 string (high half = index into the file's string table), 6 local
(stack-relative), 8 global variable (offset in the MASTER globals, CITY\\MASTER.t24 names, sorted), 17 a variable
of the script's own static block (high half = offset, low half = 1; script_sv .t20 has its initial values),
9 function index (CALL), 10 library function (SLF), 5 branch offset.
The code starts at file offset 0x68 and is (dword at 0x34) bytes long; function records are
[P][code offset - 0x68][C][0][0][5][name length][name\\0 pad 4], in function-index order (the code fields come
BEFORE the name; the runtime function table [[script+32]+76] has the same order).

usage: python -I sm2script.py FILE.t0C funcs | fn NAME | dis START END | grep REGEX | str REGEX
"""
import contextlib, io, re, struct, sys

CODE = 0x68
OPS = {0: 'ADD', 1: 'AND', 2: 'BF', 3: 'BRA', 4: 'SLF', 5: 'CALL', 6: 'OP6', 7: 'OP7', 8: 'DEC', 9: 'DIV',
       10: 'POPST', 11: 'EQ', 12: 'GE', 13: 'GT', 14: 'INC', 15: 'KILL', 16: 'LE', 18: 'NOT', 20: 'LT',
       21: 'MOD', 22: 'MUL', 23: 'NE', 24: 'NEG', 26: 'BNOT', 27: 'OR', 28: 'POP', 29: 'PUSH', 30: 'RET',
       31: 'SHL', 32: 'SHR', 33: 'SPINC', 34: 'SUB', 35: 'XOR', 36: 'STREQ', 37: 'STRNE', 40: 'OP40', 41: 'OP41',
       42: 'OP42', 43: 'OP43', 44: 'OP44', 45: 'OP45', 46: 'OP46', 47: 'BFNP', 48: 'NUM2STR', 49: 'NUM2STR3',
       50: 'STRCAT', 51: 'OP51', 52: 'OP52', 53: 'OP53', 54: 'IDX', 55: 'OP55', 56: 'OP56', 63: 'END'}
LONG = {1, 2, 3, 8, 9, 10, 11, 17}
SHORT = {4, 5, 6, 7, 15, 16}


def load(path):
    d = open(path, 'rb').read()
    return d, CODE + struct.unpack_from('<I', d, 0x34)[0]


def strings(d):
    """The string table: the longest chain of [len][chars\\0][pad 4] records."""
    def nxt(o):
        if o + 4 > len(d): return None
        n = struct.unpack_from('<I', d, o)[0]
        if not (1 <= n <= 2000) or o + 4 + n > len(d): return None
        s = d[o + 4:o + 4 + n]
        if s[-1] != 0 or 0 in s[:-1]: return None
        return (o + 4 + n + 3) & ~3
    run = {}
    for p in range(len(d) - 4, 0, -4):
        r = nxt(p)
        if r is not None:
            run[p] = run.get(r, 0) + 1
    if not run: return []
    o = max(run, key=lambda k: run[k])
    tab = []
    while True:
        r = nxt(o)
        if r is None: break
        n = struct.unpack_from('<I', d, o)[0]
        tab.append(d[o + 4:o + 3 + n].decode('latin-1'))
        o = r
    return tab


def functions(d):
    """(name, code address) in function-index order. The [P][B][C] fields stand BEFORE a function's [5][len][name]
    (the triple after a name belongs to the next function): checked at run time, where the city script's function
    #39 (set_store_availability) has the code at 0xa1e0 (2026-12-02, --game-do peek of [[class+76]+4*i]+12)."""
    recs = []
    for m in re.finditer(rb'\x05\x00\x00\x00(.)\x00\x00\x00([a-zA-Z_0-9~:]+\([a-z_0-9,]*\))\x00', d, re.S):
        n = m.group(1)[0]
        name = m.group(2).decode()
        if len(name) + 1 != n: continue
        recs.append((m.start(), name))
    return [(name, CODE + struct.unpack_from('<I', d, start - 16)[0]) for start, name in recs]


def dis(d, start, end, tab=()):
    pc, lines = start, []
    while pc < end:
        w = struct.unpack_from('<H', d, pc)[0]
        op, mode, typ = w >> 9, (w >> 4) & 0x1F, w & 0xF
        n, arg = 2, None
        if mode in LONG:
            hi, lo = struct.unpack_from('<HH', d, pc + 2)
            arg, n = (hi << 16) | lo, 6
        elif mode in SHORT:
            arg, n = struct.unpack_from('<h', d, pc + 2)[0], 4
        t = '%06x  %04x  %-8s m%-2d t%-2d' % (pc, w, OPS.get(op, 'op%d' % op), mode, typ)
        if arg is not None:
            t += '  %08x' % (arg & 0xffffffff)
            if mode == 1 and typ == 4:
                t += '  (%g)' % struct.unpack('<f', struct.pack('<I', arg & 0xffffffff))[0]
            if mode == 3 and (arg >> 16) < len(tab):
                t += '   "%s"' % tab[arg >> 16]
            if op in (2, 3, 47):
                t += '  -> %06x' % (pc + n + arg)
        lines.append(t)
        pc += n
    return lines


def main():
    d, ce = load(sys.argv[1])
    cmd = sys.argv[2]
    tab = strings(d)
    fns = functions(d)
    starts = sorted(f[1] for f in fns)
    end_of = lambda a: min([s for s in starts if s > a] + [ce])
    if cmd == 'funcs':
        for i, (name, a) in enumerate(fns):
            print('#%-4d %06x %s' % (i, a, name))
    elif cmd == 'fn':
        for i, (name, a) in enumerate(fns):
            if sys.argv[3] in name:
                print('=== #%d %s @%06x' % (i, name, a))
                print('\n'.join(dis(d, a, end_of(a), tab)))
    elif cmd == 'dis':
        print('\n'.join(dis(d, int(sys.argv[3], 16), int(sys.argv[4], 16), tab)))
    elif cmd == 'grep':
        order = sorted((a, n) for n, a in fns)
        cur = '?'
        for line in dis(d, CODE, ce, tab):
            a = int(line.split()[0], 16)
            while order and order[0][0] <= a:
                cur = order.pop(0)[1]
            if re.search(sys.argv[3], line):
                print(cur, '|', line)
    elif cmd == 'str':
        for i, s in enumerate(tab):
            if re.search(sys.argv[3], s):
                print(hex(i), s)


if __name__ == '__main__':
    main()
