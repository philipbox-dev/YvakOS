#!/usr/bin/env python3
"""Программы X11 для ЫвакОС: Терраграф и Resona Studio с раздела данных.

Программы живут не в системе, а в домашней папке на разделе данных, как обычные
приложения ЫвакОС: ~/Приложения/Имя.yapp с app.ini, где ключ linux= называет программу.
ЫвакОС запускает её в общем корне Debian (linux/debian на том же разделе) через yx11:
свой Xvfb, картинка в окно ЫвакОС, звук через модуль ALSA "yvak". Папка приложения
видна программе как /app, домашняя папка человека - как /media/home.

Шаги (можно по одному):
  root    - доставить в корень X11, GTK, WebKitGTK; собрать yx11 и модуль ALSA;
  build   - собрать программы в сборочном корне Debian (bwrap, без root);
  tools   - ffmpeg и rubberband со своими библиотеками внутрь Resona (bin/, lib/);
  install - разложить на раздел данных: корень обновляется (только новое и изменённое),
            программы - в <раздел>/<папка человека>/Приложения.

    python3 tools/x11apps.py root build tools
    python3 tools/x11apps.py install --data /run/media/$USER/YVAKDATA --home Philipbox

Нужны bwrap, gcc и cargo на этой машине; исходники берутся из ~/Code/apps/terragraph и
~/Code/apps/pydaw (другие папки: TERRAGRAPH_DIR, PYDAW_DIR).
--lite кладёт Resona без Library и Projects (9 ГБ): для проверки слоя на стенде.
"""
import argparse
import os
import shutil
import subprocess
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import webkitroot  # noqa: E402  (place, tidy, MAGIC)

HERE = os.path.dirname(os.path.abspath(__file__))
REPO = os.path.dirname(HERE)
ML = "usr/lib/x86_64-linux-gnu"
HOME = os.path.expanduser("~")
# JUCE в 34 потока съедает 16 ГБ (каждый cc1plus ~0.5 ГБ): по умолчанию 4, больше - BUILD_JOBS
JOBS = int(os.environ.get("BUILD_JOBS", min(4, os.cpu_count() or 4)))
PYDAW = os.environ.get("PYDAW_DIR", os.path.join(HOME, "Code/apps/pydaw"))
TERRA = os.environ.get("TERRAGRAPH_DIR", os.path.join(HOME, "Code/apps/terragraph"))

RUNTIME = ["xvfb", "xkb-data", "x11-xkb-utils", "libxtst6", "libxdamage1", "libwebkit2gtk-4.1-0",
           "libgtk-3-0t64", "libxdo3", "librsvg2-common", "adwaita-icon-theme", "libasound2t64",
           "dash", "libc-bin", "fonts-noto-color-emoji", "zenity", "debianutils"]   # sh: Xvfb зовёт xkbcomp через оболочку; libc-bin - локаль C.UTF-8
BUILD = ["gcc", "g++", "make", "cmake", "ninja-build", "pkg-config", "libc6-dev", "binutils", "file",
         "bash", "dash", "coreutils", "sed", "grep", "findutils", "diffutils", "tar", "gzip", "xz-utils",
         "libasound2-dev", "libjack-jackd2-dev", "libx11-dev", "libxext-dev", "libxinerama-dev", "libxrandr-dev",
         "libxcursor-dev", "libxcomposite-dev", "libfreetype-dev", "libfontconfig-dev", "libgl-dev",
         "mesa-common-dev", "libcurl4-openssl-dev", "libwebkit2gtk-4.1-dev", "libgtk-3-dev", "libsoup-3.0-dev",
         "libxdo-dev", "libssl-dev", "librsvg2-dev", "libxtst-dev", "libxdamage-dev", "libxfixes-dev",
         "libavformat-dev", "libavcodec-dev", "libswresample-dev", "libavutil-dev"]   # FFmpeg внутри Resona

ASOUND = """# ЫвакОС: звук ALSA - в микшер системы, запись - с микрофона (модуль linux/yvakalsa).
pcm.!default {
    type yvak
    hint { show on description "ЫвакОС" }
}
pcm.yvak { type yvak }
ctl.!default { type hw card 0 }
"""

