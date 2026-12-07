"""Contact sheet of a probe's screenshots: python -I sheet.py <shots dir> <out.png> [every] [cols]"""
import os, re, sys
from PIL import Image, ImageDraw

d, out = sys.argv[1], sys.argv[2]
every = int(sys.argv[3]) if len(sys.argv) > 3 else 1
cols = int(sys.argv[4]) if len(sys.argv) > 4 else 6
fs = sorted(f for f in os.listdir(d) if f.endswith('.png'))[::every]
w, h = 256, 192
rows = (len(fs) + cols - 1) // cols
sheet = Image.new('RGB', (cols * w, rows * h))
for i, f in enumerate(fs):
    im = Image.open(os.path.join(d, f)).convert('RGB').resize((w, h))
    n = re.findall(r'\d+', f)
    label = '%s  %.0fs' % (f[:-4], int(n[-1]) / 30.0) if n else f
    dr = ImageDraw.Draw(im)
    dr.rectangle((0, 0, 120, 14), fill=(0, 0, 0))
    dr.text((3, 2), label, fill=(255, 255, 0))
    sheet.paste(im, ((i % cols) * w, (i // cols) * h))
sheet.save(out)
print(out, len(fs))
