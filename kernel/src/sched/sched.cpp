// ЫвакОС - реализация планировщика.

#include "sched.hpp"
#include "../cpu/idle.hpp"
#include "../lib/lock.hpp"
#include "../lib/mutex.hpp"
#include "../lib/held_locks.hpp"
#include "../mem/heap.hpp"
#include "../cpu/gdt.hpp"
#include "../mem/vmm.hpp"
#include "../cpu/fpu.hpp"
#include "../cpu/pit.hpp"
#include "../cpu/smp.hpp"
#include "../lib/string.h"

namespace yvak::sched {
using yvak::u64;
using Registers = yvak::interrupts::Registers;

namespace {
constexpr int  MAX_THREADS = 1024;  // у программ Linux потоков много: WebKit и sing-box вместе съедали все 256
constexpr u64  STACK_SIZE = 32 * 1024;

constexpr u64  CANARY = 0x59564B5354414B21ull;

constexpr int kNameCap = 40;

struct Thread {
    u64  rsp = 0;
    void* stack = nullptr;
    u64  stackSize = 0;
    u64  kstackTop = 0;
    void* owner = nullptr;
    u64  cr3 = 0;
    u64  fsBase = 0;     // FS программы Linux (TLS), ставится при переключении
    u64  gsBase = 0;     // GS программы Linux: песочница WebAssembly в Firefox
    bool used = false;
    char name[kNameCap] = "";
    u64  ticks = 0;
    int  weight = 1;
    u64  wakeTick = 0;   // спит, пока счётчик тиков этого не достигнет
    // Какому ядру принадлежит: по умолчанию первому. Многое в ядре писалось в расчёте
    // на одно ядро, поэтому на другие потоки переводят по одному и осознанно.
    // Набор разрешённых ядер битами: по умолчанию только первое.
    u32  cpus = 1;
    bool idle = false;
    bool urgent = false; // берётся раньше обычных (setUrgent)
    volatile bool onCpu = false;
    HeldLocks held;      // замки, которые поток держит сейчас

