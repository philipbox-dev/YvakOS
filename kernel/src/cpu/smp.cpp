// ЫвакОС - запуск остальных ядер (см. smp.hpp).
#include "../lx/lx.hpp"
#include "idle.hpp"
#include "smp.hpp"
#include "fpu.hpp"
#include "gdt.hpp"
#include "interrupts.hpp"
#include "pit.hpp"
#include "pic.hpp"
#include "../power.hpp"
#include "../lib/klog.hpp"
#include "../limine.h"
#include "../mem/heap.hpp"
#include "../mem/vmm.hpp"
#include "../sched/sched.hpp"

extern "C" void idt_reload();

namespace yvak::smp {
namespace {
constexpr u32 MSR_APIC_BASE = 0x1B, MSR_X2APIC = 0x800;
constexpr u64 APIC_ENABLE = 1u << 11, APIC_X2 = 1u << 10;
constexpr u32 REG_ID = 0x20, REG_EOI = 0xB0, REG_SVR = 0xF0, REG_ICR_LOW = 0x300, REG_ICR_HIGH = 0x310;
constexpr u32 REG_LVT_TIMER = 0x320, REG_LVT_LINT0 = 0x350, REG_LVT_LINT1 = 0x360;
constexpr u32 REG_TIMER_INIT = 0x380, REG_TIMER_CUR = 0x390, REG_TIMER_DIV = 0x3E0;
constexpr u32 LVT_MASKED = 1u << 16, LVT_PERIODIC = 1u << 17;
constexpr u32 ICR_ALL_BUT_SELF = 3u << 18, ICR_PENDING = 1u << 12;
constexpr u32 TIMER_DIV_16 = 3;
constexpr u32 CALIBRATE_TICKS = 20;
constexpr u64 AP_STACK = 64 * 1024, AP_WAIT_MS = 500;
constexpr int APIC_IDS = 4096;

volatile u32* g_mmio = nullptr;
bool g_x2 = false;
volatile int g_online = 1;
volatile bool g_multi = false, g_go = false;
volatile u32 g_ticksPerMs = 0;
volatile int g_calibrating = 0;
int g_cpuOfApic[APIC_IDS];
u32 g_apicOf[MAX_CPU];
u64 g_stackTop[MAX_CPU];

u64 rdmsr(u32 m) { u32 a, d; asm volatile("rdmsr" : "=a"(a), "=d"(d) : "c"(m)); return ((u64)d << 32) | a; }
void wrmsr(u32 m, u64 v) { asm volatile("wrmsr" :: "c"(m), "a"((u32)v), "d"((u32)(v >> 32))); }

u32 rd(u32 reg) { return g_x2 ? (u32)rdmsr(MSR_X2APIC + (reg >> 4)) : g_mmio[reg / 4]; }
void wr(u32 reg, u32 v) { if (g_x2) wrmsr(MSR_X2APIC + (reg >> 4), v); else g_mmio[reg / 4] = v; }


// Сколько тактов таймера в миллисекунде, меряем по PIT первого ядра.
void calibrate() {
    int expected = 0;
    if (!__atomic_compare_exchange_n(&g_calibrating, &expected, 1, false, __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE)) {
        while (!g_ticksPerMs) asm volatile("pause");
        return;
    }
    wr(REG_TIMER_DIV, TIMER_DIV_16);
    wr(REG_LVT_TIMER, LVT_MASKED);
    u64 t0 = pit::ticks();
    while (pit::ticks() == t0) asm volatile("pause");
    t0 = pit::ticks();
    wr(REG_TIMER_INIT, 0xFFFFFFFFu);
    while (pit::ticks() - t0 < CALIBRATE_TICKS) asm volatile("pause");
    u32 spent = 0xFFFFFFFFu - rd(REG_TIMER_CUR);
    wr(REG_TIMER_INIT, 0);
    g_ticksPerMs = spent / CALIBRATE_TICKS;
}

[[noreturn]] void apMain(int cpu) {
    gdt::initCpu(cpu);
    idt_reload();
    lx::initCpu(cpu);
    fpu::initCpu();
    vmm::loadSpace(0);
    wr(REG_SVR, 0x100u | SPURIOUS_VECTOR);
    wr(REG_LVT_LINT0, LVT_MASKED);
    wr(REG_LVT_LINT1, LVT_MASKED);
    calibrate();
    // LETS GO!!!
    __atomic_add_fetch(&g_online, 1, __ATOMIC_RELEASE);
    while (!g_go) asm volatile("pause");
    wr(REG_TIMER_DIV, TIMER_DIV_16);
    wr(REG_LVT_TIMER, LVT_PERIODIC | TIMER_VECTOR);
    wr(REG_TIMER_INIT, g_ticksPerMs);
    asm volatile("sti");
    // Свой простой: как только появится работа, таймер заберёт ядро у этого цикла.
    idle::loop();
}

// Стек загрузчика живёт в памяти, которую мы не отслеживаем, поэтому сразу уходим на свой.
extern "C" [[noreturn]] void ap_entry_c(LIMINE_MP(info)* info) {
    int cpu = (int)info->extra_argument;
    u64 top = g_stackTop[cpu];
    asm volatile("mov %0, %%rsp; xor %%rbp, %%rbp; mov %1, %%edi; call *%2"
                 :: "r"(top), "r"(cpu), "r"(apMain) : "rdi", "memory");
    __builtin_unreachable();
}
}

namespace {
bool g_bspTick = false;

bool mapLapic() {
    if (g_x2 || g_mmio) return true;
    u64 base = rdmsr(MSR_APIC_BASE);
    if (!(base & APIC_ENABLE)) return false;
    g_x2 = (base & APIC_X2) != 0;
    if (!g_x2) g_mmio = static_cast<volatile u32*>(vmm::mapMmio(base & ~0xFFFull, 4096));
    return g_x2 || g_mmio;
}

// Тактов таймера APIC (делитель 16) в миллисекунде без 8254.
u32 lapicPerMs() {
    if (power::pmTimerPort()) {
        wr(REG_TIMER_DIV, TIMER_DIV_16);
        wr(REG_LVT_TIMER, LVT_MASKED);
        wr(REG_TIMER_INIT, 0xFFFFFFFFu);
        power::pmDelayUs(10000);
        u32 spent = 0xFFFFFFFFu - rd(REG_TIMER_CUR);
        wr(REG_TIMER_INIT, 0);
        if (spent > 1000) return spent / 10;
    }
    u32 a, b, c, d;
    asm volatile("cpuid" : "=a"(a), "=b"(b), "=c"(c), "=d"(d) : "a"(0), "c"(0));
    u32 maxLeaf = a;
    if (maxLeaf >= 0x15) {      // у Intel с Skylake таймер APIC идёт от кварца
        asm volatile("cpuid" : "=a"(a), "=b"(b), "=c"(c), "=d"(d) : "a"(0x15), "c"(0));
        if (c) return c / 16 / 1000;
    }
    if (maxLeaf >= 0x16) {
        asm volatile("cpuid" : "=a"(a), "=b"(b), "=c"(c), "=d"(d) : "a"(0x16), "c"(0));
        if (c & 0xFFFF) return (c & 0xFFFF) * 1000 / 16;
    }
    return 100000 / 16;         // шина 100 МГц
}
}

bool startBspTick(u32 hz) {
    if (!hz || !mapLapic()) return false;
    wr(REG_SVR, 0x100u | SPURIOUS_VECTOR);
    u32 perMs = lapicPerMs();
    if (!perMs) return false;
    pic::setMask(0, true);
    wr(REG_TIMER_DIV, TIMER_DIV_16);
    wr(REG_LVT_TIMER, LVT_PERIODIC | BSP_TICK_VECTOR);
    u32 init = (u32)((u64)perMs * 1000 / hz);
    wr(REG_TIMER_INIT, init ? init : 1);
    g_bspTick = true;
    return true;
}

bool bspTickActive() { return g_bspTick; }

int count() { return g_online; }

int index() { return g_multi ? gdt::cpuIndex() : 0; }

void eoi() { wr(REG_EOI, 0); }

namespace {
constexpr u32 ICR_FIXED = 0;
constexpr u64 TLB_WAIT_SPINS = 200000000;   // около секунды: дальше только запись в журнал

struct alignas(64) TlbBox { volatile u64 req = 0, done = 0; };
TlbBox g_tlb[MAX_CPU];
volatile u64 g_cr3[MAX_CPU];

void sendIpi(int cpu, u8 vector) {
    u64 fl; asm volatile("pushfq; pop %0; cli" : "=r"(fl) :: "memory");
    u32 dest = g_apicOf[cpu];
    if (g_x2) {
        wrmsr(MSR_X2APIC + (REG_ICR_LOW >> 4), ((u64)dest << 32) | ICR_FIXED | vector);
    } else {
        while (rd(REG_ICR_LOW) & ICR_PENDING) asm volatile("pause");
        wr(REG_ICR_HIGH, dest << 24);
        wr(REG_ICR_LOW, ICR_FIXED | vector);
    }
    if (fl & (1u << 9)) asm volatile("sti" ::: "memory");
}

void reloadCr3() {
    u64 v; asm volatile("mov %%cr3, %0" : "=r"(v));
    asm volatile("mov %0, %%cr3" :: "r"(v) : "memory");
}

// Ответить на все просьбы, пришедшие к этому ядру: сброс полный, он покрывает любые адреса.
void serveTlb(int me) {
    u64 r = __atomic_load_n(&g_tlb[me].req, __ATOMIC_ACQUIRE);
    if (r == __atomic_load_n(&g_tlb[me].done, __ATOMIC_ACQUIRE)) return;
    reloadCr3();
    __atomic_store_n(&g_tlb[me].done, r, __ATOMIC_RELEASE);
}
}

void kick(int cpu) { if (g_multi && cpu >= 0 && cpu < g_online && cpu != index()) sendIpi(cpu, KICK_VECTOR); }

void noteCr3(u64 cr3) { g_cr3[index()] = cr3; }

void onTlbIpi() { serveTlb(index()); }

void flushTlbOthers(u64 cr3) {
    if (!g_multi || !cr3) return;
    constexpr u64 ADDR = 0x000FFFFFFFFFF000ull;
    cr3 &= ADDR;
    // Запись в таблицу страниц должна стать видна до того, как смотрим, у кого что стоит:
    // кто загрузит пространство позже, прочтёт уже новую запись.
    asm volatile("mfence" ::: "memory");
    int me = index(), n = g_online;
    u64 want[MAX_CPU] = {};
    for (int c = 0; c < n; ++c) {
        if (c == me || (g_cr3[c] & ADDR) != cr3) continue;
        want[c] = __atomic_add_fetch(&g_tlb[c].req, 1, __ATOMIC_ACQ_REL);
        sendIpi(c, TLB_VECTOR);
    }
    for (int c = 0; c < n; ++c) {
        if (!want[c]) continue;
        u64 spins = 0;
        while (__atomic_load_n(&g_tlb[c].done, __ATOMIC_ACQUIRE) < want[c]) {
            // Пока ждём (а прерывания могут быть закрыты), отвечаем на чужие просьбы к нам,
            // иначе два ядра, просящие друг друга, ждали бы вечно.
            serveTlb(me);
            asm volatile("pause");
            if (++spins == TLB_WAIT_SPINS) {
                klog::f("tlb: ядро %d не отвечает на сброс\n", c);
                break;
            }
        }
    }
}

void haltOthers() {
    if (!g_multi) return;
    // В x2APIC ICR - один 64-битный MSR, отдельной старшей половины (0x831) нет.
    if (g_x2) { wrmsr(MSR_X2APIC + (REG_ICR_LOW >> 4), ICR_ALL_BUT_SELF | HALT_VECTOR); return; }
    wr(REG_ICR_HIGH, 0);
    wr(REG_ICR_LOW, ICR_ALL_BUT_SELF | HALT_VECTOR);
}

void start(const void* response) {
    auto* r = static_cast<const LIMINE_MP(response)*>(response);
    if (!r || r->cpu_count < 2) { klog::f("ЫвакСмена: ядро одно\n"); return; }
    if (!mapLapic()) { klog::f("ЫвакСмена: локальный APIC выключен, работаю на одном ядре\n"); return; }

    int next = 1, started = 1;
    for (u64 i = 0; i < r->cpu_count && next < MAX_CPU; ++i) {
        LIMINE_MP(info)* info = r->cpus[i];
        if (info->lapic_id == r->bsp_lapic_id || info->lapic_id >= APIC_IDS) continue;
        void* stack = heap::kmalloc(AP_STACK);
        if (!stack) break;
        g_stackTop[next] = ((u64)stack + AP_STACK) & ~(u64)0xF;
        if (sched::addCpu(next, g_stackTop[next]) < 0) { heap::kfree(stack); break; }
        g_cpuOfApic[info->lapic_id] = next;
        g_apicOf[next] = info->lapic_id;
        info->extra_argument = (u64)next;
        ++next;
    }
    g_cpuOfApic[r->bsp_lapic_id] = 0;
    g_apicOf[0] = r->bsp_lapic_id;
    for (u64 i = 0; i < r->cpu_count; ++i) {
        LIMINE_MP(info)* info = r->cpus[i];
        if (info->lapic_id == r->bsp_lapic_id || !info->extra_argument) continue;
        __atomic_store_n(&info->goto_address, (limine_goto_address)ap_entry_c, __ATOMIC_SEQ_CST);
        ++started;
    }
    u64 t0 = pit::ticks();
    while (g_online < started && pit::ticks() - t0 < AP_WAIT_MS) asm volatile("pause");
    g_multi = true;
    g_go = true;
    klog::f("ЫвакСмена: ядер всего %llu, запущено %d\n", r->cpu_count, g_online);
}
}
