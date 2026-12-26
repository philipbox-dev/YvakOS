#!/usr/bin/env python3
"""Слой Linux и программы для окна "Программы Linux": всё, что лежит на сайте.

    python3 tools/lxstore.py base            общий корень и архив yvakos-linux.zip
    python3 tools/lxstore.py app doom gimp   программы, каждая отдельным слоем .ylx
    python3 tools/lxstore.py catalog         каталог catalog.txt по готовым слоям

Программа - это слой поверх общего корня: только файлы, которых в корне нет или которые
отличаются. ЫвакОС накладывает его при запуске (kernel/src/lx/path.cpp), распаковывать
ничего не надо. Внутри слоя лежит yvak/app.ini: имя, команда, значок.

Пакеты берутся из Debian (tools/debroot.py), их скрипты не выполняются, нужное из них
делает finish(). Рабочая папка ~/.cache/yvakos-lx, готовое в release/linux.
"""
import gzip
import hashlib
import os
import shutil
import subprocess
import sys
import zipfile

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import debroot  # noqa: E402
import x11apps  # noqa: E402
from lxapps import APPS  # noqa: E402

HERE = os.path.dirname(os.path.abspath(__file__))
REPO = os.path.dirname(HERE)
WORK = os.path.expanduser("~/.cache/yvakos-lx")
OUT = os.path.join(REPO, "release/linux")
BASE = os.path.join(WORK, "store-base")
ML = "usr/lib/x86_64-linux-gnu"
VERSION = 2
KEEP_LOCALES = {"ru", "locale.alias"}
README = """Слой Linux для ЫвакОС 2.0

Как поставить: скопируйте этот архив на флешку или прямо в домашнюю папку ЫвакОС,
откройте там "Программы Linux" и нажмите "Из файла". Распаковывать не нужно.
Ставится один раз, дальше слой включается сам при загрузке.
Если в ЫвакОС есть интернет, архив не нужен: кнопка "Скачать и поставить" сделает всё сама.

Внутри программы из Debian 13. Их лицензии лежат в слое: /usr/share/doc/<пакет>/copyright.
Исходники пакетов: https://snapshot.debian.org
"""


def reflink(src, dst):
    if os.path.isdir(dst):
        shutil.rmtree(dst)
    subprocess.run(["cp", "-a", "--reflink=auto", src, dst], check=True)


def trim(root):
    """Переводы на другие языки, справка и man: в окне они не нужны, лицензии остаются."""
    loc = os.path.join(root, "usr/share/locale")
    if os.path.isdir(loc):
        for name in os.listdir(loc):
            if name not in KEEP_LOCALES:
                p = os.path.join(loc, name)
                shutil.rmtree(p) if os.path.isdir(p) and not os.path.islink(p) else os.remove(p)
    for sub in ("usr/share/man", "usr/share/info", "usr/share/lintian", "usr/share/bug", "usr/share/help"):
        shutil.rmtree(os.path.join(root, sub), ignore_errors=True)
    for top, dirs, files in os.walk(os.path.join(root, "usr/share/doc")):
        for f in files:
            if f != "copyright":
                os.remove(os.path.join(top, f))
        for d in list(dirs):
            p = os.path.join(top, d)
            if d == "examples" and not os.path.islink(p):
                shutil.rmtree(p)
                dirs.remove(d)


def bwrap(root, cmd):
    os.chmod(root + cmd[0], 0o755)      # в корне для exFAT права не хранились
    return subprocess.run(["bwrap", "--bind", root, "/", "--dev", "/dev", "--proc", "/proc", "--tmpfs", "/tmp",
                           "--setenv", "HOME", "/root", "--setenv", "LANG", "C.UTF-8"] + cmd, check=False).returncode


def finish(root):
    """То, что обычно делают скрипты пакетов."""
    debroot.postinstall(root)
    query = "/" + ML + "/gdk-pixbuf-2.0/gdk-pixbuf-query-loaders"
    if os.path.exists(root + query):
        bwrap(root, [query, "--update-cache"])
    mime = os.path.join(root, "usr/share/mime")
    if shutil.which("update-mime-database") and os.path.isdir(os.path.join(mime, "packages")):
        subprocess.run(["update-mime-database", "-n", mime], check=False)
    for name in ("etc/resolv.conf", ".готово"):
        p = os.path.join(root, name)
        if os.path.lexists(p):
            os.remove(p)


