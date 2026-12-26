// ЫвакОС - распаковка LZO1X (сжатие lzo в Btrfs).
#pragma once
#include "../types.h"
#include "string.h"

namespace yvak::lzo {
inline bool run(const u8* s, u64 n, u8* out, u64 cap, u64& written) {
    u64 i = 0, o = 0;
    u32 state = 0;                                   // сколько букв шло перед совпадением, 4 - длинный кусок
    auto lits = [&](u64 k) { if (k > n - i || k > cap - o) return false; memcpy(out + o, s + i, k); i += k; o += k; return true; };
    auto more = [&](u64& len) { while (i < n && !s[i]) { len += 255; ++i; } if (i >= n) return false; len += s[i++]; return true; };
    if (!n) return false;
    if (s[0] > 17) {
        u32 k = (u32)s[i++] - 17;
        if (!lits(k)) return false;
        state = k < 4 ? k : 4;
    }
    while (i < n) {
        u32 t = s[i++];
        u64 len, back;
        if (t < 16 && !state) {
            len = t;
            if (!t) { len = 15; if (!more(len)) return false; }
            if (!lits(len + 3)) return false;
            state = 4;
            continue;
        }
        if (i >= n) return false;
        u32 next;
        if (t < 16) {
            back = (t >> 2) + ((u64)s[i++] << 2) + (state == 4 ? 2049 : 1);
            len = state == 4 ? 3 : 2;
            next = t & 3;
        } else if (t >= 64) {
            back = ((t >> 2) & 7) + ((u64)s[i++] << 3) + 1;
            len = (t >> 5) + 1;
            next = t & 3;
        } else {
            u32 mask = t >= 32 ? 31 : 7;
            len = t & mask;
            if (!len) { len = mask; if (!more(len)) return false; }
            len += 2;
            if (i + 2 > n) return false;
            u32 v = s[i] | (u32)s[i + 1] << 8;
            i += 2;
            next = v & 3;
            back = (v >> 2) + 1;
            if (t < 32) {
                back = ((u64)(t & 8) << 11) + (v >> 2);
                if (!back) { written = o; return true; }     // отметка конца
                back += 16384;
            }
        }
        if (back > o || len > cap - o) return false;
        for (u64 k = 0; k < len; ++k, ++o) out[o] = out[o - back];
        if (next && !lits(next)) return false;
        state = next;
    }
    return false;
}
}
