// ЫвакОС - какие замки держит поток. Нужно, чтобы снять поток, упавший в ядре (вызов
// программы Linux), и не оставить систему висеть на его замках. Чистая часть: без
// планировщика, с тестом на хосте (tests/test_held_locks.cpp).
#pragma once
#include "../types.h"

namespace yvak {
enum HeldKind : u8 { HELD_LOCK, HELD_MUTEX };

struct HeldLocks {
    static constexpr int CAP = 16;   // глубже замки не вкладываются; лишние просто не учитываются
    void* lock[CAP] = {};
    u8 kind[CAP] = {};
    int n = 0;

    // Замок - пара (адрес, вид): Mutex начинается со своего spin, адрес у них общий.
    // false - места нет. Повтор того же замка не добавляется.
    bool push(void* l, HeldKind k) {
        for (int i = 0; i < n; ++i) if (lock[i] == l && kind[i] == k) return true;
        if (n >= CAP) return false;
        lock[n] = l;
        kind[n] = k;
        ++n;
        return true;
    }

    // Отпускают обычно в обратном порядке, но не обязательно: ищем с конца.
    void remove(void* l, HeldKind k) {
        for (int i = n - 1; i >= 0; --i) {
            if (lock[i] != l || kind[i] != k) continue;
            for (int j = i; j + 1 < n; ++j) { lock[j] = lock[j + 1]; kind[j] = kind[j + 1]; }
            --n;
            return;
        }
    }

    // Выбросить записи, которые уже не наши (замок отпустил другой поток).
    template <typename StillOurs>
    void sweep(StillOurs ours) {
        int w = 0;
        for (int i = 0; i < n; ++i) {
            if (!ours(lock[i], static_cast<HeldKind>(kind[i]))) continue;
            lock[w] = lock[i];
            kind[w] = kind[i];
            ++w;
        }
        n = w;
    }

    void clear() { n = 0; }
};
}
