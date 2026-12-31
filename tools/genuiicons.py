#!/usr/bin/env python3
# ЫвакОС - генератор иконок нового интерфейса (формат YKI2).
# Значки - Lucide (ISC, kernel/assets/lucide/LICENSE), растрирование через
import io
import os
import re
import struct
import subprocess
import sys
from concurrent.futures import ThreadPoolExecutor

from PIL import Image, ImageDraw, ImageFilter

ROOT = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, ROOT)
import fileart
SRC = os.path.join(ROOT, "..", "kernel", "assets", "lucide")

TILES = {
    "app-terminal":  ("terminal",       0x2B3A55, 0x24334D),
    "app-lxstore":   ("package",        0xF2A93B, 0xD9822B),
    "app-weather":  ("cloud-sun",      0x58A6F0, 0x2F78D0),
    "app-vault":    ("key-round",      0xE8A33D, 0xC2542D),
    "app-connect":  ("smartphone",     0xE5533D, 0x8E2A4F),
    "app-backup":   ("archive-restore", 0x4FA7A0, 0x2C6E7E),
    "app-share":    ("smartphone",     0x5BC07A, 0x2F9A6B),
    "app-update":    ("refresh-cw",     0x4C8DF0, 0x2F62C4),
    "app-files":     ("folder",         0xF6C14B, 0xF0B429),
    "app-notepad":   ("notebook-pen",   0x5B95E8, 0x3769C7),
    "app-calc":      ("calculator",     0x3CBFA2, 0x23917A),
    "app-settings":  ("settings",       0x8A94A6, 0x5D6678),
    "app-tasks":     ("list-checks",    0xE8604F, 0xC23B2D),
    "app-calendar":  ("calendar-days",  0xF07A6A, 0xD24A3C),
    "app-newyear":   ("sparkles",       0xF2B229, 0xD8432F),
    "app-clock":     ("alarm-clock",    0x45B3D1, 0x2A86A6),
    "app-taskmgr":   ("activity",       0x5BC07A, 0x369456),
    "app-notes":     ("sticky-note",    0xFFE27A, 0xF7D154),
    "app-photos":    ("image",          0xA27BEA, 0x7A52CF),
    "app-paint":     ("palette",        0xF29155, 0xD9652D),
    "app-ide":       ("code-xml",       0x6E7CF0, 0x4A55CC),
    "app-razum":     ("sparkles",       0xE0607E, 0x9B4FD0),
    "app-welcome":   ("house",          0xE05A4A, 0xA83426),
    "app-charmap":   ("type",           0xE77FB5, 0xC45590),
    "app-music":     ("music",          0xF0729A, 0xCC4772),
    "app-telegram":  ("send",           0x37AEE2, 0x1E96C8),
    "app-audias":    ("audio-lines",    0xF0729A, 0xCC4772),
    "app-ylayer":    ("layers",         0xE8A33D, 0xC2542D),
    "app-recorder":  ("mic-vocal",      0xE8604F, 0xC23B2D),
    "app-convert":   ("repeat",         0x5B8DEF, 0x3A66C4),
    "app-board":     ("pencil",         0x2D7A55, 0x1F5C3F),
    "app-testtools": ("gauge",          0x3DBE7E, 0x23915A),
    "app-hardware":  ("cpu",            0x58A6C9, 0x35789D),
    "app-usb":       ("usb",            0x7B8BA8, 0x55617D),
    "app-about":     ("info",           0x4C6FA8, 0x31497A),
    "app-script":    ("braces",         0x5C8FE0, 0x3A62B5),
    "app-game":      ("gamepad-2",      0x8C6FE0, 0x6247BB),
    "app-tetris":    ("blocks",         0x9A6FE6, 0x6C47C2),
    "app-snake":     ("worm",           0x6CCB6A, 0x3E9A3C),
    "app-2048":      ("grid-2x2",       0xF2B258, 0xD58A2C),
    "app-mines":     ("bomb",           0x8E99AE, 0x5E687D),
    "app-arkanoid":  ("brick-wall",     0xEB7356, 0xC54A30),
    "app-pong":      ("circle-dot",     0x55B9D6, 0x3187AB),
    "app-life":      ("hash",           0x6BC78E, 0x3D9962),
    "app-mandel":    ("gem",            0x7C86F0, 0x4D57C8),
    "app-matrix":    ("binary",         0x46C46A, 0x237C3E),
    "app-catch":     ("hand",           0xF09A5A, 0xD0702E),
    "app-hello":     ("smile",          0xF5C04F, 0xD99A26),
    "app-brush":     ("paintbrush",     0xF29155, 0xD9652D),
    "app-program":   ("app-window",     0x6D7A93, 0x4A556C),
    "app-lock":      ("lock",           0x3A4256, 0x262C3B),
    "app-mail":      ("mail",           0x5B95E8, 0x3769C7),
    "app-text":      ("file-text",      0x4FB3A5, 0x2E8679),
    "app-docs":      ("book-open",      0xE2896B, 0xBD5A3C),
    "app-pause":     ("leaf",           0x7FB79E, 0x4B8A72),
    "app-bot":       ("bot",            0xE0607E, 0x9B4FD0),
}
# Значок из готовой картинки: нарисован руками и лежит в kernel/assets/icons-src.
IMAGE_TILES = {
    "app-browser":   "browser.png",
}
TILE_SIZES = [16, 20, 24, 32, 40, 48, 64, 96, 128]
# Файлы и папки (tools/fileart.py): 128 нужен большому превью, 96 - столу на 4K.
ART_SIZES = [16, 20, 24, 32, 40, 48, 64, 96, 128]

