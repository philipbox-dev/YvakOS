// ЫвакОС - второй монитор. Каналы дисплея создаёт GSP, а методы в них пишем мы. Супервизор
// дисплея работает внутри GSP, поэтому здесь его нет. Главная тонкость: с появлением
// core-канала мы отвечаем за все головки, поэтому головке с рабочим столом отдаём её
// собственные значения, снятые с регистров, и картинка на ней не должна дрогнуть.
#include "nvidia_disp_hw.hpp"
#include "nvidia_dp.hpp"
#include "nvidia_gsp_disp.hpp"
#include "nvidia_gsp_rm.hpp"
#include "nvidia_chan_rt.hpp"
#include "nvidia_falcon.hpp"
#include "../framebuffer.hpp"
#include "../lib/klog.hpp"
#include "../lib/string.h"
#include "../mem/pmm.hpp"
#include "../mem/vmm.hpp"

namespace yvak::nvidia {
namespace {
using gspq_detail::get32;
using gspq_detail::put32;
using gspq_detail::put64;

// Первый гигабайт занят кадром прошивки и попадает в большие страницы загрузчика.
constexpr u64 VRAM_DISP = 0x40000000ull, VRAM_SYNC = VRAM_DISP + 0x10000;
constexpr u64 VRAM_OLUT = VRAM_DISP + 0x20000, VRAM_ILUT = VRAM_DISP + 0x24000, VRAM_SECOND = VRAM_DISP + 0x1000000;
// Второму кадру хватит 64 МиБ даже на 4K. Дальше родной кадр основного монитора.
constexpr u64 VRAM_FIRST = VRAM_DISP + 0x5000000;
// Запасные кадры для переворота, за ними картинки курсора и кадры плоскостей с видео.
constexpr u64 FRAME_BYTES = 0x4000000, VRAM_FIRST_SPARE = VRAM_FIRST + FRAME_BYTES, VRAM_SECOND_SPARE = VRAM_FIRST_SPARE + FRAME_BYTES;
constexpr u64 VRAM_CURSOR = VRAM_SECOND_SPARE + FRAME_BYTES, CURSOR_STEP = 0x40000, VRAM_PLANE = VRAM_CURSOR + 0x100000;
constexpr int HEADS = 2, CURSOR_SIDE = 128;
constexpr u32 NOTIFY_FLIP_BASE = 0x100, NOTIFY_PLANE_BASE = 0x300, NOTIFY_STEP = 0x100;
constexpr u32 CURSOR_CLASS = 0xC67A, USER_CURSOR = 0x6D8000, WIMM_CLASS = 0xC67B, USER_WIMM = 0x6B0000;
constexpr u32 PIO_FREE = 0x08, PIO_UPDATE = 0x200, PIO_POINT = 0x208, CURSOR_ALLOC_SIZE = 16;
constexpr u32 JUMP_TO_START = 0x20000000;
constexpr u64 DISP_MEMORY_SIZE = 0x10000, CTXDMA_SYNC_SIZE = 0x1000;
constexpr u32 ADDR_FBMEM = 2, ADDR_SYSMEM = 1, WRITECOMBINED = 2, PHYS_PCI_COHERENT = 3, CACHE_SNOOP = 1;
constexpr u32 INTERNAL_WRITE_INST_MEM = 0x20800A49, INTERNAL_PUSHBUFFER = 0x20800A58;
constexpr u32 WRITE_INST_SIZE = 24, PUSHBUFFER_SIZE = 56, CHANNEL_PARAMS_SIZE = 40;
constexpr u32 DISP_ASSIGN_SOR = 0x731152, ASSIGN_SOR_SIZE = 80, ASSIGN_SOR_LIST = 40, ASSIGN_SOR_ENTRY = 8;
constexpr u32 DISP_HDMI_ENABLE = 0x730273, HDMI_ENABLE_SIZE = 12;
constexpr u32 MAX_SORS = 4, SOR_ARM = 0x688300, SOR_STEP = 0x20, SOR_OWNER_MASK = 0xFF;
constexpr u32 HEAD_VIEW_OUT = 0x58, HEAD_ARM = 0x68A000, HEAD_ACTIVE = 0, HEAD_SECOND = 1;
constexpr u32 WINDOW_FIRST = 0, WINDOW_SECOND = 2, WINDOW_MASK = (1u << WINDOW_FIRST) | (1u << WINDOW_SECOND);
constexpr u32 CHID_CORE = 0, CHID_WINDOW = 1;
constexpr u32 USER_CORE = 0x680000, USER_WINDOW = 0x690000, USER_STEP = 0x1000, USER_GET = 4;
constexpr u32 RM_DISP_ROOT = DISP_ROOT_CLASS << 16;
constexpr u32 PUSH_WORDS = 1024, PUSH_BYTES = 4096;
constexpr u32 NOTIFY_FINISHED = 2, NOTIFY_SHIFT = 30;
constexpr int NOTIFY_MS = 3000, GET_MS = 2000;

struct Channel {
    u32 oclass = 0, instance = 0, user = 0;
    u64 phys = 0;
    u32* words = nullptr;
    DispPush push;
    u32 put = 0;
};

struct DispState {
    bool memoryReady = false, rootReady = false, lit = false, tried = false;
    Channel core, first, second;
    Info card;
    volatile u8* sync = nullptr;
    bool cursorOn = false, cursorFailed = false;
    volatile u8* cursorImage[HEADS] = {};
} d;

struct Plane {
    Channel window, imm;
    volatile u8* frames[2] = {};
    bool open = false, failed = false, shown = false, pending = false;
    int buffer = 0, x = -1, y = -1;
};
Plane g_plane[HEADS];

volatile u8* vramMap(const Info& card, u64 offset, u64 size) {
    return static_cast<volatile u8*>(vmm::mapMmio(card.bar1 + offset, size));
}

void vramCopy(volatile u8* to, const void* from, u32 bytes) {
    auto* s = static_cast<const u32*>(from);
    auto* t = reinterpret_cast<volatile u32*>(to);
    for (u32 i = 0; i < bytes / 4; ++i) t[i] = s[i];
}

const char* readArmHead(const Info& card, HeadSetup& h, u32& busySors) {
    u64 bar0 = card.bar0;
    auto arm = [&](u32 off) { return regRead(bar0, HEAD_ARM + off); };
    h.head = HEAD_ACTIVE;
    h.procamp = arm(0x00);
    h.resource = arm(0x04);
    h.interlace = arm(0x08);
    h.hz = arm(0x0C);
    h.dither = arm(0x18);
    h.displayId = arm(0x20);
    h.hzMax = arm(0x28);
    h.viewIn = arm(0x4C);
    h.viewOut = arm(0x58);
    h.rasterSize = arm(0x64);
    h.syncEnd = arm(0x68);
    h.blankEnd = arm(0x6C);
    h.blankStart = arm(0x70);
    h.blank2 = arm(0x74);
    busySors = 0;
    for (u32 s = 0; s < MAX_SORS; ++s) {
        u32 control = regRead(bar0, SOR_ARM + s * SOR_STEP);
        if ((control & SOR_OWNER_MASK) && !isBadRead(control)) busySors |= 1u << s;
    }
    if (isBadRead(h.rasterSize) || isBadRead(h.hz) || !busySors) return "головка с рабочим столом не читается";
    return nullptr;
}

void logHead(FwsecLog log, const HeadSetup& h, const char* title) {
    log(title);
    gspLogValue(log, "растр", h.rasterSize);
    gspLogValue(log, "синхро", h.syncEnd);
    gspLogValue(log, "гашение конец", h.blankEnd);
    gspLogValue(log, "гашение начало", h.blankStart);
    gspLogValue(log, "частота", h.hz);
    gspLogValue(log, "ресурс", h.resource);
    gspLogValue(log, "вид вход", h.viewIn);
    gspLogValue(log, "вид выход", h.viewOut);
    gspLogValue(log, "выход", h.displayId);
}

const char* assignSor(const Info& card, u32 displayId, u32 busy, u32& sor, FwsecLog log) {
    u8 p[ASSIGN_SOR_SIZE] = {};
    put32(p + 4, displayId);
    p[8] = (u8)busy;
    u32 status = 0;
    if (const char* e = gspRmControl(card, RM_CLIENT, RM_DISP, DISP_ASSIGN_SOR, p, sizeof p, status, log)) return e;
    if (status) return "GSP не дал SOR";
    for (u32 s = 0; s < MAX_SORS; ++s) {
        if (get32(p + ASSIGN_SOR_LIST + s * ASSIGN_SOR_ENTRY) & displayId) { sor = s; return nullptr; }
    }
    return "SOR не назначен";
}

// RM сам не читает EDID, и без этой команды считает выход DVI. Отказ не смертелен: монитор
// ещё может принять DVI, поэтому только пишу ответ в журнал.
const char* enableHdmi(const Info& card, u32 displayId, FwsecLog log) {
    constexpr u32 ENABLE_AT = 8;
    u8 p[HDMI_ENABLE_SIZE] = {};
    put32(p + 4, displayId);
    p[ENABLE_AT] = 1;
    u32 status = 0;
    if (const char* e = gspRmControl(card, RM_CLIENT, RM_DISP, DISP_HDMI_ENABLE, p, sizeof p, status, log)) return e;
    gspLogValue(log, "ответ на включение HDMI", status);
    return nullptr;
}

const char* writeLuts(const Info& card) {
    static u16 lut[LUT_BYTES / 2];
    static u32 aligned[LUT_BYTES / 4];
    volatile u8* o = vramMap(card, VRAM_OLUT, LUT_BYTES);
    volatile u8* i = vramMap(card, VRAM_ILUT, LUT_BYTES);
    if (!o || !i) return "LUT не отобразился";
    fillLut(lut, false);
    memcpy(aligned, lut, LUT_BYTES);
    vramCopy(o, aligned, LUT_BYTES);
    fillLut(lut, true);
    memcpy(aligned, lut, LUT_BYTES);
    vramCopy(i, aligned, LUT_BYTES);
    return nullptr;
}

const char* writeObjects(const Info& card, u64 fbBytes) {
    static u32 words[DISP_IMAGE_BYTES / 4];
    static const u32 WINDOWS[] = { WINDOW_FIRST, WINDOW_SECOND, WINDOW_FIRST + 1, WINDOW_SECOND + 1 };
    memset(words, 0, sizeof words);
    DispImage img{ words, RAMHT_BYTES, RM_CLIENT };
    u64 end = fbBytes - 1;
    bool ok = dispAddObject(img, CHID_CORE, CTX_SYNC, CTXDMA_FLAGS_SYNC, VRAM_SYNC, VRAM_SYNC + CTXDMA_SYNC_SIZE - 1);
    ok = ok && dispAddObject(img, CHID_CORE, CTX_VRAM, CTXDMA_FLAGS_SYNC, 0, end);
    for (u32 w : WINDOWS) {
        ok = ok && dispAddObject(img, CHID_WINDOW + w, CTX_VRAM, CTXDMA_FLAGS_SYNC, 0, end);
        ok = ok && dispAddObject(img, CHID_WINDOW + w, CTX_FB, CTXDMA_FLAGS_FB, 0, end);
        ok = ok && dispAddObject(img, CHID_WINDOW + w, CTX_SYNC, CTXDMA_FLAGS_SYNC, VRAM_SYNC, VRAM_SYNC + CTXDMA_SYNC_SIZE - 1);
    }
    if (!ok) return "таблица объектов не сложилась";
    volatile u8* map = vramMap(card, VRAM_DISP, DISP_MEMORY_SIZE);
    if (!map) return "память дисплея не отобразилась";
    vramCopy(map, words, DISP_IMAGE_BYTES);
    return nullptr;
}

const char* makeChannel(const Info& card, Channel& c, u32 oclass, u32 instance, u32 user, FwsecLog log) {
    c.oclass = oclass;
    c.instance = instance;
    c.user = user;
    c.phys = pmm::allocContiguousBelow(1, 1ull << 32);
    if (!c.phys) return "нет памяти под буфер команд";
    c.words = static_cast<u32*>(pmm::phys2virt(c.phys));
    memset(c.words, 0, PUSH_BYTES);
    c.push = DispPush{ c.words, PUSH_WORDS };
    GspHandles in = gspInternalHandles();
    u8 pb[PUSHBUFFER_SIZE] = {};
    put32(pb, ADDR_SYSMEM);
    put64(pb + 8, c.phys);
    put64(pb + 16, PUSH_BYTES - 1);
    put32(pb + 24, CACHE_SNOOP);
    put32(pb + 28, oclass);
    put32(pb + 32, instance);
    pb[36] = 1;
    put32(pb + 40, PHYS_PCI_COHERENT);
    put32(pb + 48, 1);
    u32 status = 0;
    if (const char* e = gspRmControl(card, in.client, in.subdevice, INTERNAL_PUSHBUFFER, pb, sizeof pb, status, log)) return e;
    if (status) return "GSP не принял буфер команд";
    u8 args[CHANNEL_PARAMS_SIZE] = {};
    put32(args, instance);
    put32(args + 32, 1);
    return gspRmAlloc(card, RM_DISP_ROOT, (oclass << 16) | instance, oclass, args, sizeof args, log);
}

void kick(const Info& card, Channel& c) {
    __atomic_thread_fence(__ATOMIC_RELEASE);
    c.put = c.push.count * 4;
    regWrite(card.bar0, c.user, c.put);
}

bool waitGet(const Info& card, const Channel& c) {
    u64 bar0 = card.bar0;
    u32 reg = c.user + USER_GET, want = c.put;
    return waitMs(GET_MS, [=] { return regRead(bar0, reg) == want; });
}

// Каналы: core это 0, окно N это N+1. У каждого три слова состояния ошибки.
void logException(const Info& card, u32 chid, FwsecLog log) {
    constexpr u32 EXCEPTION = 0x611020, STEP = 12;
    u32 at = EXCEPTION + chid * STEP;
    gspLogValue(log, "канал", chid);
    gspLogValue(log, "исключение", regRead(card.bar0, at));
    gspLogValue(log, "данные", regRead(card.bar0, at + 4));
    gspLogValue(log, "код", regRead(card.bar0, at + 8));
}

// Снимок того, что реально оставила прошивка: при отказе с кодом без описания больше не
// на что опереться. В старших битах смещение метода, в младших его значение.
void logArmState(const Info& card, FwsecLog log) {
    constexpr u32 WINDOW_ARM = 0x689000, WINDOW_ARM_STEP = 0x80, WINDOWS = 8, HEAD_SIZE = 0x300;
    for (u32 off = 0; off < HEAD_SIZE; off += 4) {
        u32 v = regRead(card.bar0, HEAD_ARM + off);
        if (v && !isBadRead(v)) gspLogValue(log, "ARM метод головки 0", ((u64)off << 32) | v);
    }
    for (u32 w = 0; w < WINDOWS; ++w) {
        gspLogValue(log, "ARM владелец окна", ((u64)w << 32) | regRead(card.bar0, WINDOW_ARM + w * WINDOW_ARM_STEP));
    }
    gspLogValue(log, "ARM SOR 0", regRead(card.bar0, SOR_ARM));
}

void logChannelError(const Info& card, FwsecLog log) {
    constexpr u32 STATE = 0x6104E0, RASTER = 0x64, VIEW_IN = 0x4C, HEAD_STEP = 0x400;
    gspLogValue(log, "core PUT", regRead(card.bar0, USER_CORE));
    gspLogValue(log, "core GET", regRead(card.bar0, USER_CORE + USER_GET));
    gspLogValue(log, "core состояние", regRead(card.bar0, STATE));
    gspLogValue(log, "окно 0 GET", regRead(card.bar0, USER_WINDOW + USER_GET));
    gspLogValue(log, "окно 0 состояние", regRead(card.bar0, STATE + 4 * (CHID_WINDOW + WINDOW_FIRST)));
    gspLogValue(log, "окно 2 GET", regRead(card.bar0, USER_WINDOW + WINDOW_SECOND * USER_STEP + USER_GET));
    gspLogValue(log, "окно 2 состояние", regRead(card.bar0, STATE + 4 * (CHID_WINDOW + WINDOW_SECOND)));
    logException(card, CHID_CORE, log);
    logException(card, CHID_WINDOW + WINDOW_FIRST, log);
    logException(card, CHID_WINDOW + WINDOW_SECOND, log);
    // Если здесь уже новые значения, обновление прошло, а не пришло только уведомление.
    gspLogValue(log, "ARM головка 0 вход", regRead(card.bar0, HEAD_ARM + VIEW_IN));
    gspLogValue(log, "ARM головка 1 растр", regRead(card.bar0, HEAD_ARM + HEAD_STEP + RASTER));
    gspLogValue(log, "ARM SOR 1", regRead(card.bar0, SOR_ARM + SOR_STEP));
    logArmState(card, log);
    gspDrainMessages(log);
}

const char* openChannels(const Info& card, FwsecLog log) {
    if (!d.rootReady) {
        log("выделяю корень дисплея");
        if (const char* e = gspRmAlloc(card, RM_DEVICE, RM_DISP_ROOT, DISP_ROOT_CLASS, nullptr, 0, log)) return e;
        d.rootReady = true;
    }
    log("канал core");
    if (const char* e = makeChannel(card, d.core, DISP_CORE_CLASS, 0, USER_CORE, log)) return e;
    log("каналы окон");
    u32 first = USER_WINDOW + WINDOW_FIRST * USER_STEP, second = USER_WINDOW + WINDOW_SECOND * USER_STEP;
    if (const char* e = makeChannel(card, d.first, DISP_WNDW_CLASS, WINDOW_FIRST, first, log)) return e;
    return makeChannel(card, d.second, DISP_WNDW_CLASS, WINDOW_SECOND, second, log);
}

WindowSetup windowFor(u32 w, u32 h, u32 pitch, u64 offset) {
    WindowSetup s;
    s.windowMask = WINDOW_MASK;
    s.width = w;
    s.height = h;
    s.pitch = pitch;
    s.outWidth = w;
    s.outHeight = h;
    s.offset = offset;
    s.ilut = VRAM_ILUT;
    return s;
}

void resetNotify(volatile u32* notify) {
    for (u32 i = 0; i < 4; ++i) notify[i] = 0;
}

bool waitUpdate(volatile u32* notify, const char* title, FwsecLog log) {
    bool done = waitMs(NOTIFY_MS, [&] { return (notify[0] >> NOTIFY_SHIFT) == NOTIFY_FINISHED; });
    gspLogValue(log, title, notify[0]);
    return done;
}

// Владельцев окон нельзя менять в обновлении, связанном с окнами: одним обновлением на всё
// карта отвечала INVALID_STATE, код 25. Поэтому сначала выходы, головки и владельцы.
const char* commitHeads(const Info& card, const HeadSetup& first, const HeadSetup& second, u32 sorFirst, u32 sorSecond,
                        u32 protocol, volatile u32* notify, FwsecLog log) {
    pushSorControl(d.core.push, sorFirst, regRead(card.bar0, SOR_ARM + sorFirst * SOR_STEP));
    pushSorControl(d.core.push, sorSecond, sorControlFor(HEAD_SECOND, protocol));
    pushHead(d.core.push, first);
    pushHead(d.core.push, second);
    pushWindowOwners(d.core.push);
    pushCoreUpdate(d.core.push, 0, 0);
    if (d.core.push.overflow) return "буфер команд переполнен";
    log("первое обновление: головки и владельцы окон");
    resetNotify(notify);
    kick(card, d.core);
    return waitUpdate(notify, "уведомление головок", log) ? nullptr : "core не закончил первое обновление";
}

// Второе: окна ждут core, поэтому их команды уходят первыми.
const char* commitWindows(const Info& card, const HeadSetup& first, const HeadSetup& second, volatile u32* notify, FwsecLog log) {
    u32 secondW = second.viewIn & 0xFFFF, secondH = second.viewIn >> 16;
    pushHeadLut(d.core.push, first);
    pushHeadLut(d.core.push, second);
    u32 firstW = first.viewIn & 0xFFFF, firstH = first.viewIn >> 16;
    pushWindow(d.first.push, windowFor(firstW, firstH, firstW * 4, VRAM_FIRST));
    pushWindow(d.second.push, windowFor(secondW, secondH, secondW * 4, VRAM_SECOND));
    pushCoreUpdate(d.core.push, WINDOW_MASK, 0);
    if (d.core.push.overflow || d.first.push.overflow || d.second.push.overflow) return "буфер команд переполнен";
    log("второе обновление: LUT и окна");
    resetNotify(notify);
    kick(card, d.first);
    kick(card, d.second);
    kick(card, d.core);
    return waitUpdate(notify, "уведомление окон", log) ? nullptr : "core не закончил второе обновление";
}

const char* commit(const Info& card, HeadSetup first, HeadSetup second, u32 sorFirst, u32 sorSecond, u32 protocol, FwsecLog log) {
    first.olut = second.olut = VRAM_OLUT;
    // Прошивка оставила вход 1920x1080 при выходе 3840x2560: кадр 16:9 растягивался на
    // панель 3:2. Раз головка наша, отдаём ей родной кадр, а масштаб считает рабочий стол.
    first.viewIn = first.viewOut;
    gspLogValue(log, "родной кадр", first.viewIn);
    pushCoreInit(d.core.push);
    kick(card, d.core);
    if (!waitGet(card, d.core)) return "core не принял начальные команды";
    log("core принял начальные команды");
    volatile u8* sync = vramMap(card, VRAM_SYNC, CTXDMA_SYNC_SIZE);
    if (!sync) return "память уведомлений не отобразилась";
    d.sync = sync;
    auto* notify = reinterpret_cast<volatile u32*>(sync);
    if (const char* e = commitHeads(card, first, second, sorFirst, sorSecond, protocol, notify, log)) return e;
    return commitWindows(card, first, second, notify, log);
}

void fillBlack(volatile u8* fbMem, u32 width, u32 height) {
    auto* words = reinterpret_cast<volatile u32*>(fbMem);
    for (u64 i = 0; i < (u64)width * height; ++i) words[i] = 0xFF000000u;
}

const GspOutput* activeOutput(const GspDisplay& display) {
    for (int i = 0; i < display.count; ++i) if (display.outputs[i].head == (int)HEAD_ACTIVE) return &display.outputs[i];
    return nullptr;
}

// Полосы видны сразу, даже если рабочий стол потом не подключится к новому экрану.
void fillSecond(volatile u8* fbMem, u32 width, u32 height) {
    constexpr u32 STRIPE = 64, DARK = 0xFF203060u, LIGHT = 0xFF304880u;
    for (u32 y = 0; y < height; ++y) {
        auto* row = reinterpret_cast<volatile u32*>(fbMem + (u64)y * width * 4);
        for (u32 x = 0; x < width; ++x) row[x] = ((x + y) / STRIPE) & 1 ? LIGHT : DARK;
    }
}

const GspOutput* findDarkOutput(const GspDisplay& display) {
    for (int i = 0; i < display.count; ++i) {
        const GspOutput& o = display.outputs[i];
        if (!darkProblem(o.connected, o.head, o.edidRead, o.timing.valid)) return &o;
    }
    return nullptr;
}

const char* lightUp(const Info& card, const GspDisplay& display, const GspOutput& o, volatile u8* mem, FwsecLog log) {
    HeadSetup active;
    u32 busy = 0;
    if (const char* e = readArmHead(card, active, busy)) return e;
    // Регистр отдаёт 0: идентификатор выхода знает только опрос.
    for (int i = 0; i < display.count; ++i) {
        if (display.outputs[i].head == (int)HEAD_ACTIVE) active.displayId = display.outputs[i].displayId;
    }
    logHead(log, active, "головка 0 как есть");
    HeadSetup second = headFromTiming(HEAD_SECOND, o.displayId, o.timing);
    logHead(log, second, "головка 1 план");
    u32 sorFirst = 0, sorSecond = 0;
    while (sorFirst < MAX_SORS && !(busy & (1u << sorFirst))) ++sorFirst;
    gspLogValue(log, "занятый SOR", sorFirst);
    if (const char* e = assignSor(card, o.displayId, busy, sorSecond, log)) return e;
    gspLogValue(log, "SOR второго монитора", sorSecond);
    gspLogValue(log, "протокол второго монитора", o.protocol);
    if (o.displayPort) {
        DpLink link;
        if (const char* e = dpTrain(card, o.displayId, o.timing, link, log)) return e;
        if (const char* e = dpConfigStream(card, HEAD_SECOND, sorSecond, o.protocol, o.timing, link, log)) return e;
    } else if (const char* e = enableHdmi(card, o.displayId, log)) return e;
    CardState s = decodeState(readState(card));
    if (const char* e = writeObjects(card, usableFbBytes(card.chip.chipset, s))) return e;
    if (const char* e = writeLuts(card)) return e;
    fillSecond(mem, o.timing.width, o.timing.height);
    // Только теперь попытка необратима. Всё, что отказало раньше, можно повторить без выключения.
    d.tried = true;
    if (const char* e = openChannels(card, log)) return e;
    return commit(card, active, second, sorFirst, sorSecond, o.protocol, log);
}
}

const char* dispPrepareMemory(const Info& card, FwsecLog log) {
    if (d.memoryReady) return nullptr;
    volatile u8* map = vramMap(card, VRAM_DISP, DISP_MEMORY_SIZE);
    if (!map) return "память дисплея не отобразилась";
    auto* words = reinterpret_cast<volatile u32*>(map);
    for (u32 i = 0; i < DISP_MEMORY_SIZE / 4; ++i) words[i] = 0;
    GspHandles in = gspInternalHandles();
    u8 p[WRITE_INST_SIZE] = {};
    put64(p, VRAM_DISP);
    put64(p + 8, DISP_MEMORY_SIZE);
    put32(p + 16, ADDR_FBMEM);
    put32(p + 20, WRITECOMBINED);
    u32 status = 0;
    if (const char* e = gspRmControl(card, in.client, in.subdevice, INTERNAL_WRITE_INST_MEM, p, sizeof p, status, log)) return e;
    if (status) return "GSP не принял память дисплея";
    d.memoryReady = true;
    return nullptr;
}

namespace {
u32 headMilliHz(const Info& card, u32 head) {
    constexpr u32 PIXEL_CLOCK_MASK = 0x7FFFFFFF;
    u32 base = HEAD_ARM + head * 0x400;
    u32 raster = regRead(card.bar0, base + 0x64), hz = regRead(card.bar0, base + 0x0C) & PIXEL_CLOCK_MASK;
    u64 total = (u64)(raster & 0xFFFF) * (raster >> 16);
    return !total || isBadRead(raster) ? 0 : (u32)((u64)hz * 1000 / total);
}

volatile u32* notifyAt(u32 offset) { return reinterpret_cast<volatile u32*>(d.sync + offset); }

// Буфер команд кольцевой: в конце прыжок на начало. PUT нельзя делать равным GET, поэтому
// сначала жду, что карта ушла с нуля. Переворотов шестьдесят в секунду, без этого буфер
// кончился бы за секунду работы.
bool reserve(const Info& card, Channel& c, u32 words) {
    if (c.push.count + words + 1 < PUSH_WORDS) return true;
    if (!regRead(card.bar0, c.user + USER_GET) && !waitGet(card, c)) return false;
    c.words[c.push.count] = JUMP_TO_START;
    c.push.count = 0;
    kick(card, c);
    return waitGet(card, c);
}

Channel& windowOf(int head) { return head ? d.second : d.first; }

void flipTo(int head, int buffer) {
    static const u64 FRAMES[HEADS][2] = { { VRAM_FIRST, VRAM_FIRST_SPARE }, { VRAM_SECOND, VRAM_SECOND_SPARE } };
    constexpr u32 WORDS = 14;
    Channel& c = windowOf(head);
    if (!reserve(d.card, c, WORDS)) return;
    u32 offset = NOTIFY_FLIP_BASE + (u32)head * NOTIFY_STEP;
    resetNotify(notifyAt(offset));
    pushFlip(c.push, FRAMES[head][buffer & 1], offset);
    kick(d.card, c);
}

bool flipDone(int head) {
    return (notifyAt(NOTIFY_FLIP_BASE + (u32)head * NOTIFY_STEP)[0] >> NOTIFY_SHIFT) != 0;
}

const fb::FlipOps FLIP_OPS = { flipTo, flipDone };

const char* openCursorChannel(const Info& card, u32 head, FwsecLog log) {
    GspHandles in = gspInternalHandles();
    u8 pb[PUSHBUFFER_SIZE] = {};
    put32(pb + 28, CURSOR_CLASS);
    put32(pb + 32, head);
    u32 status = 0;
    if (const char* e = gspRmControl(card, in.client, in.subdevice, INTERNAL_PUSHBUFFER, pb, sizeof pb, status, log)) return e;
    if (status) return "GSP не принял канал курсора";
    u8 args[CURSOR_ALLOC_SIZE] = {};
    put32(args, head);
    return gspRmAlloc(card, RM_DISP_ROOT, (CURSOR_CLASS << 16) | head, CURSOR_CLASS, args, sizeof args, log);
}

void cursorPoint(int head, int x, int y) {
    u32 user = USER_CURSOR + (u32)head * USER_STEP;
    regWrite(d.card.bar0, user + PIO_POINT, packPair((u32)x & 0xFFFF, (u32)y & 0xFFFF));
    regWrite(d.card.bar0, user + PIO_UPDATE, 1);
}

void cursorImage(int head, const u32* pixels) {
    if (!d.cursorImage[head]) return;
    fb::copyToCard(d.cursorImage[head], pixels, CURSOR_SIDE, CURSOR_SIDE, CURSOR_SIDE * 4, CURSOR_SIDE);
}

const fb::CursorOps CURSOR_OPS = { CURSOR_SIDE, cursorImage, cursorPoint };

bool planeReady(Plane& pl, u32 offset) {
    if (!pl.pending) return true;
    if (!(notifyAt(offset)[0] >> NOTIFY_SHIFT)) return false;
    pl.pending = false;
    return true;
}

const char* openPlane(int head, Plane& pl, FwsecLog log) {
    u32 w = (u32)head * 2 + 1;
    if (const char* e = makeChannel(d.card, pl.window, DISP_WNDW_CLASS, w, USER_WINDOW + w * USER_STEP, log)) return e;
    if (const char* e = makeChannel(d.card, pl.imm, WIMM_CLASS, w, USER_WIMM + w * USER_STEP, log)) return e;
    for (int b = 0; b < 2; ++b) {
        u64 at = VRAM_PLANE + ((u64)head * 2 + (u64)b) * FRAME_BYTES;
        pl.frames[b] = static_cast<volatile u8*>(vmm::mapWc(d.card.bar1 + at, FRAME_BYTES));
        if (!pl.frames[b]) return "кадр плоскости не отобразился";
    }
    return nullptr;
}

void silent(const char*) {}

// Первое включение окна идёт вместе с core, дальше окно живёт само.
const char* firstPlaneFrame(int head, Plane& pl, const WindowSetup& s) {
    u32 w = (u32)head * 2 + 1;
    WindowSetup first = s;
    first.windowMask = 1u << w;
    first.width = s.outWidth;
    first.height = s.outHeight;
    first.ilut = VRAM_ILUT;
    pushWindow(pl.window.push, first);
    pushCoreUpdate(d.core.push, first.windowMask, 0);
    if (pl.window.push.overflow || d.core.push.overflow) return "буфер команд переполнен";
    auto* notify = notifyAt(0);
    resetNotify(notify);
    kick(d.card, pl.window);
    kick(d.card, d.core);
    return waitUpdate(notify, "уведомление плоскости", silent) ? nullptr : "core не включил плоскость";
}

bool planeShow(int head, const fb::PlaneFrame& f) {
    constexpr u32 WORDS = 32;
    Plane& pl = g_plane[head];
    if (pl.failed) return false;
    if (!pl.open) {
        if (const char* e = openPlane(head, pl, silent)) { klog::f("nvidia: плоскость: %s\n", e); pl.failed = true; return false; }
        pl.open = true;
    }
    u32 offset = NOTIFY_PLANE_BASE + (u32)head * NOTIFY_STEP;
    if (!planeReady(pl, offset)) return true;
    int back = pl.buffer ^ 1;
    u32 pitch = ((u32)f.width * 4 + 63) & ~63u;
    fb::copyToCard(pl.frames[back], f.pixels, f.width, f.height, pitch, f.stride);
    WindowSetup s;
    s.pixelWidth = (u32)f.width; s.pixelHeight = (u32)f.height;
    s.pitch = pitch;
    s.outWidth = (u32)f.outWidth; s.outHeight = (u32)f.outHeight;
    s.offset = VRAM_PLANE + ((u64)head * 2 + (u64)back) * FRAME_BYTES;
    s.depth = 254;
    if (!reserve(d.card, pl.window, WORDS) || !reserve(d.card, pl.imm, 4)) { pl.failed = true; return false; }
    if (f.x != pl.x || f.y != pl.y) {
        pushMethod(pl.imm.push, 0x208, packPair((u32)f.x, (u32)f.y));
        pushMethod(pl.imm.push, 0x200, 1);
        kick(d.card, pl.imm);
        pl.x = f.x; pl.y = f.y;
    }
    if (!pl.shown) {
        static bool enabled[HEADS];
        if (!enabled[head]) {
            if (const char* e = firstPlaneFrame(head, pl, s)) { klog::f("nvidia: плоскость: %s\n", e); pl.failed = true; return false; }
            enabled[head] = true;
            pl.shown = true;
            pl.buffer = back;
            return true;
        }
        pl.shown = true;
    }
    resetNotify(notifyAt(offset));
    pushPlaneFrame(pl.window.push, s, offset);
    kick(d.card, pl.window);
    pl.pending = true;
    pl.buffer = back;
    return true;
}

void planeHide(int head) {
    Plane& pl = g_plane[head];
    if (!pl.shown) return;
    pl.shown = false;
    pl.pending = false;
    if (!reserve(d.card, pl.window, 12)) return;
    pushPlaneOff(pl.window.push);
    kick(d.card, pl.window);
}

const fb::PlaneOps PLANE_OPS = { planeShow, planeHide };
}

// Что видно, когда core не ответил: стоит ли он на команде (GET != PUT) или ждёт пары,
// и что говорят каналы курсора. Номера каналов курсора у GSP 73 и 74, как в nouveau.
void logCursorState(FwsecLog log) {
    constexpr u32 STATE = 0x6104E0, CHID_CURSOR = 73, PIO_FREE_REG = PIO_FREE;
    gspLogValue(log, "core PUT", regRead(d.card.bar0, USER_CORE));
    gspLogValue(log, "core GET", regRead(d.card.bar0, USER_CORE + USER_GET));
    gspLogValue(log, "core состояние", regRead(d.card.bar0, STATE));
    logException(d.card, CHID_CORE, log);
    for (u32 h = 0; h < (u32)HEADS; ++h) {
        gspLogValue(log, "курсор, головка", h);
        gspLogValue(log, "курсор состояние", regRead(d.card.bar0, STATE + 4 * (CHID_CURSOR + h)));
        gspLogValue(log, "курсор FREE", regRead(d.card.bar0, USER_CURSOR + h * USER_STEP + PIO_FREE_REG));
        logException(d.card, CHID_CURSOR + h, log);
    }
}

// Включается отдельно от второго монитора и поверх рабочего экрана. Ошибка core тут ничего
// не ломает: картинка уже идёт через окна, а курсор останется программным.
const char* dispCursorEnable(FwsecLog log) {
    if (d.cursorOn) return nullptr;
    if (d.cursorFailed) return "аппаратный курсор уже отказал, нужна перезагрузка";
    if (!d.lit) return "нет каналов дисплея";
    for (int h = 0; h < HEADS; ++h) {
        u64 at = VRAM_CURSOR + (u64)h * CURSOR_STEP;
        d.cursorImage[h] = vramMap(d.card, at, CURSOR_STEP);
        if (!d.cursorImage[h]) return "картинка курсора не отобразилась";
        for (u32 i = 0; i < CURSOR_STEP / 4; ++i) reinterpret_cast<volatile u32*>(d.cursorImage[h])[i] = 0;
        if (const char* e = openCursorChannel(d.card, (u32)h, log)) { d.cursorFailed = true; return e; }
        cursorPoint(h, 0, 0);
        pushCursor(d.core.push, (u32)h, at);
    }
    // Без связки с каналами курсора. Журнал 2026-11-08 со связкой: core прочитал всё
    // (GET = PUT), каналы курсора пусты, но обновление так и не закончилось, второй
    // UPDATE курсора не помог. Связка нужна, чтобы картинка и позиция менялись разом,
    // а для первого включения это лишнее.
    pushCoreUpdate(d.core.push, 0, 0);
    if (d.core.push.overflow) { d.cursorFailed = true; return "буфер команд переполнен"; }
    auto* notify = notifyAt(0);
    resetNotify(notify);
    kick(d.card, d.core);
    if (!waitUpdate(notify, "уведомление курсора", log)) {
        // Второй UPDATE курсора тут уже не нужен, но дёрнуть его ничего не стоит: если core
        // всё-таки ждёт курсор, журнал это покажет.
        logCursorState(log);
        for (int h = 0; h < HEADS; ++h) cursorPoint(h, 0, 0);
        if (!waitUpdate(notify, "уведомление курсора, второй UPDATE", log)) {
            logCursorState(log);
            d.cursorFailed = true;
            return "core не включил курсор";
        }
        gspLogValue(log, "курсор включён со второго UPDATE", 1);
    }
    gspLogValue(log, "курсор включён", 1);
    d.cursorOn = true;
    fb::setCursorOps(&CURSOR_OPS);
    return nullptr;
}

SecondScreen gspSecondScreen(const Info& card, FwsecLog log) {
    SecondScreen r;
    if (d.lit) { r.problem = "второй монитор уже включён"; return r; }
    if (d.tried) { r.problem = "каналы уже созданы, для новой попытки выключите компьютер"; return r; }
    GspDisplay display = gspDisplay(card, log);
    if (display.problem) { r.problem = display.problem; return r; }
    const GspOutput* o = findDarkOutput(display);
    if (!o) { r.problem = "нет подключённого тёмного выхода с понятным режимом"; return r; }
    gspLogValue(log, "включаю выход", o->displayId);
    u64 bytes = (u64)o->timing.width * o->timing.height * 4;
    auto* mem = static_cast<volatile u8*>(vmm::mapWc(card.bar1 + VRAM_SECOND, bytes));
    u32 firstView = regRead(card.bar0, HEAD_ARM + HEAD_VIEW_OUT);
    u32 firstW = firstView & 0xFFFF, firstH = firstView >> 16;
    auto* firstMem = static_cast<volatile u8*>(vmm::mapWc(card.bar1 + VRAM_FIRST, (u64)firstW * firstH * 4));
    if (!mem || !firstMem || isBadRead(firstView) || !firstW || !firstH) { r.problem = "кадр не отобразился"; return r; }
    fillBlack(firstMem, firstW, firstH);
    gspLogValue(log, "PAT 5, 01 значит WC", vmm::writeCombinePat());
    r.problem = lightUp(card, display, *o, mem, log);
    if (r.problem) logChannelError(card, log);
    gspRestoreBar1(card, log);
    gspDrainMessages(log);
    if (r.problem) return r;
    d.lit = true;
    r.ok = true;
    gspKeepDraining();
    r.width = o->timing.width;
    r.height = o->timing.height;
    gspLogValue(log, "головка 1 после, растр", regRead(card.bar0, HEAD_ARM + 0x400 + 0x64));
    gspLogValue(log, "SOR 0 после", regRead(card.bar0, SOR_ARM));
    const GspOutput* lit = activeOutput(display);
    d.card = card;
    fb::OutputCaps firstCaps, secondCaps;
    firstCaps.head = HEAD_ACTIVE;
    firstCaps.milliHz = (int)headMilliHz(card, HEAD_ACTIVE);
    firstCaps.spare = static_cast<volatile u8*>(vmm::mapWc(card.bar1 + VRAM_FIRST_SPARE, (u64)firstW * firstH * 4));
    secondCaps.head = HEAD_SECOND;
    secondCaps.milliHz = (int)headMilliHz(card, HEAD_SECOND);
    secondCaps.spare = static_cast<volatile u8*>(vmm::mapWc(card.bar1 + VRAM_SECOND_SPARE, bytes));
    gspLogValue(log, "частота 1, мГц", (u32)firstCaps.milliHz);
    gspLogValue(log, "частота 2, мГц", (u32)secondCaps.milliHz);
    ceRegisterFrame(firstMem, VRAM_FIRST, (u64)firstW * firstH * 4);
    ceRegisterFrame(firstCaps.spare, VRAM_FIRST_SPARE, (u64)firstW * firstH * 4);
    ceRegisterFrame(mem, VRAM_SECOND, bytes);
    ceRegisterFrame(secondCaps.spare, VRAM_SECOND_SPARE, bytes);
    fb::setFlipOps(&FLIP_OPS);
    fb::setPlaneOps(&PLANE_OPS);
    fb::queuePrimaryFrame(firstMem, firstW * 4, (int)firstW, (int)firstH, lit && lit->name[0] ? lit->name : "Display 1",
                          lit ? (int)lit->widthMm : 0, lit ? (int)lit->heightMm : 0, firstCaps);
    fb::queueOutput(mem, (u64)o->timing.width * 4, (int)o->timing.width, (int)o->timing.height, o->name[0] ? o->name : "Display 2",
                    (int)o->widthMm, (int)o->heightMm, secondCaps);
    klog::f("nvidia: второй монитор %ux%u\n", r.width, r.height);
    return r;
}
}
