#!/usr/bin/env python3
"""Extract an XISO and compare every file with its source (the game folder plus overrides)."""
import hashlib, os, shutil, subprocess, sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import paths  # noqa: E402


def sha1(p):
    x = hashlib.sha1()
    with open(p, 'rb') as f:
        for c in iter(lambda: f.read(8 << 20), b''):
            x.update(c)
    return x.hexdigest()


def main():
    iso = sys.argv[1]
    over = dict(a.split('=', 1) for a in sys.argv[2:])
    tmp = os.path.join(paths.WORK, 'iso_verify')
    shutil.rmtree(tmp, ignore_errors=True)
    subprocess.run([sys.executable, os.path.join(paths.TOOLS, 'xiso_extract.py'), iso, tmp], check=True)
    n = bad = 0
    for dp, dn, fn in os.walk(tmp):
        for f in fn:
            rel = os.path.relpath(os.path.join(dp, f), tmp).replace(os.sep, '/')
            src = over.get(rel, os.path.join(paths.GAME, rel))
            n += 1
            if sha1(os.path.join(dp, f)) != sha1(src):
                bad += 1
                print('MISMATCH', rel)
    shutil.rmtree(tmp, ignore_errors=True)
    print('files', n, 'mismatches', bad)
    return 1 if bad else 0


if __name__ == '__main__':
    sys.exit(main())
