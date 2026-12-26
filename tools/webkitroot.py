#!/usr/bin/env python3
"""Поставить браузер WebKit для ЫвакОС: корень Debian с WPE WebKit, видео и шрифтами.

Делает всё сразу:
  1. собирает корень Debian (tools/debroot.py) и сборочный корень с заголовками;
  2. собирает ywpe (окно браузера), yvaksink (звук GStreamer в микшер ЫвакОС) и yplay
     (видео любых форматов через FFmpeg);
  3. раскладывает корень в папку назначения так, как его читает слой Linux ЫвакОС
     (символьные ссылки - файлами "!<symlink>цель", см. tools/lxroot.py).

Куда класть: на раздел данных ЫвакОС (тот, что виден как /home) в папку linux/debian,
или на флешку в папку deb. ЫвакОС находит корень сам, Ындекс тогда открывает WebKit.

    python3 tools/webkitroot.py /run/media/$USER/Данные/linux/debian
    python3 tools/webkitroot.py --work ~/.cache/yvakos-lx /run/media/$USER/ФЛЕШКА/deb

Нужно около 3 ГБ в рабочей папке и около 1 ГБ на разделе назначения. Скачанные пакеты
остаются в рабочей папке, повторный запуск их не качает.
"""
import argparse
import os
import shutil
import subprocess
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
REPO = os.path.dirname(HERE)
MAGIC = b"!<symlink>"
ML = "usr/lib/x86_64-linux-gnu"

RUNTIME = ["cog", "libwpewebkit-2.0-1", "libwpebackend-fdo-1.0-1", "libgles2", "ca-certificates",
           "gstreamer1.0-plugins-base", "gstreamer1.0-plugins-good", "gstreamer1.0-plugins-bad",
           "gstreamer1.0-libav", "fonts-wqy-microhei"]
# Консоль для Терминала Linux и Claude Code: оболочка, утилиты, git, описания терминалов.
CONSOLE = ["bash", "coreutils", "git", "ncurses-base", "ncurses-bin", "findutils", "grep", "sed",
           "diffutils", "patch", "less", "tar", "gzip", "xz-utils", "bzip2", "unzip", "curl",
           "openssh-client", "python3", "vim-tiny", "nano", "file", "make", "ripgrep"]
DEVEL = ["libwpewebkit-2.0-dev", "libwpebackend-fdo-1.0-dev", "libwpe-1.0-dev",
         "libgstreamer1.0-dev", "libgstreamer-plugins-base1.0-dev",
         # yplay: видео любых форматов через FFmpeg, который и так едет с gstreamer1.0-libav
         "libavcodec-dev", "libavformat-dev", "libswscale-dev", "libswresample-dev"]
# Модули GStreamer, нужные WebKit для видео и звука. Остальные удаляем: при первом
# запуске GStreamer загружает каждый модуль, чтобы составить реестр, а их в пакетах
# сотни (ALSA, JACK, PipeWire, камеры) - долго и тесно в памяти процесса страницы.
GST_KEEP = {
    "coreelements", "typefindfunctions", "app", "playback", "autodetect", "pbtypes",
    "audioconvert", "audioresample", "audiorate", "volume", "audiofx", "interleave", "audiomixer", "level",
    "videoconvertscale", "videorate", "videofilter", "deinterlace",
    "isomp4", "matroska", "ogg", "id3demux", "icydemux", "apetag", "wavparse", "subparse", "rawparse",
    "audioparsers", "videoparsersbad", "codectimestamper",
    "libav", "vpx", "aom", "opus", "opusparse", "vorbis", "theora", "flac", "mpg123",
    "gio", "yvaksink",
}
# Символы, которых не бывает в именах на FAT и exFAT.
BAD_CHARS = set('<>:"|?*\\')


def run(cmd):
    print("  $ " + " ".join(cmd), flush=True)
    subprocess.run(cmd, check=True)


def debroot(work, out, packages, suite):
    if os.path.isdir(out) and os.path.exists(os.path.join(out, ".готово")):
        print("уже есть: " + out)
        return
    if os.path.isdir(out):
        shutil.rmtree(out)
    run([sys.executable, os.path.join(HERE, "debroot.py"), "--suite", suite,
         "--cache", os.path.join(work, "deb"), "--out", out] + packages)
    open(os.path.join(out, ".готово"), "w").close()


def build_programs(sysroot, root):
    env = dict(os.environ, SYSROOT=sysroot)
    ywpe = os.path.join(root, "usr/bin/ywpe")
    sink = os.path.join(root, ML, "gstreamer-1.0/libgstyvaksink.so")
    os.makedirs(os.path.dirname(sink), exist_ok=True)
    subprocess.run(["sh", os.path.join(REPO, "linux/ywpe/build.sh"), ywpe], check=True, env=env)
    subprocess.run(["sh", os.path.join(REPO, "linux/yvaksink/build.sh"), sink], check=True, env=env)
    subprocess.run(["sh", os.path.join(REPO, "linux/yplay/build.sh"), os.path.join(root, "usr/bin/yplay")],
                   check=True, env=env)


