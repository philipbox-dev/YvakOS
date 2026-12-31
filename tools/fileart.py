#!/usr/bin/env python3
# ЫвакОС - цветные значки файлов, папок и корзины.
# Каждый тип - своя вещь, а не лист с буквами: пластинка, хлопушка, коробка. Рисунок в
# квадрате 64 на 64, толщина обводки зависит от размера, мелочь на маленьких пропадает.
#   python3 tools/fileart.py лист.png   - посмотреть все сразу
import io
import math
import subprocess
import sys

from PIL import Image, ImageChops, ImageFilter

INK = "#161b26"
PAPER, PAPER_SHADE, RULE = "#fffaf0", "#e4d9c3", "#c9bda6"
RED, RED_DARK, RED_LIGHT = "#e04a35", "#b23222", "#f27a62"
NAVY, NAVY_LIGHT = "#2b3a55", "#46597c"
AMBER, AMBER_DARK, AMBER_LIGHT = "#f4b93a", "#d08a17", "#ffd878"
STEEL, STEEL_DARK, STEEL_LIGHT = "#9aa8bd", "#6d7c94", "#ccd6e4"
GREEN, GREEN_DARK = "#3db27a", "#23805a"
BLUE, BLUE_DARK = "#4a86e0", "#2f62b4"
VIOLET, TEAL, SAND = "#8f6fe0", "#35a9ae", "#d9a566"


class Pen:
    """Кисть под размер: w - обводка, fine - рисовать ли мелочь, mid - средние детали."""

    def __init__(self, size):
        self.size = size
        self.w = max(2.5, 64 / size * (1.15 if size < 24 else 1.35 if size < 40 else 1.6))
        self.fine = size >= 32
        self.mid = size >= 24

    def shape(self, d, fill, w=None):
        return (f'<path d="{d}" fill="{fill}" stroke="{INK}" stroke-width="{self.w if w is None else w:.2f}" '
                'stroke-linejoin="round" stroke-linecap="round"/>')

    def line(self, d, color=INK, w=None):
        return (f'<path d="{d}" fill="none" stroke="{color}" stroke-width="{self.w if w is None else w:.2f}" '
                'stroke-linejoin="round" stroke-linecap="round"/>')

    def circle(self, x, y, r, fill, stroke=True, w=None):
        s = f' stroke="{INK}" stroke-width="{self.w if w is None else w:.2f}"' if stroke else ""
        return f'<circle cx="{x}" cy="{y}" r="{r}" fill="{fill}"{s}/>'


def flat(d, fill, opacity=1.0):
    o = f' opacity="{opacity}"' if opacity < 1 else ""
    return f'<path d="{d}" fill="{fill}"{o}/>'


def gear(x, y, outer, inner, teeth):
    pts = []
    for i in range(teeth):
        a = 2 * math.pi * i / teeth
        step = 2 * math.pi / teeth
        for r, k in ((inner, -0.30), (outer, -0.19), (outer, 0.19), (inner, 0.30)):
            pts.append((x + r * math.cos(a + step * k), y + r * math.sin(a + step * k)))
    return "M" + "L".join(f"{a:.2f} {b:.2f}" for a, b in pts) + "Z"


# ---- папки ----
FOLDER_BACK = "M6 17Q6 12 11 12H23Q25.500 12 27 14L30 18H53Q58 18 58 23V48Q58 53 53 53H11Q6 53 6 48Z"
FOLDER_FRONT = "M4.500 30Q4 26 8 26H56Q60 26 59.500 30L57 49Q56.500 54 51.500 54H12.500Q7.500 54 7 49Z"


def folder(p, emblem=""):
    s = p.shape(FOLDER_BACK, AMBER_DARK)
    if p.mid:
        s += p.shape("M13 21H50V40H13Z", PAPER, p.w * 0.75)
        if p.fine:
            s += p.line("M18 24.500H37", RULE, 1.6)
    s += p.shape(FOLDER_FRONT, AMBER)
    if p.mid:
        s += flat("M8.200 29.500H55.800L55.400 32.600H8.600Z", AMBER_LIGHT)
        s += flat("M8.800 46.500H55.200L54.900 49Q54.500 51.700 51.500 51.700H12.500Q9.500 51.700 9.100 49Z", AMBER_DARK, 0.45)
    return s + emblem


