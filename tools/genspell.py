#!/usr/bin/env python3
"""Словарь орфографии для ядра: все словоформы одним сжатым автоматом (kernel/src/lib/spell.hpp).

  genspell.py СЛОВАРЬ.dic ru|en ВЫХОД.bin        рядом с .dic лежит .aff

Словари: https://github.com/LibreOffice/dictionaries (ru_RU, en_US). Окончания раскрываются здесь,
в ядре остаётся только ход по автомату. Регистр не хранится, "ё" записана как "е".
"""
import re
import struct
import sys
from pathlib import Path

ABC = {"ru": "абвгдежзийклмнопрстуфхцчшщъыьэюя-", "en": "abcdefghijklmnopqrstuvwxyz'-"}
# Наши названия, в чужих словарях их нет.
OWN = {"ru": "ывак ывака ываку ываком ываке ывакос ындекс ындекса ындексе ындексом ывакграм ывакграма ывакграме ыскрипт ывакапи ывакide".split(),
       "en": "yvak yvakos yndex yvakgram yscript".split()}
LAST, END = 1 << 6, 1 << 7           # ребро: буква 6 бит, последнее в узле, конец слова, узел 24 бита


def affixes(text):
    out = {}
    for m in re.finditer(r"^(PFX|SFX)[ \t]+(\S)[ \t]+(\S+)[ \t]+(\S+)[ \t]*(\S*)", text, re.M):
        kind, flag, strip, add, cond = m.groups()
        if not cond:                                  # заголовок группы: PFX A Y 3
            out[flag] = (kind, strip == "Y", [])
            continue
        add = add.split("/")[0]
        strip, add = strip.replace("0", ""), add.replace("0", "")
        cond = "" if cond == "." else cond
        test = re.compile(f"^{cond}" if kind == "PFX" else f"{cond}$")
        out[flag][2].append((strip, add, test))
    return out


def forms(word, flags, aff, banned):
    if banned and banned in flags:
        return
    yield word
    tails = []
    for f in flags:
        kind, cross, rules = aff.get(f, ("", False, ()))
        if kind == "SFX":
            for strip, add, test in rules:
                if word.endswith(strip) and test.search(word):
                    w = word[: len(word) - len(strip)] + add
                    yield w
                    if cross:
                        tails.append(w)
    for f in flags:
        kind, cross, rules = aff.get(f, ("", False, ()))
        if kind == "PFX":
            for strip, add, test in rules:
                for w in [word] + (tails if cross else []):
                    if w.startswith(strip) and test.search(w):
                        yield add + w[len(strip):]


def words(dic, lang):
    aff_text = dic.with_suffix(".aff").read_text(encoding="utf-8")
    aff = affixes(aff_text)
    m = re.search(r"^ONLYINCOMPOUND (\S)", aff_text, re.M)
    ok = set(ABC[lang])
    out = {w for w in OWN[lang] if set(w) <= ok}
    for row in dic.read_text(encoding="utf-8").split("\n")[1:]:
        word, _, flags = row.strip().split("\t")[0].partition("/")
        for w in forms(word, flags, aff, m and m[1]) if word else ():
            w = w.lower().replace("ё", "е").replace("’", "'")
            if len(w) < 40 and set(w) <= ok:
                out.add(w)
    return sorted(out, key=lambda w: [ABC[lang].index(c) for c in w])


def build(ws, abc):
    """Наименьший автомат: одинаковые хвосты хранятся один раз (Дацюк, слова по порядку)."""
    path = [[]]                                       # узел - список [буква, конец, узел]

    # Ключ узла - его содержимое с номерами уже замороженных узлов, а не сами кортежи: иначе хеш глубокий.
    ids = {}
    table = []

    def freeze(depth):
        while len(path) > depth + 1:
            node = tuple(tuple(e) for e in path.pop())
            if not node:
                path[-1][-1][2] = 0
                continue
            n = ids.get(node)
            if n is None:
                table.append(node)
                n = ids[node] = len(table)
            path[-1][-1][2] = n

    prev = ""
    for w in ws:
        k = 0
        while k < min(len(w), len(prev)) and w[k] == prev[k]:
            k += 1
        freeze(k)
        for c in w[k:]:
            path[-1].append([abc.index(c), 0, 0])
            path.append([])
        path[-2][-1][1] = 1
        prev = w
    freeze(0)
    table.append(tuple(tuple(e) for e in path[0]))
    root = len(table)
    # Корень первым, номер узла становится номером его первого ребра. Нулевое ребро пустое.
    place, at = {}, 1
    for n in [root] + list(range(1, root)):
        place[n] = at
        at += len(table[n - 1])
    out = [0] * at
    for n, start in place.items():
        node = table[n - 1]
        for i, (c, e, t) in enumerate(node):
            out[start + i] = c | (LAST if i == len(node) - 1 else 0) | (END if e else 0) | (place[t] if t else 0) << 8
    return out


def main():
    dic, lang, target = Path(sys.argv[1]), sys.argv[2], Path(sys.argv[3])
    ws = words(dic, lang)
    edges = build(ws, ABC[lang])
    abc = [ord(c) for c in ABC[lang]]
    head = struct.pack("<4sIII", b"YSPL", len(abc), len(edges), len(ws)) + struct.pack("<48H", *(abc + [0] * (48 - len(abc))))
    target.write_bytes(head + struct.pack(f"<{len(edges)}I", *edges))
    print(f"{target}: слов {len(ws)}, рёбер {len(edges)}, {target.stat().st_size >> 10} КиБ")


if __name__ == "__main__":
    main()
