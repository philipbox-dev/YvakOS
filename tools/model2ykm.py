#!/usr/bin/env python3
# ЫвакОС - конвертер языковой модели GGUF в формат .ykm.
#
# Зачем он нужен. GGUF это контейнер с 30+ типами квантования, и почти все они
# устроены сложно: суперблоки по 256 значений, шестибитные шкалы, отдельные
# массивы старших битов. Разбирать такое внутри ядра означает написать пару
# сотен строк, которые невозможно отладить без отладчика.
#
# Поэтому вся грязная работа делается здесь, на хосте: тензоры деквантуются в
# float32 и переквантуются в Q8_0/Q4_0 - форматы из блока в 32 значения и одной
# шкалы, деквантование которых в ядре занимает десяток строк. Токенизатор тоже
# готовится здесь: слияния BPE, которые в GGUF записаны строками, заранее
# превращаются в пары номеров токенов, так что ядру остаётся только хеш-таблица.
#
# Использование:
#   python3 tools/model2ykm.py модель.gguf build/model.ykm [--quant mixed]
#
# Режимы --quant:
#   mixed  - внимание и нормы в Q8_0, эмбеддинги и FFN в Q4_0 (по умолчанию)
#   q8_0   - всё в Q8_0 (крупнее и точнее)
#   q4_0   - всё в Q4_0 (вдвое меньше)

import argparse
import struct
import sys

import numpy as np

# ---- типы тензоров GGUF, которые мы умеем читать ----
GGUF_F32   = 0
GGUF_F16   = 1
GGUF_Q4_0  = 2
GGUF_Q8_0  = 8
GGUF_Q5_K  = 13
GGUF_Q6_K  = 14

QK_K = 256

# ---- типы тензоров .ykm (свои, их всего три) ----
YKM_F32  = 0
YKM_Q8_0 = 1
YKM_Q4_0 = 2

YKM_MAGIC = b"YKM1"
YKM_NAME_CAP = 48          # длина имени тензора в таблице, с завершающим нулём
YKM_ALIGN = 64             # выравнивание данных каждого тензора


# ======================= чтение GGUF =======================

class Gguf:
    """Минимальный читатель GGUF: метаданные и таблица тензоров."""

    # коды скалярных типов метаданных -> формат struct
    SCALAR = {0: "B", 1: "b", 2: "H", 3: "h", 4: "I", 5: "i",
              6: "f", 7: "?", 10: "Q", 11: "q", 12: "d"}

    def __init__(self, path):
        self.path = path
        self.f = open(path, "rb")
        magic = self.f.read(4)
        if magic != b"GGUF":
            raise SystemExit(f"{path}: это не GGUF (сигнатура {magic!r})")
        version, = struct.unpack("<I", self.f.read(4))
        if version != 3:
            print(f"предупреждение: версия GGUF {version}, проверялась только 3")
        n_tensors, = struct.unpack("<Q", self.f.read(8))
        n_kv, = struct.unpack("<Q", self.f.read(8))

        self.kv = {}
        for _ in range(n_kv):
            key = self._read_str()
            self.kv[key] = self._read_value()

        self.tensors = {}          # имя -> (dims, ggml_type, смещение в блоке данных)
        self.order = []
        for _ in range(n_tensors):
            name = self._read_str()
            n_dims, = struct.unpack("<I", self.f.read(4))
            dims = struct.unpack(f"<{n_dims}Q", self.f.read(8 * n_dims))
            ttype, = struct.unpack("<I", self.f.read(4))
            offset, = struct.unpack("<Q", self.f.read(8))
            self.tensors[name] = (dims, ttype, offset)
            self.order.append(name)

        align = self.kv.get("general.alignment", 32)
        pos = self.f.tell()
        self.data_start = (pos + align - 1) // align * align

    def _read_str(self):
        n, = struct.unpack("<Q", self.f.read(8))
        return self.f.read(n).decode("utf-8", "replace")

    def _read_value(self):
        t, = struct.unpack("<I", self.f.read(4))
        if t == 8:
            return self._read_str()
        if t == 9:                                  # массив
            et, = struct.unpack("<I", self.f.read(4))
            n, = struct.unpack("<Q", self.f.read(8))
            if et == 8:
                return [self._read_str() for _ in range(n)]
            fmt = self.SCALAR[et]
            size = struct.calcsize(fmt)
            raw = self.f.read(n * size)
            return list(struct.unpack(f"<{n}{fmt}", raw))
        fmt = self.SCALAR[t]
        return struct.unpack(f"<{fmt}", self.f.read(struct.calcsize(fmt)))[0]

    def raw(self, name):
        """Сырые байты тензора вместе с его формой и типом."""
        dims, ttype, offset = self.tensors[name]
        n_elems = 1
        for d in dims:
            n_elems *= d
        nbytes = ggml_nbytes(ttype, n_elems)
        self.f.seek(self.data_start + offset)
        return self.f.read(nbytes), dims, ttype


