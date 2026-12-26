// ЫвакОС - опрос видеокарт NVIDIA. Всё здесь только читает.
#include "nvidia.hpp"
#include "../lib/klog.hpp"
#include "../mem/vmm.hpp"
#include "../sched/sched.hpp"

namespace yvak::nvidia {
namespace {
constexpr u8 CLASS_DISPLAY = 0x03;
constexpr u8 SUBCLASS_VGA = 0x00, SUBCLASS_3D = 0x02;
constexpr u32 PMC_BOOT_0 = 0x000000, PMC_BOOT_42 = 0x000A00;
constexpr u32 PROM_BASE = 0x300000, ROM_WINDOW = 0x100000;
constexpr int ROM_HEADER = 0x200;
constexpr u8 PCI_COMMAND = 0x04;
constexpr u32 COMMAND_MEMORY = 1 << 1;

u32 rd(volatile u8* mmio, u32 off) { return *reinterpret_cast<volatile u32*>(mmio + off); }

// Окно VBIOS отвечает только словами по 4 байта, побайтовое чтение возвращает мусор.
void readRom(u64 bar0, Info& c) {
    auto* prom = static_cast<volatile u8*>(vmm::mapMmio(bar0 + PROM_BASE, ROM_HEADER));
    if (!prom) return;
    u8 head[ROM_HEADER];
    for (int i = 0; i < ROM_HEADER; i += 4) {
        u32 v = rd(prom, (u32)i);
        for (int k = 0; k < 4; ++k) head[i + k] = (u8)(v >> (k * 8));
    }
    c.rom = parseRom(head, ROM_HEADER);
}

void readCard(Info& c) {
    const pci::Device& d = c.pci;
    c.bar0 = pci::bar(d, 0);
    c.bar1 = pci::bar(d, 1);
    c.bar3 = pci::bar(d, 3);
    c.memoryDecode = (pci::read32(d.bus, d.slot, d.func, PCI_COMMAND) & COMMAND_MEMORY) != 0;
    klog::f("nvidia: %02x:%02x.%x %04x, BAR0 %llx, память %s\n", d.bus, d.slot, d.func, d.device,
            c.bar0, c.memoryDecode ? "открыта" : "закрыта");
    // Открывать чужую память самому нельзя: декодирование настраивает прошивка, а
    // запись в командный регистр уже не "только чтение".
    if (!c.memoryDecode || !c.bar0) return;
    auto* mmio = static_cast<volatile u8*>(vmm::mapMmio(c.bar0, 0x1000));
    if (!mmio) return;
    c.boot0 = rd(mmio, PMC_BOOT_0);
    c.boot42 = rd(mmio, PMC_BOOT_42);
    klog::f("nvidia: BOOT_0 %08x, BOOT_42 %08x\n", c.boot0, c.boot42);
    if (isBadRead(c.boot0)) return;
    c.mmioOk = true;
    c.chip = decodeBoot0(c.boot0);
    readRom(c.bar0, c);
}

constexpr u32 ROM_CHUNK = 64 * 1024;

int collect(pci::Device* all, int cap) {
    int n = pci::findAll(CLASS_DISPLAY, SUBCLASS_VGA, 0xFF, all, cap);
    n += pci::findAll(CLASS_DISPLAY, SUBCLASS_3D, 0xFF, all + n, cap - n);
    return n;
}
}

namespace {
constexpr u32 GFW_MASK = 0x118128, GFW_BOOT = 0x118234, BOOT_STAGE_3 = 0x1180F8;
constexpr u32 USABLE_MB = 0x1183A4, MEMORY_RANGE = 0x100CE0, DISPLAY_FUSE = 0x820C04;
constexpr u32 VGA_WORKSPACE = 0x625F04, WPR2_LO = 0x1FA824, WPR2_HI = 0x1FA828;
constexpr u32 GSP_BASE = 0x110000, SEC2_BASE = 0x840000, FALCON2_OFFSET = 0x1000;
constexpr u32 FALCON_MAILBOX0 = 0x40, FALCON_MAILBOX1 = 0x44, FALCON_OS = 0x80, FALCON_CPUCTL = 0x100;
constexpr u32 RISCV_CPUCTL = 0x388;
constexpr u32 PAGE_MASK = 0xFFF;

// Страницы отображаю по одной: BAR0 занимает 16 МиБ, а нужны десятки адресов.
u32 regAt(u64 bar0, u32 off) {
    auto* page = static_cast<volatile u8*>(vmm::mapMmio(bar0 + (off & ~PAGE_MASK), PAGE_MASK + 1));
    return page ? rd(page, off & PAGE_MASK) : 0xFFFFFFFFu;
}

FalconRegs readFalcon(u64 bar0, u32 base) {
    FalconRegs f;
    f.cpuctl = regAt(bar0, base + FALCON_CPUCTL);
    f.riscvCpuctl = regAt(bar0, base + FALCON2_OFFSET + RISCV_CPUCTL);
    f.mailbox0 = regAt(bar0, base + FALCON_MAILBOX0);
    f.mailbox1 = regAt(bar0, base + FALCON_MAILBOX1);
    f.os = regAt(bar0, base + FALCON_OS);
    return f;
}
}

u32 readGspFuse(const Info& card, u8 ucodeId) {
    constexpr u32 FUSE_GSP_UCODE1 = 0x8241C0, FUSE_SLOTS = 16;
    if (!card.mmioOk || !ucodeId || ucodeId > FUSE_SLOTS) return 0xFFFFFFFFu;
    return regAt(card.bar0, FUSE_GSP_UCODE1 + (ucodeId - 1u) * 4);
}

u32 readSec2Fuse(const Info& card, u8 ucodeId) {
    constexpr u32 FUSE_SEC2_UCODE1 = 0x824140, FUSE_SLOTS = 16;
    if (!card.mmioOk || !ucodeId || ucodeId > FUSE_SLOTS) return 0xFFFFFFFFu;
    return regAt(card.bar0, FUSE_SEC2_UCODE1 + (ucodeId - 1u) * 4);
}

StateRegs readState(const Info& card) {
    StateRegs r;
    if (!card.mmioOk) return r;
    u64 bar0 = card.bar0;
    r.gfwMask = regAt(bar0, GFW_MASK);
    if (r.gfwMask & 1) r.gfwBoot = regAt(bar0, GFW_BOOT);
    r.bootStage3 = regAt(bar0, BOOT_STAGE_3);
    r.memoryRange = regAt(bar0, MEMORY_RANGE);
    r.usableMb = regAt(bar0, USABLE_MB);
    r.displayFuse = regAt(bar0, DISPLAY_FUSE);
    r.vgaWorkspace = regAt(bar0, VGA_WORKSPACE);
    r.wpr2Lo = regAt(bar0, WPR2_LO);
    r.wpr2Hi = regAt(bar0, WPR2_HI);
    r.gsp = readFalcon(bar0, GSP_BASE);
    r.sec2 = readFalcon(bar0, SEC2_BASE);
    klog::f("nvidia: GFW %08x/%08x, WPR2 %08x-%08x, GSP %08x %08x, SEC2 %08x %08x\n", r.gfwMask, r.gfwBoot,
            r.wpr2Lo, r.wpr2Hi, r.gsp.cpuctl, r.gsp.riscvCpuctl, r.sec2.cpuctl, r.sec2.riscvCpuctl);
    return r;
}

u32 readVbios(const Info& card, u8* buf, u32 cap, RomLayout& layout) {
    layout = RomLayout{};
    if (!card.mmioOk || cap < 4) return 0;
    cap = cap < ROM_WINDOW ? cap & ~3u : ROM_WINDOW;
    auto* prom = static_cast<volatile u8*>(vmm::mapMmio(card.bar0 + PROM_BASE, cap));
    if (!prom) return 0;
    u32 filled = 0;
    while (filled < cap) {
        u32 end = filled + ROM_CHUNK < cap ? filled + ROM_CHUNK : cap;
        for (; filled < end; filled += 4) {
            u32 v = rd(prom, filled);
            for (u32 k = 0; k < 4; ++k) buf[filled + k] = (u8)(v >> (k * 8));
        }
        walkRom(buf, filled, layout);
        if (layout.complete || layout.problem) break;
        sched::yield();
    }
    klog::f("nvidia: VBIOS прочитано %u байт, образов %d\n", filled, layout.count);
    return filled;
}

int probe(Info* out, int max) {
    pci::Device all[MAX_CARDS * 2];
    int n = collect(all, MAX_CARDS * 2), got = 0;
    for (int i = 0; i < n && got < max; ++i) {
        if (all[i].vendor != VENDOR_ID) continue;
        Info c;
        c.found = true;
        c.pci = all[i];
        readCard(c);
        out[got++] = c;
    }
    return got;
}
}
