"""ZSB1 table writer shared by the Chinese patch and English PC caption tool."""
import struct


def fnv(name):
    h = 0x811C9DC5
    for b in name.upper().encode('latin-1'):
        h = ((h ^ b) * 0x01000193) & 0xFFFFFFFF
    return h


def pack(entries, encode):
    """entries maps upper-case sound names to (kind, [(start, end, lines)])."""
    pool = bytearray()
    def add_str(b):
        off = len(pool); pool.extend(b + b'\0'); return off
    ent_list, cues = [], []
    for name, (kind, cl) in entries.items():
        cl.sort(key=lambda c: c[0])
        first = len(cues)
        for (s0, s1, lines) in cl:
            b = encode(lines)
            if not b or b'\0' in b:
                raise ValueError(f'invalid subtitle for {name}')
            cues.append((s0, s1, add_str(b)))
        ent_list.append((fnv(name), add_str(name.encode('latin-1')), first, len(cl), kind))
    ent_list.sort()
    hashes = [e[0] for e in ent_list]
    if len(set(hashes)) != len(hashes):
        raise ValueError('subtitle hash collision')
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
    return out, len(cues)
