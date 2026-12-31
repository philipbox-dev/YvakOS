// ЫвакОС - список файлов, у которых есть прежние версии. Без зависимостей (tests/test_backup.cpp).
//
// На диске: ~/.версии/список, строка на файл "номер<TAB>отпечаток<TAB>путь", и сами версии рядом,
// имя файла "номер-время". Содержимое лежит как есть, поэтому версию можно открыть и без системы.
#pragma once
#include "../types.h"

namespace yvak::desk::vers {
constexpr int PATH_CAP = 1024;

inline int len(const char* s) { int n = 0; while (s[n]) ++n; return n; }
inline bool eq(const char* a, const char* b) { while (*a && *a == *b) { ++a; ++b; } return *a == *b; }
// path - это base или что-то внутри base.
inline bool under(const char* path, const char* base) {
    while (*base && *path == *base) { ++path; ++base; }
    return !*base && (!*path || *path == '/');
}
// Папку base переименовали в to: что стало с path. false - не влезло.
inline bool rebase(const char* path, const char* base, const char* to, char* out, int cap) {
    int b = len(base), t = len(to), p = len(path);
    if (t + p - b >= cap) return false;
    int o = 0;
    for (int i = 0; i < t; ++i) out[o++] = to[i];
    for (int i = b; i < p; ++i) out[o++] = path[i];
    out[o] = 0;
    return true;
}
// Стоит ли хранить версии файла: внутри дома и без скрытых папок по пути.
inline bool wanted(const char* path, const char* home) {
    int h = len(home);
    if (h < 2 || !under(path, home) || !path[h]) return false;
    for (const char* s = path + h; *s; ++s) if (s[0] == '/' && s[1] == '.') return false;
    return true;
}

inline u64 hashOf(const void* d, u64 n) {
    const u8* p = static_cast<const u8*>(d);
    u64 h = 1469598103934665603ull;
    for (u64 i = 0; i < n; ++i) h = (h ^ p[i]) * 1099511628211ull;
    return h ^ n;
}

inline int hexOut(char* o, u64 v, int digits) { for (int i = digits; i--; v >>= 4) o[i] = "0123456789abcdef"[v & 15]; return digits; }
inline bool hexIn(const char*& s, int digits, u64& v) {
    v = 0;
    for (int i = 0; i < digits; ++i, ++s) {
        int d = *s >= '0' && *s <= '9' ? *s - '0' : *s >= 'a' && *s <= 'f' ? *s - 'a' + 10 : -1;
        if (d < 0) return false;
        v = v << 4 | (u64)d;
    }
    return true;
}
inline void fileName(char* o, u32 id, u32 stamp) { o += hexOut(o, id, 8); *o++ = '-'; o += hexOut(o, stamp, 8); *o = 0; }
inline bool parseName(const char* s, u32& id, u32& stamp) {
    u64 a, b;
    if (!hexIn(s, 8, a) || *s++ != '-' || !hexIn(s, 8, b) || *s) return false;
    id = (u32)a; stamp = (u32)b;
    return id != 0;
}

struct Line { u32 id; u64 hash; const char* path; int pathLen; };
// Строка списка. s двигается за неё; false - список кончился. Кривая строка даёт id 0.
inline bool readLine(const char*& s, const char* end, Line& l) {
    if (s >= end) return false;
    const char* e = s;
    while (e < end && *e != '\n') ++e;
    l = { 0, 0, nullptr, 0 };
    u64 id, h;
    const char* p = s;
    if (e - s > 27 && hexIn(p, 8, id) && *p++ == '\t' && hexIn(p, 16, h) && *p++ == '\t' && *p == '/' && e - p < PATH_CAP)
        l = { (u32)id, h, p, (int)(e - p) };
    s = e + 1;
    return true;
}
inline int writeLine(char* o, u32 id, u64 hash, const char* path) {
    char* s = o;
    s += hexOut(s, id, 8); *s++ = '\t'; s += hexOut(s, hash, 16); *s++ = '\t';
    while (*path) *s++ = *path++;
    *s++ = '\n';
    return (int)(s - o);
}
}