def ggml_nbytes(ttype, n_elems):
    if ttype == GGUF_F32:
        return n_elems * 4
    if ttype == GGUF_F16:
        return n_elems * 2
    if ttype == GGUF_Q4_0:
        return n_elems // 32 * 18
    if ttype == GGUF_Q8_0:
        return n_elems // 32 * 34
    if ttype == GGUF_Q5_K:
        return n_elems // QK_K * 176
    if ttype == GGUF_Q6_K:
        return n_elems // QK_K * 210
    raise SystemExit(f"тип тензора GGUF {ttype} не поддерживается")


# ======================= деквантование =======================

def dequant(raw, ttype, n_elems):
    """Сырые байты тензора -> float32-массив длиной n_elems."""
    if ttype == GGUF_F32:
        return np.frombuffer(raw, dtype=np.float32, count=n_elems)
    if ttype == GGUF_F16:
        return np.frombuffer(raw, dtype=np.float16, count=n_elems).astype(np.float32)
    if ttype == GGUF_Q8_0:
        return _deq_q8_0(raw, n_elems)
    if ttype == GGUF_Q4_0:
        return _deq_q4_0(raw, n_elems)
    if ttype == GGUF_Q5_K:
        return _deq_q5_k(raw, n_elems)
    if ttype == GGUF_Q6_K:
        return _deq_q6_k(raw, n_elems)
    raise SystemExit(f"деквантование типа {ttype} не написано")


def _deq_q8_0(raw, n):
    nb = n // 32
    b = np.frombuffer(raw, dtype=np.uint8).reshape(nb, 34)
    d = b[:, 0:2].copy().view(np.float16).astype(np.float32)      # (nb,1)
    q = b[:, 2:].view(np.int8).astype(np.float32)                 # (nb,32)
    return (q * d).reshape(-1)


def _deq_q4_0(raw, n):
    nb = n // 32
    b = np.frombuffer(raw, dtype=np.uint8).reshape(nb, 18)
    d = b[:, 0:2].copy().view(np.float16).astype(np.float32)
    qs = b[:, 2:]
    lo = (qs & 0x0F).astype(np.float32) - 8.0
    hi = (qs >> 4).astype(np.float32) - 8.0
    out = np.concatenate([lo, hi], axis=1)                        # младшие - первые 16
    return (out * d).reshape(-1)


def _scale_min_k4(scales):
    """Разбор 12 байт шкал суперблока k-кванта: 8 пар (шкала, минимум) по 6 бит.

    Повторяет get_scale_min_k4() из ggml, только сразу для всех блоков.
    scales: (nb, 12) uint8 -> два массива (nb, 8) uint8.
    """
    q = scales.astype(np.uint16)
    d = np.empty((q.shape[0], 8), dtype=np.uint8)
    m = np.empty((q.shape[0], 8), dtype=np.uint8)
    for j in range(4):
        d[:, j] = q[:, j] & 63
        m[:, j] = q[:, j + 4] & 63
    for j in range(4, 8):
        d[:, j] = (q[:, j + 4] & 0x0F) | ((q[:, j - 4] >> 6) << 4)
        m[:, j] = (q[:, j + 4] >> 4) | ((q[:, j] >> 6) << 4)
    return d, m


