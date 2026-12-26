#!/usr/bin/env python3
"""ЫвакОС - обои в нескольких размерах.

    python3 tools/mkwall.py исходник.jpg Имя

Складывает в wallpapers/Имя/ версии по высоте кадра. Пропорции не трогаем:
обрезает под экран уже ядро, поэтому одна широкая картинка подходит и к 4:3,
и к 16:9, и к 21:9, а система берёт самую маленькую версию, которой хватает.
"""
import sys
from pathlib import Path

from PIL import Image

ROOT = Path(__file__).resolve().parent.parent
HEIGHTS = (720, 1080, 1440, 2160)
QUALITY = 88


def main():
    if len(sys.argv) != 3:
        sys.exit("нужно: mkwall.py исходник.jpg Имя")
    src = Image.open(sys.argv[1]).convert("RGB")
    out = ROOT / "wallpapers" / sys.argv[2]
    out.mkdir(parents=True, exist_ok=True)
    for h in HEIGHTS:
        if h > src.height:
            print(f"{h}: исходник меньше, пропускаю")
            continue
        w = round(src.width * h / src.height)
        path = out / f"{h}.jpg"
        src.resize((w, h), Image.Resampling.LANCZOS).save(path, quality=QUALITY, optimize=True, subsampling=0)
        print(f"{path}: {w}x{h}, {path.stat().st_size // 1024} КБ")


if __name__ == "__main__":
    main()
