#!/usr/bin/env python3
"""Буквы и значки прошивальщика: atlas.bin (под четыре масштаба экрана) и icon.ico.

Готовые картинки вместо шрифтового движка: программа весит сотни килобайт и одинаково
выглядит в Windows и в любом Linux. Шрифт Inter (OFL), значки Lucide (ISC).
  FONT_DIR=папка с Inter-Regular.ttf и Inter-SemiBold.ttf  python3 genatlas.py
"""
import io
import os
import struct
import subprocess
from pathlib import Path

from PIL import Image, ImageDraw, ImageFont

HERE = Path(__file__).resolve().parent
LUCIDE = HERE.parent / "kernel/assets/lucide"
FONTS = Path(os.environ["FONT_DIR"])
SCALES = (100, 125, 150, 200)
FACES = (("Regular", 13), ("Regular", 15), ("SemiBold", 15), ("SemiBold", 24))
ICONS = ("usb", "hard-drive", "download", "folder-open", "check", "x", "refresh-cw", "shield-alert", "circle-check")
ICON_SIZES = (20, 30)
CHARS = [*range(0x20, 0x7F), *range(0x410, 0x450), 0x401, 0x451, 0xB7, 0xA9, 0xAB, 0xBB, 0x2116, 0x2026]


def glyphs(face, size):
    font = ImageFont.truetype(str(FONTS / f"Inter-{face}.ttf"), size)
    ascent, descent = font.getmetrics()
    for cp in CHARS:
        ch = chr(cp)
        x0, y0, x1, y1 = font.getbbox(ch)
        w, h = max(0, x1 - x0), max(0, y1 - y0)
        img = Image.new("L", (max(1, w), max(1, h)))
        ImageDraw.Draw(img).text((-x0, -y0), ch, font=font, fill=255)
        yield cp, w, h, x0, y0, round(font.getlength(ch) * 64), img.tobytes() if w and h else b""
    yield 0, 0, 0, 0, ascent + descent, 0, b""          # высота строки


def icon(name, size):
    svg = (LUCIDE / f"{name}.svg").read_text().replace("currentColor", "#000")
    png = subprocess.run(["rsvg-convert", "-w", str(size), "-h", str(size)], input=svg.encode(), capture_output=True, check=True).stdout
    return Image.open(io.BytesIO(png)).convert("RGBA").getchannel("A")


def main():
    out, data = [], bytearray()
    for scale in SCALES:
        for number, (face, size) in enumerate(FACES):
            for cp, w, h, x, y, adv, px in glyphs(face, round(size * scale / 100)):
                out.append(struct.pack("<HBBIHHhhII", scale, number, 0, cp, w, h, x, y, adv, len(data)))
                data += px
        for k, size in enumerate(ICON_SIZES):
            n = round(size * scale / 100)
            for i, name in enumerate(ICONS):
                out.append(struct.pack("<HBBIHHhhII", scale, len(FACES) + k, 0, i, n, n, 0, 0, n * 64, len(data)))
                data += icon(name, n).tobytes()
    (HERE / "atlas.bin").write_bytes(struct.pack("<I", len(out)) + b"".join(out) + data)
    tile = Image.new("RGBA", (256, 256))
    d = ImageDraw.Draw(tile)
    d.rounded_rectangle((20, 20, 251, 251), 44, fill="#181D28")
    d.rounded_rectangle((4, 4, 235, 235), 44, fill="#E04A2F", outline="#181D28", width=12)
    tile.paste("#FFFFFF", (48, 48), icon("usb", 144))
    tile.save(HERE / "icon.ico", sizes=[(s, s) for s in (16, 24, 32, 48, 64, 128, 256)])
    print("atlas.bin", (HERE / "atlas.bin").stat().st_size, "icon.ico", (HERE / "icon.ico").stat().st_size)


main()
