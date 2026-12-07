#!/usr/bin/env python3
"""Patch the World default.xbe for the Chinese version.

  * adds section .zhpatch with patch/out/zhpatch.exe (MSVC, fixed base 0x540000)
  * hooks: jmp 0x350880 -> zh_draw, jmp 0x350CA0 -> zh_measure, call 0x28E203 -> zh_lang_select
  * data: wrap delimiters " -\\n\\r" + 0x1F, resource buffer size, voice suffix "PL"->"EN",
          sound language name "PIG_LATIN"->"ENGLISH"
  * Chinese district names (loc/xbe/district_names.csv) appended to the section; zh_lang_select puts them
    into the XBE's district table 0x4B1978 when the game runs in Chinese
  * recomputes section digests (SHA1 of u32 size + data). The RSA signature is not redone
    (patched XBEs need a modded console / emulator, like every other fan translation).
Output: <work>/zh_build/default.xbe
"""
import hashlib, json, os, re, struct, sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import paths  # noqa: E402
SRC = paths.GAME_XBE
PE = os.path.join(paths.PATCH_OUT, 'zhpatch.exe')
MAP = os.path.join(paths.PATCH_OUT, 'zhpatch.map')
BUILD = paths.BUILD
SRC_SHA1 = '853bcb253c5baea2d7e2d9b59e5888b4c87bb402'

# (VA, expected original bytes) -> checked before patching
HOOK_JMP = {0x350880: ('@zh_draw@8', bytes.fromhex('83ec5056')),
            0x350CA0: ('_zh_measure', None),
            0x3884A0: ('_zh_nsl_play', bytes.fromhex('8b442404506800')),   # nslPlaySound
            0x3884E0: ('_zh_nsl_stop', bytes.fromhex('8b442404506800'))}   # nslStopSound
HOOK_CALL = {0x28E203: ('_zh_lang_select', bytes.fromhex('e88852f6ff'))}
LIST_SEND = 0x34EE80                                                   # nglListSend
LIST_SEND_CALLS = [0x1F6434, 0x1F9E92, 0x1FEF8F, 0x20BBB2, 0x2514DF, 0x28DE5D, 0x28E149, 0x2BCDF4, 0x2BCE3C]
ADD_STRING = 0x351010                                                  # nglListAddString
ADD_STRING_CALLS = [0x1E92D5, 0x1E938D, 0x1E9434, 0x1E94D7, 0x1E955C,
                    0x20BB92, 0x35122E, 0x351294, 0x3512F4, 0x35135A]
DATA = [
    (0x46A4EC, b' -\n\r\x00\x00\x00\x00', b' -\n\r\x1f\x00\x00\x00'),   # word-wrap delimiters
    (0x473228, b'PL\x00', b'EN\x00'),                                  # voice suffix for slot 1
    (0x473244, b'PIG_LATIN\x00', b'ENGLISH\x00\x00\x00'),               # sound CSV language name
]
BUF_VA = 0x472E9C                                                       # resource buffer size dword


class Xbe:
    def __init__(self, data):
        self.d = bytearray(data)
        self.base = self.u32(0x104)

    def u32(self, off):
        return struct.unpack_from('<I', self.d, off)[0]

    def sections(self):
        n, sh = self.u32(0x11C), self.u32(0x120) - self.base
        out = []
        for i in range(n):
            o = sh + 56 * i
            fl, va, vs, raw, rs, na = struct.unpack_from('<6I', self.d, o)
            out.append(dict(i=i, hdr=o, flags=fl, va=va, vsize=vs, raw=raw, rsize=rs,
                            name=self.d[na - self.base:self.d.index(b'\0', na - self.base)].decode()))
        return out

    def off(self, va):
        for s in self.sections():
            if s['va'] <= va < s['va'] + s['rsize']:
                return s['raw'] + va - s['va']
        raise ValueError(hex(va))


