#!/usr/bin/env python3
"""Pack the translated subtitles (loc/subs/*.csv, column `chinese`) for the XBE subtitle code.

Binary layout (little endian, read by patch/zh_subs.c):
  header  : 'ZSB1', n_entries, entries_off, cues_off, pool_off
  entry   : u32 hash(FNV-1a of the upper-case sound name), u32 name_off, u16 first_cue, u16 n_cues,
            u8 kind (0 = cutscene/movie stream, 1 = single voice line), u8 pad[3]       (16 bytes, sorted by hash)
  cue     : f32 start, f32 end, u32 text_off                                          (12 bytes, seconds)
  pool    : NUL-terminated strings; names in ASCII, texts in the game encoding with 0x0A between lines
Lines are wrapped here (no runtime wrapping): CJK = 1 unit, Latin uses I_NEUE advance widths.
"""
import csv, os, re, struct, sys

sys.path.insert(0, os.path.dirname(__file__))
import zh_encode as z  # noqa: E402
import paths  # noqa: E402

BUILD = paths.BUILD
MAX_UNITS = 24.0          # one line at subtitle scale (keep in sync with zh_sub_scale in zh_subs.c); 24 keeps a
                          # centred line clear of the cutscenes' "A skip" prompt at the bottom right
MAX_LINES = 3
MIN_VOICE = 1.5           # seconds a single voice line stays readable
NO_START = set('，。！？：；、”’）》」』…—·,.!?:;')
FONT_FNT = os.path.join(paths.SRC, 'fonts', 'I_NEUE.fnt.txt')


def latin_widths():
    w = {}
    for line in open(FONT_FNT, encoding='latin-1'):
        m = re.match(r'\s*(\d+)\s+x\s+\d+\s+y\s+\d+\s+w\s+(\d+)', line)
        if m:
            w[chr(int(m.group(1)))] = int(m.group(2)) / (16 * 1.02)   # relative to one CJK advance
    return w


WID = latin_widths()


def units(s):
    return sum(1.0 if z.is_cjk_char(c) else WID.get(c.upper(), 0.5) for c in s)


def fnv(name):
    h = 0x811C9DC5
    for b in name.upper().encode('latin-1'):
        h = ((h ^ b) * 0x01000193) & 0xFFFFFFFF
    return h


def breakpoints(s):
    """Indices where a line may end (after index i)."""
    ok = []
    for i in range(1, len(s)):
        a, b = s[i - 1], s[i]
        if b in NO_START:
            continue
        if z.is_cjk_char(a) or z.is_cjk_char(b) or a == ' ' or b == ' ':
            if a in '“‘（《「『':
                continue
            ok.append(i)
    return ok


def wrap(s):
    s = s.strip()
    total = units(s)
    if total <= MAX_UNITS:
        return [s]
    n = min(MAX_LINES, int(total // MAX_UNITS) + 1)
    lines, rest = [], s
    while n > 1 and units(rest) > MAX_UNITS:
        target = units(rest) / n
        best, bestd = None, 1e9
        acc = 0.0
        bps = set(breakpoints(rest))
        tot = units(rest)
        for i, c in enumerate(rest):
            acc += units(c)
            if (i + 1) in bps and acc <= MAX_UNITS and tot - acc <= MAX_UNITS * (n - 1):
                d = abs(acc - target)
                if rest[i] in '，。！？；、…—':          # strongly prefer to end on punctuation
                    d -= 6.0
                if d < bestd:
                    best, bestd = i + 1, d
        if best is None:
            best = max(1, int(len(rest) * target / max(units(rest), 1)))
        lines.append(rest[:best].rstrip())
        rest = rest[best:].lstrip()
        n -= 1
    lines.append(rest)
    return lines


def split_long(text, start, end):
    """Wrap; if it needs more than MAX_LINES, split the cue in time."""
    lines = wrap(text)
    if len(lines) <= MAX_LINES and units(lines[-1]) <= MAX_UNITS:
        return [(start, end, lines)]
    # split the text roughly in half at the best breakpoint and recurse
    bps = breakpoints(text)
    half = len(text) / 2
    cut = min(bps, key=lambda i: abs(i - half) - (3 if text[i - 1] in '。！？；，' else 0)) if bps else len(text) // 2
    mid = start + (end - start) * cut / len(text)
    return split_long(text[:cut], start, mid) + split_long(text[cut:], mid, end)


def tsec(t):
    m, s = t.split(':')
    return int(m) * 60 + float(s)


def main():
    enc = z.Encoder(z.load_charset())
    entries = {}   # name -> (kind, [(start, end, lines)])
    for r in csv.DictReader(open(os.path.join(paths.LOC, 'subs', 'cutscenes.csv'), encoding='utf-8-sig')):
        t = r.get('chinese', '').strip()
        if not t:
            continue
        e = entries.setdefault(r['scene'].upper(), (0, []))
        e[1].extend(split_long(t, tsec(r['start']), tsec(r['end'])))
    for r in csv.DictReader(open(os.path.join(paths.LOC, 'subs', 'dialogue.csv'), encoding='utf-8-sig')):
        t = r.get('chinese', '').strip()
        if not t:
            continue
        dur = max(float(r['seconds'] or 0), MIN_VOICE)
        entries[r['id'].upper()] = (1, split_long(t, 0.0, dur))
    # binary
    pool = bytearray()
    def add_str(b):
        off = len(pool); pool.extend(b + b'\0'); return off
    ent_list, cues = [], []
    for name, (kind, cl) in entries.items():
        cl.sort(key=lambda c: c[0])
        first = len(cues)
        for (s0, s1, lines) in cl:
            b = b'\n'.join(enc.encode(l, breaks=False) for l in lines)
            assert z.check_bytes(b.replace(b'\n', b' ')) is None, name
            cues.append((s0, s1, add_str(b)))
        ent_list.append((fnv(name), add_str(name.encode('latin-1')), first, len(cl), kind))
    ent_list.sort()
    hashes = [e[0] for e in ent_list]
    assert len(set(hashes)) == len(hashes), 'hash collision'
    hdr_size = 20
    ent_off = hdr_size
    cue_off = ent_off + 16 * len(ent_list)
    pool_off = cue_off + 12 * len(cues)
    out = bytearray(struct.pack('<4sIIII', b'ZSB1', len(ent_list), ent_off, cue_off, pool_off))
    for h, no, first, n, kind in ent_list:
        out += struct.pack('<IIHHB3x', h, no, first, n, kind)
    for s0, s1, to in cues:
        out += struct.pack('<ffI', s0, s1, to)
    out += pool
    os.makedirs(BUILD, exist_ok=True)
    open(os.path.join(BUILD, 'SUBS_ZH.bin'), 'wb').write(out)
    nl = sum(1 for c in cues for _ in [0])
    print(f'SUBS_ZH.bin: {len(ent_list)} sounds ({sum(1 for e in ent_list if e[4] == 0)} cutscenes), '
          f'{len(cues)} cues, {len(out)} bytes')


if __name__ == '__main__':
    main()
