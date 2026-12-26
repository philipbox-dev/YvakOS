// ЫвакОС - сигналы и futex для программ Linux.
// Сигнал с обработчиком доставляется при выходе в программу (после вызова, на таймере,
// при ошибке): на стек кладём кадр rt_sigframe, как ядро Linux (ucontext, siginfo,
// FPU через xsave со всеми включёнными частями, как fpstate у Linux: иначе обработчик
// сигнала портит верхние половины YMM прерванного кода, и Go падает в случайных местах),
// возврат - rt_sigreturn через sa_restorer из libc.
#include "internal.hpp"
#include "proc.hpp"
#include "sys.hpp"
#include "../sched/sched.hpp"
#include "../lib/string.h"
#include "../cpu/fpu.hpp"

namespace yvak::lx {
namespace {
// Корень семьи: ближайший предок, запущенный терминалом или столом (topLevel).
int familyOf(Proc* p) {
    constexpr int MAX_DEPTH = 64;
    for (int d = 0; p && d < MAX_DEPTH; ++d) {
        if (p->topLevel) return p->pid;
        p = procByPid(p->ppid);
    }
    return 0;
}

constexpr u64 SIG_IGN = 1;
constexpr u64 SA_ONSTACK = 0x08000000, SA_RESETHAND = 0x80000000, SA_NODEFER = 0x40000000;
constexpr int SIGKILL = 9, SIGSEGV = 11, SIGCHLD = 17, SIGCONT = 18, SIGSTOP = 19, SIGTSTP = 20,
              SIGTTIN = 21, SIGTTOU = 22, SIGURG = 23, SIGWINCH = 28;
constexpr u64 UNBLOCKABLE = (1ull << (SIGKILL - 1)) | (1ull << (SIGSTOP - 1));

// Кадр на стеке программы (смещения как в ядре Linux x86-64).
constexpr u64 UC_SIZE = 304, SI_SIZE = 128, FP_SIZE = 512;
// Расширенное состояние (struct _fpx_sw_bytes в конце области FXSAVE и метка после XSAVE).
constexpr u32 FP_XSTATE_MAGIC1 = 0x46505853, FP_XSTATE_MAGIC2 = 0x46505845;
constexpr u64 SW_BYTES = 464, XSAVE_HEADER = 512, XSAVE_HEADER_SIZE = 64, UC_FP_XSTATE = 1;
constexpr u32 XSTATE_MAX = 1024;      // x87 + SSE + AVX = 832 байта; больше - только FXSAVE

bool xsaveFrames() { return fpu::usesXsave() && fpu::xsaveSize() <= XSTATE_MAX; }
u64 fpFrameSize() { return xsaveFrames() ? fpu::xsaveSize() + 4 : FP_SIZE; }
constexpr u64 UC_MCTX = 40, UC_MASK = 296;
enum Mc { M_R8, M_R9, M_R10, M_R11, M_R12, M_R13, M_R14, M_R15, M_RDI, M_RSI, M_RBP, M_RBX, M_RDX, M_RAX,
          M_RCX, M_RSP, M_RIP, M_EFL, M_CSGSFS, M_ERR, M_TRAPNO, M_OLDMASK, M_CR2, M_FPSTATE };

bool defaultIgnored(int sig) {
    return sig == SIGCHLD || sig == SIGURG || sig == SIGWINCH || sig == SIGCONT ||
           sig == SIGSTOP || sig == SIGTSTP || sig == SIGTTIN || sig == SIGTTOU;   // остановок у нас нет
}

void killProc(Proc* p, int sig) {
    if (!p->exiting) { p->exitStatus = sig & 0x7F; p->exiting = true; }
    lxKickAll();
}

// Кадр обработчика сигнала sig на стеке задачи. false - стек испорчен.
bool buildFrame(Task* t, Registers* r, int sig, const SigAction& sa, int code, u64 addr) {
    Proc* p = t->proc;
    u64 sp = r->rsp - 128;                                    // красная зона
    if ((sa.flags & SA_ONSTACK) && t->altSize && !(r->rsp > t->altStack && r->rsp <= t->altStack + t->altSize))
        sp = t->altStack + t->altSize;
    const u64 fpSize = fpFrameSize();
    u64 fp = (sp - fpSize) & ~63ull;
    u64 frame = ((fp - 8 - UC_SIZE - SI_SIZE) & ~15ull) - 8;   // на входе rsp = 8 mod 16, как после call
    u64 uc = frame + 8, si = uc + UC_SIZE;
    if (!touch(p, frame, fp + fpSize - frame, true)) return false;
    // FPU программы сейчас в регистрах (код модуля lx их не трогает).
    const bool xs = xsaveFrames();
    if (xs) {
        // XSAVE не пишет XCOMP_BV и запасные байты заголовка, а XRSTOR требует там нули.
        u8 zero[XSAVE_HEADER_SIZE] = {};
        if (!copyOut(p, fp + XSAVE_HEADER, zero, sizeof zero)) return false;
        u64 mask = fpu::xsaveMask();
        asm volatile("xsave (%0)" :: "r"(fp), "a"((u32)mask), "d"((u32)(mask >> 32)) : "memory");
        u32 sw[12] = {};
        sw[0] = FP_XSTATE_MAGIC1;
        sw[1] = fpu::xsaveSize() + 4;                         // extended_size
        memcpy(&sw[2], &mask, 8);                             // xfeatures
        sw[4] = fpu::xsaveSize();                             // xstate_size
        u32 magic2 = FP_XSTATE_MAGIC2;
        if (!copyOut(p, fp + SW_BYTES, sw, sizeof sw) || !copyOut(p, fp + fpu::xsaveSize(), &magic2, 4)) return false;
    } else asm volatile("fxsave (%0)" :: "r"(fp) : "memory");
    u64 m[32] = {};
    m[M_R8] = r->r8; m[M_R9] = r->r9; m[M_R10] = r->r10; m[M_R11] = r->r11; m[M_R12] = r->r12;
    m[M_R13] = r->r13; m[M_R14] = r->r14; m[M_R15] = r->r15; m[M_RDI] = r->rdi; m[M_RSI] = r->rsi;
    m[M_RBP] = r->rbp; m[M_RBX] = r->rbx; m[M_RDX] = r->rdx; m[M_RAX] = r->rax; m[M_RCX] = r->rcx;
    m[M_RSP] = r->rsp; m[M_RIP] = r->rip; m[M_EFL] = r->rflags; m[M_CSGSFS] = (r->cs & 0xFFFF) | ((r->ss & 0xFFFF) << 48);
    m[M_ERR] = r->error_code; m[M_TRAPNO] = r->vector; m[M_CR2] = addr; m[M_FPSTATE] = fp;
    u8 ucb[UC_SIZE] = {};
    if (xs) { u64 flags = UC_FP_XSTATE; memcpy(ucb, &flags, 8); }
    u64 ss[3] = { t->altStack, t->altSize ? 0ull : 2ull, t->altSize };   // SS_DISABLE = 2
    memcpy(ucb + 16, ss, 24);
    memcpy(ucb + UC_MCTX, m, sizeof(m));
    u64 oldMask = t->hasRestore ? t->restoreMask : t->sigMask;
    t->hasRestore = false;
    memcpy(ucb + UC_MASK, &oldMask, 8);
    u8 sib[SI_SIZE] = {};
    int si3[3] = { sig, 0, code };
    memcpy(sib, si3, 12);
    if (sig == SIGSEGV || code > 0) memcpy(sib + 16, &addr, 8);
    if (!copyOut(p, frame, &sa.restorer, 8) || !copyOut(p, uc, ucb, UC_SIZE) || !copyOut(p, si, sib, SI_SIZE)) return false;
    t->sigMask = oldMask | sa.mask | ((sa.flags & SA_NODEFER) ? 0 : 1ull << (sig - 1));
    t->sigMask &= ~UNBLOCKABLE;
    if (sa.handler >= USER_TOP || frame >= USER_TOP) return false;
    r->rsp = frame;
    r->rip = sa.handler;
    r->rdi = (u64)sig; r->rsi = si; r->rdx = uc; r->rax = 0;
    r->rflags &= ~(1ull << 10);                               // DF
    return true;
}

// Вернуть FPU из кадра. Копия в ядре проверяется до XRSTOR: кривой заголовок дал бы #GP
// уже в ядре. Нет меток XSAVE - старый путь FXRSTOR (так кладут кадр и чужие libc).
void restoreFp(Proc* p, u64 at) {
    alignas(64) u8 x[XSTATE_MAX];
    if (!copyIn(p, x, at, FP_SIZE)) return;
    u32 mxcsr;
    memcpy(&mxcsr, x + 24, 4);
    if (mxcsr & 0xFFFF0000u) return;
    u32 magic1, ext, size, magic2 = 0;
    u64 features;
    memcpy(&magic1, x + SW_BYTES, 4);
    memcpy(&ext, x + SW_BYTES + 4, 4);
    memcpy(&features, x + SW_BYTES + 8, 8);
    memcpy(&size, x + SW_BYTES + 16, 4);
    const u64 mask = fpu::xsaveMask();
    bool xs = xsaveFrames() && magic1 == FP_XSTATE_MAGIC1 && size == fpu::xsaveSize() && ext == size + 4 &&
              copyIn(p, &magic2, at + size, 4) && magic2 == FP_XSTATE_MAGIC2 && copyIn(p, x, at, size);
    if (xs) {
        u64 bv, comp;
        memcpy(&bv, x + XSAVE_HEADER, 8);
        memcpy(&comp, x + XSAVE_HEADER + 8, 8);
        bool clean = !(bv & ~mask) && !comp;
        for (u64 i = XSAVE_HEADER + 16; i < XSAVE_HEADER + XSAVE_HEADER_SIZE && clean; ++i) clean = !x[i];
        memcpy(&mxcsr, x + 24, 4);
        if (clean && !(mxcsr & 0xFFFF0000u)) {
            u64 m = mask & (features | 3);
            asm volatile("xrstor (%0)" :: "r"(x), "a"((u32)m), "d"((u32)(m >> 32)) : "memory");
            return;
        }
    }
    asm volatile("fxrstor (%0)" :: "r"(x) : "memory");
}

i64 sigreturn(Task* t, Registers* r) {
    Proc* p = t->proc;
    u64 uc = r->rsp;                                          // ret в restorer снял pretcode
    u8 ucb[UC_SIZE];
    if (!copyIn(p, ucb, uc, UC_SIZE)) { killProc(p, SIGSEGV); return 0; }
    u64 m[32];
    memcpy(m, ucb + UC_MCTX, sizeof(m));
    r->r8 = m[M_R8]; r->r9 = m[M_R9]; r->r10 = m[M_R10]; r->r11 = m[M_R11]; r->r12 = m[M_R12];
    r->r13 = m[M_R13]; r->r14 = m[M_R14]; r->r15 = m[M_R15]; r->rdi = m[M_RDI]; r->rsi = m[M_RSI];
    r->rbp = m[M_RBP]; r->rbx = m[M_RBX]; r->rdx = m[M_RDX]; r->rax = m[M_RAX]; r->rcx = m[M_RCX];
    // Неканонический rip или rsp ломал iretq уже в кольце 0 (#GP при IF=0, паника).
    if (m[M_RIP] >= USER_TOP || m[M_RSP] >= USER_TOP) { killProc(p, SIGSEGV); return 0; }
    r->rsp = m[M_RSP]; r->rip = m[M_RIP];
    r->rflags = (m[M_EFL] & 0xCD5) | 0x202;                   // флаги программы, IF всегда
    u64 mask;
    memcpy(&mask, ucb + UC_MASK, 8);
    t->sigMask = mask & ~UNBLOCKABLE;
    if (m[M_FPSTATE]) restoreFp(p, m[M_FPSTATE]);
    return (i64)r->rax;
}

// ---- futex ----
struct Waiter { Mm* mm; u64 addr; u32 bitset; volatile bool woken; bool used; int thread; };
constexpr int MAX_WAITERS = 512;
Waiter g_w[MAX_WAITERS];
Lock g_wLk;

void wakeWaiter(Waiter& w) { w.woken = true; sched::wake(w.thread); }

// Ждать именно своего futex. Раньше каждое пробуждение и каждая запись в канал поднимали
// все спящие потоки всех программ (у браузера их шесть десятков), и те засыпали снова.
// Срок в 20 мс (после секунды ожидания 100) - страховка: сигналы и выход будят
// отдельно (lxKickAll).
bool futexNap(Task* t, int& spins, volatile bool& woken, u64 leftUs) {
    constexpr int SPINS = 16, LONG_SPINS = 64;
    const u64 MAX_NAP_MS = spins < LONG_SPINS ? 20 : 100;
    if (!t || ++spins < SPINS) return waitTick(t, spins);
    checkAlarm(t->proc);
    if (interrupted(t)) return true;
    u64 ms = leftUs / 1000 < MAX_NAP_MS ? leftUs / 1000 : MAX_NAP_MS;
    t->futexSleep = true;
    sched::napUnless(woken, ms ? (u32)ms : 1);
    t->futexSleep = false;
    return false;
}

i64 futexWait(Proc* p, Task* t, u64 addr, u32 val, u64 deadline, u32 bitset) {
    if (addr & 3) return -E_INVAL;
    int slot = -1;
    {
        Guard g(g_wLk);
        u32 cur;
        if (!copyIn(p, &cur, addr, 4)) return -E_FAULT;
        if (cur != val) return -E_AGAIN;
        for (int i = 0; i < MAX_WAITERS; ++i) if (!g_w[i].used) { slot = i; break; }
        if (slot < 0) return -E_NOMEM;
        g_w[slot] = Waiter{ p->mm, addr, bitset, false, true, t ? t->kthread : -1 };
    }
    int spins = 0;
    i64 r = 0;
    for (;;) {
        if (g_w[slot].woken) break;
        u64 now = deadline != ~0ull ? monoUs() : 0;
        if (deadline != ~0ull && now >= deadline) { r = -E_TIMEDOUT; break; }
        if (futexNap(t, spins, g_w[slot].woken, deadline == ~0ull ? ~0ull : deadline - now)) { r = -E_INTR; break; }
    }
    Guard g(g_wLk);
    if (g_w[slot].woken) r = 0;
    g_w[slot].used = false;
    return r;
}

i64 futexRequeue(Mm* mm, u64 from, u64 to, int nwake, int nmove) {
    Guard g(g_wLk);
    i64 done = 0;
    for (Waiter& w : g_w) {
        if (!w.used || w.woken || w.mm != mm || w.addr != from) continue;
        if (nwake > 0) { wakeWaiter(w); --nwake; ++done; }
        else if (nmove > 0) { w.addr = to; --nmove; ++done; }
    }
    return done;
}

// PI-futex (pthread с PTHREAD_PRIO_INHERIT - так делает JUCE): в слове номер хозяина и
// бит "есть ждущие". Наследования приоритета нет, это просто честный мьютекс в ядре.
constexpr u32 FUTEX_WAITERS = 0x80000000u, FUTEX_OWNER_DIED = 0x40000000u, FUTEX_TID_MASK = 0x3fffffffu;

int waitersOn(Mm* mm, u64 addr) {
    int n = 0;
    for (const Waiter& w : g_w) if (w.used && !w.woken && w.mm == mm && w.addr == addr) ++n;
    return n;
}

i64 futexLockPi(Proc* p, Task* t, u64 addr, u64 deadline, bool tryOnly) {
    if (addr & 3) return -E_INVAL;
    u32 me = (u32)t->tid;
    for (;;) {
        int slot = -1;
        {
            Guard g(g_wLk);
            u32 cur;
            if (!copyIn(p, &cur, addr, 4)) return -E_FAULT;
            u32 owner = cur & FUTEX_TID_MASK;
            if (owner == me) return -E_DEADLK;
            if (!owner || !taskByTid((int)owner)) {           // свободен или хозяин умер
                u32 nv = me | (waitersOn(p->mm, addr) ? FUTEX_WAITERS : 0) | (owner ? FUTEX_OWNER_DIED : 0);
                return copyOut(p, addr, &nv, 4) ? 0 : -E_FAULT;
            }
            if (tryOnly) return -E_AGAIN;
            u32 nv = cur | FUTEX_WAITERS;                      // хозяин отпустит через ядро
            if (nv != cur && !copyOut(p, addr, &nv, 4)) return -E_FAULT;
            for (int i = 0; i < MAX_WAITERS; ++i) if (!g_w[i].used) { slot = i; break; }
            if (slot < 0) return -E_NOMEM;
            g_w[slot] = Waiter{ p->mm, addr, ~0u, false, true, t->kthread };
        }
        // Сигнал PI-ожидание не прерывает: glibc считает любой возврат, кроме ESRCH и
        // EDEADLK, взятым мьютексом.
        int spins = 0;
        bool timedOut = false;
        while (!g_w[slot].woken && !p->exiting) {
            if (deadline != ~0ull && monoUs() >= deadline) { timedOut = true; break; }
            waitTick(interrupted(t) ? nullptr : t, spins);
        }
        bool woken;
        { Guard g(g_wLk); woken = g_w[slot].woken; g_w[slot].used = false; }
        if (p->exiting) return -E_INTR;
        if (timedOut && !woken) return -E_TIMEDOUT;
    }
}

i64 futexUnlockPi(Proc* p, Task* t, u64 addr) {
    Guard g(g_wLk);
    u32 cur;
    if (!copyIn(p, &cur, addr, 4)) return -E_FAULT;
    if ((cur & FUTEX_TID_MASK) != (u32)t->tid) return -E_PERM;
    u32 nv = 0;
    if (!copyOut(p, addr, &nv, 4)) return -E_FAULT;
    // Будим всех: кто не успеет взять, снова поставит бит ждущих.
    for (Waiter& w : g_w)
        if (w.used && !w.woken && w.mm == p->mm && w.addr == addr) wakeWaiter(w);
    return 0;
}

// FUTEX_WAKE_OP: *uaddr2 = op(*uaddr2, oparg), будим на uaddr, и на uaddr2 - если старое сошлось.
i64 futexWakeOp(Proc* p, u64 a1, u64 a2, int n1, int n2, u32 enc) {
    u32 op = (enc >> 28) & 7, cmp = (enc >> 24) & 15;
    i32 oparg = (i32)(enc << 8) >> 20, cmparg = (i32)(enc << 20) >> 20;
    if (enc & (8u << 28)) oparg = 1 << (oparg & 31);
    i32 old;
    {
        Guard g(g_wLk);
        if (!copyIn(p, &old, a2, 4)) return -E_FAULT;
        i32 nv = op == 0 ? oparg : op == 1 ? old + oparg : op == 2 ? old | oparg : op == 3 ? (old & ~oparg) : old ^ oparg;
        if (!copyOut(p, a2, &nv, 4)) return -E_FAULT;
    }
    i64 r = futexWake(p->mm, a1, n1, ~0u);
    bool hit = cmp == 0 ? old == cmparg : cmp == 1 ? old != cmparg : cmp == 2 ? old < cmparg :
               cmp == 3 ? old <= cmparg : cmp == 4 ? old > cmparg : old >= cmparg;
    if (hit) r += futexWake(p->mm, a2, n2, ~0u);
    return r;
}
}  // namespace

i64 futexWake(Mm* mm, u64 addr, int n, u32 bitset) {
    Guard g(g_wLk);
    i64 done = 0;
    for (Waiter& w : g_w) {
        if (done >= n) break;
        if (w.used && !w.woken && w.mm == mm && w.addr == addr && (w.bitset & bitset)) { wakeWaiter(w); ++done; }
    }
    return done;
}

i64 futexCall(Proc* p, Task* t, const u64* a) {
    int op = (int)a[1] & 0x7F;
    bool realtime = (a[1] & 256) != 0;
    u64 deadline = ~0ull;
    if ((op == 0 || op == 9 || op == 6 || op == 13) && a[3]) {
        u64 ts[2];
        if (!copyIn(p, ts, a[3], 16)) return -E_FAULT;
        u64 us = ts[0] * 1000000 + ts[1] / 1000;
        if (op == 0) deadline = monoUs() + us;                // FUTEX_WAIT: относительно
        else if (op == 6 || realtime) deadline = monoUs() + (us > nowUs() ? us - nowUs() : 0);   // LOCK_PI: по часам
        else deadline = us;
    }
    switch (op) {
        case 0: return futexWait(p, t, a[0], (u32)a[2], deadline, ~0u);
        case 9: return a[5] ? futexWait(p, t, a[0], (u32)a[2], deadline, (u32)a[5]) : -E_INVAL;
        case 1: return futexWake(p->mm, a[0], (int)a[2], ~0u);
        case 10: return futexWake(p->mm, a[0], (int)a[2], (u32)a[5]);
        case 3: return futexRequeue(p->mm, a[0], a[4], (int)a[2], (int)a[3]);
        case 4: {
            u32 cur;
            if (!copyIn(p, &cur, a[0], 4)) return -E_FAULT;
            if (cur != (u32)a[5]) return -E_AGAIN;
            return futexRequeue(p->mm, a[0], a[4], (int)a[2], (int)a[3]);
        }
        case 5: return futexWakeOp(p, a[0], a[4], (int)a[2], (int)a[3], (u32)a[5]);
        case 6: case 13: return futexLockPi(p, t, a[0], deadline, false);
        case 7: return futexUnlockPi(p, t, a[0]);
        case 8: return futexLockPi(p, t, a[0], deadline, true);
        default: return -E_NOSYS;   // requeue_pi и прочее - когда понадобится
    }
}

void sendSignal(Proc* p, Task* t, int sig) {
    if (sig <= 0 || sig >= NSIG || !p || p->state != PS_LIVE) return;
    if (sig == SIGKILL) { killProc(p, sig); return; }
    const SigAction& sa = p->sig[sig];
    if (sa.handler == SIG_IGN) return;
    if (!sa.handler) {
        if (!defaultIgnored(sig)) killProc(p, sig);
        return;
    }
    if (!t) t = pickTask(p, sig);
    if (t) __atomic_or_fetch(&t->sigPending, 1ull << (sig - 1), __ATOMIC_ACQ_REL);
    lxKickAll();
}

bool interrupted(Task* t) {
    Task* ex = t->proc->execBy;
    return t->proc->exiting || (ex && ex != t) || (t->sigPending & ~t->sigMask);
}

void deliverSignals(Task* t, Registers* r) {
    Proc* p = t->proc;
    if (p->exiting) { exitTask(t, r); return; }
    if (p->execBy && p->execBy != t) { exitTask(t, r); return; }
    u64 ready = t->sigPending & ~t->sigMask;
    if (!ready) { if (t->hasRestore) { t->sigMask = t->restoreMask; t->hasRestore = false; } return; }
    int sig = __builtin_ctzll(ready) + 1;
    __atomic_and_fetch(&t->sigPending, ~(1ull << (sig - 1)), __ATOMIC_ACQ_REL);
    SigAction sa = p->sig[sig];
    if (sa.handler == SIG_IGN) return;
    if (!sa.handler) { if (!defaultIgnored(sig)) { killProc(p, sig); exitTask(t, r); } return; }
    if (sa.flags & SA_RESETHAND) p->sig[sig] = SigAction{};
    if (!buildFrame(t, r, sig, sa, 0, 0)) { killProc(p, SIGSEGV); exitTask(t, r); }
}

void faultSignal(Task* t, Registers* r, int sig, u64 addr) {
    Proc* p = t->proc;
    SigAction sa = p->sig[sig];
    bool blocked = (t->sigMask >> (sig - 1)) & 1;
    if (sa.handler > SIG_IGN && !blocked && buildFrame(t, r, sig, sa, 1, addr)) return;
    killProc(p, sig);
    exitTask(t, r);
}

bool signalSyscall(Proc* p, Task* t, Registers* r, u64 nr, const u64* a, i64& ret, bool& noReturn) {
    switch (nr) {
        case 13: {                                                     // rt_sigaction(sig, act, oact, size)
            int sig = (int)a[0];
            if (sig <= 0 || sig >= NSIG) { ret = -E_INVAL; return true; }
            if (a[2] && !copyOut(p, a[2], &p->sig[sig], 32)) { ret = -E_FAULT; return true; }
            if (a[1]) {
                if (sig == SIGKILL || sig == SIGSTOP) { ret = -E_INVAL; return true; }
                SigAction sa;
                if (!copyIn(p, &sa, a[1], 32)) { ret = -E_FAULT; return true; }
                p->sig[sig] = sa;
            }
            ret = 0;
            return true;
        }
        case 14: {                                                     // rt_sigprocmask(how, set, old, size)
            u64 old = t->sigMask;
            if (a[1]) {
                u64 s;
                if (!copyIn(p, &s, a[1], 8)) { ret = -E_FAULT; return true; }
                if (a[0] == 0) t->sigMask |= s;
                else if (a[0] == 1) t->sigMask &= ~s;
                else if (a[0] == 2) t->sigMask = s;
                else { ret = -E_INVAL; return true; }
                t->sigMask &= ~UNBLOCKABLE;
            }
            ret = a[2] && !copyOut(p, a[2], &old, 8) ? -E_FAULT : 0;
            return true;
        }
        case 15: ret = sigreturn(t, r); noReturn = true; return true;
        case 127: { u64 v = t->sigPending; ret = copyOut(p, a[0], &v, 8) ? 0 : -E_FAULT; return true; }   // rt_sigpending
        case 130: {                                                    // rt_sigsuspend(mask, size)
            u64 m;
            if (!copyIn(p, &m, a[0], 8)) { ret = -E_FAULT; return true; }
            t->restoreMask = t->sigMask; t->hasRestore = true;
            t->sigMask = m & ~UNBLOCKABLE;
            int spins = 0;
            while (!waitTick(t, spins)) {}
            ret = -E_INTR;
            return true;
        }
        case 34: { int spins = 0; while (!waitTick(t, spins)) {} ret = -E_INTR; return true; }   // pause
        case 131: {                                                    // sigaltstack(ss, old)
            u64 old[3] = { t->altStack, t->altSize ? 0ull : 2ull, t->altSize };
            if (a[1] && !copyOut(p, a[1], old, 24)) { ret = -E_FAULT; return true; }
            if (a[0]) {
                u64 ss[3];
                if (!copyIn(p, ss, a[0], 24)) { ret = -E_FAULT; return true; }
                if (ss[1] & 2) { t->altStack = t->altSize = 0; }
                else { t->altStack = ss[0]; t->altSize = ss[2]; }
            }
            ret = 0;
            return true;
        }
        case 62: {                                                     // kill(pid, sig)
            int pid = (int)a[0], sig = (int)a[1];
            if (sig < 0 || sig >= NSIG) { ret = -E_INVAL; return true; }
            if (pid > 0) {
                Proc* q = procByPid(pid);
                if (!q || q->state != PS_LIVE) { ret = -E_SRCH; return true; }
                if (sig) sendSignal(q, nullptr, sig);
                ret = 0;
                return true;
            }
            int group = pid == 0 ? p->pgid : -pid;
            // kill(-1) бьёт только по своей семье (потомки той же программы верхнего уровня):
            // иначе любая программа, хоть процесс страницы браузера, гасила все остальные.
            struct Ctx { int group, sig, self, n, family; bool all; } c{ group, sig, p->pid, 0, familyOf(p), pid == -1 };
            forEachProc([](Proc* q, void* v) {
                Ctx& c = *static_cast<Ctx*>(v);
                if (q->state != PS_LIVE || (c.all ? q->pid == c.self : q->pgid != c.group)) return;
                if (c.all && familyOf(q) != c.family) return;
                if (c.sig) sendSignal(q, nullptr, c.sig);
                ++c.n;
            }, &c);
            ret = c.n ? 0 : -E_SRCH;
            return true;
        }
        case 200: case 234: {                                          // tkill(tid, sig), tgkill(tgid, tid, sig)
            int tid = (int)(nr == 200 ? a[0] : a[1]), sig = (int)(nr == 200 ? a[1] : a[2]);
            if (sig == 6 && tid == t->tid) stackTrace(p, r->rsp, "abort");
            Task* q = taskByTid(tid);
            if (!q) { ret = -E_SRCH; return true; }
            if (sig) sendSignal(q->proc, q, sig);
            ret = 0;
            return true;
        }
        case 202: ret = futexCall(p, t, a); return true;
        default: return false;
    }
}
}
