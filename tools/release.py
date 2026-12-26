#!/usr/bin/env python3
"""Образы ЫвакОС для скачивания: флешка (.img.xz), диск машины и live-CD (.iso).

    python3 tools/release.py                 # лёгкий образ, ISO и контрольные суммы
    python3 tools/release.py --full ROOT     # и полный: корень Linux (WebKit, yplay) внутри

Лёгкий образ - система и пустой раздел данных. Если `make usb` нашёл корень Linux
(PACKROOT), он уже лежит сжатым на разделе EFI (linux/root.ylx): браузер WebKit и видео
через FFmpeg есть и в лёгком образе. Полный - то же, плюс корень Debian из
tools/webkitroot.py папкой в linux/debian на разделе данных (X11-программы и правки
корня без пересборки). В ISO корня пока нет.

Образ пишется на флешку целиком (Rufus, balenaEtcher, dd), Rufus и Etcher понимают .xz
сами. Для виртуальной машины тот же .img подключается как диск (VirtualBox: VBoxManage
convertfromraw, QEMU - как есть). Раздел данных в образе фиксированного размера; на
флешке побольше tools/flash_write.py из Linux сделает его во всю флешку.

Нужны: собранный build/yvakos-usb.img и build/yvakos.iso (make usb iso), sgdisk,
mkfs.exfat, limine, xz, udisksctl (раздел данных монтируется без sudo).
"""
import argparse
import hashlib
import os
import shutil
import subprocess
import sys
import time

HERE = os.path.dirname(os.path.abspath(__file__))
REPO = os.path.dirname(HERE)
BUILD = os.path.join(REPO, "build")
MIB = 1024 * 1024
SECTOR = 512
DATA_NAME = "Данные"          # как у tools/flash_write.py
DATA_LABEL = "YVAKDATA"
LIGHT_DATA_MIB = 2048
FULL_DATA_MIB = 5120          # корень около 0,9 ГБ, остальное - место под файлы; влезает на 8 ГБ


def say(msg):
    print(msg, flush=True)


def run(cmd, **kw):
    return subprocess.run(cmd, check=True, **kw)


def version():
    for line in open(os.path.join(REPO, "kernel/src/version.hpp"), encoding="utf-8"):
        if line.startswith("#define YVAK_VERSION "):
            return line.split('"')[1]
    return "dev"


def udisks(*args):
    r = run(["udisksctl", *args, "--no-user-interaction"], capture_output=True, text=True)
    return r.stdout.strip()


def copy_root(src, dst):
    """Корень уже разложен для ЫвакОС (ссылки - файлами "!<symlink>"), копируем как есть."""
    for dirpath, dirs, files in os.walk(src):
        rel = os.path.relpath(dirpath, src)
        out = os.path.join(dst, rel) if rel != "." else dst
        os.makedirs(out, exist_ok=True)
        for f in files:
            shutil.copyfile(os.path.join(dirpath, f), os.path.join(out, f))


def make_data(path, mib, root):
    """Раздел данных exFAT в отдельном файле; с корнем Linux, если он дан."""
    with open(path, "wb") as f:
        f.truncate(mib * MIB)
    run(["mkfs.exfat", "-L", DATA_LABEL, path], stdout=subprocess.DEVNULL)
    if not root:
        return
    loop = udisks("loop-setup", "-f", path).split()[-1].rstrip(".")
    try:
        mnt = udisks("mount", "-b", loop).split(" at ")[-1].rstrip(".")
        try:
            say("  корень Linux -> " + mnt + "/linux/debian")
            copy_root(root, os.path.join(mnt, "linux", "debian"))
            os.makedirs(os.path.join(mnt, "linux", "debian", "media"), exist_ok=True)
        finally:
            run(["sync"])
            udisks("unmount", "-b", loop)
    finally:
        udisks("loop-delete", "-b", loop)


def make_image(out, data_mib, root):
    """Системный образ make usb плюс раздел 3 (данные) в конце, загрузка BIOS заново."""
    base = os.path.join(BUILD, "yvakos-usb.img")
    sys_bytes = os.path.getsize(base)
    total = sys_bytes + data_mib * MIB + MIB       # мегабайт на запасную GPT в конце
    say("образ " + os.path.basename(out) + ": " + str(total // MIB) + " МБ")
    shutil.copyfile(base, out)
    with open(out, "r+b") as f:
        f.truncate(total)
    run(["sgdisk", "-e", out], stdout=subprocess.DEVNULL)
    run(["sgdisk", "-n", "3:0:+%dM" % data_mib, "-t", "3:0700", "-c", "3:" + DATA_NAME, out], stdout=subprocess.DEVNULL)
    info = run(["sgdisk", "-i", "3", out], capture_output=True, text=True).stdout
    first = int(next(l for l in info.splitlines() if l.startswith("First sector")).split()[2])
    data = out + ".data"
    try:
        make_data(data, data_mib, root)
        with open(data, "rb") as src, open(out, "r+b") as dst:
            dst.seek(first * SECTOR)
            shutil.copyfileobj(src, dst, 16 * MIB)
    finally:
        if os.path.exists(data):
            os.unlink(data)
    # sgdisk переписал защитный MBR: загрузочный код Limine ставим ещё раз.
    run(["limine", "bios-install", out], stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)


def compress(path):
    say("  xz " + os.path.basename(path))
    run(["xz", "-T0", "-6", "-f", path])
    return path + ".xz"


def sha256(path):
    h = hashlib.sha256()
    with open(path, "rb") as f:
        for chunk in iter(lambda: f.read(4 * MIB), b""):
            h.update(chunk)
    return h.hexdigest()


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--full", metavar="ROOT", help="корень Linux (папка из tools/webkitroot.py) для полного образа")
    ap.add_argument("--out", default=os.path.join(REPO, "release"))
    ap.add_argument("--no-xz", action="store_true", help="не сжимать (для проверки в QEMU)")
    a = ap.parse_args()

    for need in ("yvakos-usb.img", "yvakos.iso"):
        if not os.path.exists(os.path.join(BUILD, need)):
            say("нет build/" + need + ": сначала make usb iso")
            return 1
    for tool in ("sgdisk", "mkfs.exfat", "limine", "xz", "udisksctl"):
        if not shutil.which(tool):
            say("нужен " + tool)
            return 1
    if a.full and not os.path.exists(os.path.join(a.full, "usr/bin/ywpe")):
        say("в " + a.full + " нет usr/bin/ywpe: это не корень из tools/webkitroot.py")
        return 1

    v = version()
    os.makedirs(a.out, exist_ok=True)
    t0 = time.time()
    made = []
    light = os.path.join(a.out, "yvakos-%s.img" % v)
    make_image(light, LIGHT_DATA_MIB, None)
    made.append(light if a.no_xz else compress(light))
    if a.full:
        full = os.path.join(a.out, "yvakos-%s-linux.img" % v)
        make_image(full, FULL_DATA_MIB, a.full)
        made.append(full if a.no_xz else compress(full))
    iso = os.path.join(a.out, "yvakos-%s.iso" % v)
    shutil.copyfile(os.path.join(BUILD, "yvakos.iso"), iso)
    made.append(iso)

    with open(os.path.join(a.out, "SHA256SUMS"), "w") as f:
        for p in made:
            f.write("%s  %s\n" % (sha256(p), os.path.basename(p)))
    for p in made:
        say("  %-32s %6d МБ" % (os.path.basename(p), os.path.getsize(p) // MIB))
    say("готово за %d с, суммы в %s" % (time.time() - t0, os.path.join(a.out, "SHA256SUMS")))
    return 0


if __name__ == "__main__":
    sys.exit(main())
