#!/usr/bin/env python3
# Собирает папку в один файл .ypak, который ядро распаковывает при загрузке.
# Формат: "YPAK" | u32 файлов | затем на каждый файл:
#   u16 длина пути | путь (без нуля, с / внутри) | u32 размер | данные
import os
import struct
import sys


def pack(src, out):
    files = []
    for root, _, names in os.walk(src):
        for n in sorted(names):
            full = os.path.join(root, n)
            rel = os.path.relpath(full, src).replace(os.sep, '/')
            files.append((rel, open(full, 'rb').read()))
    files.sort()
    with open(out, 'wb') as f:
        f.write(b'YPAK')
        f.write(struct.pack('<I', len(files)))
        for rel, data in files:
            p = rel.encode('utf-8')
            f.write(struct.pack('<H', len(p)))
            f.write(p)
            f.write(struct.pack('<I', len(data)))
            f.write(data)
    return len(files)


if __name__ == '__main__':
    if len(sys.argv) != 3:
        print('использование: mkypak.py <папка> <выход.ypak>')
        sys.exit(1)
    n = pack(sys.argv[1], sys.argv[2])
    print(f'{sys.argv[2]}: файлов {n}, байт {os.path.getsize(sys.argv[2])}')
