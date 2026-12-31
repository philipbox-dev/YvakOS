// ЫвакОС - потоки долгих работ (см. bgjob.hpp). Их два: поиск не ждёт карту диска.
#include "bgjob.hpp"
#include "../lib/lock.hpp"
#include "../lib/new.hpp"
#include "../sched/sched.hpp"

namespace yvak::desk {
namespace {
constexpr int WORKERS = 2;
constexpr u64 STACK = 512 * 1024;        // разбор PDF и Word глубоко уходит в рекурсию
Lock g_lock;
BgJob* g_head = nullptr;
int g_made = 0;

BgJob* takeJob() {
    Guard g(g_lock);
    BgJob* j = g_head;
    if (j) { g_head = j->next; j->next = nullptr; j->state = 1; }
    return j;
}

[[noreturn]] void worker() {
    for (;;) {
        BgJob* j = takeJob();
        if (!j) { sched::nap(30); continue; }
        if (!j->stop) j->run();
        bool drop;
        { Guard g(g_lock); j->state = 2; drop = j->orphan; }
        if (drop) delete j;
    }
}
}

bool bgStart(BgJob* j) {
    while (g_made < WORKERS) {
        int id = sched::create(worker, STACK);
        if (id < 0) break;
        sched::setName(id, "Долгие работы");
        ++g_made;
    }
    if (!g_made) return false;
    Guard g(g_lock);
    BgJob** p = &g_head;
    while (*p) p = &(*p)->next;
    *p = j;
    return true;
}

void bgRelease(BgJob* j) {
    if (!j) return;
    j->stop = true;
    {
        Guard g(g_lock);
        if (j->state == 1) { j->orphan = true; return; }
        for (BgJob** p = &g_head; *p; p = &(*p)->next) if (*p == j) { *p = j->next; break; }
    }
    delete j;
}
}
