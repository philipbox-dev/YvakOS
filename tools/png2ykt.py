#!/usr/bin/env python3
# ЫвакОС - конвертер картинок (PNG/JPG/…) в формат ЫвакОС "YKT2".
#
# Формат YKT2 (полноцветное фото с альфой, без сжатия - ядро читает напрямую):
#   'Y' 'K' 'T' '2'         (4 байта magic)
#   ширина  (u16, little-endian)
#   высота  (u16, little-endian)
#   W*H пикселей по 4 байта: R, G, B, A
#
# Изображение масштабируется так, чтобы бОльшая сторона была <= MAXDIM (по умолчанию 360),
# чтобы файл влезал в память и быстро рисовался. Прозрачность (альфа PNG) сохраняется -
# поэтому логотип "на прозрачном фоне" отображается корректно.
#
# Использование:
#   python3 tools/png2ykt.py вход.png выход.ykt [макс_сторона]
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
