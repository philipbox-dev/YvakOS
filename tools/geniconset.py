#!/usr/bin/env python3
# ЫвакОС - генератор набора иконок (формат YKI1) из вендоренных SVG
# (Bootstrap Icons, MIT - kernel/assets/icons-src/, лицензия там же).
#
# Идея та же, что и у tools/genfont.py: растеризатора SVG в ядре нет и не
# будет (freestanding, без FPU), поэтому иконки растрируются один раз на
# хосте через rsvg-convert и сохраняются как байт-на-пиксель альфа-покрытие
# (0..255) в одном базовом размере; масштабирование под конкретное место
# использования (14/18/40px и т.п.) делает kernel/src/icon.cpp - простым
# nearest-neighbour уменьшением (чёткие плоские глифы, без билинейного
# размытия - см. drawYkt() для фото, где билинейность оправдана, а здесь нет).
#
# Формат YKI1 (little-endian):
#   'Y' 'K' 'I' '1'      (4 байта magic)
#   size      (u16)      сторона квадрата-исходника в пикселях
#   numIcons  (u32)
#   reserved  (u16) = 0
#   таблица: numIcons * size * size байт покрытия, порядок = порядок ICONS ниже
#            (должен совпадать с enum yvak::icon::Id в kernel/src/icon.hpp)
#
# Использование:
#   python3 tools/geniconset.py [--size 48] [--out kernel/assets/icons_48.yki]
import argparse
import struct
import subprocess
import sys
import tempfile
from pathlib import Path
from PIL import Image

SRC_DIR = Path(__file__).resolve().parent.parent / "kernel/assets/icons-src"

# Порядок ДОЛЖЕН совпадать с enum yvak::icon::Id в kernel/src/icon.hpp.
ICONS = [
    "terminal-fill", "usb-symbol", "folder-fill", "cpu-fill",
    "question-circle-fill", "info-circle-fill", "clock-fill", "image-fill",
    "journal-text", "type", "gear-fill", "code-slash", "braces", "list-task",
    "file-earmark-fill", "power", "arrow-clockwise",
    "dash-lg", "fullscreen", "fullscreen-exit", "x-lg",
]


def rasterize(svg_path: Path, size: int) -> bytes:
    with tempfile.NamedTemporaryFile(suffix=".png") as tmp:
        subprocess.run(
            ["rsvg-convert", "-w", str(size), "-h", str(size), str(svg_path), "-o", tmp.name],
            check=True,
        )
        img = Image.open(tmp.name).convert("RGBA")
        return img.tobytes()[3::4]  # только альфа-канал, по байту на пиксель


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--size", type=int, default=48)
    ap.add_argument("--out", default="kernel/assets/icons_48.yki")
    args = ap.parse_args()

    tables = []
    for slug in ICONS:
        svg = SRC_DIR / f"{slug}.svg"
        if not svg.exists():
            print(f"нет файла: {svg}", file=sys.stderr)
            return 1
        tables.append(rasterize(svg, args.size))

    with open(args.out, "wb") as f:
        f.write(b"YKI1")
        f.write(struct.pack("<HIH", args.size, len(ICONS), 0))
        for t in tables:
            f.write(t)

    print(f"создан {args.out}: {args.size}x{args.size}, {len(ICONS)} иконок")
    return 0


if __name__ == "__main__":
    sys.exit(main())