def load_pe(path):
    d = open(path, 'rb').read()
    pe = struct.unpack_from('<I', d, 0x3C)[0]
    nsec = struct.unpack_from('<H', d, pe + 6)[0]
    opt = struct.unpack_from('<H', d, pe + 20)[0]
    base = struct.unpack_from('<I', d, pe + 24 + 28)[0]
    for k in range(16):  # import / reloc directories must be empty
        if k in (1, 5):
            assert struct.unpack_from('<II', d, pe + 24 + 96 + 8 * k) == (0, 0), 'patch must not import or relocate'
    secs = []
    for i in range(nsec):
        n, vs, va, rs, rp = struct.unpack_from('<8sIIII', d, pe + 24 + opt + 40 * i)
        secs.append((n.rstrip(b'\0').decode(), base + va, vs, d[rp:rp + min(rs, vs)]))
    start = min(s[1] for s in secs)
    end = max(s[1] + s[2] for s in secs)
    blob = bytearray(end - start)
    for n, va, vs, data in secs:
        blob[va - start:va - start + len(data)] = data
    return start, bytes(blob)


def load_map(path):
    syms = {}
    for line in open(path, encoding='latin-1'):
        m = re.match(r'\s+\w{4}:\w{8}\s+(\S+)\s+([0-9a-f]{8})', line)
        if m:
            syms[m.group(1)] = int(m.group(2), 16)
    return syms


DISTRICT_TAB, DISTRICT_N = 0x4B1978, 29


def add_districts(x, pblob, pva, syms):
    """Append the Chinese district names (loc/xbe/district_names.csv) to the patch blob."""
    sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
    import zh_encode
    enc = zh_encode.Encoder(zh_encode.load_charset())
    rows = zh_encode.load_districts()
    assert len(rows) == DISTRICT_N
    pblob += bytes((-len(pblob)) % 16)
    tab_va = pva + len(pblob)
    pblob += bytes(4 * DISTRICT_N)
    n = 0
    for i, r in enumerate(rows):
        p = x.u32(x.off(DISTRICT_TAB + 4 * i))                     # the original string must be the row's English
        o = x.off(p)
        en = bytes(x.d[o:x.d.index(b'\0', o)]).decode('latin-1')
        assert zh_encode.text_check(en) == r['en_check'], ('district row', i, en)
        if not r['zh']:
            continue
        b = enc.encode(r['zh'], breaks=False)
        e = zh_encode.check_bytes(b)
        assert e is None, ('district row', i, e)
        struct.pack_into('<I', pblob, tab_va - pva + 4 * i, pva + len(pblob))
        pblob += b + b'\0'
        n += 1
    var = syms['_zh_district_tab'] - pva
    assert pblob[var:var + 4] == bytes(4)
    struct.pack_into('<I', pblob, var, tab_va)
    print('district names:', n, 'of', DISTRICT_N, 'at', hex(tab_va))
    return pblob, n


def add_credits(pblob, pva, syms):
    """Append the Chinese credit strings (title screen + boot legal screen) to the patch blob."""
    sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
    import zh_encode
    enc = zh_encode.Encoder(zh_encode.load_charset())
    for sym, text in (('_zh_credit_title', zh_encode.CREDIT_TITLE),
                      ('_zh_credit_legal', zh_encode.CREDIT_LEGAL)):
        b = enc.encode(text, breaks=False)
        e = zh_encode.check_bytes(b)
        assert e is None, (sym, e)
        str_va = pva + len(pblob)
        pblob += b + b'\0'
        var = syms[sym] - pva
        assert pblob[var:var + 4] == bytes(4), sym
        struct.pack_into('<I', pblob, var, str_va)
        print('credit:', sym, len(b), 'bytes at', hex(str_va))
    return pblob


