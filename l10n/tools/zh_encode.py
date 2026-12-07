#!/usr/bin/env python3
"""Chinese text encoding for the patched Spider-Man 2 Xbox text engine.

Encoding (must match the C renderer in patch/):
  * bytes 0x00-0xDC : original single-byte Latin-1 text (ASCII + accented capitals)
  * 0x1F            : invisible line-break opportunity (added to the word-wrap delimiters)
  * lead 0xE0-0xFF + trail 0x80-0xFF : CJK glyph, index = (lead-0xE0)*128 + (trail-0x80)
    the index is the cell number in the CJK atlas (I_CJK).
A glyph is encoded as CJK when it is not Latin-1 or when the original font has no glyph for it
(U+00B7 middle dot is width 0 in I_NEUE, so it is encoded as CJK).

Usage:
  zh_encode.py charset            -> <work>/zh_build/charset.json (every character used by UI + subtitles)
  zh_encode.py globaltext         -> <work>/zh_build/GLOBALTEXT_ZH.t27 (string table for the Chinese slot)
"""
import csv, json, os, re, struct, sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import paths  # noqa: E402
BUILD = paths.BUILD
BREAK = 0x1F
LEAD0, TRAIL0, TRAILS = 0xE0, 0x80, 128
MAX_GLYPHS = 32 * TRAILS
# no break may be inserted before these (they stick to the previous character)
CLOSE = set('，。！？：；、”’）》」』…—·%')
# no break after these (they stick to the next character)
OPEN = set('“‘（《「『')
FORCE_CJK = {'·'}          # Latin-1 but empty in the game fonts
TOKEN = re.compile(r'~[a-z_]+|%[-+ 0#]*\d*(?:\.\d+)?[dsifcxXu]|\\n')

# Credit lines drawn by the patch code in Chinese mode (embedded in .zhpatch by tools/xbe_patch.py).
CREDIT_TITLE = '简体中文版由月海汉化组发布\u3000禁止盗卖'
CREDIT_LEGAL = '简体中文版：月海汉化组'


def is_cjk_char(ch):
    o = ord(ch)
    return o > 0xFF or ch in FORCE_CJK


def collect_texts():
    j = json.load(open(os.path.join(paths.SRC, 'text', 'globaltext.json'), encoding='utf-8'))
    ui = [r['zh'] for r in j['strings'] if r['scope'] == 'zh']
    subs = []
    for name in ('cutscenes.csv', 'dialogue.csv'):
        for r in csv.DictReader(open(os.path.join(paths.LOC, 'subs', name), encoding='utf-8-sig')):
            if r.get('chinese', '').strip():
                subs.append(r['chinese'])
    xbe = csv.DictReader(open(os.path.join(paths.LOC, 'xbe', 'xbe_strings.csv'), encoding='utf-8-sig'))
    xb = [s['zh'] for s in xbe if s['zh']]
    xb += [r['zh'] for r in load_districts() if r['zh']]
    xb += [CREDIT_TITLE, CREDIT_LEGAL]
    return ui, subs, xb


DISTRICTS = os.path.join(paths.LOC, 'xbe', 'district_names.csv')


def load_districts():
    """The XBE's own district-name table (29 rows, pointer table 0x4B1978); zh empty = keep English."""
    rows = list(csv.DictReader(open(DISTRICTS, encoding='utf-8-sig')))
    assert [int(r['idx']) for r in rows] == list(range(29)), 'district_names.csv: expected rows 0-28'
    return rows


def build_charset():
    ui, subs, xb = collect_texts()
    chars = sorted({c for s in ui + subs + xb for c in s if is_cjk_char(c)})
    assert len(chars) <= MAX_GLYPHS, len(chars)
    os.makedirs(BUILD, exist_ok=True)
    json.dump(dict(note='index = atlas cell; code = lead,trail bytes', chars=''.join(chars)),
              open(os.path.join(BUILD, 'charset.json'), 'w', encoding='utf-8'), ensure_ascii=False)
    print('CJK glyphs:', len(chars))
    return chars


def text_check(en):
    """A short hash standing in for an English original the repository does not carry (sha256, 8 hex digits)."""
    import hashlib
    return hashlib.sha256(en.encode('latin-1')).hexdigest()[:8]


def load_charset():
    return json.load(open(os.path.join(BUILD, 'charset.json'), encoding='utf-8'))['chars']


class Encoder:
    def __init__(self, chars):
        self.index = {c: i for i, c in enumerate(chars)}

    def code(self, ch):
        i = self.index[ch]
        return bytes((LEAD0 + i // TRAILS, TRAIL0 + i % TRAILS))

    def encode(self, text, breaks=True, upper=True):
        """Encode one string. Tokens (~tags, %d, \\n) are copied verbatim."""
        out = bytearray()
        pos = 0
        pieces = []
        for m in TOKEN.finditer(text):
            pieces.append(('text', text[pos:m.start()]))
            pieces.append(('tok', m.group()))
            pos = m.end()
        pieces.append(('text', text[pos:]))
        flat = []  # (char, is_token_str)
        for kind, s in pieces:
            if kind == 'tok':
                flat.append((s, True))
            else:
                flat.extend((c, False) for c in s)
        for k, (c, tok) in enumerate(flat):
            if tok:
                out += c.encode('latin-1')
                continue
            if is_cjk_char(c):
                out += self.code(c)
                nxt = flat[k + 1] if k + 1 < len(flat) else None
                if breaks and nxt is not None and c not in OPEN:
                    if not (not nxt[1] and nxt[0] in CLOSE):
                        out.append(BREAK)
            else:
                if upper and 'a' <= c <= 'z':
                    c = c.upper()       # the game fonts only have capitals
                out += c.encode('latin-1')
        return bytes(out)


def check_bytes(b):
    """Reject encodings the engine would misread."""
    i = 0
    while i < len(b):
        x = b[i]
        if x >= LEAD0:
            if i + 1 >= len(b) or not (TRAIL0 <= b[i + 1] < TRAIL0 + TRAILS):
                return f'bad trail at {i}'
            i += 2
            continue
        if 0xDD <= x < LEAD0:
            return f'reserved byte {x:#x} at {i}'
        if x == 0:
            return 'NUL inside string'
        i += 1
    return None


def build_globaltext():
    chars = load_charset()
    enc = Encoder(chars)
    j = json.load(open(os.path.join(paths.SRC, 'text', 'globaltext.json'), encoding='utf-8'))
    strings = []
    errors = 0
    for r in j['strings']:
        if r['scope'] == 'zh':
            b = enc.encode(r['zh'])
        else:
            b = r['en'].encode('latin-1')
        e = check_bytes(b)
        if e:
            print('string', r['id'], e); errors += 1
        strings.append(b)
    # same layout as the original: header {0x10, n, base, unk}, offset table, NUL-terminated strings
    hdr = j['header']['en']
    n = len(strings)
    base = 0x10 + 4 * n
    offs, body = [], bytearray()
    for s in strings:
        offs.append(len(body)); body += s + b'\0'
    blob = struct.pack('<4I', 0x10, n, base, hdr[3]) + struct.pack(f'<{n}I', *offs) + bytes(body)
    os.makedirs(BUILD, exist_ok=True)
    open(os.path.join(BUILD, 'GLOBALTEXT_ZH.t27'), 'wb').write(blob)
    print(f'GLOBALTEXT_ZH.t27: {n} strings, {len(blob)} bytes, errors={errors}')
    return errors


if __name__ == '__main__':
    if sys.argv[1] == 'charset':
        build_charset()
    elif sys.argv[1] == 'globaltext':
        sys.exit(1 if build_globaltext() else 0)
