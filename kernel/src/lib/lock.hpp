// ЫвакОС - простая блокировка для данных, которые делят потоки ядра.

#pragma once
#include "../types.h"
#include "../sched/sched.hpp"
#include "held_locks.hpp"

namespace yvak {
// Кто держит замок, помнит сам замок (owner) и поток (sched::noteLocked): если поток
// снимут посреди ядра, его замки отпускаются (sched::releaseHeld).
struct Lock {
    volatile int v = 0;
    volatile int owner = -1;
    bool tryLock() {
        int one = 1;
        asm volatile("xchg %0, %1" : "+r"(one), "+m"(v) :: "memory");
        if (one != 0) return false;
        owner = sched::noteLocked(this, HELD_LOCK);
        return true;
    }
    void lock() { while (!tryLock()) sched::yield(); }
    void unlock() {
        int o = owner;
        owner = -1;
        if (o >= 0) sched::noteUnlocked(this, HELD_LOCK, o);
        asm volatile("" ::: "memory");
        v = 0;
    }
};

struct Guard {
    Lock& l;
    explicit Guard(Lock& x) : l(x) { l.lock(); }
    ~Guard() { l.unlock(); }
};
}
