// ЫвакОС - реализация PMM.
#include "pmm.hpp"
#include "../limine.h"

namespace yvak::pmm {

namespace {

u64   g_hhdm = 0;
u8*   g_bitmap = nullptr;     // виртуальный (HHDM) указатель на карту
u64   g_frames = 0;
u64   g_used = 0;
u64   g_usable = 0;    // кадров, которые реально ОЗУ (без дыр адресного пространства)
u64   g_hint = 0;

inline void setUsed(u64 i)  { g_bitmap[i >> 3] |= (u8)(1u << (i & 7)); }
inline void setFree(u64 i)  { g_bitmap[i >> 3] &= (u8)~(1u << (i & 7)); }
inline bool isUsed(u64 i)   { return g_bitmap[i >> 3] & (1u << (i & 7)); }

} // namespace

u64 hhdm() { return g_hhdm; }
void* phys2virt(u64 phys) { return reinterpret_cast<void*>(phys + g_hhdm); }

void init(u64 hhdmOffset, const limine_memmap_response* mm) {
    g_hhdm = hhdmOffset;

    // 1. Наибольший физический адрес среди полезных областей.
    u64 top = 0;
    for (u64 i = 0; i < mm->entry_count; ++i) {
        const auto* e = mm->entries[i];
        if (e->type == LIMINE_MEMMAP_USABLE) {
            u64 end = e->base + e->length;
            if (end > top) top = end;
        }
    }
    g_frames = top / PAGE;
    u64 bitmapBytes = (g_frames + 7) / 8;

    // 2. Найти полезную область, куда положить саму карту.
    u64 bitmapPhys = 0;
    for (u64 i = 0; i < mm->entry_count; ++i) {
        const auto* e = mm->entries[i];
        if (e->type == LIMINE_MEMMAP_USABLE && e->length >= bitmapBytes) {
            bitmapPhys = e->base;
            break;
        }
    }
    g_bitmap = reinterpret_cast<u8*>(bitmapPhys + g_hhdm);

    // 3. Всё занято по умолчанию.
    for (u64 i = 0; i < bitmapBytes; ++i) g_bitmap[i] = 0xFF;
    g_used = g_frames;

    // 4. Освободить полезные области. Заодно считаем, сколько кадров реально
    // является ОЗУ: g_frames - это ВЕСЬ диапазон адресов до последней полезной
    // области, вместе с дырами под MMIO и зарезервированным. Считать его за
    // объём памяти нельзя - на машине с 6 ГиБ система бодро докладывала о
    // 8192 МиБ, из которых 2 "занято", хотя занято не было ничего.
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

    // 5. Зарезервировать кадр 0 и кадры самой карты.
    if (!isUsed(0)) { setUsed(0); ++g_used; }
    u64 bmStart = bitmapPhys / PAGE;
    u64 bmCount = (bitmapBytes + PAGE - 1) / PAGE;
    for (u64 f = 0; f < bmCount; ++f) {
        if (!isUsed(bmStart + f)) { setUsed(bmStart + f); ++g_used; }
    }
}

u64 alloc() {
    for (u64 scan = 0; scan < g_frames; ++scan) {
        u64 i = g_hint + scan;
        if (i >= g_frames) i -= g_frames;
        if (!isUsed(i)) {
            setUsed(i);
            ++g_used;
            g_hint = i + 1;
            return i * PAGE;
        }
    }
    return 0;
}

u64 allocContiguous(u64 n) {
    if (n == 0) return 0;
    u64 run = 0, start = 0;
    for (u64 i = 0; i < g_frames; ++i) {
        if (!isUsed(i)) {
            if (run == 0) start = i;
            if (++run == n) {
                for (u64 f = 0; f < n; ++f) { setUsed(start + f); ++g_used; }
                return start * PAGE;
            }
        } else {
            run = 0;
        }
    }
    return 0;
}

void free(u64 phys) {
    u64 i = phys / PAGE;
    if (i < g_frames && isUsed(i)) { setFree(i); --g_used; }
}

u64 totalFrames() { return g_usable; }
// Занятыми считаем только кадры ОЗУ: дыры адресного пространства помечены
// занятыми в карте, но памятью не являются и в статистику попадать не должны.
u64 usedFrames()  { return g_usable - (g_frames - g_used); }
u64 totalBytes()  { return g_usable * PAGE; }
u64 freeBytes()   { return (g_frames - g_used) * PAGE; }

} // namespace yvak::pmm
