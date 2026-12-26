#!/usr/bin/env python3
"""Пишет эталоны для tests/test_webp.cpp: файл WebP и его пиксели по мнению Pillow."""
import sys
from PIL import Image

W, H = 180, 137


def picture(alpha):
    im = Image.new("RGBA", (W, H))
    px = im.load()
    for y in range(H):
        for x in range(W):
            a = 255 if not alpha else (x * 255 // (W - 1))
            px[x, y] = (x * 255 // (W - 1), y * 255 // (H - 1), 200 if (x // 16 + y // 16) & 1 else 40, a)
    return im


def write(name, im, **opts):
    path = f"{sys.argv[1]}/{name}"
    im.save(path + ".webp", "WEBP", **opts)
    back = Image.open(path + ".webp").convert("RGBA")
    # Поверхность ЫвакОС хранит premultiplied, эталон приводится к тому же.
    raw = bytearray(back.tobytes())
    for i in range(0, len(raw), 4):
        a = raw[i + 3]
        for k in range(3):
            raw[i + k] = (raw[i + k] * a + 127) // 255
    open(path + ".raw", "wb").write(raw)


write("lossless", picture(False), lossless=True)
write("alpha", picture(True), lossless=True, exact=True)
write("lossy", picture(False).convert("RGB"), quality=90)
write("lossy_alpha", picture(True), quality=90)
