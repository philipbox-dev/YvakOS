#!/usr/bin/env python3
# ЫвакОС - генератор пропорциональных шрифтов интерфейса (формат YKF2).
import os
import struct
import sys

from PIL import ImageFont

try:
    from fontTools.ttLib import TTFont
except ImportError:
    TTFont = None

# YVAK_FONT_DIR: папка с распакованными Inter и JetBrains Mono, если они не в системе.
FONT_DIR = os.environ.get("YVAK_FONT_DIR")
INTER = (FONT_DIR + "/Inter-%s.otf") if FONT_DIR else "/usr/share/fonts/opentype/inter/Inter-%s.otf"
MONO = (FONT_DIR + "/JetBrainsMono-%s.ttf") if FONT_DIR else "/usr/share/fonts/truetype/jetbrains-mono/JetBrainsMono-%s.ttf"

WEIGHT_NAME = {300: "Light", 400: "Regular", 500: "Medium", 600: "SemiBold", 700: "Bold", 800: "ExtraBold"}

def rng(a, b):
    return list(range(a, b + 1))

PUNCT = [0x2010, 0x2011, 0x2012, 0x2013, 0x2014, 0x2018, 0x2019, 0x201A, 0x201C, 0x201D,
         0x201E, 0x2022, 0x2026, 0x2030, 0x2032, 0x2033, 0x2039, 0x203A, 0x20AC, 0x20BD,
         0x2116, 0x2122, 0x2190, 0x2191, 0x2192, 0x2193, 0x2194, 0x2195, 0x21B5,
         0x2212, 0x2215, 0x221A, 0x221E, 0x2248, 0x2260, 0x2264, 0x2265, 0x00B1,
         0x2318, 0x2325, 0x2303, 0x23CE, 0x25B2, 0x25B6, 0x25BC, 0x25C0, 0x25CF, 0x25CB,
         0x2713, 0x2715, 0x2605, 0x2606, 0x00A0, 0x2009, 0x202F]
FULL = rng(0x20, 0x7E) + rng(0xA1, 0xFF) + rng(0x400, 0x45F) + [0x490, 0x491] + PUNCT
BOX = rng(0x2500, 0x257F) + rng(0x2580, 0x259F)
BIG = rng(0x20, 0x7E) + rng(0x400, 0x45F) + [0xB0, 0xB7, 0xD7, 0xF7, 0x2212, 0x2013, 0x2014,
                                            0x2026, 0x221A, 0xB1, 0x2116, 0xAB, 0xBB]
DIGITS = rng(0x20, 0x40) + [0x2212, 0xB0, 0x2013] + rng(0x400, 0x45F)

# Масштаб 200% рисует текст в родном разрешении экрана, поэтому каждому кеглю нужен
# двойник вдвое крупнее. Гигантские кегли не удваиваю: они съели бы десятки мегабайт
# ради нескольких цифр на весь экран, такие буквы растягивает само рисование.
MAX_DOUBLED = 96

def with_doubles(sizes):
    return sorted(set(sizes) | {s * 2 for s in sizes if s * 2 <= MAX_DOUBLED})

FACES = [
    (0, 400, with_doubles([11, 12, 13, 14, 15, 16, 18, 20, 22, 24, 28, 32]), FULL),
    (0, 500, with_doubles([12, 13, 14, 15, 16]), FULL),
    (0, 600, with_doubles([12, 13, 14, 15, 16, 18, 20, 24, 28, 32]), FULL),
    (0, 700, with_doubles([13, 14, 15, 16, 18, 20, 24, 28, 32]), FULL),
    (0, 800, with_doubles([40, 56, 96]), BIG),
    (0, 300, with_doubles([24, 28, 36, 48, 64]), BIG),
    (0, 200, [88, 120], DIGITS),
    (1, 400, with_doubles([10, 11, 12, 13, 14, 15, 16, 18, 20, 22, 24, 28, 32]), FULL + BOX),
    (1, 700, with_doubles([10, 11, 12, 13, 14, 15, 16, 18, 20, 22, 24, 28, 32]), FULL + BOX),
]

def font_path(family, weight):
    if family == 0:
        name = {200: "ExtraLight"}.get(weight, WEIGHT_NAME.get(weight))
        return INTER % name
    return MONO % WEIGHT_NAME[weight]

def covered(path):
    """Кодовые точки, у которых в шрифте есть настоящий глиф (а не .notdef)."""
    if TTFont is None:
        return None
    f = TTFont(path, lazy=True)
    return set(f.getBestCmap().keys())

