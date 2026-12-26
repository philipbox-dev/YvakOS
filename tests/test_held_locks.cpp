// ЫвакОС - учёт замков потока: добавить, отпустить не по порядку, переполнение, уборка.
#include <cassert>
#include <cstdio>
#include "lib/held_locks.hpp"

using namespace yvak;

static void pushAndRemoveInOrder() {
    HeldLocks h;
    int a, b;
    assert(h.push(&a, HELD_LOCK) && h.push(&b, HELD_MUTEX));
    assert(h.n == 2 && h.kind[1] == HELD_MUTEX);
    h.remove(&b, HELD_MUTEX);
    h.remove(&a, HELD_LOCK);
    assert(h.n == 0);
}

static void removeOutOfOrderKeepsRest() {
    HeldLocks h;
    int a, b, c;
    h.push(&a, HELD_LOCK); h.push(&b, HELD_LOCK); h.push(&c, HELD_MUTEX);
    h.remove(&b, HELD_LOCK);
    assert(h.n == 2 && h.lock[0] == &a && h.lock[1] == &c && h.kind[1] == HELD_MUTEX);
}

static void sameLockTwiceIsOneEntry() {
    HeldLocks h;
    int m;
    h.push(&m, HELD_MUTEX); h.push(&m, HELD_MUTEX);
    assert(h.n == 1);
}

static void removeUnknownIsHarmless() {
    HeldLocks h;
    int a, x;
    h.push(&a, HELD_LOCK);
    h.remove(&x, HELD_LOCK);
    assert(h.n == 1);
}

static void overflowRefusesExtra() {
    HeldLocks h;
    int many[HeldLocks::CAP + 1];
    for (int i = 0; i < HeldLocks::CAP; ++i) assert(h.push(&many[i], HELD_LOCK));
    assert(!h.push(&many[HeldLocks::CAP], HELD_LOCK));
    assert(h.n == HeldLocks::CAP);
}

// Mutex начинается со своего spin-замка: адрес один, вид разный. Это две разные записи,
// и отпускание spin не должно стирать запись о самом Mutex.
static void sameAddressDifferentKindsAreSeparate() {
    HeldLocks h;
    int m;
    h.push(&m, HELD_LOCK);
    h.push(&m, HELD_MUTEX);
    assert(h.n == 2);
    h.remove(&m, HELD_LOCK);
    assert(h.n == 1 && h.lock[0] == &m && h.kind[0] == HELD_MUTEX);
}

static void sweepDropsForeign() {
    HeldLocks h;
    int a, b, c;
    h.push(&a, HELD_LOCK); h.push(&b, HELD_LOCK); h.push(&c, HELD_MUTEX);
    h.sweep([&](void* l, HeldKind) { return l != &b; });
    assert(h.n == 2 && h.lock[0] == &a && h.lock[1] == &c && h.kind[1] == HELD_MUTEX);
}

int main() {
    pushAndRemoveInOrder();
    removeOutOfOrderKeepsRest();
    sameLockTwiceIsOneEntry();
    removeUnknownIsHarmless();
    overflowRefusesExtra();
    sameAddressDifferentKindsAreSeparate();
    sweepDropsForeign();
    std::puts("test_held_locks: ok");
    return 0;
}
