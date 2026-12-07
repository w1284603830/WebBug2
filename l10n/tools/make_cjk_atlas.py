#!/usr/bin/env python3
"""Render the CJK glyph atlas (I_CJK) used by the patched text renderer.

Cell layout must match patch/zh_text.c: cell i -> column i % COLS, row i // COLS, CELL px square.
Style follows I_NEUE: white bold glyph with a dark outline. Font: Noto Sans SC (SIL OFL 1.1).
Output: <work>/zh_build/I_CJK.dds (DXT5, game DDS header) + I_CJK_preview.png + I_CJK.json (metrics)
"""
import json, os, struct, sys
import numpy as np
from PIL import Image, ImageDraw, ImageFilter, ImageFont

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import paths  # noqa: E402
BUILD = paths.BUILD
FONT = paths.CJK_FONT   # Noto Sans SC variable font (OFL)
TEX = 1024           # atlas width/height
CELL = 22            # cell size in texels
COLS = TEX // CELL   # 46
SS = 4               # supersampling factor
WEIGHT = 700         # Bold
EM = 19              # em size in px at 1x (glyph ink about 18px)
OUTLINE = 1.2        # outline radius in px at 1x


def render(chars):
    big = CELL * SS
    font = ImageFont.truetype(FONT, EM * SS)
    try:
        font.set_variation_by_axes([WEIGHT])
    except Exception as e:  # static fallback
        print('variation not applied:', e)
    atlas = np.zeros((TEX, TEX, 4), np.uint8)
    asc, desc = font.getmetrics()
    for i, ch in enumerate(chars):
        col, row = i % COLS, i // COLS
        if row * CELL + CELL > TEX:
            raise SystemExit('atlas too small')
        m = Image.new('L', (big, big), 0)
        d = ImageDraw.Draw(m)
        # center horizontally on the advance, vertically on the em box
        w = font.getlength(ch)
        x = (big - w) / 2
        y = (big - (asc + desc)) / 2
        d.text((x, y), ch, font=font, fill=255)
        r = max(1, int(round(OUTLINE * SS)))
        out = m.filter(ImageFilter.MaxFilter(2 * r + 1))
        fill = np.asarray(m, np.float32) / 255
        edge = np.asarray(out, np.float32) / 255
        # premultiplied composite: white fill over black outline
        alpha = np.maximum(fill, edge)
        lum = np.where(alpha > 0, fill / np.maximum(alpha, 1e-6), 0)
        rgba = np.zeros((big, big, 4), np.float32)
        rgba[..., 0] = rgba[..., 1] = rgba[..., 2] = lum * alpha   # premultiplied for averaging
        rgba[..., 3] = alpha
        small = rgba.reshape(CELL, SS, CELL, SS, 4).mean(axis=(1, 3))
        a = small[..., 3:4]
        col_rgb = np.where(a > 0, small[..., :3] / np.maximum(a, 1e-6), 0)
        cell = np.concatenate([col_rgb, a], -1)
        atlas[row * CELL:(row + 1) * CELL, col * CELL:(col + 1) * CELL] = np.clip(cell * 255 + 0.5, 0, 255).astype(np.uint8)
    return atlas


