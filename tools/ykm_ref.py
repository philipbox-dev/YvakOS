#!/usr/bin/env python3
# ЫвакОС - эталонная реализация инференса .ykm на хосте.
#
# Зачем она нужна. Тот же самый прямой проход написан в ядре, на C++ и с SSE,
# где нет ни отладчика, ни print. Поэтому сначала всё проверяется здесь: если
# эта программа выдаёт связный текст, значит формат .ykm разобран правильно,
# токенизатор совпадает, а математика верна, и ядро остаётся сверить с ней
# число в число.
#
# Скорость тут никого не волнует: тензоры деквантуются кусками прямо в цикле,
# ничего не кешируется, чтобы влезать в пару гигабайт памяти.
#
#   python3 tools/ykm_ref.py models/model.ykm --prompt "Привет" --tokens 40
#   python3 tools/ykm_ref.py models/model.ykm --dump-logits 5   # для сверки с ядром

import argparse
import struct
import sys

import numpy as np

YKM_F32, YKM_Q8_0, YKM_Q4_0 = 0, 1, 2
NAME_CAP = 48


# ======================= чтение .ykm =======================

class Ykm:
    HEADER_FMT = "<4sIII" + "IIIIIIII" + "ffII" + "QQ" + "I"

    def __init__(self, path):
        self.mm = np.memmap(path, dtype=np.uint8, mode="r")
        buf = self.mm[:struct.calcsize(self.HEADER_FMT)].tobytes()
        (magic, ver, hdr_size, quant,
         self.n_layers, self.n_heads, self.n_kv_heads, self.d_model,
         self.d_head, self.d_ffn, self.n_vocab, self.ctx_max,
         self.rms_eps, self.rope_base, self.bos, self.eos,
         tok_off, tok_size, n_tensors) = struct.unpack(self.HEADER_FMT, buf)
        if magic != b"YKM1":
            raise SystemExit(f"{path}: не .ykm (сигнатура {magic!r})")

        entry_fmt = f"<{NAME_CAP}sIIQQQQQQ"
        entry_size = struct.calcsize(entry_fmt)
        self.tensors = {}
        pos = hdr_size
        for _ in range(n_tensors):
            raw = self.mm[pos:pos + entry_size].tobytes()
            (name, ttype, ndim, d0, d1, d2, d3, off, nbytes) = struct.unpack(entry_fmt, raw)
            name = name.split(b"\0")[0].decode()
            dims = (d0, d1, d2, d3)[:ndim]
            self.tensors[name] = (ttype, dims, off, nbytes)
            pos += entry_size

        self.tok_blob = self.mm[tok_off:tok_off + tok_size]
        self.n_head_kv_groups = self.n_heads // self.n_kv_heads

    def has(self, name):
        return name in self.tensors

    def rows(self, name):
        """Число строк тензора и длина строки (в значениях)."""
        _, dims, _, _ = self.tensors[name]
        if len(dims) == 1:
            return 1, dims[0]
        return dims[1], dims[0]

    def f32(self, name):
        """Целиком как float32 (только для мелких тензоров: норм, rope_freqs)."""
        ttype, dims, off, nbytes = self.tensors[name]
        assert ttype == YKM_F32, name
        n = nbytes // 4
        return np.frombuffer(self.mm[off:off + nbytes].tobytes(), dtype=np.float32, count=n)

    def row(self, name, index):
        """Одна строка тензора как float32 (для выборки эмбеддинга)."""
        ttype, dims, off, nbytes = self.tensors[name]
        n_rows, row_len = self.rows(name)
        if ttype == YKM_F32:
            step = row_len * 4
            raw = self.mm[off + index * step: off + (index + 1) * step].tobytes()
            return np.frombuffer(raw, dtype=np.float32)
        step = row_len // 32 * (34 if ttype == YKM_Q8_0 else 18)
        raw = self.mm[off + index * step: off + (index + 1) * step].tobytes()
        return dequant(raw, ttype, row_len)

    def matvec(self, name, x, chunk_rows=4096):
        """y[j] = <W[j], x>, деквантуя W кусками строк, чтобы не жрать память."""
        ttype, dims, off, nbytes = self.tensors[name]
        n_rows, row_len = self.rows(name)
        assert row_len == x.size, (name, row_len, x.size)
        if ttype == YKM_F32:
            row_bytes = row_len * 4
        else:
            row_bytes = row_len // 32 * (34 if ttype == YKM_Q8_0 else 18)

        out = np.empty(n_rows, dtype=np.float32)
        for start in range(0, n_rows, chunk_rows):
            stop = min(n_rows, start + chunk_rows)
            raw = self.mm[off + start * row_bytes: off + stop * row_bytes].tobytes()
            if ttype == YKM_F32:
                w = np.frombuffer(raw, dtype=np.float32).reshape(stop - start, row_len)
            else:
                w = dequant(raw, ttype, (stop - start) * row_len).reshape(stop - start, row_len)
            out[start:stop] = w @ x
        return out


