#!/usr/bin/env python3
"""Build the Simplified Chinese language files from the player's own World disc files and the translations in l10n/loc.

  python -I -X utf8 l10n/tools/build_zh.py [version] [--iso]
    version   default: l10n/loc/VERSION
    --iso     also an Xbox disc image: <work>/out/Spider-Man 2 (World) [CHS <version>].iso (verified file by file)

Steps: read the game's text (prepare_src) -> merge translations -> charset -> string table -> CJK atlas -> subtitles
       -> pak -> patch code (MSVC x86, patch/build.bat) -> patched XBE -> <work>/zh_build/pc_lang/zh-Hans, the PC
       port's lang\\zh-Hans folder (patched default.xbe, data/packs/amalga_xb.pak, manifest.json, charset.txt).
Needs Python 3.10+ with Pillow and numpy, Visual Studio with the C++ x86 tools, and Noto Sans SC (paths.py).
Players do not run this: they get the same files from the language patch (langpatch.py make) in the launcher.
"""
import hashlib, json, os, shutil, subprocess, sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import paths  # noqa: E402

PY = sys.executable


def run(*cmd, **kw):
    print('>>', ' '.join(cmd), flush=True)
    subprocess.run(list(cmd), check=True, **kw)


def tool(name, *args):
    run(PY, '-I', '-X', 'utf8', os.path.join(paths.TOOLS, name), *args,
        env=dict(os.environ, PYTHONIOENCODING='utf-8'))


def pc_lang(ver):
    """The PC port's language folder: the patched XBE, the patched pack and a manifest the loader checks (the XBE's
    hash, and that it was made from the World build its address tables fit)."""
    out = paths.PC_LANG
    os.makedirs(os.path.join(out, 'data', 'packs'), exist_ok=True)
    shutil.copyfile(os.path.join(paths.BUILD, 'default.xbe'), os.path.join(out, 'default.xbe'))
    shutil.copyfile(os.path.join(paths.BUILD, 'amalga_xb.pak'), os.path.join(out, 'data', 'packs', 'amalga_xb.pak'))
    man = dict(version=ver, language='zh-Hans',
               xbe_sha256=paths.sha256(os.path.join(out, 'default.xbe')),
               base_xbe_sha256=paths.sha256(paths.GAME_XBE),
               pak_sha256=paths.sha256(os.path.join(out, 'data', 'packs', 'amalga_xb.pak')))
    json.dump(man, open(os.path.join(out, 'manifest.json'), 'w'), indent=1)
    # the atlas order of the Chinese glyphs: the port's own pages decode the game's text with it (sm2_gametext.cpp)
    chars = json.load(open(os.path.join(paths.BUILD, 'charset.json'), encoding='utf-8'))['chars']
    open(os.path.join(out, 'charset.txt'), 'w', encoding='utf-8', newline='').write(chars)
    print('pc lang:', out, man['xbe_sha256'][:16], f'{len(chars)} glyphs')
    return man


def main():
    paths.check_game()
    ver = next((a for a in sys.argv[1:] if not a.startswith('--')), None)
    if ver is None:
        ver = open(os.path.join(paths.LOC, 'VERSION'), encoding='utf-8').read().strip()
    tool('prepare_src.py')
    tool('merge_zh.py')
    tool('zh_encode.py', 'charset')
    tool('zh_encode.py', 'globaltext')
    tool('make_cjk_atlas.py')
    tool('subs_pack.py')
    tool('pak_build.py')
    run('cmd', '/c', os.path.join(paths.PATCH, 'build.bat'), paths.PATCH_OUT)
    tool('xbe_patch.py')
    pc_lang(ver)
    if '--iso' not in sys.argv:
        print('done:', paths.PC_LANG)
        return
    os.makedirs(os.path.join(paths.WORK, 'out'), exist_ok=True)
    iso = os.path.join(paths.WORK, 'out', f'Spider-Man 2 (World) [CHS {ver}].iso')
    over = ['default.xbe=' + os.path.join(paths.BUILD, 'default.xbe'),
            'data/packs/amalga_xb.pak=' + os.path.join(paths.BUILD, 'amalga_xb.pak')]
    tool('xiso_build.py', iso, paths.GAME, *over)
    tool('iso_verify.py', iso, *over)
    print('done:', iso)


if __name__ == '__main__':
    main()
