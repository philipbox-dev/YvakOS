#!/usr/bin/env python3
# Запись образа ЫвакОС на флешку. Запускается от root через pkexec из flash.py,
# сам по себе ничего не спрашивает. Прогресс пишет в stdout строками:
#   stage <имя>
#   prog <сделано байт> <всего байт>
#   done
#   error <текст>
# Перед записью ещё раз проверяет цель: не доверяем тому, что прислало окно.
import os
import shutil
import subprocess
import sys
import time
import fcntl

CHUNK = 4 << 20          # кусок записи и чтения
SYNC_EVERY = 32 << 20    # как часто сбрасывать кэш: прогресс честный, а не по кэшу
BLKFLSBUF = 0x1261       # ioctl: выкинуть кэш блочного устройства
BLKRRPART = 0x125F       # ioctl: перечитать таблицу разделов
SECTOR = 512
MIN_DATA = 1 << 30       # меньше гигабайта под данные раздел не делаем
DATA_NAME = "Данные"
BIOS_PART = 4             # раздел BIOS boot в щели перед первым (см. Makefile)
DATA_LABEL = "YVAKDATA"


def say(*parts):
    print(*parts, flush=True)


def fail(msg):
    say("error", msg)
    sys.exit(1)


def sysfs(dev, *path):
    try:
        with open(os.path.join("/sys/class/block", dev, *path)) as f:
            return f.read().strip()
    except OSError:
        return None


def is_removable(name):
    if sysfs(name, "removable") == "1":
        return True
    # USB-накопители часто говорят removable=0, тогда смотрим, висит ли диск на USB
    real = os.path.realpath(os.path.join("/sys/class/block", name))
    return "/usb" in real or name.startswith("mmcblk")


def mounted_parts(name):
    parts = {name} | {p for p in os.listdir(os.path.join("/sys/block", name)) if p.startswith(name)}
    busy = []
    with open("/proc/mounts") as f:
        for line in f:
            src = line.split()[0]
            if src.startswith("/dev/") and os.path.basename(os.path.realpath(src)) in parts:
                busy.append(src)
    return busy


def disk_serial(dev):
    out = subprocess.run(["lsblk", "-dno", "SERIAL", dev], capture_output=True, text=True)
    return out.stdout.strip()


def check_target(dev, serial=None):
    if not dev.startswith("/dev/"):
        fail("это не устройство")
    name = os.path.basename(dev)
    if not os.path.exists(os.path.join("/sys/block", name)):
        fail("нужен весь диск, а не раздел")
    if not is_removable(name) and (not serial or serial != disk_serial(dev)):
        fail("диск не съёмный, на него не пишу")
    busy = mounted_parts(name)
    if busy:
        fail("смонтировано: " + ", ".join(busy))
    size = int(sysfs(name, "size") or 0) * SECTOR
    return name, size


def part_window(name, num):
    """Начало и размер раздела num в байтах."""
    for p in os.listdir(os.path.join("/sys/block", name)):
        if sysfs(name, p, "partition") == str(num):
            return int(sysfs(name, p, "start")) * SECTOR, int(sysfs(name, p, "size")) * SECTOR
    fail(f"на флешке нет раздела {num}")


def drop_cache(fd):
    try:
        fcntl.ioctl(fd, BLKFLSBUF, 0)
    except OSError:
        pass
    os.posix_fadvise(fd, 0, 0, os.POSIX_FADV_DONTNEED)


def write(src, fd, offset, total):
    say("stage write")
    done = 0
    since_sync = 0
    with open(src, "rb") as f:
        os.lseek(fd, offset, os.SEEK_SET)
        while done < total:
            buf = f.read(min(CHUNK, total - done))
            if not buf:
                fail("образ кончился раньше времени")
            view = memoryview(buf)
            while view:
                n = os.write(fd, view)
                view = view[n:]
            done += len(buf)
            since_sync += len(buf)
            if since_sync >= SYNC_EVERY:
                os.fdatasync(fd)
                since_sync = 0
            say("prog", done, total)
    say("stage sync")
    os.fsync(fd)


def verify(src, fd, offset, total):
    say("stage verify")
    drop_cache(fd)
    done = 0
    with open(src, "rb") as f:
        os.lseek(fd, offset, os.SEEK_SET)
        while done < total:
            want = f.read(min(CHUNK, total - done))
            got = os.read(fd, len(want))
            if got != want:
                fail(f"проверка не сошлась на {(offset + done) >> 20} МБ")
            done += len(want)
            say("prog", done, total)


def part_numbers(name):
    return sorted(int(sysfs(name, p, "partition")) for p in os.listdir(os.path.join("/sys/block", name))
                  if sysfs(name, p, "partition"))


