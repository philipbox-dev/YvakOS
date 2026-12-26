#!/usr/bin/env python3
# ЫвакОС - таблица "плитка программы -> контурный значок и цвет" для стола
# Ывак-95: там плитки рисуются квадратом с фаской, а не скруглённой картинкой.
# Данные берутся из TILES в genuiicons.py, чтобы не расходились.
#   gentileglyphs.py <выход.inc>
import os
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import genuiicons  # noqa: E402

rows = []
for name, spec in sorted(genuiicons.TILES.items()):
    glyph, top = spec[0], spec[1]
    rows.append(f'    {{ "{name}", "{glyph}", 0x{top:06X} }},')
with open(sys.argv[1], "w", encoding="utf-8") as f:
    f.write("// Сгенерировано tools/gentileglyphs.py из TILES в genuiicons.py, руками не править.\n")
    f.write("struct TileGlyph { const char* tile; const char* glyph; unsigned color; };\n")
    f.write("inline constexpr TileGlyph TILE_GLYPHS[] = {\n" + "\n".join(rows) + "\n};\n")
