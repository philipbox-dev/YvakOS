// ЫвакОС - сжатие deflate (фиксированные коды Хаффмана) и CRC-32. Общее для PNG и zip.
// Без зависимостей: таблица хешей приходит снаружи, поэтому код собирается и в тесте.
#pragma once
#include "../types.h"

namespace yvak::deflate {
constexpr int HASH_BITS = 15, HASH_N = 1 << HASH_BITS;   // scratch: HASH_N чисел i32

inline constexpr u16 LBASE[29] = { 3,4,5,6,7,8,9,10,11,13,15,17,19,23,27,31,35,43,51,59,67,83,99,115,131,163,195,227,258 };
inline constexpr u8  LEXT[29]  = { 0,0,0,0,0,0,0,0,1,1,1,1,2,2,2,2,3,3,3,3,4,4,4,4,5,5,5,5,0 };
inline constexpr u16 DBASE[30] = { 1,2,3,4,5,7,9,13,17,25,33,49,65,97,129,193,257,385,513,769,1025,1537,2049,3073,4097,6145,8193,12289,16385,24577 };
inline constexpr u8  DEXT[30]  = { 0,0,0,0,1,1,2,2,3,3,4,4,5,5,6,6,7,7,8,8,9,9,10,10,11,11,12,12,13,13 };

struct BitW {
    u8* d; u64 n = 0, cap; u32 buf = 0; int cnt = 0; bool over = false;
    void put(u32 v, int k) {
        buf |= v << cnt; cnt += k;
        while (cnt >= 8) { if (n < cap) d[n++] = (u8)buf; else over = true; buf >>= 8; cnt -= 8; }
    }

    void code(u32 c, int len) { u32 r = 0; for (int i = 0; i < len; ++i) r |= ((c >> i) & 1) << (len - 1 - i); put(r, len); }
    void flush() { if (cnt) put(0, 8 - cnt); }
};

inline void litCode(BitW& w, int v) {
    if (v < 144) w.code(0x30 + v, 8);
    else if (v < 256) w.code(0x190 + v - 144, 9);
    else if (v < 280) w.code(v - 256, 7);
    else w.code(0xC0 + v - 280, 8);
}

inline void putLen(BitW& w, int len) {
    int i = 28;
    while (i > 0 && LBASE[i] > len) --i;
    litCode(w, 257 + i);
    if (LEXT[i]) w.put((u32)(len - LBASE[i]), LEXT[i]);
}

inline void putDist(BitW& w, int dist) {
    int i = 29;
    while (i > 0 && DBASE[i] > dist) --i;
    w.code((u32)i, 5);
    if (DEXT[i]) w.put((u32)(dist - DBASE[i]), DEXT[i]);
}

// Сжатый поток без обёртки zlib. Возвращает длину или 0, если не влезло в cap.
inline u64 encode(const u8* src, u64 n, u8* out, u64 cap, i32* head) {
    BitW w{ out, 0, cap };
    w.put(1, 1); w.put(1, 2);
    constexpr int HN = HASH_N;
    for (int i = 0; i < HN; ++i) head[i] = -1;
    u64 i = 0;
    while (i < n) {
        int best = 0, bestD = 0;
        if (i + 3 <= n) {
            u32 h = ((u32)src[i] * 2654435761u ^ (u32)src[i + 1] * 40503u ^ (u32)src[i + 2]) & (HN - 1);
            i32 cand = head[h];
            head[h] = (i32)i;

            i64 cs[2] = { cand, (i64)i - 4 };
            for (int k = 0; k < 2; ++k) {
                i64 c = cs[k];
                if (c < 0 || (i64)i - c > 32768 || (i64)i - c <= 0) continue;
                int l = 0, maxL = (int)(n - i < 258 ? n - i : 258);
                while (l < maxL && src[c + l] == src[i + l]) ++l;
                if (l > best) { best = l; bestD = (int)((i64)i - c); }
            }
        }
        if (best >= 3) {
            putLen(w, best); putDist(w, bestD);

            for (int k = 1; k < best && i + k + 3 <= n; k += 2) {
                u64 j = i + k;
                u32 h = ((u32)src[j] * 2654435761u ^ (u32)src[j + 1] * 40503u ^ (u32)src[j + 2]) & (HN - 1);
                head[h] = (i32)j;
            }
            i += best;
        } else { litCode(w, src[i]); ++i; }
        if (w.over) break;
    }
    litCode(w, 256);
    w.flush();
    return w.over ? 0 : w.n;
}

// По 8 байт за шаг: таблица k говорит, что даёт байт, за которым идут ещё k.
struct CrcTables {
    u32 t[8][256] = {};
    constexpr CrcTables() {
        for (u32 i = 0; i < 256; ++i) {
            u32 v = i;
            for (int k = 0; k < 8; ++k) v = v & 1 ? 0xEDB88320u ^ (v >> 1) : v >> 1;
            t[0][i] = v;
        }
        for (int k = 1; k < 8; ++k)
            for (u32 i = 0; i < 256; ++i) t[k][i] = t[0][t[k - 1][i] & 255] ^ (t[k - 1][i] >> 8);
    }
};
inline constexpr CrcTables CRC{};

inline u32 crc32(const u8* d, u64 n, u32 c = 0) {
    c = ~c;
    for (; n >= 8; n -= 8, d += 8) {
        u32 a = c ^ (d[0] | (u32)d[1] << 8 | (u32)d[2] << 16 | (u32)d[3] << 24);
        c = CRC.t[7][a & 255] ^ CRC.t[6][a >> 8 & 255] ^ CRC.t[5][a >> 16 & 255] ^ CRC.t[4][a >> 24] ^
            CRC.t[3][d[4]] ^ CRC.t[2][d[5]] ^ CRC.t[1][d[6]] ^ CRC.t[0][d[7]];
    }
    for (; n; --n, ++d) c = CRC.t[0][(c ^ *d) & 255] ^ (c >> 8);
    return ~c;
}

}