# Инструменты, которые Resona носит с собой (ищет рядом с программой, см. toolBinary):
# ffmpeg - импорт и экспорт MP3, M4A, Opus, ALAC; rubberband - растяжение и высота.
RESONA_TOOLS = ["ffmpeg", "rubberband"]
RESONA_TOOL_PACKAGES = ["ffmpeg", "rubberband-cli"]


class App:
    def __init__(self, folder, name, icon, run, files):
        self.folder, self.name, self.icon, self.run, self.files = folder, name, icon, run, files


def apps(lite=False):
    resona, terra = PYDAW, TERRA
    res_files = [(os.path.join(resona, "app/build-yvak/PyDAWStudio_artefacts/Release/Resona Studio"), "bin/Resona Studio"),
                 (os.path.join(resona, "app/resources/icon-256.png"), "resources/icon-256.png")]
    if not lite:
        res_files += [(os.path.join(resona, "Library"), "Library"), (os.path.join(resona, "Projects"), "Projects")]
    res_files += [(os.path.join(HOME, ".cache/yvakos-lx/resona-tools/bin"), "bin"),
                  (os.path.join(HOME, ".cache/yvakos-lx/resona-tools/lib"), "lib")]
    return [
        App("Терраграф.yapp", "Терраграф", "app-brush", "/app/terragraph",
            [(os.path.join(terra, "target-yvak/release/terragraph"), "terragraph")]),
        App("Resona Studio.yapp", "Resona Studio", "app-audias", "/app/bin/Resona Studio", res_files),
    ]


def run(cmd, **kw):
    print("  $ " + " ".join(cmd), flush=True)
    subprocess.run(cmd, check=True, **kw)


def debroot(work, out, packages):
    run([sys.executable, os.path.join(HERE, "debroot.py"), "--suite", "trixie",
         "--cache", os.path.join(work, "deb"), "--out", out] + packages)


def bwrap(root, cmd, binds=()):
    """Команда внутри корня Debian: тот же пользователь, своя / из папки root."""
    args = ["bwrap", "--bind", root, "/", "--dev", "/dev", "--proc", "/proc", "--tmpfs", "/tmp",
            "--ro-bind", "/etc/resolv.conf", "/etc/resolv.conf", "--setenv", "HOME", "/root", "--setenv", "LANG", "C.UTF-8"]
    for src, dst, rw in binds:
        args += ["--bind" if rw else "--ro-bind", src, dst]
    run(args + cmd)


def step_root(work):
    root = os.path.join(work, "webkit-root")
    build = os.path.join(work, "apps-build")
    if not os.path.isdir(root):
        print("сначала корень WebKit: python3 tools/webkitroot.py ...")
        sys.exit(1)
    debroot(work, root, RUNTIME)
    if not os.path.isdir(build):
        debroot(work, build, BUILD)
    for name, target in (("sh", "dash"), ("cc", "gcc"), ("c++", "g++")):
        link = os.path.join(build, "usr/bin", name)
        if not os.path.lexists(link):
            os.symlink(target, link)
    # Ссылки, которые обычно ставит update-alternatives: sh (Xvfb зовёт xkbcomp через
    # оболочку) и which (по нему JUCE ищет zenity для обычных диалогов файлов).
    for name, target in (("sh", "dash"), ("which", "which.debianutils")):
        link = os.path.join(root, "usr/bin", name)
        if not os.path.lexists(link):
            os.symlink(target, link)
    os.makedirs(os.path.join(root, "var/lib/xkb"), exist_ok=True)    # сюда Xvfb пишет собранную раскладку
    env = dict(os.environ, SYSROOT=build)
    subprocess.run(["sh", os.path.join(REPO, "linux/yx11/build.sh"), os.path.join(root, "usr/bin/yx11")], check=True, env=env)
    alsa = os.path.join(root, ML, "alsa-lib")
    os.makedirs(alsa, exist_ok=True)
    subprocess.run(["sh", os.path.join(REPO, "linux/yvakalsa/build.sh"), os.path.join(alsa, "libasound_module_pcm_yvak.so")],
                   check=True, env=env)
    with open(os.path.join(root, "etc/asound.conf"), "w") as f:
        f.write(ASOUND)
    # Закладка в окне выбора файлов GTK: домашняя папка ЫвакОС.
    gtk = os.path.join(root, "root/.config/gtk-3.0")
    os.makedirs(gtk, exist_ok=True)
    with open(os.path.join(gtk, "bookmarks"), "w") as f:
        f.write("file:///media/home Домашняя папка ЫвакОС\n")
    # Тема курсоров по умолчанию (обычно её выбирает update-alternatives): с ней у
    # курсоров программ есть имена, по ним yx11 узнаёт форму указателя.
    with open(os.path.join(root, "usr/share/icons/default/index.theme"), "w") as f:
        f.write("[Icon Theme]\nName=Default\nInherits=Adwaita\n")
    # Кэш загрузчиков картинок gdk-pixbuf: обычно его пишет скрипт пакета.
    query = "/" + ML + "/gdk-pixbuf-2.0/gdk-pixbuf-query-loaders"
    if os.path.exists(root + query):
        bwrap(root, [query, "--update-cache"])
    webkitroot.tidy(root)


