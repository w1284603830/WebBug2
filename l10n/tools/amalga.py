#!/usr/bin/env python3
"""Spider-Man 2 (Treyarch, Xbox) amalga_xb.pak parser / extractor.

Outer file: header (0x30) + pack table (0x38-byte entries) ; pack data starts at hdr[4].
Each pack: same 0x30 header, hdr[6] = data start; at 0x40 ten mashed-array
descriptors (u32 ptr, u32 count|flags); arrays start at 0x248.
array0 = u32 list, array1 = resource directory {name[0x18], u32 0, u32 type<<24, u32 off, u32 size}.
"""
import os, struct, sys, json

TYPE_NAMES = {}  # filled in later as types get identified

def read_outer(d):
    hdr = struct.unpack_from('<12I', d, 0)
    data_base = hdr[4]
    packs = []
    off = 0x30
    while True:
        name = d[off:off + 0x18].split(b'\0')[0].decode('latin-1')
        a, typ, o, s, c1, c2, idx, one = struct.unpack_from('<8I', d, off + 0x18)
        if typ >> 24 != 0x13:
            break
        packs.append(dict(name=name, offset=data_base + o, size=s, index=idx))
        off += 0x38
    return hdr, packs

def parse_pack(p):
    data_start = struct.unpack_from('<I', p, 0x18)[0]
    arrays = [struct.unpack_from('<II', p, 0x40 + 8 * i) for i in range(10)]
    cnt0 = arrays[0][1] & 0xFFFFFF
    cnt1 = arrays[1][1] & 0xFFFFFF
    pos = 0x248
    pos = (pos + 15) & ~15
    pos += cnt0 * 4
    pos = (pos + 7) & ~7
    res = []
    for i in range(cnt1):
        e = pos + i * 0x28
        name = p[e:e + 0x18].split(b'\0')[0].decode('latin-1')
        z, typ, o, s = struct.unpack_from('<4I', p, e + 0x18)
        res.append(dict(name=name, type=typ >> 24, typ_raw=typ, offset=o, abs=data_start + o, size=s))
    return data_start, arrays, res

def main():
    pak = sys.argv[1]
    out = sys.argv[2] if len(sys.argv) > 2 else None
    d = open(pak, 'rb').read()
    hdr, packs = read_outer(d)
    catalog = []
    for pk in packs:
        p = d[pk['offset']:pk['offset'] + pk['size']]
        if len(p) < 0x248 or struct.unpack_from('<I', p, 0)[0] != 0x0B:
            catalog.append(dict(pack=pk['name'], resources=[], note='not a pack'))
            continue
        ds, arrays, res = parse_pack(p)
        catalog.append(dict(pack=pk['name'], index=pk['index'], data_start=ds, resources=res))
        if out:
            pd = os.path.join(out, pk['name'])
            os.makedirs(pd, exist_ok=True)
            seen = {}
            for r in res:
                key = (r['name'], r['type'])
                n = seen.get(key, 0); seen[key] = n + 1
                fn = f"{r['name']}{'' if n == 0 else '~%d' % n}.t{r['type']:02X}"
                r['file'] = fn
                with open(os.path.join(pd, fn), 'wb') as o:
                    o.write(p[r['abs']:r['abs'] + r['size']])
    json.dump(catalog, open(sys.argv[3] if len(sys.argv) > 3 else 'catalog.json', 'w'), indent=1)
    # summary of types
    from collections import Counter, defaultdict
    cnt = Counter(); sz = Counter(); ex = defaultdict(list)
    for c in catalog:
        for r in c['resources']:
            cnt[r['type']] += 1; sz[r['type']] += r['size']
            if len(ex[r['type']]) < 6: ex[r['type']].append(f"{c['pack']}/{r['name']}")
    for t in sorted(cnt):
        print(f"type 0x{t:02X}: {cnt[t]:6d} res, {sz[t]:11d} bytes  e.g. {ex[t]}")

if __name__ == '__main__':
    main()
