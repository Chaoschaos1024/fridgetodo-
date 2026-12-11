#!/usr/bin/env python3
# Generate a packed 12x12 XBM-style GB2312 font image for the UNO R4 project.
# Layout: GB2312 lead bytes A1-F7, trail bytes A1-FE, row-major.
# Each glyph = 12 rows x 2 bytes, least-significant bit is the leftmost pixel.

import argparse
from pathlib import Path
from PIL import Image, ImageDraw, ImageFont

ROWS = range(0xA1, 0xF8)  # 87 rows
COLS = range(0xA1, 0xFF)  # 94 columns
GLYPH_W = 12
GLYPH_H = 12
BYTES_PER_GLYPH = 24
EXPECTED = 87 * 94 * BYTES_PER_GLYPH


def render_glyph(ch: str, font: ImageFont.FreeTypeFont) -> bytes:
    image = Image.new("1", (GLYPH_W, GLYPH_H), 0)
    draw = ImageDraw.Draw(image)
    bbox = draw.textbbox((0, 0), ch, font=font)
    if bbox:
        w = bbox[2] - bbox[0]
        h = bbox[3] - bbox[1]
        x = (GLYPH_W - w) // 2 - bbox[0]
        y = (GLYPH_H - h) // 2 - bbox[1]
        draw.text((x, y), ch, font=font, fill=1)
    pixels = image.load()
    out = bytearray(BYTES_PER_GLYPH)
    for y in range(GLYPH_H):
        for x in range(GLYPH_W):
            if pixels[x, y]:
                out[y * 2 + (x >> 3)] |= 1 << (x & 7)
    return bytes(out)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--font", required=True, help="TTF/TTC Chinese font path, e.g. C:/Windows/Fonts/simhei.ttf")
    ap.add_argument("--output", default="font_gb2312_12x12.bin")
    ap.add_argument("--size", type=int, default=12, help="TTF render size; default 12 px")
    args = ap.parse_args()

    font = ImageFont.truetype(args.font, args.size)
    output = bytearray()
    missing = 0
    for lead in ROWS:
        for trail in COLS:
            try:
                ch = bytes((lead, trail)).decode("gb2312")
            except UnicodeDecodeError:
                output.extend(bytes(BYTES_PER_GLYPH))
                missing += 1
                continue
            output.extend(render_glyph(ch, font))

    if len(output) != EXPECTED:
        raise RuntimeError(f"wrong font size: {len(output)} != {EXPECTED}")
    Path(args.output).write_bytes(output)
    print(f"Wrote: {args.output}")
    print(f"Bytes: {len(output)} (expected {EXPECTED})")
    print(f"Invalid GB2312 slots left blank: {missing}")
    print("Font map: A1A1 .. F7FE, 12x12, 24 bytes/glyph")


if __name__ == "__main__":
    main()
