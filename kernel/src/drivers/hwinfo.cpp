// ЫвакОС - реализация опроса железа.
//
// Осторожность здесь важнее полноты: rdmsr по несуществующему регистру - это
// #GP и паника ядра. Поэтому НИ ОДИН MSR не читается без разрешения от CPUID,
// а под гипервизором вся эта часть отключается целиком: QEMU про биты
// возможностей врёт охотнее, чем железо.
#include "hwinfo.hpp"
#include "pci.hpp"
#include "../cpu/pit.hpp"
#include "../lib/string.h"

namespace yvak::hw {

using namespace yvak;

namespace {

// Своё сравнение строк: strcmp в ядре нет, а нужен он тут ровно дважды.
bool sameStr(const char* a, const char* b) {
    int i = 0;
    for (; a[i] && b[i]; ++i) if (a[i] != b[i]) return false;
    return a[i] == b[i];
}

Cpu  g_cpu{};
Live g_live{};
Gpu  g_gpu{};
bool g_ready = false;

// Предыдущий срез счётчиков - живые значения считаются как приросты.
u64 g_pAperf = 0, g_pMperf = 0, g_pTsc = 0;
u64 g_pCyc = 0, g_pIns = 0, g_pBr = 0, g_pMiss = 0;

struct Regs { u32 a, b, c, d; };
Regs cpuid(u32 leaf, u32 sub = 0) {
    Regs r;
    asm volatile("cpuid" : "=a"(r.a), "=b"(r.b), "=c"(r.c), "=d"(r.d) : "a"(leaf), "c"(sub));
    return r;
}

u64 rdtsc() {
    u32 lo, hi;
    asm volatile("rdtsc" : "=a"(lo), "=d"(hi));
    return ((u64)hi << 32) | lo;
}

// Вызывать ТОЛЬКО после проверки соответствующего бита CPUID.
u64 rdmsr(u32 msr) {
    u32 lo, hi;
    asm volatile("rdmsr" : "=a"(lo), "=d"(hi) : "c"(msr));
    return ((u64)hi << 32) | lo;
}
void wrmsr(u32 msr, u64 v) {
    asm volatile("wrmsr" :: "c"(msr), "a"((u32)v), "d"((u32)(v >> 32)));
}

// ---- MSR, которые нам нужны ----
constexpr u32 MSR_MPERF = 0xE7, MSR_APERF = 0xE8;
// Счётчики производительности ядра AMD (Family 15h+): по паре регистров на счётчик.
constexpr u32 MSR_AMD_PERF_CTL = 0xC0010200;
constexpr u32 MSR_AMD_PERF_CTR = 0xC0010201;

// Событие для PerfEvtSel: младшие 8 бит номера, маска единиц, USR|OS|EN.
u64 amdEvent(u32 event, u32 umask) {
    return (u64)(event & 0xFF) | ((u64)umask << 8)
         | (1ull << 16) | (1ull << 17) | (1ull << 22)      // USR, OS, EN
         | ((u64)((event >> 8) & 0xF) << 32);              // старшие биты номера события
}

// ---- Температура AMD Zen ----
// Читается не MSR, а регистром SMN через окно в конфигурации PCI 0:0.0:
// в 0x60 кладём адрес, из 0x64 забираем данные. Регистр 0x00059800 -
// SMU::THM::THM_TCON_CUR_TMP, там сырое значение Tctl.
constexpr u32 SMN_THM_TCON_CUR_TMP = 0x00059800;
bool zenTemp(int& outC) {
    pci::write32(0, 0, 0, 0x60, SMN_THM_TCON_CUR_TMP);
    u32 v = pci::read32(0, 0, 0, 0x64);
    if (v == 0 || v == 0xFFFFFFFF) return false;
    u32 raw = (v >> 21) & 0x7FF;                 // CurTmp: 11 бит, шаг 0,125 градуса
    int t = (int)(raw * 125) / 1000;
    if (v & (1u << 19)) t -= 49;                 // выбран расширенный диапазон
    if (t < -50 || t > 150) return false;        // явная чушь - лучше промолчать
    outC = t;
    return true;
}

// ---- Частота TSC ----
// Меряем по PIT: он тикает от кварца и о частоте процессора ничего не знает.
u64 measureTsc() {
    u64 hz = pit::hz() ? pit::hz() : 100;
    u64 want = hz / 20;                          // окно ~50 мс
    if (!want) want = 1;
    u64 t0 = pit::ticks();
    while (pit::ticks() == t0) asm volatile("pause");   // дождаться границы тика
    u64 start = rdtsc(), s0 = pit::ticks();
    while (pit::ticks() - s0 < want) asm volatile("pause");
    u64 dt = rdtsc() - start;
    return dt * hz / want;
}

void copyBrand() {
    if (cpuid(0x80000000).a < 0x80000004) { g_cpu.brand[0] = 0; return; }
    u32* p = reinterpret_cast<u32*>(g_cpu.brand);
    for (u32 leaf = 0x80000002; leaf <= 0x80000004; ++leaf) {
        Regs r = cpuid(leaf);
        *p++ = r.a; *p++ = r.b; *p++ = r.c; *p++ = r.d;
    }
    g_cpu.brand[48] = 0;
}

void readCaches() {
    Regs e = cpuid(0x80000000);
    if (e.a >= 0x80000006) {
        Regs c5 = cpuid(0x80000005);             // L1: размеры в КиБ прямо в старшем байте
        g_cpu.l1d = (c5.c >> 24) & 0xFF;
        g_cpu.l1i = (c5.d >> 24) & 0xFF;
        Regs c6 = cpuid(0x80000006);
        g_cpu.l2 = (c6.c >> 16) & 0xFFFF;
        g_cpu.l3 = ((c6.d >> 18) & 0x3FFF) * 512;
    }
}

void readTopology() {
    g_cpu.threads = (int)((cpuid(1).b >> 16) & 0xFF);
    g_cpu.cores = g_cpu.threads;
    // Число физических ядер: у AMD - CPUID 0x80000008, у Intel - лист 4.
    if (sameStr(g_cpu.vendor, "AuthenticAMD") && cpuid(0x80000000).a >= 0x80000008)
        g_cpu.cores = (int)((cpuid(0x80000008).c & 0xFF) + 1);
    else if (cpuid(0).a >= 4)
        g_cpu.cores = (int)(((cpuid(4, 0).a >> 26) & 0x3F) + 1);
    if (g_cpu.cores < 1) g_cpu.cores = 1;
    if (g_cpu.threads < g_cpu.cores) g_cpu.threads = g_cpu.cores;
}

void setupPmu() {
    if (!g_cpu.havePmu) return;
    // Четыре счётчика: такты, инструкции, переходы, промахи предсказания.
    // Номера событий - из документации AMD на Family 17h/19h.
    wrmsr(MSR_AMD_PERF_CTL + 0, amdEvent(0x76, 0x00));   // такты вне остановки
    wrmsr(MSR_AMD_PERF_CTL + 2, amdEvent(0xC0, 0x00));   // выполненные инструкции
    wrmsr(MSR_AMD_PERF_CTL + 4, amdEvent(0xC2, 0x00));   // выполненные переходы
    wrmsr(MSR_AMD_PERF_CTL + 6, amdEvent(0xC3, 0x00));   // переходы, предсказанные неверно
}

const char* pciVendorName(u16 v) {
    switch (v) {
    case 0x10DE: return "NVIDIA";
    case 0x1002: return "AMD / ATI";
    case 0x8086: return "Intel";
    case 0x1234: return "QEMU (эмуляция)";
    case 0x15AD: return "VMware";
    case 0x1AF4: return "virtio";
    default:     return "неизвестный";
    }
}

void probeGpu() {
    pci::Device d = pci::find(0x03, 0x00);              // VGA-совместимый контроллер
    if (!d.valid) d = pci::find(0x03, 0x02);            // 3D-контроллер без VGA
    if (!d.valid) { g_gpu.found = false; return; }
    g_gpu.found = true;
    g_gpu.vendor = d.vendor;
    g_gpu.device = d.device;
    g_gpu.vendorName = pciVendorName(d.vendor);
    // Размер апертуры: самый большой BAR. Определяем записью всех единиц и
    // чтением обратно - младшие нули показывают выравнивание, то есть размер.
    u64 best = 0;
    for (int i = 0; i < 6; ++i) {
        u8 off = (u8)(0x10 + i * 4);
        u32 orig = pci::read32(d.bus, d.slot, d.func, off);
        if (orig & 1) continue;                          // это порт ввода-вывода
        pci::write32(d.bus, d.slot, d.func, off, 0xFFFFFFFFu);
        u32 mask = pci::read32(d.bus, d.slot, d.func, off);
        pci::write32(d.bus, d.slot, d.func, off, orig);  // вернуть как было - обязательно
        if (!mask || mask == 0xFFFFFFFFu) continue;
        u64 size = (u64)(~(mask & ~0xFu)) + 1;
        bool is64 = ((orig >> 1) & 3) == 2;
        if (is64) ++i;                                   // старшая половина - не отдельный BAR
        if (size > best && size < (16ull << 30)) best = size;
    }
    g_gpu.vramBytes = best;
}

} // namespace

void init() {
    Regs r0 = cpuid(0);
    u32* v = reinterpret_cast<u32*>(g_cpu.vendor);
    v[0] = r0.b; v[1] = r0.d; v[2] = r0.c;
    g_cpu.vendor[12] = 0;

    Regs r1 = cpuid(1);
    u32 fam = (r1.a >> 8) & 0xF, mod = (r1.a >> 4) & 0xF;
    g_cpu.stepping = r1.a & 0xF;
    g_cpu.family = (fam == 0xF) ? fam + ((r1.a >> 20) & 0xFF) : fam;
    g_cpu.model = (fam == 0xF || fam == 6) ? mod + (((r1.a >> 16) & 0xF) << 4) : mod;

    g_cpu.sse   = r1.d & (1u << 25);
    g_cpu.sse2  = r1.d & (1u << 26);
    g_cpu.htt   = r1.d & (1u << 28);
    g_cpu.sse42 = r1.c & (1u << 20);
    g_cpu.aes   = r1.c & (1u << 25);
    g_cpu.avx   = r1.c & (1u << 28);
    g_cpu.rdrand= r1.c & (1u << 30);
    g_cpu.hypervisor = r1.c & (1u << 31);

    if (r0.a >= 7) {
        Regs r7 = cpuid(7, 0);
        g_cpu.avx2   = r7.b & (1u << 5);
        g_cpu.avx512 = r7.b & (1u << 16);
        g_cpu.sha    = r7.b & (1u << 29);
    }

    if (g_cpu.hypervisor) {                       // кто именно нас крутит
        Regs h = cpuid(0x40000000);
        u32* hv = reinterpret_cast<u32*>(g_cpu.hvVendor);
        hv[0] = h.b; hv[1] = h.c; hv[2] = h.d;
        g_cpu.hvVendor[12] = 0;
    } else g_cpu.hvVendor[0] = 0;

    Regs ext = cpuid(0x80000000);
    if (ext.a >= 0x80000007) g_cpu.invariantTsc = cpuid(0x80000007).d & (1u << 8);

    copyBrand();
    readCaches();
    readTopology();

    // Разрешения на MSR. Под гипервизором не лезем вовсе: биты возможностей там
    // выставляются как попало, а расплата за ошибку - #GP и паника.
    bool amd = sameStr(g_cpu.vendor, "AuthenticAMD");
    if (!g_cpu.hypervisor) {
        g_cpu.haveAperf = (r0.a >= 6) && (cpuid(6).c & 1u);            // интерфейс эффективной частоты
        g_cpu.havePmu   = amd && (ext.a >= 0x80000001)
                              && (cpuid(0x80000001).c & (1u << 23));   // PerfCtrExtCore
        g_cpu.haveTemp  = amd && (g_cpu.family == 0x17 || g_cpu.family == 0x19);
    }

    g_cpu.tscHz = measureTsc();
    setupPmu();
    probeGpu();

    g_pTsc = rdtsc();
    if (g_cpu.haveAperf) { g_pAperf = rdmsr(MSR_APERF); g_pMperf = rdmsr(MSR_MPERF); }
    if (g_cpu.havePmu) {
        g_pCyc  = rdmsr(MSR_AMD_PERF_CTR + 0);
        g_pIns  = rdmsr(MSR_AMD_PERF_CTR + 2);
        g_pBr   = rdmsr(MSR_AMD_PERF_CTR + 4);
        g_pMiss = rdmsr(MSR_AMD_PERF_CTR + 6);
    }
    g_live.tempC = -273;
    g_ready = true;
}

void sample() {
    if (!g_ready) return;

    u64 tsc = rdtsc(), dTsc = tsc - g_pTsc;
    g_pTsc = tsc;
    if (!dTsc) return;

    if (g_cpu.haveAperf) {
        u64 a = rdmsr(MSR_APERF), m = rdmsr(MSR_MPERF);
        u64 da = a - g_pAperf, dm = m - g_pMperf;
        g_pAperf = a; g_pMperf = m;
        // MPERF идёт в темпе TSC, APERF - в темпе реальных тактов ядра.
        if (dm) {
            g_live.effHz = g_cpu.tscHz / 1000 * da / dm * 1000;
            g_live.loadPct = (u32)(dm * 100 / dTsc);
            if (g_live.loadPct > 100) g_live.loadPct = 100;
        }
    } else {
        g_live.effHz = 0;
    }

    if (g_cpu.havePmu) {
        u64 c = rdmsr(MSR_AMD_PERF_CTR + 0), i = rdmsr(MSR_AMD_PERF_CTR + 2);
        u64 b = rdmsr(MSR_AMD_PERF_CTR + 4), m = rdmsr(MSR_AMD_PERF_CTR + 6);
        g_live.dCycles = c - g_pCyc;  g_pCyc  = c;
        g_live.dInstr  = i - g_pIns;  g_pIns  = i;
        g_live.dBranch = b - g_pBr;   g_pBr   = b;
        g_live.dMiss   = m - g_pMiss; g_pMiss = m;
        g_live.ipcX100 = g_live.dCycles ? (u32)(g_live.dInstr * 100 / g_live.dCycles) : 0;
        g_live.missPer1000 = g_live.dBranch ? (u32)(g_live.dMiss * 1000 / g_live.dBranch) : 0;
        // Такты вне остановки к общему времени - это и есть занятость ядра.
        if (!g_cpu.haveAperf) {
            g_live.loadPct = (u32)(g_live.dCycles * 100 / dTsc);
            if (g_live.loadPct > 100) g_live.loadPct = 100;
        }
    }

    if (g_cpu.haveTemp) {
        int t;
        if (zenTemp(t)) g_live.tempC = t;
    }
}

const Cpu&  cpu()  { return g_cpu; }
const Live& live() { return g_live; }
const Gpu&  gpu()  { return g_gpu; }

} // namespace yvak::hw
