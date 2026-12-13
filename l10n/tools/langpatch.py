#!/usr/bin/env python3
"""The language patch: turns the player's own World disc files into the PC port's lang\\<language> folder.

A patch holds, per output file, COPY ranges of an original game file and the new bytes (Chinese font atlas, string
table, injected code). It holds no block of game data. The launcher applies it (port/loader/launcher/gamesetup.h,
same format); this module makes, applies and checks it.

  python -I l10n/tools/langpatch.py make  [OUT.sm2p]          from <work>/zh_build/pc_lang/zh-Hans and the game folder
  python -I l10n/tools/langpatch.py apply PATCH GAME_DIR OUT_DIR
  python -I l10n/tools/langpatch.py info  PATCH

Format (little endian; all sizes in bytes):
  'SM2LPAT1'  u32 meta_len  meta (UTF-8 JSON: language, version, base_xbe_sha256 ...)  u32 file_count
  per file:   u16 n  out path (UTF-8, '/' separated, relative to the language folder)
              u16 n  source path relative to the game folder ('' = no source)
              u64 source size  32 source SHA-256 (zeros without a source)
              u64 output size  32 output SHA-256
              u32 op_count, then ops:  u8 0 COPY u64 source offset u64 length
                                       u8 1 DATA u64 length, the bytes
                                       u8 2 COPY_LOWER like COPY, folding ASCII A-Z to a-z
"""
import hashlib, json, os, struct, sys

MAGIC = b'SM2LPAT1'
COPY, DATA, COPY_LOWER = 0, 1, 2


def sha256_bytes(b):
    return hashlib.sha256(b).digest()


def diff(src, dst, block):
    """COPY/DATA ops turning src into dst. Source blocks are indexed at multiples of `block`; matches extend while the
    following blocks keep matching (the rebuilt pack keeps the original's layout and appends; the patched XBE changes
    a few places and appends a section)."""
    index = {}
    for off in range(0, len(src) - block + 1, block):
        index.setdefault(hashlib.blake2b(src[off:off + block], digest_size=8).digest(), off)
    ops = []

    def emit(kind, a, n):
        if ops and ops[-1][0] == kind and n:
            k, a0, n0 = ops[-1]
            if kind == DATA and a0 + n0 == a:
                ops[-1] = (DATA, a0, n0 + n); return
            if kind == COPY and a0 + n0 == a:
                ops[-1] = (COPY, a0, n0 + n); return
        if n:
            ops.append((kind, a, n))

    pos, run = 0, None   # run: source offset matching dst[pos]
    while pos < len(dst):
        n = min(block, len(dst) - pos)
        chunk = dst[pos:pos + n]
        if run is not None and src[run:run + n] == chunk:
            emit(COPY, run, n); run += n; pos += n; continue
        run = None
        if n == block:
            cand = index.get(hashlib.blake2b(chunk, digest_size=8).digest())
            if cand is not None and src[cand:cand + n] == chunk:
                emit(COPY, cand, n); run = cand + n; pos += n; continue
        emit(DATA, pos, n); pos += n
    return ops


def make(out_path, lang_dir, game_dir, meta, files, differ=diff):
    """files: [(out relative path, source relative path or '')]."""
    parts = [MAGIC]
    mj = json.dumps(meta, ensure_ascii=False, sort_keys=True).encode('utf-8')
    parts += [struct.pack('<I', len(mj)), mj, struct.pack('<I', len(files))]
    report = []
    for rel, src_rel in files:
        dst = open(os.path.join(lang_dir, rel), 'rb').read()
        src = open(os.path.join(game_dir, src_rel), 'rb').read() if src_rel else b''
        ops = differ(src, dst, 2048 if len(dst) > (64 << 20) else 64) if src else [(DATA, 0, len(dst))]
        r, s = rel.encode('utf-8'), src_rel.encode('utf-8')
        parts += [struct.pack('<H', len(r)), r, struct.pack('<H', len(s)), s,
                  struct.pack('<Q', len(src)), sha256_bytes(src) if src else bytes(32),
                  struct.pack('<Q', len(dst)), sha256_bytes(dst), struct.pack('<I', len(ops))]
        new = 0
        for kind, a, n in ops:
            if kind in (COPY, COPY_LOWER):
                parts.append(struct.pack('<BQQ', kind, a, n))
            elif kind == DATA:
                parts += [struct.pack('<BQ', DATA, n), dst[a:a + n]]
                new += n
            else:
                raise ValueError('bad op')
        report.append(dict(file=rel, source=src_rel, size=len(dst), ops=len(ops), new_bytes=new))
    blob = b''.join(parts)
    os.makedirs(os.path.dirname(os.path.abspath(out_path)), exist_ok=True)
    open(out_path, 'wb').write(blob)
    return blob, report


