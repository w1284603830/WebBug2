#!/usr/bin/env python3
"""Tests that need no game files (CI and local).

  python tests/run_tests.py [--bin DIR] [--keep] [--only NAME ...]

  langpatch   a language patch made from synthetic "game" files: applied by langpatch.py and by the launcher, byte
              for byte; a changed source file must be refused by both
  xiso        a synthetic XDVDFS image made by xiso_build.py (plain, and behind a 0x2080000-byte partition offset):
              extracted by xiso_extract.py and by the launcher, byte for byte
  shots       the launcher's offline screenshots (--shot) of every page and of the setup panel; the English UI
              (--ui-lang en, --dump-text) draws no Chinese on any page or panel
  files       the 文件 page's tools (--files-job): save backup and restore, the issue report with its paths hidden
  pads        controllers through SDL3 (--pad-selftest): SDL virtual DualSense, DualShock 4, Switch Pro, generic and
              Xbox 360 pads through input/gamepads.cpp's type detection, button/axis mapping and rumble; and the
              launcher without SDL3.dll beside it (falls back, still draws its pages)
  recomp      recomplauncher.json against the code (its sm2.ini keys, flags and programs, the release script), and the
              launcher's side: --prepare refuses copies that are not the World disc (wrong-input lines on stdout, in
              UTF-8), cleans up a stopped run and leaves sm2.ini alone; RECOMPLAUNCHER=1 turns the update check off
  subtitles   synthetic English cues, voice timing, table layout and invalid inputs
  publish     tools/publish_check.py

--bin is the folder with SM2Launcher.exe (default build/ci/port/loader/RelWithDebInfo); without the launcher only the
Python halves run. Scratch files go to a temporary folder, removed afterwards unless --keep.
"""
import argparse, hashlib, json, os, random, re, shutil, struct, subprocess, sys, tempfile, time
from pathlib import Path

REPO = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
TOOLS = os.path.join(REPO, 'l10n', 'tools')
sys.path.insert(0, TOOLS)
import langpatch   # noqa: E402

PAGES = 7          # launcher.cpp: enum Page
results = []
# the launcher's messages are Chinese: UTF-8 into pipes and logs, best effort on a legacy console
sys.stdout.reconfigure(**({'errors': 'replace'} if sys.stdout.isatty() else {'encoding': 'utf-8'}))


def check(name, ok, detail=''):
    results.append((name, bool(ok), detail))
    print(f"  {'ok  ' if ok else 'FAIL'} {name}{': ' + detail if detail else ''}", flush=True)
    return ok


def write(path, data):
    os.makedirs(os.path.dirname(path), exist_ok=True)
    with open(path, 'wb') as f:
        f.write(data)


def read(path):
    with open(path, 'rb') as f:
        return f.read()


def same_tree(a, b, rels):
    bad = [r for r in rels if not os.path.isfile(os.path.join(b, r)) or read(os.path.join(a, r)) != read(os.path.join(b, r))]
    return not bad, (f'{len(bad)} differ, e.g. {bad[0]}' if bad else f'{len(rels)} files identical')


def launcher_run(exe, args, log=None, timeout=300):
    cmd = [exe] + args + (['--setup-log', log] if log else [])
    r = subprocess.run(cmd, timeout=timeout)
    text = open(log, encoding='utf-8-sig').read().strip() if log and os.path.exists(log) else ''
    return r.returncode, text


