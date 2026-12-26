// ЫвакОС - реализация VMM.

#include "vmm.hpp"
#include "pmm.hpp"
#include "../lib/string.h"
#include "../cpu/smp.hpp"

namespace yvak::vmm {
using yvak::u64;

namespace {
constexpr u64 ADDR_MASK = 0x000FFFFFFFFF000ull;
constexpr u64 P_PRESENT = 1, P_RW = 2, P_USER = 4;
constexpr u64 P_SHARED = 1ull << 9;   // страница общего объекта (memfd): не наша, не освобождать
constexpr u64 NX_BIT = (1ull << 63);

u64 g_bootCr3 = 0;

u64 readCr3() { u64 v; asm volatile("mov %%cr3, %0" : "=r"(v)); return v; }
void invlpg(u64 v) { asm volatile("invlpg (%0)" :: "r"(v) : "memory"); }

u64* virtOf(u64 phys) { return reinterpret_cast<u64*>(pmm::phys2virt(phys & ADDR_MASK)); }

u64* ensure(u64* table, u64 index) {
    u64 e = table[index];
    if (!(e & P_PRESENT)) {
        u64 frame = pmm::alloc();
        memset(pmm::phys2virt(frame), 0, 4096);
        table[index] = frame | P_PRESENT | P_RW | P_USER;
        return virtOf(frame);
    }
    table[index] = (e | P_RW | P_USER) & ~NX_BIT;
    return virtOf(e);
}

// Всё, что ниже, раздаёт страницы программам: только нижняя половина адресов.
// Без этой проверки mmap(MAP_FIXED) на адрес ядра менял страницу ядра на страницу
// программы во всех пространствах сразу (общие верхние таблицы).
constexpr u64 USER_TOP = 1ull << 47;

void* mapPageInto(u64 pml4Phys, u64 virt) {
    if (virt >= USER_TOP) return nullptr;
    u64 phys = pmm::alloc();
    if (!phys) return nullptr;
    memset(pmm::phys2virt(phys), 0, 4096);
    u64* pml4 = virtOf(pml4Phys);
    u64* pdpt = ensure(pml4, (virt >> 39) & 0x1FF);
    u64* pd   = ensure(pdpt, (virt >> 30) & 0x1FF);
    u64* pt   = ensure(pd,   (virt >> 21) & 0x1FF);
    u64 old = pt[(virt >> 12) & 0x1FF];
    pt[(virt >> 12) & 0x1FF] = phys | P_PRESENT | P_RW | P_USER;
    if ((readCr3() & ADDR_MASK) == (pml4Phys & ADDR_MASK)) invlpg(virt);
    if (old & P_PRESENT) {
        // Подмена: другие ядра могли запомнить прежнюю страницу. Освобождать после сброса.
        smp::flushTlbOthers(pml4Phys);
        if (!(old & P_SHARED)) pmm::free(old & ADDR_MASK);
    }
    return pmm::phys2virt(phys);
}
}

int mapUserFresh(u64 pml4Phys, u64 virt, int n) {
    if (n > FRESH_MAX) n = FRESH_MAX;
    if (virt >= USER_TOP || n <= 0) return 0;
    // Не дальше конца своей таблицы страниц: её ищем один раз на всю пачку.
    int room = 512 - (int)((virt >> 12) & 0x1FF);
    if (n > room) n = room;
    u64 page[FRESH_MAX];
    n = pmm::allocMany(page, n);
    if (!n) return 0;
    for (int i = 0; i < n; ++i) memset(pmm::phys2virt(page[i]), 0, 4096);
    u64* pt = ensure(ensure(ensure(virtOf(pml4Phys), (virt >> 39) & 0x1FF), (virt >> 30) & 0x1FF), (virt >> 21) & 0x1FF);
    u64* e = &pt[(virt >> 12) & 0x1FF];
    int used = 0;
    for (int i = 0; i < n; ++i) {
        if (e[i] & P_PRESENT) continue;
        // Пустую запись процессор не запоминает, сбрасывать TLB незачем.
        e[i] = page[used] | P_PRESENT | P_RW | P_USER;
        page[used++] = 0;
    }
    if (used < n) pmm::freeMany(page + used, n - used);
    return used;
}

void init() { g_bootCr3 = readCr3() & ADDR_MASK; }

// Только до SMP, на выделенных страницах .bss. Проверяем весь диапазон
// до изменения прав, чтобы при отказе загрузчик мог повторно занять память.
bool sealModule(void* base, u64 code, u64 size) {
    u64 start = reinterpret_cast<u64>(base);
    if (start < 0xffff800000000000ull || !code || code >= size ||
        ((start | code | size) & 4095) || start+size < start) return false;
    auto leaf = [](u64 v) -> u64* {
        u64* table = virtOf(kernelCr3());
        for (int shift = 39; shift > 12; shift -= 9) {
            u64 e = table[(v >> shift) & 511];
            if (!(e & P_PRESENT) || (e & ((1ull << 7) | NX_BIT))) return nullptr;
            table = virtOf(e);
        }
        return &table[(v >> 12) & 511];
    };
    for (u64 off = 0; off < size; off += 4096) {
        u64* p = leaf(start+off);
        if (!p || !(*p & P_PRESENT) || (*p & P_USER)) return false;
    }
    u32 efer, high;
    asm volatile("rdmsr" : "=a"(efer), "=d"(high) : "c"(0xc0000080u));
    for (u64 off = 0; off < size; off += 4096) {
        u64& p = *leaf(start+off);
        if (off < code) p &= ~(P_RW | NX_BIT);
        else if (efer & (1u << 11)) p |= NX_BIT;
        invlpg(start+off);
    }
    return true;
}

bool makeExecutable(void* p, u64 len) {
    constexpr u64 P_HUGE = 1ull << 7;
    u64 start = reinterpret_cast<u64>(p) & ~0xFFFull, end = reinterpret_cast<u64>(p) + len;
    u64* pml4 = virtOf(kernelCr3());
    for (u64 v = start; v < end; v += 4096) {
        u64& e4 = pml4[(v >> 39) & 0x1FF];
        if (!(e4 & P_PRESENT)) return false;
        e4 &= ~NX_BIT;
        u64& e3 = virtOf(e4)[(v >> 30) & 0x1FF];
        if (!(e3 & P_PRESENT)) return false;
        e3 &= ~NX_BIT;
        if (e3 & P_HUGE) continue;
        u64& e2 = virtOf(e3)[(v >> 21) & 0x1FF];
        if (!(e2 & P_PRESENT)) return false;
        e2 &= ~NX_BIT;
        if (e2 & P_HUGE) continue;
        u64& e1 = virtOf(e2)[(v >> 12) & 0x1FF];
        if (!(e1 & P_PRESENT)) return false;
        e1 &= ~NX_BIT;
    }
    u64 cr3 = readCr3();
    asm volatile("mov %0, %%cr3" :: "r"(cr3) : "memory");
    return true;
}
u64  kernelCr3() { return g_bootCr3 ? g_bootCr3 : (g_bootCr3 = readCr3() & ADDR_MASK); }

u64 createSpace() {
    u64 phys = pmm::alloc();
    if (!phys) return 0;
    u64* p = virtOf(phys);
    memset(p, 0, 4096);
    u64* k = virtOf(kernelCr3());
    for (int i = 256; i < 512; ++i) p[i] = k[i];
    return phys;
}

void freeSpace(u64 pml4Phys) {
    if (!pml4Phys) return;
    u64* pml4 = virtOf(pml4Phys);
    for (int i = 0; i < 256; ++i) {
        if (!(pml4[i] & P_PRESENT)) continue;
        u64* pdpt = virtOf(pml4[i]);
        for (int j = 0; j < 512; ++j) {
            if (!(pdpt[j] & P_PRESENT)) continue;
            u64* pd = virtOf(pdpt[j]);
            for (int k = 0; k < 512; ++k) {
                if (!(pd[k] & P_PRESENT)) continue;
                u64* pt = virtOf(pd[k]);
                u64 gone[512];
                int n = 0;
                for (int l = 0; l < 512; ++l)
                    if ((pt[l] & P_PRESENT) && !(pt[l] & P_SHARED)) gone[n++] = pt[l] & ADDR_MASK;
                pmm::freeMany(gone, n);
                pmm::free(pd[k] & ADDR_MASK);
            }
            pmm::free(pdpt[j] & ADDR_MASK);
        }
        pmm::free(pml4[i] & ADDR_MASK);
    }
    pmm::free(pml4Phys & ADDR_MASK);
}

void* mapUserPageIn(u64 pml4Phys, u64 virt) { return mapPageInto(pml4Phys, virt); }

namespace {
// Запись таблицы страниц для адреса программы, nullptr - промежуточной таблицы нет.
u64* pteOf(u64 pml4Phys, u64 virt) {
    if (!pml4Phys || virt >= (1ull << 47)) return nullptr;
    u64* t = virtOf(pml4Phys);
    for (int shift = 39; shift > 12; shift -= 9) {
        u64 e = t[(virt >> shift) & 0x1FF];
        if (!(e & P_PRESENT)) return nullptr;
        t = virtOf(e);
    }
    return &t[(virt >> 12) & 0x1FF];
}
}

bool isSharedPage(u64 pml4Phys, u64 virt) {
    u64* pte = pteOf(pml4Phys, virt & ~0xFFFull);
    return pte && (*pte & P_PRESENT) && (*pte & P_SHARED);
}

u64 unmapSharedRange(u64 pml4Phys, u64 start, u64 end) {
    bool cur = (readCr3() & ADDR_MASK) == (pml4Phys & ADDR_MASK);
    u64 n = 0;
    for (u64 v = start & ~0xFFFull; v < end; v += 4096) {
        u64* pte = pteOf(pml4Phys, v);
        if (!pte || !(*pte & P_PRESENT) || !(*pte & P_SHARED)) continue;
        *pte = 0;
        if (cur) invlpg(v);
        ++n;
    }
    if (n) smp::flushTlbOthers(pml4Phys);
    return n;
}

void* userPage(u64 pml4Phys, u64 virt) {
    u64* pte = pteOf(pml4Phys, virt & ~0xFFFull);
    if (!pte || !(*pte & P_PRESENT)) return nullptr;
    return pmm::phys2virt(*pte & ADDR_MASK);
}

// Ближайшая заведённая страница в [v, end) или end. Пустые таблицы проскакиваем целиком:
// программы резервируют гигабайты, а трогают малую часть.
u64 nextMapped(u64 pml4Phys, u64 v, u64 end) {
    v &= ~0xFFFull;
    while (v < end && v < USER_TOP) {
        u64* t = virtOf(pml4Phys);
        int shift = 39;
        for (; shift > 12; shift -= 9) {
            u64 e = t[(v >> shift) & 0x1FF];
            if (!(e & P_PRESENT)) break;
            t = virtOf(e);
        }
        if (shift > 12) { v = ((v >> shift) + 1) << shift; continue; }
        for (u64 i = (v >> 12) & 0x1FF; i < 512 && v < end; ++i, v += 4096) if (t[i] & P_PRESENT) return v;
    }
    return end;
}

// Снять страницы [start, end): пустые таблицы верхних уровней пропускаются целиком,
// поэтому снять зарезервированные, но не тронутые гигабайты быстро.
u64 unmapUserRange(u64 pml4Phys, u64 start, u64 end) {
    if (!pml4Phys) return 0;
    if (end > (1ull << 47)) end = 1ull << 47;
    start &= ~0xFFFull;
    bool cur = (readCr3() & ADDR_MASK) == (pml4Phys & ADDR_MASK);
    u64 freed = 0;
    // Страницы возвращаем пачками и только после сброса TLB на других ядрах.
    constexpr int BATCH = 256;
    u64 pending[BATCH];
    int np = 0;
    bool any = false;
    auto drain = [&] {
        if (any) smp::flushTlbOthers(pml4Phys);
        pmm::freeMany(pending, np);
        np = 0; any = false;
    };
    u64* pml4 = virtOf(pml4Phys);
    for (u64 v = start; v < end;) {
        u64 e4 = pml4[(v >> 39) & 0x1FF];
        if (!(e4 & P_PRESENT)) { v = ((v >> 39) + 1) << 39; continue; }
        u64* pdpt = virtOf(e4);
        u64 e3 = pdpt[(v >> 30) & 0x1FF];
        if (!(e3 & P_PRESENT)) { v = ((v >> 30) + 1) << 30; continue; }
        u64* pd = virtOf(e3);
        u64 e2 = pd[(v >> 21) & 0x1FF];
        if (!(e2 & P_PRESENT)) { v = ((v >> 21) + 1) << 21; continue; }
        u64* pt = virtOf(e2);
        u64& e1 = pt[(v >> 12) & 0x1FF];
        if (e1 & P_PRESENT) {
            u64 was = e1;
            e1 = 0;
            if (cur) invlpg(v);
            any = true;
            if (!(was & P_SHARED)) { pending[np++] = was & ADDR_MASK; if (np == BATCH) drain(); }
            ++freed;
        }
        v += 4096;
    }
    drain();
    return freed;
}

bool mapUserShared(u64 pml4Phys, u64 virt, u64 phys, bool writable) {
    if (virt >= USER_TOP) return false;
    u64* pml4 = virtOf(pml4Phys);
    u64* pdpt = ensure(pml4, (virt >> 39) & 0x1FF);
    u64* pd   = ensure(pdpt, (virt >> 30) & 0x1FF);
    u64* pt   = ensure(pd,   (virt >> 21) & 0x1FF);
    u64& e = pt[(virt >> 12) & 0x1FF];
    u64 old = e;
    e = (phys & ADDR_MASK) | P_PRESENT | (writable ? P_RW : 0) | P_USER | P_SHARED;
    if ((readCr3() & ADDR_MASK) == (pml4Phys & ADDR_MASK)) invlpg(virt);
    if (old & P_PRESENT) {
        smp::flushTlbOthers(pml4Phys);
        if (!(old & P_SHARED)) pmm::free(old & ADDR_MASK);
    }
    return true;
}

bool unmapUserPage(u64 pml4Phys, u64 virt) {
    virt &= ~0xFFFull;
    u64* pte = pteOf(pml4Phys, virt);
    if (!pte || !(*pte & P_PRESENT)) return false;
    u64 old = *pte;
    *pte = 0;
    if ((readCr3() & ADDR_MASK) == (pml4Phys & ADDR_MASK)) invlpg(virt);
    smp::flushTlbOthers(pml4Phys);
    if (!(old & P_SHARED)) pmm::free(old & ADDR_MASK);
    return true;
}

void* mapUserPage(u64 virt) { return mapPageInto(readCr3() & ADDR_MASK, virt); }

void loadSpace(u64 pml4Phys) {
    u64 c = pml4Phys ? (pml4Phys & ADDR_MASK) : kernelCr3();
    // Сначала отметка, потом загрузка: кто правит таблицы, увидит нас или мы - его правку.
    smp::noteCr3(c);
    asm volatile("mov %0, %%cr3" :: "r"(c) : "memory");
}

static void* mapRange(u64 phys, u64 size, u64 attributes) {
    u64 hhdm = pmm::hhdm();
    u64 start = phys & ~0xFFFull;
    u64 end = (phys + size + 0xFFF) & ~0xFFFull;
    u64* pml4 = virtOf(readCr3() & ADDR_MASK);
    for (u64 p = start; p < end; p += 4096) {
        u64 v = hhdm + p;
        u64* pdpt = ensure(pml4, (v >> 39) & 0x1FF);
        u64* pd   = ensure(pdpt, (v >> 30) & 0x1FF);
        u64* pt   = ensure(pd,   (v >> 21) & 0x1FF);
        pt[(v >> 12) & 0x1FF] = p | P_PRESENT | P_RW | attributes;
        invlpg(v);
    }
    return reinterpret_cast<void*>(hhdm + phys);
}

void* mapMmio(u64 phys, u64 size) {
    constexpr u64 P_PCD = (1 << 4);
    return mapRange(phys, size, P_PCD);
}

// Limine обычно оставляет WC в пятой записи, но проверено это только косвенно. Если там
// не WC, кадр второго монитора шёл бы без сборки записей, по слову за раз.
u64 writeCombinePat() {
    constexpr u32 MSR_PAT = 0x277;
    constexpr u64 ENTRY_SHIFT = 40, ENTRY_MASK = 0xFF, WC = 1;
    u32 lo, hi;
    asm volatile("rdmsr" : "=a"(lo), "=d"(hi) : "c"(MSR_PAT));
    u64 pat = ((u64)hi << 32) | lo, was = (pat >> ENTRY_SHIFT) & ENTRY_MASK;
    if (was == WC) return was;
    pat = (pat & ~(ENTRY_MASK << ENTRY_SHIFT)) | (WC << ENTRY_SHIFT);
    asm volatile("wbinvd");
    asm volatile("wrmsr" :: "c"(MSR_PAT), "a"((u32)pat), "d"((u32)(pat >> 32)));
    asm volatile("wbinvd");
    u64 cr3;
    asm volatile("mov %%cr3, %0" : "=r"(cr3));
    asm volatile("mov %0, %%cr3" :: "r"(cr3));
    return was;
}

void* mapWc(u64 phys, u64 size) {
    constexpr u64 P_PWT = (1 << 3), P_PAT = (1 << 7);
    return mapRange(phys, size, P_PAT | P_PWT);
}
}
