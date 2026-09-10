// ЫвакОС - реализация VMM.
//
// Раньше тут был один набор таблиц на всех: и ядро, и все программы кольца 3
// жили в адресном пространстве, которое подготовил Limine. Программа могла
// дотянуться до чужого слота, а от ядра её держал только бит U/S.
//
// Теперь у каждого процесса свой корень таблиц (свой PML4, он же CR3). Нижняя
// половина адресов (пользовательская, < 0x0000800000000000) у каждого своя;
// верхнюю половину, где живёт всё ядро - код, куча, HHDM, стеки потоков - все
// пространства РАЗДЕЛЯЮТ: записи PML4[256..511] просто копируются из таблиц
// ядра. Поэтому прерывание или системный вызов из любого процесса попадает в то
// же ядро, а вот до чужих пользовательских страниц процесс уже не дотянется:
// их нет в его таблицах.
#include "vmm.hpp"
#include "pmm.hpp"
#include "../lib/string.h"

namespace yvak::vmm {

using yvak::u64;

namespace {

constexpr u64 ADDR_MASK = 0x000FFFFFFFFF000ull;
constexpr u64 P_PRESENT = 1, P_RW = 2, P_USER = 4;
constexpr u64 NX_BIT = (1ull << 63);

u64 g_bootCr3 = 0;     // корень таблиц ядра (от Limine) - его верхнюю половину делят все

u64 readCr3() { u64 v; asm volatile("mov %%cr3, %0" : "=r"(v)); return v; }
void invlpg(u64 v) { asm volatile("invlpg (%0)" :: "r"(v) : "memory"); }

u64* virtOf(u64 phys) { return reinterpret_cast<u64*>(pmm::phys2virt(phys & ADDR_MASK)); }

// Спуститься на уровень ниже, при необходимости создав таблицу. Флаги U/S и NX
// действуют как "И" по всем уровням, поэтому промежуточные таблицы под
// пользовательскую страницу помечаем present|rw|user.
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

// Отобразить одну свежую страницу virt в корне pml4Phys. Возвращает HHDM-указатель
// на неё (чтобы ядро могло туда что-то записать - например, код программы).
void* mapPageInto(u64 pml4Phys, u64 virt) {
    u64 phys = pmm::alloc();
    if (!phys) return nullptr;
    memset(pmm::phys2virt(phys), 0, 4096);
    u64* pml4 = virtOf(pml4Phys);
    u64* pdpt = ensure(pml4, (virt >> 39) & 0x1FF);
    u64* pd   = ensure(pdpt, (virt >> 30) & 0x1FF);
    u64* pt   = ensure(pd,   (virt >> 21) & 0x1FF);
    pt[(virt >> 12) & 0x1FF] = phys | P_PRESENT | P_RW | P_USER;
    if ((readCr3() & ADDR_MASK) == (pml4Phys & ADDR_MASK)) invlpg(virt);
    return pmm::phys2virt(phys);
}

} // namespace

void init() { g_bootCr3 = readCr3() & ADDR_MASK; }
u64  kernelCr3() { return g_bootCr3 ? g_bootCr3 : (g_bootCr3 = readCr3() & ADDR_MASK); }

// Создать адресное пространство: свой PML4, верхняя половина - общая с ядром.
u64 createSpace() {
    u64 phys = pmm::alloc();
    if (!phys) return 0;
    u64* p = virtOf(phys);
    memset(p, 0, 4096);
    u64* k = virtOf(kernelCr3());
    for (int i = 256; i < 512; ++i) p[i] = k[i];   // делим всё ядро (верхняя половина)
    return phys;
}

// Освободить пользовательскую часть пространства и сам PML4. Верхнюю половину
// (256..511) НЕ трогаем: она общая, её кадры принадлежат ядру.
void freeSpace(u64 pml4Phys) {
    if (!pml4Phys) return;
    u64* pml4 = virtOf(pml4Phys);
    for (int i = 0; i < 256; ++i) {                // только нижняя половина
        if (!(pml4[i] & P_PRESENT)) continue;
        u64* pdpt = virtOf(pml4[i]);
        for (int j = 0; j < 512; ++j) {
            if (!(pdpt[j] & P_PRESENT)) continue;
            u64* pd = virtOf(pdpt[j]);
            for (int k = 0; k < 512; ++k) {
                if (!(pd[k] & P_PRESENT)) continue;
                u64* pt = virtOf(pd[k]);
                for (int l = 0; l < 512; ++l)
                    if (pt[l] & P_PRESENT) pmm::free(pt[l] & ADDR_MASK);
                pmm::free(pd[k] & ADDR_MASK);
            }
            pmm::free(pdpt[j] & ADDR_MASK);
        }
        pmm::free(pml4[i] & ADDR_MASK);
    }
    pmm::free(pml4Phys & ADDR_MASK);
}

void* mapUserPageIn(u64 pml4Phys, u64 virt) { return mapPageInto(pml4Phys, virt); }

// Совместимость: отобразить в ТЕКУЩЕМ пространстве (используется, пока процесс
// один; новый код работает через mapUserPageIn с явным корнем).
void* mapUserPage(u64 virt) { return mapPageInto(readCr3() & ADDR_MASK, virt); }

void loadSpace(u64 pml4Phys) {
    u64 c = pml4Phys ? (pml4Phys & ADDR_MASK) : kernelCr3();
    asm volatile("mov %0, %%cr3" :: "r"(c) : "memory");
}

void* mapMmio(u64 phys, u64 size) {
    constexpr u64 P_PCD = (1 << 4);   // cache disable (для регистров устройств)
    u64 hhdm = pmm::hhdm();
    u64 start = phys & ~0xFFFull;
    u64 end = (phys + size + 0xFFF) & ~0xFFFull;
    u64* pml4 = virtOf(readCr3() & ADDR_MASK);
    for (u64 p = start; p < end; p += 4096) {
        u64 v = hhdm + p;
        u64* pdpt = ensure(pml4, (v >> 39) & 0x1FF);
        u64* pd   = ensure(pdpt, (v >> 30) & 0x1FF);
        u64* pt   = ensure(pd,   (v >> 21) & 0x1FF);
        pt[(v >> 12) & 0x1FF] = p | P_PRESENT | P_RW | P_PCD;
        invlpg(v);
    }
    return reinterpret_cast<void*>(hhdm + phys);
}

} // namespace yvak::vmm
