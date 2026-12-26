// ЫвакОС - vDSO для программ Linux: образ (lx/vdso, вложен в ядро) и страница времени
// VVAR. Обе - общие объекты (Shm), каждому процессу отображаются по постоянным адресам.
// Страницу времени обновляет первое ядро на каждом тике; между тиками vDSO досчитывает
// по TSC.
#include "internal.hpp"
#include "vdso.hpp"
#include "../mem/pmm.hpp"
#include "../lib/string.h"

extern "C" const yvak::u8 yvak_vdso_start[], yvak_vdso_end[];

namespace yvak::lx {
namespace {
constexpr u64 VVAR_ADDR = 0x7ffff7fef000ull;    // как в vdso.c
constexpr u64 VDSO_ADDR = 0x7ffff7ff0000ull;

struct VVar { volatile u32 seq; u32 pad; u64 monoNs, realNs, tsc, mult; };

Shm* g_vdso = nullptr;
Shm* g_vvar = nullptr;
VVar* g_page = nullptr;
u64 g_vdsoLen = 0;
Lock g_initLk;
u64 g_lastTsc = 0, g_lastNs = 0;

inline u64 rdtsc() { u32 lo, hi; asm volatile("rdtsc" : "=a"(lo), "=d"(hi)); return ((u64)hi << 32) | lo; }

bool init() {
    Guard g(g_initLk);
    if (g_vdso) return true;
    u64 len = (u64)(yvak_vdso_end - yvak_vdso_start);
    Shm* v = shmNew((len + PAGE - 1) & ~(PAGE - 1));
    Shm* t = shmNew(PAGE);
    if (!v || !t) return false;
    for (u64 off = 0; off < len; off += PAGE) {
        u64 ph = shmPage(v, off / PAGE);
        if (!ph) return false;
        u64 k = len - off < PAGE ? len - off : PAGE;
        memcpy(pmm::phys2virt(ph), yvak_vdso_start + off, k);
    }
    u64 tph = shmPage(t, 0);
    if (!tph) return false;
    // Время нужно уже первой программе, а не с ближайшего тика.
    auto* page = static_cast<VVar*>(pmm::phys2virt(tph));
    page->monoNs = monoUs() * 1000;
    page->realNs = nowUs() * 1000;
    page->tsc = rdtsc();
    __atomic_store_n(&g_page, page, __ATOMIC_RELEASE);
    g_vdsoLen = (len + PAGE - 1) & ~(PAGE - 1);
    g_vvar = t;
    g_vdso = v;
    return true;
}
}  // namespace

u64 mapVdso(Proc* p) {
    if (!init()) return 0;
    if (!vmaAddShared(p, VVAR_ADDR, VVAR_ADDR + PAGE, PR_READ, g_vvar, 0)) return 0;
    if (!vmaAddShared(p, VDSO_ADDR, VDSO_ADDR + g_vdsoLen, PR_READ | PR_EXEC, g_vdso, 0)) return 0;
    return VDSO_ADDR;
}

void vdsoTick() {
    VVar* v = g_page;
    if (!v) return;
    u64 tsc = rdtsc(), mono = monoUs() * 1000;
    // Наносекунд на такт по последнему промежутку (сглаженно): TSC в виртуалке бывает неровным.
    u64 mult = v->mult;
    if (g_lastTsc && tsc > g_lastTsc && mono > g_lastNs) {
        u64 m = ((mono - g_lastNs) << 32) / (tsc - g_lastTsc);
        mult = mult ? (mult * 7 + m) / 8 : m;
    }
    g_lastTsc = tsc; g_lastNs = mono;
    __atomic_add_fetch(&v->seq, 1, __ATOMIC_ACQ_REL);
    v->monoNs = mono;
    v->realNs = nowUs() * 1000;
    v->tsc = tsc;
    v->mult = mult;
    __atomic_add_fetch(&v->seq, 1, __ATOMIC_ACQ_REL);
}
}
