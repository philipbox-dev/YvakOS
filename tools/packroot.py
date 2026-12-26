#!/usr/bin/env python3
"""Корень Linux (tools/webkitroot.py) одним сжатым файлом для раздела EFI: linux/root.ylx.

    python3 tools/packroot.py КОРЕНЬ ВЫХОД.ylx

Ядро подключает его только для чтения в /linux/debian (fs/packvol.cpp), так что браузер
и видео работают без раздела данных. Все файлы идут подряд одним потоком, поток режется
на куски по 128 КБ, каждый сжат deflate отдельно: чтение с любого места распаковывает
один кусок. Ссылки хранятся как в корне для ЫвакОС: файлом "!<symlink>цель".

Формат (всё little-endian):
  заголовок 64 байта: "YLX1", версия, размер куска, узлов, кусков, байт имён,
                      смещения узлов, имён, таблицы кусков, данных; размер потока
  узел 32 байта: смещение имени u32, длина имени u16, флаги u16 (1 - папка), mtime u32,
                 0 u32, размер u64, поле u64: у файла - смещение в потоке, у папки -
                 первый ребёнок | число детей << 32. Узел 0 - корень, дети подряд.
  куски: (кусков + 1) смещений u64 от начала данных; бит 63 - кусок не сжат.
  сразу за ними CRC32 каждого куска в распакованном виде, u32: ядро ловит порченые
  байты (сбой чтения с флешки) и перечитывает кусок.
"""
import os
import struct
import sys
import zlib
from multiprocessing import Pool

CHUNK = 128 * 1024
STORED = 1 << 63
LINK_MAGIC = b"!<symlink>"
# Пишет туда сам ЫвакОС (подставленные папки), в образе им делать нечего.
SKIP_TOP = {"tmp", "proc", "sys", "dev"}
# Пустые папки, которые нужны всегда: на них ЫвакОС подставляет записываемые
# (/tmp, /root, /var/cache) и папки файлов (/media/file, /media/home).
EMPTY = ["media", "root", "tmp", "var", "var/cache"]


def squeeze(chunk):
    if os.environ.get("YLX_STORE"):
        return (chunk, True, zlib.crc32(chunk))
    o = zlib.compressobj(9, zlib.DEFLATED, -15, 9)
    z = o.compress(chunk) + o.flush()
    crc = zlib.crc32(chunk)
    return (z, False, crc) if len(z) < len(chunk) else (chunk, True, crc)


def walk(root):
    """Узлы в порядке обхода в ширину: дети каждой папки идут подряд."""
    nodes = [{"name": b"", "dir": True, "path": root, "mtime": 0}]
    skipped = {os.path.join(root, x) for x in SKIP_TOP}
    i = 0
    while i < len(nodes):
        n = nodes[i]
        i += 1
        if not n["dir"]:
            continue
        real = os.path.isdir(n["path"]) and n["path"] not in skipped
        names = set(os.listdir(n["path"])) if real else set()
        rel = os.path.relpath(n["path"], root)
        for e in EMPTY:
            parent, _, leaf = e.rpartition("/")
            if (parent or ".") == rel:
                names.add(leaf)
        n["first"] = len(nodes)
        n["count"] = len(names)
        for name in sorted(names):
            p = os.path.join(n["path"], name)
            if not os.path.lexists(p):
                nodes.append({"name": name.encode(), "dir": True, "path": p, "mtime": 0})
                continue
            st = os.lstat(p)
            is_dir = os.path.isdir(p) and not os.path.islink(p)
            nodes.append({"name": name.encode(), "dir": is_dir, "path": p, "mtime": int(st.st_mtime) & 0xFFFFFFFF})
    return nodes


def content(n):
    if os.path.islink(n["path"]):
        return LINK_MAGIC + os.readlink(n["path"]).encode()
    with open(n["path"], "rb") as f:
        return f.read()


def main():
    layer = "--layer" in sys.argv        # слой программы (tools/lxstore.py), не целый корень
    args = [a for a in sys.argv[1:] if a != "--layer"]
    if len(args) != 2:
        print(__doc__)
        return 1
    root, out = args
    if layer:
        EMPTY.clear()
    elif not os.path.exists(os.path.join(root, "usr/bin/ywpe")):
        print("packroot: в " + root + " нет usr/bin/ywpe")
        return 1
    nodes = walk(root)
    stream = bytearray()
    for n in nodes:
        if n["dir"]:
            continue
        data = content(n)
        n["off"] = len(stream)
        n["size"] = len(data)
        stream += data
    chunks = [bytes(stream[i:i + CHUNK]) for i in range(0, len(stream), CHUNK)]
    with Pool() as pool:
        packed = pool.map(squeeze, chunks, chunksize=16)

    names = bytearray()
    table = bytearray()
    for n in nodes:
        name_off = len(names)
        names += n["name"]
        if n["dir"]:
            field, size, flags = n["first"] | (n["count"] << 32), 0, 1
        else:
            field, size, flags = n["off"], n["size"], 0
        table += struct.pack("<IHHIIQQ", name_off, len(n["name"]), flags, n["mtime"], 0, size, field)
    offs = []
    pos = 0
    for z, stored, _ in packed:
        offs.append(pos | (STORED if stored else 0))
        pos += len(z)
    offs.append(pos)

    head = 64
    nodes_off = head
    names_off = nodes_off + len(table)
    chunks_off = names_off + len(names)
    chunks_off = (chunks_off + 7) & ~7
    data_off = chunks_off + 8 * len(offs) + 4 * len(packed)
    tmp = out + ".tmp"
    with open(tmp, "wb") as f:
        f.write(struct.pack("<4sIIIIIQQQQQ", b"YLX1", 2, CHUNK, len(nodes), len(chunks), len(names),
                            nodes_off, names_off, chunks_off, data_off, len(stream)))
        f.write(b"\0" * (head - f.tell()))
        f.write(table)
        f.write(names)
        f.write(b"\0" * (chunks_off - f.tell()))
        f.write(struct.pack("<%dQ" % len(offs), *offs))
        f.write(struct.pack("<%dI" % len(packed), *[c for _, _, c in packed]))
        for z, _, _ in packed:
            f.write(z)
    os.replace(tmp, out)
    print("packroot: %d узлов, %d МБ -> %d МБ" % (len(nodes), len(stream) >> 20, os.path.getsize(out) >> 20))
    return 0


if __name__ == "__main__":
    sys.exit(main())