class Reader:
    def __init__(self, b):
        self.b, self.p = b, 0

    def take(self, n):
        v = self.b[self.p:self.p + n]
        if len(v) != n:
            raise ValueError('patch truncated')
        self.p += n
        return v

    def u(self, fmt):
        return struct.unpack('<' + fmt, self.take(struct.calcsize('<' + fmt)))[0]


def read(path):
    """-> (meta, [file dict with ops: (kind, source offset or data bytes, length)])"""
    r = Reader(open(path, 'rb').read())
    if r.take(8) != MAGIC:
        raise ValueError('not a language patch')
    meta = json.loads(r.take(r.u('I')).decode('utf-8'))
    files = []
    for _ in range(r.u('I')):
        f = dict(out=r.take(r.u('H')).decode('utf-8'), source=r.take(r.u('H')).decode('utf-8'))
        f['source_size'], f['source_sha256'] = r.u('Q'), r.take(32).hex()
        f['size'], f['sha256'] = r.u('Q'), r.take(32).hex()
        ops = []
        for _ in range(r.u('I')):
            kind = r.u('B')
            if kind in (COPY, COPY_LOWER):
                ops.append((kind, r.u('Q'), r.u('Q')))
            elif kind == DATA:
                n = r.u('Q'); ops.append((DATA, r.take(n), n))
            else:
                raise ValueError('bad op')
        f['ops'] = ops
        files.append(f)
    if r.p != len(r.b):
        raise ValueError('trailing bytes')
    return meta, files


def apply(path, game_dir, out_dir):
    meta, files = read(path)
    for f in files:
        src = b''
        if f['source']:
            src = open(os.path.join(game_dir, f['source']), 'rb').read()
            if len(src) != f['source_size'] or hashlib.sha256(src).hexdigest() != f['source_sha256']:
                raise SystemExit(f"{f['source']}: not the expected original (Spider-Man 2 World)")
        out = bytearray()
        for kind, a, n in f['ops']:
            chunk = a if kind == DATA else src[a:a + n]
            out += chunk.lower() if kind == COPY_LOWER else chunk
        if len(out) != f['size'] or hashlib.sha256(out).hexdigest() != f['sha256']:
            raise SystemExit(f"{f['out']}: result differs from the patch's hash")
        p = os.path.join(out_dir, *f['out'].split('/'))
        os.makedirs(os.path.dirname(p), exist_ok=True)
        open(p + '.tmp', 'wb').write(out)
        os.replace(p + '.tmp', p)
    return meta, files


def main():
    a = sys.argv[1:]
    if a and a[0] == 'make':
        sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
        import paths
        paths.check_game()
        man = json.load(open(os.path.join(paths.PC_LANG, 'manifest.json'), encoding='utf-8'))
        out = a[1] if len(a) > 1 else os.path.join(paths.PATCHES, f"{man['language']}.sm2p")
        meta = dict(format=1, language=man['language'], version=man['version'], game='Spider-Man 2 (World)',
                    base_xbe_sha256=man['base_xbe_sha256'], xbe_sha256=man['xbe_sha256'], pak_sha256=man['pak_sha256'])
        files = [('default.xbe', 'default.xbe'), ('data/packs/amalga_xb.pak', 'data/packs/amalga_xb.pak'),
                 ('manifest.json', ''), ('charset.txt', '')]
        blob, report = make(out, paths.PC_LANG, paths.GAME, meta, files)
        # check: apply into a scratch folder and compare with the build
        chk = os.path.join(paths.WORK, 'patch_check')
        apply(out, paths.GAME, chk)
        for rel, _ in files:
            assert open(os.path.join(chk, rel), 'rb').read() == open(os.path.join(paths.PC_LANG, rel), 'rb').read(), rel
        print(json.dumps(dict(patch=out, bytes=len(blob), sha256=hashlib.sha256(blob).hexdigest(), files=report),
                         indent=1))
    elif a and a[0] == 'apply' and len(a) == 4:
        meta, files = apply(a[1], a[2], a[3])
        print('applied', meta.get('language'), meta.get('version'), 'files:', len(files))
    elif a and a[0] == 'info' and len(a) == 2:
        meta, files = read(a[1])
        print(json.dumps(meta, ensure_ascii=False, indent=1))
        for f in files:
            new = sum(n for k, _, n in f['ops'] if k == DATA)
            print(f"{f['out']}: {f['size']} bytes, {len(f['ops'])} ops, {new} new bytes, from {f['source'] or '-'}")
    else:
        print(__doc__)
        sys.exit(2)


if __name__ == '__main__':
    main()