def kerning(path, cps):
    """Пары кернинга из GPOS (PairPos 1 и 2) для наших кодовых точек, в ед. шрифта."""
    if TTFont is None:
        return {}, 1000
    f = TTFont(path)
    upem = f["head"].unitsPerEm
    cmap = f.getBestCmap()
    g2cp = {}
    for cp in cps:
        g = cmap.get(cp)
        if g:
            g2cp.setdefault(g, []).append(cp)
    pairs = {}
    if "GPOS" not in f:
        return pairs, upem
    gpos = f["GPOS"].table
    kern_lookups = set()
    for fr in gpos.FeatureList.FeatureRecord:
        if fr.FeatureTag == "kern":
            kern_lookups.update(fr.Feature.LookupListIndex)

    def subtables(lk):
        for st in lk.SubTable:
            if lk.LookupType == 9:
                yield st.ExtSubTable
            else:
                yield st

    for li in sorted(kern_lookups):
        lk = gpos.LookupList.Lookup[li]
        for st in subtables(lk):
            if getattr(st, "LookupType", 2) != 2 and lk.LookupType not in (2, 9):
                continue
            if not hasattr(st, "Format"):
                continue
            cov = st.Coverage.glyphs
            if st.Format == 1:
                for i, g1 in enumerate(cov):
                    if g1 not in g2cp:
                        continue
                    for pvr in st.PairSet[i].PairValueRecord:
                        g2 = pvr.SecondGlyph
                        if g2 not in g2cp or not pvr.Value1:
                            continue
                        v = getattr(pvr.Value1, "XAdvance", 0) or 0
                        if v:
                            for a in g2cp[g1]:
                                for b in g2cp[g2]:
                                    pairs.setdefault((a, b), v)
            elif st.Format == 2:
                cd1 = st.ClassDef1.classDefs if st.ClassDef1 else {}
                cd2 = st.ClassDef2.classDefs if st.ClassDef2 else {}
                ours2 = [g for g in g2cp]
                for g1 in cov:
                    if g1 not in g2cp:
                        continue
                    c1 = cd1.get(g1, 0)
                    rec = st.Class1Record[c1]
                    for g2 in ours2:
                        c2 = cd2.get(g2, 0)
                        val = rec.Class2Record[c2].Value1
                        v = getattr(val, "XAdvance", 0) if val else 0
                        if v:
                            for a in g2cp[g1]:
                                for b in g2cp[g2]:
                                    pairs.setdefault((a, b), v)
    return pairs, upem

def build(out_path):
    faces = []
    kern_tables = []
    kern_index = {}
    for family, weight, sizes, cps in FACES:
        path = font_path(family, weight)
        have = covered(path)
        chars = [cp for cp in sorted(set(cps)) if have is None or cp in have or cp == 0x20]
        key = (family, weight)
        if key not in kern_index:
            if family == 0:
                kp, upem = kerning(path, [c for c in chars if c < 0x2000])
                kp = {k: v for k, v in kp.items() if abs(v) * 100 >= upem}
            else:
                kp, upem = {}, 1000
            kern_index[key] = (len(kern_tables), upem)
            kern_tables.append(sorted(kp.items()))
        kt, upem = kern_index[key]
        for size in sizes:
            font = ImageFont.truetype(path, size)
            asc, desc = font.getmetrics()
            glyphs = []
            for cp in chars:
                ch = chr(cp)
                adv = font.getlength(ch)
                mask, off = font.getmask2(ch, mode="L", anchor="ls")
                w, h = mask.size
                data = bytes(mask)
                if w == 0 or h == 0 or not any(data):
                    w = h = 0
                    data = b""
                    bx, by = 0, 0
                else:
                    bx, by = off[0], -off[1]
                glyphs.append((cp, bx, by, w, h, int(round(adv * 64)), data))
            line = int(round(size * 1.3))
            faces.append(dict(family=family, weight=weight, size=size, asc=asc, desc=desc,
                              line=line, glyphs=glyphs, kern=kt, upem=upem))

    hdr = struct.pack("<4sII", b"YKF2", len(faces), len(kern_tables))
    face_hdr_size = 32
    off = len(hdr) + face_hdr_size * len(faces) + 8 * len(kern_tables)
    blobs = []
    face_hdrs = []
    for f in faces:
        goff = off
        gtab = b""
        bitmap = b""
        for cp, bx, by, w, h, adv, data in f["glyphs"]:
            gtab += struct.pack("<IhhHHHxxI", cp, bx, by, w, h, adv, len(bitmap))
            bitmap += data
        boff = goff + len(gtab)
        off = boff + len(bitmap)
        pad = (-off) % 4
        off += pad
        blobs.append(gtab + bitmap + b"\0" * pad)
        face_hdrs.append(struct.pack("<BBHHHHHIIIHHI", f["family"], 0, f["weight"], f["size"],
                                     f["asc"], f["desc"], f["line"], len(f["glyphs"]),
                                     goff, boff, f["kern"], f["upem"], 0))
    kern_hdrs = []
    for kt in kern_tables:
        data = b"".join(struct.pack("<HHhH", a, b, v, 0) for (a, b), v in kt)
        kern_hdrs.append(struct.pack("<II", len(kt), off))
        blobs.append(data)
        off += len(data)
    out = hdr + b"".join(face_hdrs) + b"".join(kern_hdrs) + b"".join(blobs)
    with open(out_path, "wb") as fo:
        fo.write(out)
    total_glyphs = sum(len(f["glyphs"]) for f in faces)
    print("%s: %d начертаний, %d глифов, %d пар кернинга, %d КиБ" % (
        out_path, len(faces), total_glyphs, sum(len(k) for k in kern_tables), len(out) // 1024))

if __name__ == "__main__":
    build(sys.argv[1] if len(sys.argv) > 1 else os.path.join(
        os.path.dirname(__file__), "..", "kernel", "assets", "ui.ykf2"))
