// ЫвакОС - /proc для программ Linux: процессы, их потоки и общие счётчики. Свои
// /proc/self/maps, cmdline и status отдаёт files.cpp, здесь всё остальное и чужие процессы.
#include "procfs.hpp"
#include "lx.hpp"
#include "../cpu/smp.hpp"
#include "../lib/string.h"
#include "../mem/heap.hpp"
#include "../mem/pmm.hpp"
#include "../mem/vmm.hpp"
#include "../sched/sched.hpp"

namespace yvak::lx {
namespace {
constexpr u8 DT_DIR = 4, DT_REG = 8, DT_LNK = 10;
constexpr u64 USER_HZ = 100;         // в этих долях секунды Linux отдаёт время процессора

// Разобранный путь: процесс (0 - общий файл), поток, имя файла.
struct Ref { int pid = 0, tid = 0; bool isTask = false; const char* file = ""; };

bool number(const char*& s, int& v) {
    if (*s < '0' || *s > '9') return false;
    for (v = 0; *s >= '0' && *s <= '9' && v < 100000000; ++s) v = v * 10 + (*s - '0');
    return *s == 0 || *s == '/';
}

bool parse(const char* lp, Ref& r) {
    if (strncmp(lp, "/proc", 5) || (lp[5] && lp[5] != '/')) return false;
    const char* s = lp + 5;
    if (*s) ++s;
    if (!strncmp(s, "self", 4) && (!s[4] || s[4] == '/')) {
        Proc* me = current();
        if (!me) return false;
        r.pid = me->pid;
        s += 4;
    } else {
        const char* q = s;
        if (!number(q, r.pid)) { r.pid = 0; r.file = s; return true; }
        s = q;
    }
    if (*s == '/') ++s;
    if (!strncmp(s, "task", 4) && (!s[4] || s[4] == '/')) {
        s += 4;
        if (*s == '/') ++s;
        if (!*s) { r.isTask = true; return true; }
        if (!number(s, r.tid)) return false;
        if (*s == '/') ++s;
    }
    r.file = s;
    return true;
}

const char* const GLOBAL[] = { "stat", "uptime", "loadavg", "version", "meminfo", "cpuinfo", "mounts", "filesystems", nullptr };
const char* const PER_PROC[] = { "stat", "statm", "status", "cmdline", "comm", "maps", "environ", "io", "cgroup",
                                 "oom_score_adj", "mounts", "mountinfo", nullptr };
struct Fixed { const char* path; const char* text; };
const Fixed SYSCTL[] = {
    { "sys/kernel/ostype", "Linux\n" }, { "sys/kernel/osrelease", "6.1.0\n" }, { "sys/kernel/pid_max", "4194304\n" },
    { "sys/kernel/shmmax", "18446744073692774399\n" }, { "sys/kernel/shmmni", "4096\n" }, { "sys/kernel/cap_last_cap", "40\n" },
    { "sys/vm/overcommit_memory", "1\n" }, { "sys/vm/max_map_count", "16384\n" },
};
const char MOUNTS[] = "/dev/root / ext4 rw,relatime 0 0\nproc /proc proc rw 0 0\ntmpfs /tmp tmpfs rw 0 0\n";
const char MOUNTINFO[] = "20 1 8:1 / / rw,relatime - ext4 /dev/root rw\n21 20 0:5 / /proc rw - proc proc rw\n22 20 0:6 / /tmp rw - tmpfs tmpfs rw\n";

bool listed(const char* const* names, const char* f) {
    for (; *names; ++names) if (!strcmp(*names, f)) return true;
    return false;
}
const char* sysctl(const char* f) {
    for (const Fixed& x : SYSCTL) if (!strcmp(x.path, f)) return x.text;
    return nullptr;
}

struct Text {
    static constexpr u64 CAP = 64 * 1024;
    char* b = static_cast<char*>(heap::kmalloc(CAP));
    u64 n = 0;
    void ch(char c) { if (b && n < CAP - 1) b[n++] = c; }
    void add(const char* s) { while (*s) ch(*s++); }
    void num(u64 v) { char t[24]; int k = 0; do { t[k++] = (char)('0' + v % 10); v /= 10; } while (v); while (k) ch(t[--k]); }
    void entry(u8 type, const char* name) { if (n + strlen(name) + 2 >= CAP) return; ch((char)type); add(name); ch(0); }
    void entry(u8 type, u64 v) { ch((char)type); num(v); ch(0); }
};

// Снимок процесса: собирается под замком списка, печатается уже без него.
struct Snap {
    bool found = false;
    int pid = 0, ppid = 0, pgid = 0, threads = 0;
    char name[64] = {}, exe[PATH_CAP] = {}, state = 'S';
    u64 ticks = 0, vsize = 0, rss = 0;
    bool tty = false;
};

u64 threadTicks(int k) {
    sched::ThreadInfo i{};
    return k >= 0 && sched::info(k, &i) && i.used ? i.ticks : 0;
}

u64 hz(u64 ticks) {
    // Тик планировщика - доля секунды, которую показывает сам счётчик времени.
    static u64 perSec = 0;
    if (!perSec) {
        u64 sum = 0, up = monoUs() / 1000000;
        for (int i = 0; i < sched::maxThreads(); ++i) sum += threadTicks(i);
        perSec = up ? sum / up / (u64)(smp::count() > 0 ? smp::count() : 1) : 1000;
        if (perSec < USER_HZ) perSec = USER_HZ;
    }
    return ticks * USER_HZ / perSec;
}

void measure(Proc* p, Snap& s) {
    if (!p->mm) return;
    MutexGuard g(p->mm->lk);
    for (int i = 0; i < p->mm->nvma; ++i) {
        const Vma& v = p->mm->vma[i];
        s.vsize += v.end - v.start;
        for (u64 a = vmm::nextMapped(p->mm->cr3, v.start, v.end); a < v.end; a = vmm::nextMapped(p->mm->cr3, a + PAGE, v.end)) ++s.rss;
    }
}

Snap snap(const Ref& r) {
    Snap s;
    Mm* mm = nullptr;
    {
        Guard g(g_procLk);
        Proc* p = nullptr;
        struct Ctx { int pid; Proc* p; } c{ r.pid, nullptr };
        forEachProc([](Proc* q, void* v) { auto* c = static_cast<Ctx*>(v); if (q->pid == c->pid) c->p = q; }, &c);
        p = c.p;
        if (!p) return s;
        s.found = true;
        s.pid = r.tid ? r.tid : p->pid; s.ppid = p->ppid; s.pgid = p->pgid; s.threads = p->nthreads;
        s.tty = p->tty != nullptr;
        memcpy(s.name, p->name, sizeof(s.name)); memcpy(s.exe, p->exe, sizeof(s.exe));
        if (p->state == PS_ZOMBIE) s.state = 'Z';
        struct TCtx { Snap* s; int tid; bool seen; } t{ &s, r.tid, r.tid == 0 };
        forEachTask(p, [](Task* k, void* v) {
            auto* c = static_cast<TCtx*>(v);
            if (c->tid && k->tid != c->tid) return;
            c->seen = true;
            u64 now = threadTicks(k->kthread);
            c->s->ticks += now > k->startTicks ? now - k->startTicks : 0;
            if (!k->sleeping && !k->futexSleep && c->s->state != 'Z') c->s->state = 'R';
            if (c->tid && k->name[0]) memcpy(c->s->name, k->name, sizeof(k->name));
        }, &t);
        s.found = t.seen;
        mm = p->mm;
        if (mm) __atomic_add_fetch(&mm->refs, 1, __ATOMIC_ACQ_REL);   // считаем страницы уже без замка списка
    }
    if (mm) {
        Proc view;
        view.mm = mm;
        measure(&view, s);
        view.mm = nullptr;
        mmPut(mm);
    }
    return s;
}

void statLine(Text& t, const Snap& s) {
    // Поля по порядку proc(5): нужные - числа, остальные нули.
    t.num((u64)s.pid); t.add(" ("); t.add(s.name); t.add(") "); t.ch(s.state);
    t.ch(' '); t.num((u64)s.ppid); t.ch(' '); t.num((u64)s.pgid); t.ch(' '); t.num((u64)s.pgid);
    t.add(s.tty ? " 34816 " : " 0 "); t.num((u64)s.pgid);
    t.add(" 0 0 0 0 0 "); t.num(hz(s.ticks)); t.add(" 0 0 0 20 0 "); t.num((u64)s.threads);
    t.add(" 0 0 "); t.num(s.vsize); t.ch(' '); t.num(s.rss);
    t.add(" 18446744073709551615 0 0 0 0 0 0 0 0 0 0 0 0 17 0 0 0 0 0 0 0 0 0 0 0 0 0 0\n");
}

void statusText(Text& t, const Snap& s) {
    t.add("Name:\t"); t.add(s.name); t.add("\nState:\t"); t.ch(s.state); t.add("\nTgid:\t"); t.num((u64)s.pid);
    t.add("\nPid:\t"); t.num((u64)s.pid); t.add("\nPPid:\t"); t.num((u64)s.ppid);
    t.add("\nTracerPid:\t0\nUid:\t0\t0\t0\t0\nGid:\t0\t0\t0\t0\nVmSize:\t"); t.num(s.vsize >> 10);
    t.add(" kB\nVmRSS:\t"); t.num(s.rss * 4); t.add(" kB\nThreads:\t"); t.num((u64)s.threads); t.ch('\n');
}

// cpuN: своё время простоя у каждого ядра, остальное - работа. Первое ядро занято рабочим
// столом, программы Linux его не видят (lxCpuCount), в общей строке его тоже нет.
void cpuStat(Text& t) {
    u64 up = monoUs() / (1000000 / USER_HZ), idle[64] = {}, all = 0;
    int cpus = lxCpuCount() < 64 ? lxCpuCount() : 64, skip = smp::count() > 1 ? 1 : 0, n = 0;
    for (int i = 0; i < sched::maxThreads() && n < cpus + skip; ++i) {
        sched::ThreadInfo ti{};
        if (!sched::info(i, &ti) || !ti.used || !ti.idle) continue;
        if (n >= skip) { u64 v = hz(ti.ticks); idle[n - skip] = v < up ? v : up; }
        ++n;
    }
    for (int i = 0; i < cpus; ++i) all += idle[i];
    auto line = [&](u64 total, u64 free) { t.ch(' '); t.num(total - free); t.add(" 0 0 "); t.num(free); t.add(" 0 0 0 0 0 0\n"); };
    t.add("cpu "); line(up * (u64)cpus, all);
    for (int i = 0; i < cpus; ++i) { t.add("cpu"); t.num((u64)i); line(up, idle[i]); }
    t.add("intr 0\nctxt 0\nbtime "); t.num((nowUs() - monoUs()) / 1000000); t.add("\nprocesses 1\nprocs_running 1\nprocs_blocked 0\n");
}

void memText(Text& t) {
    u64 total = pmm::totalBytes() >> 10, free = pmm::freeBytes() >> 10, cache = fileCacheBytes() >> 10;
    auto row = [&](const char* k, u64 v) { t.add(k); t.num(v); t.add(" kB\n"); };
    row("MemTotal:       ", total); row("MemFree:        ", free); row("MemAvailable:   ", free + cache);
    row("Buffers:        ", 0); row("Cached:         ", cache); row("SwapCached:     ", 0); row("Shmem:          ", 0);
    row("SReclaimable:   ", 0); row("SwapTotal:      ", 0); row("SwapFree:       ", 0);
}

void globalText(Text& t, const char* f) {
    if (const char* s = sysctl(f)) { t.add(s); return; }
    if (!strcmp(f, "stat")) cpuStat(t);
    else if (!strcmp(f, "meminfo")) memText(t);
    else if (!strcmp(f, "uptime")) { t.num(monoUs() / 1000000); t.add(".00 0.00\n"); }
    else if (!strcmp(f, "loadavg")) t.add("0.00 0.00 0.00 1/1 1\n");
    else if (!strcmp(f, "version")) t.add("Linux version 6.1.0 (YvakOS)\n");
    else if (!strcmp(f, "mounts")) t.add(MOUNTS);
    else if (!strcmp(f, "filesystems")) t.add("\text4\nnodev\ttmpfs\nnodev\tproc\n");
}

void procFile(Text& t, const char* f, const Snap& s) {
    if (!strcmp(f, "stat")) statLine(t, s);
    else if (!strcmp(f, "status")) statusText(t, s);
    else if (!strcmp(f, "statm")) { t.num(s.vsize / PAGE); t.ch(' '); t.num(s.rss); t.add(" 0 0 0 0 0\n"); }
    else if (!strcmp(f, "comm")) { t.add(s.name); t.ch('\n'); }
    else if (!strcmp(f, "cmdline")) { t.add(s.exe[0] ? s.exe : s.name); t.ch(0); }
    else if (!strcmp(f, "cgroup")) t.add("0::/\n");
    else if (!strcmp(f, "oom_score_adj")) t.add("0\n");
    else if (!strcmp(f, "mounts")) t.add(MOUNTS);
    else if (!strcmp(f, "mountinfo")) t.add(MOUNTINFO);
    else if (!strcmp(f, "io")) t.add("rchar: 0\nwchar: 0\nsyscr: 0\nsyscw: 0\nread_bytes: 0\nwrite_bytes: 0\ncancelled_write_bytes: 0\n");
}

bool isFdDir(const Ref& r) { return r.pid && !strcmp(r.file, "fd"); }

void listDir(Text& t, const Ref& r) {
    t.entry(DT_DIR, "."); t.entry(DT_DIR, "..");
    if (!r.pid) {
        for (const char* const* f = GLOBAL; *f; ++f) t.entry(DT_REG, *f);
        t.entry(DT_LNK, "self");
        Guard g(g_procLk);
        forEachProc([](Proc* q, void* v) { static_cast<Text*>(v)->entry(DT_DIR, (u64)q->pid); }, &t);
        return;
    }
    Guard g(g_procLk);
    struct Ctx { int pid; Proc* p; } c{ r.pid, nullptr };
    forEachProc([](Proc* q, void* v) { auto* c = static_cast<Ctx*>(v); if (q->pid == c->pid) c->p = q; }, &c);
    if (!c.p) return;
    if (r.isTask) forEachTask(c.p, [](Task* k, void* v) { static_cast<Text*>(v)->entry(DT_DIR, (u64)k->tid); }, &t);
    else if (isFdDir(r)) {
        for (int i = 0; c.p->fds && i < MAX_FD; ++i) if (c.p->fds->f[i]) t.entry(DT_LNK, (u64)i);
    } else {
        for (const char* const* f = PER_PROC; *f; ++f) t.entry(DT_REG, *f);
        t.entry(DT_LNK, "exe"); t.entry(DT_DIR, "fd");
        if (!r.tid) t.entry(DT_DIR, "task");
    }
}
}  // namespace

ProcNode procNode(const char* lp) {
    Ref r;
    if (!parse(lp, r)) return PN_NONE;
    if (!r.pid) return !r.file[0] ? PN_DIR : listed(GLOBAL, r.file) || sysctl(r.file) ? PN_FILE : PN_NONE;
    bool dir = r.isTask || !r.file[0] || isFdDir(r);
    if (!dir && !listed(PER_PROC, r.file)) return PN_NONE;
    Guard g(g_procLk);
    struct Ctx { const Ref* r; bool ok; } c{ &r, false };
    forEachProc([](Proc* q, void* v) {
        auto* c = static_cast<Ctx*>(v);
        if (q->pid != c->r->pid) return;
        if (!c->r->tid) { c->ok = true; return; }
        forEachTask(q, [](Task* k, void* v) { auto* c = static_cast<Ctx*>(v); if (k->tid == c->r->tid) c->ok = true; }, v);
    }, &c);
    return !c.ok ? PN_NONE : dir ? PN_DIR : PN_FILE;
}

char* procText(const char* lp, u64& len) {
    Ref r;
    Text t;
    if (!t.b) return nullptr;
    if (parse(lp, r)) {
        if (r.isTask || !r.file[0] || isFdDir(r)) listDir(t, r);
        else if (!r.pid) globalText(t, r.file);
        else { Snap s = snap(r); if (s.found) procFile(t, r.file, s); }
    }
    len = t.n;
    return t.b;
}
}