def dxt5(img):
    """Minimal DXT5 encoder for grayscale+alpha glyph art (r=g=b)."""
    h, w = img.shape[:2]
    blocks = img.reshape(h // 4, 4, w // 4, 4, 4).transpose(0, 2, 1, 3, 4).reshape(-1, 16, 4).astype(np.int32)
    out = bytearray()
    lv = np.arange(8)
    for b in blocks:
        a = b[:, 3]
        a0, a1 = int(a.max()), int(a.min())
        if a0 == a1:
            aidx = np.zeros(16, np.int64)
            if a0 == a1 and a0 < 255:
                a0 = a1 + 1 if a1 < 255 else a1
        if a0 > a1:
            pal = np.array([a0, a1] + [((7 - k) * a0 + k * a1) // 7 for k in range(1, 7)])
        else:
            pal = np.array([a0, a1] + [((5 - k) * a0 + k * a1) // 5 for k in range(1, 5)] + [0, 255])
        aidx = np.abs(a[:, None] - pal[None, :]).argmin(1)
        bits = 0
        for k in range(16):
            bits |= int(aidx[k]) << (3 * k)
        out += bytes((a0, a1)) + bits.to_bytes(6, 'little')
        g = b[:, 1]
        vis = a > 8
        if vis.any():
            hi, lo = int(g[vis].max()), int(g[vis].min())
        else:
            hi = lo = 0
        def c565(v):
            return ((v >> 3) << 11) | ((v >> 2) << 5) | (v >> 3)
        c0, c1 = c565(hi), c565(lo)
        if c0 == c1:
            out += struct.pack('<HHI', c0, c1, 0)
            continue
        if c0 < c1:
            c0, c1, hi, lo = c1, c0, lo, hi
        g0, g1 = ((c0 >> 5) & 63) * 255 // 63, ((c1 >> 5) & 63) * 255 // 63
        cpal = np.array([g0, g1, (2 * g0 + g1) // 3, (g0 + 2 * g1) // 3])
        cidx = np.abs(g[:, None] - cpal[None, :]).argmin(1)
        bits = 0
        for k in range(16):
            bits |= int(cidx[k]) << (2 * k)
        out += struct.pack('<HHI', c0, c1, bits)
    return bytes(out)


def dxt1(img):
    """DXT1 for grayscale glyph art with 1-bit alpha (transparent below alpha 128): half the size of DXT5.
    The language pack the boot sequence waits for is cut off after 0xA0000 bytes (five 128 KB stream chunks),
    and a 1024x1024 DXT5 atlas (1 MB) does not fit; DXT1 (512 KB) does, with the same cells and glyph size."""
    h, w = img.shape[:2]
    blocks = img.reshape(h // 4, 4, w // 4, 4, 4).transpose(0, 2, 1, 3, 4).reshape(-1, 16, 4).astype(np.int32)
    out = bytearray()

    def c565(v):
        return ((v >> 3) << 11) | ((v >> 2) << 5) | (v >> 3)

    def g_of(c):
        return ((c >> 5) & 63) * 255 // 63

    for b in blocks:
        a, g = b[:, 3], b[:, 1]
        vis = a >= 128
        if not vis.any():
            out += struct.pack('<HHI', 0, 0xFFFF, 0xFFFFFFFF)   # 3-colour mode, every texel transparent
            continue
        hi, lo = int(g[vis].max()), int(g[vis].min())
        ch, cl = c565(hi), c565(lo)
        if vis.all() and ch != cl:
            c0, c1 = max(ch, cl), min(ch, cl)                   # 4-colour mode (c0 > c1)
            g0, g1 = g_of(c0), g_of(c1)
            pal = np.array([g0, g1, (2 * g0 + g1) // 3, (g0 + 2 * g1) // 3])
            idx = np.abs(g[:, None] - pal[None, :]).argmin(1)
        else:
            c0, c1 = min(ch, cl), max(ch, cl)                   # 3-colour mode (c0 <= c1): index 3 = transparent
            g0, g1 = g_of(c0), g_of(c1)
            pal = np.array([g0, g1, (g0 + g1) // 2])
            idx = np.abs(g[:, None] - pal[None, :]).argmin(1)
            idx[~vis] = 3
        bits = 0
        for k in range(16):
            bits |= int(idx[k]) << (2 * k)
        out += struct.pack('<HHI', c0, c1, bits)
    return bytes(out)


def dds_header(w, h, size, fourcc=b'DXT1'):
    """Same DDS header layout as the game's DXT fonts (e.g. I_NEUE)."""
    hdr = bytearray(128)
    hdr[0:4] = b'DDS '
    struct.pack_into('<7I', hdr, 4, 124, 0x081007, h, w, size, 0, 0)
    struct.pack_into('<2I4s', hdr, 0x4C, 32, 4, fourcc)
    struct.pack_into('<I', hdr, 0x6C, 0x1000)
    return bytes(hdr)


def main():
    chars = json.load(open(os.path.join(BUILD, 'charset.json'), encoding='utf-8'))['chars']
    atlas = render(chars)
    Image.fromarray(atlas, 'RGBA').save(os.path.join(BUILD, 'I_CJK_preview.png'))
    data = dxt1(atlas)
    open(os.path.join(BUILD, 'I_CJK.dds'), 'wb').write(dds_header(TEX, TEX, len(data), b'DXT1') + data)
    json.dump(dict(tex=TEX, cell=CELL, cols=COLS, glyphs=len(chars), em=EM, weight=WEIGHT, font='Noto Sans SC (OFL)'),
              open(os.path.join(BUILD, 'I_CJK.json'), 'w'), indent=1)
    print(f'{len(chars)} glyphs, {COLS} per row, {len(data) + 128} bytes')


if __name__ == '__main__':
    main()
