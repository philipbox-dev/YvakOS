// ЫвакОС - очередь событий сенсора (см. touch.hpp). Пишет прерывание USB, читает wm.
#include "touch.hpp"

namespace yvak::touch {
namespace {
constexpr int QN = 128;
Event g_q[QN];
volatile int g_head = 0, g_tail = 0;
volatile bool g_present = false;
volatile u32 g_count = 0;
volatile u32 g_downs = 0;
bool g_wasDown = false;

u64 irqOff() { u64 fl; asm volatile("pushfq; pop %0; cli" : "=r"(fl) :: "memory"); return fl; }
void irqRestore(u64 fl) { if (fl & (1u << 9)) asm volatile("sti" ::: "memory"); }
}

void push(const Event& e) {
    u64 fl = irqOff();
    int next = (g_head + 1) % QN;
    if (next == g_tail) {
        // Очередь полна: последнее движение заменяем, нажатия и отпускания не теряем.
        int last = (g_head + QN - 1) % QN;
        if (g_q[last].down == e.down && g_q[last].buttons == e.buttons) g_q[last] = e;
    } else {
        g_q[g_head] = e;
        g_head = next;
    }
    g_count = g_count + 1;
    if (e.down && !g_wasDown) g_downs = g_downs + 1;
    g_wasDown = e.down;
    irqRestore(fl);
}

bool poll(Event& out) {
    u64 fl = irqOff();
    bool ok = g_tail != g_head;
    if (ok) { out = g_q[g_tail]; g_tail = (g_tail + 1) % QN; }
    irqRestore(fl);
    return ok;
}

bool present() { return g_present; }
void setPresent() { g_present = true; }
u32 count() { return g_count; }
u32 downs() { return g_downs; }

namespace {
bool g_swap = false, g_invX = false, g_invY = false;
bool g_cal = false;
u16 g_x10 = 6554, g_x90 = 58982, g_y10 = 6554, g_y90 = 58982;

// Прямая через две точки: raw a -> 10%, raw b -> 90% экрана. Наклон может быть
// отрицательным: так калибровка сама исправляет отражённые рамки.
u16 line(u16 v, u16 a, u16 b) {
    i32 d = (i32)b - a;
    if (d > -64 && d < 64) return v;            // точки слились: калибровка негодная
    i64 r = 6554 + (i64)((i32)v - a) * (58982 - 6554) / d;
    return (u16)(r < 0 ? 0 : r > 65535 ? 65535 : r);
}

constexpr int CN = 256;
Contact g_c[CN];
volatile int g_ch = 0, g_ct = 0;
volatile bool g_want = false;
}

void setTransform(bool swapXY, bool invX, bool invY) { g_swap = swapXY; g_invX = invX; g_invY = invY; }
void setCalibration(bool on, u16 x10, u16 x90, u16 y10, u16 y90) {
    g_cal = on; g_x10 = x10; g_x90 = x90; g_y10 = y10; g_y90 = y90;
}
void applySwapOnly(u16& x, u16& y) {
    if (g_swap) { u16 t = x; x = y; y = t; }
}
void apply(u16& x, u16& y) {
    if (g_swap) { u16 t = x; x = y; y = t; }
    if (g_cal) { x = line(x, g_x10, g_x90); y = line(y, g_y10, g_y90); return; }
    if (g_invX) x = (u16)(65535 - x);
    if (g_invY) y = (u16)(65535 - y);
}

// Вторая очередь тех же касаний - для жестов оконного менеджера. Первую читают окна
// (Доска, калибровка), и общий читатель отбирал бы у них касания.
namespace {
constexpr int GN = 256;
Contact g_g[GN];
int g_gh = 0, g_gt = 0;
bool g_gwant = false;
}
void wantGestureContacts() { g_gwant = true; }
bool pollGestureContact(Contact& out) {
    u64 fl = irqOff();
    bool ok = g_gt != g_gh;
    if (ok) { out = g_g[g_gt]; g_gt = (g_gt + 1) % GN; }
    irqRestore(fl);
    return ok;
}

void wantContacts() { g_want = true; }
// Драйверу: собирать ли касания вообще (для окон или для жестов).
bool contactsWanted() { return g_want || g_gwant; }

void pushContact(const Contact& c) {
    if (g_gwant) {
        u64 fl = irqOff();
        int next = (g_gh + 1) % GN;
        // Полная очередь: движение теряем, отпускание кладём поверх последнего.
        if (next != g_gt) { g_g[g_gh] = c; g_gh = next; }
        else if (!c.down) g_g[(g_gh + GN - 1) % GN] = c;
        irqRestore(fl);
    }
    if (!g_want) return;
    u64 fl = irqOff();
    int next = (g_ch + 1) % CN;
    if (next == g_ct) {
        int last = (g_ch + CN - 1) % CN;
        if (g_c[last].down && c.down && g_c[last].id == c.id && g_c[last].dev == c.dev) g_c[last] = c;
        // иначе теряем движение, но не отпускание: оно перезапишет хвост ниже
        else if (!c.down) { g_c[last] = c; }
    } else {
        g_c[g_ch] = c;
        g_ch = next;
    }
    irqRestore(fl);
}

bool pollContact(Contact& out) {
    u64 fl = irqOff();
    bool ok = g_ct != g_ch;
    if (ok) { out = g_c[g_ct]; g_ct = (g_ct + 1) % CN; }
    irqRestore(fl);
    return ok;
}
}