def mark(p, d, w=3.2):
    return p.line(d, "#7c4a06", max(w, 64 / p.size * 1.3)) if p.mid else ""


def folder_docs(p): return folder(p, mark(p, "M25 37H39M25 42.500H39M25 48H33", 2.8))
def folder_down(p): return folder(p, mark(p, "M32 34.500V47M26.500 41.500L32 47L37.500 41.500"))
def folder_desk(p): return folder(p, mark(p, "M23 35.500H41V45H23ZM32 45V49M27.500 49H36.500", 2.8))
def folder_home(p): return folder(p, mark(p, "M23.500 41L32 34L40.500 41M26.500 40V48.500H37.500V40", 3))
def folder_trash(p): return folder(p)


def folder_apps(p):
    return folder(p, "".join(flat(f"M{x} {y}h6.500v6.500h-6.500Z", "#7c4a06") for x in (24.5, 33) for y in (34, 42.5)) if p.mid else "")


def folder_music(p):
    if not p.mid:
        return folder(p)
    e = p.line("M28 46V35L38 33V44", "#7c4a06", 2.8)
    return folder(p, e + p.circle(25.6, 46.4, 3.1, "#7c4a06", False) + p.circle(35.6, 44.4, 3.1, "#7c4a06", False))


def folder_pics(p):
    if not p.mid:
        return folder(p)
    return folder(p, flat("M20 49L28.500 37.500L34 44.500L37 41L43.500 49Z", "#7c4a06") + p.circle(39.5, 36.5, 2.8, "#7c4a06", False))


# ---- листы ----
SHEET = "M13 9Q13 5 17 5H38L52 19V55Q52 59 48 59H17Q13 59 13 55Z"


def sheet(p, body="", fold=PAPER_SHADE):
    return p.shape(SHEET, PAPER) + body + p.shape("M38 5V15Q38 19 42 19H52Z", fold)


def rules(p, ys, x=20, right=45, last=36, color=RULE):
    w = 2.6 if p.fine else 64 / p.size * 1.1
    if not p.fine:
        ys = ys[::2]
    return "".join(p.line(f"M{x} {y}H{last if i == len(ys) - 1 else right}", color, w) for i, y in enumerate(ys))


def text(p): return sheet(p, rules(p, [27, 33, 39, 45, 51]))
def unknown(p): return sheet(p)


def markdown(p):
    return sheet(p, p.line("M20 47V33L26 40L32 33V47", NAVY, max(3.4, p.w)) +
                 p.line("M41 33V46M36.800 42L41 46.500L45.200 42", RED, max(3, p.w * 0.9)))


def document(p):
    s = flat("M19 24H32V36H19Z", BLUE) + p.line("M37 27H46M37 33H46" if p.fine else "M37 30H46", RULE, max(2.6, p.w * 0.8))
    return sheet(p, s + rules(p, [41, 46.5, 52]), "#a9c6f2")


def pdf(p):
    s = p.shape("M6 33H46Q49 33 49 36V47Q49 50 46 50H6Z", RED)
    if p.fine:
        s += flat("M6 50L13 56V50Z", RED_DARK) + p.line("M6 50L13 56V50", INK, p.w)
        k = 3
        s += p.line("M13 46V37H16.500Q19.500 37 19.500 39.700T16.500 42.400H13", PAPER, k)
        s += p.line("M24.500 37V46H26.500Q31 46 31 41.500T26.500 37Z", PAPER, k)
        s += p.line("M36.500 46V37H42.500M36.500 41.700H41", PAPER, k)
        s += p.line("M20 25H32", RULE, 2.6)
    else:
        s += p.line("M14 41.500H41", PAPER, 64 / p.size * 1.6)
    return sheet(p, s, "#f3a596")


def table(p):
    s = p.shape("M7 12Q7 8 11 8H53Q57 8 57 12V52Q57 56 53 56H11Q7 56 7 52Z", PAPER)
    s += p.shape("M7 12Q7 8 11 8H53Q57 8 57 12V20H7Z", GREEN)
    s += flat("M8.500 21.500H21V54.500H11Q8.500 54.500 8.500 52Z", "#cfeadb")
    w = 2.2 if p.fine else 64 / p.size
    s += p.line("M8 32H56M8 44H56M21.500 21V55" if p.mid else "M8 38H56M24 21V55", INK, w)
    if p.fine:
        s += p.line("M39 21V55", INK, w) + flat("M41 34H55V42H41Z", GREEN, 0.75)
    return s


