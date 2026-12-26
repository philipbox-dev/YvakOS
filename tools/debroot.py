#!/usr/bin/env python3
"""Собрать корень Debian из пакетов без debootstrap и без прав root.

Берёт индекс Packages.xz выбранного выпуска, разрешает Depends и Pre-Depends (первая
подходящая альтернатива, виртуальные пакеты через Provides), скачивает .deb с зеркала,
проверяет SHA256 из индекса и распаковывает data.tar в папку. Скрипты пакетов не
выполняются. Каталоги /bin, /sbin, /lib, /lib64 делаются ссылками в /usr (usrmerge).

    python3 tools/debroot.py --suite trixie --out build/debroot cog libwpewebkit-2.0-1
Потом для ЫвакОС: tar -C build/debroot -cf root.tar . && python3 tools/lxroot.py root.tar ...
"""
import argparse
import hashlib
import io
import lzma
import os
import sys
import tarfile
import time
import urllib.request

MIRROR = "https://deb.debian.org/debian"
# Не нужны программе в ЫвакОС: установщики, службы, песочницы (WebKit запускаем без них).
SKIP = {"debconf", "perl-base", "dpkg", "init-system-helpers", "adduser", "systemd", "systemd-sysv",
        "dbus", "dbus-bin", "dbus-daemon", "dbus-system-bus-common", "dbus-session-bus-common",
        "bubblewrap", "xdg-dbus-proxy", "sensible-utils", "install-info", "ucf", "libpam-runtime",
        "passwd", "login", "util-linux", "mount", "libc-l10n", "locales"}


def fetch(url, tries=5):
    for attempt in range(tries):
        try:
            with urllib.request.urlopen(url, timeout=120) as r:
                return r.read()
        except OSError as e:
            if attempt == tries - 1:
                raise
            print("повтор:", url.rsplit("/", 1)[-1], e, file=sys.stderr)
            time.sleep(2 + attempt * 3)


def parse_index(text):
    pkgs, provides = {}, {}
    for block in text.split("\n\n"):
        fields, key = {}, None
        for line in block.splitlines():
            if line[:1] in (" ", "\t"):
                if key:
                    fields[key] += "\n" + line
                continue
            key, _, val = line.partition(":")
            fields[key] = val.strip()
        name = fields.get("Package")
        if not name:
            continue
        pkgs[name] = fields
        for p in fields.get("Provides", "").split(","):
            p = p.strip().split(" ")[0]
            if p:
                provides.setdefault(p, []).append(name)
    return pkgs, provides


def deps_of(fields):
    out = []
    for key in ("Pre-Depends", "Depends"):
        for group in fields.get(key, "").split(","):
            alts = [a.strip().split(" ")[0].split(":")[0] for a in group.split("|") if a.strip()]
            if alts:
                out.append(alts)
    return out


def resolve(roots, pkgs, provides):
    chosen, queue = [], list(roots)
    seen = set()
    while queue:
        name = queue.pop(0)
        if name in seen or name in SKIP:
            continue
        real = name if name in pkgs else (provides.get(name) or [None])[0]
        if not real:
            print("нет пакета:", name, file=sys.stderr)
            continue
        seen.add(name)
        if real in seen and real != name:
            continue
        seen.add(real)
        chosen.append(real)
        for alts in deps_of(pkgs[real]):
            if any(a in seen for a in alts):
                continue
            pick = next((a for a in alts if a in pkgs or a in provides), alts[0])
            queue.append(pick)
    return chosen


def ar_members(data):
    if data[:8] != b"!<arch>\n":
        raise ValueError("не .deb")
    pos = 8
    while pos + 60 <= len(data):
        hdr = data[pos:pos + 60]
        name = hdr[:16].decode().strip().rstrip("/")
        size = int(hdr[48:58].decode().strip())
        yield name, data[pos + 60:pos + 60 + size]
        pos += 60 + size + (size & 1)


def unpack_deb(data, out):
    for name, body in ar_members(data):
        if not name.startswith("data.tar"):
            continue
        if name.endswith(".zst"):
            import subprocess
            body = subprocess.run(["zstd", "-dc"], input=body, capture_output=True, check=True).stdout
            mode = "r:"
        else:
            mode = "r:*"
        with tarfile.open(fileobj=io.BytesIO(body), mode=mode) as tar:
            for m in tar.getmembers():
                target = os.path.normpath(os.path.join(out, m.name.lstrip("./").lstrip("/")))
                if not target.startswith(os.path.normpath(out)):
                    continue
                if m.isdev() or m.isfifo():
                    continue
                # usrmerge: /bin и /lib у нас ссылки, пакеты кладут туда же через /usr.
                tar.extract(m, out, set_attrs=True, filter="fully_trusted" if hasattr(tarfile, "data_filter") else None)
        return
    raise ValueError("в .deb нет data.tar")


