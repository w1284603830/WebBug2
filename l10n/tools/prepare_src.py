#!/usr/bin/env python3
"""Read the game's own text from the player's World disc files into <work>/src, then apply the translation scope.

The repository carries only ids, Chinese and subtitle timing; the English originals (and the other languages, for
reference) come from each player's own amalga_xb.pak. Read-only on the game files.

  python -I -X utf8 l10n/tools/prepare_src.py
Writes (under <work>/src):
  text/globaltext.json / .csv     every string of the global table: id, tokens, en/fr/de/it/es/pig, scope (scope.py)
  text/globaltext_<lang>.txt      one language per file, control codes made visible
  text/globaltext_todo.csv        the strings that need Chinese, with the English (for translators)
  fonts/I_NEUE.fnt.txt            the game font's metrics (subtitle line widths, subs_pack.py)
"""
import csv, json, os, re, struct, sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import amalga  # noqa: E402
import paths  # noqa: E402

LANGS = [('en', 'ENGLISH'), ('fr', 'FRENCH'), ('de', 'GERMAN'), ('it', 'ITALIAN'),
         ('es', 'SPANISH'), ('pig', 'PIG_LATIN')]
ENC = 'latin-1'   # game text is 8-bit Latin-1, uppercase, glyph range 32..220
TOKEN_RE = re.compile(r'~[a-z_0-9]+|%[-+ 0#]*\d*(?:\.\d+)?[dsifcxXu%]|\[[0-9.]+\]|[\x00-\x1f]')
T_GLOBALTEXT, T_FONT = 0x27, 0x0D


def esc(s):
    """Make control characters visible: \\x0c -> <0C>, CRLF -> \\n."""
    s = s.replace('\r\n', '\n')
    return re.sub(r'[\x00-\x09\x0b-\x1f]', lambda m: '<%02X>' % ord(m.group()), s)


def parse_globaltext(blob):
    hsize, n, base, unk = struct.unpack_from('<4I', blob, 0)
    offs = struct.unpack_from(f'<{n}I', blob, hsize)
    out = []
    for o in offs:
        a = base + o
        out.append(blob[a:blob.index(b'\0', a)].decode(ENC))
    return dict(header=[hsize, n, base, unk], strings=out)


class Pak:
    def __init__(self, path):
        self.d = open(path, 'rb').read()
        _, self.packs = amalga.read_outer(self.d)

    def resources(self, pack):
        pk = next(p for p in self.packs if p['name'] == pack)
        P = self.d[pk['offset']:pk['offset'] + pk['size']]
        if len(P) < 0x248 or struct.unpack_from('<I', P, 0)[0] != 0x0B:
            return P, []
        return P, amalga.parse_pack(P)[2]

    def first(self, pack, typ):
        P, res = self.resources(pack)
        r = next(r for r in res if r['type'] == typ)
        return r, P[r['abs']:r['abs'] + r['size']]


def extract_text(pak, tdir):
    os.makedirs(tdir, exist_ok=True)
    tables = {}
    for code, lang in LANGS:
        pack = f'GLOBALTEXT_{lang}'
        r, blob = pak.first(pack, T_GLOBALTEXT)
        tables[code] = parse_globaltext(blob)
        tables[code]['source'] = f"{pack}/{r['name']}.t{T_GLOBALTEXT:02X}"
    n = len(tables['en']['strings'])
    assert all(len(t['strings']) == n for t in tables.values())
    rows = []
    for i in range(n):
        en = tables['en']['strings'][i]
        rows.append(dict(id=i, tokens=sorted(set(TOKEN_RE.findall(en))),
                         **{c: tables[c]['strings'][i] for c, _ in LANGS}, zh=''))
    with open(os.path.join(tdir, 'globaltext.json'), 'w', encoding='utf-8', newline='\n') as f:
        json.dump(dict(
            note='Spider-Man 2 Xbox global string table. id = index used by the game. '
                 'Keep ~button tags, %d/%s format codes and [scale] codes. zh = Chinese translation.',
            encoding=ENC, header={c: tables[c]['header'] for c in tables},
            source={c: tables[c]['source'] for c in tables}, strings=rows), f, ensure_ascii=False, indent=1)
    for code, _ in LANGS:
        with open(os.path.join(tdir, f'globaltext_{code}.txt'), 'w', encoding='utf-8', newline='\n') as f:
            for i, s in enumerate(tables[code]['strings']):
                f.write(f'{i:04d}\t{esc(s)}\n')
    return n


def extract_font(pak, fdir, name='I_NEUE'):
    """The first pack (by name) holding the font, as the original extraction did."""
    os.makedirs(fdir, exist_ok=True)
    for pk in sorted(pak.packs, key=lambda p: p['name']):
        P, res = pak.resources(pk['name'])
        r = next((r for r in res if r['type'] == T_FONT and r['name'] == name), None)
        if r:
            open(os.path.join(fdir, name + '.fnt.txt'), 'wb').write(P[r['abs']:r['abs'] + r['size']])
            return pk['name']
    raise SystemExit(f'font {name} not found')


def main():
    paths.check_game()
    pak = Pak(paths.GAME_PAK)
    n = extract_text(pak, os.path.join(paths.SRC, 'text'))
    src = extract_font(pak, os.path.join(paths.SRC, 'fonts'))
    print(f'game text: {n} strings x {len(LANGS)} languages, font I_NEUE from {src} -> {paths.SRC}')
    import scope
    scope.main()


if __name__ == '__main__':
    main()
