// ЫвакОС - сброс, загрузка и запуск Falcon. Вынесено из запуска FWSEC, когда к GSP
// добавился SEC2: код тот же, разница только в базовом адресе.
#include "nvidia_falcon.hpp"
#include "nvidia_id.hpp"
#include "../mem/vmm.hpp"

namespace yvak::nvidia {
namespace {
constexpr u32 F_RM = 0x84, F_HWCFG2 = 0xF4;
constexpr u32 F_BOOTVEC = 0x104, F_DMACTL = 0x10C, F_DMATRFBASE = 0x110;
constexpr u32 F_DMATRFMOFFS = 0x114, F_DMATRFCMD = 0x118, F_DMATRFFBOFFS = 0x11C;
constexpr u32 F_DMATRFBASE1 = 0x128, F_CPUCTL_ALIAS = 0x130, F_ENGINE = 0x3C0;
constexpr u32 F_FBIF_TRANSCFG = 0x600, F_FBIF_CTL = 0x624;
constexpr u32 F2_MOD_SEL = 0x180, F2_UCODE_ID = 0x198, F2_ENGIDMASK = 0x19C, F2_PARAADDR = 0x210;
constexpr u32 F2_BCR_CTRL = 0x668;
constexpr u32 PMC_BOOT_0 = 0;

constexpr u32 HWCFG2_RESET_READY = 1u << 31, HWCFG2_SCRUBBING = 1u << 12;
constexpr u32 BCR_VALID = 1, BCR_CORE_RISCV = 1u << 4;
constexpr u32 FBIF_ALLOW_PHYS = 1u << 7, TRANSCFG_MASK = 7, TRANSCFG_SYSMEM_PHYS = 1 | (1u << 2);
constexpr u32 DMA_SIZE_256 = 6u << 8, DMA_IMEM = 1u << 4, DMA_SECURE = 1u << 2, DMA_IDLE = 1u << 1;
constexpr u32 CPUCTL_START = 1u << 1, CPUCTL_HALTED = 1u << 4, CPUCTL_ALIAS_EN = 1u << 6;
constexpr u32 MOD_SEL_RSA3K = 1, ENGINE_RESET = 1;
constexpr u32 DMA_BLOCK = 256, PAGE_SIZE = 4096, PAGE_MASK = PAGE_SIZE - 1;
constexpr int SCRUB_WAIT_MS = 50, CORE_WAIT_MS = 10;
constexpr u32 DMA_POLLS = 2000000;

volatile u32* regPtr(u64 bar0, u32 off) {
    auto* page = static_cast<volatile u8*>(vmm::mapMmio(bar0 + (off & ~PAGE_MASK), PAGE_SIZE));
    return page ? reinterpret_cast<volatile u32*>(page + (off & PAGE_MASK)) : nullptr;
}

u32 rd(const Falcon& f, u32 off) { return regRead(f.bar0, f.base + off); }
void wr(const Falcon& f, u32 off, u32 v) { regWrite(f.bar0, f.base + off, v); }
u32 rd2(const Falcon& f, u32 off) { return rd(f, FALCON2_OFFSET + off); }
void wr2(const Falcon& f, u32 off, u32 v) { wr(f, FALCON2_OFFSET + off, v); }

bool dmaCopy(const Falcon& f, u64 base, u32 src, u32 target, u32 size, u32 command) {
    wr(f, F_DMATRFBASE, (u32)(base >> 8));
    wr(f, F_DMATRFBASE1, (u32)(base >> 40));
    volatile u32* cmd = regPtr(f.bar0, f.base + F_DMATRFCMD);
    if (!cmd) return false;
    for (u32 pos = 0; pos < size; pos += DMA_BLOCK) {
        wr(f, F_DMATRFMOFFS, target + pos);
        wr(f, F_DMATRFFBOFFS, src + pos);
        *cmd = command;
        u32 polls = 0;
        while (!(*cmd & DMA_IDLE)) if (++polls > DMA_POLLS) return false;
    }
    return true;
}
}

u32 regRead(u64 bar0, u32 off) {
    volatile u32* p = regPtr(bar0, off);
    return p ? *p : 0xFFFFFFFFu;
}

void regWrite(u64 bar0, u32 off, u32 v) {
    volatile u32* p = regPtr(bar0, off);
    if (p) *p = v;
}

bool falconReset(const Falcon& f) {
    rd(f, F_HWCFG2);
    // Бит готовности к сбросу карта иногда не поднимает, поэтому ждём без ошибки.
    waitMs(1, [&] { return (rd(f, F_HWCFG2) & HWCFG2_RESET_READY) != 0; });
    wr(f, F_ENGINE, rd(f, F_ENGINE) | ENGINE_RESET);
    sched::nap(1);
    wr(f, F_ENGINE, rd(f, F_ENGINE) & ~ENGINE_RESET);
    auto scrubbed = [&] {
        u32 v = rd(f, F_HWCFG2);
        return !isBadReadNonZero(v) && !(v & HWCFG2_SCRUBBING);
    };
    if (!waitMs(SCRUB_WAIT_MS, scrubbed)) return false;
    u32 bcr = rd2(f, F2_BCR_CTRL);
    if (isBadReadNonZero(bcr)) return false;
    if (bcr & BCR_CORE_RISCV) {
        wr2(f, F2_BCR_CTRL, 0);
        if (!waitMs(CORE_WAIT_MS, [&] { return (rd2(f, F2_BCR_CTRL) & BCR_VALID) != 0; })) return false;
    }
    if (!waitMs(SCRUB_WAIT_MS, scrubbed)) return false;
    wr(f, F_RM, regRead(f.bar0, PMC_BOOT_0));
    return true;
}

void falconDmaReset(const Falcon& f) {
    wr(f, F_FBIF_CTL, rd(f, F_FBIF_CTL) | FBIF_ALLOW_PHYS);
    wr(f, F_DMACTL, 0);
}

bool falconLoad(const Falcon& f, const FalconLoad& l) {
    // Адрес уходит в регистр без младших 8 бит: невыровненный загрузил бы чужие байты.
    if ((l.phys | (l.phys + l.dmemSrc)) & (DMA_BLOCK - 1)) return false;
    falconDmaReset(f);
    wr(f, F_FBIF_TRANSCFG, (rd(f, F_FBIF_TRANSCFG) & ~TRANSCFG_MASK) | TRANSCFG_SYSMEM_PHYS);
    // У IMEM смещение служит ещё и меткой страницы, а DMEM можно прибавить к базе.
    if (!dmaCopy(f, l.phys, l.imemSrc, l.imemDst, l.imemSize, DMA_SIZE_256 | DMA_IMEM | DMA_SECURE)) return false;
    u32 dmemCommand = DMA_SIZE_256 | (l.dmemSecure ? DMA_SECURE : 0);
    if (!dmaCopy(f, l.phys + l.dmemSrc, 0, l.dmemDst, l.dmemSize, dmemCommand)) return false;
    wr2(f, F2_PARAADDR, l.pkcOffset);
    wr2(f, F2_ENGIDMASK, l.engineMask);
    wr2(f, F2_UCODE_ID, l.ucodeId);
    wr2(f, F2_MOD_SEL, MOD_SEL_RSA3K);
    wr(f, F_BOOTVEC, l.bootVec);
    return true;
}

void falconMailboxes(const Falcon& f, u32 mailbox0, u32 mailbox1) {
    wr(f, FALCON_REG_MAILBOX0, mailbox0);
    wr(f, FALCON_REG_MAILBOX1, mailbox1);
}

void falconStart(const Falcon& f) {
    if (rd(f, FALCON_REG_CPUCTL) & CPUCTL_ALIAS_EN) wr(f, F_CPUCTL_ALIAS, CPUCTL_START);
    else wr(f, FALCON_REG_CPUCTL, CPUCTL_START);
}

bool falconWaitHalt(const Falcon& f, int ms) {
    // Карта, упавшая с шины, отвечает единицами, и это не "остановился".
    return waitMs(ms, [&] {
        u32 v = rd(f, FALCON_REG_CPUCTL);
        return !isBadRead(v) && (v & CPUCTL_HALTED);
    });
}
}
