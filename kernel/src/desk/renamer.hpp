// ЫвакОС - имена для переименования пачкой: замена куска, шаблон с номером, регистр.
// Без ядра, проверяет test_filetools.
#pragma once
#include "../types.h"
#include "textfind.hpp"

namespace yvak::desk::ren {
enum Case { AS_IS, LOWER, UPPER };
struct Rule {
    const char* find = "";           // что заменить в имени, пусто - ничего
    const char* with = "";
    const char* pattern = "[имя]";   // [имя], [N], [дата]; расширение остаётся своё
    int start = 1;
    int digits = 1;                  // номер дополняется нулями: 01, 02
    Case letters = AS_IS;
};

struct Out {
    char* p; int cap; int n = 0; bool full = false;
    void raw(const char* s, int l) { if (n + l >= cap) { full = true; return; } for (int i = 0; i < l; ++i) p[n++] = s[i]; }
    void str(const char* s) { int l = 0; while (s[l]) ++l; raw(s, l); }
    void num(int v, int digits) {
        char t[12]; int k = 0;
        do { t[k++] = (char)('0' + v % 10); v /= 10; } while (v && k < 11);
        while (k < digits && k < 11) t[k++] = '0';
        while (k) raw(&t[--k], 1);
    }
    void cp(u32 c) {
        if (c < 0x80) { char b = (char)c; raw(&b, 1); }
        else { char b[2] = { (char)(0xC0 | c >> 6), (char)(0x80 | (c & 63)) }; raw(b, 2); }
    }
};

// Длина имени без расширения. Точка в начале - скрытый файл, а не расширение.
inline int stem(const char* name) {
    int n = 0, dot = -1;
    for (; name[n]; ++n) if (name[n] == '.' && n > 0) dot = n;
    if (dot > 4 && name[dot - 4] == '.' && name[dot - 3] == 't' && name[dot - 2] == 'a' && name[dot - 1] == 'r') dot -= 4;
    return dot > 0 ? dot : n;
}

inline u32 setCase(u32 c, Case k) {
    if (k == LOWER) return c == 0x401 ? 0x451 : c >= 0x410 && c <= 0x42F ? c + 32 : c >= 'A' && c <= 'Z' ? c + 32 : c;
    if (k == UPPER) return c == 0x451 ? 0x401 : c >= 0x430 && c <= 0x44F ? c - 32 : c >= 'a' && c <= 'z' ? c - 32 : c;
    return c;
}

// Новое имя для index-го файла пачки. date - готовая строка вида 2026-12-29.
// false - имя пустое или не влезло.
inline bool make(const Rule& r, const char* name, bool dir, int index, const char* date, char* out, int cap) {
    int total = 0;
    while (name[total]) ++total;
    int st = dir ? total : stem(name);
    char base[512];
    Out b{ base, sizeof(base) };
    tf::Needle q(r.find);
    for (u64 i = 0; i < (u64)st;) {
        u64 end = 0;
        i64 at = tf::find(name, (u64)st, i, q, end);
        if (at < 0) { b.raw(name + i, (int)((u64)st - i)); break; }
        b.raw(name + i, (int)((u64)at - i));
        b.str(r.with);
        i = end;
    }
    base[b.n] = 0;
    char mid[512];
    Out m{ mid, sizeof(mid) };
    auto token = [](const char* s, const char* t) { int k = 0; while (t[k]) { if (s[k] != t[k]) return 0; ++k; } return k; };
    for (const char* s = r.pattern; *s;) {
        if (int k = token(s, "[имя]")) { m.str(base); s += k; }
        else if (int k1 = token(s, "[N]")) { m.num(r.start + index, r.digits); s += k1; }
        else if (int k2 = token(s, "[дата]")) { m.str(date); s += k2; }
        else m.raw(s++, 1);
    }
    mid[m.n] = 0;
    Out o{ out, cap };
    for (int i = 0; i < m.n;) {
        u32 c;
        int l = tf::decode(reinterpret_cast<const u8*>(mid) + i, (u64)(m.n - i), c);
        if (l <= 2 && r.letters != AS_IS && (c < 0x80 || l == 2)) o.cp(setCase(c, r.letters));
        else o.raw(mid + i, l);
        i += l;
    }
    bool any = false;
    for (int i = 0; i < o.n; ++i) any = any || out[i] != ' ';
    o.raw(name + st, total - st);
    out[o.n] = 0;
    return any && !b.full && !m.full && !o.full;
}
}
