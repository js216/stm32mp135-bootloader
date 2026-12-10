#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Stanford Research Systems, Inc.
"""
Build the splash blob: the boot logo already in the panel's pixel format,
and the font the status line is drawn with.

The bootloader draws the logo with a row copy, so the pixels are stored
here at their final size in RGB565.  The font is the one the system's
status bar uses, rasterised at the same pixel size and kept as 8-bit
coverage so the two look alike.
"""

import argparse
import re
import struct
import subprocess
import sys
from pathlib import Path

MAGIC = b'BLSPLASH'
VERSION = 2
HDR_FMT = '<8sIIIIIIIIIIIIII'
HDR_LEN = 64
GLYPH_FMT = '<HHhhHHI'
GLYPH_LEN = struct.calcsize(GLYPH_FMT)

FONT_FIRST, FONT_COUNT = 32, 95


def lvgl_logo(c_path):
    """Take an LVGL RGB565 image asset as it stands, pixels and all."""
    text = Path(c_path).read_text()
    body = text.split('_map[]', 1)[1].split('{', 1)[1].split('};', 1)[0]
    data = bytes(int(v, 16) for v in re.findall(r'0x([0-9a-fA-F]{2})', body))

    w = int(re.search(r'\.header\.w\s*=\s*(\d+)', text).group(1))
    h = int(re.search(r'\.header\.h\s*=\s*(\d+)', text).group(1))

    if len(data) != w * h * 2:
        sys.exit(f'{c_path}: {len(data)} bytes for {w}x{h} RGB565')

    return w, h, data


def raster_logo(svg, width, fg, bg):
    """Rasterise a wordmark and composite it onto the background."""
    from PIL import Image

    out = Path(svg).with_suffix('.splash.png')
    subprocess.run(['magick', '-background', 'none', '-density', '300',
                    str(svg), '-resize', f'{width}x', str(out)], check=True)
    im = Image.open(out).convert('RGBA')
    out.unlink()

    w, h = im.size
    alpha = im.split()[3].getdata()
    data = bytearray(w * h * 2)

    for i, a in enumerate(alpha):
        r, g, b = ((fg[c] * a + bg[c] * (255 - a) + 127) // 255 for c in range(3))
        v = ((r & 0xF8) << 8) | ((g & 0xFC) << 3) | (b >> 3)
        data[i * 2] = v & 0xFF
        data[i * 2 + 1] = v >> 8

    return w, h, bytes(data)


def raster_font(ttf, px):
    """Rasterise the printable ASCII range, coverage and metrics."""
    from PIL import ImageFont

    font = ImageFont.truetype(str(ttf), px)
    ascent, descent = font.getmetrics()

    table = b''
    alpha = bytearray()

    for c in range(FONT_FIRST, FONT_FIRST + FONT_COUNT):
        ch = chr(c)
        mask = font.getmask(ch, mode='L')
        w, h = mask.size
        x0, y0, _, _ = font.getbbox(ch)
        adv16 = int(round(font.getlength(ch) * 16))

        table += struct.pack(GLYPH_FMT, w, h, x0, y0, adv16, 0, len(alpha))
        if w and h:
            alpha += bytes(mask)

    return table, bytes(alpha), ascent, ascent + descent


def main():
    p = argparse.ArgumentParser()
    p.add_argument('out')
    p.add_argument('--logo')
    p.add_argument('--lvgl', help='LVGL RGB565 image asset (.c)')
    p.add_argument('--font', required=True, help='TrueType font for the status line')
    p.add_argument('--font-px', type=int, default=18)
    p.add_argument('--width', type=int, default=480)
    p.add_argument('--panel', default='800x480')
    p.add_argument('--fg', default='b4b4b4')
    p.add_argument('--bg', default='000000')
    args = p.parse_args()

    fg = tuple(int(args.fg[i:i + 2], 16) for i in (0, 2, 4))
    bg = tuple(int(args.bg[i:i + 2], 16) for i in (0, 2, 4))
    panel_w, panel_h = (int(v) for v in args.panel.split('x'))

    if args.lvgl:
        lw, lh, logo = lvgl_logo(args.lvgl)
    elif args.logo:
        lw, lh, logo = raster_logo(args.logo, args.width, fg, bg)
    else:
        sys.exit('one of --lvgl or --logo is required')

    if lw > panel_w or lh > panel_h:
        sys.exit(f'logo {lw}x{lh} does not fit {panel_w}x{panel_h}')

    table, alpha, ascent, line_h = raster_font(args.font, args.font_px)

    logo_off = HDR_LEN
    glyph_off = logo_off + len(logo)
    alpha_off = glyph_off + len(table)
    total = alpha_off + len(alpha)

    def rgb(c):
        return (c[0] << 16) | (c[1] << 8) | c[2]

    hdr = struct.pack(HDR_FMT, MAGIC, VERSION,
                      lw, lh, logo_off,
                      FONT_FIRST, FONT_COUNT, glyph_off, alpha_off,
                      ascent, line_h,
                      rgb(bg), rgb(fg), total, 0)

    Path(args.out).write_bytes(hdr + logo + table + alpha)

    print(f'logo {lw}x{lh} RGB565 {len(logo)} B, font {Path(args.font).name} '
          f'{args.font_px}px ascent {ascent} line {line_h}, '
          f'{FONT_COUNT} glyphs {len(table) + len(alpha)} B, total {total} B')


if __name__ == '__main__':
    main()