LINE = [
    "binary", "hash", "blocks", "mail",
    "chevron-left", "chevron-right", "chevron-up", "chevron-down", "arrow-left", "arrow-right",
    "arrow-up", "x", "minus", "square", "copy", "search", "plus", "trash-2", "package", "scissors",
    "clipboard", "clipboard-paste", "pencil", "folder", "folder-open", "file", "file-text",
    "refresh-cw", "power", "rotate-ccw", "log-out", "lock", "user", "monitor", "hard-drive",
    "volume-2", "volume-1", "volume-x", "headphones", "hand", "grid-2x2", "keyboard", "bell", "check", "circle-check", "circle",
    "crop", "pen-line", "highlighter", "move-up-right", "save-all", "camera", "mouse-pointer",
    "star", "save", "download", "menu", "history", "undo-2", "redo-2", "list", "layout-grid",
    "eye", "file-code", "file-image", "file-audio", "archive", "send", "square-pen", "paperclip", "file-down",
    "memory-stick", "gauge", "globe", "shield", "ellipsis", "ellipsis-vertical", "play", "pause",
    "flag", "hourglass", "sun", "moon", "languages", "brain", "message-square",
    "message-square-plus", "folder-plus", "file-plus", "app-window", "layers", "settings",
    "calendar", "calendar-days", "clock", "alarm-clock", "timer", "info", "palette", "sparkles",
    "house", "list-checks", "list-todo", "sticky-note", "image", "terminal", "calculator",
    "activity", "cpu", "usb", "type", "music", "notebook-pen", "code-xml", "braces",
    "delete", "arrow-down-up", "text-cursor-input", "book-open", "wrench", "bot", "gamepad-2",
    "paintbrush", "eraser", "paint-bucket", "pipette", "square-dashed",
    "skip-back", "skip-forward", "shuffle", "repeat", "repeat-1", "disc-3", "mic-vocal",
    "list-music", "library", "audio-lines", "list-plus", "list-end",
    "wifi", "wifi-off", "wifi-low", "wifi-high", "wifi-zero", "ethernet-port", "smartphone",
    "network", "cable", "globe-lock", "router", "rotate-cw", "bookmark", "bookmark-plus",
    "zoom-in", "zoom-out", "shield-check", "shield-alert", "sliders-horizontal", "scaling",
    "a-large-small", "external-link", "link", "file-down", "monitor-cog", "mouse-pointer-2",
    "scroll-text", "lock-keyhole",
    "bold", "underline", "strikethrough", "align-left", "align-center", "align-right",
    "list-ordered",
    "reply", "pin", "pin-off", "forward", "image-down", "check-check", "users", "megaphone", "message-circle", "bell-off", "smile",
    "phone",
    "square-plus", "eye-off", "columns-2", "copy-plus", "leaf", "coffee", "mountain", "snowflake",
    "radio", "film", "video",
    "captions", "flip-horizontal-2", "flip-vertical-2", "contrast",
    "cloud", "cloud-rain", "cloud-snow", "cloud-lightning", "cloud-fog", "cloud-sun", "cloud-moon",
    "thermometer", "droplets", "wind", "qr-code", "key-round", "printer", "server", "bluetooth",
    "archive-restore", "spell-check",
]
LINE_SIZES = [14, 16, 18, 20, 24, 28, 32, 36, 40, 48, 64]

def svg_text(name, color="#ffffff", width=None):
    with open(os.path.join(SRC, name + ".svg")) as f:
        s = f.read()
    s = s.replace("currentColor", color)
    if width is not None:
        s = re.sub(r'stroke-width="[0-9.]+"', 'stroke-width="%s"' % width, s)
    return s

