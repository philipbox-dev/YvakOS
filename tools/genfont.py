#!/usr/bin/env python3
# ЫвакОС - генератор растрового шрифта с альфа-сглаживанием (формат YKF1)
# из TTF-файла. Заменяет старый 1-битный PSF2-шрифт (cyr_a8x16.psf).
#
# Идея: рендерить каждый глиф через PIL/FreeType (сглаживание/хинтинг - бесплатно,
# без ручного supersampling), сохранить как байт-на-пиксель покрытие (0..255) в
# фиксированной ячейке cellW x cellH. В самом ядре растеризатора TTF нет и не будет -
# файл .ykf грузится как обычный бинарный ассет (.incbin), как раньше .psf.
#
# Формат YKF1 (little-endian):
#   'Y' 'K' 'F' '1'          (4 байта magic)
#   cellW  (u16)             ширина ячейки глифа в пикселях
#   cellH  (u16)             высота ячейки глифа в пикселях
#   numGlyphs (u32)          число глифов в таблице
#   mapSize   (u32)          размер плоской карты кодовая точка -> индекс глифа
#   reserved  (u32)          = 0
#   glyph table: numGlyphs * cellW * cellH байт (по одному байту покрытия на пиксель,
#                построчно сверху вниз, слева направо)
#   flat map:    mapSize * u16 (индекс глифа, 0 = нет глифа для этой кодовой точки;
#                покрывает ASCII + кодовые точки < mapSize)
#   extraCount:  u32 (число точек вне диапазона flat map, напр. "умная" пунктуация)
#   extra map:   extraCount * (u32 codepoint, u16 glyphIndex)
#
# Использование:
#   python3 tools/genfont.py <шрифт.ttf> <выход.ykf> [--cell-w N --cell-h N --pt N]
import sys
import argparse
import struct
from PIL import Image, ImageDraw, ImageFont

# ASCII + основной блок кириллицы 0x400-0x45F (А-я, Ё/ё и совместимые буквы
# украинского/белорусского/сербского алфавитов). Верхний "исторический" диапазон
# 0x460-0x4FF (юсы, фита, ижица и т.п.) в Hack отсутствует - рендерился бы как
# "тофу"-прямоугольники, поэтому не включаем: непокрытые кодовые точки просто
# не попадают в карту, и ядро само подставит fallback-глиф ('?').
MAP_SIZE = 0x500
BASIC_CODEPOINTS = list(range(0x20, 0x7F)) + list(range(0x400, 0x460))

# Точки вне диапазона flat map (0..mapSize) - раньше дорисовывались вручную в
# font.cpp (g_over[]): × − - - " " • … ★, плюс средняя точка · (разделитель
# в подсказках интерфейса). В Hack есть все, кроме ★ (U+2605, рендерится как
# .notdef-"тофу") - для неё ядро само подставит fallback '?'.
EXTRA_CODEPOINTS = [0x00D7, 0x2212, 0x2014, 0x2013, 0x00AB, 0x00BB, 0x2022, 0x2026, 0x00B7]

CODEPOINTS = BASIC_CODEPOINTS + EXTRA_CODEPOINTS


def measure_cell(ttf_path, pt):
    font = ImageFont.truetype(ttf_path, pt)
    max_w, max_h, min_top = 0, 0, 0
    for cp in CODEPOINTS:
        ch = chr(cp)
        bbox = font.getbbox(ch)
        if bbox is None:
            continue
        l, t, r, b = bbox
        max_w = max(max_w, r - l)
        max_h = max(max_h, b - t)
        min_top = min(min_top, t)
    return max_w, max_h, min_top


def render_glyph(font, ch, cell_w, cell_h, baseline):
    img = Image.new("L", (cell_w, cell_h), 0)
    d = ImageDraw.Draw(img)
    bbox = font.getbbox(ch)
    if bbox is not None:
        l, t, r, b = bbox
        gw = r - l
        # по центру ячейки горизонтально, по общей базовой линии вертикально
        x = max(0, (cell_w - gw) // 2) - l
        d.text((x, baseline), ch, font=font, fill=255)
    return img


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("ttf")
    ap.add_argument("out")
    ap.add_argument("--cell-w", type=int, default=0)
    ap.add_argument("--cell-h", type=int, default=0)
    ap.add_argument("--pt", type=int, default=20)
    args = ap.parse_args()

    font = ImageFont.truetype(args.ttf, args.pt)
    natural_w, natural_h, min_top = measure_cell(args.ttf, args.pt)

    cell_w = args.cell_w or (natural_w + 2)
    cell_h = args.cell_h or (natural_h + 4)
    baseline = -min_top + 1  # верхний отступ, чтобы самый высокий глиф влез

    glyphs = []          # list[bytes], по cell_w*cell_h на глиф
    cp_to_index = {}      # codepoint -> glyph index
    warnings = []

    for cp in CODEPOINTS:
        ch = chr(cp)
        bbox = font.getbbox(ch)
        if bbox is not None:
            l, t, r, b = bbox
            if (r - l) > cell_w or (b - t) > cell_h:
                warnings.append(f"U+{cp:04X} ({ch!r}) не влезает в ячейку {cell_w}x{cell_h}: bbox={bbox}")
        img = render_glyph(font, ch, cell_w, cell_h, baseline)
        glyphs.append(img.tobytes())
        cp_to_index[cp] = len(glyphs) - 1

    if warnings:
        print(f"ПРЕДУПРЕЖДЕНИЕ: {len(warnings)} глифов обрезаны/не влезли:")
        for w in warnings[:20]:
            print("  " + w)

    flat_map = [0] * MAP_SIZE
    extra_map = []  # list[(codepoint, glyphIndex)]
    for cp, idx in cp_to_index.items():
        if cp < MAP_SIZE:
            flat_map[cp] = idx + 1  # +1: индекс 0 зарезервирован под "нет глифа"
        else:
            extra_map.append((cp, idx + 1))

    # индекс 0 таблицы глифов - заглушка "нет глифа" (пустая ячейка), остальные
    # глифы сдвинуты на +1, чтобы 0 в карте однозначно означал "не найдено".
    blank = bytes(cell_w * cell_h)
    glyph_table = blank + b"".join(glyphs)
    num_glyphs = len(glyphs) + 1

    with open(args.out, "wb") as f:
        f.write(b"YKF1")
        f.write(struct.pack("<HHIII", cell_w, cell_h, num_glyphs, MAP_SIZE, 0))
        f.write(glyph_table)
        f.write(struct.pack(f"<{MAP_SIZE}H", *flat_map))
        f.write(struct.pack("<I", len(extra_map)))
        for cp, idx in extra_map:
            f.write(struct.pack("<IH", cp, idx))

    print(f"создан {args.out}: ячейка {cell_w}x{cell_h}, {num_glyphs} глифов, "
          f"карта {MAP_SIZE} записей + {len(extra_map)} доп. ({len(CODEPOINTS)} кодовых точек)")


if __name__ == "__main__":
    main()
