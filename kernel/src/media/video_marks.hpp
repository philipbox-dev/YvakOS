// ЫвакОС - на каком месте остановили фильм. Текст: "мс<TAB>путь", свежие сверху.
// Проверяет tests/test_video.cpp.
#pragma once
#include "../types.h"

namespace yvak::media::marks {
constexpr int MAX_MARKS = 60;
constexpr u64 MIN_LONG_MS = 120000;   // ролики короче не запоминаем
constexpr u64 EDGE_MS = 15000;        // начало и титры тоже

inline bool worth(u64 pos, u64 dur) {
    u64 tail = dur / 25 > EDGE_MS ? dur / 25 : EDGE_MS;
    return dur >= MIN_LONG_MS && pos >= EDGE_MS && pos + tail < dur;
}
namespace detail {
// Разбирает строку с места i: число, путь, начало следующей строки.
inline bool line(const char* t, int n, int& i, u64& ms, int& path, int& len) {
    if (i >= n) return false;
    ms = 0;
    while (i < n && t[i] >= '0' && t[i] <= '9') ms = ms * 10 + (u64)(t[i++] - '0');
    if (i < n && t[i] == '\t') ++i;
    path = i;
    while (i < n && t[i] != '\n') ++i;
    len = i - path;
    ++i;
    return true;
}
inline bool same(const char* a, int n, const char* b) { for (int i = 0; i < n; ++i) if (!b[i] || a[i] != b[i]) return false; return !b[n]; }
}
inline u64 find(const char* t, int n, const char* path) {
    u64 ms; int p, len;
    for (int i = 0; detail::line(t, n, i, ms, p, len);) if (len && detail::same(t + p, len, path)) return ms;
    return 0;
}
// Новый текст в out: этот фильм первым, а с ms == 0 его там не будет. Возвращает длину.
inline int put(const char* t, int n, const char* path, u64 ms, char* out, int cap) {
    int k = 0, count = 0;
    auto add = [&](u64 v, const char* s, int len) {
        char d[24]; int q = 0;
        do { d[q++] = (char)('0' + v % 10); v /= 10; } while (v);
        if (count >= MAX_MARKS || k + q + len + 2 > cap) return;
        while (q) out[k++] = d[--q];
        out[k++] = '\t';
        for (int i = 0; i < len; ++i) out[k++] = s[i];
        out[k++] = '\n';
        ++count;
    };
    int pl = 0;
    while (path[pl]) ++pl;
    if (ms) add(ms, path, pl);
    u64 v; int p, len;
    for (int i = 0; detail::line(t, n, i, v, p, len);) if (len && v && !detail::same(t + p, len, path)) add(v, t + p, len);
    return k;
}
}
