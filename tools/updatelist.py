#!/usr/bin/env python3
"""Список файлов системы для обновления и прошивальщика (формат в docs/obnovleniya.md).

  updatelist.py iso ОБРАЗ.iso КОРЕНЬ --edition full
      дописывает список в хвост готового ISO: сумма, размер и место каждого файла в образе.
  updatelist.py esp ВЫХОД --edition full --conf limine.conf --idx oboi.idx ПУТЬ=ФАЙЛ ...
      список того, что лежит на разделе EFI: по нему система узнаёт, что докачивать.
  updatelist.py show ОБРАЗ.iso

Список в ISO подписывается ключом из YVAK_UPDATE_KEY или ~/.config/yvak/update-key.pem. Без ключа
образ соберётся, но с сайта такое обновление система не поставит, а из файла переспросит.
"""
import argparse
import hashlib
import os
import re
import struct
import subprocess
import sys
import time
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
BLOCK = 2048
MAGIC = b"YVAKUPD1"
# Что из образа чем станет на диске. Остальное из /boot едет как есть.
SPECIAL = {
    "EFI/BOOT/BOOTX64.EFI": ("base", "EFI/BOOT/BOOTX64.EFI"),
    "boot/limine/limine-bios.sys": ("base", "boot/limine/limine-bios.sys"),
    "boot/disk/limine.conf": ("conf", "limine.conf"),
    "boot/disk/oboi.idx": ("idx", "boot/oboi.idx"),
    "boot/disk/head.bin": ("head", "-"),
}
SKIP = {"boot/limine/limine.conf", "boot/limine/limine-bios-cd.bin", "boot/limine/limine-uefi-cd.bin"}


def version():
    text = (ROOT / "kernel/src/version.hpp").read_text(encoding="utf-8")
    return re.search(r'#define YVAK_VERSION "([^"]+)"', text)[1]


def digest(path):
    with open(path, "rb") as f:
        return hashlib.file_digest(f, "sha256").hexdigest()


def head(args):
    return [f"YVAK-UPDATE 1", f"version {version()}", f"build {args.build}", f"edition {args.edition}"]


def line(kind, path, offset, name):
    if " " in name or "\n" in name:
        sys.exit(f"в имени пробел: {name}")
    return f"{kind} {digest(path)} {Path(path).stat().st_size} {offset} {name}"


def extents(iso):
    """Путь внутри ISO -> смещение в байтах. Файлы xorriso кладёт одним куском."""
    out = subprocess.run(["xorriso", "-indev", str(iso), "-find", "/", "-type", "f", "-exec", "report_lba", "--"],
                         capture_output=True, text=True, check=True).stdout
    found = {}
    for m in re.finditer(r"^File data lba:\s*(\d+)\s*,\s*(\d+)\s*,\s*\d+\s*,\s*\d+\s*,\s*'/(.+)'$", out, re.M):
        if m[1] != "0":
            sys.exit(f"файл разбит на куски: {m[3]}")
        found[m[3]] = int(m[2]) * BLOCK
    return found


def signature(body):
    key = Path(os.environ.get("YVAK_UPDATE_KEY") or Path.home() / ".config/yvak/update-key.pem")
    if not key.is_file():
        print("ключа подписи нет, образ останется без неё")
        return b""
    sig = subprocess.run(["openssl", "dgst", "-sha256", "-sign", str(key)], input=body, capture_output=True, check=True).stdout
    return f"sig {sig.hex()}\n".encode()


def make_iso(args):
    iso, root = Path(args.target), Path(args.items[0])
    if read_list(iso):
        sys.exit("список в этом образе уже есть")
    where = extents(iso)
    size = iso.stat().st_size
    lines = head(args) + [f"iso {size}"]
    for path in sorted(p for p in root.rglob("*") if p.is_file()):
        name = path.relative_to(root).as_posix()
        if name in SKIP:
            continue
        kind, dest = SPECIAL.get(name, ("file", name))
        lines.append(line(kind, path, where[name], dest))
    body = ("\n".join(lines) + "\nend\n").encode()
    body += signature(body)
    with iso.open("r+b") as f:
        f.seek(size)
        f.write(bytes(-size % BLOCK))
        at = f.tell()
        f.write(body + bytes(-len(body) % BLOCK))
        f.write((MAGIC + struct.pack("<QQ", at, len(body))).ljust(BLOCK, b"\0"))
    # Список обязан совпасть с тем, что правда лежит в образе.
    with iso.open("rb") as f:
        for row in lines[5:]:
            _, sha, n, off, name = row.split(" ")
            f.seek(int(off))
            if hashlib.sha256(f.read(int(n))).hexdigest() != sha:
                sys.exit(f"в образе не то: {name}")
    print(f"список обновления: файлов {len(lines) - 5}, сборка {args.build}")


def make_esp(args):
    lines = head(args) + ["iso 0", line("conf", args.conf, 0, "limine.conf"), line("idx", args.idx, 0, "boot/oboi.idx")]
    for item in args.items:
        name, path = item.split("=", 1)
        lines.append(line("file", path, 0, name))
    Path(args.target).write_text("\n".join(lines) + "\nend\n", encoding="utf-8")


def read_list(iso):
    with open(iso, "rb") as f:
        f.seek(-BLOCK, 2)
        tail = f.read(BLOCK)
        if tail[:8] != MAGIC:
            return None
        at, n = struct.unpack("<QQ", tail[8:24])
        f.seek(at)
        return f.read(n).decode()


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("mode", choices=("iso", "esp", "show"))
    ap.add_argument("target")
    ap.add_argument("items", nargs="*")
    ap.add_argument("--edition", default="full")
    ap.add_argument("--build", default=time.strftime("%Y%m%d%H%M"))
    ap.add_argument("--conf")
    ap.add_argument("--idx")
    args = ap.parse_args()
    if args.mode == "show":
        print(read_list(args.target) or "списка нет", end="")
    else:
        (make_iso if args.mode == "iso" else make_esp)(args)


if __name__ == "__main__":
    main()
