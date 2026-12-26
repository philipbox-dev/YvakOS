#!/usr/bin/env python3
"""Распаковать корень Linux (tar, tar.gz, tar.xz) в папку для ЫвакОС.

На FAT и exFAT символьных ссылок нет. Слой Linux в ЫвакОС понимает ссылки в виде
маленького файла "!<symlink>цель" (как Cygwin), поэтому ссылки из архива пишем так.
Жёсткие ссылки превращаются в копии, устройства и прочие особые файлы пропускаются.

    python3 tools/lxroot.py alpine-minirootfs.tar.gz /run/media/.../Данные/alpine
Потом в терминале ЫвакОС:  linux -r /media/Данные/alpine sh
"""
import os
import sys
import tarfile

MAGIC = b"!<symlink>"


def safe_path(dest, name):
    full = os.path.normpath(os.path.join(dest, name.lstrip("/")))
    if not full.startswith(os.path.normpath(dest) + os.sep) and full != os.path.normpath(dest):
        raise ValueError("путь за пределами папки: " + name)
    return full


def main():
    if len(sys.argv) != 3:
        print(__doc__)
        return 2
    src, dest = sys.argv[1], sys.argv[2]
    os.makedirs(dest, exist_ok=True)
    counts = {"files": 0, "dirs": 0, "links": 0, "skipped": 0}
    with tarfile.open(src) as tar:
        members = tar.getmembers()
        for m in members:
            path = safe_path(dest, m.name)
            if m.isdir():
                os.makedirs(path, exist_ok=True)
                counts["dirs"] += 1
            elif m.issym():
                os.makedirs(os.path.dirname(path), exist_ok=True)
                with open(path, "wb") as f:
                    f.write(MAGIC + m.linkname.encode())
                counts["links"] += 1
            elif m.isfile() or m.islnk():
                os.makedirs(os.path.dirname(path), exist_ok=True)
                data = tar.extractfile(m if m.isfile() else tar.getmember(m.linkname))
                with open(path, "wb") as f:
                    f.write(data.read())
                counts["files"] += 1
            else:
                counts["skipped"] += 1
    print("папок %(dirs)d, файлов %(files)d, ссылок %(links)d, пропущено %(skipped)d" % counts)
    return 0


if __name__ == "__main__":
    sys.exit(main())
