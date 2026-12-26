#!/usr/bin/env python3
# ЫвакОС - запасной шрифт из GNU Unifont (.hex) в kernel/assets/unifont.bin.
# Inter и JetBrains Mono знают латиницу, кириллицу и немного знаков. Всё остальное
# (греческий, стрелки, рамки, математика, иероглифы, арабский) раньше рисовалось
# вопросом, а теперь берётся отсюда.
#
# Формат: "YKUF", u32 число глифов, затем записи по 8 байт отсортированные по коду:
# u32 (код | 0x80000000, если глиф шириной 16), u32 смещение данных от начала файла.
# Данные: 16 строк по 1 байту (ширина 8) или по 2 байта (ширина 16), старший бит слева.
import gzip, struct, sys

# Плоскости 0 и 1: весь BMP и SMP (математические буквы, старые письменности, ноты).
# Дальние иероглифы плоскости 2 не берём: ещё 3 МБ ради редких знаков.
MAX_CP = 0x1FFFF

def main(src, dst):
    op = gzip.open if src.endswith('.gz') else open
    glyphs = {}
    with op(src, 'rt', encoding='ascii') as f:
        for line in f:
            line = line.strip()
            if not line or ':' not in line:
                continue
            cp_s, bits = line.split(':', 1)
            cp = int(cp_s, 16)
            if cp > MAX_CP or len(bits) not in (32, 64):
                continue
            glyphs[cp] = bytes.fromhex(bits)
    cps = sorted(glyphs)
    head = 8 + 8 * len(cps)
    index, data = bytearray(), bytearray()
    for cp in cps:
        g = glyphs[cp]
        index += struct.pack('<II', cp | (0x80000000 if len(g) == 32 else 0), head + len(data))
        data += g
    with open(dst, 'wb') as f:
        f.write(b'YKUF' + struct.pack('<I', len(cps)) + index + data)
    print(f'{dst}: глифов {len(cps)}, {head + len(data)} байт')

if __name__ == '__main__':
    main(sys.argv[1], sys.argv[2])
