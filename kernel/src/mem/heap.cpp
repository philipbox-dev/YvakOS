// ЫвакОС - реализация кучи (первое подходящее, со слиянием соседей).
#include "heap.hpp"
#include "pmm.hpp"

namespace yvak::heap {
namespace {
struct Block {
    u64    size;
    Block* next;
    Block* prev;
    u64    free;
};
static_assert(sizeof(Block) % 16 == 0, "заголовок блока должен сохранять выравнивание");

// Раньше первый кусок был в четверть памяти (до гигабайта) и куски по 256 МБ никогда не
// возвращались: стол в простое занимал ~130 МБ, а у системы числился гигабайт, и этой
// памяти не видели программы Linux. Теперь куча начинает с 64 МБ, растёт по 32 МБ и
// отдаёт опустевшие куски, оставляя себе запас SPARE_BYTES.
constexpr u64 ARENA_MIN_PAGES = 4096;
constexpr u64 ARENA_MAX_PAGES = FIRST_ARENA_BYTES / 4096;
constexpr u64 ALIGN = 16;
// Первый кусок был единственным и упирался в гигабайт. На мониторе 3840x2560 одно
// развёрнутое окно это сорок мегабайт поверхности, и после пары таких окон, кэша
// Телеграма и подложек выключения kmalloc отвечал нулём: окно жило в панели задач,
// а на экране не рисовалось. Теперь при нехватке берётся новый кусок у pmm.
constexpr u64 GROW_PAGES = 8192;
constexpr int MAX_ARENAS = 512;
// Оставляю свободным запас для DMA, стеков и страничных таблиц: они берут память в обход кучи.
constexpr u64 KEEP_FREE_BYTES = 512ull << 20;

// Куски, взятые у pmm после первого: их можно вернуть, когда они опустеют целиком.
struct Arena { Block* start; u64 phys; u64 pages; };
Arena g_arenas[MAX_ARENAS];
int g_narenas = 0;

Block* g_head = nullptr;
Block* g_rover = nullptr;
u64 g_total = 0;
u64 g_used = 0;

inline u64 alignUp(u64 v) { return (v + ALIGN - 1) & ~(ALIGN - 1); }

// Соседи по списку могут лежать в разных кусках, сливать можно только вплотную.
inline bool touches(const Block* a, const Block* b) {
    return reinterpret_cast<const u8*>(a) + sizeof(Block) + a->size == reinterpret_cast<const u8*>(b);
}

volatile int g_spin = 0;

// Запрет прерываний защищает только от своего ядра, от соседних нужна защёлка.
struct Lock {
    u64 flags;
    Lock() {
#ifdef YVAK_HOST_TEST
        flags = 0;
#else
        asm volatile("pushfq; pop %0; cli" : "=r"(flags) :: "memory");
#endif
        while (__atomic_exchange_n(&g_spin, 1, __ATOMIC_ACQUIRE)) {}
    }
    ~Lock() {
        __atomic_store_n(&g_spin, 0, __ATOMIC_RELEASE);
        if (flags & (1u << 9)) asm volatile("sti" ::: "memory");
    }
};

Block* addArena(u64 phys, u64 pages) {
    if (g_narenas == MAX_ARENAS) { pmm::freeContiguous(phys, pages); return nullptr; }
    auto* a = reinterpret_cast<Block*>(pmm::phys2virt(phys));
    g_arenas[g_narenas++] = { a, phys, pages };
    a->size = pages * pmm::PAGE - sizeof(Block);
    a->next = nullptr;
    a->free = true;
    Block* tail = g_head;
    while (tail && tail->next) tail = tail->next;
    a->prev = tail;
    if (tail) tail->next = a;
    else g_head = a;
    g_total += a->size;
    return a;
}

Block* grow(u64 size) {
    u64 need = (size + 2 * sizeof(Block) + pmm::PAGE - 1) / pmm::PAGE;
    u64 pages = need > GROW_PAGES ? need : GROW_PAGES;
    u64 free = pmm::freeBytes();
    if (free < KEEP_FREE_BYTES + need * pmm::PAGE) return nullptr;
    u64 room = (free - KEEP_FREE_BYTES) / pmm::PAGE;
    if (pages > room) pages = room;
    // Целиком подряд может не найтись: ужимаю вдвое, но не меньше нужного.
    for (;;) {
        if (u64 phys = pmm::allocContiguous(pages)) return addArena(phys, pages);
        if (pages == need) return nullptr;
        pages = pages / 2 > need ? pages / 2 : need;
    }
}

void releaseIfEmpty(Block* f);

Block* take(Block* b, u64 size) {
    if (b->size >= size + sizeof(Block) + ALIGN) {
        auto* nb = reinterpret_cast<Block*>(reinterpret_cast<u8*>(b) + sizeof(Block) + size);
        nb->size = b->size - size - sizeof(Block);
        nb->next = b->next;
        nb->prev = b;
        nb->free = true;
        if (b->next) b->next->prev = nb;
        b->size = size;
        b->next = nb;
    }
    b->free = false;
    g_used += b->size;
    g_rover = b->next ? b->next : g_head;
    return b;
}
}

void init() {
    u64 pages = pmm::freeBytes() / pmm::PAGE / 4;
    if (pages < ARENA_MIN_PAGES) pages = ARENA_MIN_PAGES;
    if (pages > ARENA_MAX_PAGES) pages = ARENA_MAX_PAGES;
    u64 phys = pmm::allocContiguous(pages);
    if (!phys) {
        for (u64 p = pages / 2; p >= 64; p /= 2) {
            phys = pmm::allocContiguous(p);
            if (phys) { pages = p; break; }
        }
    }
    if (!phys) {
        g_head = nullptr; g_rover = nullptr; g_total = 0; g_used = 0;
        return;
    }

    u64 bytes = pages * pmm::PAGE;
    g_head = reinterpret_cast<Block*>(pmm::phys2virt(phys));
    g_head->size = bytes - sizeof(Block);
    g_head->next = nullptr;
    g_head->prev = nullptr;
    g_head->free = true;
    g_rover = g_head;
    g_total = g_head->size;
    g_used = 0;
}

// Большие куски: кольцо из BIG_SLOTS записей. Пишется под тем же замком, что и куча.
constexpr int BIG_SLOTS = 256;
BigAlloc g_big[BIG_SLOTS];

void noteBig(void* p, u64 size, void* caller) {
    if (!p || size < BIG_BYTES) return;
    for (BigAlloc& b : g_big) if (!b.ptr) { b = { p, size, caller }; return; }
}
void forgetBig(void* p) { for (BigAlloc& b : g_big) if (b.ptr == p) { b.ptr = nullptr; return; } }

void* kmallocLocked(u64 size);

void* kmalloc(u64 size) { return kmallocFrom(size, __builtin_return_address(0)); }

void* kmallocFrom(u64 size, void* caller) {
    if (size == 0 || !g_head) return nullptr;
    Lock lk;
    void* p = kmallocLocked(size);
    noteBig(p, size, caller);
    return p;
}

int bigAllocs(BigAlloc* out, int cap) {
    Lock lk;
    int n = 0;
    for (const BigAlloc& b : g_big) if (b.ptr && n < cap) out[n++] = b;
    return n;
}

void* kmallocLocked(u64 size) {
    size = alignUp(size);

    Block* start = g_rover ? g_rover : g_head;
    Block* b = start;
    do {
        if (b->free && b->size >= size) return reinterpret_cast<u8*>(take(b, size)) + sizeof(Block);
        b = b->next ? b->next : g_head;
    } while (b != start);
    Block* fresh = grow(size);
    return fresh ? reinterpret_cast<u8*>(take(fresh, size)) + sizeof(Block) : nullptr;
}

void kfree(void* ptr) {
    if (!ptr) return;
    Lock lk;
    forgetBig(ptr);
    auto* b = reinterpret_cast<Block*>(reinterpret_cast<u8*>(ptr) - sizeof(Block));
    if (b->free) return;
    b->free = true;
    g_used -= b->size;

    if (b->next && b->next->free && touches(b, b->next)) {
        Block* n = b->next;
        if (g_rover == n) g_rover = b;
        b->size += sizeof(Block) + n->size;
        b->next = n->next;
        if (b->next) b->next->prev = b;
    }
    if (b->prev && b->prev->free && touches(b->prev, b)) {
        Block* p = b->prev;
        if (g_rover == b) g_rover = p;
        p->size += sizeof(Block) + b->size;
        p->next = b->next;
        if (p->next) p->next->prev = p;
        b = p;
    }
    releaseIfEmpty(b);
}

namespace {
// Свободный блок f целиком занимает свой кусок, и без него запас остаётся: отдать pmm.
void releaseIfEmpty(Block* f) {
    if (g_total - g_used - f->size < SPARE_BYTES) return;
    for (int i = 0; i < g_narenas; ++i) {
        Arena& a = g_arenas[i];
        if (a.start != f || f->size + sizeof(Block) != a.pages * pmm::PAGE) continue;
        if (f->prev) f->prev->next = f->next; else g_head = f->next;
        if (f->next) f->next->prev = f->prev;
        if (g_rover == f) g_rover = g_head;
        g_total -= f->size;
        u64 phys = a.phys, pages = a.pages;
        a = g_arenas[--g_narenas];
        pmm::freeContiguous(phys, pages);
        return;
    }
}
}  // namespace

u64 totalBytes() { return g_total; }
u64 usedBytes()  { return g_used; }
}
