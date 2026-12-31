// ЫвакОС - Bluetooth: поля пакетов младшим байтом вперёд и строки.
#pragma once
#include "../../types.h"
#include "../../lib/string.h"

namespace yvak::net::bt {
inline u16 rd16(const u8* p) { return (u16)(p[0] | (p[1] << 8)); }
inline u32 rd24(const u8* p) { return (u32)p[0] | ((u32)p[1] << 8) | ((u32)p[2] << 16); }
inline u32 rd32(const u8* p) { return rd24(p) | ((u32)p[3] << 24); }
inline u16 be16(const u8* p) { return (u16)((p[0] << 8) | p[1]); }
inline void wr16(u8* p, u32 v) { p[0] = (u8)v; p[1] = (u8)(v >> 8); }
inline void wr32(u8* p, u32 v) { wr16(p, v); wr16(p + 2, v >> 16); }
inline void wrBe16(u8* p, u32 v) { p[0] = (u8)(v >> 8); p[1] = (u8)v; }

inline void copyText(char* d, const char* s, int cap, int n = -1) {
    int i = 0;
    for (; i < cap - 1 && (n < 0 || i < n) && s[i]; ++i) d[i] = (u8)s[i] < 0x20 ? ' ' : s[i];
    // Не резать букву UTF-8 пополам.
    if (i == cap - 1) while (i > 0 && ((u8)s[i] & 0xC0) == 0x80) --i;
    d[i] = 0;
}

struct Text {
    char b[256] = {};
    int n = 0;
    Text& s(const char* t) { while (*t && n < (int)sizeof(b) - 1) b[n++] = *t++; b[n] = 0; return *this; }
    Text& hex(u32 v, int digits) { for (int i = digits - 1; i >= 0; --i) { char c[2] = { "0123456789abcdef"[(v >> (i * 4)) & 15], 0 }; s(c); } return *this; }
};
}