def rasterize(svg, size):
    png = subprocess.run(["rsvg-convert", "-w", str(size), "-h", str(size)],
                         input=svg.encode(), capture_output=True, check=True).stdout
    return Image.open(io.BytesIO(png)).convert("RGBA")

def stroke_for(size):
    if size <= 14:
        return 2.25
    if size <= 18:
        return 2.0
    if size <= 24:
        return 1.9
    return 1.75

def hexrgb(h):
    return ((h >> 16) & 255, (h >> 8) & 255, h & 255)

INK = (22, 27, 38)

def lum(c):
    return 0.299 * c[0] + 0.587 * c[1] + 0.114 * c[2]

def tile(icon, top, bottom, size):
    ss = 4
    S = size * ss
    t, b = hexrgb(top), hexrgb(bottom)
    base = tuple((t[i] * 2 + b[i]) // 3 for i in range(3))
    bw = max(1.0, size / 22.0) if size >= 20 else 1.0
    r = int(S * 0.26)
    img = Image.new("RGBA", (S, S), (0, 0, 0, 0))
    d = ImageDraw.Draw(img)
    d.rounded_rectangle([0, 0, S - 1, S - 1], radius=r, fill=INK + (255,))
    inset = int(bw * ss)
    d.rounded_rectangle([inset, inset, S - 1 - inset, S - 1 - inset], radius=max(1, r - inset), fill=base + (255,))
    out = img.resize((size, size), Image.LANCZOS)
    g = max(8, int(round(size * 0.54)))
    light = lum(base) > 150
    col = "#161b26" if light else "#fbf7ee"
    glyph = rasterize(svg_text(icon, col, 2.4 if size >= 24 else 2.6), g)
    off = (size - g) // 2
    out.alpha_composite(glyph, (off, off))
    return out

# Тёмная тема курсоров: та же форма, заливка и обводка меняются местами, как у Breeze Dark.
CUR_INK, CUR_PAPER = (20, 24, 32, 255), (255, 255, 255, 255)

def cursor_colors(dark):
    return (CUR_PAPER, CUR_INK) if dark else (CUR_INK, CUR_PAPER)

def cursor_arrow(size, dark=False):
    edge, fill = cursor_colors(dark)
    ss = 8
    S = size * ss
    pts = [(0, 0), (0, 16.5), (4.2, 12.6), (7.0, 19.0), (9.6, 17.9), (6.9, 11.7), (12.4, 11.7)]
    sc = (size - 6 * size / 24.0) / 20.0 * ss
    m = size / 24.0
    poly = [(1.5 * m * ss + x * sc, 1.0 * m * ss + y * sc) for x, y in pts]
    img = Image.new("RGBA", (S, S), (0, 0, 0, 0))
    sh = Image.new("L", (S, S), 0)
    ImageDraw.Draw(sh).polygon([(x + 1.2 * m * ss, y + 1.6 * m * ss) for x, y in poly], fill=90)
    sh = sh.filter(ImageFilter.GaussianBlur(ss * 1.2 * m))
    img.paste((0, 0, 0, 255), (0, 0), sh)
    d = ImageDraw.Draw(img)
    d.polygon(poly, fill=edge)
    cx = sum(p[0] for p in poly) / len(poly)
    cy = sum(p[1] for p in poly) / len(poly)
    inner = []
    for x, y in poly:
        inner.append((x + (cx - x) * 0.16, y + (cy - y) * 0.16))
    d.polygon(inner, fill=fill)
    return img.resize((size, size), Image.LANCZOS), (round(2 * m), round(1 * m))

def cursor_from_lines(segments, size, hot, width=1.0, dark=False):
    edge, fill = cursor_colors(dark)
    ss = 8
    S = size * ss
    k = size / 24.0
    img = Image.new("RGBA", (S, S), (0, 0, 0, 0))
    d = ImageDraw.Draw(img)
    for seg in segments:
        pts = [(x * ss * k, y * ss * k) for x, y in seg]
        d.line(pts, fill=edge, width=int((width + 2.2) * ss * k), joint="curve")
    for seg in segments:
        pts = [(x * ss * k, y * ss * k) for x, y in seg]
        d.line(pts, fill=fill, width=int(width * ss * k), joint="curve")
    return img.resize((size, size), Image.LANCZOS), (round(hot[0] * k), round(hot[1] * k))

# Размеры курсора на выбор в настройках; при плотности 2 берётся вдвое больший.
CURSOR_SIZES = (24, 32, 48, 64, 96)

def cursors(size=24, dark=False):
    k = size / 24.0
    out = {}
    out["cur-arrow"] = cursor_arrow(size, dark)
    c = 12
    lines = lambda segs: cursor_from_lines(segs, size, (c, c), 1.4, dark)
    out["cur-text"] = lines([[(9, 4), (15, 4)], [(12, 4), (12, 20)], [(9, 20), (15, 20)]])
    out["cur-ew"] = lines([[(3, c), (21, c)], [(6, c - 3), (3, c), (6, c + 3)], [(18, c - 3), (21, c), (18, c + 3)]])
    out["cur-ns"] = lines([[(c, 3), (c, 21)], [(c - 3, 6), (c, 3), (c + 3, 6)], [(c - 3, 18), (c, 21), (c + 3, 18)]])
    out["cur-nwse"] = lines([[(5, 5), (19, 19)], [(5, 9), (5, 5), (9, 5)], [(15, 19), (19, 19), (19, 15)]])
    out["cur-nesw"] = lines([[(19, 5), (5, 19)], [(15, 5), (19, 5), (19, 9)], [(5, 15), (5, 19), (9, 19)]])
    out["cur-move"] = lines([[(c, 3), (c, 21)], [(3, c), (21, c)],
                             [(c - 3, 6), (c, 3), (c + 3, 6)], [(c - 3, 18), (c, 21), (c + 3, 18)],
                             [(6, c - 3), (3, c), (6, c + 3)], [(18, c - 3), (21, c), (18, c + 3)]])
    edge = "#ffffff" if dark else "#141820"
    inner = "#141820" if dark else "#ffffff"
    hs = max(1, round(22 * k))
    hand = rasterize(svg_text("hand", edge, 5.0), hs)
    hand_w = rasterize(svg_text("hand", inner, 2.0), hs)
    img = Image.new("RGBA", (size, size), (0, 0, 0, 0))
    o = round(k)
    img.alpha_composite(hand, (o, o))
    img.alpha_composite(hand_w, (o, o))
    out["cur-hand"] = (img, (round(9 * k), round(3 * k)))
    return out

def image_tile(name, size):
    path = os.path.join(ROOT, "..", "kernel", "assets", "icons-src", name)
    return Image.open(path).convert("RGBA").resize((size, size), Image.LANCZOS)

def premul_bytes(img):
    data = bytearray()
    raw = img.tobytes()
    for i in range(0, len(raw), 4):
        r, g, b, a = raw[i], raw[i + 1], raw[i + 2], raw[i + 3]
        data += struct.pack("<BBBB", b * a // 255, g * a // 255, r * a // 255, a)
    return bytes(data)

# Набор Breeze из KDE (LGPL, kernel/assets/breeze-LICENSE.txt): только значки
# общего назначения, логотипы чужих продуктов сюда не тащу. Папка берётся с
# системы сборки, в репозитории лежит готовый атлас.
BREEZE_DIR = "/usr/share/icons/breeze/apps/48"
BREEZE = {
    "app-files": "system-file-manager", "app-terminal": "utilities-terminal",
    "app-notepad": "accessories-text-editor", "app-calc": "accessories-calculator",
    "app-settings": "preferences-system", "app-taskmgr": "utilities-system-monitor",
    "app-calendar": "korganizer", "app-clock": "kalarm", "app-notes": "knotes",
    "app-photos": "gwenview", "app-paint": "kolourpaint", "app-ide": "kdevelop",
    "app-music": "elisa", "app-audias": "elisa", "app-text": "kwrite",
    "app-docs": "calligrawords",
}

# Папки, корзина и типы файлов, тоже Breeze. Рисунок 32 идёт до 32 точек, крупнее берётся 64:
# у меньших размеров Breeze чёрный контур, на тёмных темах его не видно.
BREEZE_ROOT = "/usr/share/icons/breeze"
BREEZE_FILES = {
    "art-folder": "places/folder", "art-folder-docs": "places/folder-documents",
    "art-folder-down": "places/folder-downloads", "art-folder-pics": "places/folder-pictures",
    "art-folder-music": "places/folder-music", "art-folder-video": "places/folder-videos",
    "art-folder-desk": "places/folder-desktop", "art-folder-apps": "places/folder-extension",
    "art-folder-home": "places/user-home",
    "art-trash": "places/user-trash", "art-trash-full": "places/user-trash-full",
    "art-text": "mimetypes/text-plain", "art-md": "mimetypes/text-markdown",
    "art-log": "mimetypes/text-x-log",
    "art-doc": "mimetypes/application-vnd.oasis.opendocument.text", "art-pdf": "mimetypes/application-pdf",
    "art-table": "mimetypes/application-vnd.oasis.opendocument.spreadsheet",
    "art-slides": "mimetypes/application-vnd.oasis.opendocument.presentation",
    "art-book": "mimetypes/application-epub+zip",
    "art-conf": "mimetypes/application-toml", "art-font": "mimetypes/font-ttf", "art-file": "mimetypes/unknown",
    "art-image": "mimetypes/image-x-generic", "art-audio": "mimetypes/audio-x-generic",
    "art-video": "mimetypes/video-x-generic", "art-archive": "mimetypes/application-zip",
    "art-deb": "mimetypes/application-x-deb",
    "art-code": "mimetypes/text-x-script", "art-c": "mimetypes/text-x-csrc", "art-cpp": "mimetypes/text-x-c++src",
    "art-h": "mimetypes/text-x-chdr", "art-py": "mimetypes/text-x-python",
    "art-js": "mimetypes/application-javascript", "art-json": "mimetypes/application-json",
    "art-css": "mimetypes/text-css", "art-xml": "mimetypes/application-xml", "art-java": "mimetypes/text-x-java",
    "art-rust": "mimetypes/text-rust", "art-sh": "mimetypes/application-x-shellscript",
    "art-web": "mimetypes/text-html", "art-program": "mimetypes/application-x-executable",
    "art-disk": "mimetypes/application-x-cd-image", "art-link": "mimetypes/application-x-ms-shortcut",
}

def breeze_file(name, size):
    folder, src = BREEZE_FILES[name].split("/")
    with open(os.path.join(BREEZE_ROOT, folder, "32" if size <= 32 else "64", src + ".svg")) as f:
        return rasterize(f.read(), size)

def breeze_icons():
    out = []
    for name, src in BREEZE.items():
        with open(os.path.join(BREEZE_DIR, src + ".svg")) as f:
            svg = f.read()
        for s in TILE_SIZES:
            out.append(("b-" + name, s, 1, (0, 0), premul_bytes(rasterize(svg, s))))
    return out

def main(out_path):
    entries = []
    for name, (icon, top, bottom) in TILES.items():
        for s in TILE_SIZES:
            entries.append((name, s, 1, (0, 0), premul_bytes(tile(icon, top, bottom, s))))
    for name, src in IMAGE_TILES.items():
        for s in TILE_SIZES:
            entries.append((name, s, 1, (0, 0), premul_bytes(image_tile(src, s))))
    # Свои рисунки из fileart.py остаются там, где у Breeze подходящего нет.
    for name in sorted(set(fileart.ART) | set(BREEZE_FILES)):
        for s in ART_SIZES:
            img = breeze_file(name, s) if name in BREEZE_FILES else fileart.render(name, s)
            entries.append((name, s, 1, (0, 0), premul_bytes(img)))
    # Растрирует отдельная программа, поэтому потоков хватает: map хранит порядок.
    def line(job):
        name, s = job
        return (name, s, 0, (0, 0), rasterize(svg_text(name, "#ffffff", stroke_for(s)), s).getchannel("A").tobytes())
    with ThreadPoolExecutor(8) as pool:
        entries += pool.map(line, [(name, s) for name in LINE for s in LINE_SIZES])
    # Размеры одного имени обязаны идти подряд по возрастанию: так их связывает ядро.
    for dark, prefix in ((False, "cur-"), (True, "curd-")):
        sets = [cursors(s, dark) for s in CURSOR_SIZES]
        for name in sets[0]:
            for one in sets:
                img, hot = one[name]
                entries.append((prefix + name[4:], img.size[0], 1, hot, premul_bytes(img)))
    entries += breeze_icons()

    hdr = struct.pack("<4sI", b"YKI2", len(entries))
    off = len(hdr) + 48 * len(entries)
    table = b""
    blob = b""
    for name, size, kind, hot, data in entries:
        nb = name.encode()[:31]
        table += struct.pack("<32sHBBhhII", nb, size, kind, 0, hot[0], hot[1], off + len(blob), 0)
        blob += data
        blob += b"\0" * ((-len(blob)) % 4)
    with open(out_path, "wb") as f:
        f.write(hdr + table + blob)
    print("%s: %d картинок, %d КиБ" % (out_path, len(entries), (len(hdr) + len(table) + len(blob)) // 1024))

if __name__ == "__main__":
    main(sys.argv[1] if len(sys.argv) > 1 else os.path.join(ROOT, "..", "kernel", "assets", "ui.yki2"))