def config(p):
    k = max(2.8, p.w * 0.9)
    s = ""
    for y, x, c in ((29, 38, RED), (39, 26, BLUE), (49, 35, GREEN)) if p.mid else ((32, 38, RED), (46, 26, BLUE)):
        s += p.line(f"M19 {y}H46", NAVY_LIGHT, k) + p.circle(x, y, 4 if p.mid else 5, c, True, p.w * 0.8)
    return sheet(p, s)


def font(p):
    k = 5.2 if p.mid else 7
    s = p.line("M20.500 30V51H26Q32 51 32 45.500T26 40H20.500M42.500 30V51", RED, k)
    return sheet(p, s)


# ---- вещи ----
def image(p):
    s = p.shape("M5 13Q5 9 9 9H55Q59 9 59 13V51Q59 55 55 55H9Q5 55 5 51Z", PAPER)
    s += '<clipPath id="c"><path d="M11 15H53V46H11Z"/></clipPath><g clip-path="url(#c)">'
    s += flat("M11 15H53V46H11Z", "#8fd0ea") + flat("M11 32H53V46H11Z", "#f8d9a0")
    s += p.circle(43, 23.5, 5.2, AMBER, False)
    s += flat("M7 47L23 25L39 47Z", NAVY_LIGHT) + flat("M27 47L40 32L57 47Z", GREEN)
    if p.fine:
        s += flat("M23 25L28.500 32.500L24.500 31L21.500 34L18.300 31.500Z", PAPER)
    return s + "</g>" + p.line("M11 15H53V46H11Z", INK, p.w * 0.75)


def audio(p):
    s = p.circle(32, 32, 27, INK)
    if p.fine:
        s += "".join(p.circle(32, 32, r, "none", False).replace("/>", ' stroke="#46506a" stroke-width="1.300"/>') for r in (22.5, 18.8, 15.2))
    s += flat("M32 32L46.500 8.500A27 27 0 0 1 56 19.500Z", "#ffffff", 0.20) + flat("M32 32L17.500 55.500A27 27 0 0 1 8 44.500Z", "#ffffff", 0.13)
    s += p.circle(32, 32, 11.5, RED, False) + flat("M20.500 32A11.500 11.500 0 0 0 43.500 32Z", RED_DARK)
    if p.fine:
        s += p.line("M27 27.500H37", PAPER, 2)
    return s + p.circle(32, 32, 3 if p.mid else 4, PAPER, False)


def video(p):
    s = p.shape("M6 28H58V52Q58 56 54 56H10Q6 56 6 52Z", NAVY)
    s += p.shape("M27 34.500V49.500L40.500 42Z", PAPER, 0) if p.mid else flat("M25 33V51L42 42Z", PAPER)
    for y, tilt, x0 in ((28, 0, 6), (17.5, -9, 6)):
        s += f'<g transform="rotate({tilt} 7 27)">' + p.shape(f"M6 {y}H58V{y + 9.500}H6Z", PAPER)
        n = 4 if p.mid else 3
        step = 52 / n
        for i in range(n):
            x = x0 + i * step
            d = 5 if tilt else -5
            clip = min(step * 0.42, 57 - (x + 5 + max(0, -d)))
            s += flat(f"M{x + 5 - d:.1f} {y + 1}h{clip:.1f}l{d} 7.500h-{clip:.1f}Z", RED)
        s += p.line(f"M6 {y}H58V{y + 9.500}H6Z") + "</g>"
    return s


def archive(p):
    s = p.shape("M8 24H56V52Q56 56 52 56H12Q8 56 8 52Z", SAND)
    s += flat("M9.500 25.500H54.500V31H9.500Z", "#a9743a", 0.55)
    s += p.shape("M4 14Q4 10 8 10H56Q60 10 60 14V25H4Z", "#ecc18b")
    s += p.shape("M26 10H38V37L32 33L26 37Z", RED, p.w * 0.8)
    if p.fine:
        s += p.line("M14 49H22M14 44H19", "#8c5d2b", 2.6)
    return s


