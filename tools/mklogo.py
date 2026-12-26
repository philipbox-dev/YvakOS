#!/usr/bin/env python3
"""ЫвакОС - слои логотипа Ывак Inc. для заставки при загрузке.

В рисунке у знака только половина шестерни, а крутить надо целую. Поэтому
режем логотип на знак, шестерню и надпись, а шестерню достраиваем: зеркалим
половину вокруг настоящей оси и латаем полосу у оси и два зуба сверху и снизу.
Ось ищем по тонкому внутреннему кольцу: срез в рисунке идёт чуть мимо центра,
и если крутить вокруг него, шестерня начинает бить.

    python3 tools/mklogo.py

Результат лежит в репозитории: сборке numpy и OpenCV не нужны.
"""
import sys
from pathlib import Path

import cv2
import numpy as np
from PIL import Image

ROOT = Path(__file__).resolve().parent.parent
LOGO = ROOT / "images" / "yvakinc.png"
WORDMARK = ROOT / "images" / "yvakOS.png"
ASSETS = ROOT / "kernel" / "assets"
HEADER = ROOT / "kernel" / "src" / "ui" / "bootlogo.hpp"

WIDTH = 1000        # размеры починки ниже подобраны под эту ширину
BODY = 121          # радиус тела шестерни под зубьями
TOP_SHIFT = 27      # на сколько градусов повернуть соседний зуб, чтобы встал сверху и снизу
WORDMARK_WIDTH = 440


def runs_of(cols):
    runs, start = [], None
    for x in range(len(cols) + 1):
        on = x < len(cols) and cols[x] > 0
        if on and start is None:
            start = x
        if not on and start is not None:
            runs.append((start, x - 1))
            start = None
    return runs


def to_image(arr):
    return Image.fromarray(arr.clip(0, 255).astype(np.uint8), "RGBA")


def split_logo():
    im = Image.open(LOGO).convert("RGBA")
    im = im.resize((WIDTH, round(im.height * WIDTH / im.width)), Image.Resampling.LANCZOS)
    a = np.asarray(im).astype(np.float32)
    rows = (a[..., 3] > 60).sum(axis=1)
    ys = np.where(rows > 0)[0]
    gap = [y for y in range(ys[0], ys[-1]) if rows[y] == 0]
    split = int(np.median(gap))
    sign, text = a.copy(), a.copy()
    sign[split:, :, 3] = 0
    text[:split, :, 3] = 0
    runs = [r for r in runs_of((sign[..., 3] > 60).sum(axis=0)) if r[1] - r[0] > 3]
    gear_left = runs[-1][0]
    xs = np.arange(a.shape[1])[None, :]
    half = sign.copy()
    half[..., 3] *= xs >= gear_left
    sign[..., 3] *= xs < gear_left
    return sign, text, half, gear_left


def gear_axis(half):
    count, labels, stats, _ = cv2.connectedComponentsWithStats((half[..., 3] > 100).astype(np.uint8))
    pieces = sorted(range(1, count), key=lambda i: stats[i, cv2.CC_STAT_AREA])
    ring = labels == pieces[0] if len(pieces) > 1 else labels > 0
    ry, rx = np.nonzero(ring)
    c = np.linalg.lstsq(np.c_[rx, ry, np.ones_like(rx)], rx ** 2 + ry ** 2, rcond=None)[0]
    return c[0] / 2, c[1] / 2


def whole_gear(half, gear_left, axis, cy):
    width = half.shape[1]
    xs = np.arange(width)
    half = half.copy()
    half[..., 3] *= (xs >= gear_left + 1)[None, :]  # рваный край среза
    src = np.round(2 * axis - xs).astype(int)
    ok = (src > gear_left) & (src < width) & (xs < axis)
    mirrored = np.zeros_like(half)
    mirrored[:, xs[ok]] = half[:, src[ok]]
    whole = np.where(mirrored[..., 3:4] > half[..., 3:4], mirrored, half)
    base = to_image(half)
    yy, xx = np.mgrid[0:half.shape[0], 0:width]
    r = np.hypot(xx - axis, yy - cy)
    th = np.degrees(np.arctan2(yy - cy, xx - axis))

    def turned(deg):
        return np.asarray(base.rotate(deg, resample=Image.Resampling.BICUBIC, center=(axis, cy))).astype(np.float32)

    # Полоса у оси срезана в самом рисунке: одни кольца, их берём из повёрнутых копий.
    strip = (np.abs(xx - axis) <= (gear_left - axis + 12)) & (r < BODY)
    for deg in (5, -5, 10, -10, 15, -15, 22, -22):
        t = turned(deg)
        whole = np.where(strip[..., None] & (t[..., 3:4] > whole[..., 3:4]), t, whole)
    # Волосяные щели на стыках копий закрываем родным синим шестерни.
    alpha = whole[..., 3].clip(0, 255).astype(np.uint8)
    closed = cv2.morphologyEx(alpha, cv2.MORPH_CLOSE, np.ones((9, 9), np.uint8)).astype(np.float32)
    grow = strip & (closed > whole[..., 3] + 20)
    whole[grow, :3] = np.median(half[half[..., 3] > 200][:, :3], axis=0)
    whole[grow, 3] = closed[grow]
    # Зеркало оставляет без зуба верх и низ.
    for deg, centre in ((TOP_SHIFT, -90), (-TOP_SHIFT, 90)):
        t = turned(deg)
        window = (np.abs(th - centre) < 13) & (r > BODY - 6)
        whole = np.where(window[..., None] & (t[..., 3:4] > whole[..., 3:4]), t, whole)
    return whole