def real_links(root):
    """Ссылки, записанные файлами "!<symlink>" (для exFAT), снова делаю настоящими."""
    magic = b"!<symlink>"
    for top, _, files in os.walk(root):
        for name in files:
            p = os.path.join(top, name)
            if os.path.islink(p) or os.path.getsize(p) > 4096:
                continue
            with open(p, "rb") as f:
                data = f.read()
            if data.startswith(magic):
                os.remove(p)
                os.symlink(data[len(magic):].decode(), p)


def add_x11(root):
    """Xvfb, GTK и мост yx11: без них откроются только программы терминала."""
    index = load_index()
    unpack(root, x11apps.RUNTIME, *index)
    for name, target in (("sh", "dash"), ("which", "which.debianutils")):
        link = os.path.join(root, "usr/bin", name)
        if not os.path.lexists(link):
            os.symlink(target, link)
    # Сюда Xvfb пишет собранную раскладку, а корень только для чтения.
    xkb = os.path.join(root, "var/lib/xkb")
    if not os.path.islink(xkb):
        shutil.rmtree(xkb, ignore_errors=True)
        os.makedirs(os.path.dirname(xkb), exist_ok=True)
        os.symlink("/tmp", xkb)
    # /var/tmp у Debian своя папка, в слое она только для чтения: Audacity без неё не работает.
    vartmp = os.path.join(root, "var/tmp")
    if not os.path.islink(vartmp):
        shutil.rmtree(vartmp, ignore_errors=True)
        os.symlink("/tmp", vartmp)
    env = dict(os.environ, SYSROOT=os.path.join(WORK, "apps-build"))
    alsa = os.path.join(root, ML, "alsa-lib")
    os.makedirs(alsa, exist_ok=True)
    for script, out in (("yx11", os.path.join(root, "usr/bin/yx11")),
                        ("yvakalsa", os.path.join(alsa, "libasound_module_pcm_yvak.so"))):
        subprocess.run(["sh", os.path.join(REPO, "linux", script, "build.sh"), out], check=True, env=env)
    with open(os.path.join(root, "etc/asound.conf"), "w") as f:
        f.write(x11apps.ASOUND)
    cursors = os.path.join(root, "usr/share/icons/default")
    os.makedirs(cursors, exist_ok=True)
    with open(os.path.join(cursors, "index.theme"), "w") as f:
        f.write("[Icon Theme]\nInherits=Adwaita\n")


def add_russian(root):
    """Локаль ru_RU.UTF-8: с ней GIMP, LibreOffice и остальные говорят по-русски."""
    out = os.path.join(root, "usr/lib/locale/ru_RU.utf8")
    shutil.rmtree(out, ignore_errors=True)
    os.chmod(os.path.join(root, "usr/bin/localedef"), 0o755)
    # Описания локалей беру с этой машины, собирает localedef из Debian: формат его glibc.
    i18n = os.path.join(root, "tmp/i18n")
    shutil.copytree("/usr/share/i18n/locales", os.path.join(i18n, "locales"), dirs_exist_ok=True)
    os.makedirs(os.path.join(i18n, "charmaps"), exist_ok=True)
    with open(os.path.join(i18n, "charmaps/UTF-8"), "wb") as f:
        f.write(gzip.open("/usr/share/i18n/charmaps/UTF-8.gz").read())
    subprocess.run(["bwrap", "--bind", root, "/", "--dev", "/dev", "--setenv", "I18NPATH", "/tmp/i18n", "/usr/bin/localedef", "--no-archive", "-c", "-i", "ru_RU",
                    "-f", "UTF-8", "/usr/lib/locale/ru_RU.utf8"], check=False)
    shutil.rmtree(i18n)
    if not os.path.exists(os.path.join(out, "LC_CTYPE")):
        raise SystemExit("локаль не собралась")


