// ЫвакОС - запуск GSP на RTX 4060. Подготовка только копирует файлы в память и ничего
// не пишет в карту, поэтому её можно прогнать отдельно. Сам запуск идёт по gsp/boot.rs
// из nova: память, две команды в очередь, GSP, booter на SEC2, секвенсор, имя карты.
// Вся память, которую увидел GSP, остаётся ему навсегда: возвращать её нельзя, он в
// неё пишет, пока карта под питанием. Откат один: выключить компьютер.
#include "nvidia_fifo.hpp"
#include "nvidia.hpp"
#include "nvidia_falcon.hpp"
#include "nvidia_gsp_disp.hpp"
#include "nvidia_gsp_rm.hpp"
#include "nvidia_gsp_rpc.hpp"
#include "../framebuffer.hpp"
#include "../lib/klog.hpp"
#include "../lib/string.h"
#include "../mem/heap.hpp"
#include "../mem/pmm.hpp"
#include "../sched/sched.hpp"
#include "nvidia_dp.hpp"

namespace yvak::nvidia {
namespace {
constexpr u32 SYSMEM_FLUSH_LO = 0x100C10, SYSMEM_FLUSH_HI = 0x100C40;
constexpr u32 GSP_QUEUE_HEAD = 0x110C00, FALCON_IRQSCLR = 0x4, IRQ_SWGEN0 = 1u << 6;
constexpr u32 BOOT_STAGE_3_REG = 0x1180F8, BOOT_STAGE_3_HANDOFF = 1u << 26;
constexpr u32 RISCV_ACTIVE = 1u << 7;
constexpr u32 BAR1_BLOCK = 0xB80F40, BAR1_STATUS = 0xB80F50, BAR1_BUSY = 0xC;
constexpr u32 BAR0_SIZE = 0x1000000, SEQ_POLL_DEFAULT_US = 4000000;
constexpr u32 PCI_REVISION = 0x08, PCI_SUBSYSTEM = 0x2C, PCI_ID_DEVICE_SHIFT = 16;
constexpr u32 MAX_LOGGED = 48, EVENT_OS_ERROR = 0x1006, EVENT_RC_TRIGGERED = 0x1004, EVENT_MMU_FAULT = 0x1005;
constexpr u32 DP_EDID_RETRY_MS = 300;
constexpr int HALT_MS = 2000, SEQUENCER_MS = 10000, INIT_DONE_MS = 10000, NAME_MS = 5000;
constexpr int RELOAD_MS = 2000, RM_REPLY_MS = 5000;
constexpr u64 PAGE = GSP_PAGE;

struct Block {
    u8* ptr = nullptr;
    u64 phys = 0;
};

struct GspState {
    bool ready = false, started = false, booted = false, rmOpen = false;
    Block flush, queues, libos, logInit, logIntr, logRm, rmArgs, wprMeta;
    Block image, level0, level1, level2, signature, bootloader, booter;
    u8* rx = nullptr;
    FalconLoad booterLoad;
    u32 appVersion = 0, seq = 0, messages = 0, bar1Block = 0;
    GspHandles internal;
} g;

Block allocBlock(u64 bytes) {
    Block b;
    u64 pages = (bytes + PAGE - 1) / PAGE;
    b.phys = pmm::allocContiguous(pages);
    if (!b.phys) return b;
    b.ptr = static_cast<u8*>(pmm::phys2virt(b.phys));
    memset(b.ptr, 0, pages * PAGE);
    return b;
}

Block copyBlock(const u8* data, u64 size) {
    Block b = allocBlock(size);
    if (b.ptr) memcpy(b.ptr, data, size);
    return b;
}

bool allocShared() {
    u64 logBytes = (u64)LIBOS_LOG_PAGES * PAGE;
    g.flush = allocBlock(PAGE);
    g.queues = allocBlock(GSPQ_TOTAL_BYTES);
    g.libos = allocBlock(PAGE);
    g.logInit = allocBlock(logBytes);
    g.logIntr = allocBlock(logBytes);
    g.logRm = allocBlock(logBytes);
    g.rmArgs = allocBlock(PAGE);
    g.wprMeta = allocBlock(PAGE);
    g.rx = static_cast<u8*>(heap::kmalloc(GSPQ_MAX_MESSAGE));
    return g.flush.ptr && g.queues.ptr && g.libos.ptr && g.logInit.ptr && g.logIntr.ptr && g.logRm.ptr &&
           g.rmArgs.ptr && g.wprMeta.ptr && g.rx;
}

void buildShared() {
    u64 logBytes = (u64)LIBOS_LOG_PAGES * PAGE;
    gspQueuesInit(g.queues.ptr, g.queues.phys);
    logBufferInit(g.logInit.ptr, g.logInit.phys);
    logBufferInit(g.logIntr.ptr, g.logIntr.phys);
    logBufferInit(g.logRm.ptr, g.logRm.phys);
    buildRmArgs(g.rmArgs.ptr, g.queues.phys);
    libosEntry(g.libos.ptr, 0, "LOGINIT", g.logInit.phys, logBytes);
    libosEntry(g.libos.ptr, 1, "LOGINTR", g.logIntr.phys, logBytes);
    libosEntry(g.libos.ptr, 2, "LOGRM", g.logRm.phys, logBytes);
    libosEntry(g.libos.ptr, 3, "RMARGS", g.rmArgs.phys, RMARGS_SIZE);
}

const char* prepareImage(const GspFiles& f) {
    ElfSection image = findElfSection(f.gsp, f.gspSize, ".fwimage");
    ElfSection sig = findElfSection(f.gsp, f.gspSize, ".fwsignature_ad10x");
    if (!image.found || !sig.found) return "в файле GSP нет образа или подписи";
    Radix3Sizes r = radix3Sizes(image.size);
    g.image = copyBlock(f.gsp + image.offset, image.size);
    g.signature = copyBlock(f.gsp + sig.offset, sig.size);
    g.level2 = allocBlock(r.level2Pages * PAGE);
    g.level1 = allocBlock(r.level1Pages * PAGE);
    g.level0 = allocBlock(PAGE);
    if (!g.image.ptr || !g.signature.ptr || !g.level2.ptr || !g.level1.ptr || !g.level0.ptr) return "нет памяти под образ GSP";
    fillPageList(reinterpret_cast<u64*>(g.level2.ptr), r.dataPages, g.image.phys);
    fillPageList(reinterpret_cast<u64*>(g.level1.ptr), r.level2Pages, g.level2.phys);
    *reinterpret_cast<u64*>(g.level0.ptr) = g.level1.phys;
    return nullptr;
}

const char* prepareBooter(const Info& card, const GspFiles& f) {
    BooterInfo b = parseBooter(f.booter, f.booterSize);
    if (b.problem) return b.problem;
    int index = booterSignatureIndex(b, fuseVersionOf(readSec2Fuse(card, (u8)b.ucodeId)));
    if (index < 0) return "в booter нет подписи под предохранитель SEC2";
    g.booter = copyBlock(f.booter + b.dataOffset, b.dataSize);
    if (!g.booter.ptr) return "нет памяти под booter";
    memcpy(g.booter.ptr + b.patchLocation, f.booter + b.signatureOffset + (u64)index * b.signatureSize, b.signatureSize);
    FalconLoad& l = g.booterLoad;
    l.phys = g.booter.phys;
    l.imemSrc = b.imemOffset;
    l.imemSize = b.imemSize;
    l.dmemSrc = b.dmemOffset;
    l.dmemSize = b.dmemSize;
    l.dmemSecure = true;
    l.pkcOffset = b.pkcDataOffset;
    l.engineMask = b.engineMask;
    l.ucodeId = b.ucodeId;
    l.bootVec = b.imemOffset;
    return nullptr;
}

const char* prepareBootloader(const GspFiles& f, const FbLayout& layout) {
    RiscvInfo v = parseBootloader(f.bootloader, f.bootloaderSize);
    if (v.problem) return v.problem;
    g.bootloader = copyBlock(f.bootloader + v.dataOffset, v.dataSize);
    if (!g.bootloader.ptr) return "нет памяти под загрузчик";
    g.appVersion = v.appVersion;
    WprMetaParams p;
    p.radix3Phys = g.level0.phys;
    p.firmwareSize = layout.elf.size();
    p.bootloaderPhys = g.bootloader.phys;
    p.bootloaderSize = v.dataSize;
    p.codeOffset = v.monitorCodeOffset;
    p.dataOffset = v.monitorDataOffset;
    p.manifestOffset = v.manifestOffset;
    p.signaturePhys = g.signature.phys;
    ElfSection sig = findElfSection(f.gsp, f.gspSize, ".fwsignature_ad10x");
    p.signatureSize = sig.size;
    buildWprMeta(g.wprMeta.ptr, p, layout);
    return nullptr;
}

const char* sendRpc(const Info& card, u32 function, const u8* payload, u32 size) {
    if (!gspSend(g.queues.ptr, g.seq, function, payload, size)) return "очередь команд GSP полна";
    ++g.seq;
    regWrite(card.bar0, GSP_QUEUE_HEAD, 0);
    return nullptr;
}

void logValue(FwsecLog log, const char* text, u64 value) {
    static const char HEX[] = "0123456789abcdef";
    char line[96];
    int k = 0;
    for (const char* c = text; *c && k < 70; ++c) line[k++] = *c;
    line[k++] = ' ';
    bool started = false;
    for (int shift = 60; shift >= 0; shift -= 4) {
        u32 digit = (value >> shift) & 15;
        started = started || digit || !shift;
        if (started) line[k++] = HEX[digit];
    }
    line[k] = 0;
    log(line);
}

// Текст ошибки RM: без него отказ дисплея виден только как номер сообщения.
void logOsError(const GspMessage& m, FwsecLog log) {
    constexpr u32 TEXT = 12, TEXT_MAX = 200;
    if (m.payloadSize < TEXT) return;
    logValue(log, "ошибка GSP, Xid", gspq_detail::get32(m.payload));
    char line[TEXT_MAX + 1];
    u32 n = 0;
    while (n < TEXT_MAX && TEXT + n < m.payloadSize && m.payload[TEXT + n] >= 0x20 && m.payload[TEXT + n] < 0x7F) {
        line[n] = (char)m.payload[TEXT + n];
        ++n;
    }
    line[n] = 0;
    if (n) log(line);
}

// Канал упал (Robust Channel): GSP говорит, какой движок, какой канал, тип ошибки и,
// если это промах MMU, адрес. Последнее событие храню: его спросит проверка копировщика.
GspRcEvent g_lastRc;

void noteRc(const GspMessage& m, FwsecLog log) {
    constexpr u32 SIZE = 40;
    if (m.payloadSize < SIZE) return;
    GspRcEvent e;
    e.seen = true;
    e.engine = gspq_detail::get32(m.payload);
    e.chid = gspq_detail::get32(m.payload + 4);
    e.level = gspq_detail::get32(m.payload + 12);
    e.type = gspq_detail::get32(m.payload + 16);
    e.faultAddr = (u64)gspq_detail::get32(m.payload + 32) << 32 | gspq_detail::get32(m.payload + 28);
    e.faultType = gspq_detail::get32(m.payload + 36);
    e.count = g_lastRc.count + 1;
    g_lastRc = e;
    logValue(log, "RC: канал упал, движок", e.engine);
    logValue(log, "RC: номер канала", e.chid);
    logValue(log, "RC: тип ошибки (Xid)", e.type);
    if (e.faultAddr || e.faultType) {
        logValue(log, "RC: адрес промаха MMU", e.faultAddr);
        logValue(log, "RC: вид промаха MMU", e.faultType);
    }
}

void noteMessage(const GspMessage& m, FwsecLog log) {
    ++g.messages;
    if (m.function == EVENT_OS_ERROR) logOsError(m, log);
    if (m.function == EVENT_RC_TRIGGERED) noteRc(m, log);
    if (m.function == EVENT_MMU_FAULT) log("GSP: промах MMU в очереди");
    if (g.messages <= MAX_LOGGED) logValue(log, "сообщение GSP", m.function);
}

// Очередь читает кто-то один. Фоновый поток уступает любому, кто ждёт ответа.
volatile int g_queueUsers = 0;
volatile bool g_queueBackground = false;

struct QueueOwner {
    QueueOwner() {
        __atomic_add_fetch(&g_queueUsers, 1, __ATOMIC_SEQ_CST);
        while (g_queueBackground) sched::yield();
    }
    ~QueueOwner() { __atomic_sub_fetch(&g_queueUsers, 1, __ATOMIC_SEQ_CST); }
};

// Команды RM идут из разных потоков: запуск монитора, курсор, настройки. Буферы у них
// статические, а ответ надо ловить с момента отправки: иначе "Очередь GSP" успевала
// съесть его между sendRpc и waitMessage, и курсор отказывал через раз.
volatile bool g_rpcBusy = false;

struct RpcTurn {
    RpcTurn() { while (__atomic_exchange_n(&g_rpcBusy, true, __ATOMIC_ACQUIRE)) sched::yield(); }
    ~RpcTurn() { __atomic_store_n(&g_rpcBusy, false, __ATOMIC_RELEASE); }
};

void logToKlog(const char* line) { klog::f("nvidia: %s\n", line); }

void drainThread() {
    constexpr u32 PERIOD_MS = 200;
    for (;;) {
        sched::nap(PERIOD_MS);
        g_queueBackground = true;
        GspMessage m;
        while (!g_queueUsers && gspReceive(g.queues.ptr, g.rx, m) != GSP_RX_EMPTY) noteMessage(m, logToKlog);
        g_queueBackground = false;
    }
}

// Прошивка шлёт по дороге журналы и события, они проходят мимо.
bool waitMessage(u32 function, int ms, GspMessage& out, FwsecLog log) {
    QueueOwner owner;
    bool complained = false;
    for (int i = 0; i <= ms; ++i) {
        GspReceive got = gspReceive(g.queues.ptr, g.rx, out);
        if (got == GSP_RX_EMPTY) { sched::nap(1); continue; }
        if (got == GSP_RX_BAD) {
            if (!complained) log("битое сообщение от GSP");
            complained = true;
            sched::nap(1);
            continue;
        }
        if (out.function == function) return true;
        noteMessage(out, log);
    }
    return false;
}

const char* sendFirstCommands(const Info& card) {
    const pci::Device& d = card.pci;
    SystemInfoParams s;
    s.bar0 = card.bar0;
    s.bar1 = card.bar1;
    s.bar3 = card.bar3;
    s.busDeviceFunc = ((u32)d.bus << 8) | ((u32)d.slot << 3) | d.func;
    s.pciId = ((u32)d.device << PCI_ID_DEVICE_SHIFT) | d.vendor;
    s.pciSubId = pci::read32(d.bus, d.slot, d.func, PCI_SUBSYSTEM);
    s.pciRevision = pci::read32(d.bus, d.slot, d.func, PCI_REVISION) & 0xFF;
    static u8 info[GSP_SYSTEM_INFO_SIZE];
    buildSystemInfo(info, s);
    if (const char* e = sendRpc(card, RPC_SET_SYSTEM_INFO, info, GSP_SYSTEM_INFO_SIZE)) return e;
    static u8 registry[GSP_REGISTRY_CAP];
    u32 size = buildRegistry(registry, GSP_REGISTRY_CAP);
    return size ? sendRpc(card, RPC_SET_REGISTRY, registry, size) : "реестр не влез";
}

bool riscvActive(const Falcon& gsp) {
    u32 v = regRead(gsp.bar0, gsp.base + FALCON2_OFFSET + FALCON2_REG_RISCV_CPUCTL);
    return !isBadRead(v) && (v & RISCV_ACTIVE);
}

const char* runBooter(const Falcon& gsp, const Falcon& sec2, GspRun& r, FwsecLog log) {
    log("сброс GSP");
    if (!falconReset(gsp)) return "GSP не вышел из сброса";
    log("запуск GSP: адрес описания libos в почтовых ящиках");
    falconMailboxes(gsp, (u32)g.libos.phys, (u32)(g.libos.phys >> 32));
    falconStart(gsp);
    if (!falconWaitHalt(gsp, HALT_MS)) return "GSP не остановился";
    log("сброс SEC2");
    if (!falconReset(sec2)) return "SEC2 не вышел из сброса";
    log("загрузка booter");
    if (!falconLoad(sec2, g.booterLoad)) return "DMA на SEC2 не завершился";
    log("запуск booter");
    falconMailboxes(sec2, (u32)g.wprMeta.phys, (u32)(g.wprMeta.phys >> 32));
    falconStart(sec2);
    bool halted = falconWaitHalt(sec2, HALT_MS);
    r.sec2Mailbox0 = regRead(sec2.bar0, sec2.base + FALCON_REG_MAILBOX0);
    r.sec2Mailbox1 = regRead(sec2.bar0, sec2.base + FALCON_REG_MAILBOX1);
    logValue(log, "SEC2 MBOX0", r.sec2Mailbox0);
    if (!halted) return "booter не закончил за 2 секунды";
    if (r.sec2Mailbox0) return "booter вернул ошибку";
    regWrite(gsp.bar0, gsp.base + FALCON_REG_OS, g.appVersion);
    // Раньше тут ждал бит активности RISC-V и однажды получил "не проснулся" при живом GSP:
    // он успел положить в очередь просьбу о секвенсоре и встать (CPUCTL 10), пока журнал
    // писался на флешку. Само сообщение доказывает запуск лучше бита, его и ждёт runSequencer.
    return nullptr;
}

const char* coreResume(const Falcon& gsp, const Falcon& sec2, GspRun& r) {
    if (!falconReset(gsp)) return "секвенсор: GSP не вышел из сброса";
    falconMailboxes(gsp, (u32)g.libos.phys, (u32)(g.libos.phys >> 32));
    falconStart(sec2);
    u64 bar0 = gsp.bar0;
    auto handedOff = [=] {
        u32 v = regRead(bar0, BOOT_STAGE_3_REG);
        return !isBadRead(v) && (v & BOOT_STAGE_3_HANDOFF);
    };
    if (!waitMs(RELOAD_MS, handedOff)) {
        return "секвенсор: GSP не перезапустился";
    }
    r.sec2Mailbox0 = regRead(sec2.bar0, sec2.base + FALCON_REG_MAILBOX0);
    if (r.sec2Mailbox0) return "секвенсор: SEC2 вернул ошибку";
    regWrite(gsp.bar0, gsp.base + FALCON_REG_OS, g.appVersion);
    return riscvActive(gsp) ? nullptr : "секвенсор: RISC-V не активен";
}

const char* seqRegisterStep(u64 bar0, const GspSeqCmd& c) {
    if (c.addr >= BAR0_SIZE || (c.addr & 3)) return "секвенсор: адрес мимо карты";
    if (c.op == SEQ_REG_WRITE) regWrite(bar0, c.addr, c.val);
    else if (c.op == SEQ_REG_MODIFY) regWrite(bar0, c.addr, (regRead(bar0, c.addr) & ~c.mask) | c.val);
    else if (c.op == SEQ_REG_STORE) regRead(bar0, c.addr);
    else {
        u32 us = c.timeoutUs ? c.timeoutUs : SEQ_POLL_DEFAULT_US;
        if (!waitMs((int)(us / 1000 + 1), [&] { return (regRead(bar0, c.addr) & c.mask) == c.val; })) {
            return "секвенсор: регистр не дождался";
        }
    }
    return nullptr;
}

const char* seqStep(const Falcon& gsp, const Falcon& sec2, const GspSeqCmd& c, GspRun& r) {
    switch (c.op) {
    case SEQ_DELAY_US: sched::nap((int)(c.val / 1000 + 1)); return nullptr;
    case SEQ_CORE_RESET:
        if (!falconReset(gsp)) return "секвенсор: сброс не прошёл";
        falconDmaReset(gsp);
        return nullptr;
    case SEQ_CORE_START: falconStart(gsp); return nullptr;
    case SEQ_CORE_WAIT_HALT: return falconWaitHalt(gsp, HALT_MS) ? nullptr : "секвенсор: GSP не остановился";
    case SEQ_CORE_RESUME: return coreResume(gsp, sec2, r);
    default: return seqRegisterStep(gsp.bar0, c);
    }
}

const char* runSequencer(const Falcon& gsp, const Falcon& sec2, GspRun& r, FwsecLog log) {
    GspMessage m;
    log("жду секвенсор");
    if (!waitMessage(EVENT_RUN_SEQUENCER, SEQUENCER_MS, m, log)) return "секвенсор не пришёл";
    GspSeqProgram p;
    if (!gspSeqProgram(m, p)) return "секвенсор короткий";
    logValue(log, "байт в секвенсоре", p.size);
    u32 at = 0;
    while (at < p.size) {
        GspSeqCmd c;
        if (!gspSeqParse(p.data, p.size, at, c)) {
            logValue(log, "битый шаг по смещению", at);
            return "секвенсор: битый шаг";
        }
        // Запись журнала на флешку занимает время, поэтому пишу только шаги с ядром.
        if (c.op >= SEQ_CORE_RESET) logValue(log, "шаг", c.op);
        if (const char* e = seqStep(gsp, sec2, c, r)) return e;
        at += c.size;
    }
    log("секвенсор закончен");
    return nullptr;
}

const char* askName(const Info& card, GspRun& r, FwsecLog log) {
    GspMessage m;
    log("жду GSP_INIT_DONE");
    if (!waitMessage(EVENT_INIT_DONE, INIT_DONE_MS, m, log)) return "GSP не закончил запуск";
    log("спрашиваю имя карты");
    static u8 request[GSP_STATIC_INFO_SIZE];
    if (const char* e = sendRpc(card, RPC_GET_STATIC_INFO, request, GSP_STATIC_INFO_SIZE)) return e;
    if (!waitMessage(RPC_GET_STATIC_INFO, NAME_MS, m, log)) return "GSP не ответил на запрос имени";
    logValue(log, "результат запроса", m.result);
    constexpr u32 INTERNAL_HANDLES = 1600;
    if (m.payloadSize >= INTERNAL_HANDLES + 12) {
        g.internal.client = gspq_detail::get32(m.payload + INTERNAL_HANDLES);
        g.internal.device = gspq_detail::get32(m.payload + INTERNAL_HANDLES + 4);
        g.internal.subdevice = gspq_detail::get32(m.payload + INTERNAL_HANDLES + 8);
    }
    return gspNameOf(m, r.name) ? nullptr : "имя карты не прочиталось";
}

// GSP при запуске переводит BAR1 на свою таблицу страниц, и экран застывает: кадр через
// BAR1 пропадает, хотя видеопамять цела и карта её показывает. На RTX 4060 блок был
// 1fff00, стал 801f3b90. Пока рисуем сами, возвращаю прямое окно в видеопамять.
void restoreBar1(const Info& card, FwsecLog log) {
    constexpr int WAIT_MS = 100;
    u64 bar0 = card.bar0;
    u32 now = regRead(bar0, BAR1_BLOCK);
    if (now == g.bar1Block) return;
    logValue(log, "BAR1 после GSP", now);
    regWrite(bar0, BAR1_BLOCK, g.bar1Block);
    bool idle = waitMs(WAIT_MS, [=] { return !(regRead(bar0, BAR1_STATUS) & BAR1_BUSY); });
    logValue(log, "BAR1 вернул", regRead(bar0, BAR1_BLOCK));
    if (!idle) log("BAR1 занят дольше 100 мс");
}

const char* bootSteps(const Info& card, const Falcon& gsp, const Falcon& sec2, GspRun& r, FwsecLog log) {
    log("первые команды в очередь");
    if (const char* e = sendFirstCommands(card)) return e;
    if (const char* e = runBooter(gsp, sec2, r, log)) return e;
    if (const char* e = runSequencer(gsp, sec2, r, log)) return e;
    return askName(card, r, log);
}
}

const char* gspPrepare(const Info& card, const GspFiles& f, const FbLayout& layout) {
    if (g.ready) return nullptr;
    if (!allocShared()) return "нет памяти под очереди GSP";
    buildShared();
    if (const char* e = prepareImage(f)) return e;
    if (const char* e = prepareBooter(card, f)) return e;
    if (const char* e = prepareBootloader(f, layout)) return e;
    g.ready = true;
    return nullptr;
}

bool gspAlreadyRunning(const Info& card) {
    Falcon gsp{ card.bar0, FALCON_GSP_BASE };
    u32 cpuctl = regRead(gsp.bar0, gsp.base + FALCON2_OFFSET + FALCON2_REG_RISCV_CPUCTL);
    return g.started || (!isBadRead(cpuctl) && (cpuctl & RISCV_ACTIVE));
}

// До любого сброса Falcon: подтверждая сброс, карта пишет в системную память, и эту
// запись ей нужно чем-то вытолкнуть. FWSEC прошёл без этой страницы на настройках
// прошивки платы, но GSP на такое полагаться не должен.
void gspEarlySetup(const Info& card) {
    pci::enableBusMaster(card.pci);
    regWrite(card.bar0, SYSMEM_FLUSH_HI, (u32)(g.flush.phys >> 40));
    regWrite(card.bar0, SYSMEM_FLUSH_LO, (u32)(g.flush.phys >> 8));
    regWrite(card.bar0, FALCON_GSP_BASE + FALCON_IRQSCLR, IRQ_SWGEN0);
    g.bar1Block = regRead(card.bar0, BAR1_BLOCK);
}

GspRun gspBoot(const Info& card, FwsecLog log) {
    GspRun r;
    if (!g.ready) { r.problem = "GSP не подготовлен"; return r; }
    if (g.started) { r.problem = "GSP уже запускался, нужно выключить питание"; return r; }
    g.started = true;
    Falcon gsp{ card.bar0, FALCON_GSP_BASE }, sec2{ card.bar0, FALCON_SEC2_BASE };
    r.problem = bootSteps(card, gsp, sec2, r, log);
    r.ok = !r.problem;
    restoreBar1(card, log);
    g.booted = r.ok;
    r.gspMailbox0 = regRead(gsp.bar0, gsp.base + FALCON_REG_MAILBOX0);
    r.riscvCpuctl = regRead(gsp.bar0, gsp.base + FALCON2_OFFSET + FALCON2_REG_RISCV_CPUCTL);
    r.bootStage3 = regRead(card.bar0, BOOT_STAGE_3_REG);
    r.messages = g.messages;
    klog::f("nvidia: GSP %s, SEC2 %08x, RISC-V %08x, сообщений %u\n", r.ok ? "запущен" : "не запустился",
            r.sec2Mailbox0, r.riscvCpuctl, r.messages);
    return r;
}

// На настоящей карте после запуска застыл экран. Отметки на флешке покажут, стоит вся
// машина или только картинка, а заодно очередь GSP не переполнится без нас.
void gspWatch(FwsecLog log) {
    constexpr int SECONDS = 10, TICK_MS = 1000;
    for (int s = 1; s <= SECONDS && g.started; ++s) {
        GspMessage m;
        {
            QueueOwner owner;
            while (gspReceive(g.queues.ptr, g.rx, m) != GSP_RX_EMPTY) noteMessage(m, log);
        }
        logValue(log, "система жива, секунда", (u64)s);
        sched::nap(TICK_MS);
    }
}

// После запуска GSP экран застывает, а система живёт. Чтобы не гадать, пишу метку в
// кадр через BAR1 и смотрю на то же место в обход него, через окно PRAMIN в BAR0.
// Метка видна в окне: запись доходит, значит кадр перестала показывать сама карта.
// Не видна: BAR1 теперь ведёт в другое место.
void gspDisplayProbe(const Info& card, FwsecLog log, const char* stage) {
    constexpr u32 PCI_COMMAND = 0x04, BAR1_BLOCK_OLD = 0x1704;
    constexpr u32 PRAMIN_WINDOW = 0x1700, PRAMIN_BASE = 0x700000, PRAMIN_SHIFT = 16, PRAMIN_MASK = 0xFFFF;
    log(stage);
    const pci::Device& d = card.pci;
    logValue(log, "PCI команда", pci::read32(d.bus, d.slot, d.func, PCI_COMMAND));
    logValue(log, "BAR1 старый блок", regRead(card.bar0, BAR1_BLOCK_OLD));
    logValue(log, "BAR1 блок", regRead(card.bar0, BAR1_BLOCK));
    volatile u8* hw = fb::hwBase();
    if (!hw) return;
    auto* pixel = reinterpret_cast<volatile u32*>(hw);
    u64 phys = reinterpret_cast<u64>(const_cast<u8*>(hw)) - reinterpret_cast<u64>(pmm::phys2virt(0));
    logValue(log, "кадр в памяти", phys);
    if (phys < card.bar1) return;
    u64 vram = phys - card.bar1;
    u32 before = *pixel, marker = ~before;
    *pixel = marker;
    __atomic_thread_fence(__ATOMIC_SEQ_CST);
    u32 back = *pixel;
    u32 window = regRead(card.bar0, PRAMIN_WINDOW);
    regWrite(card.bar0, PRAMIN_WINDOW, (u32)(vram >> PRAMIN_SHIFT));
    u32 direct = regRead(card.bar0, PRAMIN_BASE + (u32)(vram & PRAMIN_MASK));
    regWrite(card.bar0, PRAMIN_WINDOW, window);
    *pixel = before;
    logValue(log, "пиксель был", before);
    logValue(log, "записал", marker);
    logValue(log, "прочитал через BAR1", back);
    logValue(log, "прочитал через PRAMIN", direct);
}

namespace {
using gspq_detail::get32;
using gspq_detail::put32;

const char* rmQuery(const Info& card, u32 command, u8* params, u32 size, FwsecLog log) {
    u32 status = 0;
    if (const char* e = gspRmControl(card, RM_CLIENT, RM_DISP, command, params, size, status, log)) return e;
    return status ? "GSP отказал в команде" : nullptr;
}

const char* rmOpenDisplay(const Info& card, FwsecLog log) {
    if (g.rmOpen) return nullptr;
    u8 root[ROOT_PARAMS_SIZE], device[DEVICE_PARAMS_SIZE], subdevice[SUBDEVICE_PARAMS_SIZE] = {};
    buildRootParams(root);
    buildDeviceParams(device);
    log("выделяю клиента");
    if (const char* e = gspRmAlloc(card, RM_CLIENT, RM_CLIENT, CLASS_ROOT, root, sizeof root, log)) return e;
    log("выделяю устройство");
    if (const char* e = gspRmAlloc(card, RM_CLIENT, RM_DEVICE, CLASS_DEVICE, device, sizeof device, log)) return e;
    if (const char* e = gspRmAlloc(card, RM_DEVICE, RM_SUBDEVICE, CLASS_SUBDEVICE, subdevice, sizeof subdevice, log)) return e;
    log("отдаю память дисплея");
    if (const char* e = dispPrepareMemory(card, log)) return e;
    log("выделяю дисплей");
    if (const char* e = gspRmAlloc(card, RM_DEVICE, RM_DISP, CLASS_DISPLAY_COMMON, nullptr, 0, log)) return e;
    g.rmOpen = true;
    return nullptr;
}

const char* readHeads(const Info& card, GspDisplay& d, FwsecLog log) {
    u8 p[DISP_NUM_HEADS_SIZE] = {};
    if (const char* e = rmQuery(card, DISP_GET_NUM_HEADS, p, sizeof p, log)) return e;
    d.heads = get32(p + 8);
    u8 m[DISP_HEAD_MASK_SIZE] = {};
    if (const char* e = rmQuery(card, DISP_GET_HEAD_MASK, m, sizeof m, log)) return e;
    d.headMask = get32(m + 4);
    return nullptr;
}

const char* readMasks(const Info& card, GspDisplay& d, FwsecLog log) {
    u8 s[DISP_SUPPORTED_SIZE] = {};
    if (const char* e = rmQuery(card, DISP_GET_SUPPORTED, s, sizeof s, log)) return e;
    d.supported = get32(s + 4);
    u8 c[DISP_CONNECT_SIZE] = {};
    put32(c + 8, d.supported);
    if (const char* e = rmQuery(card, DISP_GET_CONNECT_STATE, c, sizeof c, log)) return e;
    d.connected = get32(c + 8);
    return nullptr;
}

const char* readOutput(const Info& card, GspOutput& o, FwsecLog log) {
    constexpr u32 OR_PROTOCOL = 16, OR_LIT = 48, CONNECTOR_TYPE = 24, DISPLAY_ID = 4;
    u8 info[DISP_OR_INFO_SIZE] = {};
    put32(info + DISPLAY_ID, o.displayId);
    if (const char* e = rmQuery(card, DISP_OR_GET_INFO, info, sizeof info, log)) return e;
    o.protocol = get32(info + OR_PROTOCOL);
    o.displayPort = o.protocol == OR_PROTOCOL_DP_A || o.protocol == OR_PROTOCOL_DP_B;
    o.litByVbios = info[OR_LIT] != 0;
    u8 conn[DISP_CONNECTOR_SIZE] = {};
    put32(conn + DISPLAY_ID, o.displayId);
    if (const char* e = rmQuery(card, DISP_GET_CONNECTOR, conn, sizeof conn, log)) return e;
    o.connector = get32(conn + CONNECTOR_TYPE);
    return nullptr;
}

// EDID по DisplayPort nouveau через эту команду не читает, поэтому отказ здесь не ошибка.
void readEdid(const Info& card, GspOutput& o, FwsecLog log) {
    constexpr u32 DISPLAY_ID = 4, BUFFER_SIZE = 8;
    static u8 p[DISP_EDID_SIZE];
    memset(p, 0, sizeof p);
    put32(p + DISPLAY_ID, o.displayId);
    put32(p + BUFFER_SIZE, EDID_MAX);
    u32 status = 0;
    if (gspRmControl(card, RM_CLIENT, RM_DISP, DISP_GET_EDID, p, sizeof p, status, log) || status) return;
    u32 size = get32(p + BUFFER_SIZE);
    EdidInfo e = parseEdid(p + DISP_EDID_HEADER, size < EDID_MAX ? size : EDID_MAX, o.maxHz ? o.maxHz : MAX_TMDS_HZ);
    if (!e.valid) return;
    o.edidRead = true;
    o.width = e.width;
    o.height = e.height;
    o.widthMm = e.widthMm;
    o.heightMm = e.heightMm;
    o.timing = e.timing;
    memcpy(o.name, e.name, sizeof o.name);
}

void readActive(const Info& card, GspDisplay& d, FwsecLog log) {
    constexpr u32 HEAD = 4, DISPLAY_ID = 12, MAX_HEADS = 32;
    for (u32 h = 0; h < d.heads && h < MAX_HEADS; ++h) {
        u8 p[DISP_ACTIVE_SIZE] = {};
        put32(p + HEAD, h);
        u32 status = 0;
        if (gspRmControl(card, RM_CLIENT, RM_DISP, DISP_GET_ACTIVE, p, sizeof p, status, log) || status) continue;
        u32 id = get32(p + DISPLAY_ID);
        for (int i = 0; id && i < d.count; ++i) if (d.outputs[i].displayId == id) d.outputs[i].head = (int)h;
    }
}

// Одна строка на выход: по ней видно, почему монитор не взят во второй экран.
void logOutput(const GspOutput& o, FwsecLog log) {
    char b[200];
    int k = 0;
    auto s = [&](const char* t) { while (t && *t && k < 196) b[k++] = *t++; };
    auto n = [&](u64 v, int base) {
        char d[20];
        int c = 0;
        do { d[c++] = "0123456789abcdef"[v % (u64)base]; v /= (u64)base; } while (v);
        while (c && k < 196) b[k++] = d[--c];
    };
    s("дисплей: выход "); n(o.displayId, 16);
    s(o.displayPort ? " DP" : o.protocol == OR_PROTOCOL_TMDS_A || o.protocol == OR_PROTOCOL_TMDS_B ? " HDMI/DVI" : " ?");
    s(o.connected ? ", подключён" : ", пусто");
    if (o.connected) {
        if (o.head >= 0) { s(", светится на головке "); n((u64)o.head, 10); }
        else s(", тёмный");
        if (o.edidRead) {
            s(", EDID \""); s(o.name); s("\" "); n(o.width, 10); s("x"); n(o.height, 10);
        } else s(", EDID нет");
        if (o.timing.valid) {
            s(", режим "); n(o.timing.width, 10); s("x"); n(o.timing.height, 10); s(" "); n(o.timing.hz / 1000000, 10); s(" МГц");
        }
        s(", предел "); n(o.maxHz / 1000000, 10); s(" МГц");
        if (const char* why = darkProblem(o.connected, o.head, o.edidRead, o.timing.valid)) { s(": "); s(why); }
    }
    b[k] = 0;
    log(b);
}

const char* readOutputs(const Info& card, GspDisplay& d, FwsecLog log) {
    constexpr int BITS = 32;
    for (int bit = 0; bit < BITS && d.count < GSP_MAX_OUTPUTS; ++bit) {
        u32 id = 1u << bit;
        if (!(d.supported & id)) continue;
        GspOutput& o = d.outputs[d.count++];
        o.displayId = id;
        o.connected = (d.connected & id) != 0;
        if (const char* e = readOutput(card, o, log)) return e;
        o.maxHz = MAX_TMDS_HZ;
        if (o.connected && o.displayPort) {
            // Монитор на DP мог уснуть без сигнала: сначала будим и узнаём ёмкость линии.
            u32 cap = dpWake(card, o.displayId, log);
            // DPCD молчит - линия неизвестна, берём осторожный предел как у HDMI.
            o.maxHz = cap ? cap : MAX_TMDS_HZ;
        }
        if (o.connected) readEdid(card, o, log);
        // По DP команда GET_EDID бывает пустой: читаем сами через AUX.
        if (o.connected && o.displayPort && !o.edidRead) dpReadEdid(card, o, log);
        if (o.connected && o.displayPort && !o.edidRead) {
            // Ещё раз, когда монитор точно проснулся.
            sched::nap(DP_EDID_RETRY_MS);
            dpReadEdid(card, o, log);
        }
    }
    readActive(card, d, log);
    for (int i = 0; i < d.count; ++i) logOutput(d.outputs[i], log);
    return nullptr;
}

const char* displaySteps(const Info& card, GspDisplay& d, FwsecLog log) {
    if (const char* e = rmOpenDisplay(card, log)) return e;
    log("спрашиваю выходы");
    if (const char* e = readHeads(card, d, log)) return e;
    if (const char* e = readMasks(card, d, log)) return e;
    logValue(log, "выходы, маска", d.supported);
    logValue(log, "подключены, маска", d.connected);
    return readOutputs(card, d, log);
}
}

GspHandles gspInternalHandles() { return g.internal; }
GspRcEvent gspLastRc() { return g_lastRc; }
void gspRestoreBar1(const Info& card, FwsecLog log) { restoreBar1(card, log); }
void gspLogValue(FwsecLog log, const char* text, u64 value) { logValue(log, text, value); }

void gspKeepDraining() {
    static bool started = false;
    if (started) return;
    started = true;
    int id = sched::create(drainThread, 64 * 1024);
    if (id >= 0) sched::setName(id, "Очередь GSP");
}

void gspDrainMessages(FwsecLog log) {
    QueueOwner owner;
    GspMessage m;
    while (gspReceive(g.queues.ptr, g.rx, m) != GSP_RX_EMPTY) noteMessage(m, log);
}

const char* gspRmAlloc(const Info& card, u32 parent, u32 object, u32 cls, const u8* params, u32 size, FwsecLog log) {
    RpcTurn turn;
    QueueOwner owner;
    // Самые длинные параметры у канала GPFIFO (368 байт), с запасом.
    static u8 command[RM_ALLOC_HEADER + RM_ALLOC_PARAMS_MAX];
    u32 total = buildRmAlloc(command, sizeof command, parent, object, cls, params, size);
    if (!total) return "команда RM не влезла";
    if (const char* e = sendRpc(card, RPC_RM_ALLOC, command, total)) return e;
    GspMessage m;
    u32 status = 0;
    if (!waitMessage(RPC_RM_ALLOC, RM_REPLY_MS, m, log)) return "GSP не ответил на выделение объекта";
    if (!rmAllocStatus(m, status)) return "короткий ответ на выделение объекта";
    if (!status) return nullptr;
    logValue(log, "RM отказал в объекте", cls);
    logValue(log, "код отказа", status);
    return "GSP отказал в объекте";
}

// Освобождение объекта нашего клиента. Ответ ждём: иначе следующий RM_ALLOC с тем же
// хэндлом может прийти раньше, чем GSP забудет старый объект.
const char* gspRmFree(const Info& card, u32 object, FwsecLog log) {
    RpcTurn turn;
    QueueOwner owner;
    u8 command[16] = {};
    put32(command, RM_CLIENT);
    put32(command + 8, object);
    if (const char* e = sendRpc(card, RPC_RM_FREE, command, sizeof command)) return e;
    GspMessage m;
    if (!waitMessage(RPC_RM_FREE, RM_REPLY_MS, m, log)) return "GSP не ответил на освобождение";
    if (m.payloadSize >= 16 && gspq_detail::get32(m.payload + 12)) logValue(log, "освобождение вернуло код", gspq_detail::get32(m.payload + 12));
    return nullptr;
}

// params при входе вопрос, на выходе ответ. Ошибку команды отдаёт в status: отказ в EDID
// на отдельном выходе не должен обрывать весь опрос.
const char* gspRmControl(const Info& card, u32 client, u32 object, u32 command, u8* params, u32 size, u32& status, FwsecLog log) {
    RpcTurn turn;
    QueueOwner owner;
    static u8 buffer[RM_BUFFER_SIZE];
    u32 total = buildRmControl(buffer, sizeof buffer, client, object, command, params, size);
    if (!total) return "команда RM не влезла";
    if (const char* e = sendRpc(card, RPC_RM_CONTROL, buffer, total)) return e;
    GspMessage m;
    if (!waitMessage(RPC_RM_CONTROL, RM_REPLY_MS, m, log)) return "GSP не ответил на команду";
    const u8* reply = nullptr;
    u32 got = 0;
    if (!rmControlReply(m, status, reply, got)) return "короткий ответ на команду";
    memcpy(params, reply, got < size ? got : size);
    if (status) {
        logValue(log, "команда RM", command);
        logValue(log, "вернула код", status);
    }
    return nullptr;
}

int gspEngines(const Info& card, FifoEngine* out, int cap, const char*& problem, FwsecLog log) {
    constexpr int MAX_PAGES = 8;
    problem = nullptr;
    if (!g.booted) { problem = "GSP не запущен, сначала gpu gsp yes"; return 0; }
    static u8 params[FIFO_PARAMS_SIZE];
    GspHandles in = gspInternalHandles();
    int n = 0;
    u32 base = 0;
    for (int page = 0; page < MAX_PAGES && n < cap; ++page) {
        memset(params, 0, sizeof params);
        put32(params, base);
        u32 status = 0;
        if (const char* e = gspRmControl(card, in.client, in.subdevice, CTRL_FIFO_GET_DEVICE_INFO_TABLE, params, sizeof params, status, log)) { problem = e; break; }
        if (status) { problem = "GSP отказал в таблице движков"; break; }
        FifoPage p = fifoParsePage(params, sizeof params, base, out + n, cap - n);
        n += p.count;
        if (!p.more) break;
        base = p.next;
    }
    return n;
}

GspDisplay gspDisplay(const Info& card, FwsecLog log) {
    GspDisplay d;
    if (!g.booted) { d.problem = "GSP не запущен, сначала gpu gsp yes"; return d; }
    d.problem = displaySteps(card, d, log);
    // Выделение объектов могло снова забрать BAR1, а без него застынет экран.
    restoreBar1(card, log);
    return d;
}

GspLogs gspLogs() {
    GspLogs l;
    l.size = (u64)LIBOS_LOG_PAGES * PAGE;
    l.init = g.logInit.ptr;
    l.intr = g.logIntr.ptr;
    l.rm = g.logRm.ptr;
    return l;
}
}