def qoi(path, image):
    """Простейший кодировщик QOI: логотип плоский, сжимается в десятки раз."""
    w, h = image.size
    px = image.tobytes()
    out = bytearray(b"qoif" + w.to_bytes(4, "big") + h.to_bytes(4, "big") + bytes([4, 0]))
    index = [(0, 0, 0, 0)] * 64
    prev = (0, 0, 0, 255)
    run = 0
    total = w * h * 4
    for i in range(0, total, 4):
        cur = (px[i], px[i + 1], px[i + 2], px[i + 3])
        if cur == prev:
            run += 1
            if run == 62 or i == total - 4:
                out.append(0xC0 | (run - 1))
                run = 0
            continue
        if run:
            out.append(0xC0 | (run - 1))
            run = 0
        slot = (cur[0] * 3 + cur[1] * 5 + cur[2] * 7 + cur[3] * 11) % 64
        if index[slot] == cur:
            out.append(slot)
        else:
            index[slot] = cur
            dr, dg, db = [((cur[k] - prev[k] + 128) & 255) - 128 for k in range(3)]
            dr_dg, db_dg = dr - dg, db - dg
            if cur[3] != prev[3]:
                out += bytes([0xFF, *cur])
            elif -2 <= dr <= 1 and -2 <= dg <= 1 and -2 <= db <= 1:
                out.append(0x40 | (dr + 2) << 4 | (dg + 2) << 2 | (db + 2))
            elif -32 <= dg <= 31 and -8 <= dr_dg <= 7 and -8 <= db_dg <= 7:
                out += bytes([0x80 | (dg + 32), (dr_dg + 8) << 4 | (db_dg + 8)])
            else:
                out += bytes([0xFE, *cur[:3]])
        prev = cur
    out += b"\0\0\0\0\0\0\0\1"
    Path(path).write_bytes(out)
    print(f"{path}: {image.size[0]}x{image.size[1]}, {len(out) // 1024} КБ")


def main():
    sign, text, half, gear_left = split_logo()
    axis, cy = gear_axis(half)
    gear = whole_gear(half, gear_left, axis, cy)
    gear_img = to_image(gear)
    box = gear_img.getchannel("A").getbbox()
    radius = int(max(axis - box[0], box[2] - axis, cy - box[1], box[3] - cy)) + 2
    text_img = to_image(text)
    text_box = text_img.getchannel("A").getbbox()
    qoi(ASSETS / "boot-sign.qoi", to_image(sign))
    qoi(ASSETS / "boot-gear.qoi", gear_img)
    qoi(ASSETS / "boot-text.qoi", text_img.crop(text_box))
    word = Image.open(WORDMARK).convert("RGBA")
    # По краям картинки есть почти прозрачная пыль, рамку считаем только по видимому.
    word = word.crop(word.getchannel("A").point(lambda v: 255 if v > 40 else 0).getbbox())
    word = word.resize((WORDMARK_WIDTH, round(word.height * WORDMARK_WIDTH / word.width)), Image.Resampling.LANCZOS)
    qoi(ASSETS / "boot-os.qoi", word)
    HEADER.write_text(f"""// ЫвакОС - геометрия слоёв логотипа. Файл пишет tools/mklogo.py, руками не править.
#pragma once

namespace yvak::ui::splash::logo {{
constexpr int WIDTH = {WIDTH}, HEIGHT = {sign.shape[0]};
// Ось шестерни в единицах 1/256 пикселя.
constexpr int GEAR_CX = {round(axis * 256)}, GEAR_CY = {round(cy * 256)};
constexpr int GEAR_RADIUS = {radius};
// Левее этого столбца шестерня не рисуется: там черта буквы и зазор перед ней.
constexpr int GEAR_CLIP = {gear_left + 1};
constexpr int TEXT_X = {text_box[0]}, TEXT_Y = {text_box[1]}, TEXT_W = {text_box[2] - text_box[0]}, TEXT_H = {text_box[3] - text_box[1]};
}}
""", encoding="utf-8")


if __name__ == "__main__":
    sys.exit(main())
