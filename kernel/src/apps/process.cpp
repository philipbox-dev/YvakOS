// ЫвакОС - реализация процессов (несколько GUI-программ кольца 3 одновременно).
//
// У каждого процесса своё адресное пространство: свой корень таблиц (CR3),
// создаётся в vmm::createSpace(). Верхняя половина (ядро, куча, HHDM, стеки
// потоков) общая у всех, нижняя (код и стек программы) - только своя. Поэтому
// программа кольца 3 больше не видит ни чужой слот, ни ядро: этих страниц
// просто нет в её таблицах. CR3 переключает планировщик на смене потока
// (sched::onTimer) и мы сами прямо перед входом в кольцо 3.
//
// Системные вызовы приходят в контексте самого процесса (int 0x80 не меняет
// CR3), поэтому ядро читает пользовательские указатели из syscall напрямую -
// пространство процесса в этот момент активно. Холст окна и очередь событий
// лежат в памяти ядра (верхняя половина), к ним доступ не зависит от CR3.
#include "process.hpp"
#include "../mem/vmm.hpp"
#include "../cpu/interrupts.hpp"
#include "../cpu/gdt.hpp"
#include "../sched/sched.hpp"
#include "../font.hpp"
#include "../framebuffer.hpp"
#include "../lib/string.h"

extern "C" void enter_ring3(yvak::u64 rip, yvak::u64 rsp);