def needed(path):
    """Имена библиотек из DT_NEEDED файла ELF."""
    out = subprocess.run(["readelf", "-d", path], capture_output=True, text=True).stdout
    return [line.split("[", 1)[1].split("]", 1)[0] for line in out.splitlines() if "(NEEDED)" in line]


def find_lib(root, name):
    for d in (ML, "usr/lib", "lib/x86_64-linux-gnu"):
        p = os.path.join(root, d, name)
        if os.path.exists(p):
            return p
    for top, _dirs, files in os.walk(os.path.join(root, ML)):
        if name in files:
            return os.path.join(top, name)
    return None


def step_tools(work):
    """ffmpeg и rubberband внутрь Resona: bin/ и lib/ с тем, чего нет в общем корне.
    У программ RPATH $ORIGIN/../lib, поэтому свои библиотеки берутся из папки приложения."""
    src = os.path.join(work, "ffmpeg-root")
    common = os.path.join(work, "webkit-root")
    out = os.path.join(work, "resona-tools")
    debroot(work, src, RESONA_TOOL_PACKAGES)
    if os.path.isdir(out):
        shutil.rmtree(out)
    os.makedirs(os.path.join(out, "bin"))
    os.makedirs(os.path.join(out, "lib"))
    todo, seen = [], set()
    for tool in RESONA_TOOLS:
        dst = os.path.join(out, "bin", tool)
        shutil.copyfile(os.path.join(src, "usr/bin", tool), dst)
        os.chmod(dst, 0o755)
        run(["patchelf", "--force-rpath", "--set-rpath", "$ORIGIN/../lib", dst])
        todo += needed(dst)
    while todo:
        name = todo.pop()
        if name in seen:
            continue
        seen.add(name)
        if find_lib(common, name):
            continue                                   # уже есть в общем корне
        path = find_lib(src, name)
        if not path:
            print("  нет библиотеки " + name)
            continue
        shutil.copyfile(os.path.realpath(path), os.path.join(out, "lib", name))
        todo += needed(path)
    print("  своих библиотек: %d" % len(os.listdir(os.path.join(out, "lib"))))


def step_build(work):
    build = os.path.join(work, "apps-build")
    toolchain = os.path.join(HOME, ".rustup/toolchains/stable-x86_64-unknown-linux-gnu")
    path = "/root/.rustup/toolchains/stable-x86_64-unknown-linux-gnu/bin:/usr/bin:/bin"
    binds = [(PYDAW, "/src/pydaw", True), (TERRA, "/src/terragraph", True),
             (os.path.join(HOME, ".rustup"), "/root/.rustup", False), (os.path.join(HOME, ".cargo"), "/root/.cargo", True)]
    if not os.path.isdir(toolchain):
        print("нужен rustup с stable-x86_64-unknown-linux-gnu")
        sys.exit(1)
    os.makedirs(os.path.join(build, "src"), exist_ok=True)
    env = ["env", "PATH=" + path, "CARGO_HOME=/root/.cargo", "RUSTUP_HOME=/root/.rustup"]
    bwrap(build, env + ["sh", "-c", "cd /src/terragraph && CARGO_TARGET_DIR=/src/terragraph/target-yvak "
                        "cargo build -j %d --release -p terragraph --features tauri/custom-protocol" % JOBS], binds)
    juce = "/src/pydaw/app/build/_deps"
    bwrap(build, env + ["sh", "-c", "cd /src/pydaw/app && cmake -S . -B build-yvak -G Ninja -DCMAKE_BUILD_TYPE=Release "
                        "-DFETCHCONTENT_FULLY_DISCONNECTED=ON -DFETCHCONTENT_SOURCE_DIR_JUCE=%s/juce-src "
                        "-DFETCHCONTENT_SOURCE_DIR_CLAP=%s/clap-src && ninja -j %d -C build-yvak PyDAWStudio" % (juce, juce, JOBS)], binds)


