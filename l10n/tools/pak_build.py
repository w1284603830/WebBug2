#!/usr/bin/env python3
"""Rebuild amalga_xb.pak with the Chinese language pack (stored in the PIG_LATIN slot, language index 1).

Pack format (see notes/xbe_text_engine.md):
  0x00 header (copied), +0x18 data start
  0x30 {hash?, 0, dirsize(=data_start-0x30), 0xffff}
  0x40 10 array descriptors {0, 0x01000000|count}
  0x90+4*(type+5)  first directory index of each resource type
  0x16C+4*(type+3) number of resources of each type
  0x248 arrays, each 8-aligned (pad 0xE3): a0 u32[], a1 directory (40 B), a2 texture table (40 B)
  data area: resources, offsets relative to data start
Outer file: 0x38-byte pack table entries; level table (176 B/level) with partition sizes; hdr[11] buffer size.
"""
import hashlib, json, os, struct, sys

sys.path.insert(0, os.path.dirname(__file__))
import amalga  # noqa: E402
import paths  # noqa: E402

SRC_PAK = paths.GAME_PAK
BUILD = paths.BUILD
ZH_SLOT = 'GLOBALTEXT_PIG_LATIN'
SECTOR = 2048
TEX_TYPE = 4


def key_hash(name):
    h = 0
    for c in name.lower().encode('latin-1'):
        h = (c ^ (((h << 5) | (h >> 27)) & 0xFFFFFFFF)) & 0xFFFFFFFF
    return h


def align(x, a):
    return (x + a - 1) & ~(a - 1)


def build_pack(template, resources):
    """resources: list of (name, type, bytes). Returns pack bytes."""
    resources = sorted(resources, key=lambda r: r[1])          # directory sorted by type
    hdr = bytearray(template[:0x24C])   # 0x248..0x24B is a zero dword in every pack
    # array descriptors
    tex = [r for r in resources if r[1] == TEX_TYPE]
    a0 = template[0x248:0x248 + 0]  # rebuilt below
    old_cnt0 = struct.unpack_from('<I', template, 0x44)[0] & 0xFFFFFF
    p = align(0x248, 16)
    old_a0 = template[p:p + 4 * old_cnt0]
    counts = [old_cnt0, len(resources), len(tex)] + [0] * 7
    for i, c in enumerate(counts):
        struct.pack_into('<II', hdr, 0x40 + 8 * i, 0, 0x01000000 | c)
    # per-type tables
    for off in range(0x90, 0x24C, 4):
        struct.pack_into('<I', hdr, off, 0)
    for i, (n, t, b) in enumerate(resources):
        cnt_off = 0x16C + 4 * (t + 3)
        if struct.unpack_from('<I', hdr, cnt_off)[0] == 0:
            struct.pack_into('<I', hdr, 0x90 + 4 * (t + 5), i)
        struct.pack_into('<I', hdr, cnt_off, struct.unpack_from('<I', hdr, cnt_off)[0] + 1)
    # arrays
    arr = bytearray(hdr)
    def pad(to):
        while len(arr) < to:
            arr.append(0xE3)
    pad(align(len(arr), 16)); arr += old_a0
    pad(align(len(arr), 8)); dir_pos = len(arr); arr += bytes(40 * len(resources))
    pad(align(len(arr), 8)); tex_pos = len(arr); arr += bytes(40 * len(tex))
    data_start = align(len(arr), 16)
    pad(data_start)
    # data: place each resource; textures at 4096-aligned absolute pack offsets (pixel data 128-aligned)
    data = bytearray()
    offsets = {}
    # The small resources first, textures last: the boot sequence stops waiting for the language pack after its first
    # 0xA0000 bytes have arrived (seen in the PC port: a 1.1 MB pack with the atlas first crashed in sub_203E00 when its
    # text table was not there yet), so the string table must come before the big atlas.
    for n, t, b in sorted(resources, key=lambda r: r[1] == TEX_TYPE):   # textures last
        if t == TEX_TYPE:
            while (data_start + len(data)) % 4096:
                data.append(0)
        else:
            while len(data) % 16:
                data.append(0)
        offsets[(n, t)] = len(data)
        data += b
    for i, (n, t, b) in enumerate(resources):
        e = dir_pos + 40 * i
        # the name field is 28 bytes (the original has GLOBALTEXT_PIG_LATIN_XBOX, 25 characters, running into
        # what looks like a fifth dword); a cut name is not found and sub_203E00 crashes on the missing table
        nb = n.encode('latin-1')[:28]
        arr[e:e + 28] = nb + bytes(28 - len(nb))
        struct.pack_into('<III', arr, e + 28, t << 24, offsets[(n, t)], len(b))
    for i, (n, t, b) in enumerate(tex):
        e = tex_pos + 40 * i
        ln = n.lower().encode('latin-1')[:28]
        struct.pack_into('<I', arr, e, key_hash(n))
        arr[e + 4:e + 32] = ln + bytes(28 - len(ln))
        struct.pack_into('<II', arr, e + 32, 0x8001 | ((len(b) >> 8) << 16), offsets[(n, t)])
    struct.pack_into('<I', arr, 0x18, data_start)
    struct.pack_into('<I', arr, 0x38, data_start - 0x30)
    pack = bytes(arr) + bytes(data)
    return pack + bytes(align(len(pack), SECTOR) - len(pack))


