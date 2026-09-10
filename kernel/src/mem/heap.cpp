// ЫвакОС - реализация кучи (первое подходящее, со слиянием соседей).
#include "heap.hpp"
#include "pmm.hpp"

namespace yvak::heap {

namespace {

struct Block {
    u64    size;     // размер полезной части (без заголовка)
    Block* next;
    bool   free;
};

constexpr u64 ARENA_PAGES = 4096;          // 16 МиБ
constexpr u64 ALIGN = 16;

Block* g_head = nullptr;
u64 g_total = 0;
u64 g_used = 0;

inline u64 alignUp(u64 v) { return (v + ALIGN - 1) & ~(ALIGN - 1); }

// Взаимное исключение куча-операций: на одном ядре достаточно запретить
// прерывания (таймер не переключит поток посреди правки free-list). Без этого
// параллельные kmalloc/kfree из разных потоков рушат список.
struct Lock {
    u64 flags;
    Lock() { asm volatile("pushfq; pop %0; cli" : "=r"(flags) :: "memory"); }
    ~Lock() { if (flags & (1u << 9)) asm volatile("sti" ::: "memory"); }
};

} // namespace

void init() {
    // Запасной путь (когда 16 МиБ подряд не нашлось) раньше был сломан: сколько
    // бы страниц ни выделилось на самом деле, арена всё равно объявлялась на
    // ARENA_PAGES. Куча спокойно раздавала память за концом того, что ей
    // принадлежит, и падало потом совсем в другом месте. Теперь размер считаем
    // от того, что реально дали, и запоминаем в pages.
    u64 pages = ARENA_PAGES;
    u64 phys = pmm::allocContiguous(pages);
    if (!phys) {
        for (u64 p = ARENA_PAGES / 2; p >= 64; p /= 2) {
            phys = pmm::allocContiguous(p);
            if (phys) { pages = p; break; }
        }
    }
    if (!phys) {
        // Совсем нет памяти. Раньше здесь молча писали по phys2virt(0), то есть
        // в самое начало физической памяти - лучше честно остаться без кучи:
        // kmalloc будет отдавать nullptr, и вызывающие это уже умеют.
        g_head = nullptr; g_total = 0; g_used = 0;
        return;
    }

    u64 bytes = pages * pmm::PAGE;
    g_head = reinterpret_cast<Block*>(pmm::phys2virt(phys));
    g_head->size = bytes - sizeof(Block);
    g_head->next = nullptr;
    g_head->free = true;
    g_total = g_head->size;
    g_used = 0;
}

void* kmalloc(u64 size) {
    if (size == 0) return nullptr;
    Lock lk;
    size = alignUp(size);

    for (Block* b = g_head; b; b = b->next) {
        if (!b->free || b->size < size) continue;

        // Разбить блок, если остаётся место под ещё один заголовок.
        if (b->size >= size + sizeof(Block) + ALIGN) {
            auto* nb = reinterpret_cast<Block*>(
                reinterpret_cast<u8*>(b) + sizeof(Block) + size);
            nb->size = b->size - size - sizeof(Block);
            nb->next = b->next;
            nb->free = true;
            b->size = size;
            b->next = nb;
        }
        b->free = false;
        g_used += b->size;
        return reinterpret_cast<u8*>(b) + sizeof(Block);
    }
    return nullptr; // нет памяти
}

void kfree(void* ptr) {
    if (!ptr) return;
    Lock lk;
    auto* b = reinterpret_cast<Block*>(reinterpret_cast<u8*>(ptr) - sizeof(Block));
    b->free = true;
    g_used -= b->size;

    // Слияние соседних свободных блоков.
    for (Block* c = g_head; c; c = c->next) {
        while (c->free && c->next && c->next->free) {
            c->size += sizeof(Block) + c->next->size;
            c->next = c->next->next;
        }
    }
}

u64 totalBytes() { return g_total; }
u64 usedBytes()  { return g_used; }

} // namespace yvak::heap