def _deq_q5_k(raw, n):
    nb = n // QK_K
    b = np.frombuffer(raw, dtype=np.uint8).reshape(nb, 176)
    d = b[:, 0:2].copy().view(np.float16).astype(np.float32)       # (nb,1)
    dmin = b[:, 2:4].copy().view(np.float16).astype(np.float32)    # (nb,1)
    sc, mn = _scale_min_k4(b[:, 4:16])                             # (nb,8)
    qh = b[:, 16:48]                                               # (nb,32) старшие биты
    ql = b[:, 48:176]                                              # (nb,128) младшие тетрады

    out = np.empty((nb, QK_K), dtype=np.float32)
    for half in range(4):                       # четыре куска по 64 значения
        low = ql[:, half * 32:(half + 1) * 32]
        bit_lo = 1 << (2 * half)
        bit_hi = 1 << (2 * half + 1)
        q1 = (low & 0x0F).astype(np.float32) + np.where(qh & bit_lo, 16.0, 0.0)
        q2 = (low >> 4).astype(np.float32) + np.where(qh & bit_hi, 16.0, 0.0)
        i1, i2 = 2 * half, 2 * half + 1
        out[:, half * 64:half * 64 + 32] = (
            q1 * (d * sc[:, i1:i1 + 1]) - dmin * mn[:, i1:i1 + 1])
        out[:, half * 64 + 32:half * 64 + 64] = (
            q2 * (d * sc[:, i2:i2 + 1]) - dmin * mn[:, i2:i2 + 1])
    return out.reshape(-1)


def _deq_q6_k(raw, n):
    nb = n // QK_K
    b = np.frombuffer(raw, dtype=np.uint8).reshape(nb, 210)
    ql = b[:, 0:128]
    qh = b[:, 128:192]
    sc = b[:, 192:208].view(np.int8).astype(np.float32)             # (nb,16)
    d = b[:, 208:210].copy().view(np.float16).astype(np.float32)    # (nb,1)

    out = np.empty((nb, QK_K), dtype=np.float32)
    for n128 in range(2):                       # два куска по 128 значений
        qlo = ql[:, n128 * 64:(n128 + 1) * 64]
        qhi = qh[:, n128 * 32:(n128 + 1) * 32]
        base = n128 * 128
        sbase = n128 * 8
        for l in range(32):
            is_ = l // 16
            a = qlo[:, l]
            c = qlo[:, l + 32]
            h = qhi[:, l]
            q1 = ((a & 0x0F) | (((h >> 0) & 3) << 4)).astype(np.int16) - 32
            q2 = ((c & 0x0F) | (((h >> 2) & 3) << 4)).astype(np.int16) - 32
            q3 = ((a >> 4) | (((h >> 4) & 3) << 4)).astype(np.int16) - 32
            q4 = ((c >> 4) | (((h >> 6) & 3) << 4)).astype(np.int16) - 32
            dd = d[:, 0]
            out[:, base + l + 0] = dd * sc[:, sbase + is_ + 0] * q1
            out[:, base + l + 32] = dd * sc[:, sbase + is_ + 2] * q2
            out[:, base + l + 64] = dd * sc[:, sbase + is_ + 4] * q3
            out[:, base + l + 96] = dd * sc[:, sbase + is_ + 6] * q4
    return out.reshape(-1)


# ======================= квантование в наш формат =======================

