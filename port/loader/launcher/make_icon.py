# Draws the launcher icon into launcher.ico: a white web spun from one corner on a red rounded square.
# Everything is drawn here; nothing is taken from the game. usage: python -I make_icon.py
import math, os
from PIL import Image, ImageDraw

RED = (212, 32, 26, 255)
WHITE = (255, 255, 255, 255)


def draw(size):
    S = size * 8  # supersampled
    img = Image.new('RGBA', (S, S), (0, 0, 0, 0))
    d = ImageDraw.Draw(img)
    r = S * 0.22
    d.rounded_rectangle((0, 0, S - 1, S - 1), radius=r, fill=RED)
    # web: spokes from the top-right corner, sagging rings between them
    mask = Image.new('L', (S, S), 0)
    ImageDraw.Draw(mask).rounded_rectangle((0, 0, S - 1, S - 1), radius=r, fill=255)
    web = Image.new('RGBA', (S, S), (0, 0, 0, 0))
    w = ImageDraw.Draw(web)
    ox, oy = S * 0.98, S * 0.02
    spokes = [math.radians(a) for a in (95, 112, 129, 146, 163, 178)]
    lw = max(2, int(S * (0.028 if size <= 32 else 0.02)))
    for a in spokes:
        w.line((ox, oy, ox + math.cos(a) * S * 1.6, oy + math.sin(a) * S * 1.6), fill=WHITE, width=lw)
    rings = [0.30, 0.55, 0.82, 1.12] if size >= 48 else [0.40, 0.78, 1.15]
    for k in rings:
        rr = S * k
        for a0, a1 in zip(spokes, spokes[1:]):
            pts = []
            for i in range(17):
                t = i / 16
                a = a0 + (a1 - a0) * t
                sag = 1 - 0.13 * math.sin(math.pi * t)
                pts.append((ox + math.cos(a) * rr * sag, oy + math.sin(a) * rr * sag))
            w.line(pts, fill=WHITE, width=lw, joint='curve')
    img.paste(web, (0, 0), Image.composite(web, Image.new('RGBA', (S, S)), mask).split()[3])
    return img.resize((size, size), Image.LANCZOS)


def main():
    here = os.path.dirname(os.path.abspath(__file__))
    sizes = [16, 24, 32, 48, 64, 128, 256]
    imgs = [draw(s) for s in sizes]
    imgs[-1].save(os.path.join(here, 'launcher.ico'), sizes=[(s, s) for s in sizes], append_images=imgs[:-1])
    imgs[-1].save(os.path.join(here, 'launcher_icon_preview.png'))
    print('wrote launcher.ico')


if __name__ == '__main__':
    main()