def dequant(raw, ttype, n):
    if ttype == YKM_F32:
        return np.frombuffer(raw, dtype=np.float32, count=n)
    if ttype == YKM_Q8_0:
        nb = n // 32
        b = np.frombuffer(raw, dtype=np.uint8).reshape(nb, 34)
        d = b[:, 0:2].copy().view(np.float16).astype(np.float32)
        q = b[:, 2:].view(np.int8).astype(np.float32)
        return (q * d).reshape(-1)
    if ttype == YKM_Q4_0:
        nb = n // 32
        b = np.frombuffer(raw, dtype=np.uint8).reshape(nb, 18)
        d = b[:, 0:2].copy().view(np.float16).astype(np.float32)
        qs = b[:, 2:]
        lo = (qs & 0x0F).astype(np.float32) - 8.0
        hi = (qs >> 4).astype(np.float32) - 8.0
        return (np.concatenate([lo, hi], axis=1) * d).reshape(-1)
    raise AssertionError(ttype)


# ======================= токенизатор =======================

def byte_encoder():
    """Отображение байт -> символы, как в BPE уровня байтов у GPT-2/Llama-3."""
    bs = list(range(ord("!"), ord("~") + 1)) + \
         list(range(ord("\xa1"), ord("\xac") + 1)) + \
         list(range(ord("\xae"), ord("\xff") + 1))
    cs = bs[:]
    n = 0
    for b in range(256):
        if b not in bs:
            bs.append(b)
            cs.append(256 + n)
            n += 1
    return {b: chr(c) for b, c in zip(bs, cs)}


