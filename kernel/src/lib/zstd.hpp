// ЫвакОС - распаковка Zstandard (RFC 8878), без словарей. Для Btrfs и файлов .zst.
#pragma once
#include "../types.h"
#include "string.h"

namespace yvak::zstd {
inline int highBit(u32 v) { return 31 - __builtin_clz(v); }

struct Entry { u16 base; u8 sym, bits; };

template <int LOG> struct Table {
    Entry e[1 << LOG];
    int log = -1;                       // -1: таблицы ещё не было

    void single(u8 sym) { log = 0; e[0] = { 0, sym, 0 }; }

    bool build(const i16* norm, int n, int lg) {
        if (lg > LOG) return false;
        u32 size = 1u << lg, high = size - 1, pos = 0;
        const u32 mask = size - 1, step = (size >> 1) + (size >> 3) + 3;
        u16 next[256];
        for (int s = 0; s < n; ++s) if (norm[s] == -1) { e[high--].sym = (u8)s; next[s] = 1; }
        for (int s = 0; s < n; ++s) {
            if (norm[s] <= 0) continue;
            next[s] = (u16)norm[s];
            for (int i = 0; i < norm[s]; ++i) {
                e[pos].sym = (u8)s;
                do pos = (pos + step) & mask; while (pos > high);
            }
        }
        if (pos) return false;
        for (u32 i = 0; i < size; ++i) {
            u32 x = next[e[i].sym]++;
            e[i].bits = (u8)(lg - highBit(x));
            e[i].base = (u16)((x << e[i].bits) - size);
        }
        log = lg;
        return true;
    }
};

// Потоки zstd читаются с конца: последний байт содержит отметку начала.
struct Back {
    const u8* p;
    i64 pos;                            // бит осталось; меньше нуля - читаем за началом (нули)

    bool open(const u8* s, u64 n) {
        if (!n || !s[n - 1]) return false;
        p = s;
        pos = (i64)n * 8 - 8 + highBit(s[n - 1]);
        return true;
    }
    u64 at(i64 from, int n) const {
        if (n <= 0) return 0;
        if (from < 0) { i64 have = from + n; return have <= 0 ? 0 : at(0, (int)have) << -from; }
        u64 v = 0;
        i64 b0 = from >> 3, b1 = (from + n - 1) >> 3;
        for (i64 b = b1; b >= b0; --b) v = (v << 8) | p[b];
        return (v >> (from & 7)) & ((1ull << n) - 1);
    }
    u64 take(int n) { pos -= n; return at(pos, n); }
};

class Decoder {
public:
    // Все кадры подряд. written - сколько получилось.
    bool run(const u8* s, u64 n, u8* out, u64 cap, u64& written) {
        out_ = out; cap_ = cap; o_ = 0;
        u64 i = 0;
        while (i + 4 <= n) {
            u32 magic = rd32(s + i);
            if ((magic & 0xFFFFFFF0u) == 0x184D2A50u) {         // пропускаемый кадр
                if (i + 8 > n || rd32(s + i + 4) > n - i - 8) return false;
                i += 8 + (u64)rd32(s + i + 4);
                continue;
            }
            if (magic != 0xFD2FB528u) break;
            u64 used = 0;
            if (!frame(s + i, n - i, used)) return false;
            i += used;
        }
        written = o_;
        return i > 0;
    }

    // Размер распакованных данных из заголовка первого кадра; 0 - не записан.
    static u64 contentSize(const u8* s, u64 n) {
        if (n < 6 || rd32(s) != 0xFD2FB528u) return 0;
        u8 d = s[4];
        u64 i = 5 + (d & 0x20 ? 0 : 1);
        static constexpr u8 DICT[] = { 0, 1, 2, 4 };
        i += DICT[d & 3];
        int f = d >> 6, len = f == 0 ? (d & 0x20 ? 1 : 0) : 1 << f;
        if (!len || i + (u64)len > n) return 0;
        u64 v = 0;
        for (int k = len - 1; k >= 0; --k) v = (v << 8) | s[i + (u64)k];
        return len == 2 ? v + 256 : v;
    }

private:
    static constexpr u32 BLOCK = 128 * 1024;
    u8* out_ = nullptr;
    u64 cap_ = 0, o_ = 0, frameStart_ = 0;
    Table<9> ll_, ml_;
    Table<8> of_;
    Table<6> hw_;
    struct Huf { u8 sym, bits; } huf_[1 << 11];
    int hufLog_ = 0;
    u64 rep_[3];
    u8 lit_[BLOCK];