def copy_tree(src, dest, update):
    """Как webkitroot.place, но с update - только новые и изменённые по размеру файлы."""
    counts = {"files": 0, "links": 0, "same": 0, "skipped": 0}
    for top, dirs, files in os.walk(src):
        rel = os.path.relpath(top, src)
        out_dir = dest if rel == "." else os.path.join(dest, rel)
        os.makedirs(out_dir, exist_ok=True)
        for name in list(dirs) + files:
            full = os.path.join(top, name)
            if webkitroot.BAD_CHARS & set(name):
                counts["skipped"] += 1
                if name in dirs:
                    dirs.remove(name)
                continue
            out = os.path.join(out_dir, name)
            if os.path.islink(full):
                if name in dirs:
                    dirs.remove(name)
                data = webkitroot.MAGIC + os.readlink(full).encode()
                if update and os.path.isfile(out) and os.path.getsize(out) == len(data):
                    counts["same"] += 1
                    continue
                with open(out, "wb") as f:
                    f.write(data)
                counts["links"] += 1
            elif name in files and os.path.isfile(full):
                if update and up_to_date(full, out):
                    counts["same"] += 1
                    continue
                shutil.copyfile(full, out)
                counts["files"] += 1
    return counts


def up_to_date(src: str, out: str) -> bool:
    """Копия уже свежая: тот же размер и не старше источника. Только по размеру нельзя:
    пересобранная программа часто того же размера (FAT хранит время с шагом 2 с)."""
    if not os.path.isfile(out):
        return False
    s, o = os.stat(src), os.stat(out)
    return s.st_size == o.st_size and s.st_mtime <= o.st_mtime + 2


def install_app(app, apps_dir):
    dest = os.path.join(apps_dir, app.folder)
    os.makedirs(dest, exist_ok=True)
    for src, rel in app.files:
        out = os.path.join(dest, rel)
        if os.path.isdir(src):
            c = copy_tree(src, out, True)
            print("  %s: файлов %d, без изменений %d" % (rel, c["files"], c["same"]))
        elif os.path.isfile(src):
            os.makedirs(os.path.dirname(out), exist_ok=True)
            if not up_to_date(src, out):
                shutil.copyfile(src, out)
        else:
            print("  нет " + src + " (сначала шаг build)")
            sys.exit(1)
    with open(os.path.join(dest, "app.ini"), "w") as f:
        f.write("name=%s\nicon=%s\nlinux=%s\nx11=1\n" % (app.name, app.icon, app.run))
    print("  " + dest)


def step_install(work, data, home, root_dir, lite=False):
    root = os.path.join(work, "webkit-root")
    target = os.path.join(data, root_dir)
    print("корень: " + target, flush=True)
    c = copy_tree(root, target, True)
    print("  новых и изменённых файлов %(files)d, ссылок %(links)d, без изменений %(same)d" % c)
    apps_dir = os.path.join(data, home, "Приложения")
    for app in apps(lite):
        print(app.name + ":", flush=True)
        install_app(app, apps_dir)


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("steps", nargs="+", choices=["root", "build", "tools", "install"])
    ap.add_argument("--work", default=os.path.join(HOME, ".cache/yvakos-lx"))
    ap.add_argument("--data", help="раздел данных ЫвакОС (виден в ЫвакОС как /home)")
    ap.add_argument("--home", help="папка человека на разделе данных, например Philipbox")
    ap.add_argument("--root-dir", default="linux/debian", help="где на разделе лежит корень Debian")
    ap.add_argument("--lite", action="store_true", help="Resona без Library и Projects")
    a = ap.parse_args()
    if "install" in a.steps and not (a.data and a.home):
        ap.error("для install нужны --data и --home")
    if "root" in a.steps:
        step_root(a.work)
    if "build" in a.steps:
        step_build(a.work)
    if "tools" in a.steps:
        step_tools(a.work)
    if "install" in a.steps:
        step_install(a.work, a.data, a.home, a.root_dir, a.lite)
    return 0


if __name__ == "__main__":
    sys.exit(main())