def code(p):
    s = p.shape("M5 13Q5 8 10 8H54Q59 8 59 13V51Q59 56 54 56H10Q5 56 5 51Z", NAVY)
    s += p.shape("M5 13Q5 8 10 8H54Q59 8 59 13V19H5Z", STEEL_LIGHT)
    if p.fine:
        s += "".join(p.circle(x, 13.6, 2, c, False) for x, c in ((12, RED), (18.5, AMBER), (25, GREEN)))
    k = max(4, p.w)
    s += p.line("M22 29L13.500 37.500L22 46", AMBER, k) + p.line("M42 29L50.500 37.500L42 46", AMBER, k)
    return s + p.line("M35.500 27L28.500 48", RED_LIGHT, k)


def web(p):
    s = p.circle(32, 32, 26.5, "#6cc3e6")
    s += '<clipPath id="g"><circle cx="32" cy="32" r="25.500"/></clipPath><g clip-path="url(#g)">'
    s += flat("M8 20Q17 9 30 6L34 13L26 18L28 25L19 29L22 37L14 41L4 33Z", GREEN)
    s += flat("M36 30L48 25L60 32L56 47L44 58L37 48L40 40L34 36Z", GREEN)
    s += flat("M32 5.500A26.500 26.500 0 0 1 32 58.500A40 40 0 0 0 32 5.500Z", "#0c3350", 0.16) + "</g>"
    if p.fine:
        s += p.line("M32 5.500Q14 32 32 58.500Q50 32 32 5.500M6 32H58", INK, 1.8)
    return s + p.circle(32, 32, 26.5, "none")


def program(p):
    s = p.shape("M7 16Q7 7 16 7H48Q57 7 57 16V48Q57 57 48 57H16Q7 57 7 48Z", NAVY)
    s += p.shape(gear(32, 32, 20, 14.5, 8 if p.mid else 6), RED, p.w * 0.8)
    return s + p.circle(32, 32, 6, PAPER, True, p.w * 0.8)


def disk(p):
    s = p.circle(32, 32, 27, STEEL_LIGHT)
    s += flat("M32 32L52 13.500A27 27 0 0 1 58.500 28Z", "#ffffff", 0.95) + flat("M32 32L12 50.500A27 27 0 0 1 5.500 36Z", "#ffffff", 0.95)
    s += flat("M32 32L38 5.800A27 27 0 0 1 49 11Z", VIOLET, 0.55) + flat("M32 32L26 58.200A27 27 0 0 1 15 53Z", TEAL, 0.60)
    s += p.circle(32, 32, 27, "none")
    return s + p.circle(32, 32, 9.5, STEEL, True, p.w * 0.7) + p.circle(32, 32, 3.8, PAPER, True, p.w * 0.6)


def safe(p):
    s = p.shape("M10 52H20V59H10ZM44 52H54V59H44Z", STEEL)
    s += p.shape("M4 11Q4 6 9 6H55Q60 6 60 11V50Q60 55 55 55H9Q4 55 4 50Z", TEAL)
    if p.fine:
        s += p.shape("M11 13H53V48H11Z", "#ffffff33", p.w * 0.6)
    s += p.circle(32, 30.5, 11, PAPER, True, p.w * 0.8)
    return s + p.line("M26 24.500L38 36.500M38 24.500L26 36.500", NAVY, max(3.2, p.w * 0.8)) + p.circle(32, 30.5, 4, AMBER, True, p.w * 0.6)


def link(p):
    s = p.shape("M8 14Q8 8 14 8H50Q56 8 56 14V50Q56 56 50 56H14Q8 56 8 50Z", BLUE)
    return s + p.line("M21 43L42 22M26.500 21.500H42.500V37.500", PAPER, max(5.5, p.w * 1.2))


# ---- корзина ----
def bin_body(p):
    s = p.shape("M12 23H52L48.500 55Q48 59 44 59H20Q16 59 15.500 55Z", STEEL)
    s += flat("M41 24.500H50.200L47 54.800Q46.700 57.300 44 57.300H38Z", STEEL_DARK, 0.75)
    s += flat("M14 24.500H19L21.500 57.300H20Q17.300 57.300 17 54.800Z", STEEL_LIGHT)
    k = 2.6 if p.fine else 64 / p.size * 1.1
    s += p.line("M24.500 31L26 51M32 31V51M39.500 31L38 51" if p.mid else "M27 31V51M37 31V51", INK, k)
    return s