def unpack(root, names, pkgs, provides, have=None, skip=()):
    cache = os.path.join(WORK, "deb")
    for p in debroot.resolve(names, pkgs, provides):
        # Пакет уже в общем корне.
        if p in skip or have and p not in names and os.path.isdir(os.path.join(have, "usr/share/doc", p)):
            continue
        f = pkgs[p]
        path = os.path.join(cache, os.path.basename(f["Filename"]))
        if not os.path.exists(path):
            data = debroot.fetch(f"{debroot.MIRROR}/{f['Filename']}")
            if hashlib.sha256(data).hexdigest() != f["SHA256"]:
                raise SystemExit("контрольная сумма не сошлась: " + p)
            with open(path, "wb") as o:
                o.write(data)
        with open(path, "rb") as d:
            debroot.unpack_deb(d.read(), root)


def base():
    src = os.path.join(WORK, "full-root")
    reflink(src, BASE)
    # Claude Code ставит себе каждый сам: раздавать его нельзя.
    for rel in ("opt/claude",):
        p = os.path.join(BASE, rel)
        if os.path.lexists(p):
            shutil.rmtree(p) if os.path.isdir(p) and not os.path.islink(p) else os.remove(p)
    real_links(BASE)
    add_x11(BASE)
    add_russian(BASE)
    trim(BASE)
    finish(BASE)
    os.makedirs(OUT, exist_ok=True)
    pack = os.path.join(OUT, "root.ylx")
    subprocess.run([sys.executable, os.path.join(HERE, "packroot.py"), BASE, pack], check=True)
    out = os.path.join(OUT, "yvakos-linux.zip")
    # root.ylx первым и без сжатия: ЫвакОС берёт его прямо из архива, не распаковывая.
    with zipfile.ZipFile(out, "w", zipfile.ZIP_STORED) as z:
        z.write(pack, "root.ylx")
        z.writestr("Как поставить.txt", README)
    print("архив:", os.path.getsize(out) >> 20, "МБ")


def load_index():
    path = os.path.join(WORK, "deb/Packages-trixie")
    return debroot.parse_index(open(path, encoding="utf-8", errors="replace").read())


def same(a, b):
    if os.path.islink(a) or os.path.islink(b):
        return os.path.islink(a) and os.path.islink(b) and os.readlink(a) == os.readlink(b)
    if not os.path.isfile(b) or os.path.getsize(a) != os.path.getsize(b):
        return False
    with open(a, "rb") as x, open(b, "rb") as y:
        return x.read() == y.read()


def difference(root, layer):
    for top, dirs, files in os.walk(root):
        rel = os.path.relpath(top, root)
        for name in files + [d for d in dirs if os.path.islink(os.path.join(top, d))]:
            full = os.path.join(top, name)
            part = os.path.normpath(os.path.join(rel, name))
            if same(full, os.path.join(BASE, part)):
                continue
            dest = os.path.join(layer, part)
            os.makedirs(os.path.dirname(dest), exist_ok=True)
            if os.path.islink(full) or os.path.getsize(full) < 1 << 20:
                shutil.copy2(full, dest, follow_symlinks=False)
            else:
                subprocess.run(["cp", "-a", "--reflink=auto", full, dest], check=True)


def icon(root, layer, app):
    """Самый крупный значок с этим именем; svg рисую сам в 128 точек."""
    from PIL import Image
    name = app.get("icon")
    if not name:
        return
    found = []
    for sub in ("usr/share/icons", "usr/share/pixmaps", "usr/lib/firefox-esr"):
        for top, _, files in os.walk(os.path.join(root, sub)):
            for f in files:
                if os.path.splitext(f)[0] == name and f.endswith((".png", ".svg", ".xpm")) and "symbolic" not in top:
                    found.append(os.path.join(top, f))
    dst = os.path.join(layer, "yvak/icon.png")
    svg = [f for f in found if f.endswith(".svg") and "HighContrast" not in f]
    if svg:
        src = os.path.join(root, os.path.relpath(svg[0], root))
        if not os.path.exists(src):                        # абсолютная ссылка внутри корня
            src = root + os.readlink(src)
        subprocess.run(["rsvg-convert", "-w", "128", "-h", "128", "-o", dst, src], check=True)
        return
    pics = [Image.open(f if os.path.exists(f) else root + os.readlink(f)).convert("RGBA") for f in found if not f.endswith(".svg")]
    if not pics:
        raise SystemExit("нет значка " + name)
    im = max(pics, key=lambda p: p.width)
    if max(im.size) != 128:
        im = im.resize((128, 128), Image.LANCZOS)
    im.save(dst)