    static u32 rd32(const u8* p) { return p[0] | (u32)p[1] << 8 | (u32)p[2] << 16 | (u32)p[3] << 24; }

    bool frame(const u8* s, u64 n, u64& used) {
        if (n < 6) return false;
        u8 d = s[4];
        if (d & 8) return false;
        u64 i = 5 + (d & 0x20 ? 0 : 1);
        static constexpr u8 DICT[] = { 0, 1, 2, 4 };
        for (int k = 0; k < DICT[d & 3]; ++k) if (i >= n || s[i++]) return false;   // словарей нет
        int f = d >> 6;
        i += f == 0 ? (d & 0x20 ? 1 : 0) : 1 << f;
        frameStart_ = o_;
        rep_[0] = 1; rep_[1] = 4; rep_[2] = 8;
        ll_.log = ml_.log = of_.log = -1; hufLog_ = 0;
        for (;;) {
            if (i + 3 > n) return false;
            u32 h = s[i] | (u32)s[i + 1] << 8 | (u32)s[i + 2] << 16;
            i += 3;
            u32 type = (h >> 1) & 3, size = h >> 3;
            if (type == 0) {
                if (size > n - i || size > cap_ - o_) return false;
                memcpy(out_ + o_, s + i, size);
                i += size; o_ += size;
            } else if (type == 1) {
                if (i >= n || size > cap_ - o_) return false;
                memset(out_ + o_, s[i++], size);
                o_ += size;
            } else if (type == 2) {
                if (size > n - i || size > BLOCK || !block(s + i, size)) return false;
                i += size;
            } else return false;
            if (h & 1) break;
        }
        if (d & 4) i += 4;                                      // контрольная сумма
        if (i > n) return false;
        used = i;
        return true;
    }

    // Описание вероятностей символов в начале таблицы FSE.
    static bool header(const u8* s, u64 n, int maxLog, int maxSym, i16* norm, int& count, int& lg, u64& used) {
        u64 bit = 0;
        auto get = [&](int k) { u32 v = 0; for (int i = 0; i < k; ++i, ++bit) if (bit / 8 < n && (s[bit / 8] >> (bit & 7) & 1)) v |= 1u << i; return v; };
        lg = (int)get(4) + 5;
        if (lg > maxLog) return false;
        i32 left = 1 << lg;
        count = 0;
        while (left > 0) {
            if (count > maxSym || bit > n * 8) return false;
            int bits = highBit((u32)left + 1) + 1;
            u32 v = get(bits), low = (1u << (bits - 1)) - 1, thr = (1u << bits) - 1 - ((u32)left + 1);
            if ((v & low) < thr) { --bit; v &= low; }
            else if (v > low) v -= thr;
            i32 pr = (i32)v - 1;
            left -= pr < 0 ? -pr : pr;
            norm[count++] = (i16)pr;
            if (!pr) for (u32 r = 3; r == 3;) {
                r = get(2);
                for (u32 k = 0; k < r; ++k) { if (count > maxSym) return false; norm[count++] = 0; }
            }
        }
        used = (bit + 7) / 8;
        return left == 0 && used <= n;
    }

    bool huffman(const u8* s, u64 n, u64& used) {
        if (!n) return false;
        u8 w[256];
        int cnt = 0;
        u32 h = s[0];
        if (h >= 128) {
            cnt = (int)h - 127;
            used = 1 + ((u64)cnt + 1) / 2;
            if (used > n) return false;
            for (int i = 0; i < cnt; ++i) w[i] = i & 1 ? s[1 + i / 2] & 15 : s[1 + i / 2] >> 4;
        } else {
            used = 1 + (u64)h;
            if (used > n) return false;
            i16 norm[256]; int ns, lg; u64 hu;
            if (!header(s + 1, h, 6, 255, norm, ns, lg, hu) || !hw_.build(norm, ns, lg)) return false;
            Back b;
            if (!b.open(s + 1 + hu, h - hu)) return false;
            u32 a = (u32)b.take(lg), c = (u32)b.take(lg);
            if (b.pos < 0) return false;
            for (;;) {
                if (cnt > 253) return false;
                w[cnt++] = hw_.e[a].sym;
                a = hw_.e[a].base + (u32)b.take(hw_.e[a].bits);
                if (b.pos < 0) { w[cnt++] = hw_.e[c].sym; break; }
                w[cnt++] = hw_.e[c].sym;
                c = hw_.e[c].base + (u32)b.take(hw_.e[c].bits);
                if (b.pos < 0) { w[cnt++] = hw_.e[a].sym; break; }
            }
        }
        u32 sum = 0;
        for (int i = 0; i < cnt; ++i) { if (w[i] > 11) return false; if (w[i]) sum += 1u << (w[i] - 1); }
        if (!sum) return false;
        int mb = highBit(sum) + 1;
        u32 left = (1u << mb) - sum;
        if (mb > 11 || (left & (left - 1))) return false;
        w[cnt++] = (u8)(highBit(left) + 1);
        u32 ranks[13] = {}, start[13] = {};
        for (int i = 0; i < cnt; ++i) if (w[i]) ++ranks[mb + 1 - w[i]];
        for (int b = mb; b > 1; --b) start[b - 1] = start[b] + ranks[b] * (1u << (mb - b));
        for (int i = 0; i < cnt; ++i) {
            if (!w[i]) continue;
            int b = mb + 1 - w[i];
            u32 len = 1u << (mb - b);
            if (start[b] + len > (1u << mb)) return false;
            for (u32 k = 0; k < len; ++k) huf_[start[b] + k] = { (u8)i, (u8)b };
            start[b] += len;
        }
        hufLog_ = mb;
        return true;
    }