def trash(p):
    s = bin_body(p) + p.line("M25 12.500V9Q25 6 28 6H36Q39 6 39 9V12.500", INK, p.w * 1.15)
    s += p.shape("M7 16Q7 12.500 10.500 12.500H53.500Q57 12.500 57 16V20Q57 23 54 23H10Q7 23 7 20Z", STEEL_LIGHT)
    return s + (flat("M9 18.500H55V20Q55 21.500 53.500 21.500H10.500Q9 21.500 9 20Z", STEEL, 0.8) if p.mid else "")


def trash_full(p):
    s = p.shape("M15 27L12 14L22 8L30 13V28Z", PAPER)
    s += p.shape("M37 28L35 9L47 5L53 17L49 28Z", AMBER_LIGHT)
    s += p.shape("M22 28L21 17L29 10L40 13L43 28Z", "#ffffff")
    if p.fine:
        s += p.line("M27 17L31 22L36 18M29 27L31 22", RULE, 2) + p.line("M41 12L45 16L48 13", AMBER_DARK, 2)
    s += bin_body(p)
    return s + p.shape("M8 23.500Q8 20.500 11 20.500H53Q56 20.500 56 23.500T53 28H11Q8 28 8 25Z", STEEL_LIGHT)


ART = {
    "art-folder": folder, "art-folder-docs": folder_docs, "art-folder-down": folder_down,
    "art-folder-pics": folder_pics, "art-folder-music": folder_music, "art-folder-desk": folder_desk,
    "art-folder-apps": folder_apps, "art-folder-home": folder_home,
    "art-text": text, "art-md": markdown, "art-doc": document, "art-pdf": pdf, "art-table": table,
    "art-conf": config, "art-font": font, "art-file": unknown,
    "art-image": image, "art-audio": audio, "art-video": video, "art-archive": archive,
    "art-code": code, "art-web": web, "art-program": program, "art-disk": disk, "art-safe": safe, "art-link": link,
    "art-trash": trash, "art-trash-full": trash_full,
}


def render(name, size):
    body = ART[name](Pen(size))
    svg = f'<svg xmlns="http://www.w3.org/2000/svg" viewBox="-2 -2 68 68" width="64" height="64">{body}</svg>'
    ss = 4 if size < 64 else 2
    png = subprocess.run(["rsvg-convert", "-w", str(size * ss), "-h", str(size * ss)], input=svg.encode(),
                         capture_output=True, check=True).stdout
    img = Image.open(io.BytesIO(png)).convert("RGBA")
    if size >= 24:
        # Светлая кромка, как у наклейки: без неё пластинка и терминал теряются на тёмном.
        k = max(1, round(size * ss / 42)) * 2 + 1
        a = img.getchannel("A")
        edge = a.filter(ImageFilter.MaxFilter(k)).filter(ImageFilter.GaussianBlur(ss * 0.4))
        under = Image.new("RGBA", img.size, PAPER)
        under.putalpha(ImageChops.lighter(edge.point(lambda v: v * 9 // 10), a))
        under.alpha_composite(img)
        img = under
    return img.resize((size, size), Image.LANCZOS)


def main(path):
    sizes = (128, 48, 24, 16)
    cols = 9
    cw, ch = 210, 150
    rows = -(-len(ART) // cols)
    out = Image.new("RGBA", (cols * cw, rows * ch * 2), "#f3ecdc")
    out.paste("#1b2233", (0, rows * ch, cols * cw, rows * ch * 2))
    for i, name in enumerate(ART):
        x, y = i % cols * cw + 8, i // cols * ch + 10
        for s in sizes:
            img = render(name, s)
            for dy in (0, rows * ch):
                out.alpha_composite(img, (x + (0 if s == 128 else 138), y + dy + {128: 0, 48: 0, 24: 60, 16: 96}[s]))
    out.save(path)


if __name__ == "__main__":
    main(sys.argv[1])