def app(key, pkgs, provides):
    a = APPS[key]
    root, layer = os.path.join(WORK, "store-" + key), os.path.join(WORK, "layer-" + key)
    reflink(BASE, root)
    shutil.rmtree(layer, ignore_errors=True)
    os.makedirs(os.path.join(layer, "yvak"))
    unpack(root, a["packages"], pkgs, provides, BASE, a.get("skip", ()))
    for link, target in a.get("links", {}).items():
        p = os.path.join(root, link)
        os.makedirs(os.path.dirname(p), exist_ok=True)
        if os.path.isdir(p) and not os.path.islink(p):
            shutil.rmtree(p)
        elif os.path.lexists(p):
            os.remove(p)
        os.symlink(target, p)
    for rel, text in a.get("files", {}).items():
        p = os.path.join(root, rel)
        os.makedirs(os.path.dirname(p), exist_ok=True)
        with open(p, "w") as f:
            f.write(text)
        os.chmod(p, 0o755)
    trim(root)
    finish(root)
    for rel in a.get("drop", ()):
        p = os.path.join(root, rel)
        shutil.rmtree(p) if os.path.isdir(p) and not os.path.islink(p) else os.path.lexists(p) and os.remove(p)
    difference(root, layer)
    icon(root, layer, a)
    version = pkgs[a["packages"][0]]["Version"].split(":")[-1].split("-")[0].split("+")[0]
    with open(os.path.join(layer, "yvak/app.ini"), "w") as f:
        f.write(f"id = {key}\nname = {a['name']}\nversion = {version}\nkind = {a['kind']}\nrun = {a['run']}\n"
                f"mode = {a.get('mode', 'x11')}\nabout = {a['about']}\n")
        if a.get("env"):
            f.write(f"env = {a['env']}\n")
    out = os.path.join(OUT, "apps", key + ".ylx")
    os.makedirs(os.path.dirname(out), exist_ok=True)
    subprocess.run([sys.executable, os.path.join(HERE, "packroot.py"), "--layer", layer, out], check=True)
    ic = os.path.join(layer, "yvak/icon.png")
    if os.path.exists(ic):
        shutil.copyfile(ic, os.path.join(OUT, "apps", key + ".png"))
    with open(os.path.join(OUT, "apps", key + ".ini"), "w") as f:
        f.write(open(os.path.join(layer, "yvak/app.ini")).read())
    shutil.rmtree(root)
    print(key, "готово:", os.path.getsize(out) >> 20, "МБ")


def digest(path):
    with open(path, "rb") as f:
        return hashlib.file_digest(f, "sha256").hexdigest()


def catalog():
    """Одна строка на программу, поля через табуляцию: ядру так проще всего читать."""
    zip_path = os.path.join(OUT, "yvakos-linux.zip")
    lines = [f"linux\t{VERSION}\t{os.path.getsize(zip_path)}\t{digest(zip_path)}\tyvakos-linux.zip"]
    for key, a in APPS.items():
        p = os.path.join(OUT, "apps", key + ".ylx")
        if not os.path.exists(p) or a.get("hidden"):
            continue
        ini = dict(l.split(" = ", 1) for l in open(p[:-4] + ".ini").read().splitlines())
        lines.append("\t".join(["app", key, a["name"], ini["version"], a["kind"], str(os.path.getsize(p)), digest(p),
                                a["about"]]))
    with open(os.path.join(OUT, "catalog.txt"), "w") as f:
        f.write("\n".join(lines) + "\n")
    print("\n".join(l[:110] for l in lines))


def main():
    if len(sys.argv) < 2 or sys.argv[1] not in ("base", "app", "catalog"):
        print(__doc__)
        return 1
    if sys.argv[1] == "base":
        base()
    elif sys.argv[1] == "catalog":
        catalog()
    else:
        index = load_index()
        for key in sys.argv[2:] or APPS:
            app(key, *index)
    return 0


if __name__ == "__main__":
    sys.exit(main())
