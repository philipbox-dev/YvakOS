#!/usr/bin/env python3
# ЫвакОС - проверка архива из test_zip: zipfile открывает, данные совпадают с эталоном.
import sys, zipfile
p = sys.argv[1]
z = zipfile.ZipFile(p)
assert z.testzip() is None, "битая запись"
assert z.read("Документы/заметка.txt") == open(p + ".txt", "rb").read()
assert z.read("шум.bin") == open(p + ".bin", "rb").read()
assert z.read("пустой.txt") == b"" and z.getinfo("Документы/").is_dir()
assert z.getinfo("Документы/заметка.txt").compress_type == zipfile.ZIP_DEFLATED
print("zip через python zipfile: ok")
