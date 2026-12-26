#!/usr/bin/env python3
"""Build a public source snapshot, compile it from scratch and stage the downloads."""
from pathlib import Path
import hashlib
import os
import shutil
import subprocess
import tarfile
import tempfile
import zipfile

ROOT = Path(__file__).resolve().parents[1]
OUT = ROOT / 'release/2.0'
PREFIX = 'yvakos-2.0'
# Разум последним: в нём языковая модель, она лежит рядом с репозиторием, а не в нём.
PROFILES = ('full', 'aurora', 'zen', 'legkaya', 'text', 'yvak95', 'mostech', 'kruzhok', 'radio', 'tablo', 'razum')
MODEL = ROOT / 'models/model.ykm'
# Only versioned files and the explicitly named new source paths in this working tree.
EXTRA = ('kernel/src/ui/en.inc', 'kernel/src/ui/locale.hpp', 'kernel/src/ui/locale.cpp',
         'kernel/src/ui/liquid.hpp', 'kernel/third_party/liquid-glass/LICENSE',
         'tests/test_locale.cpp', 'tools/december_release.py', 'tests/test_ydk.cpp',
         'kernel/src/ydk/loader.cpp', 'kernel/src/ydk/loader.hpp', 'kernel/src/ydk/manager.cpp',
         'ydk/README.md', 'ydk/yvcc', 'ydk/examples/hostbridge.c', 'ydk/include/yvak/driver.h',
         'README.en.md', 'docs/2.0.md', 'docs/2.0.en.md', 'docs/wallpapers.md',
         'docs/news.md', 'docs/news.en.md', 'tests/bench_scale.cpp')


def sources():
    files = set(subprocess.check_output(['git', 'ls-files', '-z'], cwd=ROOT).decode().split('\0'))
    files.discard('')
    files.update(EXTRA)
    files.update(str(f.relative_to(ROOT)) for f in ROOT.glob('screenshots/2.0/*.jpg'))
    for name in sorted(files):
        path = ROOT / name
        if name.split('/')[0] in {'.git', 'models', 'build', 'build-lite', 'release'}:
            continue
        if path.is_symlink() or not path.is_file() or path.suffix in {'.key','.pem','.env','.log','.session'}:
            raise ValueError(name)
        yield name


def build():
    OUT.mkdir(exist_ok=True, parents=True)
    with tempfile.TemporaryDirectory(dir=OUT) as tmp:
        stage = Path(tmp)
        tree = stage / PREFIX
        tree.mkdir()
        src = stage / (PREFIX+'-src.tar.xz')
        guide = stage / (PREFIX+'-guide.zip')
        files = list(sources())
        for name in files:
            dest = tree / name
            dest.parent.mkdir(parents=True, exist_ok=True)
            shutil.copyfile(ROOT / name, dest)
            dest.chmod(0o755 if os.access(ROOT / name, os.X_OK) else 0o644)
        with zipfile.ZipFile(guide, 'w', compression=zipfile.ZIP_DEFLATED) as z:
            for name in files:
                if name.startswith(('docs/','screenshots/','examples/','images/','kernel/third_party/liquid-glass/')) or name.endswith('.md') and '/' not in name:
                    z.write(tree / name, PREFIX+'/'+name)
        with tarfile.open(src, 'w:xz', preset=2) as tar:
            for name in files:
                entry = tar.gettarinfo(tree / name, PREFIX+'/'+name)
                entry.uid = entry.gid = 0
                entry.uname = entry.gname = ''
                with (tree / name).open('rb') as f:
                    tar.addfile(entry, f)
        outputs = [src, guide]
        for profile in PROFILES:
            if profile == 'razum':
                (tree / 'models').mkdir()
                (tree / 'models/model.ykm').symlink_to(MODEL)
            subprocess.run(['make','-j16','PROFILE='+profile,'iso'], cwd=tree, check=True)
            suffix = '' if profile == 'full' else '-'+profile
            dest = stage / (PREFIX+suffix+'.iso')
            shutil.copyfile(tree / ('build/yvakos'+suffix+'.iso'), dest)
            outputs.append(dest)
        sums = stage / 'SHA256SUMS'
        with sums.open('w') as f:
            for path in outputs:
                with path.open('rb') as binary:
                    digest = hashlib.file_digest(binary, 'sha256').hexdigest()
                print(digest, path.name, sep='  ', file=f)
        for path in outputs + [sums]:
            path.replace(OUT / path.name)


if __name__ == '__main__':
    build()