def quant_q8_0(x):
    """float32 -> блоки {f16 шкала; int8 q[32]} (34 байта на 32 значения)."""
    nb = x.size // 32
    v = x.reshape(nb, 32)
    amax = np.abs(v).max(axis=1, keepdims=True)
    d = (amax / 127.0).astype(np.float32)
    inv = np.where(d > 0, 1.0 / np.where(d > 0, d, 1.0), 0.0)
    q = np.clip(np.rint(v * inv), -127, 127).astype(np.int8)
    out = np.empty((nb, 34), dtype=np.uint8)
    out[:, 0:2] = d.astype(np.float16).view(np.uint8).reshape(nb, 2)
    out[:, 2:] = q.view(np.uint8)
    return out.reshape(-1)


def quant_q4_0(x):
    """float32 -> блоки {f16 шкала; u8 q[16]} (18 байт на 32 значения).

    Раскладка как в ggml: младшие тетрады это первые 16 значений блока,
    старшие - вторые 16. Значение восстанавливается как (q - 8) * шкала.
    """
    nb = x.size // 32
    v = x.reshape(nb, 32)
    idx = np.abs(v).argmax(axis=1)
    amax = v[np.arange(nb), idx]                  # значение с максимальным модулем, со знаком
    d = (amax / -8.0).astype(np.float32)
    inv = np.where(d != 0, 1.0 / np.where(d != 0, d, 1.0), 0.0)
    # Округление именно floor(x + 8.5), как в ggml: rint(x + 8.5) дало бы
    # двойное округление и заметно большую ошибку.
    q = np.clip(np.floor(v * inv[:, None] + 8.5), 0, 15).astype(np.uint8)
    out = np.empty((nb, 18), dtype=np.uint8)
    out[:, 0:2] = d.astype(np.float16).view(np.uint8).reshape(nb, 2)
    out[:, 2:] = q[:, 0:16] | (q[:, 16:32] << 4)
    return out.reshape(-1)


def ykm_nbytes(ttype, n):
    if ttype == YKM_F32:
        return n * 4
    if ttype == YKM_Q8_0:
        return n // 32 * 34
    if ttype == YKM_Q4_0:
        return n // 32 * 18
    raise AssertionError(ttype)


# ======================= токенизатор =======================

def build_tokenizer_blob(kv):
    """Готовим всё, что нужно ядру для BPE, в один блоб.

    Главное здесь - слияния. В GGUF они лежат строками вида "Ġth e", и чтобы
    ими пользоваться, пришлось бы в ядре искать обе половины в словаре на
    каждом шаге. Вместо этого мы прямо сейчас превращаем каждое слияние в
    тройку номеров (левый, правый, результат), и ядру остаётся хеш-таблица
    по ключу (левый << 32 | правый).

    Раскладка блоба:
        u32 n_tokens
        u32 n_merges
        u32 str_bytes
        u32 резерв
        u32 offsets[n_tokens + 1]     смещения строк в блобе строк
        u8  strings[str_bytes]        строки токенов подряд, без нулей
        u32 merges[n_merges][3]       (левый, правый, результат), индекс = ранг
    """
    tokens = kv["tokenizer.ggml.tokens"]
    merges = kv.get("tokenizer.ggml.merges", [])

    index = {t: i for i, t in enumerate(tokens)}

    strings = bytearray()
    offsets = [0]
    for t in tokens:
        strings += t.encode("utf-8")
        offsets.append(len(strings))

    triples = []
    skipped = 0
    for m in merges:
        parts = m.split(" ")
        if len(parts) != 2:
            skipped += 1
            continue
        left, right = parts
        li = index.get(left)
        ri = index.get(right)
        res = index.get(left + right)
        if li is None or ri is None or res is None:
            skipped += 1
            continue
        triples.append((li, ri, res))
    if skipped:
        print(f"  слияний пропущено (нет в словаре): {skipped}")

    blob = bytearray()
    blob += struct.pack("<IIII", len(tokens), len(triples), len(strings), 0)
    blob += np.array(offsets, dtype=np.uint32).tobytes()
    blob += strings
    blob += np.array(triples, dtype=np.uint32).tobytes()
    return bytes(blob), len(tokens), len(triples)