def extract_res(pak, packs, pack_name, res_name, typ):
    pk = next(p for p in packs if p['name'] == pack_name)
    P = pak[pk['offset']:pk['offset'] + pk['size']]
    _, _, res = amalga.parse_pack(P)
    r = next(r for r in res if r['name'] == res_name and r['type'] == typ)
    return P[r['abs']:r['abs'] + r['size']], P


def main():
    pak = bytearray(open(SRC_PAK, 'rb').read())
    hdr, packs = amalga.read_outer(pak)
    legal, _ = extract_res(pak, packs, 'GLOBALTEXT_ENGLISH', 'LEGAL_ENGLISH_XBOX', 0x0F)
    credits, _ = extract_res(pak, packs, 'GLOBALTEXT_ENGLISH', 'CREDITS_ENGLISH', 0x0F)
    gt_old, template = extract_res(pak, packs, ZH_SLOT, 'GLOBALTEXT_PIG_LATIN_XBO', 0x27)
    gt = open(os.path.join(BUILD, 'GLOBALTEXT_ZH.t27'), 'rb').read()
    atlas = open(os.path.join(BUILD, 'I_CJK.dds'), 'rb').read()
    res = ([] if os.environ.get('ZH_NO_ATLAS') else [('I_CJK', TEX_TYPE, atlas)]) + [
           ('LEGAL_PIG_LATIN_XBOX', 0x0F, legal),
           ('CREDITS_ENGLISH', 0x0F, credits),
           ('GLOBALTEXT_PIG_LATIN_XBOX', 0x27, gt)]
    # subtitles are embedded in the XBE section (tools/xbe_patch.py), not in this pack
    pack = build_pack(template, res)
    # self-check with the reader
    ds, arrays, parsed = amalga.parse_pack(pack)
    for (n, t, b) in res:
        r = next(r for r in parsed if r['name'] == n[:24] and r['type'] == t)
        assert pack[r['abs']:r['abs'] + r['size']] == b, n

    # append the pack, update its outer entry
    base = hdr[4]
    new_off = align(len(pak), SECTOR)
    pak += bytes(new_off - len(pak)) + pack
    off = 0x30
    while True:
        name = pak[off:off + 0x18].split(b'\0')[0].decode()
        typ = struct.unpack_from('<I', pak, off + 0x1C)[0]
        if typ >> 24 != 0x13:
            raise SystemExit('slot pack not found')
        if name == ZH_SLOT:
            struct.pack_into('<II', pak, off + 0x20, new_off - base, len(pack))
            break
        off += 0x38

    # grow partition 2 in every level and the resource buffer
    part2 = max(0x20000, align(len(pack), 0x1000))
    grow = part2 - 0x20000
    lvl_off, lvl_size = hdr[7], hdr[8]
    totals = []
    for L in range(lvl_size // 176):
        b = lvl_off + 176 * L
        struct.pack_into('<I', pak, b + 16 + 16 * 2 + 8, part2)
        tot = sum(struct.unpack_from('<I', pak, b + 16 + 16 * i + 8)[0] * struct.unpack_from('<I', pak, b + 16 + 16 * i + 12)[0]
                  for i in range(10))
        totals.append(tot)
    buf = max(totals)
    assert buf == 0x2020000 + grow, (hex(buf), hex(grow))
    struct.pack_into('<I', pak, 11 * 4, buf)
    out = os.path.join(BUILD, 'amalga_xb.pak')
    open(out, 'wb').write(pak)
    info = dict(pack_size=len(pack), partition2=hex(part2), grow=hex(grow), resource_buffer=hex(buf),
                pack_offset=hex(new_off), sha1=hashlib.sha1(pak).hexdigest())
    json.dump(info, open(os.path.join(BUILD, 'pak_info.json'), 'w'), indent=1)
    print(json.dumps(info, indent=1))


if __name__ == '__main__':
    main()
