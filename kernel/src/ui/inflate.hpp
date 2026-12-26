// ЫвакОС - распаковка deflate. Общая для PNG, zip, gzip и сжатого корня Linux.
//
// Биты берутся по 64 за раз, символ - одним обращением к таблице. Коды длиннее таблицы
// (редкие) дочитываются по каноническим счётчикам.
#pragma once
#include "../types.h"
#include "../lib/string.h"
#include "deflate.hpp"

namespace yvak::inflate {
struct Bits {
    const u8* p;
    const u8* end;
    u64 buf = 0;
    int cnt = 0;
    int zeros = 0;               // дописано нулевых бит за концом данных

    void refill() {
        if (end - p >= 8) {
            u64 w;
            memcpy(&w, p, 8);
            buf |= w << cnt;
            p += (63 - cnt) >> 3;
            cnt |= 56;
            return;
        }
        while (cnt <= 56) {
            if (p < end) buf |= (u64)*p++ << cnt;
            else zeros += 8;
            cnt += 8;
        }
    }
    void drop(int k) { buf >>= k; cnt -= k; }
    u32 take(int k) { u32 v = (u32)(buf & ((1ull << k) - 1)); drop(k); return v; }
    bool bad() const { return zeros > cnt; }      // израсходовали то, чего не было
};

// Запись таблицы: младший байт - длина кода, второй - дополнительные биты, старшие 16 -
// значение. Длина 0 - код длиннее таблицы или его нет.
constexpr u32 F_LITERAL = 0x80, F_END = 0x40, F_BAD = 0xC0, LEN_MASK = 0x1F;

template <int BITS, int SYMS> struct Table {
    u32 fast[1 << BITS];
    u16 count[16];
    u16 sym[SYMS];

    // entry(символ) даёт значение, дополнительные биты и признаки без длины кода.
    template <typename F> bool build(const u8* len, int n, F entry) {
        for (u16& c : count) c = 0;
        for (int i = 0; i < n; ++i) ++count[len[i]];
        count[0] = 0;
        u16 at[16];
        at[1] = 0;
        int left = 1;
        for (int l = 1; l < 16; ++l) {
            left = (left << 1) - count[l];
            if (left < 0) return false;                       // кодов больше, чем помещается
            if (l < 15) at[l + 1] = (u16)(at[l] + count[l]);
        }
        for (int i = 0; i < n; ++i) if (len[i]) sym[at[len[i]]++] = (u16)i;
        for (u32& f : fast) f = 0;
        u32 code = 0;
        int k = 0;
        for (int l = 1; l <= BITS; ++l) {
            for (int c = 0; c < count[l]; ++c, ++k, ++code) {
                u32 rev = 0;
                for (int b = 0; b < l; ++b) rev |= ((code >> b) & 1) << (l - 1 - b);
                u32 e = entry(sym[k]) | (u32)l;
                for (u32 j = rev; j < (1u << BITS); j += 1u << l) fast[j] = e;
            }
            code <<= 1;
        }
        return true;
    }

    // Код длиннее BITS. 0 - такого кода нет.
    template <typename F> u32 slow(u64 bits, F entry) const {
        int code = 0, first = 0, index = 0;
        for (int l = 1; l < 16; ++l) {
            code |= (int)(bits & 1);
            bits >>= 1;
            int c = count[l];
            if (code - c < first) return entry(sym[index + (code - first)]) | (u32)l;
            index += c; first += c;
            first <<= 1; code <<= 1;
        }
        return 0;
    }
};

inline u32 litEntry(int s) {
    if (s < 256) return ((u32)s << 16) | F_LITERAL;
    if (s == 256) return F_END;
    if (s >= 286) return F_BAD;
    return ((u32)deflate::LBASE[s - 257] << 16) | ((u32)deflate::LEXT[s - 257] << 8);
}
inline u32 distEntry(int s) {
    if (s >= 30) return F_BAD;
    return ((u32)deflate::DBASE[s] << 16) | ((u32)deflate::DEXT[s] << 8);
}
inline u32 plainEntry(int s) { return (u32)s << 16; }

using LitTable = Table<10, 288>;
using DistTable = Table<8, 32>;

inline void copyMatch(u8* p, u64 dist, u32 len, bool roomy) {
    const u8* q = p - dist;
    if (roomy && dist >= 8) {                    // лишние до 7 байт перепишет следующий кусок
        for (u32 i = 0; i < len; i += 8) { u64 w; memcpy(&w, q + i, 8); memcpy(p + i, &w, 8); }
        return;
    }
    if (dist == 1) { memset(p, *q, len); return; }
    for (u32 i = 0; i < len; ++i) p[i] = q[i];
}

inline bool codes(Bits& b, u8* out, u64& at, u64 cap, const LitTable& lt, const DistTable& dt) {
    constexpr u32 LIT = (1u << 10) - 1, DST = (1u << 8) - 1;
    u64 n = at;
    for (;;) {
        b.refill();
        u32 e = lt.fast[b.buf & LIT];
        // До трёх обычных байт за одну подкачку: коды в таблице не длиннее 10 бит.
        for (int i = 0; i < 3 && (e & F_BAD) == F_LITERAL && n < cap; ++i) {
            b.drop((int)(e & LEN_MASK));
            out[n++] = (u8)(e >> 16);
            e = lt.fast[b.buf & LIT];
        }
        b.refill();
        if (!e) e = lt.slow(b.buf, litEntry);
        if (!e || (e & F_BAD) == F_BAD) return false;
        if (e & F_LITERAL) {
            if (n >= cap || b.bad()) return false;
            b.drop((int)(e & LEN_MASK));
            out[n++] = (u8)(e >> 16);
            continue;
        }
        b.drop((int)(e & LEN_MASK));
        if (e & F_END) { at = n; return !b.bad(); }
        u32 len = (e >> 16) + b.take((int)(e >> 8 & 0xFF));
        u32 d = dt.fast[b.buf & DST];
        if (!d) d = dt.slow(b.buf, distEntry);
        if (!d || (d & F_BAD) == F_BAD) return false;
        b.drop((int)(d & LEN_MASK));
        u64 dist = (d >> 16) + b.take((int)(d >> 8 & 0xFF));
        if (b.bad() || dist > n || len > cap - n) return false;
        copyMatch(out + n, dist, len, cap - n >= (u64)len + 8);
        n += len;
    }
}

inline bool dynamicTables(Bits& b, LitTable& lt, DistTable& dt) {
    static const u8 ORD[19] = { 16,17,18,0,8,7,9,6,10,5,11,4,12,3,13,2,14,1,15 };
    b.refill();
    int hlit = (int)b.take(5) + 257, hdist = (int)b.take(5) + 1, hclen = (int)b.take(4) + 4;
    u8 cl[19] = {}, lens[320] = {};
    for (int i = 0; i < hclen; ++i) { b.refill(); cl[ORD[i]] = (u8)b.take(3); }
    Table<7, 19> ct;
    if (!ct.build(cl, 19, plainEntry)) return false;
    for (int k = 0; k < hlit + hdist;) {
        b.refill();
        u32 e = ct.fast[b.buf & 127];
        if (!e || b.bad()) return false;
        b.drop((int)(e & LEN_MASK));
        int s = (int)(e >> 16);
        if (s < 16) { lens[k++] = (u8)s; continue; }
        if (s == 16 && !k) return false;
        u8 v = s == 16 ? lens[k - 1] : 0;
        int rep = s == 16 ? 3 + (int)b.take(2) : s == 17 ? 3 + (int)b.take(3) : 11 + (int)b.take(7);
        if (k + rep > hlit + hdist) return false;
        while (rep--) lens[k++] = v;
    }
    return hlit <= 288 && !b.bad() && lt.build(lens, hlit, litEntry) && dt.build(lens + hlit, hdist, distEntry);
}

inline bool fixedTables(LitTable& lt, DistTable& dt) {
    u8 l[288];
    for (int i = 0; i < 288; ++i) l[i] = i < 144 ? 8 : i < 256 ? 9 : i < 280 ? 7 : 8;
    if (!lt.build(l, 288, litEntry)) return false;
    for (int i = 0; i < 32; ++i) l[i] = 5;
    return dt.build(l, 32, distEntry);
}

inline bool storedBlock(Bits& b, u8* out, u64& n, u64 cap) {
    if (b.bad()) return false;
    b.drop(b.cnt & 7);
    // Целые байты, набранные вперёд, вернуть во входной поток.
    b.p -= (b.cnt - b.zeros) / 8;
    b.buf = 0; b.cnt = b.zeros = 0;
    if (b.end - b.p < 4) return false;
    u32 len = b.p[0] | (u32)b.p[1] << 8;
    b.p += 4;
    if ((u64)(b.end - b.p) < len || len > cap - n) return false;
    memcpy(out + n, b.p, len);
    n += len; b.p += len;
    return true;
}

inline bool run(const u8* src, u64 size, u8* out, u64 cap, u64& written) {
    Bits b{ src, src + size };
    u64 n = 0;
    for (bool last = false; !last;) {
        b.refill();
        last = b.take(1);
        u32 type = b.take(2);
        if (b.bad() || type == 3) return false;
        if (type == 0) { if (!storedBlock(b, out, n, cap)) return false; continue; }
        LitTable lt;
        DistTable dt;
        if (!(type == 1 ? fixedTables(lt, dt) : dynamicTables(b, lt, dt))) return false;
        if (!codes(b, out, n, cap, lt, dt)) return false;
    }
    written = n;
    return true;
}
}