    bool hufStream(const u8* s, u64 n, u8* d, u32 count) {
        Back b;
        if (!b.open(s, n)) return false;
        for (u32 i = 0; i < count; ++i) {
            const Huf& h = huf_[b.at(b.pos - hufLog_, hufLog_)];
            d[i] = h.sym;
            b.pos -= h.bits;
        }
        return b.pos == 0;
    }

    bool literals(const u8* s, u64 n, u64& used, u32& count) {
        if (!n) return false;
        int type = s[0] & 3, sf = (s[0] >> 2) & 3;
        if (type < 2) {
            int hl = sf == 1 ? 2 : sf == 3 ? 3 : 1;
            if ((u64)hl > n) return false;
            u32 v = s[0]; if (hl > 1) v |= (u32)s[1] << 8; if (hl > 2) v |= (u32)s[2] << 16;
            count = hl == 1 ? v >> 3 : v >> 4;
            u64 body = type ? 1 : count;
            if (count > BLOCK || body > n - (u64)hl) return false;
            if (type) memset(lit_, s[hl], count); else memcpy(lit_, s + hl, count);
            used = (u64)hl + body;
            return true;
        }
        int hl = sf == 3 ? 5 : sf == 2 ? 4 : 3, bits = sf == 3 ? 18 : sf == 2 ? 14 : 10;
        if ((u64)hl > n) return false;
        u64 v = 0;
        for (int i = hl - 1; i >= 0; --i) v = (v << 8) | s[i];
        count = (u32)(v >> 4) & ((1u << bits) - 1);
        u32 packed = (u32)(v >> (4 + bits)) & ((1u << bits) - 1);
        if (count > BLOCK || packed > n - (u64)hl) return false;
        const u8* p = s + hl;
        u64 left = packed, tree = 0;
        if (type == 2) { if (!huffman(p, left, tree)) return false; }
        else if (!hufLog_) return false;
        p += tree; left -= tree;
        used = (u64)hl + packed;
        if (!sf) return hufStream(p, left, lit_, count);
        if (left < 6) return false;
        u64 a = p[0] | (u32)p[1] << 8, b = p[2] | (u32)p[3] << 8, c = p[4] | (u32)p[5] << 8;
        p += 6; left -= 6;
        u32 q = (count + 3) / 4;
        if (a + b + c > left || q * 3 > count) return false;
        return hufStream(p, a, lit_, q) && hufStream(p + a, b, lit_ + q, q) &&
               hufStream(p + a + b, c, lit_ + 2 * q, q) && hufStream(p + a + b + c, left - a - b - c, lit_ + 3 * q, count - 3 * q);
    }

    template <int L> static bool table(Table<L>& t, int mode, const u8* s, u64 n, u64& i, const i16* def, int defN, int defLog, int maxSym) {
        if (mode == 0) return t.build(def, defN, defLog);
        if (mode == 1) { if (i >= n || s[i] > maxSym) return false; t.single(s[i++]); return true; }
        if (mode == 3) return t.log >= 0;
        i16 norm[256]; int cnt, lg; u64 used;
        if (!header(s + i, n - i, L, maxSym, norm, cnt, lg, used)) return false;
        i += used;
        return t.build(norm, cnt, lg);
    }