class Tokenizer:
    def __init__(self, blob):
        raw = blob.tobytes()
        n_tokens, n_merges, str_bytes, _ = struct.unpack("<IIII", raw[:16])
        pos = 16
        offsets = np.frombuffer(raw, dtype=np.uint32, count=n_tokens + 1, offset=pos)
        pos += (n_tokens + 1) * 4
        strings = raw[pos:pos + str_bytes]
        pos += str_bytes
        merges = np.frombuffer(raw, dtype=np.uint32,
                               count=n_merges * 3, offset=pos).reshape(n_merges, 3)

        self.tokens = [strings[offsets[i]:offsets[i + 1]].decode("utf-8", "replace")
                       for i in range(n_tokens)]
        self.index = {t: i for i, t in enumerate(self.tokens)}
        # (левый, правый) -> (ранг, результат)
        self.merges = {(int(l), int(r)): (rank, int(res))
                       for rank, (l, r, res) in enumerate(merges)}
        self.b2u = byte_encoder()

    # Предварительная нарезка. Настоящая Llama-3 использует довольно злой
    # регэксп с классами \p{L}/\p{N}; в ядре такого не написать без таблиц
    # Юникода, поэтому здесь ровно то же упрощение, что и в ядре:
    #   - буква это ASCII-буква или любой байт >= 0x80 (кириллица в UTF-8);
    #   - цифры режем группами до трёх;
    #   - знаки и пробелы собираются в свои куски, ведущий пробел липнет к слову.
    @staticmethod
    def _is_letter(ch):
        return ch.isalpha() or ord(ch) >= 0x80

    @staticmethod
    def _is_digit(ch):
        return "0" <= ch <= "9"

    def pretokenize(self, text):
        out = []
        i, n = 0, len(text)
        while i < n:
            lead = ""
            if text[i] == " " and i + 1 < n and text[i + 1] != " ":
                lead = " "
                i += 1
            ch = text[i]
            if self._is_letter(ch):
                j = i
                while j < n and self._is_letter(text[j]):
                    j += 1
                out.append(lead + text[i:j])
                i = j
            elif self._is_digit(ch):
                j = i
                while j < n and self._is_digit(text[j]) and j - i < 3:
                    j += 1
                out.append(lead + text[i:j])
                i = j
            elif ch.isspace():
                j = i
                while j < n and text[j].isspace():
                    j += 1
                out.append(lead + text[i:j])
                i = j
            else:
                j = i
                while j < n and not text[j].isspace() and \
                        not self._is_letter(text[j]) and not self._is_digit(text[j]):
                    j += 1
                out.append(lead + text[i:j])
                i = j
        return out

    def encode(self, text, add_bos=True):
        ids = []
        if add_bos:
            ids.append(BOS_OVERRIDE if BOS_OVERRIDE is not None else self.bos)
        for piece in self.pretokenize(text):
            mapped = "".join(self.b2u[b] for b in piece.encode("utf-8"))
            part = [self.index[c] for c in mapped if c in self.index]
            if len(part) != len(mapped):
                # какой-то символ не нашёлся в словаре - пропускаем молча
                part = [self.index[c] for c in mapped if c in self.index]
            ids.extend(self._bpe(part))
        return ids

    def _bpe(self, part):
        while len(part) > 1:
            best_rank, best_at = None, -1
            for k in range(len(part) - 1):
                m = self.merges.get((part[k], part[k + 1]))
                if m is not None and (best_rank is None or m[0] < best_rank):
                    best_rank, best_at = m[0], k
            if best_at < 0:
                break
            _, res = self.merges[(part[best_at], part[best_at + 1])]
            part = part[:best_at] + [res] + part[best_at + 2:]
        return part

    def decode_one(self, tid):
        s = self.tokens[tid]
        u2b = {v: k for k, v in self.b2u.items()}
        raw = bytes(u2b[c] for c in s if c in u2b)
        return raw


BOS_OVERRIDE = None


# ======================= прямой проход =======================

def rmsnorm(x, w, eps):
    ss = float(np.dot(x, x)) / x.size + eps
    return x * (1.0 / np.sqrt(ss)) * w


def silu(x):
    return x / (1.0 + np.exp(-x))


