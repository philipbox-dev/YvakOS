// ЫвакОС - поиск строки в тексте без оглядки на регистр (русский и латиница, е = ё) и
// вырезка строки вокруг найденного. Без ядра, проверяет test_filetools.
#pragma once
#include "../types.h"

namespace yvak::desk::tf {
// Символ UTF-8. Битый байт читается как есть, длина не меньше единицы.
inline int decode(const u8* s, u64 n, u32& c) {
    u8 a = s[0];
    auto t = [&](u64 i) { return i < n && (s[i] & 0xC0) == 0x80; };
    if (a < 0x80) { c = a; return 1; }
    if ((a & 0xE0) == 0xC0 && t(1)) { c = (u32)(a & 31) << 6 | (s[1] & 63); return 2; }
    if ((a & 0xF0) == 0xE0 && t(1) && t(2)) { c = (u32)(a & 15) << 12 | (u32)(s[1] & 63) << 6 | (s[2] & 63); return 3; }
    if ((a & 0xF8) == 0xF0 && t(1) && t(2) && t(3)) { c = (u32)(a & 7) << 18 | (u32)(s[1] & 63) << 12 | (u32)(s[2] & 63) << 6 | (s[3] & 63); return 4; }
    c = a;
    return 1;
}
inline u32 fold(u32 c) {
    if (c >= 'A' && c <= 'Z') return c + 32;
    if (c >= 0x410 && c <= 0x42F) return c + 32;
    if (c == 0x401 || c == 0x451) return 0x435;
    return c;
}

struct Needle {
    static constexpr int MAX = 128;
    u32 cp[MAX];
    int n = 0;
    bool lead[256] = {};             // с каких байтов может начаться совпадение
    explicit Needle(const char* s) {
        const u8* p = reinterpret_cast<const u8*>(s);
        u64 len = 0;
        while (p[len]) ++len;
        for (u64 i = 0; i < len && n < MAX;) { u32 c; i += (u64)decode(p + i, len - i, c); cp[n++] = fold(c); }
        if (!n) return;
        u32 f = cp[0];
        if (f < 0x80) { lead[f] = true; if (f >= 'a' && f <= 'z') lead[f - 32] = true; }
        else if (f >= 0x400 && f < 0x480) lead[0xD0] = lead[0xD1] = true;
        else for (int i = 0x80; i < 256; ++i) lead[i] = true;
    }
};

// Где начинается совпадение не раньше from, или -1. end - байт после него.
inline i64 find(const char* text, u64 n, u64 from, const Needle& q, u64& end) {
    if (!q.n) return -1;
    const u8* s = reinterpret_cast<const u8*>(text);
    for (u64 i = from; i < n; ++i) {
        if (!q.lead[s[i]]) continue;
        u64 p = i;
        int k = 0;
        for (; k < q.n && p < n; ++k) { u32 c; int l = decode(s + p, n - p, c); if (fold(c) != q.cp[k]) break; p += (u64)l; }
        if (k == q.n) { end = p; return (i64)i; }
    }
    return -1;
}

inline bool contains(const char* text, const Needle& q) {
    u64 n = 0, end;
    while (text[n]) ++n;
    return find(text, n, 0, q, end) >= 0;
}

// Двоичный ли кусок: в тексте нулевых байтов не бывает.
inline bool binary(const char* s, u64 n) { for (u64 i = 0; i < n; ++i) if (!s[i]) return true; return false; }

// Строка вокруг совпадения [at, end): до lead байт слева, сколько влезет справа. Пробелы и
// служебные байты схлопнуты. mark и markLen - где совпадение в out.
inline void snippet(const char* s, u64 n, u64 at, u64 end, u64 lead, char* out, int cap, int& mark, int& markLen) {
    u64 a = at, b = end;
    while (a > 0 && s[a - 1] != '\n' && s[a - 1] != 0 && at - a < lead) --a;
    while (a < at && ((u8)s[a] & 0xC0) == 0x80) ++a;
    while (b < n && s[b] != '\n' && s[b] != 0 && b - a < (u64)cap * 2) ++b;
    int k = 0;
    bool gap = true;
    mark = 0; markLen = 0;
    for (u64 i = a; i < b;) {
        if (i == at) mark = k;
        if (i == end) markLen = k - mark;
        u32 c;
        int l = decode(reinterpret_cast<const u8*>(s) + i, b - i, c);
        bool bad = c <= ' ' || c == 0x7F || (l == 1 && c >= 0x80);
        if (k + l >= cap) break;
        if (!bad) { for (int j = 0; j < l; ++j) out[k++] = s[i + (u64)j]; gap = false; }
        else if (!gap) { out[k++] = ' '; gap = true; }
        i += (u64)l;
    }
    if (!markLen) markLen = k - mark;
    out[k] = 0;
}
}
