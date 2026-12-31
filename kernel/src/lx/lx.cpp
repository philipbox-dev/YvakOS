// ЫвакОС - вход программ Linux в ядро: разбор системного вызова по разделам (файлы,
// каналы, сигналы, процессы, память и время), ошибки процессора, таймер. И связь с
// терминалом ЫвакОС: запуск, вывод, Ctrl+C.
#include "lx.hpp"
#include "internal.hpp"
#include "path.hpp"
#include "proc.hpp"
#include "sys.hpp"
#include "vdso.hpp"
#include "../cpu/smp.hpp"
#include "../cpu/gdt.hpp"
#include "../cpu/fpu.hpp"
#include "../sched/sched.hpp"
#include "../lib/klog.hpp"
#include "../lib/string.h"
#include "../fs/mount.hpp"
#include "../fs/ramfs.hpp"
#include "../lib/mutex.hpp"
#include "../apps/shell.hpp"

extern "C" void lx_syscall_entry();

namespace yvak::desk { bool isPrimaryUser(); }

namespace yvak::lx {
namespace {
constexpr int SIGCHLD = 17, SIGKILL = 9;
u64 g_unknown[8];                // о каком неизвестном вызове уже сказали в журнал

inline void wrmsr(u32 m, u64 v) { asm volatile("wrmsr" :: "c"(m), "a"((u32)v), "d"((u32)(v >> 32))); }
inline u64 rdmsr(u32 m) { u32 lo, hi; asm volatile("rdmsr" : "=a"(lo), "=d"(hi) : "c"(m)); return ((u64)hi << 32) | lo; }

void unknown(Proc* p, u64 nr) {
    if (nr < 512 && !(g_unknown[nr / 64] & (1ull << (nr % 64)))) {
        g_unknown[nr / 64] |= 1ull << (nr % 64);
        klog::f("lx: %s - системный вызов %u пока не умею\n", p->name, (unsigned)nr);
    }
}

// Процессы: clone, exec, wait, exit, идентификаторы.
bool procSyscall(Proc* p, Task* t, Registers* r, u64 nr, const u64* a, i64& ret, bool& noReturn) {
    constexpr u64 CLONE_VM = 0x100, CLONE_VFORK = 0x4000;
    switch (nr) {
        case 56: ret = doClone(p, t, r, a[0], a[1], a[2], a[3], a[4]); return true;
        case 57: ret = doClone(p, t, r, SIGCHLD, 0, 0, 0, 0); return true;
        case 58: ret = doClone(p, t, r, CLONE_VM | CLONE_VFORK | SIGCHLD, 0, 0, 0, 0); return true;
        case 59: ret = doExecve(p, t, r, AT_FDCWD, a[0], a[1], a[2]); noReturn = ret == 0; return true;
        case 322: ret = doExecve(p, t, r, (int)a[0], a[1], a[2], a[3]); noReturn = ret == 0; return true;
        case 61: ret = doWait(p, t, (int)a[0], a[1], (int)a[2], a[3]); return true;
        case 60:
            if (p->nthreads <= 1) exitGroup(p, (int)(a[0] & 0xFF) << 8, r);
            else exitTask(t, r);
            noReturn = true;
            return true;
        case 231: exitGroup(p, (int)(a[0] & 0xFF) << 8, r); noReturn = true; return true;
        case 39: ret = p->pid; return true;
        case 186: ret = t->tid; return true;
        case 110: ret = p->ppid > 0 ? p->ppid : 1; return true;
        case 218: t->clearTid = a[0]; ret = t->tid; return true;
        case 109: {                                          // setpgid(pid, pgid)
            Proc* q = a[0] ? procByPid((int)a[0]) : p;
            if (!q) { ret = -E_SRCH; return true; }
            q->pgid = a[1] ? (int)a[1] : q->pid;
            ret = 0;
            return true;
        }
        case 121: { Proc* q = a[0] ? procByPid((int)a[0]) : p; ret = q ? q->pgid : -E_SRCH; return true; }
        case 111: case 124: ret = p->pgid; return true;      // getpgrp, getsid
        case 112: p->pgid = p->pid; ret = p->pid; return true;   // setsid
        default: return false;
    }
}

i64 dispatch(Proc* p, Task* t, Registers* r, bool& noReturn) {
    u64 nr = r->rax;
    u64 a[6] = { r->rdi, r->rsi, r->rdx, r->r10, r->r8, r->r9 };
    i64 ret;
    if (fileSyscall(p, nr, a, ret)) return ret;
    if (ipcSyscall(p, t, nr, a, ret)) return ret;
    if (sockSyscall(p, t, nr, a, ret)) return ret;
    if (epollSyscall(p, t, nr, a, ret)) return ret;
    if (shmSyscall(p, nr, a, ret)) return ret;
    if (sysvSyscall(p, t, nr, a, ret)) return ret;
    if (signalSyscall(p, t, r, nr, a, ret, noReturn)) return ret;
    if (procSyscall(p, t, r, nr, a, ret, noReturn)) return ret;
    if (miscSyscall(p, t, nr, a, ret)) return ret;
    unknown(p, nr);
    return -E_NOSYS;
}

void scopy(char* d, const char* s, int cap) { int i = 0; if (s) for (; s[i] && i < cap - 1; ++i) d[i] = s[i]; d[i] = 0; }

Proc* topByPid(int pid) {
    Proc* p = procByPid(pid);
    return p && p->topLevel ? p : nullptr;
}
}  // namespace

void initCpu(int cpu) {
    constexpr u32 EFER = 0xC0000080, STAR = 0xC0000081, LSTAR = 0xC0000082, FMASK = 0xC0000084, KGS = 0xC0000102;
    wrmsr(EFER, rdmsr(EFER) | 1);                                // SCE: инструкция syscall
    wrmsr(STAR, ((u64)gdt::KERNEL_DATA << 48) | ((u64)gdt::KERNEL_CODE << 32));
    wrmsr(LSTAR, reinterpret_cast<u64>(&lx_syscall_entry));
    wrmsr(FMASK, 0x47700);                                       // IF, TF, DF, AC, NT, IOPL - сбросить
    wrmsr(KGS, reinterpret_cast<u64>(gdt::tssOf(cpu)));
}

int spawn(const char* root, const char* path, const char* cwd, int argc, const char* const* argv, char* err, int errCap) {
    return spawnMounted(root, path, cwd, argc, argv, nullptr, 0, err, errCap);
}

// Старый общий /root остаётся за первым пользователем (у него уже лежит вход в
// Claude Code), остальные получают свой рядом: root-логин.
void userRootDir(char* out, int cap) {
    const char* base = mount::homeOnDisk() ? "/home/.linux/root" : "/tmp/linux-root";
    scopy(out, base, cap);
    if (desk::isPrimaryUser()) return;
    int l = (int)strlen(out);
    if (l < cap - 1) out[l++] = '-';
    for (const char* c = shell::userLogin(); *c && l < cap - 1; ++c) out[l++] = *c == '/' ? '_' : *c;
    out[l] = 0;
}

namespace {
// Корень только для чтения (сжатый образ с раздела EFI): то, куда программы пишут,
// подставляется с записываемых мест. Дом программы и кеши живут на разделе данных,
// если он есть, иначе в памяти до выключения.
int withWritable(const char* root, const Mount* in, int n, Mount* out) {
    int k = 0;
    for (int i = 0; i < n && k < MAX_MOUNTS; ++i) out[k++] = in[i];
    if (!root || !*root) return k;
    if (!fs::readOnly(fs::resolve(root, nullptr))) {
        // Записываемый корень (полный, на разделе данных): /root в нём остаётся за первым
        // пользователем, остальным - свой, как и в сжатом корне.
        static char own[PATH_CAP];
        if (desk::isPrimaryUser() || k >= MAX_MOUNTS) return k;
        userRootDir(own, sizeof(own));
        for (int i = 0; i < k; ++i) if (!strcmp(out[i].at, "/root")) return k;
        if (!fs::resolve(own, nullptr)) fs::mkdirs(own);
        out[k++] = { "/root", own };
        return k;
    }
    bool disk = mount::homeOnDisk();
    // /root у каждого пользователя свой: там вход в Claude Code и куки браузера.
    static char home[PATH_CAP];
    userRootDir(home, sizeof(home));
    const Mount EXTRA_DISK[] = { { "/tmp", "/tmp/linux" }, { "/root", home },
                                 { "/var/cache", "/home/.linux/cache" } };
    const Mount EXTRA_RAM[] = { { "/tmp", "/tmp/linux" }, { "/root", home },
                                { "/var/cache", "/tmp/linux-cache" } };
    for (const Mount& m : disk ? EXTRA_DISK : EXTRA_RAM) {
        bool taken = false;
        for (int i = 0; i < k; ++i) if (!strcmp(out[i].at, m.at)) taken = true;
        if (taken || k >= MAX_MOUNTS) continue;
        if (!fs::resolve(m.to, nullptr)) fs::mkdirs(m.to);
        out[k++] = m;
    }
    return k;
}
}

int spawnMounted(const char* root, const char* path, const char* cwd, int argc, const char* const* argv,
                 const Mount* given, int ngiven, char* err, int errCap, const char* const* env,
                 int ptyCols, int ptyRows) {
    Mount mounts[MAX_MOUNTS];
    int nmounts = withWritable(root, given, ngiven, mounts);
    char lp[PATH_CAP];
    const char* base = cwd && *cwd ? cwd : "/";
    bool hasSlash = false;
    for (const char* s = path; *s; ++s) if (*s == '/') hasSlash = true;
    if (root && *root && !hasSlash) {
        // В своём корне: ищем по PATH, как оболочка.
        static const char* DIRS[] = { "/bin/", "/usr/bin/", "/sbin/", "/usr/sbin/", "/usr/local/bin/" };
        Proc probe;
        scopy(probe.root, root, PATH_CAP);
        setMounts(&probe, mounts, nmounts);
        lp[0] = 0;
        for (const char* d : DIRS) {
            char cand[PATH_CAP];
            scopy(cand, d, PATH_CAP);
            int l = (int)strlen(cand);
            scopy(cand + l, path, PATH_CAP - l);
            if (lookupLinux(&probe, cand, true)) { scopy(lp, cand, PATH_CAP); break; }
        }
        if (!lp[0]) { scopy(err, "нет такой программы в /bin, /usr/bin, /sbin", errCap); return -1; }
    } else if (!joinPath(base, path, lp, PATH_CAP)) { scopy(err, "слишком длинный путь", errCap); return -1; }
    return spawnTop(lp, root ? root : "", base, argc, argv, mounts, nmounts, err, errCap, env, ptyCols, ptyRows);
}

void setVpnDirect(int pid) { if (Proc* p = topByPid(pid)) p->vpnDirect = true; }

bool running(int pid) { Proc* p = topByPid(pid); return p && p->state == PS_LIVE; }

int exitCode(int pid) {
    Proc* p = topByPid(pid);
    if (!p) return -1;
    int st = p->exitStatus;
    return (st & 0x7F) ? 128 + (st & 0x7F) : (st >> 8) & 0xFF;
}

int readOutput(int pid, char* buf, int cap) {
    Proc* p = topByPid(pid);
    if (!p || !p->tty || cap <= 0) return 0;
    Tty* t = p->tty;
    Guard g(t->lk);
    int n = t->outLen < cap ? t->outLen : cap;
    for (int i = 0; i < n; ++i) buf[i] = t->out[(t->outHead + i) % OUT_CAP];
    t->outHead = (t->outHead + n) % OUT_CAP;
    t->outLen -= n;
    if (n && (t->pty || t->lossless)) lxKick();          // программа могла ждать места в выводе
    return n;
}

void ptyInput(int pid, const char* s, int n) {
    Proc* p = topByPid(pid);
    if (!p || !p->tty || !p->tty->pty) return;
    Tty* y = p->tty;
    InputResult r;
    int pgid;
    {
        Guard g(y->lk);
        char d[1024], e[1024];
        Out deliver{d, sizeof(d)}, echo{e, sizeof(e)};
        r = inputProcess(y->tio, y->edit, s, n, deliver, echo);
        for (int i = 0; i < deliver.len && y->inLen < Tty::IN_CAP; ++i) {
            y->in[(y->inHead + y->inLen) % Tty::IN_CAP] = d[i];
            ++y->inLen;
        }
        if (r.eof) y->inEof = true;
        if (echo.len) {
            char shown[2048];
            Out o{shown, sizeof(shown)};
            outputProcess(y->tio, e, echo.len, o);
            for (int i = 0; i < o.len && y->outLen < OUT_CAP; ++i) {
                y->out[(y->outHead + y->outLen) % OUT_CAP] = shown[i];
                ++y->outLen;
            }
        }
        pgid = y->fgPgid;
    }
    if (r.signal) ttySignalGroup(y, pgid, r.signal);
    lxKick();
}

void ptyResize(int pid, int cols, int rows) {
    Proc* p = topByPid(pid);
    if (!p || !p->tty || !p->tty->pty || cols <= 0 || rows <= 0) return;
    Tty* y = p->tty;
    {
        Guard g(y->lk);
        if (y->cols == cols && y->rows == rows) return;
        y->cols = (u16)cols;
        y->rows = (u16)rows;
    }
    constexpr int SIGWINCH = 28;
    ttySignalGroup(y, y->fgPgid, SIGWINCH);
    lxKick();
}

int programs() {
    int n = 0;
    forEachProc([](Proc* q, void* v) { if (q->state == PS_LIVE) ++*static_cast<int*>(v); }, &n);
    return n;
}

bool layerBusy(u32 layers) {
    struct Look { u32 mask; bool busy; } look{ layers, false };
    forEachProc([](Proc* q, void* v) {
        Look& l = *static_cast<Look*>(v);
        if (q->state == PS_LIVE && (q->layers & l.mask)) l.busy = true;
    }, &look);
    return look.busy;
}

void killAll() {
    forEachProc([](Proc* q, void*) { if (q->state == PS_LIVE) sendSignal(q, nullptr, SIGKILL); }, nullptr);
}

void kill(int pid) {
    // Ctrl+C: всей группе процессов, которую начала программа.
    Proc* top = topByPid(pid);
    if (!top) return;
    int group = top->pgid;
    forEachProc([](Proc* q, void* v) { if (q->state == PS_LIVE && q->pgid == *static_cast<int*>(v)) sendSignal(q, nullptr, SIGKILL); }, &group);
    sendSignal(top, nullptr, SIGKILL);
}

namespace {
[[noreturn]] void debugThread() {
    static char buf[8192];
    for (;;) {
        sched::nap(15000);
        profileDump();
        if (!listTasks(buf, sizeof(buf))) continue;
        klog::f("lx: задачи\n");
        for (char* s = buf; *s;) {
            char* e = s;
            while (*e && *e != '\n') ++e;
            char c = *e; *e = 0;
            klog::f("  %s\n", s);
            if (!c) break;
            s = e + 1;
        }
        traceBlockedMains();
    }
}
}

extern bool g_ttyToLog;

void startDebugLog() {
    g_ttyToLog = true;
    static bool started = false;
    if (started) return;
    started = true;
    int id = sched::create(debugThread, 32 * 1024);
    if (id >= 0) sched::setName(id, "lx-debug");
}

int g_fg = 0;
void setForeground(int pid) { g_fg = pid; }
int foreground() { return g_fg && running(g_fg) ? g_fg : 0; }

void writeInput(int pid, const char* s, int n) {
    Proc* p = topByPid(pid);
    if (!p || !p->tty) return;
    Tty* y = p->tty;
    Guard g(y->lk);
    for (int i = 0; i < n && y->inLen < Tty::IN_CAP; ++i) {
        y->in[(y->inHead + y->inLen) % Tty::IN_CAP] = s[i];
        ++y->inLen;
    }
    lxKick();
}

int inputRoom(int pid) {
    Proc* p = topByPid(pid);
    if (!p || !p->tty) return 0;
    Guard g(p->tty->lk);
    return Tty::IN_CAP - p->tty->inLen;
}

void closeInput(int pid) {
    Proc* p = topByPid(pid);
    if (!p || !p->tty) return;
    { Guard g(p->tty->lk); p->tty->inEof = true; }
    lxKick();
}

void reap(int pid) { if (Proc* p = topByPid(pid)) freeTop(p); }

namespace {
char g_traceName[64];                 // linux trace: имя программы, чьи вызовы пишем в журнал
volatile int g_traceLeft = 0;
volatile bool g_oopsArmed = false;  // linux oops: следующий вызов уронит ядро
}

// По имени программы или по номеру процесса.
bool traceMatch(Proc* p) {
    if (!strcmp(p->name, g_traceName)) return true;
    int pid = 0;
    for (const char* c = g_traceName; *c; ++c) { if (*c < '0' || *c > '9') return false; pid = pid * 10 + (*c - '0'); }
    return pid == p->pid;
}

void traceCalls(const char* name, int count) {
    scopy(g_traceName, name, sizeof(g_traceName));
    g_traceLeft = count;
}

namespace {
// Регистры FPU/SSE/AVX программы на время работы ядра за неё. Планировщик сохраняет их
// только при смене потока, а код ядра из ui/ и desk/ собран с SSE: распаковка сжатого
// корня (ui::inflateRaw) из обработчика ошибки страницы портила XMM у ld.so, и тот
// сравнивал имена библиотек через strcmp на мусоре - пропускал зависимости.
struct UserFpu {
    alignas(fpu::STATE_ALIGN) u8 area[fpu::STATE_SIZE];
    bool held = false;
    UserFpu() {
        if (!fpu::available()) return;
        memset(area + 512, 0, 64);     // заголовок XSAVE: XRSTOR требует нулей в запасных полях
        fpu::save(area);
        held = true;
    }
    void giveBack() { if (held) { fpu::restore(area); held = false; } }
    ~UserFpu() { giveBack(); }
};
}

namespace {
// Проверка kernelFault: ошибка ядра под замками процессов и дерева ФС. Если их не
// отпустить, следующая же программа или открытие файла повиснет.
[[gnu::noinline]] void oopsNow() {
    Guard g(g_procLk);
    MutexGuard fs(fs::treeLock());
    klog::f("lx: linux oops: ошибка в ядре по запросу\n");
    // Ломать - не строить
    *reinterpret_cast<volatile u64*>(0xDEAD000000000000ull) = 1;   // неканонический адрес: #GP
}
}

void armOops() { g_oopsArmed = true; }

void syscall(Registers* r) {
    Task* t = currentTask();
    if (!t) { r->rax = (u64)-E_NOSYS; return; }
    Proc* p = t->proc;
    // syscall входит с IF=0 (маска FMASK). Вызов идёт на стеке ядра своего потока, его
    // можно прерывать и вытеснять: диск, сеть и сон ждут других потоков.
    asm volatile("sti" ::: "memory");
    bool noReturn = false;
    t->lastNr = (u32)r->rax; t->inCall = true; ++t->calls;
    t->callRsp = r->rsp; t->callArg0 = r->rdi;
    u64 a0 = r->rdi, a1 = r->rsi, a2 = r->rdx, nr = r->rax;
    UserFpu userFpu;
    if (g_oopsArmed && __atomic_exchange_n(&g_oopsArmed, false, __ATOMIC_ACQ_REL)) oopsNow();
    i64 v = dispatch(p, t, r, noReturn);
    // rt_sigreturn сам ставит регистры FPU из кадра сигнала: их не трогаем.
    constexpr u64 RT_SIGRETURN = 15;
    if (nr == RT_SIGRETURN) userFpu.held = false;
    else userFpu.giveBack();            // до доставки сигналов: она сохраняет живые регистры
    t->inCall = false;
    if (g_traceLeft > 0 && traceMatch(p)) {
        __atomic_sub_fetch(&g_traceLeft, 1, __ATOMIC_RELAXED);
        // Путь у вызовов с файлом: open, openat, stat, access, readlink, unlink, execve.
        char path[96] = "";
        u64 pa = nr == 257 || nr == 262 || nr == 263 || nr == 267 || nr == 269 ? a1
               : nr == 2 || nr == 4 || nr == 6 || nr == 21 || nr == 87 || nr == 89 || nr == 59 ? a0 : 0;
        if (pa && copyIn(p, path, pa, sizeof(path) - 1)) path[sizeof(path) - 1] = 0;
        else path[0] = 0;
        klog::f("lx: %d.%d %u(%p, %p, %p) = %lld %s\n", p->pid, t->tid, (unsigned)nr, reinterpret_cast<void*>(a0),
                reinterpret_cast<void*>(a1), reinterpret_cast<void*>(a2), (long long)v, path);
    }
    if ((r->cs & 3) == 3) {                 // задача не уходит
        if (!noReturn) r->rax = (u64)v;
        deliverSignals(t, r);
    }
    asm volatile("cli" ::: "memory");
}

bool fault(Registers* r) {
    Task* t = currentTask();
    if (!t) return false;
    Proc* p = t->proc;
    u64 cr2 = 0;
    if (r->vector == 14) asm volatile("mov %%cr2, %0" : "=r"(cr2));
    asm volatile("sti" ::: "memory");
    if (r->vector == 14 && !(r->error_code & 1)) {
        UserFpu userFpu;
        bool paged = demandPage(p, cr2, r->error_code & 2);
        userFpu.giveBack();
        if (paged) {
            asm volatile("cli" ::: "memory");
            return true;
        }
    }
    int sig = r->vector == 6 ? 4 : r->vector == 0 || r->vector == 16 || r->vector == 19 ? 8 : r->vector == 3 ? 5 : 11;
    bool traced = g_traceLeft > 0 && traceMatch(p);
    // Свой обработчик (JUCE, WebKit) обычно потом всё равно роняет программу через kill:
    // место первого падения процесса пишем всегда, иначе в журнале только код 139.
    static int s_faultLoggedPid = -1;
    bool firstFault = p->pid != s_faultLoggedPid;
    if (traced || firstFault || !p->sig[sig].handler || (t->sigMask >> (sig - 1)) & 1) {
        s_faultLoggedPid = p->pid;
        char where[128] = "?";
        whereIs(p->pid, r->rip, where, sizeof(where));
        u8 code[12] = {};
        copyIn(p, code, r->rip, sizeof(code));
        klog::f("lx: код %02x %02x %02x %02x %02x %02x %02x %02x, rsp %p, fs %p\n", code[0], code[1], code[2], code[3],
                code[4], code[5], code[6], code[7], reinterpret_cast<void*>(r->rsp), reinterpret_cast<void*>(sched::fsBase()));
        klog::f("lx: %s - исключение %u, адрес %p, rip %p (%s): остановлена\n", p->name, (unsigned)r->vector,
                reinterpret_cast<void*>(cr2), reinterpret_cast<void*>(r->rip), where);
        const char* msg = sig == 11 ? "Segmentation fault\n" : sig == 4 ? "Illegal instruction\n" : "Program fault\n";
        ttyOut(p->tty, msg, strlen(msg));
    }
    faultSignal(t, r, sig, cr2);
    asm volatile("cli" ::: "memory");
    return true;
}

bool kernelFault(Registers* r) {
    constexpr u64 IF = 1u << 9;
    constexpr u64 NMI = 2, DOUBLE_FAULT = 8, MACHINE_CHECK = 18;
    // Только ошибка в обычном коде ядра, который работает за программу: в обработчике
    // прерывания и под cli (IF = 0) состояние чужое, там честнее остановиться.
    if ((r->cs & 3) != 0 || !(r->rflags & IF)) return false;
    if (r->vector == NMI || r->vector == DOUBLE_FAULT || r->vector == MACHINE_CHECK) return false;
    if (!sched::stackOk()) return false;
    Task* t = currentTask();
    if (!t || t->state != TS_RUN || t->kernelDying) return false;   // второй раз - уже не спасти
    t->kernelDying = true;
    Proc* p = t->proc;
    u64 cr2 = 0;
    if (r->vector == 14) asm volatile("mov %%cr2, %0" : "=r"(cr2));
    int released = sched::releaseHeld();
    klog::f("lx: ошибка ядра (исключение %u, адрес %p, rip %p) в вызове %u программы %s (pid %d, tid %d)\n",
            (unsigned)r->vector, reinterpret_cast<void*>(cr2), reinterpret_cast<void*>(r->rip),
            (unsigned)t->lastNr, p->name, p->pid, t->tid);
    klog::f("lx: %s (pid %d) остановлена, отпущено замков: %d\n", p->name, p->pid, released);
    const char msg[] = "Программа остановлена: ошибка в ядре во время её системного вызова (подробности: dmesg)\n";
    ttyOut(p->tty, msg, sizeof(msg) - 1);
    t->inCall = false;
    constexpr int SIGSEGV = 11;
    if (!p->exiting) { p->exitStatus = SIGSEGV; p->exiting = true; }
    lxKickAll();
    // Отряд не заметил потери бойца
    exitTask(t, r);
    return true;
}

extern bool g_ttyToLog;

void tick(Registers* r) {
    if (smp::index() == 0) vdsoTick();
    if (g_ttyToLog) {
        Task* pt = currentTask();
        if (pt) profileHit(pt->proc->pid, r->rip, (r->cs & 3) == 3, pt->inCall ? pt->lastNr : 9999);
    }
    if ((r->cs & 3) != 3) return;
    Task* t = currentTask();
    if (!t) return;
    checkAlarm(t->proc);
    if (interrupted(t)) deliverSignals(t, r);
}
}
