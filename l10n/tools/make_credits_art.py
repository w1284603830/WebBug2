"""The translation group's credits card for the Spider-Man 2 PC port, shown before the game (the same card as in
the group's Fatal Frame II and OTOGI 2 ports).

  splash_hans.jpg   2560x1440; everything that must be seen in the centre 1920x1440 (4:3), since the port fills the
                    window with it and a 4:3 window loses the sides. The group's logo (a PNG kept outside the
                    repository: "logo" in l10n/paths.local.json) on its own teal; the group's name in MoonStarsKai
                    (OFL, "kai_font"), the rest in Noto Sans SC (OFL). The copyright holders are the game's own legal
                    screen's.

    python -I -X utf8 l10n/tools/make_credits_art.py [preview dir]
        writes port/loader/art/splash_hans.jpg (built into sm2rt.dll, shown by src/sm2_splash.cpp; rebuild the
        loader after a new Chinese version) and previews in the preview dir (default <work>/credits)
"""
import json
import re
import sys
from pathlib import Path

from PIL import Image, ImageDraw, ImageFilter, ImageFont

sys.path.insert(0, str(Path(__file__).resolve().parent))
import paths  # noqa: E402
LOADER = Path(paths.REPO) / 'port' / 'loader'
LOGO = Path(paths.setting('logo'))   # the group's logo PNG (not in the repository): "logo" in paths.local.json
KAI = Path(paths.setting('kai_font'))   # MoonStarsKai Bold (OFL): "kai_font" in paths.local.json
NOTO = paths.CJK_FONT                                 # OFL

# The Chinese version (the user, 2026-12-04: the card shows the translation's version, not the loader's): the
# manifest l10n/tools/build_zh.py writes into the language folder.
MANIFEST = Path(paths.PC_LANG) / 'manifest.json'
VERSION = json.loads(MANIFEST.read_text(encoding='utf-8'))['version'].upper()   # "v0.4" -> "V0.4"
assert re.fullmatch(r'V\d+(\.\d+)+', VERSION), VERSION

TEXT = {
    'title': '月海汉化组',
    'sub': f'蜘蛛侠 2　简体中文版　{VERSION}',
    'credits': ['汉化：月海汉化组', 'PC 移植与编译：bilibili：She39站在月球上'],
    'notice': [
        '本作品为爱好者免费制作的非官方汉化与移植，',
        '与 Activision、Treyarch、Marvel、Microsoft 等官方无任何关联。',
        '游戏著作权归原权利人所有：游戏程序 © 2004 Activision, Inc.，',
        'Spider-Man 及相关角色 © 2004 Marvel Characters, Inc.，',
        '电影《蜘蛛侠 2》© 2004 Columbia Pictures Industries, Inc.',
        '仅供学习交流，请支持正版。',
        '汉化内容（文字、图片）未经许可禁止转载、修改、二次发布，',
        '禁止任何形式的倒卖与商业用途。',
        '本作品只在哔哩哔哩 UP 主「She39站在月球上」的个人主页发布，',
        '如果你是在别的地方下载或购买的，请立即联系 UP 主。',
        '如有侵权，请联系 UP 主，我们将立即下架。',
        '盗转、盗卖者老冯飞天。',
    ],
}

W, H = 2560, 1440
SAFE_X0 = (W - 1920) // 2  # the 4:3 centre
BG = (2, 23, 26)           # the logo's own background
WHITE = (243, 238, 230)
ACCENT = (176, 120, 104)   # from the hair
MUTED = (150, 170, 172)
DIM = (112, 132, 135)


def sans(size, weight='Regular'):
    f = ImageFont.truetype(NOTO, size)
    try:
        f.set_variation_by_name(weight)
    except Exception:
        pass
    return f


def missing(font_path, s):
    from fontTools.ttLib import TTFont
    cmap = TTFont(str(font_path)).getBestCmap()
    return [c for c in s if not c.isspace() and ord(c) not in cmap]