class Runner:
    def __init__(self, m: Ykm, ctx):
        self.m = m
        self.ctx = ctx
        kv_dim = m.n_kv_heads * m.d_head
        self.k_cache = np.zeros((m.n_layers, ctx, kv_dim), dtype=np.float32)
        self.v_cache = np.zeros((m.n_layers, ctx, kv_dim), dtype=np.float32)
        # Частоты RoPE. Llama 3.x делит их на коэффициенты из rope_freqs.
        half = m.d_head // 2
        inv = 1.0 / (m.rope_base ** (np.arange(half, dtype=np.float64) * 2.0 / m.d_head))
        if m.has("rope_freqs.weight"):
            inv = inv / m.f32("rope_freqs.weight").astype(np.float64)
        self.inv_freq = inv.astype(np.float32)

    def rope(self, vec, pos):
        """Поворот пар (2i, 2i+1) внутри каждой головы на угол pos * inv_freq[i]."""
        m = self.m
        out = vec.copy()
        n_heads = vec.size // m.d_head
        ang = pos * self.inv_freq
        c, s = np.cos(ang), np.sin(ang)
        v = out.reshape(n_heads, m.d_head // 2, 2)
        x0 = v[:, :, 0].copy()
        x1 = v[:, :, 1].copy()
        v[:, :, 0] = x0 * c - x1 * s
        v[:, :, 1] = x0 * s + x1 * c
        return out

    def forward(self, token, pos):
        m = self.m
        x = m.row("token_embd.weight", token).astype(np.float32).copy()
        kv_dim = m.n_kv_heads * m.d_head
        group = m.n_heads // m.n_kv_heads
        scale = 1.0 / np.sqrt(m.d_head)

        for l in range(m.n_layers):
            h = rmsnorm(x, m.f32(f"blk.{l}.attn_norm.weight"), m.rms_eps)
            q = m.matvec(f"blk.{l}.attn_q.weight", h)
            k = m.matvec(f"blk.{l}.attn_k.weight", h)
            v = m.matvec(f"blk.{l}.attn_v.weight", h)
            q = self.rope(q, pos)
            k = self.rope(k, pos)
            self.k_cache[l, pos] = k
            self.v_cache[l, pos] = v

            att_out = np.zeros(m.n_heads * m.d_head, dtype=np.float32)
            for hh in range(m.n_heads):
                kv = hh // group
                qh = q[hh * m.d_head:(hh + 1) * m.d_head]
                ks = self.k_cache[l, :pos + 1, kv * m.d_head:(kv + 1) * m.d_head]
                vs = self.v_cache[l, :pos + 1, kv * m.d_head:(kv + 1) * m.d_head]
                sc = (ks @ qh) * scale
                sc -= sc.max()
                e = np.exp(sc)
                e /= e.sum()
                att_out[hh * m.d_head:(hh + 1) * m.d_head] = e @ vs

            x = x + m.matvec(f"blk.{l}.attn_output.weight", att_out)

            h = rmsnorm(x, m.f32(f"blk.{l}.ffn_norm.weight"), m.rms_eps)
            g = m.matvec(f"blk.{l}.ffn_gate.weight", h)
            u = m.matvec(f"blk.{l}.ffn_up.weight", h)
            x = x + m.matvec(f"blk.{l}.ffn_down.weight", silu(g) * u)

        x = rmsnorm(x, m.f32("output_norm.weight"), m.rms_eps)
        return m.matvec("output.weight", x)


def main():
    ap = argparse.ArgumentParser(description="эталонный инференс .ykm")
    ap.add_argument("model")
    ap.add_argument("--prompt", default="Привет! Как дела?")
    ap.add_argument("--tokens", type=int, default=32)
    ap.add_argument("--ctx", type=int, default=512)
    ap.add_argument("--temp", type=float, default=0.0, help="0 - жадный выбор")
    ap.add_argument("--seed", type=int, default=1)
    ap.add_argument("--dump-logits", type=int, default=0,
                    help="напечатать топ-N логитов после промпта (для сверки с ядром)")
    args = ap.parse_args()

    m = Ykm(args.model)
    print(f"модель: слоёв {m.n_layers}, d_model {m.d_model}, голов {m.n_heads}/{m.n_kv_heads}, "
          f"словарь {m.n_vocab}, rope_base {m.rope_base:g}, eps {m.rms_eps:g}", file=sys.stderr)

    tok = Tokenizer(m.tok_blob)
    tok.bos = m.bos
    ids = tok.encode(args.prompt, add_bos=True)
    print(f"промпт: {len(ids)} токенов: {ids}", file=sys.stderr)

    run = Runner(m, args.ctx)
    rng = np.random.default_rng(args.seed)

    logits = None
    for i, t in enumerate(ids):
        logits = run.forward(t, i)
        print(f"\r  промпт {i + 1}/{len(ids)}", end="", file=sys.stderr, flush=True)
    print(file=sys.stderr)

    if args.dump_logits:
        top = np.argsort(-logits)[:args.dump_logits]
        print("топ логитов после промпта:", file=sys.stderr)
        for t in top:
            print(f"  {t:>7} {logits[t]:+.6f}  {tok.tokens[t]!r}", file=sys.stderr)

    out = bytearray()
    pos = len(ids)
    for _ in range(args.tokens):
        if args.temp <= 0:
            nxt = int(np.argmax(logits))
        else:
            z = logits / args.temp
            z -= z.max()
            p = np.exp(z)
            p /= p.sum()
            nxt = int(rng.choice(len(p), p=p))
        if nxt == m.eos or pos >= args.ctx:
            break
        out += tok.decode_one(nxt)
        sys.stdout.write(tok.decode_one(nxt).decode("utf-8", "replace"))
        sys.stdout.flush()
        logits = run.forward(nxt, pos)
        pos += 1
    print()


if __name__ == "__main__":
    sys.exit(main())
