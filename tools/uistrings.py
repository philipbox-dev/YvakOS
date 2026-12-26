#!/usr/bin/env python3
"""Русские строки, которые видны в окнах ЫвакОС: что переводить в kernel/src/ui/en.inc.

  tools/uistrings.py            сколько строк и сколько без перевода
  tools/uistrings.py --missing  список строк без перевода
"""
import glob, os, re, sys
ROOT = os.path.join(os.path.dirname(os.path.abspath(__file__)), '..', 'kernel', 'src')
TOKEN = re.compile(r'//[^\n]*|/\*.*?\*/|R"\((.*?)\)"|"((?:[^"\\\n]|\\.)*)"|\'(?:[^\'\\]|\\.)*\'|[^\s"/\']+|.', re.S)
CYR = re.compile('[а-яёА-ЯЁ]')
# Отчёты и заготовки кода остаются русскими: их читаю я, а не хозяин компьютера.
SKIP_FILE = ('en.inc', 'locale.cpp', 'bootreport.cpp', 'selftest.cpp', 'diag.cpp', 'panicscreen.cpp', 'ide_templates.hpp', 'config.cpp')
SKIP_CALL = re.compile(r'(klog::\w+|static_assert|panic|logf|dbg|note)\($')


def literals(path):
    """Строки файла по порядку, соседние склеены, как это делает компилятор."""
    cur, before, out = None, '', []
    for m in TOKEN.finditer(open(path, encoding='utf-8').read()):
        t = m.group(0)
        if t.startswith(('//', '/*')) or t.isspace():
            continue
        if m.group(2) is not None:
            if cur is None:
                cur, start = '', before
            cur += m.group(2)
            continue
        if cur is not None:
            out.append((cur, start))
            cur = None
        before = (before + t)[-40:]
    return out


def visible():
    seen = {}
    files = sorted(glob.glob(f'{ROOT}/desk/*.[chi]*') + glob.glob(f'{ROOT}/ui/*.[chi]*'))
    for f in files:
        if f.endswith(SKIP_FILE) or not os.path.exists(f):
            continue
        for s, before in literals(f):
            s = s.strip()
            if CYR.search(s) and not SKIP_CALL.search(before):
                seen.setdefault(s, os.path.basename(f))
    return seen


def dictionary():
    text = open(f'{ROOT}/ui/en.inc', encoding='utf-8').read()
    return dict(re.findall(r'\{"((?:[^"\\]|\\.)*)", "((?:[^"\\]|\\.)*)"\}', text))


if __name__ == '__main__':
    want, have = visible(), dictionary()
    miss = {s: f for s, f in want.items() if s not in have}
    print(f'строк {len(want)}, в словаре {len(have)}, без перевода {len(miss)}', file=sys.stderr)
    if '--missing' in sys.argv:
        for s, f in miss.items():
            print(f'{f}\t{s}')
