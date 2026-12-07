#!/usr/bin/env python3
"""Minimal XDVDFS (original Xbox) extractor for redump-style ISOs.
Usage: xiso_extract.py <iso> <outdir> [--list]
"""
import os, struct, sys

SECTOR = 2048
CANDIDATE_OFFSETS = [0x18300000, 0xFD90000, 0x2080000, 0]  # XGD2, XGD1, XGD3, plain xiso
MAGIC = b"MICROSOFT*XBOX*MEDIA"

def find_partition(f):
    for off in CANDIDATE_OFFSETS:
        f.seek(off + 32 * SECTOR)
        if f.read(20) == MAGIC:
            return off
    raise SystemExit("XDVDFS header not found")

def walk(f, base, dir_sector, dir_size, path, out):
    if dir_size == 0:
        return
    f.seek(base + dir_sector * SECTOR)
    data = f.read(dir_size)
    seen = set()
    stack = [0]
    while stack:
        off = stack.pop()
        if off in seen or off + 14 > len(data):
            continue
        seen.add(off)
        left, right, sector, size, attr, nlen = struct.unpack_from("<HHIIBB", data, off)
        if left == 0xFFFF and right == 0xFFFF:
            continue
        name = data[off + 14: off + 14 + nlen].decode("latin-1")
        if left:
            stack.append(left * 4)
        if right:
            stack.append(right * 4)
        full = f"{path}/{name}" if path else name
        if attr & 0x10:
            out.append((full, None, None, attr))
            walk(f, base, sector, size, full, out)
        else:
            out.append((full, sector, size, attr))

def main():
    iso, outdir = sys.argv[1], sys.argv[2]
    list_only = "--list" in sys.argv
    with open(iso, "rb") as f:
        base = find_partition(f)
        f.seek(base + 32 * SECTOR + 20)
        root_sector, root_size = struct.unpack("<II", f.read(8))
        entries = []
        walk(f, base, root_sector, root_size, "", entries)
        entries.sort()
        total = 0
        for full, sector, size, attr in entries:
            if sector is None:
                if not list_only:
                    os.makedirs(os.path.join(outdir, full), exist_ok=True)
                continue
            total += size
            if list_only:
                print(f"{size:12d}  {full}")
                continue
            dst = os.path.join(outdir, full)
            os.makedirs(os.path.dirname(dst) or outdir, exist_ok=True)
            f.seek(base + sector * SECTOR)
            remaining = size
            with open(dst, "wb") as o:
                while remaining:
                    chunk = f.read(min(remaining, 8 << 20))
                    o.write(chunk)
                    remaining -= len(chunk)
        print(f"partition@0x{base:X} files={sum(1 for e in entries if e[1] is not None)} bytes={total}", file=sys.stderr)

if __name__ == "__main__":
    main()
