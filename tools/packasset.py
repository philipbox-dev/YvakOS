#!/usr/bin/env python3
# ЫвакОС - сжимает ресурс для образа ядра: "YZ1\0", размер u64 LE, сырой deflate.
# Распаковывает ui/packed.cpp при первом обращении.
import struct
import sys
import zlib

src, dst = sys.argv[1], sys.argv[2]
data = open(src, 'rb').read()
c = zlib.compressobj(9, zlib.DEFLATED, -15)
open(dst, 'wb').write(b'YZ1\0' + struct.pack('<Q', len(data)) + c.compress(data) + c.flush())