    alignas(fpu::STATE_ALIGN) u8 fpuState[fpu::STATE_SIZE] = {};
};

Thread g_threads[MAX_THREADS];
int  g_count = 0;
struct PerCpu { int current = 0; int slice = 0; int release = -1; };
PerCpu g_cpu[smp::MAX_CPU];
volatile int g_lock = 0;
bool g_enabled = false;
volatile u64 g_tickNo = 0;
// Срочные потоки отдельным списком: перебирать ради них всю таблицу на каждом тике
// каждого ядра слишком дорого, их всего несколько.
constexpr int MAX_URGENT = 16;
int g_urgent[MAX_URGENT];
int g_nUrgent = 0;

inline PerCpu& me() { return g_cpu[smp::index()]; }

constexpr u32 MSR_FS_BASE = 0xC0000100, MSR_GS_BASE = 0xC0000101;
inline void writeBase(u32 msr, u64 v) {
    asm volatile("wrmsr" :: "c"(msr), "a"((u32)v), "d"((u32)(v >> 32)));
}

void lockSched() { while (__atomic_exchange_n(&g_lock, 1, __ATOMIC_ACQUIRE)) asm volatile("pause"); }
void unlockSched() { __atomic_store_n(&g_lock, 0, __ATOMIC_RELEASE); }

// Читать своё ядро и его поток надо без прерываний, иначе нас могут перенести между делом.
inline int currentId() {
    u64 fl;
    asm volatile("pushfq; pop %0; cli" : "=r"(fl) :: "memory");
    int id = me().current;
    if (fl & (1u << 9)) asm volatile("sti" ::: "memory");
    return id;
}
}

void init() {
    g_threads[0].used = true;
    g_threads[0].rsp = 0;
    g_threads[0].kstackTop = gdt::kernelStackTop();
    g_threads[0].idle = true;
    g_threads[0].cpus = 1;
    g_threads[0].onCpu = true;
    g_count = 1;
    g_cpu[0].current = 0;
    if (fpu::available()) fpu::initState(g_threads[0].fpuState);
    setName(0, "ядро (простой)");
}

int create(Entry fn, u64 stackBytes) {
    // Потоки заводят и с других ядер (исполнители программ Linux): номер - под замком.
    static Lock createLk;
    Guard cg(createLk);
    // До init таблицы ещё нет: поток получил бы номер 0, то есть место простоя первого ядра.
    if (!g_count || g_count >= MAX_THREADS) return -1;
    if (stackBytes < STACK_SIZE) stackBytes = STACK_SIZE;

    void* stack = heap::kmalloc(stackBytes);
    if (!stack) return -1;
    for (int i = 0; i < 8; ++i) static_cast<u64*>(stack)[i] = CANARY;

    u64 top = (reinterpret_cast<u64>(stack) + stackBytes) & ~(u64)0xF;
    auto* frame = reinterpret_cast<Registers*>(top - sizeof(Registers));
    memset(frame, 0, sizeof(Registers));

    frame->rip    = reinterpret_cast<u64>(fn);
    frame->cs     = 0x08;
    frame->ss     = 0x10;
    frame->rflags = 0x202;

    frame->rsp    = top - 8;
    frame->vector = 0;
    frame->error_code = 0;

    int id = g_count++;
    g_threads[id].stack = stack;
    g_threads[id].stackSize = stackBytes;
    g_threads[id].rsp = reinterpret_cast<u64>(frame);
    g_threads[id].kstackTop = top;
    g_threads[id].owner = nullptr;
    g_threads[id].held.clear();
    g_threads[id].used = true;
    if (fpu::available()) fpu::initState(g_threads[id].fpuState);
    return id;
}

void start() { g_enabled = true; }

int addCpu(int cpu, u64 stackTop) {
    if (g_count >= MAX_THREADS || cpu <= 0 || cpu >= smp::MAX_CPU) return -1;
    int id = g_count++;
    Thread& t = g_threads[id];
    t.used = true;
    t.idle = true;
    t.onCpu = true;
    t.cpus = 1u << cpu;
    t.kstackTop = stackTop;
    if (fpu::available()) fpu::initState(t.fpuState);
    setName(id, "ядро (простой)");
    g_cpu[cpu].current = id;
    return id;
}

void setAnyCpu(int id) { if (id >= 0 && id < g_count) g_threads[id].cpus = ~0u; }
void setCpu(int id, int cpu) { if (id >= 0 && id < g_count && cpu >= 0 && cpu < smp::count()) g_threads[id].cpus = 1u << cpu; }
void setCpuMask(int id, u32 mask) {
    u32 online = smp::count() >= 32 ? ~0u : (1u << smp::count()) - 1;
    if (id >= 0 && id < g_count && (mask & online)) g_threads[id].cpus = mask & online;
}
// Разбудить спящий (nap) поток раньше срока: следующий выбор планировщика его увидит.
void wake(int id) {
    if (id < 0 || id >= g_count) return;
    Thread& t = g_threads[id];
    bool slept = t.wakeTick > g_tickNo;
    t.wakeTick = 0;
    if (!slept || t.onCpu) return;
    // Ядро, которое сейчас в простое, подберёт поток сразу (иначе ждал бы до 1 мс тика).
    int n = smp::count(), self = smp::index();
    for (int c = 0; c < n; ++c) {
        if (c == self || !(t.cpus & (1u << c))) continue;
        if (g_threads[g_cpu[c].current].idle) { smp::kick(c); return; }
    }
}

bool resetThread(int id, Entry fn) {
    if (id <= 0 || id >= g_count || !g_threads[id].used || g_threads[id].onCpu) return false;
    void* stack = g_threads[id].stack;
    if (!stack) return false;
    u64 flags; asm volatile("pushfq; pop %0; cli" : "=r"(flags));
    u64 top = (reinterpret_cast<u64>(stack) + g_threads[id].stackSize) & ~(u64)0xF;
    auto* frame = reinterpret_cast<Registers*>(top - sizeof(Registers));
    memset(frame, 0, sizeof(Registers));
    frame->rip = reinterpret_cast<u64>(fn);
    frame->cs = 0x08; frame->ss = 0x10; frame->rflags = 0x202; frame->rsp = top - 8;
    g_threads[id].rsp = reinterpret_cast<u64>(frame);
    g_threads[id].kstackTop = top;
    g_threads[id].held.clear();
    if (flags & (1u << 9)) asm volatile("sti");
    return true;
}

namespace {
// Держит ли поток id замок до сих пор: отпустить его мог и другой поток.
bool stillOwned(void* l, HeldKind k, int id) {
    if (k == HELD_MUTEX) return static_cast<Mutex*>(l)->owner == id;
    return static_cast<Lock*>(l)->owner == id;
}

// Список замков меняют только с выключенными прерываниями: обработчик прерывания на
// этом же потоке тоже берёт замки.
struct IrqOff {
    u64 fl;
    IrqOff() { asm volatile("pushfq; pop %0; cli" : "=r"(fl) :: "memory"); }
    ~IrqOff() { if (fl & (1u << 9)) asm volatile("sti" ::: "memory"); }
};
}

int noteLocked(void* lock, u8 kind) {
    // Всё записано, товарищ
    IrqOff off;
    int id = me().current;
    HeldLocks& h = g_threads[id].held;
    if (!h.push(lock, static_cast<HeldKind>(kind))) {
        h.sweep([id](void* l, HeldKind k) { return stillOwned(l, k, id); });
        h.push(lock, static_cast<HeldKind>(kind));
    }
    return id;
}

void noteUnlocked(void* lock, u8 kind, int owner) {
    IrqOff off;
    int id = me().current;
    if (id == owner) g_threads[id].held.remove(lock, static_cast<HeldKind>(kind));
}

int releaseHeld() {
    IrqOff off;
    int id = me().current;
    HeldLocks& h = g_threads[id].held;
    int released = 0;
    // Замки покойного - в общее пользование
    for (int i = h.n - 1; i >= 0; --i) {
        if (!stillOwned(h.lock[i], static_cast<HeldKind>(h.kind[i]), id)) continue;
        if (h.kind[i] == HELD_MUTEX) {
            auto* m = static_cast<Mutex*>(h.lock[i]);
            m->depth = 0;
            m->owner = -1;
        } else {
            auto* l = static_cast<Lock*>(h.lock[i]);
            l->owner = -1;
            asm volatile("" ::: "memory");
            l->v = 0;
        }
        ++released;
    }
    h.clear();
    return released;
}

void  setOwner(int id, void* owner) { if (id >= 0 && id < g_count) g_threads[id].owner = owner; }
void  setCr3(int id, u64 pml4Phys) { if (id >= 0 && id < g_count) g_threads[id].cr3 = pml4Phys; }
// FS своего потока: запоминаем и ставим сразу (зовут из самого потока).
void  setFsBase(u64 v) {
    u64 fl; asm volatile("pushfq; pop %0; cli" : "=r"(fl) :: "memory");
    g_threads[me().current].fsBase = v;
    writeBase(MSR_FS_BASE, v);
    if (fl & (1u << 9)) asm volatile("sti" ::: "memory");
}
void  setGsBase(u64 v) {
    u64 fl; asm volatile("pushfq; pop %0; cli" : "=r"(fl) :: "memory");
    g_threads[me().current].gsBase = v;
    writeBase(MSR_GS_BASE, v);
    if (fl & (1u << 9)) asm volatile("sti" ::: "memory");
}
u64 gsBase() { return g_threads[currentId()].gsBase; }
u64 fsBase() { return g_threads[currentId()].fsBase; }
u64 kernelStackTop(int id) { return id >= 0 && id < g_count ? g_threads[id].kstackTop : 0; }
void* currentOwner() { return g_threads[currentId()].owner; }

namespace {
volatile u64 g_busyTick = 0;

// Срочный поток, готовый идти на этом ядре. Уступивший (yield) не считается: он ждёт
// кого-то, и если взять его снова, этот кто-то так и не получит ядро.
int pickUrgent(int cpu, int cur, bool yielded) {
    static int rr[smp::MAX_CPU];
    int nu = g_nUrgent;
    for (int j = 0; j < nu; ++j) {
        int slot = (rr[cpu] + 1 + j) % nu;
        int k = g_urgent[slot];
        Thread& t = g_threads[k];
        if (!t.used || !(t.cpus & (1u << cpu))) continue;
        if (t.wakeTick > g_tickNo || (t.onCpu && k != cur)) continue;
        if (yielded && k == cur) continue;
        rr[cpu] = slot;
        return k;
    }
    return -1;
}

void* switchNext(Registers* r, bool yielded) {
    int cpu = smp::index();
    PerCpu& c = g_cpu[cpu];
    Thread& prev = g_threads[c.current];
    prev.rsp = reinterpret_cast<u64>(r);
    if (prev.stack && static_cast<u64*>(prev.stack)[0] != CANARY)
        interrupts::panicReason(r, "переполнение стека потока");

    // Простой получает процессор, только когда он больше никому не нужен. Раньше круг
    // шёл по всем подряд, а ждущие потоки сидели в hlt прямо в своём кванте: интерфейс
    // при шести спящих соседях жил на шестой части процессора.
    lockSched();
    int n = g_nUrgent ? pickUrgent(cpu, c.current, yielded) : -1, own = -1;
    for (int i = 1; n < 0 && i <= g_count; ++i) {
        int k = (c.current + i) % g_count;
        Thread& t = g_threads[k];
        if (!t.used || !(t.cpus & (1u << cpu))) continue;
        if (t.idle) { own = k; continue; }
        if (t.wakeTick > g_tickNo || (t.onCpu && k != c.current)) continue;
        n = k;
        break;
    }
    if (n < 0) n = own;
    if (n < 0) n = c.current;
    Thread& next = g_threads[n];
    next.onCpu = true;
    unlockSched();
    if (n == c.current) return r;

    if (fpu::available()) { fpu::save(prev.fpuState); fpu::restore(next.fpuState); }
    if (prev.fsBase != next.fsBase) writeBase(MSR_FS_BASE, next.fsBase);
    if (prev.gsBase != next.gsBase) writeBase(MSR_GS_BASE, next.gsBase);
    // Прежний поток отпускаем только с нового стека, это делает sched_after_switch:
    // пока мы на его стеке, другое ядро запускать его не должно.
    c.release = c.current;
    c.current = n;
    gdt::setKernelStack(next.kstackTop);
    vmm::loadSpace(next.cr3);
    return reinterpret_cast<void*>(next.rsp);
}
}

extern "C" void sched_after_switch() {
    PerCpu& c = g_cpu[smp::index()];
    if (c.release >= 0) { g_threads[c.release].onCpu = false; c.release = -1; }
}

extern "C" char __text_start[], __text_end[];

namespace {
CpuSample g_samples[SAMPLE_RING];
volatile u64 g_sampleNo = 0;

bool isText(u64 a) { return a >= (u64)__text_start && a < (u64)__text_end; }

// Адреса кода на стеке от rsp вверх, не дальше верха стека потока.
void scanStack(const Thread& t, u64 rsp, u64* out, int cap) {
    for (int i = 0; i < cap; ++i) out[i] = 0;
    u64 top = rsp + 256;
    u64 lo = (u64)t.stack, hi = lo + t.stackSize;
    if (t.stack && rsp >= lo && rsp < hi) top = hi;
    else if (t.kstackTop && rsp < t.kstackTop && t.kstackTop - rsp < 0x10000) top = t.kstackTop;
    int n = 0;
    for (u64 p = rsp & ~7ull; p + 8 <= top && p < rsp + 4096 && n < cap; p += 8) {
        u64 v = *reinterpret_cast<const u64*>(p);
        if (isText(v)) out[n++] = v;
    }
}

void recordSample(int id, const Registers* r) {
    CpuSample& s = g_samples[g_sampleNo % SAMPLE_RING];
    s.rip = r->rip;
    s.thread = id;
    if ((r->cs & 3) == 0) scanStack(g_threads[id], r->rsp, s.ret, SAMPLE_RET);
    else for (u64& v : s.ret) v = 0;
    __atomic_add_fetch(&g_sampleNo, 1, __ATOMIC_RELEASE);
}
}  // namespace

u64 sampleCount() { return __atomic_load_n(&g_sampleNo, __ATOMIC_ACQUIRE); }

bool sampleAt(u64 idx, CpuSample* out) {
    u64 n = sampleCount();
    if (idx >= n || n - idx > SAMPLE_RING - 16) return false;
    *out = g_samples[idx % SAMPLE_RING];
    return true;
}

bool threadPc(int id, CpuSample* out) {
    if (id < 0 || id >= g_count || !g_threads[id].used || g_threads[id].onCpu || !g_threads[id].rsp) return false;
    const auto* r = reinterpret_cast<const Registers*>(g_threads[id].rsp);
    out->rip = r->rip;
    out->thread = id;
    if ((r->cs & 3) == 0) scanStack(g_threads[id], r->rsp, out->ret, SAMPLE_RET);
    else for (u64& v : out->ret) v = 0;
    return true;
}

void* onTimer(Registers* r) {
    PerCpu& c = me();
    Thread& t = g_threads[c.current];
    t.ticks++;
    idle::tick((int)(&c - g_cpu), !t.idle);
    if (&c == &g_cpu[0]) recordSample(c.current, r);
    // Время считает только первое ядро, у него настоящий таймер.
    if (&c == &g_cpu[0]) ++g_tickNo;
    if (!g_enabled || g_count < 2) return r;

    if (++c.slice < t.weight) return r;
    c.slice = 0;

    if (!t.idle) g_busyTick = g_tickNo;
    return switchNext(r, false);
}

void* onYield(Registers* r) {
    if (!g_enabled || g_count < 2) return r;
    me().slice = 0;
    return switchNext(r, true);
}

void yield() { asm volatile("int $0x81" ::: "memory"); }

void nap(u32 ms) {
    // До запуска планировщика переключаться не на кого.
    if (!g_enabled) {
        for (u32 t = pit::hz() ? ms * pit::hz() / 1000 + 1 : 1; t; --t) asm volatile("hlt");
        return;
    }
    g_threads[currentId()].wakeTick = g_tickNo + (ms * pit::hz() + 999) / 1000;
    yield();
}

void napUnless(const volatile bool& flag, u32 ms) {
    if (!g_enabled) { nap(ms); return; }
    volatile u64& tick = g_threads[currentId()].wakeTick;
    tick = g_tickNo + (ms * pit::hz() + 999) / 1000;
    // Флаг смотрим после того, как объявили себя спящими: иначе пробуждение между
    // проверкой и сном терялось бы на весь срок.
    __atomic_thread_fence(__ATOMIC_SEQ_CST);
    if (flag) { tick = 0; return; }
    yield();
}

bool busy() { return g_tickNo - g_busyTick <= 2; }

int threadCount() { return g_count; }

const char* currentName() { int c = currentId(); return g_threads[c].name[0] ? g_threads[c].name : "?"; }
bool stackOk() {
    const Thread& t = g_threads[currentId()];
    return !t.stack || static_cast<const u64*>(t.stack)[0] == CANARY;
}
int current()     { return currentId(); }

void setName(int id, const char* name) {
    if (id < 0 || id >= g_count || !name) return;
    int i = 0;
    for (; i < kNameCap - 1 && name[i]; ++i) g_threads[id].name[i] = name[i];
    g_threads[id].name[i] = 0;
}

void setWeight(int id, int slices) {
    if (id < 0 || id >= g_count) return;
    if (slices < 1) slices = 1;
    if (slices > 16) slices = 16;
    g_threads[id].weight = slices;
}

void setUrgent(int id) {
    if (id <= 0 || id >= g_count || g_threads[id].urgent) return;
    lockSched();
    if (g_nUrgent < MAX_URGENT) { g_threads[id].urgent = true; g_urgent[g_nUrgent++] = id; }
    unlockSched();
}

int maxThreads() { return MAX_THREADS; }

bool info(int id, ThreadInfo* out) {
    if (id < 0 || id >= g_count || !g_threads[id].used || !out) return false;
    out->name   = g_threads[id].name;
    out->owner  = g_threads[id].owner;
    out->ticks  = g_threads[id].ticks;
    out->weight = g_threads[id].weight;
    out->used   = g_threads[id].used;
    out->idle   = g_threads[id].idle;
    out->onCpu  = g_threads[id].onCpu;
    out->held   = g_threads[id].held.n;
    out->firstHeld = g_threads[id].held.n ? g_threads[id].held.lock[0] : nullptr;
    return true;
}

int loadPct(LoadProbe& prev) {
    u64 busy = 0, total = 0;
    for (int i = 0; i < g_count; ++i) {
        if (!g_threads[i].used) continue;
        total += g_threads[i].ticks;
        if (!g_threads[i].idle) busy += g_threads[i].ticks;
    }
    u64 db = busy - prev.busy, dt = total - prev.total;
    prev.busy = busy; prev.total = total;
    if (!dt || db > dt) return 0;
    return (int)(db * 100 / dt);
}
}
