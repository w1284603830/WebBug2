"""Where the localization pipeline finds things.

Defaults are inside the repository. Override any of them in l10n/paths.local.json (gitignored), e.g.
    {"game": "D:/games/sm2", "work": "D:/sm2-work", "font": "C:/Windows/Fonts/NotoSansSC-VF.ttf"}
or with the environment variables SM2_GAME, SM2_WORK, SM2_CJK_FONT. Relative values are relative to l10n/.
"""
import json
import os

TOOLS = os.path.dirname(os.path.abspath(__file__))
L10N = os.path.dirname(TOOLS)
REPO = os.path.dirname(L10N)
_LOCAL = os.path.join(L10N, 'paths.local.json')
_cfg = json.load(open(_LOCAL, encoding='utf-8')) if os.path.exists(_LOCAL) else {}


def setting(key, env=None, default=''):
    """A path from the environment, paths.local.json or the default ('' when none)."""
    v = (os.environ.get(env) if env else None) or _cfg.get(key) or default
    return os.path.abspath(os.path.join(L10N, v)) if v else ''


GAME = setting('game', 'SM2_GAME', os.path.join(REPO, 'game'))   # the World disc's files: default.xbe, data\...
WORK = setting('work', 'SM2_WORK', os.path.join(L10N, 'work'))   # everything the pipeline makes (gitignored)
LOC = os.path.join(L10N, 'loc')          # translation data kept in the repository: ids, Chinese, subtitle timing
PATCH = os.path.join(L10N, 'patch')      # the Chinese text and subtitle code injected into the XBE (C, MSVC x86)
PATCHES = os.path.join(L10N, 'patches')  # the released language patches (langpatch.py make)
PATCH_OUT = os.path.join(WORK, 'patch')  # zhpatch.exe + .map
SRC = os.path.join(WORK, 'src')          # text and fonts read from the player's own game (prepare_src.py)
BUILD = os.path.join(WORK, 'zh_build')   # intermediate and final language files
PC_LANG = os.path.join(BUILD, 'pc_lang', 'zh-Hans')   # the PC port's lang\zh-Hans folder
CJK_FONT = setting('font', 'SM2_CJK_FONT', r'C:\Windows\Fonts\NotoSansSC-VF.ttf')   # Noto Sans SC (OFL)

GAME_XBE = os.path.join(GAME, 'default.xbe')
GAME_PAK = os.path.join(GAME, 'data', 'packs', 'amalga_xb.pak')
# Spider-Man 2 (World) default.xbe: the only build the patch code's addresses fit
WORLD_XBE_SHA256 = 'e8353bf6d975b281a77c5f41f49bb9a05e9e82db93bfa8ba73af0c424a4313af'


def sha256(path):
    import hashlib
    h = hashlib.sha256()
    with open(path, 'rb') as f:
        for b in iter(lambda: f.read(1 << 20), b''):
            h.update(b)
    return h.hexdigest()


def check_game():
    """Stop with a clear message unless GAME holds the World build."""
    if not os.path.isfile(GAME_XBE) or not os.path.isfile(GAME_PAK):
        raise SystemExit(f'game files not found in {GAME} (need default.xbe and data/packs/amalga_xb.pak); '
                         'set "game" in l10n/paths.local.json or SM2_GAME')
    h = sha256(GAME_XBE)
    if h != WORLD_XBE_SHA256:
        raise SystemExit(f'{GAME_XBE} is not Spider-Man 2 (World): sha256 {h}')
