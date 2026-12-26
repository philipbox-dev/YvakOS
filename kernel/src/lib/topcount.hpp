// ЫвакОС - кто чаще: счёт одинаковых ключей и первые N по убыванию. Нужен сторожу стола
// (stallwatch.cpp), чтобы из сотен выборок сказать, где ядро провело больше всего времени.
// Проверяется tests/test_topcount.cpp.
#pragma once
#include "../types.h"

namespace yvak::topcount {
struct Entry { u64 key; u32 count; };

template <int CAP>
struct Counter {
    Entry e[CAP] = {};
    int n = 0;
    u32 dropped = 0;   // ключи, которым не хватило места

    void add(u64 key, u32 by = 1) {
        for (int i = 0; i < n; ++i) if (e[i].key == key) { e[i].count += by; return; }
        if (n < CAP) { e[n++] = { key, by }; return; }
        dropped += by;
    }
    // Первые k по убыванию счёта в out, вернуть сколько вышло.
    int top(Entry* out, int k) const {
        Entry tmp[CAP];
        for (int i = 0; i < n; ++i) tmp[i] = e[i];
        int m = 0;
        for (; m < k && m < n; ++m) {
            int best = m;
            for (int i = m + 1; i < n; ++i) if (tmp[i].count > tmp[best].count) best = i;
            Entry x = tmp[m]; tmp[m] = tmp[best]; tmp[best] = x;
            out[m] = tmp[m];
        }
        return m;
    }
};
}  // namespace yvak::topcount