namespace yvak::process {

using namespace yvak;

namespace {

constexpr int EVQ = 64;

struct Slot {
    bool used = false;
    volatile bool running = false;
    volatile bool launch = false;
    const char* name = "";
    const u8* data = nullptr;
    u64 size = 0;
    u64 base = 0;            // адрес кода в адресном пространстве
    u64 ustack = 0;          // вершина пользовательского стека
    u64 cr3 = 0;             // корень таблиц процесса (0 - ещё не создан)
    int tid = -1;
    u32 canvas[CW * CH];
    volatile bool dirty = false;
    Event ev[EVQ];
    volatile int eh = 0, et = 0;
    bool mapped = false;
};

Slot g_slot[MAX];

Slot* current() { return reinterpret_cast<Slot*>(sched::currentOwner()); }

inline void px(Slot* s, int x, int y, u32 c) {
    if (x >= 0 && y >= 0 && x < CW && y < CH) s->canvas[y * CW + x] = c;
}

void mapAndCopy(Slot* s) {
    // Старое пространство (прошлый запуск в этом слоте) освобождаем целиком -
    // так между двумя программами в одном слоте не остаётся чужих страниц.
    if (s->cr3) { vmm::freeSpace(s->cr3); s->cr3 = 0; }
    s->cr3 = vmm::createSpace();
    if (!s->cr3) return;

    u64 pages = (s->size + 4095) / 4096 + 16;
    for (u64 i = 0; i < pages; ++i) {
        void* p = vmm::mapUserPageIn(s->cr3, s->base + i * 4096);
        u64 off = i * 4096;
        if (p && off < s->size) {
            u64 n = s->size - off; if (n > 4096) n = 4096;
            memcpy(p, s->data + off, n);
        }
    }
    u64 stackBase = s->base + 0x06000000;
    for (int i = 0; i < 8; ++i) vmm::mapUserPageIn(s->cr3, stackBase + i * 4096);
    s->ustack = stackBase + 8 * 4096 - 16;
    s->mapped = true;
}

void runnerEntry() {
    Slot* s = current();
    for (;;) {
        if (s && s->launch) {
            s->launch = false;
            mapAndCopy(s);
            if (!s->cr3) { s->running = false; continue; }   // не хватило памяти
            s->et = 0; s->eh = 0;
            s->running = true;
            // С этого момента поток живёт в своём пространстве: сообщаем это
            // планировщику (для смены CR3 при вытеснении) и переключаемся сами.
            sched::setCr3(sched::current(), s->cr3);
            vmm::loadSpace(s->cr3);
            enter_ring3(s->base, s->ustack);   // не возвращается (iretq в ring3)
        }
        asm volatile("hlt");
    }
}

} // namespace

void init() {
    static const char* kSlotName[MAX] = { "слот 0", "слот 1", "слот 2", "слот 3" };
    for (int i = 0; i < MAX; ++i) {
        g_slot[i].base = 0x10000000 + (u64)i * 0x08000000;   // 256МиБ + i*128МиБ
        int tid = sched::create(runnerEntry);
        g_slot[i].tid = tid;
        sched::setOwner(tid, &g_slot[i]);
        sched::setName(tid, kSlotName[i]);
    }
}

int launch(const char* name, const u8* data, u64 size) {
    for (int i = 0; i < MAX; ++i) {
        if (!g_slot[i].running && !g_slot[i].launch) {
            g_slot[i].used = true;
            g_slot[i].name = name;
            g_slot[i].data = data;
            g_slot[i].size = size;
            g_slot[i].dirty = false;
            for (int j = 0; j < CW * CH; ++j) g_slot[i].canvas[j] = 0;
            g_slot[i].launch = true;
            return i;
        }
    }
    return -1;   // нет свободных слотов
}

// Программа кольца 3 упала (страница, #GP, неверный опкод). Снимаем её так же,
// как при обычном выходе: изоляция на то и есть, чтобы сбой не пошёл дальше.
void onFault(interrupts::Registers* r) {
    Slot* s = current();
    if (s) s->dirty = true;                    // холст остался с последним кадром - перерисуем
    onExit(r);
}

void onExit(interrupts::Registers* r) {
    Slot* s = current();
    if (s) s->running = false;
    // Программа завершилась - вернуть поток-исполнитель в пространство ядра.
    // Кадр возврата (r) и runnerEntry лежат в верхней половине, поэтому сменить
    // CR3 здесь же безопасно.
    sched::setCr3(sched::current(), 0);
    vmm::loadSpace(0);
    r->rip    = reinterpret_cast<u64>(&runnerEntry);
    r->cs     = gdt::KERNEL_CODE;
    r->ss     = gdt::KERNEL_DATA;
    r->rflags = 0x202;
    r->rsp    = gdt::kernelStackTop() - 16;
}

// --- Системные вызовы текущего процесса ---
void guiClear(u32 color) {
    Slot* s = current(); if (!s) return;
    for (int i = 0; i < CW * CH; ++i) s->canvas[i] = color;
}
void guiRect(int x, int y, int w, int h, u32 color) {
    Slot* s = current(); if (!s) return;
    for (int yy = y; yy < y + h; ++yy)
        for (int xx = x; xx < x + w; ++xx) px(s, xx, yy, color);
}
void guiText(int x, int y, const char* str, u32 color) {
    Slot* s = current(); if (!s) return;
    const auto& f = fb::get();
    int cx = x, guard = 0;
    while (*str && guard++ < 1024) {
        u32 cp = 0;
        str += font::decodeUtf8(str, cp);
        font::blitGlyph(cp, (u64)cx, (u64)y, [&](u64 dx, u64 dy, u8 cov) {
            int px_ = (int)dx, py_ = (int)dy;
            if (px_ < 0 || py_ < 0 || px_ >= CW || py_ >= CH) return;
            u32& dst = s->canvas[py_ * CW + px_];
            dst = fb::blendPacked(color, dst, cov, f.red_shift, f.green_shift, f.blue_shift);
        });
        cx += (int)font::width();
    }
}
void guiPixel(int x, int y, u32 color) { Slot* s = current(); if (s) px(s, x, y, color); }
void flush() { Slot* s = current(); if (s) s->dirty = true; }

bool pollEvent(Event* out) {
    Slot* s = current(); if (!s) return false;
    if (s->et == s->eh) return false;
    *out = s->ev[s->et];
    s->et = (s->et + 1) % EVQ;
    return true;
}

// --- Для рабочего стола ---
int  maxSlots() { return MAX; }
bool slotRunning(int slot) { return slot >= 0 && slot < MAX && g_slot[slot].running; }
const char* slotName(int slot) { return (slot >= 0 && slot < MAX) ? g_slot[slot].name : ""; }
u32* canvasOf(int slot) { return (slot >= 0 && slot < MAX) ? g_slot[slot].canvas : nullptr; }

// --- Для диспетчера задач: связать sched::ThreadInfo.owner обратно со слотом ---
int slotOfOwner(void* owner) {
    for (int i = 0; i < MAX; ++i) if (&g_slot[i] == owner) return i;
    return -1;
}
u64 slotSize(int slot) { return (slot >= 0 && slot < MAX) ? g_slot[slot].size : 0; }
bool takeDirty(int slot) {
    if (slot < 0 || slot >= MAX) return false;
    bool d = g_slot[slot].dirty; g_slot[slot].dirty = false; return d;
}
void postEvent(int slot, const Event& e) {
    if (slot < 0 || slot >= MAX) return;
    Slot* s = &g_slot[slot];
    int nx = (s->eh + 1) % EVQ;
    if (nx == s->et) return;
    s->ev[s->eh] = e;
    s->eh = nx;
}

// --- Диспетчер задач: убить / "портить" программу ---
static u32 g_prng = 0x1234567;
static u32 prnd() { g_prng ^= g_prng << 13; g_prng ^= g_prng >> 17; g_prng ^= g_prng << 5; return g_prng; }

// Принудительно завершить программу в слоте (переустановить поток-исполнитель).
bool kill(int slot) {
    if (slot < 0 || slot >= MAX) return false;
    Slot* s = &g_slot[slot];
    if (!s->running && !s->launch) return false;
    s->running = false; s->launch = false; s->eh = 0; s->et = 0;
    sched::setCr3(s->tid, 0);                            // поток снова в пространстве ядра
    bool ok = sched::resetThread(s->tid, runnerEntry);   // сброс контекста кольца-3
    if (s->cr3) { vmm::freeSpace(s->cr3); s->cr3 = 0; }  // убитый поток уже не бежит - можно чистить
    s->mapped = false;
    s->dirty = true;
    return ok;
}

// "Помехи": заляпать холст программы случайными блоками (программа перерисует - если сможет).
void corrupt(int slot) {
    if (slot < 0 || slot >= MAX || !g_slot[slot].running) return;
    Slot* s = &g_slot[slot];
    for (int n = 0; n < 400; ++n) {
        int x = prnd() % CW, y = prnd() % CH, w = 4 + prnd() % 40, h = 2 + prnd() % 12;
        u32 col = prnd() | 0xFF000000;
        for (int dy = 0; dy < h && y + dy < CH; ++dy)
            for (int dx = 0; dx < w && x + dx < CW; ++dx) s->canvas[(y + dy) * CW + (x + dx)] = col;
    }
    s->dirty = true;
}

// "Хаос": завалить программу случайными событиями (клавиши + клики) - пусть побьётся.
void chaos(int slot) {
    if (slot < 0 || slot >= MAX || !g_slot[slot].running) return;
    for (int i = 0; i < 24; ++i) {
        Event e;
        if (prnd() & 1) { e = { 1 /*KEY*/, (u32)(' ' + prnd() % 90), 0, 0 }; }
        else           { e = { 3 /*CLICK*/, 0, (int)(prnd() % CW), (int)(prnd() % CH) }; }
        postEvent(slot, e);
    }
}

} // namespace yvak::process
