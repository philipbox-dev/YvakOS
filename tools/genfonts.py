#!/usr/bin/env python3
"""ЫвакОС - набор векторных шрифтов kernel/assets/fonts.ypf.

    python3 tools/genfonts.py [папка со шрифтами...]

Переменные шрифты превращаются в обычные, лишние алфавиты убираются. Файлы, у которых в
лицензии есть зарезервированное имя, кладутся как есть: изменённым нельзя носить это имя.
Формат: "YPF1", число, записи по 64 байта (имя 40, вес u16, флаги u16, u32 смещение,
размер, сжатый размер, u32 семейство, u32 0), потом сами файлы, сжатые deflate."""
import glob, io, os, struct, sys, zlib
from fontTools import subset
from fontTools.ttLib import TTFont
from fontTools.varLib import instancer

OUT = os.path.join(os.path.dirname(__file__), '..', 'kernel', 'assets', 'fonts.ypf')
DIRS = sys.argv[1:] or ['/usr/share/fonts', os.path.expanduser('~/.local/share/fonts')]
ITALIC, MONO = 1, 2
KEEP = list(range(0x20, 0x7F)) + list(range(0xA0, 0x180)) + list(range(0x400, 0x530)) + list(range(0x2010, 0x2060)) + \
       [0x20AC, 0x20BD, 0x2116, 0x2122, 0x2190, 0x2191, 0x2192, 0x2193, 0x2212, 0x221A, 0x221E, 0x2248, 0x2260, 0x2264, 0x2265] + list(range(0x2500, 0x25A0))
# Порядок семейств менять нельзя: по нему документы помнят шрифт. Новые дописывать в конец.
# файл, вес, флаги, можно ли менять файл, оси для переменного
FAMILIES = [
    ('Hack', [('Hack-Regular.ttf', 400, MONO, 0, None), ('Hack-Bold.ttf', 700, MONO, 0, None)]),
    ('Liberation Sans', [('LiberationSans-Regular.ttf', 400, 0, 0, None), ('LiberationSans-Bold.ttf', 700, 0, 0, None),
                         ('LiberationSans-Italic.ttf', 400, ITALIC, 0, None)]),
    ('Liberation Serif', [('LiberationSerif-Regular.ttf', 400, 0, 0, None), ('LiberationSerif-Bold.ttf', 700, 0, 0, None),
                          ('LiberationSerif-Italic.ttf', 400, ITALIC, 0, None)]),
    ('Liberation Mono', [('LiberationMono-Regular.ttf', 400, MONO, 0, None), ('LiberationMono-Bold.ttf', 700, MONO, 0, None)]),
    ('Adwaita Mono', [('AdwaitaMono-Regular.ttf', 400, MONO, 1, None), ('AdwaitaMono-Bold.ttf', 700, MONO, 1, None)]),
    ('Roboto', [('Roboto-Regular.ttf', 400, 0, 1, None), ('Roboto-Bold.ttf', 700, 0, 1, None)]),
    ('Roboto Condensed', [('RobotoCondensed-Regular.ttf', 400, 0, 1, None), ('RobotoCondensed-Bold.ttf', 700, 0, 1, None)]),
    ('Source Sans 3', [('SourceSans3-Regular.otf', 400, 0, 0, None), ('SourceSans3-Bold.otf', 700, 0, 0, None)]),
    ('Noto Serif', [('NotoSerif-Regular.ttf', 400, 0, 1, None), ('NotoSerif-Bold.ttf', 700, 0, 1, None)]),
    ('Cormorant', [('Cormorant[wght].ttf', 500, 0, 1, {'wght': 500}), ('Cormorant[wght].ttf', 700, 0, 1, {'wght': 700}),
                   ('Cormorant-Italic[wght].ttf', 500, ITALIC, 1, {'wght': 500})]),
    ('Unbounded', [('Unbounded[wght].ttf', 400, 0, 1, {'wght': 400}), ('Unbounded[wght].ttf', 700, 0, 1, {'wght': 700})]),
    ('Tektur', [('Tektur_VariableFont_wdth,wght.ttf', 400, 0, 1, {'wght': 400, 'wdth': 100}), ('Tektur_VariableFont_wdth,wght.ttf', 700, 0, 1, {'wght': 700, 'wdth': 100})]),
    ('Ruslan Display', [('RuslanDisplay-Regular.ttf', 400, 0, 1, None)]),
    ('Marck Script', [('MarckScript-Regular.ttf', 400, 0, 0, None)]),
]


def find(name):
    for d in DIRS:
        for f in glob.iglob(d + '/**/*', recursive=True):
            if os.path.basename(f) == name:
                return f
    raise SystemExit('нет файла ' + name)


def load(name, change, axes):
    path = find(name)
    font = TTFont(path)
    text = ' '.join(font['name'].getDebugName(i) or '' for i in (0, 13))
    if change and 'Reserved' in text:
        raise SystemExit(name + ': имя зарезервировано, менять нельзя')
    if not change:
        return open(path, 'rb').read()
    if axes:
        font = instancer.instantiateVariableFont(font, axes)
    o = subset.Options()
    o.layout_features = []
    o.hinting = False
    o.name_IDs = ['*']
    s = subset.Subsetter(o)
    s.populate(unicodes=KEEP)
    s.subset(font)
    b = io.BytesIO()
    font.save(b)
    return b.getvalue()


def main():
    rows, blob = [], b''
    for fam, (name, files) in enumerate(FAMILIES):
        for file, weight, flags, change, axes in files:
            raw = load(file, change, axes)
            z = zlib.compress(raw, 9)[2:-4]
            rows.append((name, weight, flags, len(blob), len(raw), len(z), fam))
            blob += z
            print('%-18s %d %d %6d КБ -> %d КБ' % (name, weight, flags, len(raw) // 1024, len(z) // 1024))
    base = 8 + 64 * len(rows)
    with open(OUT, 'wb') as f:
        f.write(b'YPF1' + struct.pack('<I', len(rows)))
        for name, w, fl, off, n, zn, fam in rows:
            f.write(name.encode().ljust(40, b'\0') + struct.pack('<HHIIIII', w, fl, base + off, n, zn, fam, 0))
        f.write(blob)
    print(os.path.getsize(OUT) // 1024, 'КБ')


if __name__ == '__main__':
    main()
