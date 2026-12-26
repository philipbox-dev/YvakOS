// ЫвакОС - замок, который ждёт, уступая процессор (держать его можно долго: диск, сеть),
// и пускает повторно тот же поток (функция под замком зовёт другую под тем же замком).
#pragma once
#include "lock.hpp"
#include "../sched/sched.hpp"

namespace yvak {
struct Mutex {
    Lock spin;
    volatile int owner = -1;
    int depth = 0;
    void lock() {
        int me = sched::current();
        for (;;) {
            spin.lock();
            if (owner < 0 || owner == me) {
                owner = me;
                if (++depth == 1) sched::noteLocked(this, HELD_MUTEX);
                spin.unlock();
                return;
            }
            spin.unlock();
            sched::yield();
        }
    }
    // Взять, только если свободен (или уже наш). Для тех, кто не может ждать: цикл
    // интерфейса не должен вставать, пока кто-то пишет на флешку под замком ФС.
    bool tryLock() {
        int me = sched::current();
        spin.lock();
        bool ok = owner < 0 || owner == me;
        if (ok) {
            owner = me;
            if (++depth == 1) sched::noteLocked(this, HELD_MUTEX);
        }
        spin.unlock();
        return ok;
    }
    void unlock() {
        spin.lock();
        if (--depth == 0) {
            sched::noteUnlocked(this, HELD_MUTEX, owner);
            owner = -1;
        }
        spin.unlock();
    }
};
// Под замком, только если он свободен: if (MutexTry g{m}; g.ok) { ... }
struct MutexTry {
    Mutex& m;
    bool ok;
    explicit MutexTry(Mutex& x) : m(x), ok(x.tryLock()) {}
    ~MutexTry() { if (ok) m.unlock(); }
};
struct MutexGuard {
    Mutex& m;
    explicit MutexGuard(Mutex& x) : m(x) { m.lock(); }
    ~MutexGuard() { m.unlock(); }
};
}