def splash(preview):
    t = TEXT
    img = Image.new('RGB', (W, H), BG)
    # the logo, bottom-aligned on the left of the 4:3 centre; its edges fade into the background
    logo = Image.open(LOGO).convert('RGB')
    lh = 1200
    lw = round(logo.width * lh / logo.height)
    logo = logo.resize((lw, lh), Image.LANCZOS)
    mask = Image.new('L', (lw, lh), 255)
    md = ImageDraw.Draw(mask)
    feather = 48
    for i in range(feather):
        md.rectangle([i, i, lw - 1 - i, lh + feather], outline=round(255 * i / feather))
    lx, ly = SAFE_X0 + 10, H - lh
    img.paste(logo, (lx, ly), mask)

    d = ImageDraw.Draw(img)
    x0 = lx + lw + 40
    x1 = SAFE_X0 + 1920 - 40
    col_w = x1 - x0
    title_f = ImageFont.truetype(str(KAI), 132)
    sub_f = sans(40, 'Medium')
    cred_f = sans(36, 'Medium')
    note_f = sans(27, 'Regular')

    blocks, y = [], 0
    blocks.append(('title', y)); y += 190
    blocks.append(('sub', y)); y += 70
    blocks.append(('rule', y)); y += 40
    for i in range(len(t['credits'])):
        blocks.append((f'cred{i}', y)); y += 56
    y += 30
    blocks.append(('rule2', y)); y += 36
    for i in range(len(t['notice'])):
        blocks.append((f'note{i}', y)); y += 42
    total = y
    top = (H - total) // 2 - 10

    def text(xy, s, f, fill, shadow=True):
        if shadow:
            sh = Image.new('L', img.size, 0)
            ImageDraw.Draw(sh).text((xy[0] + 2, xy[1] + 3), s, font=f, fill=150)
            sh = sh.filter(ImageFilter.GaussianBlur(3))
            img.paste((0, 8, 10), mask=sh)
        ImageDraw.Draw(img).text(xy, s, font=f, fill=fill)

    for name, off in blocks:
        yy = top + off
        if name == 'title':
            text((x0, yy), t['title'], title_f, WHITE)
        elif name == 'sub':
            text((x0 + 4, yy), t['sub'], sub_f, ACCENT)
        elif name == 'rule':
            d.rectangle([x0 + 4, yy + 8, x0 + 164, yy + 10], fill=ACCENT)
        elif name == 'rule2':
            d.rectangle([x0 + 4, yy + 8, x0 + 4 + col_w, yy + 9], fill=DIM)
        elif name.startswith('cred'):
            text((x0 + 4, yy), t['credits'][int(name[4:])], cred_f, WHITE)
        elif name.startswith('note'):
            text((x0 + 4, yy), t['notice'][int(name[4:])], note_f, MUTED, shadow=False)

    checks = [(t['title'], title_f, KAI), (t['sub'], sub_f, NOTO)]
    checks += [(c, cred_f, NOTO) for c in t['credits']] + [(n, note_f, NOTO) for n in t['notice']]
    widest = 0
    for s, f, path in checks:
        widest = max(widest, f.getlength(s))
        assert f.getlength(s) <= col_w, (s, f.getlength(s), col_w)   # fits the column
        assert not missing(path, s), (s, missing(path, s))            # no glyph left out
    assert lx >= SAFE_X0 and x1 <= SAFE_X0 + 1920
    assert top >= 40 and top + total <= H - 40, (top, total)

    preview.mkdir(parents=True, exist_ok=True)
    out = LOADER / 'art' / 'splash_hans.jpg'
    img.save(out, quality=92, optimize=True)
    img.resize((W // 2, H // 2), Image.LANCZOS).save(preview / 'splash_hans_preview_16x9.png')
    img.crop((SAFE_X0, 0, SAFE_X0 + 1920, H)).resize((960, 720), Image.LANCZOS).save(preview / 'splash_hans_preview_4x3.png')
    print(out, out.stat().st_size, 'column', x0, x1, 'width', col_w, 'widest line', round(widest), 'top', top, 'height', total)


def main():
    splash(Path(sys.argv[1]) if len(sys.argv) > 1 else Path(paths.WORK) / 'credits')


if __name__ == '__main__':
    main()
