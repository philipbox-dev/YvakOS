// ЫвакОС - упаковка пакетов CDC NCM (сетевые переходники вроде ASIX AX88179A).
// Пакеты ходят пачками (NTB): заголовок NTH16, таблица NDP16 со смещениями и длинами,
// потом сами кадры Ethernet. Здесь только байты, проверяет test_cdcncm.
#pragma once
#include "../types.h"

namespace yvak::cdcncm {
constexpr u32 NTH = 0x484D434E, NDP0 = 0x304D434E, NDP1 = 0x314D434E;
constexpr u32 TX_HDR = 32;      // NTH16 (12) + NDP16 на одну запись (16), выравнивание до 4

inline u16 rd16(const u8* p) { return (u16)(p[0] | (p[1] << 8)); }
inline u32 rd32(const u8* p) { return p[0] | (p[1] << 8) | (p[2] << 16) | ((u32)p[3] << 24); }
inline void wr16(u8* p, u16 v) { p[0] = (u8)v; p[1] = (u8)(v >> 8); }
inline void wr32(u8* p, u32 v) { p[0] = (u8)v; p[1] = (u8)(v >> 8); p[2] = (u8)(v >> 16); p[3] = (u8)(v >> 24); }

// Один кадр в пачку. out должен вмещать TX_HDR + len. Возвращает длину пачки.
inline u32 wrap(u8* out, const u8* frame, u16 len, u16 seq) {
    for (u32 i = 0; i < TX_HDR; ++i) out[i] = 0;
    wr32(out, NTH); wr16(out + 4, 12); wr16(out + 6, seq);
    wr16(out + 8, (u16)(TX_HDR + len)); wr16(out + 10, 12);
    wr32(out + 12, NDP0); wr16(out + 16, 16); wr16(out + 18, 0);
    wr16(out + 20, (u16)TX_HDR); wr16(out + 22, len);
    for (u32 i = 0; i < len; ++i) out[TX_HDR + i] = frame[i];
    return TX_HDR + len;
}

// Разобрать пришедшую пачку: на каждый кадр зовётся take(данные, длина). Число кадров.
template <typename F>
inline int unwrap(const u8* buf, u32 got, F take) {
    if (got < 12 || rd32(buf) != NTH) return 0;
    int n = 0;
    u32 ndp = rd16(buf + 10);
    for (int guard = 0; ndp && ndp + 8 <= got && guard < 8; ++guard) {
        u32 sig = rd32(buf + ndp);
        if (sig != NDP0 && sig != NDP1) break;
        u32 nlen = rd16(buf + ndp + 4);
        u32 next = rd16(buf + ndp + 6);
        for (u32 e = ndp + 8; e + 4 <= ndp + nlen && e + 4 <= got; e += 4) {
            u32 off = rd16(buf + e), len = rd16(buf + e + 2);
            if (!off || !len) break;
            if (off + len <= got) { take(buf + off, len); ++n; }
        }
        if (next == ndp) break;
        ndp = next;
    }
    return n;
}
}
