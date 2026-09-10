// ЫвакОС - реализация управления питанием (см. power.hpp).
// Выключение через ACPI: RSDP -> RSDT/XSDT -> FADT(FACP) -> PM1a_CNT + разбор
// _S5_ в DSDT для SLP_TYP. Перезагрузка - контроллер 8042 (надёжно на железе).
//
// Важно: физические адреса ACPI-таблиц отображаем ЯВНО через vmm::mapMmio -
// HHDM от Limine не гарантирует их отображение, иначе чтение даёт #PF.
#include "power.hpp"
#include "io.h"
#include "mem/pmm.hpp"
#include "lib/string.h"

namespace yvak::power {

using namespace yvak;

namespace {

u16  g_pm1aCnt = 0, g_pm1bCnt = 0;
u16  g_slpTypA = 0, g_slpTypB = 0;
bool g_acpiReady = false;

u32 rd32(const u8* p) { return p[0] | ((u32)p[1] << 8) | ((u32)p[2] << 16) | ((u32)p[3] << 24); }
u64 rd64(const u8* p) { return (u64)rd32(p) | ((u64)rd32(p + 4) << 32); }
bool sig4(const u8* p, const char* s) { return p[0] == s[0] && p[1] == s[1] && p[2] == s[2] && p[3] == s[3]; }

// ---- Отображение физических страниц ACPI в отдельное "чистое" окно ----
// HHDM от Limine не отображает ACPI-области, а мапить в hhdm+phys нельзя из-за
// huge-страниц. Поэтому берём собственный диапазон виртуальных адресов, где
// промежуточных записей заведомо нет, и создаём обычные 4КиБ-отображения.
constexpr u64 ADDR_MASK = 0x000FFFFFFFFFF000ULL;
constexpr u64 P_PRESENT = 1, P_RW = 2;
constexpr u64 SCRATCH_BASE = 0xFFFFFF0000000000ULL;
u64 g_scratchPage = 0;

u64  readCr3() { u64 v; asm volatile("mov %%cr3, %0" : "=r"(v)); return v; }
void invlpg(u64 v) { asm volatile("invlpg (%0)" :: "r"(v) : "memory"); }

u64* ensurePT(u64* table, u64 idx) {
    if (!(table[idx] & P_PRESENT)) {
        u64 frame = pmm::alloc();
        memset(pmm::phys2virt(frame), 0, 4096);
        table[idx] = frame | P_PRESENT | P_RW;
    }
    return reinterpret_cast<u64*>(pmm::phys2virt(table[idx] & ADDR_MASK));
}
void mapPage(u64 va, u64 pa) {
    u64* pml4 = reinterpret_cast<u64*>(pmm::phys2virt(readCr3() & ADDR_MASK));
    u64* pdpt = ensurePT(pml4, (va >> 39) & 0x1FF);
    u64* pd   = ensurePT(pdpt, (va >> 30) & 0x1FF);
    u64* pt   = ensurePT(pd,   (va >> 21) & 0x1FF);
    pt[(va >> 12) & 0x1FF] = (pa & ADDR_MASK) | P_PRESENT | P_RW;
    invlpg(va);
}
// Отобразить len байт с физ. адреса pa и вернуть указатель ядра.
const u8* mapPhys(u64 pa, u64 len) {
    u64 off = pa & 0xFFF, first = pa & ~0xFFFULL;
    u64 pages = (off + len + 0xFFF) / 0x1000;
    u64 base = SCRATCH_BASE + (g_scratchPage << 12);
    for (u64 i = 0; i < pages; ++i) mapPage(base + (i << 12), first + (i << 12));
    g_scratchPage += pages;
    return reinterpret_cast<const u8*>(base + off);
}

// Отобразить SDT-заголовок, узнать длину, при необходимости домапить целиком.
const u8* mapTable(u64 pa) {
    const u8* t = mapPhys(pa, 64);
    u32 len = rd32(t + 4);
    if (len < 36 || len > 0x20000) return nullptr;
    return mapPhys(pa, len);            // отобразить всю таблицу
}

// Разобрать DSDT: найти пакет _S5_ и извлечь SLP_TYPa/b.
void parseS5(u64 dsdtPa) {
    const u8* dsdt = mapTable(dsdtPa);
    if (!dsdt) return;
    u32 len = rd32(dsdt + 4);
    const u8* p = dsdt + 36;
    const u8* end = dsdt + len - 4;
    for (; p < end; ++p) {
        if (p[0] == '_' && p[1] == 'S' && p[2] == '5' && p[3] == '_') {
            bool okPrefix = (p[-1] == 0x08) || (p[-2] == 0x08 && p[-1] == '\\');
            if (!okPrefix || p[4] != 0x12) continue;      // 0x12 = PackageOp
            const u8* q = p + 5;
            q += ((*q & 0xC0) >> 6) + 2;                  // пропустить PkgLength + счётчик
            if (*q == 0x0A) ++q;                          // BytePrefix
            g_slpTypA = (u16)(*q++ << 10);
            if (*q == 0x0A) ++q;
            g_slpTypB = (u16)(*q << 10);
            g_acpiReady = (g_pm1aCnt != 0);
            return;
        }
    }
}

void parseFadt(u64 fadtPa) {
    const u8* fadt = mapTable(fadtPa);
    if (!fadt) return;
    u32 len = rd32(fadt + 4);
    g_pm1aCnt = (u16)rd32(fadt + 64);
    g_pm1bCnt = (u16)rd32(fadt + 68);
    if (len >= 172 + 12) { u64 x = rd64(fadt + 172 + 4); if (x) g_pm1aCnt = (u16)x; }
    u64 dsdt = 0;
    if (len >= 140 + 8) dsdt = rd64(fadt + 140);
    if (!dsdt) dsdt = rd32(fadt + 40);
    if (dsdt) parseS5(dsdt);
}

void scanSdt(u64 sdtPa, bool xsdt) {
    const u8* sdt = mapTable(sdtPa);
    if (!sdt) return;
    if (!sig4(sdt, xsdt ? "XSDT" : "RSDT")) return;
    u32 len = rd32(sdt + 4);
    u32 n = (len > 36) ? (len - 36) / (xsdt ? 8 : 4) : 0;
    for (u32 i = 0; i < n; ++i) {
        const u8* e = sdt + 36 + i * (xsdt ? 8 : 4);
        u64 pa = xsdt ? rd64(e) : rd32(e);
        const u8* t = mapPhys(pa, 8);
        if (sig4(t, "FACP")) { parseFadt(pa); return; }
    }
}

} // namespace

void init(u64 rsdpAddr) {
    if (!rsdpAddr) return;
    // Limine (revision-0 API) отдаёт RSDP уже как виртуальный указатель (высокая
    // половина) - он гарантированно отображён. Если же адрес физический - мапим.
    const u8* rsdp = (rsdpAddr >= 0xffff800000000000ULL)
                       ? reinterpret_cast<const u8*>(rsdpAddr)
                       : mapPhys(rsdpAddr, 64);
    if (!(rsdp[0] == 'R' && rsdp[1] == 'S' && rsdp[2] == 'D' && rsdp[3] == ' ')) return;
    u8 rev = rsdp[15];
    if (rev >= 2) {
        u64 xsdt = rd64(rsdp + 24);
        if (xsdt) { scanSdt(xsdt, true); if (g_acpiReady) return; }
    }
    u32 rsdt = rd32(rsdp + 16);
    if (rsdt) scanSdt(rsdt, false);
}

[[noreturn]] void shutdown() {
    constexpr u16 SLP_EN = 1 << 13;
    if (g_acpiReady) {
        io::outw(g_pm1aCnt, g_slpTypA | SLP_EN);
        if (g_pm1bCnt) io::outw(g_pm1bCnt, g_slpTypB | SLP_EN);
    }
    // Запасные пути для эмуляторов (на реальном железе безвредны).
    io::outw(0x604, 0x2000);    // QEMU (новые)
    io::outw(0xB004, 0x2000);   // Bochs / старые QEMU
    io::outw(0x600, 0x34);      // VirtualBox
    asm volatile("cli");
    for (;;) asm volatile("hlt");
}

[[noreturn]] void reboot() {
    asm volatile("cli");
    u8 st;
    do { st = io::inb(0x64); if (st & 0x01) io::inb(0x60); } while (st & 0x02);
    io::outb(0x64, 0xFE);
    struct { u16 limit; u64 base; } __attribute__((packed)) nullIdt = { 0, 0 };
    asm volatile("lidt %0" : : "m"(nullIdt));
    asm volatile("int3");
    for (;;) asm volatile("hlt");
}

} // namespace yvak::power