def postinstall(root):
    """То, что обычно делают скрипты пакетов: схемы GSettings и общий файл сертификатов."""
    import shutil
    import subprocess
    schemas = os.path.join(root, "usr/share/glib-2.0/schemas")
    tool = shutil.which("glib-compile-schemas")
    if os.path.isdir(schemas) and tool:
        subprocess.run([tool, schemas], check=False)
    mozilla = os.path.join(root, "usr/share/ca-certificates/mozilla")
    if os.path.isdir(mozilla):
        os.makedirs(os.path.join(root, "etc/ssl/certs"), exist_ok=True)
        with open(os.path.join(root, "etc/ssl/certs/ca-certificates.crt"), "wb") as out:
            for name in sorted(os.listdir(mozilla)):
                with open(os.path.join(mozilla, name), "rb") as f:
                    out.write(f.read().rstrip(b"\n") + b"\n")
    # update-alternatives: BLAS и LAPACK лежат в своих папках, а ссылку на них в общей
    # папке библиотек делает скрипт пакета (без неё не грузится, например, libav GStreamer).
    libdir = os.path.join(root, "usr/lib/x86_64-linux-gnu")
    for sub in ("blas", "lapack"):
        d = os.path.join(libdir, sub)
        if not os.path.isdir(d):
            continue
        for name in os.listdir(d):
            link = os.path.join(libdir, name)
            if name.endswith(".so.3") and not os.path.lexists(link):
                os.symlink(sub + "/" + name, link)
    for name, text in (("etc/passwd", "root:x:0:0:root:/root:/bin/sh\n"), ("etc/group", "root:x:0:\n"),
                       ("etc/hostname", "yvakos\n")):
        path = os.path.join(root, name)
        if not os.path.exists(path):
            os.makedirs(os.path.dirname(path), exist_ok=True)
            with open(path, "w") as f:
                f.write(text)


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--suite", default="trixie")
    ap.add_argument("--out", required=True)
    ap.add_argument("--cache", default=None, help="папка для скачанных .deb")
    ap.add_argument("--list", action="store_true", help="только показать, что будет поставлено")
    ap.add_argument("packages", nargs="+")
    a = ap.parse_args()
    cache = a.cache or os.path.join(a.out + ".cache")
    os.makedirs(cache, exist_ok=True)
    idx = os.path.join(cache, "Packages-" + a.suite)
    if not os.path.exists(idx):
        raw = fetch(f"{MIRROR}/dists/{a.suite}/main/binary-amd64/Packages.xz")
        with open(idx, "wb") as f:
            f.write(lzma.decompress(raw))
    pkgs, provides = parse_index(open(idx, encoding="utf-8", errors="replace").read())
    chosen = resolve(a.packages, pkgs, provides)
    total = sum(int(pkgs[p].get("Installed-Size", "0")) for p in chosen)
    print(f"пакетов {len(chosen)}, после распаковки около {total // 1024} МБ")
    if a.list:
        print(" ".join(sorted(chosen)))
        return 0
    os.makedirs(os.path.join(a.out, "usr"), exist_ok=True)
    for d in ("bin", "sbin", "lib", "lib64"):
        os.makedirs(os.path.join(a.out, "usr", d), exist_ok=True)
        link = os.path.join(a.out, d)
        if not os.path.lexists(link):
            os.symlink("usr/" + d, link)
    for i, p in enumerate(chosen, 1):
        f = pkgs[p]
        path = os.path.join(cache, os.path.basename(f["Filename"]))
        if not os.path.exists(path):
            data = fetch(f"{MIRROR}/{f['Filename']}")
            if hashlib.sha256(data).hexdigest() != f["SHA256"]:
                raise SystemExit("контрольная сумма не сошлась: " + p)
            with open(path, "wb") as o:
                o.write(data)
        unpack_deb(open(path, "rb").read(), a.out)
        print(f"[{i}/{len(chosen)}] {p}")
    postinstall(a.out)
    return 0


if __name__ == "__main__":
    sys.exit(main())
