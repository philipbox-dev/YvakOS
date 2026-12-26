#!/usr/bin/env python3
# ЫвакОС - сведения о сборке для "О системе": коммит, дата, компилятор и
# цифры проекта (строки кода по языкам и по блокам из names.hpp).
# Файл переписывается, только если что-то поменялось: иначе каждая сборка
# пересобирала бы окно "О системе".
#   genbuildinfo.py <выход.hpp> <строка компилятора>
import os
import re
import subprocess
import sys
import datetime

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))

LANGS = [
    ("C++", (".cpp", ".hpp", ".inc")),
    ("Си", (".c", ".h")),
    ("Ассемблер", (".S", ".asm")),
    ("Python", (".py",)),
    ("Ыскрипт и JS", (".ys", ".js")),
]


def git(*args):
    try:
        return subprocess.check_output(["git", "-C", ROOT, *args], stderr=subprocess.DEVNULL).decode().strip()
    except Exception:
        return ""


def ours(path):
    # Чужой код (third_party) не считаем: цифры про то, что написали сами.
    # Порт MicroPython (port/) написан нами, он только лежит рядом с чужим.
    if "third_party/micropython/port/" in path:
        return True
    return "third_party/" not in path and not path.startswith(("build", "linux/"))


def lines(path):
    try:
        with open(os.path.join(ROOT, path), "rb") as f:
            return f.read().count(b"\n")
    except OSError:
        return 0


def esc(s):
    return s.replace("\\", "\\\\").replace('"', '\\"')


def block_paths():
    # Поле code у блока: "sched, cpu/smp" или "drivers/nvidia*" относительно
    # kernel/src; "userland..." от корня, "third_party/..." от kernel/.
    text = open(os.path.join(ROOT, "kernel/src/names.hpp"), encoding="utf-8").read()
    out = []
    for m in re.finditer(r'\{\s*"(\w+)",\s*"[^"]*",\s*"[^"]*",\s*"[^"]*",\s*"[^"]*",\s*"([^"]*)"\s*\}', text):
        out.append((m.group(1), [p.strip() for p in m.group(2).split(",") if p.strip()]))
    return out


def match(f, p):
    if p == "kernel/src":
        return f.startswith("kernel/")
    base = "" if p.startswith("userland") else "kernel/" if p.startswith("third_party/") else "kernel/src/"
    if not f.startswith(base):
        return False
    rel = f[len(base):]
    if p.endswith("*"):
        return rel.startswith(p[:-1])
    return rel == p or rel.startswith(p + "/") or rel.startswith(p + ".")


def block_lines(files, paths):
    src = tuple(e for _, exts in LANGS for e in exts)
    return sum(lines(f) for f in files if f.endswith(src) and ours(f) and any(match(f, p) for p in paths))


def main():
    out, compiler = sys.argv[1], sys.argv[2] if len(sys.argv) > 2 else ""
    files = [f for f in git("ls-files").splitlines() if f]
    code = [f for f in files if ours(f)]
    langs = []
    for name, exts in LANGS:
        n = sum(lines(f) for f in code if f.endswith(exts))
        langs.append((name, n))
    tests = sum(1 for f in files if re.match(r"tests/test_\w+\.cpp$", f))
    apps = sum(1 for f in files if re.match(r"kernel/src/desk/app_\w+\.cpp$", f))
    userland = sum(1 for f in files if re.match(r"userland/[^/]+/main\.c(pp)?$", f) or re.match(r"userland/\w+\.c$", f))
    commit = git("rev-parse", "--short=7", "HEAD") or "нет"
    dirty = bool(git("status", "--porcelain", "--untracked-files=no"))
    commits = git("rev-list", "--count", "HEAD") or "0"
    date = datetime.date.today().strftime("%d.%m.%Y")
    compiler = compiler.split("\n")[0].strip()

    w = ["// Сгенерировано tools/genbuildinfo.py, руками не править.", "#pragma once", ""]
    w.append(f'#define YB_COMMIT "{commit}{"+" if dirty else ""}"')
    w.append(f'#define YB_DATE "{date}"')
    w.append(f'#define YB_COMPILER "{esc(compiler)}"')
    w.append(f"#define YB_COMMITS {int(commits)}")
    w.append(f"#define YB_TESTS {tests}")
    w.append(f"#define YB_APPS {apps}")
    w.append(f"#define YB_USERLAND {userland}")
    w.append(f"#define YB_FILES {len(code)}")
    w.append("")
    w.append("namespace yvak::buildinfo {")
    w.append("struct Lang { const char* name; unsigned lines; };")
    w.append("inline constexpr Lang LANGS[] = {")
    for name, n in langs:
        w.append(f'    {{ "{name}", {n} }},')
    w.append("};")
    w.append("struct BlockLines { const char* id; unsigned lines; };")
    w.append("inline constexpr BlockLines BLOCK_LINES[] = {")
    for bid, paths in block_paths():
        w.append(f'    {{ "{bid}", {block_lines(files, paths)} }},')
    w.append("};")
    w.append("}")
    text = "\n".join(w) + "\n"
    try:
        if open(out, encoding="utf-8").read() == text:
            return
    except OSError:
        pass
    os.makedirs(os.path.dirname(out), exist_ok=True)
    with open(out, "w", encoding="utf-8") as f:
        f.write(text)


main()