    bool block(const u8* s, u64 n) {
        static constexpr i16 DLL[] = { 4,3,2,2,2,2,2,2,2,2,2,2,2,1,1,1,2,2,2,2,2,2,2,2,2,3,2,1,1,1,1,1,-1,-1,-1,-1 };
        static constexpr i16 DML[] = { 1,4,3,2,2,2,2,2,2,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,-1,-1,-1,-1,-1,-1,-1 };
        static constexpr i16 DOF[] = { 1,1,1,1,1,1,2,2,2,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,-1,-1,-1,-1,-1 };
        static constexpr u32 LB[] = { 0,1,2,3,4,5,6,7,8,9,10,11,12,13,14,15,16,18,20,22,24,28,32,40,48,64,128,256,512,1024,2048,4096,8192,16384,32768,65536 };
        static constexpr u8 LX[] = { 0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,1,1,1,1,2,2,3,3,4,6,7,8,9,10,11,12,13,14,15,16 };
        static constexpr u32 MB[] = { 3,4,5,6,7,8,9,10,11,12,13,14,15,16,17,18,19,20,21,22,23,24,25,26,27,28,29,30,31,32,33,34,35,37,39,41,43,47,51,59,67,83,99,131,259,515,1027,2051,4099,8195,16387,32771,65539 };
        static constexpr u8 MX[] = { 0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,1,1,1,1,2,2,3,3,4,4,5,7,8,9,10,11,12,13,14,15,16 };
        u64 i = 0; u32 lits = 0, lp = 0;
        if (!literals(s, n, i, lits) || i >= n) return false;
        u32 seqs = s[i++];
        if (seqs >= 128) {
            if (seqs < 255) { if (i >= n) return false; seqs = ((seqs - 128) << 8) + s[i++]; }
            else { if (i + 2 > n) return false; seqs = s[i] + ((u32)s[i + 1] << 8) + 0x7F00; i += 2; }
        }
        if (seqs) {
            if (i >= n) return false;
            u8 m = s[i++];
            if (!table(ll_, m >> 6, s, n, i, DLL, 36, 6, 35) || !table(of_, (m >> 4) & 3, s, n, i, DOF, 29, 5, 31) ||
                !table(ml_, (m >> 2) & 3, s, n, i, DML, 53, 6, 52)) return false;
            Back b;
            if (!b.open(s + i, n - i)) return false;
            u32 sl = (u32)b.take(ll_.log), so = (u32)b.take(of_.log), sm = (u32)b.take(ml_.log);
            for (u32 q = 0; q < seqs; ++q) {
                u32 oc = of_.e[so].sym, lc = ll_.e[sl].sym, mc = ml_.e[sm].sym;
                if (oc > 31 || lc > 35 || mc > 52) return false;
                u64 ov = (1ull << oc) + b.take((int)oc);
                u32 ml = MB[mc] + (u32)b.take(MX[mc]), ll = LB[lc] + (u32)b.take(LX[lc]);
                if (b.pos < 0) return false;
                if (q + 1 < seqs) {
                    sl = ll_.e[sl].base + (u32)b.take(ll_.e[sl].bits);
                    sm = ml_.e[sm].base + (u32)b.take(ml_.e[sm].bits);
                    so = of_.e[so].base + (u32)b.take(of_.e[so].bits);
                }
                u64 off;
                if (ov > 3) { off = ov - 3; rep_[2] = rep_[1]; rep_[1] = rep_[0]; rep_[0] = off; }
                else {
                    u32 k = (u32)ov - 1 + (ll == 0 ? 1 : 0);
                    off = k == 3 ? rep_[0] - 1 : rep_[k];
                    if (k) { if (k > 1) rep_[2] = rep_[1]; rep_[1] = rep_[0]; rep_[0] = off; }
                }
                if (ll > lits - lp || (u64)ll + ml > cap_ - o_) return false;
                memcpy(out_ + o_, lit_ + lp, ll);
                o_ += ll; lp += ll;
                if (!off || off > o_ - frameStart_) return false;
                if (off >= ml) memcpy(out_ + o_, out_ + o_ - off, ml);
                else for (u32 k = 0; k < ml; ++k) out_[o_ + k] = out_[o_ + k - off];
                o_ += ml;
            }
            if (b.pos != 0) return false;
        }
        if (lits - lp > cap_ - o_) return false;
        memcpy(out_ + o_, lit_ + lp, lits - lp);
        o_ += lits - lp;
        return true;
    }
};
}
