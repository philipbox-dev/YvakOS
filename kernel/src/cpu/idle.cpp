// ЫвакОС - простой ядер и частота процессора (см. idle.hpp).
//
// Ноутбуки грелись: в простое было только hlt (C1), а частоту держал BIOS.
// Теперь простой идёт через mwait в самое глубокое состояние из CPUID 5, если
// таймер APIC не останавливается в глубоком сне (ARAT, CPUID 6). Без ARAT
// глубокий сон глушил бы тик, и ядро просыпалось бы только от чужих прерываний,
// поэтому там остаётся hlt (Core 2 в M6400).
// Частота: на Intel с Sandy Bridge регулятор по загрузке пишет в IA32_PERF_CTL,
// с HWP (Skylake и новее) решает сам процессор, ему только разрешаем.
#include "idle.hpp"
#include "../lib/klog.hpp"

namespace yvak::idle {
namespace {
constexpr u32 MSR_PLATFORM_INFO = 0xCE, MSR_PERF_CTL = 0x199, MSR_MISC_ENABLE = 0x1A0;
constexpr u32 MSR_TURBO_LIMIT = 0x1AD, MSR_PM_ENABLE = 0x770, MSR_HWP_REQUEST = 0x774, MSR_HWP_CAPS = 0x771;
constexpr u64 MISC_EIST = 1ull << 16, MISC_TURBO_OFF = 1ull << 38;
constexpr int GOV_WINDOW_TICKS = 100;       // решение раз в 100 мс
constexpr int LOAD_UP = 50, LOAD_MID = 20;  // проценты самого загруженного ядра
constexpr int MAX_CPU = 64;

struct Regs { u32 a, b, c, d; };
Regs cpuid(u32 leaf, u32 sub = 0) {
    Regs r;
    asm volatile("cpuid" : "=a"(r.a), "=b"(r.b), "=c"(r.c), "=d"(r.d) : "a"(leaf), "c"(sub));
    return r;
}
u64 rdmsr(u32 m) { u32 a, d; asm volatile("rdmsr" : "=a"(a), "=d"(d) : "c"(m)); return ((u64)d << 32) | a; }
void wrmsr(u32 m, u64 v) { asm volatile("wrmsr" :: "c"(m), "a"((u32)v), "d"((u32)(v >> 32))); }

bool g_mwait = false;
Sleep g_sleep = Sleep::AUTO;
u32 g_hint = 0;
volatile u64 g_monitorLine[8] __attribute__((aligned(64)));

enum Mode { P_NONE, P_CTL, P_HWP };
Mode g_mode = P_NONE;
u32 g_minRatio = 0, g_maxRatio = 0;
volatile u32 g_target = 0;
u32 g_applied[MAX_CPU];
bool g_hwpDone[MAX_CPU];
u32 g_busy[MAX_CPU], g_total[MAX_CPU];
int g_ncpu = 1;
volatile bool g_powerSave = false;

bool isIntel() {
    Regs v = cpuid(0);
    return v.b == 0x756E6547 && v.d == 0x49656E69 && v.c == 0x6C65746E;   // GenuineIntel
}

// Модели Intel, где есть MSR_PLATFORM_INFO и IA32_PERF_CTL с отношением в битах 15:8.
bool knownModel(u32 model) {
    static const u8 M[] = { 0x2A, 0x2D, 0x3A, 0x3E, 0x3C, 0x3F, 0x45, 0x46, 0x3D, 0x47, 0x4F, 0x56,
                            0x4E, 0x5E, 0x55, 0x8E, 0x9E, 0xA5, 0xA6, 0x66, 0x7D, 0x7E, 0x8C, 0x8D,
                            0x97, 0x9A, 0xB7, 0xBA, 0xBF, 0xAA, 0xAC, 0xC5, 0xC6 };
    for (u8 m : M) if (m == model) return true;
    return false;
}

// Intel 12-го поколения и новее. Самая глубокая подсказка там означает C10: вместе с ядрами
// засыпает и весь процессор, а картинку без драйвера графики держит буфер прошивки. Машина
// замирала через несколько секунд после загрузки, поэтому здесь спим неглубоко (C1E).
bool lightSleeper() {
    if (!isIntel()) return false;
    const Regs f = cpuid(1);
    const u32 family = (f.a >> 8) & 0xF, model = ((f.a >> 4) & 0xF) | (((f.a >> 16) & 0xF) << 4);
    static const u8 M[] = { 0x97, 0x9A, 0xB7, 0xBA, 0xBF, 0xBE, 0xAA, 0xAC, 0xB5, 0xBD, 0xC5, 0xC6, 0xCC };
    for (u8 m : M) if (family == 6 && m == model) return true;
    return false;
}

void setupMwait() {
    if (g_sleep == Sleep::HLT) { klog::f("простой: hlt (так просит строка загрузчика)\n"); return; }
    const bool light = g_sleep == Sleep::LIGHT || (g_sleep == Sleep::AUTO && lightSleeper());
    Regs f = cpuid(1);
    if (!(f.c & (1u << 3))) return;                 // нет MONITOR/MWAIT
    if (cpuid(0).a < 6) return;
    Regs m5 = cpuid(5);
    bool arat = cpuid(6).a & (1u << 2);
    if (!(m5.c & 1) || !(m5.c & 2) || !arat) {
        klog::f("простой: hlt (%s)\n", arat ? "mwait без расширений" : "таймер APIC встаёт в глубоком сне");
        return;
    }
    // EDX: по 4 бита на C0..C7 - сколько подсостояний. Берём самое глубокое из объявленных.
    for (int n = light ? 1 : 7; n >= 1; --n) {
        u32 subs = (m5.d >> (n * 4)) & 0xF;
        if (!subs) continue;
        g_hint = ((u32)(n - 1) << 4) | (subs - 1);
        g_mwait = true;
        klog::f("простой: mwait, подсказка %02x (C%d%s)\n", g_hint, n, light ? ", глубже не спим" : "");
        return;
    }
}

void setupPstate() {
    if (!isIntel()) return;
    Regs f = cpuid(1);
    u32 family = (f.a >> 8) & 0xF, model = ((f.a >> 4) & 0xF) | (((f.a >> 16) & 0xF) << 4);
    if (family != 6 || !(f.c & (1u << 7))) return;   // нет EIST
    if (cpuid(6).a & (1u << 7)) { g_mode = P_HWP; klog::f("частота: решает процессор (HWP)\n"); return; }
    if (!knownModel(model)) { klog::f("частота: модель %02x не знаю, не трогаю\n", model); return; }
    u64 misc = rdmsr(MSR_MISC_ENABLE);
    if (!(misc & MISC_EIST)) { klog::f("частота: EIST выключен в BIOS\n"); return; }
    u64 pi = rdmsr(MSR_PLATFORM_INFO);
    g_minRatio = (u32)((pi >> 40) & 0xFF);
    g_maxRatio = (u32)((pi >> 8) & 0xFF);
    if (!(misc & MISC_TURBO_OFF)) {
        u32 turbo = (u32)(rdmsr(MSR_TURBO_LIMIT) & 0xFF);
        if (turbo > g_maxRatio) g_maxRatio = turbo;
    }
    if (!g_minRatio || g_maxRatio <= g_minRatio) return;
    g_mode = P_CTL;
    g_target = g_minRatio;
    klog::f("частота: %u-%u МГц по загрузке\n", g_minRatio * 100, g_maxRatio * 100);
}

void enableHwp(int cpu) {
    if (g_hwpDone[cpu]) return;
    g_hwpDone[cpu] = true;
    wrmsr(MSR_PM_ENABLE, 1);
    u64 caps = rdmsr(MSR_HWP_CAPS);
    u64 highest = caps & 0xFF, lowest = (caps >> 24) & 0xFF;
    constexpr u64 EPP_BALANCED = 0x80;
    wrmsr(MSR_HWP_REQUEST, lowest | (highest << 8) | (EPP_BALANCED << 24));
}
}

void limit(Sleep s) { g_sleep = s; }
void init(int cpus) {
    g_ncpu = cpus < 1 ? 1 : cpus > MAX_CPU ? MAX_CPU : cpus;
    setupMwait();
    setupPstate();
}

[[noreturn]] void loop() {
    for (;;) {
        if (g_mwait) {
            asm volatile("monitor" :: "a"(g_monitorLine), "c"(0), "d"(0));
            asm volatile("sti; mwait" :: "a"(g_hint), "c"(1) : "memory");
        } else {
            asm volatile("sti; hlt");
        }
    }
}

void tick(int cpu, bool busy) {
    if (cpu < 0 || cpu >= MAX_CPU || g_mode == P_NONE) return;
    if (g_mode == P_HWP) { enableHwp(cpu); return; }
    ++g_total[cpu];
    if (busy) ++g_busy[cpu];
    // Первое ядро решает раз в окно по самому загруженному ядру.
    if (cpu == 0 && g_total[0] >= GOV_WINDOW_TICKS) {
        u32 maxLoad = 0;
        for (int i = 0; i < g_ncpu; ++i) {
            u32 l = g_total[i] ? g_busy[i] * 100 / g_total[i] : 0;
            if (l > maxLoad) maxLoad = l;
            g_busy[i] = g_total[i] = 0;
        }
        g_target = g_powerSave ? g_minRatio
                 : maxLoad >= LOAD_UP ? g_maxRatio : maxLoad >= LOAD_MID ? (g_minRatio + g_maxRatio) / 2 : g_minRatio;
    }
    u32 t = g_target;
    if (g_applied[cpu] != t) { g_applied[cpu] = t; wrmsr(MSR_PERF_CTL, (u64)t << 8); }
}

void setPowerSave(bool on) { g_powerSave = on; if (on && g_mode == P_CTL) g_target = g_minRatio; }
u32 currentMhz() { return g_mode == P_CTL ? g_target * 100 : 0; }
}
