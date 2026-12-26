// ЫвакОС - падение программы стола закрывает её окно, а не систему (см. appguard.hpp).
#include "appguard.hpp"
#include "wm.hpp"
#include "../cpu/interrupts.hpp"
#include "../cpu/pit.hpp"
#include "../sched/sched.hpp"
#include "../lib/klog.hpp"
#include "../lib/string.h"

namespace yvak::ui::appguard {
namespace {
constexpr u64 IF = 1u << 9;
constexpr u64 NMI = 2, DOUBLE_FAULT = 8, MACHINE_CHECK = 18;
// Больше стольких падений за окно времени - значит сломан сам стол, а не окно:
// честнее паника с экраном ошибки, чем вечный круг.
constexpr int MAX_FAULTS = 4;
constexpr u64 FAULT_WINDOW_MS = 10000;

KJmpBuf g_buf;
volatile bool g_armed = false;
volatile int g_tid = -1;
Window* volatile g_win = nullptr;
Window* volatile g_fault = nullptr;
volatile bool g_oops = false;
u64 g_times[MAX_FAULTS] = {};
int g_ntimes = 0;
struct Info { u64 vector, rip, cr2; bool inWindow; };
Info g_info{};

u64 nowMs() { u64 hz = pit::hz() ? pit::hz() : 100; return pit::ticks() * 1000 / hz; }

bool tooMany() {
    u64 now = nowMs();
    int recent = 0;
    for (int i = 0; i < g_ntimes; ++i) if (now - g_times[i] < FAULT_WINDOW_MS) ++recent;
    if (recent >= MAX_FAULTS) return true;
    g_times[g_ntimes % MAX_FAULTS] = now;
    if (g_ntimes < MAX_FAULTS) ++g_ntimes;
    else { for (int i = 1; i < MAX_FAULTS; ++i) g_times[i - 1] = g_times[i]; g_times[MAX_FAULTS - 1] = now; }
    return false;
}

bool alive(Window* w) {
    if (!w) return false;
    for (int i = 0; i < wm::count(); ++i) if (wm::at(i) == w && !w->dead) return true;
    return false;
}
}

extern "C" [[noreturn]] void appguard_trampoline() { kjmp_jump(&g_buf, 1); }

KJmpBuf& point() { return g_buf; }
void arm() { g_tid = sched::current(); g_win = nullptr; g_armed = true; }

Window* enter(Window* w) { Window* prev = g_win; g_win = w; return prev; }
void leave(Window* prev) { g_win = prev; }

void armOops() { g_oops = true; }
bool oopsArmed(Window* w) {
    if (!g_oops || !w || w != wm::focused()) return false;
    g_oops = false;
    return true;
}

bool tryRecover(interrupts::Registers* r) {
    // Только обычный код ядра в потоке интерфейса: под cli и в обработчиках прерываний
    // состояние чужое, там спасать нечего.
    if (!g_armed || (r->cs & 3) != 0 || !(r->rflags & IF)) return false;
    if (r->vector == NMI || r->vector == DOUBLE_FAULT || r->vector == MACHINE_CHECK) return false;
    if (sched::current() != g_tid || !sched::stackOk()) return false;
    if (tooMany()) return false;
    g_armed = false;
    u64 cr2 = 0;
    if (r->vector == 14) asm volatile("mov %%cr2, %0" : "=r"(cr2));
    g_info = Info{ r->vector, r->rip, cr2, g_win != nullptr };
    g_fault = g_win;
    g_win = nullptr;
    sched::releaseHeld();
    // Выходим из исключения прямо в прыжок к точке возврата. Стек тот же, выравниваем
    // как перед call, чтобы SSE-код в прыжке не споткнулся.
    r->rip = reinterpret_cast<u64>(&appguard_trampoline);
    r->rsp = (r->rsp & ~15ull) - 8;
    return true;
}

bool afterFault(char* title, int cap) {
    Window* w = g_fault;
    g_fault = nullptr;
    title[0] = 0;
    klog::f("стол: ошибка в программе (исключение %u, rip %p, адрес %p)%s\n", (unsigned)g_info.vector,
            reinterpret_cast<void*>(g_info.rip), reinterpret_cast<void*>(g_info.cr2),
            g_info.inWindow ? "" : ", окно не известно");
    if (alive(w)) {
        int n = 0;
        while (w->title[n] && n < cap - 1) { title[n] = w->title[n]; ++n; }
        title[n] = 0;
        klog::f("стол: окно \"%s\" закрыто после ошибки\n", title);
        w->destroy();
    }
    wm::damageAll();
    return title[0] != 0;
}
}
