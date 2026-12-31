// ЫвакОС - процессы и задачи Linux: исполнители (потоки ядра), clone/fork/vfork,
// execve, выход и wait4.
#include "lx.hpp"
#include "internal.hpp"
#include "../fs/linuxpack.hpp"
#include "sys.hpp"
#include "proc.hpp"
#include "path.hpp"
#include "../drivers/rtc.hpp"
#include "../cpu/gdt.hpp"
#include "../framebuffer.hpp"
#include "../fs/ramfs.hpp"
#include "../mem/heap.hpp"
#include "../mem/vmm.hpp"
#include "../sched/sched.hpp"
#include "../cpu/smp.hpp"
#include "../lib/klog.hpp"
#include "../lib/string.h"
#include "../lib/new.hpp"

extern "C" void lx_enter_frame(yvak::interrupts::Registers* f);

namespace yvak::lx {
Lock g_procLk;

namespace {
// Пределы с запасом: при 256 задачах WebKit с VK Видео и VPN не мог завести поток и
// падал (abort в WTF на неудачном pthread_create).
constexpr int MAX_PROC = 128;
constexpr int MAX_TASK = 1024;
constexpr int MAX_K = 1024;
constexpr u64 RUNNER_STACK = 64 * 1024;
constexpr int SIGCHLD = 17;
constexpr int WNOHANG = 1;
constexpr u64 ARG_CAP = 128 * 1024;
constexpr int MAX_ARGS = 512;
constexpr int SHEBANG_DEPTH = 4;

Proc* g_proc[MAX_PROC];
Task* g_task[MAX_TASK];
Task* g_byK[MAX_K];             // поток ядра -> задача, которую он исполняет
bool  g_runBusy[MAX_K];
int   g_runners[MAX_K];
int   g_nrunners = 0;
int   g_nextPid = 100;
Mutex g_execLk;                 // exec и запуск: общие буферы аргументов

void scopy(char* d, const char* s, int cap) { int i = 0; if (s) for (; s[i] && i < cap - 1; ++i) d[i] = s[i]; d[i] = 0; }

template <class T> T* make() {
    void* m = heap::kmalloc(sizeof(T));
    return m ? new (m) T() : nullptr;
}

Proc* allocProc() {
    Guard g(g_procLk);
    for (Proc*& p : g_proc) {
        if (!p) { p = make<Proc>(); if (!p) return nullptr; }
        if (p->state == PS_FREE) {
            p->~Proc();
            new (p) Proc();
            p->state = PS_LIVE;
            p->pid = g_nextPid++;
            return p;
        }
    }
    return nullptr;
}

Task* allocTask(Proc* p, int tid) {
    Guard g(g_procLk);
    for (Task*& t : g_task) {
        if (!t) { t = make<Task>(); if (!t) return nullptr; }
        if (t->state == TS_FREE) {
            t->~Task();
            new (t) Task();
            t->proc = p;
            t->tid = tid ? tid : g_nextPid++;
            t->state = TS_READY;      // исполнитель ещё не назначен: startTask
            t->kthread = -1;
            ++p->nthreads;
            return t;
        }
    }
    return nullptr;
}

void freeProc(Proc* p) {
    if (p->tty && __atomic_sub_fetch(&p->tty->refs, 1, __ATOMIC_ACQ_REL) == 0) heap::kfree(p->tty);
    p->tty = nullptr;
    p->state = PS_FREE;
}

// Процесс без задач: память и файлы отдаём, родителю - SIGCHLD, ждём wait4.
void procExit(Proc* p) {
    if (p->exitStatus) {
        int st = p->exitStatus;
        if (st & 0x7F) klog::f("lx: %s (pid %d) снят сигналом %d\n", p->name, p->pid, st & 0x7F);
        else klog::f("lx: %s (pid %d) вышел с кодом %d\n", p->name, p->pid, (st >> 8) & 0xFF);
    }
    sysvExit(p);
    {
        // /proc читает память чужого процесса под этим же замком.
        Mm* mm;
        { Guard g(g_procLk); mm = p->mm; p->mm = nullptr; }
        mmPut(mm);
    }
    {
        FdTable* fds;
        { Guard g(g_procLk); fds = p->fds; p->fds = nullptr; }
        fdsPut(fds);
    }
    p->vforkWait = false;
    Proc* parent = nullptr;
    {
        Guard g(g_procLk);
        for (Proc* c : g_proc)
            if (c && c->state != PS_FREE && c->ppid == p->pid) {
                c->ppid = 0;                                   // сирот прибирает ядро
                if (c->state == PS_ZOMBIE && !c->topLevel) freeProc(c);
            }
        p->state = PS_ZOMBIE;
        if (p->ppid) for (Proc* q : g_proc) if (q && q->state == PS_LIVE && q->pid == p->ppid) parent = q;
        if (!parent && !p->topLevel) freeProc(p);
    }
    if (parent) sendSignal(parent, nullptr, SIGCHLD);
    lxKick();
}

// Задача ушла: снимаем её с исполнителя (идёт в потоке ядра, прерывания включены).
void exitTaskNow(Task* t) {
    Proc* p = t->proc;
    int k = t->kthread;
    if (t->clearTid && p->mm) {
        u32 z = 0;
        if (copyOut(p, t->clearTid, &z, 4)) futexWake(p->mm, t->clearTid, 1, ~0u);
    }
    sched::setCr3(k, 0);
    vmm::loadSpace(0);
    sched::setFsBase(0);
    bool last;
    {
        Guard g(g_procLk);
        if (k >= 0 && k < MAX_K) { g_byK[k] = nullptr; g_runBusy[k] = false; }
        t->state = TS_FREE;
        last = --p->nthreads == 0;
    }
    if (last) procExit(p);
}

[[noreturn]] void runnerLoop();

// Сюда уходит поток задачи, которая закончилась: уборка в обычном контексте потока.
[[noreturn]] void taskExitTrampoline() {
    int me = sched::current();
    if (me >= 0 && me < MAX_K && g_byK[me]) exitTaskNow(g_byK[me]);
    runnerLoop();
}

constexpr u32 RUNNER_NAP_MS = 1000;      // страховка: будит startTask
volatile bool g_runKick[MAX_K] = {};     // исполнителю назначили задачу

[[noreturn]] void runnerLoop() {
    for (;;) {
        int me = sched::current();
        Task* t = nullptr;
        g_runKick[me] = false;
        __atomic_thread_fence(__ATOMIC_SEQ_CST);
        {
            Guard g(g_procLk);
            for (Task* q : g_task) if (q && q->state == TS_READY && q->kthread == me) { t = q; break; }
            if (t) {
                t->state = TS_RUN; g_byK[me] = t;
                sched::ThreadInfo ti{};
                if (sched::info(me, &ti)) t->startTicks = ti.ticks;
            }
        }
        if (t) {
            Mm* mm = t->proc->mm;
            sched::setCr3(me, mm->cr3);
            vmm::loadSpace(mm->cr3);
            sched::setFsBase(t->fsBase);
            sched::setGsBase(t->gsBase);
            Registers f = t->frame;
            lx_enter_frame(&f);
        }
        // Свободный исполнитель спит до startTask. Раньше он просыпался каждые 2 мс, а после
        // браузера их остаётся больше сотни, и процессор грелся до самой перезагрузки.
        sched::napUnless(g_runKick[me], RUNNER_NAP_MS);
    }
}

void startTask(Task* t) {
    int k = -1;
    {
        Guard g(g_procLk);
        for (int i = 0; i < g_nrunners && k < 0; ++i) if (!g_runBusy[g_runners[i]]) k = g_runners[i];
        if (k >= 0) g_runBusy[k] = true;
    }
    if (k < 0) {
        k = sched::create(runnerLoop, RUNNER_STACK);
        if (k < 0 || k >= MAX_K) {
            klog::f("lx: нет потока ядра под задачу %d\n", t->tid);
            Guard g(g_procLk);
            t->state = TS_FREE;
            --t->proc->nthreads;
            return;
        }
        sched::setName(k, "Linux");
        Guard g(g_procLk);
        g_runners[g_nrunners++] = k;
        g_runBusy[k] = true;
    }
    sched::setCpuMask(k, lxCpuMask());
    t->kthread = k;    // runnerLoop ждёт TS_READY с нашим kthread
    __atomic_thread_fence(__ATOMIC_SEQ_CST);
    g_runKick[k] = true;
    sched::wake(k);
}

Registers userFrame(u64 rip, u64 rsp) {
    Registers f;
    memset(&f, 0, sizeof(f));
    f.rip = rip; f.rsp = rsp;
    f.cs = gdt::USER_CODE | 3; f.ss = gdt::USER_DATA | 3;
    f.rflags = 0x202;
    return f;
}

// ---- аргументы exec: строки программы в буфер ядра ----
struct Args {
    char* buf = nullptr;
    u64 used = 0;
    const char* v[MAX_ARGS];
    int n = 0;
    bool add(const char* s) {
        u64 l = strlen(s) + 1;
        if (n >= MAX_ARGS || used + l > ARG_CAP) return false;
        memcpy(buf + used, s, l);
        v[n++] = buf + used;
        used += l;
        return true;
    }
};

i64 readVec(Proc* p, u64 uvec, Args& out) {
    if (!uvec) return 0;
    char tmp[4096];
    for (int i = 0;; ++i) {
        u64 ptr;
        if (!copyIn(p, &ptr, uvec + (u64)i * 8, 8)) return -E_FAULT;
        if (!ptr) return 0;
        if (strIn(p, tmp, ptr, sizeof(tmp)) < 0) return -E_FAULT;
        if (!out.add(tmp)) return -7;   // E2BIG
    }
}

void baseName(const char* path, char* out, int cap) {
    const char* b = path;
    for (const char* s = path; *s; ++s) if (*s == '/' && s[1]) b = s + 1;
    scopy(out, b, cap);
}

// "#!/bin/sh -e": интерпретатор и необязательный аргумент.
bool shebang(const char* d, u64 n, char* interp, char* arg) {
    if (n < 3 || d[0] != '#' || d[1] != '!') return false;
    u64 i = 2;
    while (i < n && (d[i] == ' ' || d[i] == '\t')) ++i;
    int k = 0;
    while (i < n && d[i] != ' ' && d[i] != '\t' && d[i] != '\n' && k < PATH_CAP - 1) interp[k++] = d[i++];
    interp[k] = 0;
    while (i < n && (d[i] == ' ' || d[i] == '\t')) ++i;
    k = 0;
    while (i < n && d[i] != '\n' && d[i] != '\r' && k < PATH_CAP - 1) arg[k++] = d[i++];
    while (k > 0 && (arg[k - 1] == ' ' || arg[k - 1] == '\t')) --k;
    arg[k] = 0;
    return interp[0] != 0;
}
}  // namespace

// Загрузить программу lp в новую память процесса. При успехе старая память отпущена,
// p->mm - новая (но ещё не загружена в CR3). Ошибка - отрицательный errno, err - причина.
i64 execInto(Proc* p, const char* lpIn, int argc, const char* const* argv, int envc,
             const char* const* envp, u64& entry, u64& sp, char* err, int errCap) {
    MutexGuard g(g_execLk);
    static char argBuf[ARG_CAP];
    static Args args;
    args.buf = argBuf; args.used = 0; args.n = 0;
    for (int i = 0; i < argc; ++i) if (!args.add(argv[i])) return -7;
    char lp[PATH_CAP];
    scopy(lp, lpIn, PATH_CAP);
    for (int depth = 0;; ++depth) {
        char real[PATH_CAP];
        fs::Node* n = static_cast<fs::Node*>(lookupLinux(p, lp, true, real));
        if (!n) { scopy(err, "файл не найден", errCap); return -E_NOENT; }
        if (n->isDir) { scopy(err, "это папка", errCap); return -E_ACCES; }
        struct Hold { Shm* s; ~Hold() { shmPut(s); } } file{ fileCache(n, real) };
        char head[2 * PATH_CAP];
        i64 headLen = file.s ? shmCopy(file.s, 0, head, sizeof(head)) : -1;
        if (headLen <= 0) { scopy(err, "не прочитать файл", errCap); return -E_IO; }
        char interp[PATH_CAP], iarg[PATH_CAP];
        if (shebang(head, (u64)headLen, interp, iarg)) {
            if (depth >= SHEBANG_DEPTH) { scopy(err, "слишком много #!", errCap); return -E_LOOP; }
            // argv: интерпретатор [аргумент] путь_скрипта argv[1..]
            static const char* nv[MAX_ARGS];
            int k = 0;
            nv[k++] = interp;
            if (iarg[0]) nv[k++] = iarg;
            nv[k++] = lp;
            for (int i = 1; i < args.n && k < MAX_ARGS; ++i) nv[k++] = args.v[i];
            static char tmpBuf[ARG_CAP];
            Args na; na.buf = tmpBuf;
            for (int i = 0; i < k; ++i) if (!na.add(nv[i])) return -7;
            memcpy(argBuf, tmpBuf, na.used);
            args.used = na.used; args.n = na.n;
            for (int i = 0; i < na.n; ++i) args.v[i] = argBuf + (na.v[i] - tmpBuf);
            scopy(lp, interp, PATH_CAP);
            continue;
        }
        Mm* fresh = mmNew();
        if (!fresh) { scopy(err, "нет памяти", errCap); return -E_NOMEM; }
        Mm* old = p->mm;
        char oldExe[PATH_CAP];
        scopy(oldExe, p->exe, PATH_CAP);
        p->mm = fresh;
        scopy(p->exe, real, PATH_CAP);
        if (!loadElf(p, file.s, args.n, args.v, envc, envp, entry, sp, err, errCap)) {
            p->mm = old;
            scopy(p->exe, oldExe, PATH_CAP);
            mmPut(fresh);
            return -E_NOEXEC;
        }
        mmPut(old);
        baseName(real, p->name, sizeof(p->name));
        klog::f("lx: pid %d - exec %s\n", p->pid, real);
        return 0;
    }
}

Task* currentTask() {
    int k = sched::current();
    return k >= 0 && k < MAX_K ? g_byK[k] : nullptr;
}
Proc* current() { Task* t = currentTask(); return t ? t->proc : nullptr; }

Proc* procByPid(int pid) {
    for (Proc* p : g_proc) if (p && p->state != PS_FREE && p->pid == pid) return p;
    return nullptr;
}
Task* taskByTid(int tid) {
    for (Task* t : g_task) if (t && t->state != TS_FREE && t->tid == tid) return t;
    return nullptr;
}
Task* mainTask(Proc* p) {
    Task* any = nullptr;
    for (Task* t : g_task) if (t && t->state != TS_FREE && t->proc == p) { if (t->tid == p->pid) return t; any = t; }
    return any;
}
Task* pickTask(Proc* p, int sig) {
    Task* main = mainTask(p);
    if (!main || !(main->sigMask & (1ull << (sig - 1)))) return main;
    for (Task* t : g_task) if (t && t->state != TS_FREE && t->proc == p && !(t->sigMask & (1ull << (sig - 1)))) return t;
    return main;
}
void setLaunchTag(int pid, u32 tag) {
    Guard g(g_procLk);
    if (Proc* p = procByPid(pid)) p->launchTag = tag;
}

bool launchTagAlive(u32 tag) {
    if (!tag) return false;
    Guard g(g_procLk);
    for (Proc* p : g_proc) if (p && p->state == PS_LIVE && p->launchTag == tag) return true;
    return false;
}

int listTasks(char* out, int cap) {
    int n = 0;
    auto add = [&](const char* s) { while (*s && n < cap - 1) out[n++] = *s++; };
    auto num = [&](u64 v) { char t[24]; int k = 0; do { t[k++] = (char)('0' + v % 10); v /= 10; } while (v); while (k && n < cap - 1) out[n++] = t[--k]; };
    Guard g(g_procLk);
    for (Task* t : g_task) {
        if (!t || t->state == TS_FREE) continue;
        num((u64)t->proc->pid); add(" "); num((u64)t->tid); add(" "); add(t->proc->name);
        add(t->inCall ? "  ждёт в вызове " : "  работает, последний вызов "); num(t->lastNr);
        add(", вызовов "); num(t->calls);
        if (t->inCall && (t->lastNr == 7 || t->lastNr == 271)) { add(" ["); add(t->dbg); add("]"); }
        add("\n");
    }
    out[n] = 0;
    return n;
}

// Главные потоки, застрявшие в futex: стек, чтобы понять, чего ждут (linux debug).
void traceBlockedMains() {
    struct One { Proc* p; u64 rsp, addr, calls; };
    One list[16]; int n = 0;
    {
        Guard g(g_procLk);
        for (Task* t : g_task) {
            if (!t || t->state == TS_FREE || !t->inCall || t->lastNr != 202 || t->tid != t->proc->pid || n >= 16) continue;
            list[n++] = { t->proc, t->callRsp, t->callArg0, t->calls };
        }
    }
    for (int i = 0; i < n; ++i) {
        klog::f("lx: futex %p, вызовов %u\n", (void*)list[i].addr, (unsigned)list[i].calls);
        stackTrace(list[i].p, list[i].rsp, "главный поток ждёт futex");
    }
}

void forEachTask(Proc* p, void (*fn)(Task*, void*), void* ctx) {
    for (Task* t : g_task) if (t && t->state != TS_FREE && t->proc == p) fn(t, ctx);
}

void forEachProc(void (*fn)(Proc*, void*), void* ctx) {
    for (Proc* p : g_proc) if (p && p->state != PS_FREE) fn(p, ctx);
}

void exitTask(Task*, Registers* r) {
    int k = sched::current();
    r->rip = reinterpret_cast<u64>(&taskExitTrampoline);
    r->cs = gdt::KERNEL_CODE;
    r->ss = gdt::KERNEL_DATA;
    r->rflags = 0x202;
    r->rsp = sched::kernelStackTop(k) - 8;
}

void exitGroup(Proc* p, int status, Registers* r) {
    if (!p->exiting) { p->exitStatus = status; p->exiting = true; }
    exitTask(currentTask(), r);
}

void checkAlarm(Proc* p) {
    u64 at = p->alarmAt;
    if (!at || monoUs() < at) return;
    p->alarmAt = p->alarmEvery ? at + p->alarmEvery : 0;
    sendSignal(p, nullptr, 14);
}

bool waitTick(Task* t, int& spins) {
    if (t) checkAlarm(t->proc);
    if (t && interrupted(t)) return true;
    if (++spins < 16) { sched::yield(); return false; }
    // Спим, пока не разбудит lxKick (событие) или не выйдет срок: таймеры и сеть
    // проверяются хотя бы раз в несколько миллисекунд. Кто ждёт дольше секунды, тому
    // спешить некуда: у открытого браузера таких потоков десятки.
    if (t) { t->sleeping = true; sched::nap(spins < 200 ? 1 : spins < 400 ? 4 : 12); t->sleeping = false; }
    else sched::nap(1);
    return false;
}

// Ядра для программ Linux: все, кроме первого (оно остаётся рабочему столу и устройствам).
// Потоки одной программы ходят по ним свободно: TLB на других ядрах сбрасывает vmm.
u32 lxCpuMask() {
    int n = smp::count();
    if (n <= 1) return 1;
    if (n > 32) n = 32;
    u32 all = n == 32 ? ~0u : (1u << n) - 1;
    return all & ~1u;
}

int lxCpuCount() {
    int n = smp::count();
    return n > 1 ? n - 1 : 1;
}

void lxKick() {
    for (Task* t : g_task)
        if (t && t->sleeping && t->kthread >= 0) sched::wake(t->kthread);
}

void lxKickAll() {
    for (Task* t : g_task)
        if (t && (t->sleeping || t->futexSleep) && t->kthread >= 0) sched::wake(t->kthread);
}

void setMounts(Proc* p, const Mount* m, int n) {
    p->layers = 0;
    for (int i = 0; i < MAX_MOUNTS; ++i) {
        bool on = m && i < n && m[i].at && m[i].to;
        scopy(p->mountAt[i], on ? m[i].at : "", (int)sizeof(p->mountAt[i]));
        scopy(p->mountTo[i], on ? m[i].to : "", PATH_CAP);
        if (on && !strcmp(m[i].at, "/")) p->layers |= linuxpack::layerMask(m[i].to);
    }
}

int spawnTop(const char* ourPath, const char* root, const char* cwd, int argc, const char* const* argv,
             const Mount* mounts, int nmounts, char* err, int errCap, const char* const* env,
             int ptyCols, int ptyRows) {
    Proc* p = allocProc();
    if (!p) { scopy(err, "программ Linux слишком много", errCap); return -1; }
    p->topLevel = true;
    p->pgid = p->pid;
    scopy(p->root, root, PATH_CAP);
    scopy(p->cwd, cwd, PATH_CAP);
    setMounts(p, mounts, nmounts);
    p->tty = make<Tty>();
    if (p->tty && ptyCols == LOSSLESS) p->tty->lossless = true;
    if (p->tty && ptyCols > 0 && ptyRows > 0) {
        p->tty->pty = true;
        p->tty->cols = (u16)ptyCols;
        p->tty->rows = (u16)ptyRows;
        p->tty->fgPgid = p->pgid;
    }
    p->fds = fdsNew();
    p->mm = mmNew();
    for (int i = 0; i < 3 && p->tty && p->fds; ++i) {
        Fd* f = fdNew(i == 0 ? FD_TTY_IN : FD_TTY_OUT);
        if (!f) break;
        f->flags = i == 0 ? 0 : 1;
        f->tty = p->tty;
        __atomic_add_fetch(&p->tty->refs, 1, __ATOMIC_ACQ_REL);
        fdInstall(p, f, false);
    }
    u64 entry = 0, sp = 0;
    i64 r = !p->tty || !p->fds || !p->mm ? -E_NOMEM : 0;
    if (r) scopy(err, "нет памяти", errCap);
    else {
        // YVAK_SCALE: пикселей на точку экрана ЫвакОС (окна программ в пикселях, мосты
        // yx11 и ywpe по нему ставят масштаб X и WebKit, иначе на 200% всё вдвое мельче).
        char scale[16] = "YVAK_SCALE=1";
        int sc = fb::uiScale();
        if (sc > 1 && sc < 10) scale[11] = (char)('0' + sc);
        // TZ: без него программы Linux показывают время по Гринвичу. Зоны Etc/GMT понимают и
        // glibc, и ICU (часы на страницах WebKit); знак у них обратный: Etc/GMT-3 - это UTC+3.
        char zone[24] = "TZ=Etc/GMT";
        int off = rtc::tzOffset(), mins = off < 0 ? -off : off, zh = mins / 60 % 100, zm = mins % 60;
        if (zm) {
            const char posix[] = { '<', off < 0 ? '-' : '+', (char)('0' + zh / 10), (char)('0' + zh % 10), (char)('0' + zm / 10),
                                   (char)('0' + zm % 10), '>', off < 0 ? '+' : '-', (char)('0' + zh / 10), (char)('0' + zh % 10),
                                   ':', (char)('0' + zm / 10), (char)('0' + zm % 10), 0 };
            memcpy(zone + 3, posix, sizeof(posix));
        } else if (zh) {
            int k = 10;
            zone[k++] = off < 0 ? '+' : '-';
            if (zh >= 10) zone[k++] = (char)('0' + zh / 10);
            zone[k++] = (char)('0' + zh % 10);
            zone[k] = 0;
        }
        constexpr int BASE = 8, EXTRA = 16;
        // Окно с псевдотерминалом понимает xterm с 24-битным цветом, терминал ЫвакОС - нет.
        bool pty = p->tty && p->tty->pty;
        const char* envp[BASE + EXTRA + 1] = { "PATH=/usr/local/sbin:/usr/local/bin:/usr/sbin:/usr/bin:/sbin:/bin", "HOME=/root",
                                               pty ? "TERM=xterm-256color" : "TERM=dumb", "LANG=C.UTF-8", "USER=root",
                                               pty ? "SHELL=/bin/bash" : "SHELL=/bin/sh", scale, zone };
        int envc = BASE;
        if (pty) envp[envc++] = "COLORTERM=truecolor";
        // Переданная переменная заменяет стандартную: getenv берёт первую из одинаковых.
        for (int i = 0; env && env[i]; ++i) {
            int len = 0;
            while (env[i][len] && env[i][len] != '=') ++len;
            int at = 0;
            while (at < envc && (strncmp(envp[at], env[i], (u64)len) || envp[at][len] != '=')) ++at;
            if (at == envc) { if (envc == BASE + EXTRA) break; ++envc; }
            envp[at] = env[i];
        }
        r = execInto(p, ourPath, argc, argv, envc, envp, entry, sp, err, errCap);
    }
    if (r) {
        mmPut(p->mm); p->mm = nullptr;
        fdsPut(p->fds); p->fds = nullptr;
        freeProc(p);
        return -1;
    }
    Task* t = allocTask(p, p->pid);
    if (!t) { scopy(err, "нет задачи", errCap); procExit(p); freeProc(p); return -1; }
    t->frame = userFrame(entry, sp);
    startTask(t);
    if (t->state == TS_FREE) { scopy(err, "нет потока под программу", errCap); procExit(p); freeProc(p); return -1; }
    klog::f("lx: %s запущена, pid %d, вход %p\n", p->name, p->pid, reinterpret_cast<void*>(entry));
    return p->pid;
}

void freeTop(Proc* p) {
    Guard g(g_procLk);
    if (p->state == PS_ZOMBIE) freeProc(p);
    else p->topLevel = false;   // ещё жива: приберётся сама, когда закончится
}

i64 doClone(Proc* p, Task* t, Registers* r, u64 flags, u64 newsp, u64 ptid, u64 ctid, u64 tls) {
    constexpr u64 CLONE_VM = 0x100, CLONE_FILES = 0x400, CLONE_VFORK = 0x4000, CLONE_PARENT = 0x8000,
                  CLONE_THREAD = 0x10000, CLONE_SETTLS = 0x80000, CLONE_PARENT_SETTID = 0x100000,
                  CLONE_CHILD_CLEARTID = 0x200000, CLONE_CHILD_SETTID = 0x1000000;
    Proc* cp = p;
    if (!(flags & CLONE_THREAD)) {
        cp = allocProc();
        if (!cp) return -E_AGAIN;
        if (flags & CLONE_VM) { cp->mm = p->mm; __atomic_add_fetch(&p->mm->refs, 1, __ATOMIC_ACQ_REL); }
        else cp->mm = mmClone(p->mm);
        if (flags & CLONE_FILES) { cp->fds = p->fds; __atomic_add_fetch(&p->fds->refs, 1, __ATOMIC_ACQ_REL); }
        else cp->fds = fdsClone(p->fds);
        cp->tty = p->tty;
        if (cp->tty) __atomic_add_fetch(&cp->tty->refs, 1, __ATOMIC_ACQ_REL);
        if (!cp->mm || !cp->fds) { mmPut(cp->mm); cp->mm = nullptr; fdsPut(cp->fds); cp->fds = nullptr; freeProc(cp); return -E_NOMEM; }
        for (int i = 0; i < NSIG; ++i) cp->sig[i] = p->sig[i];
        scopy(cp->name, p->name, sizeof(cp->name));
        scopy(cp->cwd, p->cwd, PATH_CAP);
        scopy(cp->root, p->root, PATH_CAP);
        for (int i = 0; i < MAX_MOUNTS; ++i) {
            scopy(cp->mountAt[i], p->mountAt[i], (int)sizeof(cp->mountAt[i]));
            scopy(cp->mountTo[i], p->mountTo[i], PATH_CAP);
        }
        cp->layers = p->layers;
        scopy(cp->exe, p->exe, PATH_CAP);
        cp->ppid = (flags & CLONE_PARENT) ? p->ppid : p->pid;
        cp->pgid = p->pgid;
        cp->launchTag = p->launchTag;
        if (flags & CLONE_VFORK) { cp->vforkWait = true; cp->vforkParent = p->pid; }
    }
    Task* ct = allocTask(cp, cp == p ? 0 : cp->pid);
    if (!ct) { if (cp != p) { procExit(cp); freeProc(cp); } return -E_AGAIN; }
    ct->frame = *r;
    ct->frame.rax = 0;
    if (newsp) ct->frame.rsp = newsp;
    // wrmsr FS_BASE с неканоническим адресом - #GP в ядре, как и у arch_prctl.
    if ((flags & CLONE_SETTLS) && tls >= USER_TOP) tls = 0;
    ct->fsBase = (flags & CLONE_SETTLS) ? tls : sched::fsBase();
    ct->gsBase = sched::gsBase();
    ct->sigMask = t->sigMask;
    int tid = ct->tid;
    if (flags & CLONE_PARENT_SETTID) copyOut(p, ptid, &tid, 4);
    if (flags & CLONE_CHILD_SETTID) poke(cp, ctid, &tid, 4);
    if (flags & CLONE_CHILD_CLEARTID) ct->clearTid = ctid;
    startTask(ct);
    if (ct->state == TS_FREE) return -E_AGAIN;
    if (flags & CLONE_VFORK) {
        int spins = 0;
        while (cp->vforkWait && cp->state == PS_LIVE && !p->exiting) waitTick(nullptr, spins);
    }
    return tid;
}

i64 doExecve(Proc* p, Task* t, Registers* r, int dirfd, u64 upath, u64 uargv, u64 uenvp) {
    char up[PATH_CAP], lp[PATH_CAP];
    if (strIn(p, up, upath, PATH_CAP) < 0) return -E_FAULT;
    if (!up[0]) return -E_NOENT;
    i64 e = linuxPathOf(p, dirfd, up, lp);
    if (e) return e;
    // Аргументы и окружение - в кучу ядра: старая память сейчас уйдёт.
    char* buf = static_cast<char*>(heap::kmalloc(2 * ARG_CAP));
    if (!buf) return -E_NOMEM;
    Args* av = make<Args>();
    Args* ev = make<Args>();
    i64 res = !av || !ev ? -E_NOMEM : 0;
    if (!res) {
        av->buf = buf; ev->buf = buf + ARG_CAP;
        res = readVec(p, uargv, *av);
        if (!res) res = readVec(p, uenvp, *ev);
    }
    u64 entry = 0, sp = 0;
    char err[96];
    // Остальные потоки живут в старой памяти, а execInto её освободит: сначала они уходят
    // (как de_thread в Linux). Не ушли за отведённое время - exec не делаем.
    if (!res && p->nthreads > 1) {
        constexpr u64 DETHREAD_MS = 2000;
        p->execBy = t;
        lxKickAll();
        u64 until = monoUs() + DETHREAD_MS * 1000;
        int spins = 0;
        while (p->nthreads > 1 && !p->exiting && monoUs() < until) waitTick(nullptr, spins);
        if (p->nthreads > 1 || p->exiting) { p->execBy = nullptr; res = p->exiting ? -E_INTR : -11; }
    }
    if (!res) res = execInto(p, lp, av->n, av->v, ev->n, ev->v, entry, sp, err, sizeof(err));
    if (av) heap::kfree(av);
    if (ev) heap::kfree(ev);
    heap::kfree(buf);
    p->execBy = nullptr;
    if (res) return res;
    // Новая память уже в p->mm: переходим на неё.
    int k = sched::current();
    sched::setCr3(k, p->mm->cr3);
    vmm::loadSpace(p->mm->cr3);
    sched::setFsBase(0);
    if (p->fds->refs > 1) { FdTable* own = fdsClone(p->fds); if (own) { fdsPut(p->fds); p->fds = own; } }
    closeOnExec(p->fds);
    for (SigAction& s : p->sig) if (s.handler > 1) s = SigAction{};
    t->altStack = t->altSize = 0;
    t->clearTid = 0;
    p->vforkWait = false;
    *r = userFrame(entry, sp);
    return 0;
}

i64 doWait(Proc* p, Task* t, int pid, u64 ustatus, int options, u64 urusage) {
    int spins = 0;
    for (;;) {
        bool any = false;
        Proc* z = nullptr;
        {
            Guard g(g_procLk);
            for (Proc* c : g_proc) {
                if (!c || c->state == PS_FREE || c->ppid != p->pid) continue;
                bool match = pid == -1 || (pid > 0 && c->pid == pid) || (pid == 0 && c->pgid == p->pgid) || (pid < -1 && c->pgid == -pid);
                if (!match) continue;
                any = true;
                if (c->state == PS_ZOMBIE) { z = c; break; }
            }
            if (z) { z->ppid = -1; }
        }
        if (z) {
            int st = z->exitStatus, zpid = z->pid;
            { Guard g(g_procLk); freeProc(z); }
            if (ustatus && !copyOut(p, ustatus, &st, 4)) return -E_FAULT;
            if (urusage) { u8 ru[144] = {}; copyOut(p, urusage, ru, sizeof(ru)); }
            return zpid;
        }
        if (!any) return -E_CHILD;
        if (options & WNOHANG) return 0;
        if (waitTick(t, spins)) return -E_INTR;
    }
}
}
