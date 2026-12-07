#!/usr/bin/env python3
"""Build an XISO (XDVDFS, no video partition) from a list of files.

usage: xiso_build.py <out.iso> <src_root> [override_iso_path=local_file ...]
Files under src_root are packed; overrides replace individual files (e.g. default.xbe=work/zh_build/default.xbe).
Directory = binary search tree sorted case-insensitively; entries never cross a 2048-byte sector.
"""
import os, struct, sys, time

SECTOR = 2048
MAGIC = b'MICROSOFT*XBOX*MEDIA'
ATTR_DIR, ATTR_FILE = 0x10, 0x80   # same attributes as the original disc


def key(name):
    return name.upper()


class Dir:
    def __init__(self):
        self.entries = {}   # name -> Dir or (path, size)


def build_tree(root, overrides):
    top = Dir()
    def add(rel, src):
        parts = rel.replace('\\', '/').split('/')
        d = top
        for p in parts[:-1]:
            d = d.entries.setdefault(p, Dir())
        d.entries[parts[-1]] = (src, os.path.getsize(src))
    for dp, dn, fn in os.walk(root):
        for f in fn:
            full = os.path.join(dp, f)
            add(os.path.relpath(full, root), full)
    for rel, src in overrides.items():
        add(rel, src)
    return top


def entry_size(name):
    return (14 + len(name.encode('latin-1')) + 3) & ~3


def layout_dir(d):
    """Place the entries of one directory; returns (bytes_len, placement order, offsets)."""
    names = sorted(d.entries, key=key)
    # balanced BST: middle element is the root
    order, offsets, left, right = [], {}, {}, {}
    def build(lo, hi):
        if lo > hi:
            return None
        mid = (lo + hi) // 2
        n = names[mid]
        order.append(n)
        left[n] = build(lo, mid - 1)
        right[n] = build(mid + 1, hi)
        return n
    root = build(0, len(names) - 1)
    pos = 0
    for n in order:
        sz = entry_size(n)
        if pos // SECTOR != (pos + sz - 1) // SECTOR:
            pos = (pos // SECTOR + 1) * SECTOR
        offsets[n] = pos
        pos += sz
    size = max(SECTOR, (pos + SECTOR - 1) // SECTOR * SECTOR) if names else SECTOR
    return size, order, offsets, left, right, root


def assign(d, next_sector, plan):
    """Allocate sectors: directory table first, then children."""
    size, order, offsets, left, right, root = layout_dir(d)
    d.sector = next_sector
    d.size = size
    d.plan = (order, offsets, left, right, root)
    next_sector += size // SECTOR
    for n in sorted(d.entries, key=key):
        e = d.entries[n]
        if isinstance(e, Dir):
            next_sector = assign(e, next_sector, plan)
    for n in sorted(d.entries, key=key):
        e = d.entries[n]
        if not isinstance(e, Dir):
            src, sz = e
            d.entries[n] = (src, sz, next_sector)
            plan.append((next_sector, src, sz))
            next_sector += max(1, (sz + SECTOR - 1) // SECTOR)
    return next_sector


def dir_bytes(d):
    order, offsets, left, right, root = d.plan
    buf = bytearray(b'\xff' * d.size)
    for n in order:
        e = d.entries[n]
        nb = n.encode('latin-1')
        l = offsets[left[n]] // 4 if left[n] else 0
        r = offsets[right[n]] // 4 if right[n] else 0
        if isinstance(e, Dir):
            sec, sz, attr = e.sector, e.size, ATTR_DIR
        else:
            sec, sz, attr = e[2], e[1], ATTR_FILE
        rec = struct.pack('<HHIIBB', l, r, sec, sz, attr, len(nb)) + nb
        o = offsets[n]
        buf[o:o + len(rec)] = rec
    return bytes(buf)


def write_dirs(f, d):
    f.seek(d.sector * SECTOR)
    f.write(dir_bytes(d))
    for e in d.entries.values():
        if isinstance(e, Dir):
            write_dirs(f, e)


def main():
    out, root = sys.argv[1], sys.argv[2]
    overrides = dict(a.split('=', 1) for a in sys.argv[3:])
    top = build_tree(root, overrides)
    plan = []
    end = assign(top, 33, plan)                 # sector 32 = volume descriptor
    with open(out, 'wb') as f:
        vd = bytearray(SECTOR)
        vd[0:20] = MAGIC
        struct.pack_into('<IIQ', vd, 20, top.sector, top.size, int((time.time() + 11644473600) * 10**7))
        vd[0x7EC:0x800] = MAGIC
        f.write(bytes(32 * SECTOR))
        f.write(vd)
        write_dirs(f, top)
        for sec, src, sz in plan:
            f.seek(sec * SECTOR)
            with open(src, 'rb') as s:
                while True:
                    chunk = s.read(8 << 20)
                    if not chunk:
                        break
                    f.write(chunk)
        f.seek(end * SECTOR - 1)
        f.write(b'\0')
    print(f'{out}: {end} sectors, {end * SECTOR / 2**30:.2f} GiB, {len(plan)} files')


if __name__ == '__main__':
    main()