def main():
    data = open(SRC, 'rb').read()
    assert hashlib.sha1(data).hexdigest() == SRC_SHA1, 'unexpected default.xbe (World build expected)'
    x = Xbe(data)
    pva, pblob = load_pe(PE)
    syms = load_map(MAP)
    info = json.load(open(os.path.join(BUILD, 'pak_info.json')))
    buf = int(info['resource_buffer'], 16)

    # ---- code hooks
    for va, (sym, orig) in HOOK_JMP.items():
        o = x.off(va)
        if orig:
            assert x.d[o:o + len(orig)] == orig, hex(va)
        x.d[o:o + 5] = b'\xE9' + struct.pack('<i', syms[sym] - (va + 5))
    for va, (sym, orig) in HOOK_CALL.items():
        o = x.off(va)
        assert x.d[o:o + 5] == orig, hex(va)
        x.d[o:o + 5] = b'\xE8' + struct.pack('<i', syms[sym] - (va + 5))
    for va in LIST_SEND_CALLS:
        o = x.off(va)
        assert x.d[o:o + 5] == b'\xE8' + struct.pack('<i', LIST_SEND - (va + 5)), hex(va)
        x.d[o:o + 5] = b'\xE8' + struct.pack('<i', syms['_zh_list_send'] - (va + 5))
    for va in ADD_STRING_CALLS:
        o = x.off(va)
        assert x.d[o:o + 5] == b'\xE8' + struct.pack('<i', ADD_STRING - (va + 5)), hex(va)
        x.d[o:o + 5] = b'\xE8' + struct.pack('<i', syms['_zh_add_string'] - (va + 5))

    # ---- subtitle table appended to the patch blob; zh_subs_blob points to it
    subs = open(os.path.join(BUILD, 'SUBS_ZH.bin'), 'rb').read()
    pblob = bytearray(pblob) + bytes((-len(pblob)) % 16)
    subs_va = pva + len(pblob)
    pblob += subs
    var = syms['_zh_subs_blob'] - pva
    assert pblob[var:var + 4] == bytes(4)
    struct.pack_into('<I', pblob, var, subs_va)
    # ---- district names: DISTRICT_N VAs (0 = keep English) + strings; zh_lang_select copies them into the
    #      XBE's table at DISTRICT_TAB when the game runs in Chinese
    pblob, nd = add_districts(x, pblob, pva, syms)
    # ---- credit lines (title screen + boot legal screen, Chinese mode only)
    pblob = add_credits(pblob, pva, syms)
    pblob = bytes(pblob)
    # ---- data
    for va, old, new in DATA:
        o = x.off(va)
        assert x.d[o:o + len(old)] == old, (hex(va), x.d[o:o + len(old)])
        x.d[o:o + len(new)] = new
    o = x.off(BUF_VA)
    assert x.u32(o) == 0x2020000
    struct.pack_into('<I', x.d, o, buf)

    # ---- new section: move the section header array into the free header space
    secs = x.sections()
    hdr_end = x.u32(0x108)
    first_raw = min(s['raw'] for s in secs)
    new_sh = (hdr_end + 15) & ~15
    n = len(secs)
    sh_bytes = bytearray(x.d[secs[0]['hdr']:secs[0]['hdr'] + 56 * n])
    name_off = new_sh + 56 * (n + 1)
    name = b'.zhpatch\0'
    rc_off = (name_off + len(name) + 1) & ~1
    new_end = rc_off + 4
    assert new_end <= first_raw, 'no room in the XBE header'
    sec_va = pva
    assert sec_va >= (secs[-1]['va'] + secs[-1]['vsize'] + 0xFFF) & ~0xFFF
    raw = (len(x.d) + 0xFFF) & ~0xFFF
    x.d += bytes(raw - len(x.d)) + pblob
    x.d += bytes(((len(x.d) + 0xFFF) & ~0xFFF) - len(x.d))
    new_hdr = struct.pack('<9I', 0x7, sec_va, len(pblob), raw, len(pblob), x.base + name_off, 0,
                          x.base + rc_off, x.base + rc_off + 2) + bytes(20)
    sh_bytes += new_hdr
    x.d[new_sh:new_sh + len(sh_bytes)] = sh_bytes
    x.d[name_off:name_off + len(name)] = name
    x.d[rc_off:rc_off + 4] = bytes(4)
    struct.pack_into('<I', x.d, 0x108, new_end)                                  # size of headers
    struct.pack_into('<I', x.d, 0x10C, sec_va + len(pblob) - x.base)              # size of image
    struct.pack_into('<II', x.d, 0x11C, n + 1, x.base + new_sh)                   # section count / address

    # ---- digests
    for s in x.sections():
        sd = bytes(x.d[s['raw']:s['raw'] + s['rsize']])
        dig = hashlib.sha1(struct.pack('<I', s['rsize']) + sd).digest()
        x.d[s['hdr'] + 36:s['hdr'] + 56] = dig
    out = os.path.join(BUILD, 'default.xbe')
    open(out, 'wb').write(x.d)
    print('sections:', [(s['name'], hex(s['va']), hex(s['vsize'])) for s in x.sections()][-3:])
    print('hooks:', {hex(k): hex(syms[v[0]]) for k, v in {**HOOK_JMP, **HOOK_CALL}.items()})
    print('resource buffer', hex(buf), 'xbe', out, len(x.d), hashlib.sha1(x.d).hexdigest())


if __name__ == '__main__':
    main()
