// ЫвакОС - яркость подсветки: регистры ШИМ Intel (Sandy Bridge .. Skylake).

#include "backlight.hpp"
#include "pci.hpp"
#include "../mem/vmm.hpp"
#include "../lib/klog.hpp"

namespace yvak::backlight {
namespace {
constexpr u32 BLC_PWM_PCH_CTL2 = 0xC8254;
constexpr u32 BLC_PWM_CPU_CTL  = 0x48254;
// С Cannon Point (Ice Lake, Tiger Lake, Alder Lake) частота и скважность в отдельных регистрах.
constexpr u32 CNP_PWM_FREQ = 0xC8254, CNP_PWM_DUTY = 0xC8258;

bool g_tried = false, g_ok = false;
volatile u8* g_mmio = nullptr;
u32 g_reg = 0;
u32 g_max = 0;
bool g_split = false;      // раскладка CNP: скважность целым словом в своём регистре
bool g_off = false;
u32 g_savedDuty = 0;
char g_info[96] = "не найдено";

inline u32 rd(u32 r) { return *reinterpret_cast<volatile u32*>(g_mmio + r); }
inline void wr(u32 r, u32 v) { *reinterpret_cast<volatile u32*>(g_mmio + r) = v; }

void scopy(char* d, const char* s, int cap) { int i = 0; for (; s[i] && i < cap - 1; ++i) d[i] = s[i]; d[i] = 0; }

void probe() {
    if (g_tried) return;
    g_tried = true;
    pci::Device devs[8];
    int n = pci::findAll(0x03, 0x00, 0xFF, devs, 8);
    for (int i = 0; i < n; ++i) {
        if (devs[i].vendor != 0x8086 || devs[i].bus != 0) continue;
        u64 bar = pci::bar(devs[i], 0);
        if (!bar) continue;
        g_mmio = static_cast<volatile u8*>(vmm::mapMmio(bar, 0x200000));
        if (!g_mmio) continue;
        u32 v = rd(BLC_PWM_PCH_CTL2);
        if ((v >> 16) != 0 && (v >> 16) != 0xFFFF) { g_reg = BLC_PWM_PCH_CTL2; g_max = v >> 16; }
        else if (v && v != 0xFFFFFFFF && rd(CNP_PWM_DUTY) <= rd(CNP_PWM_FREQ)) { g_reg = CNP_PWM_DUTY; g_max = rd(CNP_PWM_FREQ); g_split = true; }
        else {
            u32 c = rd(BLC_PWM_CPU_CTL);
            u32 mx = rd(BLC_PWM_PCH_CTL2) >> 16;
            if (mx && mx != 0xFFFF && c != 0xFFFFFFFF) { g_reg = BLC_PWM_CPU_CTL; g_max = mx; }
        }
        klog::f("подсветка: Intel %04x, ШИМ %x = %08x, максимум %u\n", devs[i].device, g_reg ? g_reg : BLC_PWM_PCH_CTL2, v, g_max);
        if (g_max) {
            g_ok = true;
            scopy(g_info, "ШИМ встроенной графики Intel", sizeof(g_info));
        } else scopy(g_info, "графика Intel есть, но подсветкой она не управляет", sizeof(g_info));
        return;
    }
}

u32 readDuty() { return g_split ? rd(g_reg) : rd(g_reg) & 0xFFFF; }
void writeDuty(u32 duty) {
    if (g_split) { wr(g_reg, duty); return; }
    wr(g_reg, (rd(g_reg) & 0xFFFF0000u) | (duty & 0xFFFF));
}
}

bool available() { probe(); return g_ok; }

int get() {
    if (!available()) return 100;
    u32 duty = g_off ? g_savedDuty : readDuty();
    return (int)((u64)duty * 100 / g_max);
}

void set(int pct) {
    if (!available()) return;
    if (pct < 5) pct = 5;
    if (pct > 100) pct = 100;
    u32 duty = (u32)((u64)g_max * (u32)pct / 100);
    if (g_off) { g_savedDuty = duty; return; }
    writeDuty(duty);
}

void power(bool on) {
    if (!available() || on == !g_off) return;
    if (!on) { g_savedDuty = readDuty(); g_off = true; writeDuty(0); return; }
    g_off = false;
    writeDuty(g_savedDuty ? g_savedDuty : g_max);
}

const char* info() { probe(); return g_info; }
}
