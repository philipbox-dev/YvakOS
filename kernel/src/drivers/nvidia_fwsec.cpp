// ЫвакОС - запуск FWSEC-FRTS на процессоре GSP. Здесь первая запись в карту: всё
// остальное в драйвере только читает. FWSEC подписан NVIDIA, карта проверяет подпись
// сама и создаёт защищённую область WPR2, без которой GSP не запустить. Порядок и
// значения сверены с драйвером nova из Linux.
#include "nvidia.hpp"
#include "nvidia_falcon.hpp"
#include "../lib/klog.hpp"
#include "../mem/pmm.hpp"

namespace yvak::nvidia {
namespace {
constexpr u32 SCRATCH_0E = 0x1438, WPR2_LO_REG = 0x1FA824, WPR2_HI_REG = 0x1FA828;
constexpr u32 DMA_BLOCK = 256, PAGE_SIZE = 4096, PAGE_MASK = PAGE_SIZE - 1;
constexpr int RUN_WAIT_MS = 2000;

u64 g_bar0 = 0;
u32 rd(u32 off) { return regRead(g_bar0, off); }

FalconLoad fwsecLoad(u64 phys, const FwsecInfo& f) {
    FalconLoad l;
    l.phys = phys;
    l.imemDst = f.imemPhysBase;
    l.imemSize = f.imemSize;
    l.dmemSrc = f.imemSize;
    l.dmemDst = f.dmemPhysBase;
    l.dmemSize = f.dmemSize;
    l.pkcOffset = f.pkcDataOffset;
    l.engineMask = f.engineMask;
    l.ucodeId = f.ucodeId;
    return l;
}

constexpr u32 FRTS_ERROR_SHIFT = 16;

void collectResult(FwsecRun& r, const FwsecPlan& plan) {
    r.mailbox0 = rd(FALCON_GSP_BASE + FALCON_REG_MAILBOX0);
    r.mailbox1 = rd(FALCON_GSP_BASE + FALCON_REG_MAILBOX1);
    r.cpuctl = rd(FALCON_GSP_BASE + FALCON_REG_CPUCTL);
    r.frtsError = rd(SCRATCH_0E) >> FRTS_ERROR_SHIFT;
    r.wpr2Lo = rd(WPR2_LO_REG);
    r.wpr2Hi = rd(WPR2_HI_REG);
    StateRegs after;
    after.wpr2Lo = r.wpr2Lo;
    after.wpr2Hi = r.wpr2Hi;
    CardState s = decodeState(after);
    if (r.mailbox0) r.problem = "FWSEC вернул ошибку";
    else if (r.frtsError) r.problem = "FRTS вернул ошибку";
    else if (!s.wpr2Set) r.problem = "WPR2 не появилась";
    else if (s.wpr2Lo != plan.frtsAddr) r.problem = "WPR2 не по тому адресу";
    else r.ok = true;
}
}

FwsecRun runFwsec(const Info& card, const FwsecInfo& f, const FwsecPlan& plan, const u8* image, FwsecLog log) {
    FwsecRun r;
    u32 total = f.imemSize + f.dmemSize;
    u64 pages = (total + PAGE_MASK) / PAGE_SIZE;
    CardState before = decodeState(readState(card));
    if (!before.gfwDone) { r.problem = "карта ещё не загрузилась"; return r; }
    if (before.wpr2Set) { r.problem = "WPR2 уже есть, нужен сброс питанием"; return r; }
    if (!plan.ok) { r.problem = plan.problem; return r; }

    u64 phys = pmm::allocContiguous(pages);
    if (!phys || (phys & (DMA_BLOCK - 1))) { r.problem = "нет памяти под код"; return r; }
    auto* copy = static_cast<u8*>(pmm::phys2virt(phys));
    for (u64 i = 0; i < pages * PAGE_SIZE; ++i) copy[i] = i < total ? image[i] : 0;

    g_bar0 = card.bar0;
    r.frtsErrorBefore = rd(SCRATCH_0E) >> FRTS_ERROR_SHIFT;
    log("включаю доступ карты к памяти");
    pci::enableBusMaster(card.pci);
    Falcon gsp{ card.bar0, FALCON_GSP_BASE };
    log("сброс GSP");
    if (!falconReset(gsp)) { r.problem = "GSP не вышел из сброса"; return r; }
    log("загрузка кода");
    if (!falconLoad(gsp, fwsecLoad(phys, f))) { r.problem = "DMA не завершился"; return r; }
    log("запуск FWSEC");
    falconMailboxes(gsp, 0, rd(FALCON_GSP_BASE + FALCON_REG_MAILBOX1));
    falconStart(gsp);
    bool halted = falconWaitHalt(gsp, RUN_WAIT_MS);
    collectResult(r, plan);
    if (!halted) {
        // Память не возвращаю: работающий код ещё может читать её через DMA.
        r.ok = false;
        r.problem = "FWSEC не закончил за 2 секунды";
        return r;
    }
    for (u64 i = 0; i < pages; ++i) pmm::free(phys + i * PAGE_SIZE);
    klog::f("nvidia: FWSEC mbox %08x, FRTS %x, WPR2 %08x-%08x\n", r.mailbox0, r.frtsError, r.wpr2Lo, r.wpr2Hi);
    return r;
}
}
