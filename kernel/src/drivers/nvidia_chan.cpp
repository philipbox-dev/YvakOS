// ЫвакОС - первый канал GPFIFO на копировщике (Г1). Порядок как у nouveau с GSP:
//   1. таблицы страниц в видеопамяти, окно 2 МБ: GPFIFO, команды и семафоры;
//   2. VASPACE "внешний", SET_PAGE_DIRECTORY отдаёт GSP корень моих таблиц;
//   3. блок экземпляра и USERD в видеопамяти, буфер методов в системной;
//   4. канал c56f на COPY2, BIND, SCHEDULE;
//   5. в GPFIFO кусок из двух семафоров, GP_PUT, звонок. Если оба числа дошли (в
//      системную память и в видеопамять), канал живой и копировщику есть на чём ехать.
// Повторный запуск канал не пересоздаёт, а гоняет ту же проверку с новым числом.
#include "nvidia.hpp"
#include "nvidia_chan.hpp"
#include "nvidia_chan_rt.hpp"
#include "nvidia_fifo.hpp"
#include "nvidia_gsp_disp.hpp"
#include "nvidia_gsp_rm.hpp"
#include "nvidia_falcon.hpp"
#include "../cpu/pit.hpp"
#include "../lib/string.h"
#include "../mem/pmm.hpp"
#include "../mem/vmm.hpp"
#include "../sched/sched.hpp"

