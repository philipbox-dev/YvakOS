// ЫвакОС - распаковка LZNT1, сжатие файлов в NTFS.
#pragma once
#include "../types.h"
#include "../lib/string.h"

namespace yvak::lznt1 {
// Данные идут кусками по 4 КиБ. Недостающий хвост заполняется нулями.
inline bool unpack(const u8* s, u64 n, u8* out, u64 cap) {
    u64 i = 0, o = 0;
    while (i + 2 <= n && o < cap) {
        u32 h = s[i] | ((u32)s[i + 1] << 8);
        if (!h) break;
        i += 2;
        u64 len = (h & 0xFFF) + 1, end = i + len, start = o;
        if (end > n) return false;
        if (!(h & 0x8000)) {
            if (len > cap - o) len = cap - o;
            memcpy(out + o, s + i, len);
            o += len;
        } else while (i < end && o < cap) {
            u32 flags = s[i++];
            for (int b = 0; b < 8 && i < end && o < cap; ++b, flags >>= 1) {
                if (!(flags & 1)) { out[o++] = s[i++]; continue; }
                if (i + 2 > end || o == start) return false;
                u32 t = s[i] | ((u32)s[i + 1] << 8);
                i += 2;
                // Чем дальше от начала куска, тем больше бит отдано под расстояние.
                u32 bits = 4;
                while (bits < 12 && (1ull << bits) < o - start) ++bits;
                u64 back = (t >> (16 - bits)) + 1, m = (t & ((1u << (16 - bits)) - 1)) + 3;
                if (back > o - start) return false;
                for (; m && o < cap; --m, ++o) out[o] = out[o - back];
            }
        }
        i = end;
        if (o < cap && o - start < 4096) {
            u64 pad = 4096 - (o - start);
            if (pad > cap - o) pad = cap - o;
            memset(out + o, 0, pad);
            o += pad;
        }
    }
    memset(out + o, 0, cap - o);
    return true;
}
}
