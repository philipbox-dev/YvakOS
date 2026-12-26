// ЫвакОС - epoll и timerfd для программ Linux (на них стоят циклы событий: GLib, libuv,
// WebKit). epoll опрашивает готовность своих дескрипторов (pollMask) при каждом ожидании;
// EPOLLET - по фронту: сообщаем о бите, которого не было при прошлом опросе.
#include "internal.hpp"
#include "sock.hpp"
#include "../mem/heap.hpp"
#include "../lib/string.h"
#include "../lib/new.hpp"

namespace yvak::lx {
namespace {
constexpr u32 EPOLLIN = 1, EPOLLOUT = 4, EPOLLERR = 8, EPOLLHUP = 16, EPOLLRDHUP = 0x2000,
              EPOLLONESHOT = 1u << 30, EPOLLET = 1u << 31;
constexpr int EPOLL_CTL_ADD = 1, EPOLL_CTL_DEL = 2, EPOLL_CTL_MOD = 3;
constexpr int E_NOENT_ = 2, E_EXIST_ = 17;
constexpr int O_NONBLOCK = 0x800, O_CLOEXEC = 0x80000;
constexpr int MAX_EVENTS = 1024;

struct Item { int fd; Fd* f; u32 events; u64 data; u32 last; bool off; u32 seq; };
struct Epoll { Lock lk; Item* items = nullptr; int n = 0, cap = 0; Proc* owner = nullptr; };

struct Timer {
    int clock = 1;
    u64 next = 0;                    // монотонные микросекунды, 0 - выключен
    u64 interval = 0;
    u64 ticks = 0;                   // сработало и не прочитано
    Lock lk;
};

// Счётчик поступлений дескриптора (0 - не знаем: тогда фронт только по битам).
u32 fdSeq(Fd* f) {
    if (!f) return 0;
    if (f->kind == FD_SOCK) return sockSeq(f);
    if ((f->kind == FD_PIPE_R || f->kind == FD_PIPE_W) && f->pipe) return f->pipe->seq;
    if (f->kind == FD_EVENT) return (u32)f->counter;
    return 0;
}

template <class T> T* make() { void* m = heap::kmalloc(sizeof(T)); return m ? new (m) T() : nullptr; }

// ---- timerfd ----
void timerAdvance(Timer* t) {
    if (!t->next) return;
    u64 now = monoUs();
    if (now < t->next) return;
    u64 k = 1 + (t->interval ? (now - t->next) / t->interval : 0);
    t->ticks += k;
    t->next = t->interval ? t->next + k * t->interval : 0;
}

u64 tsUs(const u64* ts) { return ts[0] * 1000000 + ts[1] / 1000; }

i64 timerCreate(Proc* p, int clock, int flags) {
    Fd* f = fdNew(FD_TIMER);
    Timer* t = make<Timer>();
    if (!f || !t) { if (f) heap::kfree(f); if (t) heap::kfree(t); return -E_NOMEM; }
    t->clock = clock;
    f->obj = t;
    f->flags = flags & O_NONBLOCK;
    int fd = fdInstall(p, f, (flags & O_CLOEXEC) != 0);
    if (fd < 0) fdPut(f);
    return fd;
}

void timerGet(Timer* t, u64* its) {
    timerAdvance(t);
    u64 left = t->next ? t->next - (monoUs() < t->next ? monoUs() : t->next) : 0;
    its[0] = t->interval / 1000000; its[1] = (t->interval % 1000000) * 1000;
    its[2] = left / 1000000; its[3] = (left % 1000000) * 1000;
}

i64 timerSet(Proc* p, Fd* f, int flags, u64 unew, u64 uold) {
    Timer* t = static_cast<Timer*>(f->obj);
    u64 its[4];
    if (!copyIn(p, its, unew, 32)) return -E_FAULT;
    Guard g(t->lk);
    if (uold) { u64 o[4]; timerGet(t, o); if (!copyOut(p, uold, o, 32)) return -E_FAULT; }
    u64 value = tsUs(its + 2);
    t->interval = tsUs(its);
    t->ticks = 0;
    if (!value) { t->next = 0; return 0; }
    if (flags & 1) {                                   // TFD_TIMER_ABSTIME
        if (t->clock == 0 || t->clock == 8) { u64 now = nowUs(); t->next = monoUs() + (value > now ? value - now : 0); }
        else t->next = value;
    } else t->next = monoUs() + value;
    if (!t->next) t->next = 1;
    return 0;
}

// ---- epoll ----
Item* findItem(Epoll* e, int fd) {
    for (int i = 0; i < e->n; ++i) if (e->items[i].fd == fd) return &e->items[i];
    return nullptr;
}

i64 epCreate(Proc* p, int flags) {
    Fd* f = fdNew(FD_EPOLL);
    Epoll* e = make<Epoll>();
    if (!f || !e) { if (f) heap::kfree(f); if (e) heap::kfree(e); return -E_NOMEM; }
    f->obj = e;
    e->owner = p;
    int fd = fdInstall(p, f, (flags & O_CLOEXEC) != 0);
    if (fd < 0) fdPut(f);
    return fd;
}

i64 epCtl(Proc* p, Fd* ef, int op, int fd, u64 uev) {
    Epoll* e = static_cast<Epoll*>(ef->obj);
    FdHold fHold(p, fd);
    Fd* f = fHold.f;
    if (!f) return -E_BADF;
    if (f == ef) return -E_INVAL;
    u8 ev[12] = {};
    if (op != EPOLL_CTL_DEL && !copyIn(p, ev, uev, 12)) return -E_FAULT;
    u32 events; u64 data;
    memcpy(&events, ev, 4); memcpy(&data, ev + 4, 8);
    Guard g(e->lk);
    Item* it = findItem(e, fd);
    if (it && it->f != f) {                            // старая запись от закрытого номера
        *it = e->items[--e->n];
        it = nullptr;
    }
    switch (op) {
        case EPOLL_CTL_ADD:
            if (it) return -E_EXIST_;
            if (e->n == e->cap) {
                int nc = e->cap ? e->cap * 2 : 16;
                Item* ni = static_cast<Item*>(heap::kmalloc(sizeof(Item) * (u64)nc));
                if (!ni) return -E_NOMEM;
                if (e->items) { memcpy(ni, e->items, sizeof(Item) * (u64)e->n); heap::kfree(e->items); }
                e->items = ni; e->cap = nc;
            }
            e->items[e->n++] = Item{ fd, f, events, data, 0, false, fdSeq(f) };
            return 0;
        case EPOLL_CTL_MOD:
            if (!it) return -E_NOENT_;
            it->events = events; it->data = data; it->off = false; it->last = 0; it->seq = fdSeq(it->f);
            return 0;
        case EPOLL_CTL_DEL:
            if (!it) return -E_NOENT_;
            *it = e->items[--e->n];
            return 0;
        default: return -E_INVAL;
    }
}

// Готовые события в out (по 12 байт), сколько.
int epScan(Proc* p, Epoll* e, u8* out, int max) {
    Guard g(e->lk);
    int k = 0;
    for (int i = 0; i < e->n && k < max;) {
        Item& it = e->items[i];
        if (fdGet(p, it.fd) != it.f) { it = e->items[--e->n]; continue; }   // номер закрыт
        ++i;
        if (it.off) continue;
        u32 m = (u32)pollMask(it.f);
        u32 want = (it.events & (EPOLLIN | EPOLLOUT | EPOLLRDHUP | 2 | 64 | 128 | 256 | 512)) | EPOLLERR | EPOLLHUP;
        u32 got = m & want;
        u32 sq = fdSeq(it.f);
        // По фронту: новый бит или новое поступление при том же бите (данные пришли,
        // пока прежние ещё не дочитаны) - как в Linux.
        u32 report = (it.events & EPOLLET) ? ((got & ~it.last) || (got && sq != it.seq) ? got : 0) : got;
        it.last = got;
        it.seq = sq;
        if (!report) continue;
        memcpy(out + k * 12, &report, 4);
        memcpy(out + k * 12 + 4, &it.data, 8);
        ++k;
        if (it.events & EPOLLONESHOT) it.off = true;
    }
    return k;
}

i64 epWait(Proc* p, Task* t, Fd* ef, u64 uev, int max, u64 deadline, u64 umask) {
    if (max <= 0 || max > MAX_EVENTS) return -E_INVAL;
    Epoll* e = static_cast<Epoll*>(ef->obj);
    u8* out = static_cast<u8*>(heap::kmalloc((u64)max * 12));
    if (!out) return -E_NOMEM;
    u64 oldMask = t->sigMask;
    if (umask) { u64 m; if (copyIn(p, &m, umask, 8)) t->sigMask = m & ~((1ull << 8) | (1ull << 18)); }
    int spins = 0;
    i64 r;
    for (;;) {
        int k = epScan(p, e, out, max);
        if (k || monoUs() >= deadline) { r = k; break; }
        if (waitTick(t, spins)) { r = -E_INTR; break; }
    }
    if (umask) { t->restoreMask = oldMask; t->hasRestore = true; }
    if (r > 0 && !copyOut(p, uev, out, (u64)r * 12)) r = -E_FAULT;
    heap::kfree(out);
    return r;
}

u64 msDeadline(i64 ms) { return ms < 0 ? ~0ull : monoUs() + (u64)ms * 1000; }
}  // namespace

// epoll внутри poll (цикл Wayland в GLib): готов, если готово что-то из его списка.
int epollPollMask(Fd* f) {
    Epoll* e = static_cast<Epoll*>(f->obj);
    if (!e || !e->owner || !e->owner->fds) return 0;
    Guard g(e->lk);
    for (int i = 0; i < e->n; ++i) {
        const Item& it = e->items[i];
        if (it.off || fdGet(e->owner, it.fd) != it.f) continue;
        u32 m = (u32)pollMask(it.f) & ((it.events & (EPOLLIN | EPOLLOUT | EPOLLRDHUP)) | EPOLLERR | EPOLLHUP);
        if ((it.events & EPOLLET) ? ((m & ~it.last) || (m && fdSeq(it.f) != it.seq)) : m) return EPOLLIN;
    }
    return 0;
}

int timerPollMask(Fd* f) {
    Timer* t = static_cast<Timer*>(f->obj);
    Guard g(t->lk);
    timerAdvance(t);
    return t->ticks ? 1 : 0;
}

i64 timerRead(Task* tk, Fd* f, char* data, u64 n) {
    if (n < 8) return -E_INVAL;
    Timer* t = static_cast<Timer*>(f->obj);
    int spins = 0;
    for (;;) {
        {
            Guard g(t->lk);
            timerAdvance(t);
            if (t->ticks) { memcpy(data, &t->ticks, 8); t->ticks = 0; return 8; }
            if (!t->next) { if (f->flags & O_NONBLOCK) return -E_AGAIN; }
        }
        if (f->flags & O_NONBLOCK) return -E_AGAIN;
        if (waitTick(tk, spins)) return -E_INTR;
    }
}

void objClose(Fd* f) {
    if (f->kind == FD_SOCK) sockClose(f);
    else if (f->kind == FD_EPOLL) { Epoll* e = static_cast<Epoll*>(f->obj); if (e->items) heap::kfree(e->items); heap::kfree(e); }
    else if (f->kind == FD_TIMER) heap::kfree(f->obj);
    f->obj = nullptr;
}

bool epollSyscall(Proc* p, Task* t, u64 nr, const u64* a, i64& ret) {
    switch (nr) {
        case 213: ret = (int)a[0] <= 0 ? -E_INVAL : epCreate(p, 0); return true;
        case 291: ret = epCreate(p, (int)a[0]); return true;
        case 283: ret = timerCreate(p, (int)a[0], (int)a[1]); return true;
        case 232: case 281: case 441: case 233: case 286: case 287: break;
        default: return false;
    }
    FdHold fHold(p, (int)a[0]);
    Fd* f = fHold.f;
    if (!f) { ret = -E_BADF; return true; }
    fdRef(f);
    bool isEp = f->kind == FD_EPOLL, isTimer = f->kind == FD_TIMER;
    switch (nr) {
        case 233: ret = isEp ? epCtl(p, f, (int)a[1], (int)a[2], a[3]) : -E_INVAL; break;
        case 232: ret = isEp ? epWait(p, t, f, a[1], (int)a[2], msDeadline((int)a[3]), 0) : -E_INVAL; break;
        case 281: ret = isEp ? epWait(p, t, f, a[1], (int)a[2], msDeadline((int)a[3]), a[4]) : -E_INVAL; break;
        case 441: {
            u64 dl = ~0ull;
            if (a[3]) { u64 ts[2]; if (!copyIn(p, ts, a[3], 16)) { ret = -E_FAULT; break; } dl = monoUs() + tsUs(ts); }
            ret = isEp ? epWait(p, t, f, a[1], (int)a[2], dl, a[4]) : -E_INVAL;
            break;
        }
        case 286: ret = isTimer ? timerSet(p, f, (int)a[1], a[2], a[3]) : -E_INVAL; break;
        case 287: {
            if (!isTimer) { ret = -E_INVAL; break; }
            u64 o[4];
            { Guard g(static_cast<Timer*>(f->obj)->lk); timerGet(static_cast<Timer*>(f->obj), o); }
            ret = copyOut(p, a[1], o, 32) ? 0 : -E_FAULT;
            break;
        }
        default: ret = -E_NOSYS;
    }
    fdPut(f);
    return true;
}
}
