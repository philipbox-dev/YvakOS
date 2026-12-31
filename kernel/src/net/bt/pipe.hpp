// ЫвакОС - Bluetooth: очередь пакетов переменной длины между потоками. Полна - пакет теряется,
// для радио это обычная помеха.
#pragma once
#include "../../types.h"
#include "../../lib/lock.hpp"

namespace yvak::net::bt {
template <int CAP> struct Pipe {
    Lock lock;
    u8 d[CAP];
    int head = 0, used = 0;
    void put1(u8 b) { d[(head + used++) % CAP] = b; }
    bool push(u8 k, const u8* p, int n) {
        Guard g(lock);
        if (n < 0 || used + n + 3 > CAP) return false;
        put1(k); put1((u8)n); put1((u8)(n >> 8));
        for (int i = 0; i < n; ++i) put1(p[i]);
        return true;
    }
    int pop(u8& k, u8* out, int cap) {
        Guard g(lock);
        if (!used) return 0;
        auto at = [&](int i) { return d[(head + i) % CAP]; };
        k = at(0);
        const int n = at(1) | at(2) << 8, take = n < cap ? n : cap;
        for (int i = 0; i < take; ++i) out[i] = at(3 + i);
        head = (head + n + 3) % CAP; used -= n + 3;
        return take;
    }
    void clear() { Guard g(lock); used = 0; }
};
}
