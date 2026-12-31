// ЫвакОС - реализация процессов (несколько GUI-программ кольца 3 одновременно).

#include "../lib/klog.hpp"
#include "process.hpp"
#include "../mem/vmm.hpp"
#include "../cpu/interrupts.hpp"
#include "../cpu/gdt.hpp"
#include "../sched/sched.hpp"
#include "../font.hpp"
#include "../ui/text.hpp"
#include "../framebuffer.hpp"
#include "../lib/string.h"
#include "../lib/new.hpp"
#include "../mem/heap.hpp"
#include "../lib/lock.hpp"

extern "C" void enter_ring3(yvak::u64 rip, yvak::u64 rsp);

namespace yvak::process {
using namespace yvak;

namespace {
constexpr int EVQ = 64;
constexpr u64 SLOT_SPAN = 0x08000000;

struct Slot {
    bool used = false;
    volatile bool running = false;
    volatile bool launch = false;
    volatile bool crashed = false;
    char name[32] = {};
    bool ownsData = false;
    const u8* data = nullptr;
    u64 size = 0;
    u64 base = 0;
    u64 ustack = 0;
    u64 cr3 = 0;
    int tid = -1;
    Canvas* volatile cv = nullptr;
    Canvas* retired = nullptr;
    volatile bool dirty = false;
    char title[64] = {};
    volatile bool titleNew = false;
    volatile int winW = CW, winH = CH;
    Event ev[EVQ];
    volatile int eh = 0, et = 0;
    bool mapped = false;
    u64 brk = 0;                 // конец памяти программы: дальше растёт yv_grow
};

// Слот весит мегабайт с холстом, поэтому заводится при первой нужде и живёт дальше.
Slot* g_slot[MAX] = {};

Slot* current() { return reinterpret_cast<Slot*>(sched::currentOwner()); }

Canvas* newCanvas(int w, int h) {
    u64 bytes = sizeof(Canvas) + (u64)w * (u64)h * 4;
    Canvas* c = static_cast<Canvas*>(heap::kmalloc(bytes));
    if (!c) return nullptr;
    c->w = w; c->h = h;
    for (u64 i = 0; i < (u64)w * (u64)h; ++i) c->px[i] = 0;
    return c;
}

// Новый холст встаёт на место старого, а старый ждёт следующей замены.
bool swapCanvas(Slot* s, int w, int h) {
    Canvas* c = newCanvas(w, h);
    if (!c) return false;
    if (s->retired) heap::kfree(s->retired);
    s->retired = s->cv;
    __atomic_store_n(&s->cv, c, __ATOMIC_RELEASE);
    return true;
}

inline void px(Slot* s, int x, int y, u32 c) {
    Canvas* cv = s->cv;
    if (cv && x >= 0 && y >= 0 && x < cv->w && y < cv->h) cv->px[y * cv->w + x] = c;
}

void mapAndCopy(Slot* s) {
    if (s->cr3) { vmm::freeSpace(s->cr3); s->cr3 = 0; }
    s->cr3 = vmm::createSpace();
    if (!s->cr3) return;

    // За плоским образом лежит .bss: objcopy его не пишет, а программа ждёт нули.
    // Запас 8 МБ: куча yvlib.h плюс свои массивы. 3D-играм нужен кадр целиком (640x400
    // точек - мегабайт) и буфер глубины, в старые 576 КБ они не влезали.
    constexpr u64 BSS_PAGES = 2048;
    u64 pages = (s->size + 4095) / 4096 + BSS_PAGES;
    for (u64 i = 0; i < pages; ++i) {
        void* p = vmm::mapUserPageIn(s->cr3, s->base + i * 4096);
        u64 off = i * 4096;
        if (p && off < s->size) {
            u64 n = s->size - off; if (n > 4096) n = 4096;
            memcpy(p, s->data + off, n);
        }
    }
    if (s->ownsData) { heap::kfree(const_cast<u8*>(s->data)); s->data = nullptr; s->ownsData = false; }
    s->brk = s->base + pages * 4096;
    u64 stackBase = s->base + 0x06000000;
    // 256 КБ стека: программам на новом ЫвакCC нужна рекурсия и локальные массивы.
    constexpr int STACK_PAGES = 64;
    for (int i = 0; i < STACK_PAGES; ++i) vmm::mapUserPageIn(s->cr3, stackBase + i * 4096);
    // Как после call: rsp+8 кратно 16. Иначе SSE-команды на стеке (movapd) падают.
    s->ustack = stackBase + STACK_PAGES * 4096 - 8;
    s->mapped = true;
}

void runnerEntry() {
    for (;;) {
        // Владельца теперь назначают уже после создания потока, на другом ядре он
        // успевает сюда раньше, поэтому читаю его на каждом круге.
        Slot* s = current();
        if (s && s->launch) {
            // launch снимаю только после running: пока размечается память (на 8 МБ это
            // заметно), окно программы видело "не запущена" и закрывалось само.
            mapAndCopy(s);
            if (!s->cr3) { klog::f("программа %s: не хватило памяти под адресное пространство\n", s->name); s->running = false; s->launch = false; continue; }
            s->et = 0; s->eh = 0;
            s->crashed = false;
            s->running = true;
            s->launch = false;
            klog::f("программа %s: запуск, %llu байт\n", s->name, s->size);

            sched::setCr3(sched::current(), s->cr3);
            vmm::loadSpace(s->cr3);
            enter_ring3(s->base, s->ustack);
        }
        sched::nap();
    }
}
}

void init() {}

namespace {
Slot* makeSlot(int i) {
    void* memory = heap::kmalloc(sizeof(Slot));
    if (!memory) return nullptr;
    Slot* s = new (memory) Slot();
    s->base = 0x10000000 + (u64)i * SLOT_SPAN;
    int tid = sched::create(runnerEntry);
    if (tid < 0) { heap::kfree(memory); return nullptr; }
    char name[24] = "программа ";
    int k = (int)strlen(name);
    if (i >= 10) name[k++] = (char)('0' + i / 10);
    name[k++] = (char)('0' + i % 10);
    name[k] = 0;
    s->tid = tid;
    sched::setName(tid, name);
    sched::setOwner(tid, s);
    g_slot[i] = s;
    return s;
}
}

int launch(const char* name, const u8* data, u64 size, bool takeData) {
    for (int i = 0; i < MAX; ++i) {
        Slot* s = g_slot[i] ? g_slot[i] : makeSlot(i);
        if (!s) return -1;
        if (s->running || s->launch) continue;
        s->used = true;
        // Имя копирую: зовущий часто держит его на своём стеке.
        int k = 0;
        for (; name && name[k] && k < (int)sizeof(s->name) - 1; ++k) s->name[k] = name[k];
        s->name[k] = 0;
        s->ownsData = takeData;
        s->data = data;
        s->size = size;
        s->dirty = false;
        s->title[0] = 0; s->titleNew = false;
        if (!s->cv || s->cv->w != CW || s->cv->h != CH) { if (!swapCanvas(s, CW, CH)) return -1; }
        else for (int j = 0; j < CW * CH; ++j) s->cv->px[j] = 0;
        s->launch = true;
        return i;
    }
    return -1;
}

void onFault(interrupts::Registers* r) {
    Slot* s = current();
    if (s) { s->dirty = true; s->crashed = true; }
    u64 cr2 = 0;
    asm volatile("mov %%cr2, %0" : "=r"(cr2));
    klog::f("программа %s упала: исключение %llu, rip %llx (смещение %llx), адрес %llx\n",
            s ? s->name : "?", (u64)r->vector, r->rip, s ? r->rip - s->base : 0, cr2);
    klog::f("  rax %llx rbx %llx rcx %llx rdx %llx rsi %llx rdi %llx rsp %llx\n  r8 %llx r9 %llx r10 %llx r11 %llx\n",
            r->rax, r->rbx, r->rcx, r->rdx, r->rsi, r->rdi, r->rsp, r->r8, r->r9, r->r10, r->r11);
    onExit(r);
}

void onExit(interrupts::Registers* r) {
    Slot* s = current();
    if (s) s->running = false;

    sched::setCr3(sched::current(), 0);
    vmm::loadSpace(0);
    r->rip    = reinterpret_cast<u64>(&runnerEntry);
    r->cs     = gdt::KERNEL_CODE;
    r->ss     = gdt::KERNEL_DATA;
    r->rflags = 0x202;
    r->rsp    = gdt::kernelStackTop() - 16;
}

void guiClear(u32 color) {
    Slot* s = current(); if (!s || !s->cv) return;
    Canvas* c = s->cv;
    for (int i = 0; i < c->w * c->h; ++i) c->px[i] = color;
}
void guiRect(int x, int y, int w, int h, u32 color) {
    Slot* s = current(); if (!s || !s->cv) return;
    Canvas* c = s->cv;
    int x0 = x < 0 ? 0 : x, y0 = y < 0 ? 0 : y;
    int x1 = x + w > c->w ? c->w : x + w, y1 = y + h > c->h ? c->h : y + h;
    for (int yy = y0; yy < y1; ++yy)
        for (int xx = x0; xx < x1; ++xx) c->px[yy * c->w + xx] = color;
}
// Шрифт программ: тот же Inter, что у окон стола, а не моноширинный шрифт консоли
// (с ним надписи шли вразрядку). style: размер в точках, биты 16-23 - насыщенность
// в сотнях (4 - обычный, 6 - полужирный, 7 - жирный), бит 24 - моноширинный.
const ui::Face* faceOf(u32 style) {
    int size = (int)(style & 0xFFFF);
    if (size < 8) size = 15;
    if (size > 200) size = 200;   // крупные окна игр: текст рисуется в настоящем размере
    int w = (int)((style >> 16) & 0xFF) * 100;
    if (w < 200 || w > 900) w = ui::MEDIUM;
    return ui::font(size, w, (style >> 24) & 1 ? ui::MONO : ui::SANS);
}

int guiTextEx(int x, int y, const char* str, u32 color, u32 style) {
    Slot* s = current(); if (!s || !s->cv) return 0;
    const ui::Face* f = faceOf(style);
    if (!f) return 0;
    Canvas* c = s->cv;
    const auto& fbi = fb::get();
    // y - верх строки высотой lineHeight: как было у yv_text, текст по центру строки.
    int lh = ui::lineHeight(f), asc = ui::ascent(f), desc = ui::descent(f);
    int base = y + (lh - (asc + desc)) / 2 + asc;
    int pen = x * 64;
    u32 prev = 0;
    int len = (int)strlen(str);
    if (len > 1024) len = 1024;
    for (int i = 0; i < len;) {
        u32 cp; i += ui::utf8Decode(str + i, len - i, cp);
        if (cp == '\n') break;
        if (prev) pen += ui::kern64(f, prev, cp);
        ui::Glyph g{};
        if (ui::glyph(f, cp, g) && g.bmp) {
            int gx = ((pen + 32) >> 6) + g.bx, gy = base - g.by;
            for (int j = 0; j < g.h; ++j) {
                int py = gy + j;
                if (py < 0 || py >= c->h) continue;
                for (int k = 0; k < g.w; ++k) {
                    int px_ = gx + k;
                    u8 cov = g.bmp[j * g.w + k];
                    if (!cov || px_ < 0 || px_ >= c->w) continue;
                    u32& dst = c->px[py * c->w + px_];
                    dst = fb::blendPacked(color, dst, cov, fbi.red_shift, fbi.green_shift, fbi.blue_shift);
                }
            }
        }
        pen += g.adv64 ? g.adv64 : ui::advance64(f, cp);
        prev = cp;
    }
    s->dirty = true;
    return (pen + 32) >> 6;
}

int textWidthEx(const char* str, u32 style) {
    const ui::Face* f = faceOf(style);
    return f ? ui::textWidth(f, str) : 0;
}

void guiText(int x, int y, const char* str, u32 color) {
    // Старый вызов: строка высотой 21 точка, как у прежнего шрифта.
    const ui::Face* f = faceOf(TEXT_STYLE);
    int dy = f ? (21 - ui::lineHeight(f)) / 2 : 0;
    guiTextEx(x, y + dy, str, color, TEXT_STYLE);
}
void guiPixel(int x, int y, u32 color) { Slot* s = current(); if (s) px(s, x, y, color); }
bool guiBlit(const u32* src, int w, int h, int x, int y) {
    Slot* s = current();
    if (!s || !s->cv || w <= 0 || h <= 0 || w > MAX_CW || h > MAX_CH) return false;
    if (!userRange(src, (u64)w * (u64)h * 4)) return false;
    // x = INT_MIN давал -x = INT_MIN, и запись уходила далеко за холст.
    if (x <= -MAX_CW || y <= -MAX_CH || x >= MAX_CW || y >= MAX_CH) return false;
    Canvas* c = s->cv;
    int x0 = x < 0 ? -x : 0, y0 = y < 0 ? -y : 0;
    int x1 = x + w > c->w ? c->w - x : w, y1 = y + h > c->h ? c->h - y : h;
    for (int yy = y0; yy < y1; ++yy) {
        const u32* row = src + (u64)yy * (u64)w;
        u32* dst = c->px + (u64)(y + yy) * (u64)c->w + x;
        for (int xx = x0; xx < x1; ++xx) dst[xx] = row[xx];
    }
    return true;
}
void flush() { Slot* s = current(); if (s) s->dirty = true; }

bool pollEvent(Event* out) {
    Slot* s = current(); if (!s) return false;
    if (s->et == s->eh) return false;
    *out = s->ev[s->et];
    s->et = (s->et + 1) % EVQ;
    return true;
}

int  maxSlots() { return MAX; }
// Ждущая запуска программа тоже живая: окно не должно закрыться раньше, чем она стартовала.
bool slotCrashed(int slot) { return slot >= 0 && slot < MAX && g_slot[slot] && g_slot[slot]->crashed; }
bool slotRunning(int slot) { return slot >= 0 && slot < MAX && g_slot[slot] && (g_slot[slot]->running || g_slot[slot]->launch); }
const char* slotName(int slot) { return (slot >= 0 && slot < MAX && g_slot[slot]) ? g_slot[slot]->name : ""; }
const Canvas* canvas(int slot) {
    return (slot >= 0 && slot < MAX && g_slot[slot]) ? __atomic_load_n(&g_slot[slot]->cv, __ATOMIC_ACQUIRE) : nullptr;
}
u32* canvasOf(int slot) { const Canvas* c = canvas(slot); return c ? const_cast<u32*>(c->px) : nullptr; }

bool setCanvasSize(int w, int h) {
    Slot* s = current();
    if (!s || w < 16 || h < 16 || w > MAX_CW || h > MAX_CH) return false;
    if (s->cv && s->cv->w == w && s->cv->h == h) return true;
    if (!swapCanvas(s, w, h)) return false;
    s->dirty = true;
    return true;
}

void setTitle(const char* t, u64 len) {
    Slot* s = current(); if (!s) return;
    if (len > sizeof(s->title) - 1) len = sizeof(s->title) - 1;
    u64 i = 0;
    for (; i < len && t[i]; ++i) s->title[i] = t[i];
    s->title[i] = 0;
    s->titleNew = true;
}

u64 windowSize() { Slot* s = current(); return s ? ((u64)(u32)s->winW << 32) | (u32)s->winH : 0; }

void reportWindowSize(int slot, int w, int h) {
    if (slot < 0 || slot >= MAX || !g_slot[slot]) return;
    Slot* s = g_slot[slot];
    if (s->winW == w && s->winH == h) return;
    s->winW = w; s->winH = h;
    postEvent(slot, { EV_RESIZE, 0, w, h });
}

bool takeTitle(int slot, char* out, int cap) {
    if (slot < 0 || slot >= MAX || !g_slot[slot] || !g_slot[slot]->titleNew) return false;
    Slot* s = g_slot[slot];
    s->titleNew = false;
    int i = 0;
    for (; i < cap - 1 && s->title[i]; ++i) out[i] = s->title[i];
    out[i] = 0;
    return true;
}

// Мало, что адрес в слоте: страница должна быть отображена, иначе чтение из ядра
// (в вызове IF=0) уходило в панику вместо падения программы.
bool userRange(const void* p, u64 len) {
    Slot* s = current();
    u64 a = (u64)p;
    if (!s || !s->cr3 || a < s->base || len > SLOT_SPAN || a + len < a || a + len > s->base + SLOT_SPAN) return false;
    u64 last = len ? a + len - 1 : a;
    for (u64 pg = a & ~0xFFFull; pg <= last; pg += 4096)
        if (!vmm::userPage(s->cr3, pg)) return false;
    return true;
}

bool userString(const char* p, u64 max) {
    for (u64 i = 0; i < max; ++i) {
        if (!userRange(p + i, 1)) return false;
        if (!p[i]) return true;
    }
    return true;
}

int slotOfOwner(void* owner) {
    for (int i = 0; owner && i < MAX; ++i) if (g_slot[i] == owner) return i;
    return -1;
}
u64 slotSize(int slot) { return (slot >= 0 && slot < MAX && g_slot[slot]) ? g_slot[slot]->size : 0; }
bool takeDirty(int slot) {
    if (slot < 0 || slot >= MAX || !g_slot[slot]) return false;
    bool d = g_slot[slot]->dirty; g_slot[slot]->dirty = false; return d;
}
void postEvent(int slot, const Event& e) {
    if (slot < 0 || slot >= MAX || !g_slot[slot]) return;
    Slot* s = g_slot[slot];
    int nx = (s->eh + 1) % EVQ;
    if (nx == s->et) return;
    s->ev[s->eh] = e;
    s->eh = nx;
}

static u32 g_prng = 0x1234567;
static u32 prnd() { g_prng ^= g_prng << 13; g_prng ^= g_prng >> 17; g_prng ^= g_prng << 5; return g_prng; }

bool kill(int slot) {
    if (slot < 0 || slot >= MAX || !g_slot[slot]) return false;
    Slot* s = g_slot[slot];
    if (!s->running && !s->launch) return false;
    s->running = false; s->launch = false; s->eh = 0; s->et = 0;
    sched::setCr3(s->tid, 0);
    bool ok = sched::resetThread(s->tid, runnerEntry);
    if (s->cr3) { vmm::freeSpace(s->cr3); s->cr3 = 0; }
    s->mapped = false;
    s->dirty = true;
    return ok;
}

void corrupt(int slot) {
    if (slot < 0 || slot >= MAX || !g_slot[slot] || !g_slot[slot]->running) return;
    Slot* s = g_slot[slot];
    Canvas* c = s->cv;
    if (!c) return;
    for (int n = 0; n < 400; ++n) {
        int x = prnd() % c->w, y = prnd() % c->h, w = 4 + prnd() % 40, h = 2 + prnd() % 12;
        u32 col = prnd() | 0xFF000000;
        for (int dy = 0; dy < h && y + dy < c->h; ++dy)
            for (int dx = 0; dx < w && x + dx < c->w; ++dx) c->px[(y + dy) * c->w + (x + dx)] = col;
    }
    s->dirty = true;
}

void chaos(int slot) {
    if (slot < 0 || slot >= MAX || !g_slot[slot] || !g_slot[slot]->running) return;
    for (int i = 0; i < 24; ++i) {
        Event e;
        if (prnd() & 1) { e = { 1 , (u32)(' ' + prnd() % 90), 0, 0 }; }
        else           { e = { 3 , 0, (int)(prnd() % CW), (int)(prnd() % CH) }; }
        postEvent(slot, e);
    }
}

namespace {
constexpr int REQ_Q = 16;
constexpr int CLIP_CAP = 4096;
Lock g_reqLk, g_clipLk;
DeskReq g_req[REQ_Q];
int g_reqHead = 0, g_reqTail = 0;
char g_clip[CLIP_CAP];
int g_clipLen = 0;
}

bool pushDeskReq(const DeskReq& r) {
    Guard g(g_reqLk);
    int nx = (g_reqHead + 1) % REQ_Q;
    if (nx == g_reqTail) return false;          // стол не успевает: просьба отклонена
    g_req[g_reqHead] = r;
    g_reqHead = nx;
    return true;
}

bool takeDeskReq(DeskReq& out) {
    Guard g(g_reqLk);
    if (g_reqTail == g_reqHead) return false;
    out = g_req[g_reqTail];
    g_reqTail = (g_reqTail + 1) % REQ_Q;
    return true;
}

void clipSnapshot(const char* s, int len) {
    Guard g(g_clipLk);
    if (len > CLIP_CAP) len = CLIP_CAP;
    if (len < 0) len = 0;
    memcpy(g_clip, s, (u64)len);
    g_clipLen = len;
}

int clipCopy(char* out, int cap) {
    Guard g(g_clipLk);
    int n = g_clipLen < cap ? g_clipLen : cap;
    memcpy(out, g_clip, (u64)n);
    return n;
}

// Ещё памяти программе: страницы сразу за её .bss, до 64 МБ сверх неё и не ближе 1 МБ
// к стеку. Вернёт адрес начала нового куска или 0.
u64 grow(u64 bytes) {
    Slot* s = current();
    if (!s || !s->mapped || !bytes) return 0;
    constexpr u64 GROW_MAX = 64ull << 20;
    u64 pages = (bytes + 4095) / 4096;
    u64 start = s->brk;
    u64 limit = s->base + 0x06000000 - (1ull << 20);
    u64 firstBrk = s->base + (s->size + 4095) / 4096 * 4096 + 2048ull * 4096;
    if (pages > GROW_MAX / 4096 || start + pages * 4096 > limit || start + pages * 4096 - firstBrk > GROW_MAX) return 0;
    for (u64 i = 0; i < pages; ++i)
        if (!vmm::mapUserPageIn(s->cr3, start + i * 4096)) { s->brk = start + i * 4096; return 0; }
    s->brk = start + pages * 4096;
    return start;
}
}