# ---------------------------------------------------------------------------------------------------------- langpatch
def test_langpatch(tmp, exe, rng):
    print('langpatch')
    game, lang = os.path.join(tmp, 'game'), os.path.join(tmp, 'lang_built')
    xbe = rng.randbytes(300_000)
    pak = rng.randbytes(65 << 20)        # over 64 MB: the 2048-byte block index, like the real pack
    write(os.path.join(game, 'default.xbe'), xbe)
    write(os.path.join(game, 'data', 'packs', 'amalga_xb.pak'), pak)
    # outputs: a patched XBE (a few changed places, an appended section) and a rebuilt pack (a replaced range, appended data)
    x = bytearray(xbe)
    for off in (0x104, 0x2345, 0x30001):
        x[off:off + 16] = rng.randbytes(16)
    x += rng.randbytes(50_000)
    p = bytearray(pak)
    p[30 << 20:(30 << 20) + 100 * 2048] = rng.randbytes(100 * 2048)
    p += rng.randbytes(700_000)
    write(os.path.join(lang, 'default.xbe'), bytes(x))
    write(os.path.join(lang, 'data', 'packs', 'amalga_xb.pak'), bytes(p))
    write(os.path.join(lang, 'manifest.json'), b'{"language": "zz-Test", "version": "0.0.1"}\n')
    write(os.path.join(lang, 'charset.txt'), 'abc 中文\n'.encode('utf-8'))
    files = [('default.xbe', 'default.xbe'), ('data/packs/amalga_xb.pak', 'data/packs/amalga_xb.pak'),
             ('manifest.json', ''), ('charset.txt', '')]
    rels = [os.path.join(*f.split('/')) for f, _ in files]
    patch = os.path.join(tmp, 'zz-Test.sm2p')
    t = time.time()
    blob, report = langpatch.make(patch, lang, game, dict(format=1, language='zz-Test', version='0.0.1'), files)
    new = sum(r['new_bytes'] for r in report)
    check('make', new < 2_000_000, f'{len(blob):,} bytes, {new:,} new, {time.time() - t:.1f} s')

    out_py = os.path.join(tmp, 'lang_py')
    langpatch.apply(patch, game, out_py)
    check('apply (python)', *same_tree(lang, out_py, rels))
    if exe:
        out_l = os.path.join(tmp, 'lang_launcher')
        rc, log = launcher_run(exe, ['--setup-patch', patch, game, out_l], os.path.join(tmp, 'patch.log'))
        ok, detail = same_tree(lang, out_l, rels)
        check('apply (launcher)', rc == 0 and ok, f'exit {rc}, {detail}; {log.splitlines()[-1] if log else "no log"}')
        left = [n for _, _, fs in os.walk(out_l) for n in fs if n.endswith('.tmp')]
        check('no .tmp left (launcher)', not left, ', '.join(left))

    # a source that is not the expected original must be refused
    bad = os.path.join(tmp, 'game_bad')
    shutil.copytree(game, bad)
    with open(os.path.join(bad, 'default.xbe'), 'r+b') as f:
        f.seek(1000); f.write(b'\xff')
    try:
        langpatch.apply(patch, bad, os.path.join(tmp, 'lang_bad_py'))
        check('refuses a changed source (python)', False)
    except SystemExit as e:
        check('refuses a changed source (python)', True, str(e))
    if exe:
        rc, log = launcher_run(exe, ['--setup-patch', patch, bad, os.path.join(tmp, 'lang_bad_l')],
                               os.path.join(tmp, 'patch_bad.log'))
        check('refuses a changed source (launcher)', rc != 0, log.splitlines()[-1] if log else f'exit {rc}')
    # a truncated patch must be refused
    cut = os.path.join(tmp, 'cut.sm2p')
    write(cut, blob[:len(blob) // 2])
    try:
        langpatch.read(cut)
        check('refuses a truncated patch (python)', False)
    except ValueError:
        check('refuses a truncated patch (python)', True)
    if exe:
        rc, log = launcher_run(exe, ['--setup-patch', cut, game, os.path.join(tmp, 'lang_cut_l')],
                               os.path.join(tmp, 'patch_cut.log'))
        check('refuses a truncated patch (launcher)', rc != 0, log.splitlines()[-1] if log else f'exit {rc}')


# --------------------------------------------------------------------------------------------------------------- xiso
def test_xiso(tmp, exe, rng):
    print('xiso')
    src = os.path.join(tmp, 'disc')
    rels = []

    def add(rel, data):
        write(os.path.join(src, rel), data); rels.append(rel)
    add('default.xbe', rng.randbytes(200_001))
    add(os.path.join('data', 'packs', 'amalga_xb.pak'), rng.randbytes(3 << 20))
    add('Alpha.TXT', b'upper and lower case names sort without case\n')
    add('beta.txt', b'')
    for i in range(150):                 # a directory over one sector: the tree spans sectors
        add(os.path.join('media', 'many', f'file_{i:03d}_{"x" * (i % 23)}.bin'), rng.randbytes(rng.randrange(0, 5000)))
    for d in range(4):
        add(os.path.join('deep', *[f'level{k}' for k in range(d + 1)], 'leaf.dat'), rng.randbytes(777 * (d + 1)))

    iso = os.path.join(tmp, 'disc.iso')
    r = subprocess.run([sys.executable, '-I', os.path.join(TOOLS, 'xiso_build.py'), iso, src], capture_output=True, text=True)
    if not check('build', r.returncode == 0 and os.path.isfile(iso), (r.stderr or r.stdout).strip()[-200:]):
        return
    offset_iso = os.path.join(tmp, 'disc_offset.iso')   # the XDVDFS partition behind a 0x2080000-byte video partition
    with open(offset_iso, 'wb') as o, open(iso, 'rb') as i:
        o.truncate(0x2080000); o.seek(0x2080000); shutil.copyfileobj(i, o)

    for label, image in (('plain', iso), ('offset 0x2080000', offset_iso)):
        out_py = os.path.join(tmp, f'x_py_{len(label)}')
        r = subprocess.run([sys.executable, '-I', os.path.join(TOOLS, 'xiso_extract.py'), image, out_py],
                           capture_output=True, text=True)
        ok, detail = same_tree(src, out_py, rels)
        check(f'extract {label} (python)', r.returncode == 0 and ok, detail)
        if exe:
            out_l = os.path.join(tmp, f'x_l_{len(label)}')
            rc, log = launcher_run(exe, ['--setup-extract', image, out_l], os.path.join(tmp, f'x_{len(label)}.log'))
            ok, detail = same_tree(src, out_l, rels)
            check(f'extract {label} (launcher)', rc == 0 and ok, f'exit {rc}, {detail}')
    junk = os.path.join(tmp, 'junk.iso')
    write(junk, rng.randbytes(1 << 20))
    if exe:
        rc, log = launcher_run(exe, ['--setup-extract', junk, os.path.join(tmp, 'x_junk')], os.path.join(tmp, 'junk.log'))
        check('refuses a file without XDVDFS (launcher)', rc != 0, log.splitlines()[-1] if log else f'exit {rc}')


# -------------------------------------------------------------------------------------------------------------- shots
def test_shots(tmp, exe):
    print('shots')
    try:
        from PIL import Image
    except ImportError:
        Image = None
    port = os.path.join(tmp, 'port_empty')       # no game, no sm2.ini: what a new player sees
    os.makedirs(port, exist_ok=True)
    cases = [(f'page{p}', f'0:page={p}') for p in range(PAGES)] + [('setup', f'0:page={PAGES - 1};0.1:setup')]
    for name, script in cases:
        png = os.path.join(tmp, f'shot_{name}.png')
        r = subprocess.run([exe, '--shot', png, '--dir', port, '--script', script, '--seconds', '1.5'], timeout=120)
        ok = r.returncode == 0 and os.path.isfile(png)
        detail = f'exit {r.returncode}'
        if ok and Image:
            im = Image.open(png).convert('L')
            lo, hi = im.getextrema()
            ok = hi - lo > 64 and im.width >= 640
            detail = f'{im.width}x{im.height}, contrast {hi - lo}'
        check(f'shot {name}', ok, detail)
    left = [n for n in os.listdir(port)]
    check('offline mode writes nothing', not left, ', '.join(left))
    # the English UI: every string drawn on every page and panel, no Chinese apart from the language names
    allowed = {'简体中文', '启动器语言'}
    cjk = re.compile('[　-〿一-鿿＀-￯]')
    panels = [('keys', '0:page=2;0.1:focus=2;0.2:key=enter'), ('pad', '0:page=2;0.1:focus=1;0.2:key=enter'),
              ('palette', '0:palette')]
    for lang in ('en', 'zh-Hans'):
        drawn = set()
        for name, script in cases + panels:
            dump = os.path.join(tmp, f'text_{lang}_{name}.txt')
            r = subprocess.run([exe, '--ui-lang', lang, '--shot', os.path.join(tmp, f'shot_{lang}_{name}.png'), '--dir', port,
                                '--script', script, '--seconds', '1', '--dump-text', dump], timeout=120)
            if r.returncode == 0 and os.path.isfile(dump):
                drawn |= set(read(dump).decode('utf-8').splitlines())
        if lang == 'en':
            bad = sorted(s for s in drawn if cjk.search(s) and s not in allowed)
            check('English UI has no Chinese', len(drawn) > 100 and not bad, f'{len(drawn)} strings' + ('; ' + ' | '.join(bad[:8]) if bad else ''))
        else:
            check('Chinese UI', any('画质' == s for s in drawn) and any('开始游戏' == s for s in drawn), f'{len(drawn)} strings')


# -------------------------------------------------------------------------------------------------------------- files
def test_files(tmp, exe, rng):
    """文件 page: save backup and restore, the issue report (paths hidden)."""
    import zipfile
    print('files')
    port = os.path.join(tmp, 'port_files')
    saves = os.path.join(port, 'savedata')
    write(os.path.join(saves, 'Partition0.raw'), rng.randbytes(2560))
    write(os.path.join(saves, 'Partition1', 'UDATA', '4156002b', 'slot1', 'save.bin'), rng.randbytes(4000))
    os.makedirs(os.path.join(saves, 'Partition2'), exist_ok=True)
    home = os.environ.get('USERPROFILE') or os.path.expanduser('~')
    write(os.path.join(port, 'sm2.ini'), (f'game_language = en\ngame_path = {home}\\Games\\Spider Man 2\nvolume = 0.80\n').encode())
    write(os.path.join(port, 'sm2.log'), (f'started from {port}\\sm2.exe\nsave {port}\\savedata\\Partition1\n'
                                          f'shader cache {home}\\AppData\\Local\\x\n').encode())
    write(os.path.join(port, 'sm2_crash.dmp'), b'MDMP' + rng.randbytes(1000))
    log = os.path.join(tmp, 'files.log')

    def job(kind, arg='-'):
        rc, text = launcher_run(exe, ['--dir', port, '--files-job', kind, arg], log)
        return rc, text

    rc, text = job('backup')
    bdir = os.path.join(port, 'backups')
    names = sorted(os.listdir(bdir)) if os.path.isdir(bdir) else []
    ok = rc == 0 and len(names) == 1
    if ok:
        rels = [os.path.relpath(os.path.join(d, n), saves) for d, _, fs in os.walk(saves) for n in fs]
        ok, detail = same_tree(saves, os.path.join(bdir, names[0]), rels)
        check('backup', ok and os.path.isdir(os.path.join(bdir, names[0], 'Partition2')), f'{names[0]}: {detail}')
    else:
        check('backup', False, text)
    if not ok:
        return
    backup = os.path.join(bdir, names[0])
    before = read(os.path.join(saves, 'Partition1', 'UDATA', '4156002b', 'slot1', 'save.bin'))
    write(os.path.join(saves, 'Partition1', 'UDATA', '4156002b', 'slot1', 'save.bin'), b'changed after the backup')
    time.sleep(1.1)   # backup names carry the second
    rc, text = job('restore', backup)
    after = read(os.path.join(saves, 'Partition1', 'UDATA', '4156002b', 'slot1', 'save.bin'))
    names2 = sorted(os.listdir(bdir))
    check('restore', rc == 0 and after == before and any(n.endswith('-before-restore') for n in names2)
          and not os.path.exists(saves + '.old') and not os.path.exists(saves + '.partial'), f'{text}; backups: {names2}')
    rc, text = job('restore', os.path.join(tmp, 'disc'))      # not a save folder
    check('restore refuses a non-save folder', rc != 0, text)

    rc, text = job('report')
    rdir = os.path.join(port, 'reports')
    zips = [n for n in os.listdir(rdir) if n.endswith('.zip')] if os.path.isdir(rdir) else []
    if not check('report written', rc == 0 and len(zips) == 1, text):
        return
    with zipfile.ZipFile(os.path.join(rdir, zips[0])) as z:
        bad = z.testzip()
        names = z.namelist()
        texts = {n: z.read(n).decode('utf-8', 'replace') for n in names if n != 'sm2_crash.dmp'}
        dmp_ok = z.read('sm2_crash.dmp') == read(os.path.join(port, 'sm2_crash.dmp')) if 'sm2_crash.dmp' in names else False
    check('report entries', bad is None and set(names) == {'info.txt', 'sm2.ini', 'sm2.log', 'sm2_crash.dmp'} and dmp_ok,
          ', '.join(names))
    leaks = [n for n, t in texts.items() if port.lower() in t.lower() or home.lower() in t.lower()]
    check('report hides paths', not leaks and 'game_path = <set>' in texts.get('sm2.ini', '') and
          '<port>' in texts.get('sm2.log', '') and '<home>' in texts.get('sm2.log', ''), ', '.join(leaks))


# ----------------------------------------------------------------------------------------------------- recomplauncher
def test_recomp(tmp, exe, rng):
    """recomplauncher.json against the code, --prepare's refusals, no update check under RecompLauncher. A real setup
    (copy, Simplified Chinese, 'Already built') needs the game, so it is not here."""
    print('recomp')
    man = json.loads(read(os.path.join(REPO, 'recomplauncher.json')).decode('utf-8'))
    ini_h = read(os.path.join(REPO, 'port', 'loader', 'src', 'sm2_ini.h')).decode('utf-8')
    launcher_src = read(os.path.join(REPO, 'port', 'loader', 'launcher', 'launcher.cpp')).decode('utf-8')
    keys = set(man['config'][0].get('new', {}))
    for s in man.get('settings', []):
        keys |= set(s.get('defaults', {}))
        for c in s.get('choices', []):
            keys |= set(c.get('set', {}))
    unknown = sorted(k for k in keys if f'k == "{k}"' not in ini_h)
    check('manifest: settings are sm2.ini keys', man.get('format') == 1 and keys and not unknown,
          ', '.join(unknown) if unknown else f'{len(keys)} keys')
    flags = sorted({a.split('=')[0] + ('=' if '=' in a else '') for a in man['prepare']['args'] if a.startswith('--')})
    missing = [f for f in flags if f'L"{f}"' not in launcher_src]
    check('manifest: prepare flags exist', flags and not missing, ', '.join(missing or flags))
    check('manifest: in every release zip', "'recomplauncher.json'" in read(os.path.join(REPO, 'tools', 'make_release.ps1')).decode('utf-8'))
    if not exe:
        return
    progs = man['start']['program'] + man['prepare']['program']
    absent = [p for p in progs if not os.path.isfile(os.path.join(os.path.dirname(exe), p))]
    check('manifest: its programs are built', not absent, ', '.join(absent or progs))

    def prepare(port, *args, lang='en'):
        r = subprocess.run([exe, '--dir', port, '--ui-lang', lang, '--prepare', *args], capture_output=True, timeout=300)
        try:
            lines = r.stdout.decode('utf-8').splitlines()
        except UnicodeDecodeError:
            lines = ['(not UTF-8)']
        return r.returncode, lines

    port = os.path.join(tmp, 'port_recomp')
    ini = b'game_language = en\nvolume = 0.80\n'
    write(os.path.join(port, 'sm2.ini'), ini)
    write(os.path.join(port, 'game.partial', 'default.xbe'), b'left by a stopped run')
    write(os.path.join(port, 'lang', 'zh-Hans.partial', 'manifest.json'), b'{}')
    rc, lines = prepare(port)
    check('prepare: no copy, no game folder', rc != 0 and lines and re.match(r'progress 0 \S', lines[0])
          and not lines[-1].startswith('wrong-input'), f'exit {rc}: ' + ' | '.join(lines[-2:]))
    check('prepare: cleans up a stopped run', not os.path.exists(os.path.join(port, 'game.partial'))
          and not os.path.exists(os.path.join(port, 'lang', 'zh-Hans.partial')))

    disc = os.path.join(tmp, 'recomp_disc')              # an Xbox image, but not Spider-Man 2 (World)
    write(os.path.join(disc, 'default.xbe'), rng.randbytes(50_000))
    write(os.path.join(disc, 'media', 'a.bin'), rng.randbytes(3000))
    iso = os.path.join(tmp, 'recomp_disc.iso')
    r = subprocess.run([sys.executable, '-I', os.path.join(TOOLS, 'xiso_build.py'), iso, disc], capture_output=True, text=True)
    junk = os.path.join(tmp, 'recomp_junk.iso')
    write(junk, rng.randbytes(1 << 20))
    cases = [('another Xbox disc', f'--game={iso}', 'en'), ('another game folder', f'--game={disc}', 'en'),
             ('another game folder, Chinese UI', f'--game={disc}', 'zh-Hans'), ('not an Xbox image', f'--game={junk}', 'en'),
             ('a missing file', '--game=' + os.path.join(tmp, 'nowhere.iso'), 'en')]
    for name, arg, lang in cases:
        if 'disc' in name and r.returncode != 0:
            check(f'prepare: refuses {name}', False, 'xiso_build.py failed: ' + (r.stderr or r.stdout).strip()[-200:])
            continue
        rc, lines = prepare(port, arg, lang=lang)
        last = lines[-1] if lines else ''
        ok = rc != 0 and last.startswith('wrong-input game ') and len(last) > len('wrong-input game ') + 5
        if lang == 'zh-Hans':
            ok = ok and re.search('[一-鿿]', last) is not None
        check(f'prepare: refuses {name}', ok, f'exit {rc}: {last}')
    left = sorted(set(os.listdir(port)) - {'sm2.ini', 'lang'})
    check('prepare: leaves sm2.ini alone, writes nothing on a refusal', read(os.path.join(port, 'sm2.ini')) == ini and not left,
          ', '.join(left))

    env = dict(os.environ, RECOMPLAUNCHER='1')
    log = os.path.join(tmp, 'recomp_update.log')
    r = subprocess.run([exe, '--dir', port, '--files-job', 'update', '-', '--setup-log', log], timeout=60, env=env)
    text = read(log).decode('utf-8-sig').strip() if os.path.exists(log) else ''
    check('RECOMPLAUNCHER=1: no update check', r.returncode == 0 and 'managed by RecompLauncher' in text, text)
    dump = os.path.join(tmp, 'recomp_files.txt')
    r = subprocess.run([exe, '--ui-lang', 'en', '--shot', os.path.join(tmp, 'recomp_files.png'), '--dir', port, '--script',
                        f'0:page={PAGES - 1}', '--seconds', '1', '--dump-text', dump], timeout=120, env=env)
    drawn = read(dump).decode('utf-8') if os.path.exists(dump) else ''
    check('RECOMPLAUNCHER=1: Files page says who updates', r.returncode == 0 and 'RecompLauncher keeps this up to date' in drawn)


# --------------------------------------------------------------------------------------------------------------- pads
def test_pads(tmp, exe):
    print('pads')
    log = os.path.join(tmp, 'pads.log')
    sdl = os.path.join(os.path.dirname(exe), 'SDL3.dll')
    if not check('SDL3.dll beside the launcher', os.path.isfile(sdl), sdl):
        return
    r = subprocess.run([exe, '--pad-selftest', log], timeout=120)
    lines = read(log).decode('utf-8', 'replace').splitlines() if os.path.isfile(log) else []
    fails = [l for l in lines if not l.startswith('ok')]
    check('virtual controllers', r.returncode == 0 and len(lines) >= 14 and not fails,
          f'exit {r.returncode}, {len(lines)} checks' + ('; ' + '; '.join(fails) if fails else ''))
    # without SDL3.dll: the self-test says so, the launcher still runs (PlayStation pads over HID)
    alone = os.path.join(tmp, 'no_sdl')
    os.makedirs(alone, exist_ok=True)
    shutil.copy2(exe, alone)
    exe2 = os.path.join(alone, os.path.basename(exe))
    r = subprocess.run([exe2, '--pad-selftest', log], timeout=120)
    text = read(log).decode('utf-8', 'replace') if os.path.isfile(log) else ''
    check('self-test without SDL3.dll fails cleanly', r.returncode == 1 and 'SDL3.dll' in text, text.strip())
    png = os.path.join(tmp, 'shot_no_sdl.png')
    port = os.path.join(tmp, 'port_no_sdl')
    os.makedirs(port, exist_ok=True)
    r = subprocess.run([exe2, '--shot', png, '--dir', port, '--script', '0:page=2', '--seconds', '1'], timeout=120)
    check('launcher runs without SDL3.dll', r.returncode == 0 and os.path.isfile(png), f'exit {r.returncode}')


def test_subtitles(tmp, exe):
    import subs_en
    from unittest.mock import patch
    print('subtitles')
    loc = Path(tmp) / 'timings'
    src = Path(tmp) / 'transcript'
    write(loc / 'subs' / 'cutscenes.csv', b'scene,type,seg,start,end,chinese\nROOM,scene,1,00:02,00:04,x\n'
                                         b'ROOM,scene,2,00:04,00:05,\n')
    write(loc / 'subs' / 'dialogue.csv', b'id,type,seconds,chinese\nTEST,story,0.4,x\n')
    write(src / 'cutscenes.csv', b'scene,seg,english_fixed,english_asr\nroom,1,Corrected.,Draft.\n')
    with patch.object(subs_en.paths, 'LOC', loc):
        write(src / 'dialogue.csv', b'id,english\nTEST,Short.\n')
        data, stats = subs_en.build(src, sounds={b'ROOM', b'TEST'})
        try:
            subs_en.build(src, sounds={b'ROOM'})
        except ValueError as e:
            check('reject unknown voice', 'TEST' in str(e))
        else:
            check('reject unknown voice', False)
        check('timing keys and corrections', stats['sounds'] == stats['cues'] == 2 and
              b'Corrected.\0' in data and b'Draft.' not in data and b'Short.\0' in data)
        header = struct.unpack_from('<4sIIII', data)
        check('ZSB1 layout and minimum duration', header == (b'ZSB1', 2, 20, 52, 76) and
              struct.unpack_from('<ff', data, 52) == (2, 4) and struct.unpack_from('<ff', data, 64) == (0, 1.5))
        for why, rows in [('empty', b'TEST,\n'), ('duplicate', b'TEST,one\ntest,two\n')]:
            write(src / 'dialogue.csv', b'id,english\n' + rows)
            try:
                subs_en.build(src)
            except ValueError:
                check('reject ' + why, True)
            else:
                check('reject ' + why, False)
    # A synthetic uppercase disc dictionary exercises both COPY variants and
    # punctuation absent from the dictionary. Keep the offsets nonzero.
    game, lang = Path(tmp) / 'en_game', Path(tmp) / 'en_lang'
    patch_file = Path(tmp) / 'en.sm2p'
    rel = 'data/packs/amalga_xb.pak'
    write(game / rel, b'prefix\0CORRECTED\0SHORT\0')
    write(lang / 'SUBS_EN.bin', data)
    blob, _ = langpatch.make(patch_file, lang, game, dict(language='en'), [('SUBS_EN.bin', rel)],
                             differ=lambda s, d, _: subs_en.caption_ops(d, s[7:], 7))
    _, (f,) = langpatch.read(patch_file)
    check('caption delta references disc text', {k for k, _, _ in f['ops']} == {0, 1, 2}
          and b'Corrected' not in blob and b'Short' not in blob)
    out = Path(tmp) / 'en_out'
    langpatch.apply(patch_file, game, out)
    check('caption patch (python)', read(out / 'SUBS_EN.bin') == data)
    if exe:
        native = Path(tmp) / 'en_native'
        rc, log = launcher_run(exe, ['--setup-patch', patch_file, game, native], Path(tmp) / 'en.log')
        check('caption patch (launcher)', rc == 0 and read(native / 'SUBS_EN.bin') == data, log)
    patches = Path(REPO) / 'l10n/patches'
    meta, (en,) = langpatch.read(patches / 'en.sm2p')
    _, chinese = langpatch.read(patches / 'zh-Hans.sm2p')
    pak = next(f for f in chinese if f['source'] == rel)
    check('release captions use the same World pack as Chinese',
          meta['language'] == 'en' and meta['base_xbe_sha256'] == subs_en.paths.WORLD_XBE_SHA256
          and en['out'] == 'SUBS_EN.bin' and en['source'] == rel and en['source_sha256'] == pak['source_sha256']
          and sum(n for _, _, n in en['ops']) == en['size'] and any(k == langpatch.COPY_LOWER for k, _, _ in en['ops']))
    text = ('Keep the jump button together. ' * 12).strip()
    cues = subs_en.divide(text, 0, 20)
    check('long tutorial keeps controls, timing and words', len(cues) > 1 and
          ' '.join(c[2][0] for c in cues) == text and sum(c[2][0].count('jump button') for c in cues) == 12 and
          cues[0][0] == 0 and cues[-1][1] == 20 and all(a[1] == b[0] for a, b in zip(cues, cues[1:])))
    transcript = src / 'segments.json'
    write(transcript, b'{"segments":[{"text":"First","end":2},{"text":"second","end":6}]}')
    check('ASR boundaries only on a match', subs_en.voice('First second', 6, transcript) ==
          [(0, 2, ['First']), (2, 6, ['second'])] and
          subs_en.voice('First third', 6, transcript) == [(0, 6, ['First third'])])


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--bin', default=os.path.join(REPO, 'build', 'ci', 'port', 'loader', 'RelWithDebInfo'))
    ap.add_argument('--keep', action='store_true')
    ap.add_argument('--only', nargs='*', default=None)
    a = ap.parse_args()
    exe = os.path.join(a.bin, 'SM2Launcher.exe')
    if not os.path.isfile(exe):
        print(f'no launcher in {a.bin}: only the Python halves run')
        exe = None
    want = set(a.only) if a.only else {'langpatch', 'xiso', 'shots', 'files', 'pads', 'recomp', 'subtitles', 'publish'}
    tmp = tempfile.mkdtemp(prefix='webbug2-tests-')
    rng = random.Random(20261207)
    try:
        if 'langpatch' in want:
            test_langpatch(tmp, exe, rng)
        if 'xiso' in want:
            test_xiso(tmp, exe, rng)
        if 'shots' in want and exe:
            test_shots(tmp, exe)
        if 'files' in want and exe:
            test_files(tmp, exe, rng)
        if 'pads' in want and exe:
            test_pads(tmp, exe)
        if 'recomp' in want:
            test_recomp(tmp, exe, rng)
        if 'subtitles' in want:
            test_subtitles(tmp, exe)
        if 'publish' in want:
            print('publish')
            r = subprocess.run([sys.executable, '-I', os.path.join(REPO, 'tools', 'publish_check.py')],
                               capture_output=True, text=True, cwd=REPO)
            check('publish_check', r.returncode == 0, r.stdout.strip().splitlines()[-1] if r.stdout.strip() else r.stderr)
    finally:
        if a.keep:
            print('kept', tmp)
        else:
            shutil.rmtree(tmp, ignore_errors=True)
    failed = [n for n, ok, _ in results if not ok]
    print(f'{len(results) - len(failed)}/{len(results)} passed' + (': failed ' + ', '.join(failed) if failed else ''))
    sys.exit(1 if failed else 0)


if __name__ == '__main__':
    main()
