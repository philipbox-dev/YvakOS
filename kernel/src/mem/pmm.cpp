// ЫвакОС - реализация PMM.
#include "pmm.hpp"
#include "../limine.h"

namespace yvak::pmm {
namespace {
u64   g_hhdm = 0;
u64*  g_bitmap = nullptr;       // бит на страницу, 1 - занята
u64   g_frames = 0;
u64   g_used = 0;
u64   g_usable = 0;
u64   g_hint = 0;
u64   g_words = 0;
u64   g_low = 0;                // слова ниже заняты целиком: поиск начинаю отсюда

constexpr u64 FULL = ~0ull;
inline void setUsed(u64 i)  { g_bitmap[i >> 6] |= 1ull << (i & 63); }
inline void setFree(u64 i)  { g_bitmap[i >> 6] &= ~(1ull << (i & 63)); if ((i >> 6) < g_low) g_low = i >> 6; }
inline bool isUsed(u64 i)   { return g_bitmap[i >> 6] >> (i & 63) & 1; }

// Раньше свободное место искал по одному биту с начала памяти и с закрытыми прерываниями:
// на каждый большой кусок уходили миллисекунды. Теперь по 64 страницы за шаг.
void skipFull() { while (g_low < g_words && g_bitmap[g_low] == FULL) ++g_low; }

// Начало n свободных страниц подряд ниже last или 0.
u64 findRun(u64 n, u64 last) {
    skipFull();
    u64 run = 0;
    for (u64 i = g_low * 64; i < last;) {
        u64 w = g_bitmap[i >> 6] >> (i & 63), left = 64 - (i & 63);
        if (w & 1) {
            run = 0;
            u64 busy = ~w ? (u64)__builtin_ctzll(~w) : 64;
            i += busy < left ? busy : left;
            continue;
        }
        u64 free = w ? (u64)__builtin_ctzll(w) : 64;
        if (free > left) free = left;
        if (free > last - i) free = last - i;
        run += free;
        i += free;
        if (run >= n) return i - run;
    }
    return 0;
}

u64 takeRun(u64 n, u64 last) {
    if (!n) return 0;
    u64 start = findRun(n, last);
    if (!start) return 0;
    for (u64 k = 0; k < n; ++k) setUsed(start + k);
    g_used += n;
    return start * PAGE;
}

// До n страниц по одной, начиная с подсказки. Возвращает, сколько нашлось.
int takeSome(u64* out, int n) {
    int got = 0;
    if (g_hint >= g_words) g_hint = 0;
    for (u64 scan = 0; scan <= g_words && got < n; ++scan) {
        u64& w = g_bitmap[g_hint];
        while (w != FULL && got < n) {
            u64 bit = (u64)__builtin_ctzll(~w);
            w |= 1ull << bit;
            out[got++] = (g_hint * 64 + bit) * PAGE;
        }
        if (got < n && ++g_hint >= g_words) g_hint = 0;
    }
    g_used += (u64)got;
    return got;
}
}

namespace {
volatile int g_spin = 0;
#ifdef YVAK_HOST_TEST
struct Guard { Guard() {} };     // тест на обычной системе: закрывать прерывания нельзя
#else
struct Guard {
    u64 flags;
    Guard() {
        asm volatile("pushfq; pop %0; cli" : "=r"(flags) :: "memory");
        while (__atomic_exchange_n(&g_spin, 1, __ATOMIC_ACQUIRE)) asm volatile("pause");
    }
    ~Guard() {
        __atomic_store_n(&g_spin, 0, __ATOMIC_RELEASE);
        if (flags & (1u << 9)) asm volatile("sti" ::: "memory");
    }
};
#endif
}

u64 hhdm() { return g_hhdm; }
void* phys2virt(u64 phys) { return reinterpret_cast<void*>(phys + g_hhdm); }

void init(u64 hhdmOffset, const limine_memmap_response* mm) {
    g_hhdm = hhdmOffset;

    u64 top = 0;
    for (u64 i = 0; i < mm->entry_count; ++i) {
        const auto* e = mm->entries[i];
        if (e->type == LIMINE_MEMMAP_USABLE) {
            u64 end = e->base + e->length;
            if (end > top) top = end;
        }
    }
    g_frames = top / PAGE;
    g_words = (g_frames + 63) / 64;
    u64 bitmapBytes = g_words * 8;

    u64 bitmapPhys = 0;
    for (u64 i = 0; i < mm->entry_count; ++i) {
        const auto* e = mm->entries[i];
        if (e->type == LIMINE_MEMMAP_USABLE && e->length >= bitmapBytes) {
            bitmapPhys = e->base;
            break;
        }
    }
    g_bitmap = reinterpret_cast<u64*>(bitmapPhys + g_hhdm);

    for (u64 i = 0; i < g_words; ++i) g_bitmap[i] = FULL;
    g_low = g_words;
    g_used = g_frames;
    // продам кирпичи
    g_usable = 0;
    for (u64 i = 0; i < mm->entry_count; ++i) {
        const auto* e = mm->entries[i];
        if (e->type != LIMINE_MEMMAP_USABLE) continue;
        u64 start = e->base / PAGE;
        u64 count = e->length / PAGE;
        for (u64 f = 0; f < count; ++f) {
            if (isUsed(start + f)) { setFree(start + f); --g_used; ++g_usable; }
        }
    }

    if (!isUsed(0)) { setUsed(0); ++g_used; }
    u64 bmStart = bitmapPhys / PAGE;
    u64 bmCount = (bitmapBytes + PAGE - 1) / PAGE;
    for (u64 f = 0; f < bmCount; ++f) {
        if (!isUsed(bmStart + f)) { setUsed(bmStart + f); ++g_used; }
    }
}

u64 alloc() {
    Guard guard;
    u64 phys = 0;
    return takeSome(&phys, 1) ? phys : 0;
}

int allocMany(u64* out, int n) {
    Guard guard;
    return takeSome(out, n);
}

u64 allocBelow(u64 limit) { return allocContiguousBelow(1, limit); }

u64 allocContiguousBelow(u64 n, u64 limit) {
    Guard guard;
    u64 last = limit / PAGE;
    return takeRun(n, last < g_frames ? last : g_frames);
}

u64 allocContiguous(u64 n) {
    Guard guard;
    return takeRun(n, g_frames);
}

void free(u64 phys) {
    Guard guard;
    u64 i = phys / PAGE;
    if (i < g_frames && isUsed(i)) { setFree(i); --g_used; }
}

void freeMany(const u64* phys, int n) {
    Guard guard;
    for (int k = 0; k < n; ++k) {
        u64 i = phys[k] / PAGE;
        if (i < g_frames && isUsed(i)) { setFree(i); --g_used; }
    }
}

void freeContiguous(u64 phys, u64 n) {
    Guard guard;
    for (u64 k = 0; k < n; ++k) {
        u64 i = phys / PAGE + k;
        if (i < g_frames && isUsed(i)) { setFree(i); --g_used; }
    }
}

u64 totalFrames() { return g_usable; }

u64 usedFrames()  { return g_usable - (g_frames - g_used); }
u64 totalBytes()  { return g_usable * PAGE; }
u64 freeBytes()   { return (g_frames - g_used) * PAGE; }
}