def add_data_part(dev, name, disk):
    """Отдаёт весь остаток флешки под домашнюю папку. Разделы 1 и 2 не трогает.

    Образ весит 1200 МБ, поэтому после него на флешке пустота, а запасная GPT лежит
    посреди диска. Снимок в разделе YVAK целиком читается в память, так что растить
    его бессмысленно: система сама уносит /home на третий раздел с FAT или exFAT.
    """
    if [n for n in part_numbers(name) if n != BIOS_PART] != [1, 2]:
        say("stage data")
        say("уже есть раздел данных, не трогаю")
        return
    start, size = part_window(name, 2)
    free = disk - (start + size)
    if free < MIN_DATA:
        say("свободного места мало, раздел данных не нужен")
        return
    tools = [shutil.which(t) for t in ("sgdisk", "mkfs.exfat")]
    if not all(tools):
        fail("для раздела данных нужны sgdisk и mkfs.exfat")
    sgdisk, mkfs = tools
    say("stage data")
    subprocess.run([sgdisk, "-e", dev], check=True, stdout=subprocess.DEVNULL)
    subprocess.run([sgdisk, "-n", "3:0:0", "-t", "3:0700", "-c", "3:" + DATA_NAME, dev],
                   check=True, stdout=subprocess.DEVNULL)
    fd = os.open(dev, os.O_RDONLY)
    try:
        for _ in range(10):
            try:
                fcntl.ioctl(fd, BLKRRPART, 0)
                break
            except OSError:
                time.sleep(0.5)
    finally:
        os.close(fd)
    if 3 not in part_numbers(name):
        fail("система не увидела новый раздел")
    subprocess.run([mkfs, "-L", DATA_LABEL, dev_part(dev, 3)], check=True, stdout=subprocess.DEVNULL)
    subprocess.run(["sync"], check=True)
    say("раздел данных готов")


def bios_boot(dev, name):
    """Загрузчик для старых BIOS и CSM на флешке, записанной до него.

    Раздел BIOS boot ложится в щель между GPT и первым разделом (сектора 34-2047),
    разделы с системой и данными не двигаются. Вторая ступень Limine должна быть той
    же версии, что limine-bios.sys в системном разделе, поэтому ставим каждый раз.
    Неудача не роняет прошивку: через UEFI флешка грузится и без этого.
    """
    tools = [shutil.which(t) for t in ("sgdisk", "limine")]
    if not all(tools):
        say("нет sgdisk или limine, загрузка через BIOS не поставлена")
        return
    sgdisk, limine = tools
    say("stage bios")
    if BIOS_PART not in part_numbers(name):
        r = subprocess.run([sgdisk, "-a", "1", "-n", f"{BIOS_PART}:34:2047", "-t", f"{BIOS_PART}:ef02",
                            "-c", f"{BIOS_PART}:BIOS", dev], stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
        if r.returncode != 0:
            say("перед первым разделом нет места, загрузка через BIOS не поставлена")
            return
    r = subprocess.run([limine, "bios-install", dev], stdout=subprocess.DEVNULL, stderr=subprocess.PIPE, text=True)
    if r.returncode != 0:
        lines = r.stderr.strip().splitlines()
        say("limine bios-install не прошёл" + (": " + lines[-1] if lines else ""))
        return
    say("загрузка через BIOS поставлена")


def make_data_part(dev, name, disk):
    try:
        add_data_part(dev, name, disk)
    except (subprocess.CalledProcessError, OSError) as e:
        fail(f"раздел данных не создался: {e}")


def dev_part(dev, num):
    return f"{dev}p{num}" if dev[-1].isdigit() else f"{dev}{num}"


def main():
    if len(sys.argv) not in (4, 5) or sys.argv[3] not in ("all", "system", "data"):
        fail("вызов: flash_write.py ОБРАЗ /dev/sdX all|system|data [СЕРИЙНИК]")
    src, dev, mode = sys.argv[1:4]
    serial = sys.argv[4] if len(sys.argv) == 5 else None
    # Внутренний диск: только система, и только если назван его серийный номер.
    if serial and mode != "system":
        fail("на внутренний диск пишу только систему")
    if os.geteuid() != 0:
        fail("нужны права root")
    name, disk = check_target(dev, serial)
    if mode == "data":
        make_data_part(dev, name, disk)
        say("done")
        return
    total = os.path.getsize(src)
    offset = 0
    if mode == "system":
        # Только загрузочный раздел: раздел 2 с данными не трогаем.
        offset, room = part_window(name, 1)
        if total > room:
            fail("загрузочный раздел на флешке меньше нового")
    elif total > disk:
        fail("флешка меньше образа")
    say("stage open")
    try:
        fd = os.open(dev, os.O_RDWR | os.O_EXCL)
    except OSError as e:
        fail(f"не открыть {dev}: {e.strerror}")
    try:
        write(src, fd, offset, total)
        verify(src, fd, offset, total)
        if mode == "all":
            try:
                fcntl.ioctl(fd, BLKRRPART, 0)
            except OSError:
                pass
    except OSError as e:
        fail(f"ошибка ввода-вывода: {e.strerror}")
    finally:
        os.close(fd)
    if mode == "system":
        bios_boot(dev, name)
    make_data_part(dev, name, disk)
    say("done")


if __name__ == "__main__":
    main()
