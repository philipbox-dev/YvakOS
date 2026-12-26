// ЫвакОС - System V IPC для программ Linux: общая память (shmget, shmat) и семафоры
// (semget, semop). Память лежит в том же объекте Shm, что и memfd.
#include "internal.hpp"
#include "../lib/string.h"

namespace yvak::lx {
namespace {
constexpr int IPC_CREAT = 01000, IPC_EXCL = 02000, IPC_NOWAIT = 04000;
constexpr int IPC_RMID = 0, IPC_SET = 1, IPC_STAT = 2;
constexpr int E_NOSPC = 28, E_2BIG = 7, E_FBIG = 27, E_IDRM = 43;
constexpr u64 MAX_SEG = 1ull << 30;

// Номер содержит место в таблице и поколение: старый номер не попадёт в новый объект.
constexpr int SLOTS = 256;
int slotOf(int id) { return id >= 0 ? id % SLOTS : -1; }

struct Seg { bool used = false, removed = false; int id = 0, key = 0, mode = 0, cpid = 0; u64 size = 0, ctime = 0; Shm* shm = nullptr; };
constexpr int MAX_SEMS = 64;
struct SemSet { bool used = false; int id = 0, key = 0, mode = 0, n = 0; u64 otime = 0, ctime = 0; u16 val[MAX_SEMS] = {}; int lastPid[MAX_SEMS] = {}; };
struct Undo { int pid = 0, id = 0; u16 num = 0; int adj = 0; };   // pid 0 - свободно
constexpr int MAX_UNDO = 256;

Lock g_lk;
Seg g_seg[SLOTS];
SemSet g_sem[SLOTS];
Undo g_undo[MAX_UNDO];
int g_generation = 0;

template <class T> T* byId(T* table, int id) {
    int s = slotOf(id);
    return s >= 0 && table[s].used && table[s].id == id ? &table[s] : nullptr;
}
template <class T> T* freeSlot(T* table) {
    for (int i = 0; i < SLOTS; ++i) {
        if (table[i].used) continue;
        table[i] = T{};
        table[i].used = true;
        g_generation = (g_generation + 1) % 100000;
        table[i].id = g_generation * SLOTS + i;
        return &table[i];
    }
    return nullptr;
}

// Общее начало struct shmid64_ds и semid64_ds: struct ipc64_perm, 48 байт.
void putPerm(u8* o, int key, int mode) {
    u32 m = (u32)mode;
    memcpy(o, &key, 4);
    memcpy(o + 20, &m, 4);
}

// ---- память ----
i64 shmGet(Proc* p, int key, u64 size, int flags) {
    if (size > MAX_SEG) return -E_INVAL;
    Shm* fresh = size ? shmNew((size + PAGE - 1) & ~(PAGE - 1)) : nullptr;
    i64 r = 0;
    {
        Guard g(g_lk);
        Seg* s = nullptr;
        if (key) for (Seg& x : g_seg) if (x.used && !x.removed && x.key == key) s = &x;
        if (s) r = (flags & IPC_CREAT) && (flags & IPC_EXCL) ? -E_EXIST : size > s->size ? -E_INVAL : s->id;
        else if (key && !(flags & IPC_CREAT)) r = -E_NOENT;
        else if (!size) r = -E_INVAL;
        else if (!fresh) r = -E_NOMEM;
        else if (!(s = freeSlot(g_seg))) r = -E_NOSPC;
        else {
            s->key = key; s->mode = flags & 0777; s->cpid = p->pid; s->size = size; s->ctime = nowUs() / 1000000;
            s->shm = fresh;
            fresh = nullptr;
            r = s->id;
        }
    }
    shmPut(fresh);
    return r;
}

// Помеченный к удалению сегмент живёт, пока его кто-то держит: ссылка таблицы последняя -
// отпускаем. Программы удаляют сегмент сразу после подключения, чтобы он не остался навсегда.
void reapRemoved() {
    for (;;) {
        Shm* drop = nullptr;
        {
            Guard g(g_lk);
            for (Seg& s : g_seg) if (s.used && s.removed && shmRefs(s.shm) == 1) { drop = s.shm; s = Seg{}; break; }
        }
        if (!drop) return;
        shmPut(drop);
    }
}

i64 shmAt(Proc* p, int id, u64 addr, int flags) {
    constexpr int SHM_RDONLY = 010000, SHM_RND = 020000, SHM_REMAP = 040000;
    Shm* shm;
    u64 len;
    {
        Guard g(g_lk);
        Seg* s = byId(g_seg, id);
        if (!s) return -E_INVAL;
        shm = s->shm;
        len = (s->size + PAGE - 1) & ~(PAGE - 1);
        shmRef(shm);
    }
    i64 r = -E_NOMEM;
    {
        MutexGuard g(p->mm->lk);
        if (flags & SHM_RND) addr &= ~(PAGE - 1);
        bool bad = addr && ((addr & (PAGE - 1)) || addr + len < addr || addr + len > USER_TOP);
        if (!bad && addr) {
            if (flags & SHM_REMAP) vmaRemove(p, addr, addr + len);
            else for (int i = 0; i < p->mm->nvma; ++i) if (p->mm->vma[i].start < addr + len && p->mm->vma[i].end > addr) bad = true;
        }
        if (bad) r = -E_INVAL;
        else {
            u64 at = addr ? addr : vmaPick(p, len);
            u8 prot = flags & SHM_RDONLY ? PR_READ : PR_READ | PR_WRITE;
            if (at && vmaAddShared(p, at, at + len, prot, shm, 0)) r = (i64)at;
        }
    }
    shmPut(shm);
    return r;
}

i64 shmDt(Proc* p, u64 addr) {
    {
        MutexGuard g(p->mm->lk);
        int i = vmaFind(p, addr);
        if (i < 0 || p->mm->vma[i].start != addr || !p->mm->vma[i].shm || p->mm->vma[i].shmOff) return -E_INVAL;
        Shm* shm = p->mm->vma[i].shm;
        bool ours = false;
        {
            Guard g2(g_lk);
            for (Seg& s : g_seg) if (s.used && s.shm == shm) ours = true;
        }
        if (!ours) return -E_INVAL;
        vmaRemove(p, addr, addr + ((shmSize(shm) + PAGE - 1) & ~(PAGE - 1)));
    }
    reapRemoved();
    return 0;
}

i64 shmCtl(Proc* p, int id, int cmd, u64 buf) {
    cmd &= 0xFF;
    if (cmd == IPC_RMID) {
        {
            Guard g(g_lk);
            Seg* s = byId(g_seg, id);
            if (!s) return -E_INVAL;
            s->removed = true;
            s->key = 0;
        }
        reapRemoved();
        return 0;
    }
    u8 o[112] = {};
    {
        Guard g(g_lk);
        Seg* s = byId(g_seg, id);
        if (!s) return -E_INVAL;
        if (cmd == IPC_SET) return 0;                   // пользователь у программ Linux один
        if (cmd != IPC_STAT) return -E_INVAL;
        constexpr int SHM_DEST = 01000;
        u64 attached = (u64)(shmRefs(s->shm) - 1);
        putPerm(o, s->key, s->mode | (s->removed ? SHM_DEST : 0));
        memcpy(o + 48, &s->size, 8); memcpy(o + 72, &s->ctime, 8);
        memcpy(o + 80, &s->cpid, 4); memcpy(o + 88, &attached, 8);
    }
    return copyOut(p, buf, o, sizeof(o)) ? 0 : -E_FAULT;
}

// ---- семафоры ----
i64 semGet(int key, int n, int flags) {
    if (n < 0 || n > MAX_SEMS) return -E_INVAL;
    Guard g(g_lk);
    if (key) for (SemSet& s : g_sem) {
        if (!s.used || s.key != key) continue;
        return (flags & IPC_CREAT) && (flags & IPC_EXCL) ? -E_EXIST : n > s.n ? -E_INVAL : s.id;
    }
    if (key && !(flags & IPC_CREAT)) return -E_NOENT;
    if (!n) return -E_INVAL;
    SemSet* s = freeSlot(g_sem);
    if (!s) return -E_NOSPC;
    s->key = key; s->n = n; s->mode = flags & 0777; s->ctime = nowUs() / 1000000;
    return s->id;
}

struct SemOp { u16 num; i16 op; i16 flags; };
constexpr int MAX_OPS = 32, SEM_UNDO = 010000, SEM_MAX = 32767;

Undo* undoFor(int pid, int id, u16 num) {
    Undo* empty = nullptr;
    for (Undo& u : g_undo) {
        if (u.pid == pid && u.id == id && u.num == num) return &u;
        if (!u.pid && !empty) empty = &u;
    }
    if (empty) *empty = { pid, id, num, 0 };
    return empty;
}

// Все операции разом или ни одной. 1 - надо ждать, 0 - сделано, меньше нуля - ошибка.
// Под g_lk.
int tryOps(Proc* p, SemSet& s, const SemOp* ops, int n, bool& nowait) {
    u16 next[MAX_SEMS];
    memcpy(next, s.val, sizeof(next));
    for (int i = 0; i < n; ++i) {
        const SemOp& o = ops[i];
        if (o.num >= s.n) return -E_FBIG;
        int v = next[o.num] + o.op;
        if (o.op ? v < 0 : next[o.num] != 0) { nowait = (o.flags & IPC_NOWAIT) != 0; return 1; }
        if (v > SEM_MAX) return -E_RANGE;
        next[o.num] = (u16)v;
    }
    for (int i = 0; i < n; ++i)
        if ((ops[i].flags & SEM_UNDO) && ops[i].op && !undoFor(p->pid, s.id, ops[i].num)) return -E_NOSPC;
    for (int i = 0; i < n; ++i) {
        s.lastPid[ops[i].num] = p->pid;
        if ((ops[i].flags & SEM_UNDO) && ops[i].op) undoFor(p->pid, s.id, ops[i].num)->adj -= ops[i].op;
    }
    memcpy(s.val, next, sizeof(next));
    s.otime = nowUs() / 1000000;
    return 0;
}

i64 semOp(Proc* p, Task* t, int id, u64 uops, u64 n, u64 utimeout) {
    if (!n) return -E_INVAL;
    if (n > MAX_OPS) return -E_2BIG;
    SemOp ops[MAX_OPS];
    if (!copyIn(p, ops, uops, n * sizeof(SemOp))) return -E_FAULT;
    u64 until = 0;
    if (utimeout) {
        i64 ts[2];
        if (!copyIn(p, ts, utimeout, 16)) return -E_FAULT;
        if (ts[0] < 0 || ts[1] < 0 || ts[1] >= 1000000000) return -E_INVAL;
        until = monoUs() + (u64)ts[0] * 1000000 + (u64)ts[1] / 1000;
    }
    bool waited = false;
    for (int spins = 0;;) {
        bool nowait = false;
        int r;
        {
            Guard g(g_lk);
            SemSet* s = byId(g_sem, id);
            if (!s) return waited ? -E_IDRM : -E_INVAL;
            r = tryOps(p, *s, ops, (int)n, nowait);
        }
        if (r < 0) return r;
        if (!r) { lxKick(); return 0; }
        if (nowait || (utimeout && monoUs() >= until)) return -E_AGAIN;
        waited = true;
        if (waitTick(t, spins)) return -E_INTR;
    }
}

void forgetUndo(int id, int num) {        // num < 0 - весь набор
    for (Undo& u : g_undo) if (u.pid && u.id == id && (num < 0 || u.num == num)) u = Undo{};
}

i64 semCtl(Proc* p, int id, int num, int cmd, u64 arg) {
    constexpr int GETPID = 11, GETVAL = 12, GETALL = 13, GETNCNT = 14, GETZCNT = 15, SETVAL = 16, SETALL = 17;
    cmd &= 0xFF;
    u16 all[MAX_SEMS] = {};
    u8 o[104] = {};
    u64 outLen = 0;
    const void* out = nullptr;
    if (cmd == SETALL) {
        int n;
        { Guard g(g_lk); SemSet* s = byId(g_sem, id); if (!s) return -E_INVAL; n = s->n; }
        if (!copyIn(p, all, arg, (u64)n * 2)) return -E_FAULT;
        for (int i = 0; i < n; ++i) if (all[i] > SEM_MAX) return -E_RANGE;
    }
    {
        Guard g(g_lk);
        SemSet* s = byId(g_sem, id);
        if (!s) return -E_INVAL;
        bool one = cmd == GETPID || cmd == GETVAL || cmd == GETNCNT || cmd == GETZCNT || cmd == SETVAL;
        if (one && (num < 0 || num >= s->n)) return -E_INVAL;
        switch (cmd) {
            case GETPID: return s->lastPid[num];
            case GETVAL: return s->val[num];
            case GETNCNT: case GETZCNT: return 0;
            case SETVAL:
                if ((int)arg < 0 || (int)arg > SEM_MAX) return -E_RANGE;
                s->val[num] = (u16)arg; s->lastPid[num] = p->pid;
                forgetUndo(id, num);
                break;
            case SETALL: memcpy(s->val, all, (u64)s->n * 2); forgetUndo(id, -1); break;
            case GETALL: memcpy(all, s->val, (u64)s->n * 2); out = all; outLen = (u64)s->n * 2; break;
            case IPC_STAT: {
                u64 n = (u64)s->n;
                putPerm(o, s->key, s->mode);
                memcpy(o + 48, &s->otime, 8); memcpy(o + 64, &s->ctime, 8); memcpy(o + 80, &n, 8);
                out = o; outLen = sizeof(o);
                break;
            }
            case IPC_SET: break;
            case IPC_RMID: forgetUndo(id, -1); *s = SemSet{}; break;
            default: return -E_INVAL;
        }
    }
    if (out) return copyOut(p, arg, out, outLen) ? 0 : -E_FAULT;
    lxKick();
    return 0;
}
}  // namespace

// Процесс ушёл: вернуть взятое с SEM_UNDO и убрать удалённые сегменты.
void sysvExit(Proc* p) {
    bool changed = false;
    {
        Guard g(g_lk);
        for (Undo& u : g_undo) {
            if (u.pid != p->pid) continue;
            if (SemSet* s = byId(g_sem, u.id)) {
                int v = s->val[u.num] + u.adj;
                s->val[u.num] = (u16)(v < 0 ? 0 : v > SEM_MAX ? SEM_MAX : v);
                changed = true;
            }
            u = Undo{};
        }
    }
    if (changed) lxKick();
}

bool sysvSyscall(Proc* p, Task* t, u64 nr, const u64* a, i64& ret) {
    switch (nr) {
        case 29: reapRemoved(); ret = shmGet(p, (int)a[0], a[1], (int)a[2]); return true;
        case 30: ret = shmAt(p, (int)a[0], a[1], (int)a[2]); return true;
        case 31: ret = shmCtl(p, (int)a[0], (int)a[1], a[2]); return true;
        case 67: ret = shmDt(p, a[0]); return true;
        case 64: ret = semGet((int)a[0], (int)a[1], (int)a[2]); return true;
        case 65: ret = semOp(p, t, (int)a[0], a[1], a[2], 0); return true;
        case 220: ret = semOp(p, t, (int)a[0], a[1], a[2], a[3]); return true;
        case 66: ret = semCtl(p, (int)a[0], (int)a[1], (int)a[2], a[3]); return true;
        default: return false;
    }
}
}
