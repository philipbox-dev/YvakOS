// ЫвакОС - каналы (pipe), eventfd и ожидание готовности (poll, ppoll, select, pselect6)
// для программ Linux. Ждём уступая процессор (waitTick): своих очередей ожидания у
// планировщика нет, а сигнал или конец процесса должны прерывать сон.
#include "internal.hpp"
#include "../mem/heap.hpp"
#include "../lib/string.h"
#include "../lib/new.hpp"
#include "../sched/sched.hpp"

namespace yvak::lx {
namespace {
constexpr int O_NONBLOCK = 0x800, O_CLOEXEC = 0x80000;
constexpr int POLLIN = 1, POLLOUT = 4, POLLERR = 8, POLLHUP = 16, POLLNVAL = 32;
constexpr int SIGPIPE = 13;
constexpr int MAX_POLL = 1024;

i64 eventRead(Task* t, Fd* f, char* data, u64 n) {
    if (n < 8) return -E_INVAL;
    int spins = 0;
    for (;;) {
        u64 v = f->counter;
        if (v) {
            u64 take = f->semaphore ? 1 : v;
            if (__atomic_compare_exchange_n(&f->counter, &v, v - take, false, __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE)) {
                memcpy(data, &take, 8);
                return 8;
            }
            continue;
        }
        if (f->flags & O_NONBLOCK) return -E_AGAIN;
        if (waitTick(t, spins)) return -E_INTR;
    }
}

i64 makePipe(Proc* p, u64 ufds, int flags) {
    void* m = heap::kmalloc(sizeof(Pipe));
    if (!m) return -E_NOMEM;
    Pipe* pp = new (m) Pipe();
    Fd* r = fdNew(FD_PIPE_R);
    Fd* w = fdNew(FD_PIPE_W);
    if (!r || !w) { if (r) heap::kfree(r); if (w) heap::kfree(w); heap::kfree(m); return -E_NOMEM; }
    r->pipe = w->pipe = pp;
    pp->readers = pp->writers = 1;
    r->flags = (flags & O_NONBLOCK);
    w->flags = (flags & O_NONBLOCK) | 1;
    bool ce = (flags & O_CLOEXEC) != 0;
    int fr = fdInstall(p, r, ce);
    if (fr < 0) { fdPut(r); fdPut(w); return fr; }
    int fw = fdInstall(p, w, ce);
    if (fw < 0) {
        { Guard g(p->fds->lk); p->fds->f[fr] = nullptr; }
        fdPut(r); fdPut(w);
        return fw;
    }
    int v[2] = { fr, fw };
    if (!copyOut(p, ufds, v, 8)) return -E_FAULT;
    return 0;
}

i64 makeEvent(Proc* p, u64 init, int flags) {
    Fd* f = fdNew(FD_EVENT);
    if (!f) return -E_NOMEM;
    f->counter = init;
    f->semaphore = flags & 1;
    f->flags = (flags & O_NONBLOCK) | 2;
    int fd = fdInstall(p, f, (flags & O_CLOEXEC) != 0);
    if (fd < 0) fdPut(f);
    return fd;
}

// Сколько дескрипторов готово; revents пишет в pfd.
int scanPoll(Proc* p, u8* pfd, int n) {
    int ready = 0;
    for (int i = 0; i < n; ++i) {
        int fd; short ev, rev = 0;
        memcpy(&fd, pfd + i * 8, 4); memcpy(&ev, pfd + i * 8 + 4, 2);
        if (fd >= 0) {
            FdHold fHold(p, fd);
            Fd* f = fHold.f;
            rev = f ? (short)(pollMask(f) & (ev | POLLERR | POLLHUP)) : (short)POLLNVAL;
        }
        memcpy(pfd + i * 8 + 6, &rev, 2);
        if (rev) ++ready;
    }
    return ready;
}

// Срок ожидания: ~0 - без срока.
u64 deadlineFromTs(Proc* p, u64 uts, bool& bad) {
    bad = false;
    if (!uts) return ~0ull;
    u64 ts[2];
    if (!copyIn(p, ts, uts, 16)) { bad = true; return 0; }
    return monoUs() + ts[0] * 1000000 + ts[1] / 1000;
}

i64 doPoll(Proc* p, Task* t, u64 ufds, int n, u64 deadline, u64 umask) {
    if (n < 0 || n > MAX_POLL) return -E_INVAL;
    u8* pfd = static_cast<u8*>(heap::kmalloc((u64)n * 8 + 8));
    if (!pfd) return -E_NOMEM;
    if (n && !copyIn(p, pfd, ufds, (u64)n * 8)) { heap::kfree(pfd); return -E_FAULT; }
    u64 oldMask = t->sigMask;
    if (umask) { u64 m; if (copyIn(p, &m, umask, 8)) t->sigMask = m & ~((1ull << 8) | (1ull << 18)); }
    {
        int o = 0;
        for (int i = 0; i < n && o + 26 < (int)sizeof(t->dbg); ++i) {   // запись до 22 байт
            int fd; short ev; memcpy(&fd, pfd + i * 8, 4); memcpy(&ev, pfd + i * 8 + 4, 2);
            FdHold fHold(p, fd);
            Fd* f = fHold.f;
            auto num = [&](int v) { char b[12]; int k = 0; if (v < 0) { t->dbg[o++] = '-'; v = -v; } do { b[k++] = (char)('0' + v % 10); v /= 10; } while (v); while (k) t->dbg[o++] = b[--k]; };
            num(fd); t->dbg[o++] = ':'; num(f ? f->kind : -1); t->dbg[o++] = ':'; num(ev); t->dbg[o++] = ' ';
        }
        t->dbg[o] = 0;
    }
    int spins = 0;
    i64 r;
    for (;;) {
        int k = scanPoll(p, pfd, n);
        if (k || monoUs() >= deadline) { r = k; break; }
        if (waitTick(t, spins)) { r = -E_INTR; break; }
    }
    // Маску ppoll возвращаем после доставки сигнала (она уже в кадре обработчика).
    if (umask) { t->restoreMask = oldMask; t->hasRestore = true; }
    if (r >= 0 && n && !copyOut(p, ufds, pfd, (u64)n * 8)) r = -E_FAULT;
    heap::kfree(pfd);
    return r;
}

i64 doSelect(Proc* p, Task* t, int n, u64 ur, u64 uw, u64 ue, u64 deadline, u64 umask) {
    if (n < 0 || n > MAX_POLL) return -E_INVAL;
    u64 bytes = (u64)((n + 63) / 64) * 8;
    u64 in[3][MAX_POLL / 64] = {}, out[3][MAX_POLL / 64];
    u64 uset[3] = { ur, uw, ue };
    for (int k = 0; k < 3; ++k) if (uset[k] && bytes && !copyIn(p, in[k], uset[k], bytes)) return -E_FAULT;
    u64 oldMask = t->sigMask;
    if (umask) {
        u64 sm[2];   // pselect6: { указатель на маску, размер }
        u64 m;
        if (copyIn(p, sm, umask, 16) && sm[0] && copyIn(p, &m, sm[0], 8)) t->sigMask = m & ~((1ull << 8) | (1ull << 18));
    }
    int spins = 0;
    i64 r;
    for (;;) {
        int ready = 0;
        memset(out, 0, sizeof(out));
        for (int fd = 0; fd < n; ++fd) {
            bool want[3];
            for (int k = 0; k < 3; ++k) want[k] = ((in[k][fd / 64] >> (fd % 64)) & 1) != 0;
            if (!want[0] && !want[1] && !want[2]) continue;
            FdHold fHold(p, fd);
            Fd* f = fHold.f;
            if (!f) { r = -E_BADF; goto done; }
            int m = pollMask(f);
            bool got[3] = { want[0] && (m & (POLLIN | POLLHUP | POLLERR)), want[1] && (m & (POLLOUT | POLLERR)), false };
            for (int k = 0; k < 3; ++k) if (got[k]) { out[k][fd / 64] |= 1ull << (fd % 64); ++ready; }
        }
        if (ready || monoUs() >= deadline) { r = ready; break; }
        if (waitTick(t, spins)) { r = -E_INTR; break; }
    }
    if (r >= 0) for (int k = 0; k < 3; ++k) if (uset[k] && bytes && !copyOut(p, uset[k], out[k], bytes)) { r = -E_FAULT; break; }
done:
    if (umask) { t->restoreMask = oldMask; t->hasRestore = true; }
    return r;
}
}  // namespace

int pollMask(Fd* f) {
    switch (f->kind) {
        case FD_PIPE_R: {
            Guard g(f->pipe->lk);
            return (f->pipe->len ? POLLIN : 0) | (f->pipe->writers ? 0 : POLLHUP);
        }
        case FD_PIPE_W: {
            Guard g(f->pipe->lk);
            if (!f->pipe->readers) return POLLERR;
            return f->pipe->len < Pipe::CAP ? POLLOUT : 0;
        }
        case FD_EVENT: return (f->counter ? POLLIN : 0) | POLLOUT;
        case FD_TTY_OUT: return POLLOUT;
        case FD_TTY_IN: {
            Tty* y = f->tty;
            if (!y) return POLLIN;
            Guard g(y->lk);
            return (y->inLen || y->inEof ? POLLIN : 0) | POLLOUT;
        }
        case FD_SOCK: return sockPollMask(f);
        case FD_TIMER: return timerPollMask(f);
        case FD_EPOLL: return epollPollMask(f);
        case FD_WINDOW: return windowPollMask(f);
        case FD_AUDIO: return audioPollMask(f);
        case FD_MIC: return micPollMask(f);
        default: return POLLIN | POLLOUT;   // файлы, терминал без ввода (сразу конец), /dev
    }
}

i64 pipeRead(Task* t, Fd* f, char* data, u64 n) {
    if (f->kind == FD_EVENT) return eventRead(t, f, data, n);
    Pipe* pp = f->pipe;
    int spins = 0;
    for (;;) {
        {
            Guard g(pp->lk);
            if (pp->len) {
                u64 k = n < pp->len ? n : pp->len;
                for (u64 i = 0; i < k; ++i) data[i] = (char)pp->buf[(pp->head + i) % Pipe::CAP];
                pp->head = (u32)((pp->head + k) % Pipe::CAP);
                pp->len -= (u32)k;
                ++pp->seq;                     // писатель по фронту узнает о месте
                lxKick();
                return (i64)k;
            }
            if (!pp->writers) return 0;
        }
        if (f->flags & O_NONBLOCK) return -E_AGAIN;
        if (waitTick(t, spins)) return -E_INTR;
    }
}

i64 pipeWrite(Task* t, Fd* f, const char* data, u64 n) {
    Pipe* pp = f->pipe;
    u64 done = 0;
    int spins = 0;
    while (done < n) {
        {
            Guard g(pp->lk);
            if (!pp->readers) {
                if (t) sendSignal(t->proc, t, SIGPIPE);
                return done ? (i64)done : -E_PIPE;
            }
            u64 room = Pipe::CAP - pp->len;
            u64 k = n - done < room ? n - done : room;
            for (u64 i = 0; i < k; ++i) pp->buf[(pp->head + pp->len + i) % Pipe::CAP] = (u8)data[done + i];
            ++pp->seq;
            pp->len += (u32)k;
            done += k;
            if (k) { spins = 0; lxKick(); continue; }
        }
        if (f->flags & O_NONBLOCK) return done ? (i64)done : -E_AGAIN;
        if (waitTick(t, spins)) return done ? (i64)done : -E_INTR;
    }
    return (i64)done;
}

void pipeClose(Fd* f) {
    Pipe* pp = f->pipe;
    if (!pp) return;
    bool last;
    {
        Guard g(pp->lk);
        if (f->kind == FD_PIPE_R) --pp->readers; else --pp->writers;
        last = !pp->readers && !pp->writers;
    }
    if (last) heap::kfree(pp);
    lxKick();
}

bool ipcSyscall(Proc* p, Task* t, u64 nr, const u64* a, i64& ret) {
    bool bad;
    switch (nr) {
        case 22: ret = makePipe(p, a[0], 0); return true;
        case 293: ret = makePipe(p, a[0], (int)a[1]); return true;
        case 284: ret = makeEvent(p, a[0], 0); return true;
        case 290: ret = makeEvent(p, a[0], (int)a[1]); return true;
        case 7: {                                                    // poll(fds, n, ms)
            i64 ms = (int)a[2];
            ret = doPoll(p, t, a[0], (int)a[1], ms < 0 ? ~0ull : monoUs() + (u64)ms * 1000, 0);
            return true;
        }
        case 271: {                                                  // ppoll(fds, n, ts, mask, size)
            u64 dl = deadlineFromTs(p, a[2], bad);
            ret = bad ? -E_FAULT : doPoll(p, t, a[0], (int)a[1], dl, a[3]);
            return true;
        }
        case 23: {                                                   // select(n, r, w, e, timeval)
            u64 dl = ~0ull;
            if (a[4]) { u64 tv[2]; if (!copyIn(p, tv, a[4], 16)) { ret = -E_FAULT; return true; } dl = monoUs() + tv[0] * 1000000 + tv[1]; }
            ret = doSelect(p, t, (int)a[0], a[1], a[2], a[3], dl, 0);
            return true;
        }
        case 270: {                                                  // pselect6(n, r, w, e, ts, {mask, size})
            u64 dl = deadlineFromTs(p, a[4], bad);
            ret = bad ? -E_FAULT : doSelect(p, t, (int)a[0], a[1], a[2], a[3], dl, a[5]);
            return true;
        }
        default: return false;
    }
}
}
