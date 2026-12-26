#!/usr/bin/env python3
"""ЫвакОС - эмодзи из Noto Color Emoji в kernel/assets/emoji.bin.

Запуск: python3 tools/genemoji.py
Берём все одиночные символы шрифта и все последовательности из его таблицы GSUB:
без этого флаги и профессии рассыпаются на части.

Формат, всё little endian:
  "YEM1", число записей n
  n записей по возрастанию ключа: key u32, offset u32, size u32
  дальше PNG подряд. Ключ - FNV-1a по кодовым точкам без FE0F и оттенков кожи, тот же считает ядро.
"""
import io
import struct

from fontTools.ttLib import TTFont
from PIL import Image, ImageDraw, ImageFont

FONT = "/usr/share/fonts/noto/NotoColorEmoji.ttf"
OUT = "kernel/assets/emoji.bin"
SIZE = 40            # в ленте эмодзи бывает и крупным, мельче будет мыло
CANVAS = 160
MIN_CP = 0x203C      # ниже только цифры и значки авторского права: это обычные буквы
VS16 = 0xFE0F
TONES = range(0x1F3FB, 0x1F400)   # оттенки кожи: без них образ вдвое меньше, а смысл тот же


def key_of(cps):
    h = 2166136261
    for c in cps:
        if c == VS16 or c in TONES:
            continue
        h = ((h ^ c) * 16777619) & 0xFFFFFFFF
    return h


def sequences(tt):
    cmap = tt.getBestCmap()
    back = {}
    for cp, name in cmap.items():
        back.setdefault(name, cp)
    out = {(cp,) for cp in cmap if cp >= MIN_CP and not 0xE0000 <= cp <= 0xE007F}
    for lookup in tt["GSUB"].table.LookupList.Lookup:
        for sub in lookup.SubTable:
            if hasattr(sub, "ExtSubTable"):
                sub = sub.ExtSubTable
            if sub.LookupType != 4:
                continue
            for first, ligs in sub.ligatures.items():
                for lig in ligs:
                    names = [first] + list(lig.Component)
                    if all(n in back for n in names):
                        seq = tuple(back[n] for n in names)
                        if seq[0] >= MIN_CP:
                            out.add(seq)
    return sorted(out)


def render(font, cps):
    im = Image.new("RGBA", (CANVAS, CANVAS), (0, 0, 0, 0))
    ImageDraw.Draw(im).text((12, 12), "".join(map(chr, cps)), font=font, embedded_color=True)
    box = im.getbbox()
    if not box:
        return None
    im = im.crop(box)
    side = max(im.size)
    sq = Image.new("RGBA", (side, side), (0, 0, 0, 0))
    sq.paste(im, ((side - im.width) // 2, (side - im.height) // 2))
    sq = sq.resize((SIZE, SIZE), Image.LANCZOS)
    buf = io.BytesIO()
    sq.save(buf, "PNG", optimize=True)
    return buf.getvalue()


def main():
    tt = TTFont(FONT)
    font = ImageFont.truetype(FONT, 109, layout_engine=ImageFont.Layout.RAQM)
    items = {}
    for seq in sequences(tt):
        if len(seq) > 1 and any(c in TONES for c in seq):
            continue
        png = render(font, seq)
        if png:
            items[key_of(seq)] = png
    keys = sorted(items)
    head = b"YEM1" + struct.pack("<I", len(keys))
    off = 8 + 12 * len(keys)
    table, blob = b"", bytearray()
    for k in keys:
        table += struct.pack("<III", k, off + len(blob), len(items[k]))
        blob += items[k]
    with open(OUT, "wb") as f:
        f.write(head + table + blob)
    print(len(keys), "эмодзи,", (len(head) + len(table) + len(blob)) >> 10, "КБ")


if __name__ == "__main__":
    main()