def tidy(root):
    # Сюда ЫвакОС подключает домашнюю папку и папку открытого файла.
    os.makedirs(os.path.join(root, "media"), exist_ok=True)
    # Пустой resolv.conf (бывает от песочниц) перекрыл бы тот, что ЫвакОС подставляет сам.
    for name in ("etc/resolv.conf", ".готово"):
        path = os.path.join(root, name)
        if os.path.lexists(path):
            os.remove(path)
    gst = os.path.join(root, ML, "gstreamer-1.0")
    if os.path.isdir(gst):
        for name in os.listdir(gst):
            if name.startswith("libgst") and name.endswith(".so") and name[6:-3] not in GST_KEEP:
                os.remove(os.path.join(gst, name))
    os.makedirs(os.path.join(root, "root"), exist_ok=True)
    os.makedirs(os.path.join(root, "tmp"), exist_ok=True)
    build_mime(root)


def build_mime(root):
    # Пакет кладёт только исходник базы типов, а саму базу собирает скрипт установки, который
    # debroot не запускает. Без базы WebKit показывал .html с диска текстом, а стили и
    # скрипты из соседних папок не распознавал.
    mime = os.path.join(root, "usr/share/mime")
    if not os.path.isdir(os.path.join(mime, "packages")):
        return
    tool = shutil.which("update-mime-database")
    if not tool:
        print("ВНИМАНИЕ: нет update-mime-database (пакет shared-mime-info), база типов не собрана")
        return
    run([tool, "-n", mime])


def place(src, dest):
    """Скопировать дерево src в dest в формате ЫвакОС. Возвращает счётчики."""
    counts = {"files": 0, "links": 0, "dirs": 0, "skipped": 0}
    skipped = []
    for top, dirs, files in os.walk(src):
        rel = os.path.relpath(top, src)
        out_dir = dest if rel == "." else os.path.join(dest, rel)
        os.makedirs(out_dir, exist_ok=True)
        counts["dirs"] += 1
        for name in list(dirs) + files:
            full = os.path.join(top, name)
            if BAD_CHARS & set(name):
                skipped.append(os.path.relpath(full, src))
                counts["skipped"] += 1
                if name in dirs:
                    dirs.remove(name)
                continue
            out = os.path.join(out_dir, name)
            if os.path.islink(full):
                if name in dirs:
                    dirs.remove(name)       # ссылку на папку не обходим
                with open(out, "wb") as f:
                    f.write(MAGIC + os.readlink(full).encode())
                counts["links"] += 1
            elif name in files and os.path.isfile(full):
                shutil.copyfile(full, out)
                counts["files"] += 1
    if skipped:
        print("пропущено (имя не годится для FAT/exFAT): " + ", ".join(skipped[:8]) +
              (" ..." if len(skipped) > 8 else ""))
    return counts


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("dest", help="папка назначения, например <раздел данных>/linux/debian")
    ap.add_argument("--work", default=os.path.expanduser("~/.cache/yvakos-lx"),
                    help="рабочая папка: пакеты, корни, сборка (по умолчанию ~/.cache/yvakos-lx)")
    ap.add_argument("--suite", default="trixie")
    a = ap.parse_args()

    if shutil.which("gcc") is None:
        print("нужен gcc")
        return 1
    dest = os.path.abspath(a.dest)
    if os.path.isdir(dest) and os.listdir(dest):
        print("папка назначения не пуста: " + dest + " (удалите её или выберите другую)")
        return 1
    os.makedirs(a.work, exist_ok=True)
    root = os.path.join(a.work, "webkit-root")
    sysroot = os.path.join(a.work, "webkit-sysroot")

    print("1/4 корень Debian с WebKit, GStreamer и шрифтами", flush=True)
    debroot(a.work, root, RUNTIME + CONSOLE, a.suite)
    print("2/4 сборочный корень (заголовки)", flush=True)
    debroot(a.work, sysroot, DEVEL, a.suite)
    print("3/4 ywpe, yvaksink и yplay", flush=True)
    build_programs(sysroot, root)
    tidy(root)
    print("4/4 копирую в " + dest, flush=True)
    c = place(root, dest)
    print("готово: папок %(dirs)d, файлов %(files)d, ссылок %(links)d, пропущено %(skipped)d" % c)
    print("В ЫвакОС: Ындекс откроет WebKit, если корень лежит в /home/linux/debian или "
          "/media/<диск>/linux/debian (или задайте путь настройкой linux.root).")
    return 0


if __name__ == "__main__":
    sys.exit(main())
