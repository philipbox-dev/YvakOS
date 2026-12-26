#!/usr/bin/env python3
# ЫвакОС - конвертер картинок (PNG/JPG/…) в формат ЫвакОС "YKT2".
import sys
from PIL import Image

MAXDIM_DEFAULT = 360

def main():
    if len(sys.argv) < 3:
        print("использование: png2ykt.py <вход.png> <выход.ykt> [макс_сторона]")
        return 1
    src, dst = sys.argv[1], sys.argv[2]
    maxdim = int(sys.argv[3]) if len(sys.argv) > 3 else MAXDIM_DEFAULT

    img = Image.open(src).convert("RGBA")
    w, h = img.size
    if max(w, h) > maxdim:
        if w >= h:
            nw, nh = maxdim, max(1, round(h * maxdim / w))
        else:
            nh, nw = maxdim, max(1, round(w * maxdim / h))
        img = img.resize((nw, nh), Image.LANCZOS)
        w, h = img.size

    data = bytearray()
    data += b"YKT2"
    data += w.to_bytes(2, "little")
    data += h.to_bytes(2, "little")
    px = img.load()
    for y in range(h):
        for x in range(w):
            r, g, b, a = px[x, y]
            data += bytes((r, g, b, a))

    with open(dst, "wb") as f:
        f.write(data)
    print(f"{src} -> {dst}  ({w}x{h}, {len(data)} байт)")
    return 0

if __name__ == "__main__":
    sys.exit(main())