namespace yvak::nvidia {
namespace {
// Видеопамять под канал: внутри области дисплея, между таблицами LUT и вторым кадром
// пусто 15 МБ. BAR1 туда точно достаёт.
constexpr u64 VRAM_CHAN = 0x40400000ull;
constexpr u64 VRAM_TABLES = VRAM_CHAN, VRAM_INST = VRAM_CHAN + 5 * PT_PAGE;
constexpr u64 VRAM_USERD = VRAM_CHAN + 6 * PT_PAGE, VRAM_SEM = VRAM_CHAN + 7 * PT_PAGE;
constexpr u64 VRAM_CHAN_BYTES = 8 * PT_PAGE;

// Окно адресов карты: страница 0 GPFIFO, 1 команды, 2 семафор в системной памяти,
// 3 семафор в видеопамяти.
constexpr u64 VA_BASE = 0x200000;
constexpr u64 VA_GPFIFO = VA_BASE, VA_PUSH = VA_BASE + 0x1000, VA_SEM_SYS = VA_BASE + 0x2000, VA_SEM_VRAM = VA_BASE + 0x3000;
constexpr u32 GPFIFO_ENTRIES = PT_PAGE / 8;
constexpr int SYS_PAGES = 3;

constexpr u32 RM_VASPACE = 0xCE0A0000u, RM_CHAN = 0xCE0C0000u, RM_COPY = 0xCE0B0000u;
// Семафор chanRun лежит в той же странице, но не там, где проверочный.
constexpr u32 RUN_SEM = 0x100;
constexpr u64 SPIN_MS = 2, SPIN_LIMIT = 2000000;
constexpr u32 FIRST_CHID = 1, LAST_CHID = 4;
constexpr int WAIT_MS = 1000;
constexpr int ENGINE_DATA_CHRAM = 14;

struct Chan {
    bool ready = false, vaspace = false, pd = false, chan = false, copy = false, stuck = false;
    u32 chid = 0, runlist = 0, chram = 0, put = 0, serial = 0, engine = 0;
    u64 bar0 = 0;
    u64 sysPhys = 0, mthdPhys = 0;
    u32 mthdPages = 0;
    volatile u8* sys = nullptr;          // GPFIFO, команды, семафор
    volatile u8* vram = nullptr;         // таблицы, экземпляр, USERD, семафор
} c;

void vramZero(volatile u8* p, u64 bytes) {
    auto* w = reinterpret_cast<volatile u32*>(p);
    for (u64 i = 0; i < bytes / 4; ++i) w[i] = 0;
}

void vramPut(volatile u8* to, const u8* from, u32 bytes) {
    auto* w = reinterpret_cast<volatile u32*>(to);
    for (u32 i = 0; i < bytes / 4; ++i)
        w[i] = (u32)from[i * 4] | (u32)from[i * 4 + 1] << 8 | (u32)from[i * 4 + 2] << 16 | (u32)from[i * 4 + 3] << 24;
}

u32 rd32(volatile u8* p, u64 off) { return *reinterpret_cast<volatile u32*>(p + off); }
void wr32(volatile u8* p, u64 off, u32 v) { *reinterpret_cast<volatile u32*>(p + off) = v; }

u64 nowMs() { return pit::ticks() * 1000 / pit::hz(); }

// Какой копировщик брать: COPY2, как в плане; если его нет, первый попавшийся COPY.
bool findCopy(const Info& card, u32& runlist, u32& chram, u32& engine, FwsecLog log) {
    constexpr int MAX = 64;
    static FifoEngine list[MAX];
    const char* problem = nullptr;
    int n = gspEngines(card, list, MAX, problem, log);
    if (problem) { log(problem); return false; }
    int pick = -1;
    for (int i = 0; i < n; ++i) {
        u32 t = list[i].data[ENGINE_DATA_RM_TYPE];
        if (t == ENGINE_COPY2) { pick = i; break; }
        if (pick < 0 && t >= ENGINE_COPY0 && t < ENGINE_COPY0 + 10) pick = i;
    }
    if (pick < 0) { log("копировщика в таблице движков нет"); return false; }
    engine = list[pick].data[ENGINE_DATA_RM_TYPE];
    runlist = list[pick].data[ENGINE_DATA_RUNLIST];
    chram = list[pick].data[ENGINE_DATA_CHRAM];
    gspLogValue(log, "копировщик, тип RM", engine);
    gspLogValue(log, "runlist", runlist);
    gspLogValue(log, "память каналов (CHRAM)", chram);
    return true;
}

const char* control(const Info& card, u32 object, u32 command, u8* p, u32 size, FwsecLog log) {
    u32 status = 0;
    if (const char* e = gspRmControl(card, RM_CLIENT, object, command, p, size, status, log)) return e;
    return status ? "GSP отказал в команде" : nullptr;
}

// Всё, что успели завести, обратно: иначе повторный запуск упрётся в занятые хэндлы.
void teardown(const Info& card, FwsecLog log) {
    if (c.copy) gspRmFree(card, RM_COPY, log);
    if (c.chan) gspRmFree(card, RM_CHAN, log);
    if (c.pd) {
        u8 p[8] = {};
        chanPut32(p, RM_VASPACE);
        control(card, RM_DEVICE, CTRL_UNSET_PAGE_DIRECTORY, p, sizeof p, log);
    }
    if (c.vaspace) gspRmFree(card, RM_VASPACE, log);
    c.copy = c.chan = c.pd = c.vaspace = c.ready = false;
}

const char* memory(FwsecLog log) {
    if (!c.sysPhys) {
        c.sysPhys = pmm::allocContiguousBelow(SYS_PAGES, 1ull << 32);
        if (!c.sysPhys) return "нет системной памяти под GPFIFO";
        c.sys = static_cast<volatile u8*>(pmm::phys2virt(c.sysPhys));
    }
    for (u32 i = 0; i < SYS_PAGES * PT_PAGE; ++i) c.sys[i] = 0;
    gspLogValue(log, "системная память канала", c.sysPhys);
    return nullptr;
}

const char* tables(const Info& card) {
    if (!c.vram) c.vram = static_cast<volatile u8*>(vmm::mapMmio(card.bar1 + VRAM_CHAN, VRAM_CHAN_BYTES));
    if (!c.vram) return "видеопамять канала не отобразилась";
    vramZero(c.vram, VRAM_CHAN_BYTES);
    static ChanTables t;
    ChanPage pages[4] = {
        { c.sysPhys, Aperture::Sys }, { c.sysPhys + PT_PAGE, Aperture::Sys },
        { c.sysPhys + 2 * PT_PAGE, Aperture::Sys }, { VRAM_SEM, Aperture::Vram },
    };
    if (!buildTables(t, VRAM_TABLES, VA_BASE, pages, 4)) return "таблицы страниц не собрались";
    vramPut(c.vram + 0 * PT_PAGE, t.pd3, PT_PAGE);
    vramPut(c.vram + 1 * PT_PAGE, t.pd2, PT_PAGE);
    vramPut(c.vram + 2 * PT_PAGE, t.pd1, PT_PAGE);
    vramPut(c.vram + 3 * PT_PAGE, t.pd0, PT_PAGE);
    vramPut(c.vram + 4 * PT_PAGE, t.pt, PT_PAGE);
    static u8 inst[INST_SIZE];
    memset(inst, 0, sizeof inst);
    instJoin(inst, VRAM_TABLES);
    vramPut(c.vram + 5 * PT_PAGE, inst, INST_SIZE);
    // Проверка, что BAR1 правда пишет туда, куда я думаю.
    if (rd32(c.vram, 4 * PT_PAGE) != (u32)gpuPte(c.sysPhys, Aperture::Sys)) return "таблица страниц не читается обратно через BAR1";
    return nullptr;
}

const char* vaspace(const Info& card, FwsecLog log) {
    u8 v[VASPACE_PARAMS_SIZE];
    buildVaspaceParams(v);
    if (const char* e = gspRmAlloc(card, RM_DEVICE, RM_VASPACE, CLASS_VASPACE, v, sizeof v, log)) {
        log("подсказка: устройство RM заводит дисплей, сначала gpu outputs");
        return e;
    }
    c.vaspace = true;
    log("VASPACE заведён");
    u8 p[SET_PD_PARAMS_SIZE];
    buildSetPageDirectory(p, VRAM_TABLES, RM_VASPACE);
    if (const char* e = control(card, RM_DEVICE, CTRL_SET_PAGE_DIRECTORY, p, sizeof p, log)) return e;
    c.pd = true;
    log("корень таблиц отдан GSP");
    return nullptr;
}

const char* methodBuffer(const Info& card, FwsecLog log) {
    if (c.mthdPhys) return nullptr;
    u8 p[4] = {};
    GspHandles in = gspInternalHandles();
    u32 status = 0;
    if (const char* e = gspRmControl(card, in.client, in.subdevice, CTRL_CE_METHOD_BUFFER_SIZE, p, sizeof p, status, log)) return e;
    if (status) return "GSP не сказал размер буфера методов";
    u32 size = (u32)p[0] | (u32)p[1] << 8 | (u32)p[2] << 16 | (u32)p[3] << 24;
    gspLogValue(log, "буфер методов, байт", size);
    c.mthdPages = (size + PT_PAGE - 1) / PT_PAGE;
    if (!c.mthdPages) c.mthdPages = 1;
    c.mthdPhys = pmm::allocContiguousBelow(c.mthdPages, 1ull << 32);
    if (!c.mthdPhys) return "нет памяти под буфер методов";
    memset(pmm::phys2virt(c.mthdPhys), 0, (u64)c.mthdPages * PT_PAGE);
    return nullptr;
}

const char* channel(const Info& card, u32 engine, FwsecLog log) {
    static u8 params[CHANNEL_PARAMS_SIZE];
    ChanSetup s;
    s.gpfifoVa = VA_GPFIFO;
    s.gpfifoEntries = GPFIFO_ENTRIES;
    s.hVaspace = RM_VASPACE;
    s.engineType = engine;
    s.inst = VRAM_INST;
    s.userd = VRAM_USERD;
    s.mthdbuf = c.mthdPhys;
    s.mthdbufSize = c.mthdPages * PT_PAGE;
    // Номер канала GSP берёт из флагов USERD. Занят - пробую следующий.
    const char* last = nullptr;
    for (u32 chid = FIRST_CHID; chid <= LAST_CHID; ++chid) {
        s.chid = chid;
        buildChannelParams(params, s);
        last = gspRmAlloc(card, RM_DEVICE, RM_CHAN, CLASS_CHANNEL, params, sizeof params, log);
        if (!last) { c.chid = chid; c.chan = true; break; }
        gspLogValue(log, "канал не завёлся с номером", chid);
    }
    if (!c.chan) return last;
    gspLogValue(log, "канал заведён, номер", c.chid);
    u8 bind[BIND_PARAMS_SIZE];
    chanPut32(bind, engine);
    if (const char* e = control(card, RM_CHAN, CTRL_CHANNEL_BIND, bind, sizeof bind, log)) return e;
    log("канал привязан к копировщику");
    u8 sched[SCHEDULE_PARAMS_SIZE] = { 1, 0 };
    if (const char* e = control(card, RM_CHAN, CTRL_CHANNEL_SCHEDULE, sched, sizeof sched, log)) return e;
    log("канал в расписании");
    return nullptr;
}

const char* setup(const Info& card, FwsecLog log) {
    u32 engine = 0;
    if (!findCopy(card, c.runlist, c.chram, engine, log)) return "копировщик не найден";
    c.engine = engine;
    c.put = 0;
    if (const char* e = memory(log)) return e;
    if (const char* e = tables(card)) return e;
    log("таблицы страниц, блок экземпляра и USERD в видеопамяти");
    if (const char* e = methodBuffer(card, log)) return e;
    if (const char* e = vaspace(card, log)) return e;
    if (const char* e = channel(card, engine, log)) return e;
    c.ready = true;
    return nullptr;
}

void logChannelState(const Info& card, FwsecLog log) {
    gspLogValue(log, "USERD GP_GET", rd32(c.vram, 6 * PT_PAGE + USERD_GP_GET));
    gspLogValue(log, "USERD GP_PUT", rd32(c.vram, 6 * PT_PAGE + USERD_GP_PUT));
    if (c.chram) gspLogValue(log, "CHRAM канала", regRead(card.bar0, c.chram + c.chid * 4));
}

// Канал один на всех (проверки из терминала и вывод кадра), команды по очереди.
volatile bool g_busy = false;
struct Turn {
    Turn() { while (__atomic_exchange_n(&g_busy, true, __ATOMIC_ACQUIRE)) sched::yield(); }
    ~Turn() { __atomic_store_n(&g_busy, false, __ATOMIC_RELEASE); }
};

// Отправить кусок команд и позвонить. Вызывать под Turn.
void kickWords(const u32* words, int n) {
    auto* push = reinterpret_cast<volatile u32*>(c.sys + PT_PAGE);
    for (int i = 0; i < n; ++i) push[i] = words[i];
    u8 entry[8];
    gpEntry(entry, VA_PUSH, (u32)n * 4);
    u32 slot = c.put % GPFIFO_ENTRIES;
    for (int i = 0; i < 8; ++i) c.sys[slot * 8 + i] = entry[i];
    asm volatile("mfence" ::: "memory");
    c.put = (c.put + 1) % GPFIFO_ENTRIES;
    wr32(c.vram, 6 * PT_PAGE + USERD_GP_PUT, c.put);
    (void)rd32(c.vram, 6 * PT_PAGE + USERD_GP_PUT);     // дождаться, пока запись дойдёт до карты
    regWrite(c.bar0, DOORBELL_REG, doorbellToken(c.runlist, c.chid));
}

// Кусок из двух семафоров: в системную память и в видеопамять.
const char* submit(const Info& card, ChanTest& r, FwsecLog log) {
    Turn turn;
    ++c.serial;
    u32 want = 0x600D0000u | (c.serial & 0xFFFF);
    u32 words[2 * SEM_RELEASE_WORDS];
    int n = pushSemRelease(words, VA_SEM_SYS, want);
    n += pushSemRelease(words + n, VA_SEM_VRAM, want);
    wr32(c.sys, 2 * PT_PAGE, 0);
    wr32(c.vram, 7 * PT_PAGE, 0);
    kickWords(words, n);
    gspLogValue(log, "звонок, GP_PUT", c.put);

    u64 t0 = nowMs();
    while (nowMs() - t0 < (u64)WAIT_MS) {
        r.semSys = rd32(c.sys, 2 * PT_PAGE);
        r.semVram = rd32(c.vram, 7 * PT_PAGE);
        if (r.semSys == want && r.semVram == want) break;
        sched::yield();
    }
    r.ms = (u32)(nowMs() - t0);
    r.gpGet = rd32(c.vram, 6 * PT_PAGE + USERD_GP_GET);
    gspLogValue(log, "ждал семафоров, мс", r.ms);
    gspLogValue(log, "семафор в системной памяти", r.semSys);
    gspLogValue(log, "семафор в видеопамяти", r.semVram);
    gspLogValue(log, "ожидалось", want);
    logChannelState(card, log);
    if (r.semSys != want && r.semVram != want) return "канал не исполнил команды";
    if (r.semSys != want) return "семафор в системную память не дошёл";
    if (r.semVram != want) return "семафор в видеопамять не дошёл";
    return nullptr;
}
}

const char* chanEnsure(const Info& card, FwsecLog log) {
    if (c.ready) return nullptr;
    c.bar0 = card.bar0;
    if (const char* e = setup(card, log)) {
        teardown(card, log);
        gspRestoreBar1(card, log);
        gspDrainMessages(log);
        return e;
    }
    // Выделение объектов могло снова забрать BAR1, а без него застынет экран.
    gspRestoreBar1(card, log);
    return nullptr;
}

const char* chanCopyObject(const Info& card, FwsecLog log) {
    if (c.copy) return nullptr;
    if (!c.ready) return "канала нет";
    u8 p[CE_PARAMS_SIZE];
    buildCopyParams(p, c.engine);
    if (const char* e = gspRmAlloc(card, RM_CHAN, RM_COPY, CLASS_COPY, p, sizeof p, log)) {
        gspRestoreBar1(card, log);
        return e;
    }
    gspRestoreBar1(card, log);
    c.copy = true;
    log("объект копировщика c7b5 заведён");
    u32 w[CE_OBJECT_WORDS];
    int n = ceSetObject(w);
    u32 ms = 0;
    if (!chanRun(w, n, WAIT_MS, &ms)) return "копировщик не встал на подканал";
    return nullptr;
}

// Кусок команд, за ним семафор с ожиданием простоя движка. Ждём его, крутясь первые
// пару миллисекунд (вывод кадра ждать не любит), дальше уступая процессор.
bool chanRun(const u32* words, int n, u32 timeoutMs, u32* ms) {
    if (!c.ready || n < 0 || n + SEM_RELEASE_WORDS > (int)(PT_PAGE / 4)) return false;
    Turn turn;
    static u32 buf[PT_PAGE / 4];
    for (int i = 0; i < n; ++i) buf[i] = words[i];
    ++c.serial;
    u32 want = c.serial;
    int total = n + pushSemRelease(buf + n, VA_SEM_SYS + RUN_SEM, want, true);
    kickWords(buf, total);
    // брр семафор поезда чух чух
    u64 t0 = nowMs();
    u64 spins = 0;
    bool done = false;
    for (;;) {
        if (rd32(c.sys, 2 * PT_PAGE + RUN_SEM) == want) { done = true; break; }
        u64 dt = nowMs() - t0;
        if (dt >= timeoutMs) break;
        if (dt >= SPIN_MS || ++spins > SPIN_LIMIT) sched::yield();
        else asm volatile("pause");
    }
    if (ms) *ms = (u32)(nowMs() - t0);
    if (!done) c.stuck = true;
    return done;
}

bool chanStuck() { return c.stuck; }

// После падения канал не оживить: убираю его целиком и завожу заново.
const char* chanReset(const Info& card, FwsecLog log) {
    teardown(card, log);
    c.stuck = false;
    gspRestoreBar1(card, log);
    if (const char* e = chanEnsure(card, log)) return e;
    return chanCopyObject(card, log);
}

volatile u8* chanSysPage() { return c.sys + 2 * PT_PAGE; }
u64 chanSysPagePhys() { return c.sysPhys + 2 * PT_PAGE; }
volatile u8* chanVramPage() { return c.vram + 7 * PT_PAGE; }
u64 chanSysPageVa() { return VA_SEM_SYS; }
u64 chanVramPageVa() { return VA_SEM_VRAM; }

void chanLogState(FwsecLog log) {
    if (!c.vram) return;
    gspLogValue(log, "USERD GP_GET", rd32(c.vram, 6 * PT_PAGE + USERD_GP_GET));
    gspLogValue(log, "USERD GP_PUT", rd32(c.vram, 6 * PT_PAGE + USERD_GP_PUT));
    gspLogValue(log, "семафор chanRun", rd32(c.sys, 2 * PT_PAGE + RUN_SEM));
    gspLogValue(log, "ожидался", c.serial);
    if (c.chram) gspLogValue(log, "CHRAM канала", regRead(c.bar0, c.chram + c.chid * 4));
}
bool chanReady() { return c.ready && c.copy && !c.stuck; }

ChanTest gspChannelTest(const Info& card, FwsecLog log) {
    ChanTest r;
    if (const char* e = chanEnsure(card, log)) { r.problem = e; return r; }
    r.chid = c.chid;
    r.runlist = c.runlist;
    r.problem = submit(card, r, log);
    r.ok = !r.problem;
    gspDrainMessages(log);
    return r;
}
}