# ======================= выбор квантования =======================

def pick_type(name, mode):
    """Каким типом писать тензор с таким именем."""
    # Нормы и мелочь всегда в f32: их доли процента по объёму, а точность
    # RMSNorm заметно влияет на результат.
    if name.endswith("_norm.weight") or "rope_freqs" in name:
        return YKM_F32
    if mode == "q8_0":
        return YKM_Q8_0
    if mode == "q4_0":
        return YKM_Q4_0
    # mixed: внимание точнее, а крупное (эмбеддинги, голова, FFN) экономнее.
    big = ("token_embd" in name or name.startswith("output.") or "ffn_" in name)
    return YKM_Q4_0 if big else YKM_Q8_0


# ======================= главное =======================

def main():
    ap = argparse.ArgumentParser(description="GGUF -> .ykm для ЫвакОС")
    ap.add_argument("src", help="исходный файл .gguf")
    ap.add_argument("dst", help="куда писать .ykm")
    ap.add_argument("--quant", choices=("mixed", "q8_0", "q4_0"), default="mixed")
    args = ap.parse_args()

    g = Gguf(args.src)
    arch = g.kv.get("general.architecture")
    if arch != "llama":
        raise SystemExit(f"поддерживается только архитектура llama, а тут {arch}")

    def need(key):
        if key not in g.kv:
            raise SystemExit(f"в модели нет поля {key}")
        return g.kv[key]

    n_layers = need("llama.block_count")
    d_model = need("llama.embedding_length")
    d_ffn = need("llama.feed_forward_length")
    n_heads = need("llama.attention.head_count")
    n_kv_heads = g.kv.get("llama.attention.head_count_kv", n_heads)
    d_head = g.kv.get("llama.attention.key_length", d_model // n_heads)
    n_vocab = len(g.kv["tokenizer.ggml.tokens"])
    rms_eps = g.kv.get("llama.attention.layer_norm_rms_epsilon", 1e-5)
    rope_base = g.kv.get("llama.rope.freq_base", 10000.0)
    ctx_max = g.kv.get("llama.context_length", 2048)
    bos = g.kv.get("tokenizer.ggml.bos_token_id", 1)
    eos = g.kv.get("tokenizer.ggml.eos_token_id", 2)

    print(f"модель: {g.kv.get('general.name', '?')}")
    print(f"  слоёв {n_layers}, d_model {d_model}, ffn {d_ffn}, "
          f"голов {n_heads}/{n_kv_heads}, d_head {d_head}, словарь {n_vocab}")

    print("токенизатор...")
    tok_blob, n_tok, n_merges = build_tokenizer_blob(g.kv)
    print(f"  токенов {n_tok}, слияний {n_merges}, блоб {len(tok_blob)/1e6:.1f} МБ")

    # ---- собираем список тензоров, которые реально нужны ядру ----
    wanted = ["token_embd.weight", "output_norm.weight", "output.weight"]
    # Llama 3.x кладёт сюда делители частот RoPE (масштабирование длинного
    # контекста). У этой модели они доходят до 32, так что без них позиционное
    # кодирование будет считаться совсем не по тем частотам.
    if "rope_freqs.weight" in g.tensors:
        wanted.append("rope_freqs.weight")
    for i in range(n_layers):
        for suffix in ("attn_norm", "attn_q", "attn_k", "attn_v", "attn_output",
                       "ffn_norm", "ffn_gate", "ffn_up", "ffn_down"):
            wanted.append(f"blk.{i}.{suffix}.weight")
    missing = [w for w in wanted if w not in g.tensors]
    if missing:
        raise SystemExit(f"в модели нет тензоров: {missing[:5]}")

    # Голова вывода может быть связана с эмбеддингами (тогда её нет отдельно).
    plan = []
    for name in wanted:
        dims, _, _ = g.tensors[name]
        n_elems = 1
        for d in dims:
            n_elems *= d
        t = pick_type(name, args.quant)
        if t != YKM_F32 and n_elems % 32 != 0:
            t = YKM_F32                      # блочные типы требуют кратности 32
        plan.append((name, dims, n_elems, t))

    # ---- считаем раскладку файла ----
    header_fmt = "<4sIII" + "IIIIIIII" + "ffII" + "QQ" + "I"
    #             magic ver hdr quant | слои головы kvголовы dmodel dhead dffn vocab ctx
    #             rms_eps rope_base bos eos | tok_off tok_size | n_tensors
    header_size = struct.calcsize(header_fmt)
    table_entry = struct.calcsize(f"<{YKM_NAME_CAP}sIIQQQQQQ")
    table_size = table_entry * len(plan)

    cursor = header_size + table_size
    tok_off = (cursor + YKM_ALIGN - 1) // YKM_ALIGN * YKM_ALIGN
    cursor = tok_off + len(tok_blob)

    entries = []
    for name, dims, n_elems, t in plan:
        cursor = (cursor + YKM_ALIGN - 1) // YKM_ALIGN * YKM_ALIGN
        nbytes = ykm_nbytes(t, n_elems)
        entries.append((name, dims, t, cursor, nbytes))
        cursor += nbytes
    total = cursor
    print(f"итоговый размер: {total/1e9:.2f} ГБ (режим {args.quant})")

    # ---- пишем ----
    with open(args.dst, "wb") as out:
        out.write(struct.pack(
            header_fmt, YKM_MAGIC, 1, header_size,
            {"mixed": 0, "q8_0": 1, "q4_0": 2}[args.quant],
            n_layers, n_heads, n_kv_heads, d_model, d_head, d_ffn, n_vocab, ctx_max,
            float(rms_eps), float(rope_base), bos, eos,
            tok_off, len(tok_blob), len(entries)))

        for (name, dims, t, off, nbytes) in entries:
            padded = name.encode("utf-8")[:YKM_NAME_CAP - 1]
            padded = padded + b"\0" * (YKM_NAME_CAP - len(padded))
            d = list(dims) + [0, 0, 0, 0]
            out.write(struct.pack(f"<{YKM_NAME_CAP}sIIQQQQQQ", padded, t, len(dims),
                                  d[0], d[1], d[2], d[3], off, nbytes))

        def pad_to(pos):
            here = out.tell()
            assert here <= pos, (here, pos)
            out.write(b"\0" * (pos - here))

        pad_to(tok_off)
        out.write(tok_blob)

        for (name, dims, t, off, nbytes), (_, _, n_elems, _) in zip(entries, plan):
            pad_to(off)
            raw, rdims, rtype = g.raw(name)
            # Крупные тензоры режем на куски, чтобы не держать гигабайт float32.
            rows = dims[-1] if len(dims) > 1 else 1
            row_elems = n_elems // rows
            per_chunk = max(1, (1 << 24) // max(row_elems, 1))   # ~16M значений за раз
            written = 0
            src_row_bytes = ggml_nbytes(rtype, row_elems)
            for start in range(0, rows, per_chunk):
                stop = min(rows, start + per_chunk)
                chunk = raw[start * src_row_bytes:stop * src_row_bytes]
                x = dequant(chunk, rtype, (stop - start) * row_elems)
                if t == YKM_F32:
                    buf = x.astype(np.float32).tobytes()
                elif t == YKM_Q8_0:
                    buf = quant_q8_0(x).tobytes()
                else:
                    buf = quant_q4_0(x).tobytes()
                out.write(buf)
                written += len(buf)
            assert written == nbytes, (name, written, nbytes)
            print(f"  {name:<32} {str(dims):>16} -> "
                  f"{('f32','q8_0','q4_0')[t]:>4} {nbytes/1e6:8.1f} МБ")

    print(f"готово: {args.dst}")


if __name__ == "__main__":
    sys.exit(main())
