#!/usr/bin/env python3
"""ЫвакОС - схема Telegram из текста в таблицу.

Разбирать ответы руками нельзя: в Message больше тридцати полей, и с каждым слоем
они меняются. Поэтому схема лежит в kernel/assets/tl.bin, а разбор один на всех.

Запуск: python3 tools/gentl.py
Читает tools/tl/*.tl, пишет kernel/assets/tl.bin и kernel/src/tg/tl_ids.hpp.
С --functions ФАЙЛ пишет только таблицу, где есть ещё и методы: по ней тесты читают
наши исходящие запросы и ловят поле не на своём месте. В образ она не идёт.

Формат tl.bin, всё little endian:
  "YTL1", число конструкторов, число полей, размер пула строк
  конструкторы по возрастанию id: id, name, type, first, count (по u32)
  поля: name u32, kind u8, elem u8, flagField u8, bit u8
  пул строк
"""
import re
import struct
import sys

K_INT, K_LONG, K_DOUBLE, K_BYTES, K_BOOL, K_TRUE, K_I128, K_I256, K_OBJ, K_VEC, K_FLAGS = range(11)
BASIC = {"int": K_INT, "long": K_LONG, "double": K_DOUBLE, "string": K_BYTES, "bytes": K_BYTES,
         "Bool": K_BOOL, "true": K_TRUE, "int128": K_I128, "int256": K_I256, "#": K_FLAGS}
NO_FLAG = 0xFF
LINE = re.compile(r"^([\w.]+)#([0-9a-f]+)\s+(.*)=\s*([\w.<>]+)\s*;\s*$")


def kind_of(t):
    t = t.lstrip("%")
    if t in BASIC:
        return BASIC[t], 0
    m = re.match(r"^[Vv]ector<(.+)>$", t)
    if m:
        return K_VEC, kind_of(m.group(1))[0]
    return K_OBJ, 0


def read(path):
    ctors, funcs = [], []
    target = ctors
    for raw in open(path, encoding="utf8"):
        line = raw.strip()
        if line == "---functions---":
            target = funcs
        elif line == "---types---":
            target = ctors
        m = LINE.match(line)
        if not m or line.startswith("//"):
            continue
        name, cid, args, typ = m.groups()
        target.append((name, int(cid, 16), [a for a in args.split() if not a.startswith("{")], typ))
    return ctors, funcs


def fields_of(args):
    out, names = [], []
    for a in args:
        fname, t = a.split(":", 1)
        flag, bit = NO_FLAG, 0
        m = re.match(r"^(\w+)\.(\d+)\?(.+)$", t)
        if m:
            flag, bit, t = names.index(m.group(1)), int(m.group(2)), m.group(3)
        kind, elem = kind_of(t)
        names.append(fname)
        out.append((fname, kind, elem, flag, bit))
    return out


def ident(name):
    return name.replace(".", "_")


def main():
    ctors, funcs = [], []
    for path in ("tools/tl/mtproto_api.tl", "tools/tl/telegram_api.tl"):
        c, f = read(path)
        ctors += c
        funcs += f
    only_table = sys.argv[2] if len(sys.argv) > 2 and sys.argv[1] == "--functions" else None
    seen = {}
    for c in ctors + (funcs if only_table else []):
        seen[c[1]] = c
    table = sorted(seen.values(), key=lambda c: c[1])

    pool = bytearray()
    index = {}

    def intern(s):
        if s not in index:
            index[s] = len(pool)
            pool.extend(s.encode() + b"\0")
        return index[s]

    recs, fields = [], []
    for name, cid, args, typ in table:
        fs = fields_of(args)
        recs.append(struct.pack("<5I", cid, intern(name), intern(typ), len(fields), len(fs)))
        for fname, kind, elem, flag, bit in fs:
            fields.append(struct.pack("<I4B", intern(fname), kind, elem, flag, bit))

    with open(only_table or "kernel/assets/tl.bin", "wb") as o:
        o.write(b"YTL1" + struct.pack("<3I", len(recs), len(fields), len(pool)))
        o.write(b"".join(recs) + b"".join(fields) + bytes(pool))

    if only_table:
        return
    with open("kernel/src/tg/tl_ids.hpp", "w", encoding="utf8") as o:
        o.write("// Сгенерировано tools/gentl.py, руками не править.\n#pragma once\n#include \"../types.h\"\n\n")
        o.write("namespace yvak::tg {\n")
        for name, cid, _, _ in table:
            o.write(f"constexpr u32 C_{ident(name)} = 0x{cid:08x};\n")
        for name, cid, _, _ in funcs:
            o.write(f"constexpr u32 F_{ident(name)} = 0x{cid:08x};\n")
        o.write("}\n")
    print(f"конструкторов {len(recs)}, полей {len(fields)}, функций {len(funcs)}, байт {16 + 20 * len(recs) + 8 * len(fields) + len(pool)}")


if __name__ == "__main__":
    main()
