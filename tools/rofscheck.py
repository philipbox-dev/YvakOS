#!/usr/bin/env python3
"""Проверка чтения чужих файловых систем.

rofscheck.py make ПАПКА          собрать папку с трудными случаями
rofscheck.py check ПАПКА ВЫВОД   сверить вывод test_rofs с этой папкой
"""
import os
import random
import sys
import zlib


def make(root):
    rnd = random.Random(7)
    os.makedirs(root)

    def put(name, data):
        path = os.path.join(root, name)
        os.makedirs(os.path.dirname(path), exist_ok=True)
        with open(path, "wb") as f:
            f.write(data)

    put("пусто.txt", b"")
    put("крошка.txt", b"yvak")
    put("сто-байт.txt", b"0123456789" * 10)
    put("Привет, мир.txt", "Ы".encode() * 3000)
    put("длинное имя " + "ы" * 100 + ".txt", b"long")
    put("нули.bin", bytes(3_000_000))
    put("случайные.bin", rnd.randbytes(5_000_011))
    put("текст.log", b"".join(b"line %d of the log, value %d\n" % (i, i * i) for i in range(120000)))
    put("mix.bin", b"".join(rnd.randbytes(5000) + bytes(9000) + b"abc" * 4000 for _ in range(80)))
    for i in range(1500):
        put(f"много/файл-{i:04}.txt", b"%d\n" % i * (i % 50))
    put("a/b/c/d/e/f/g/глубоко.txt", b"deep")
    with open(os.path.join(root, "дырявый.bin"), "wb") as f:
        for off in (0, 1_000_000, 9_999_000):
            f.seek(off)
            f.write(b"data at %d" % off)
        f.truncate(12_000_000)
    os.symlink("крошка.txt", os.path.join(root, "ссылка.txt"))
    os.symlink("../a/b/c/d/e/f/g/глубоко.txt", os.path.join(root, "много", "вглубь.txt"))


def check(root, out, skip_links):
    want = {}
    for d, _, files in os.walk(root):
        for name in files:
            path = os.path.join(d, name)
            if skip_links and os.path.islink(path):
                continue
            with open(path, "rb") as f:
                data = f.read()
            want[os.path.relpath(path, root)] = (zlib.crc32(data), len(data))
    got = {}
    with open(out, encoding="utf-8") as f:
        for line in f:
            crc, size, path = line.rstrip("\n").split(" ", 2)
            got[path] = (int(crc, 16), int(size))
    wrong = [p for p in want if got.get(p) != want[p]]
    extra = [p for p in got if p not in want]
    for p in wrong[:8]:
        print("не сошлось:", p, "ждали", want[p], "получили", got.get(p))
    for p in extra[:8]:
        print("лишнее:", p)
    print(f"файлов {len(want)}, не сошлось {len(wrong)}, лишних {len(extra)}")
    return 1 if wrong or extra else 0


if __name__ == "__main__":
    if sys.argv[1] == "make":
        make(sys.argv[2])
    else:
        sys.exit(check(sys.argv[2], sys.argv[3], "nolinks" in sys.argv))
