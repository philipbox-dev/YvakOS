// ЫвакОС - копировщик видеокарты за работой (Г2). "gpu ce" проверяет его на деле: заливка
// в видеопамять, копия из системной памяти туда и обратно, всё читается процессором и
// сверяется. Потом замер: кадр 1920x1080 процессором через BAR1 и копировщиком.
//
// После удачной проверки вывод кадра (fb::presentRect) можно пустить через копировщик:
// "gpu ce on". Мелкие куски по-прежнему пишет процессор, у канала своя задержка. Если
// копировщик хоть раз не ответил вовремя, он выключается и всё идёт через BAR1, как раньше.
#include "nvidia.hpp"
#include "nvidia_chan.hpp"
#include "nvidia_chan_rt.hpp"
#include "nvidia_gsp_rm.hpp"
#include "../cpu/pit.hpp"
#include "../framebuffer.hpp"
#include "../lib/klog.hpp"
#include "../mem/pmm.hpp"
#include "../mem/vmm.hpp"
#include "../sched/sched.hpp"

namespace yvak::nvidia {
namespace {
// Видеопамять для проверки: в области дисплея после канала, 8 МБ до второго кадра.
constexpr u64 VRAM_TEST = 0x40500000ull, VRAM_TEST_BYTES = 8ull << 20;
constexpr u32 TEST_W = 256, TEST_H = 64, TEST_PITCH = 4096;
constexpr u32 BENCH_W = 1920, BENCH_H = 1080, BENCH_REPS = 4;
constexpr u64 SYS_PAGES = (VRAM_TEST_BYTES + 2 * TEST_PITCH * TEST_H) / pmm::PAGE;
constexpr u32 TEST_WAIT_MS = 1000, BLIT_WAIT_MS = 100;
// Меньше этого копирует процессор: дорога до карты и обратно дороже самой копии.
constexpr u64 BLIT_MIN_BYTES = 64 * 1024;
constexpr int MAX_FRAMES = 8;

struct Frame { volatile u8* virt; u64 vram, bytes; };
Frame g_frames[MAX_FRAMES];
int g_frameCount = 0;
bool g_tested = false, g_on = false;

u64 nowMs() { return pit::ticks() * 1000 / pit::hz(); }

u32 pattern(u32 i) { return i * 2654435761u ^ 0x5A5A0000u; }

bool vramFrame(const volatile u8* p, u64 span, u64& vram) {
    for (int i = 0; i < g_frameCount; ++i) {
        const Frame& f = g_frames[i];
        if (p < f.virt || p >= f.virt + f.bytes) continue;
        u64 off = (u64)(p - f.virt);
        if (off + span > f.bytes) return false;
        vram = f.vram + off;
        return true;
    }
    return false;
}

bool run(const u32* w, int n, u32 wait, u32* ms = nullptr) { return chanRun(w, n, wait, ms); }

const char* checkFill(volatile u8* test, FwsecLog log) {
    constexpr u32 COLOR = 0x00C0FFEE;
    u32 w[CE_FILL_WORDS];
    int n = ceFill(w, CeSurface{ VRAM_TEST, false, TEST_PITCH }, TEST_W, TEST_H, COLOR);
    for (u32 y = 0; y < TEST_H; ++y) *reinterpret_cast<volatile u32*>(test + y * TEST_PITCH) = 0;
    u32 ms = 0;
    if (!run(w, n, TEST_WAIT_MS, &ms)) return "заливка не закончилась вовремя";
    gspLogValue(log, "заливка, мс", ms);
    u32 bad = 0;
    for (u32 y = 0; y < TEST_H; ++y)
        for (u32 x = 0; x < TEST_W; ++x)
            if (reinterpret_cast<volatile u32*>(test + y * TEST_PITCH)[x] != COLOR) ++bad;
    // Справа от прямоугольника заливка лезть не должна.
    u32 beyond = reinterpret_cast<volatile u32*>(test)[TEST_W];
    gspLogValue(log, "заливка, неверных точек", bad);
    if (bad) return "заливка легла не туда";
    if (beyond == COLOR) return "заливка вылезла за край";
    log("заливка верна");
    return nullptr;
}

const char* checkCopy(volatile u8* test, u64 sysPhys, FwsecLog log) {
    constexpr u32 ROW = TEST_W * 4;
    auto* src = static_cast<u32*>(pmm::phys2virt(sysPhys));
    auto* back = static_cast<u32*>(pmm::phys2virt(sysPhys + ROW * TEST_H));
    for (u32 i = 0; i < TEST_W * TEST_H; ++i) { src[i] = pattern(i); back[i] = 0; }
    u32 w[CE_COPY_WORDS];
    int n = ceCopy(w, CeSurface{ sysPhys, true, ROW }, CeSurface{ VRAM_TEST, false, TEST_PITCH }, ROW, TEST_H);
    u32 ms = 0;
    if (!run(w, n, TEST_WAIT_MS, &ms)) return "копия в видеопамять не закончилась вовремя";
    gspLogValue(log, "копия в видеопамять, мс", ms);
    u32 bad = 0;
    for (u32 y = 0; y < TEST_H; ++y)
        for (u32 x = 0; x < TEST_W; ++x)
            if (reinterpret_cast<volatile u32*>(test + y * TEST_PITCH)[x] != pattern(y * TEST_W + x)) ++bad;
    gspLogValue(log, "копия туда, неверных точек", bad);
    if (bad) return "копия в видеопамять не сошлась";
    n = ceCopy(w, CeSurface{ VRAM_TEST, false, TEST_PITCH }, CeSurface{ sysPhys + ROW * TEST_H, true, ROW }, ROW, TEST_H);
    if (!run(w, n, TEST_WAIT_MS, &ms)) return "копия обратно не закончилась вовремя";
    bad = 0;
    for (u32 i = 0; i < TEST_W * TEST_H; ++i) if (back[i] != pattern(i)) ++bad;
    gspLogValue(log, "копия обратно, неверных точек", bad);
    if (bad) return "копия в системную память не сошлась";
    log("копии туда и обратно верны");
    return nullptr;
}

// Кадр 1920x1080: процессор через BAR1 против копировщика. Мегабайты в секунду.
void bench(volatile u8* test, u64 sysPhys, CeTest& r, FwsecLog log) {
    constexpr u32 PITCH = BENCH_W * 4;
    constexpr u64 BYTES = (u64)PITCH * BENCH_H;
    auto* src = static_cast<const u32*>(pmm::phys2virt(sysPhys));
    u64 t0 = nowMs();
    for (u32 k = 0; k < BENCH_REPS; ++k) fb::copyToCard(test, src, BENCH_W, BENCH_H, PITCH, BENCH_W);
    asm volatile("sfence" ::: "memory");
    r.cpuMs = (u32)(nowMs() - t0);
    u32 w[CE_COPY_WORDS];
    int n = ceCopy(w, CeSurface{ sysPhys, true, PITCH }, CeSurface{ VRAM_TEST, false, PITCH }, PITCH, BENCH_H);
    t0 = nowMs();
    for (u32 k = 0; k < BENCH_REPS; ++k) if (!run(w, n, TEST_WAIT_MS)) { log("копировщик не успел в замере"); return; }
    r.ceMs = (u32)(nowMs() - t0);
    u64 total = BYTES * BENCH_REPS;
    r.cpuMBs = r.cpuMs ? (u32)(total / 1000 / r.cpuMs) : 0;
    r.ceMBs = r.ceMs ? (u32)(total / 1000 / r.ceMs) : 0;
    gspLogValue(log, "кадр 1920x1080 x4, процессор, мс", r.cpuMs);
    gspLogValue(log, "кадр 1920x1080 x4, копировщик, мс", r.ceMs);
    gspLogValue(log, "процессор, МБ/с", r.cpuMBs);
    gspLogValue(log, "копировщик, МБ/с", r.ceMBs);
}

// Пробы: по одной точке на каждый способ адресации, каждая на живом канале. Если проба
// уронила канал, журнал получает состояние канала и событие RC от GSP, а канал заводится
// заново. Так один запуск отвечает, что именно копировщику не нравится.
constexpr u32 PROBE_PX = 64, PROBE_OFF = 0x800, PROBE_WAIT_MS = 500;

enum Probe { FILL_PHYS, FILL_PHYS_LINES, FILL_VIRT, COPY_PHYS, COPY_PHYS_LINES, COPY_VIRT, PROBES };
const char* const PROBE_NAMES[PROBES] = {
    "заливка одной строки, физический адрес",
    "заливка четырёх строк, физический адрес",
    "заливка, адрес в окне карты",
    "копия из системной памяти, физические адреса",
    "копия четырёх строк, физические адреса",
    "копия из системной памяти, адреса в окне карты",
};

volatile u32* probeTarget(Probe p, volatile u8* test) {
    if (p == FILL_VIRT || p == COPY_VIRT) return reinterpret_cast<volatile u32*>(chanVramPage() + PROBE_OFF);
    return reinterpret_cast<volatile u32*>(test + (u64)p * 4 * TEST_PITCH);
}

int probeWords(Probe p, u32* w, u32 color) {
    u64 testAt = VRAM_TEST + (u64)p * 4 * TEST_PITCH;
    switch (p) {
    case FILL_PHYS: return ceFill(w, CeSurface{ testAt, false, TEST_PITCH }, PROBE_PX, 1, color);
    case FILL_PHYS_LINES: return ceFill(w, CeSurface{ testAt, false, TEST_PITCH }, PROBE_PX, 4, color);
    case FILL_VIRT: return ceFill(w, CeSurface{ chanVramPageVa() + PROBE_OFF, false, 0, true }, PROBE_PX, 1, color);
    case COPY_PHYS:
        return ceCopy(w, CeSurface{ chanSysPagePhys() + PROBE_OFF, true, PROBE_PX * 4 }, CeSurface{ testAt, false, TEST_PITCH }, PROBE_PX * 4, 1);
    case COPY_PHYS_LINES:
        return ceCopy(w, CeSurface{ chanSysPagePhys() + PROBE_OFF, true, PROBE_PX * 4 }, CeSurface{ testAt, false, TEST_PITCH }, PROBE_PX * 4, 4);
    case COPY_VIRT:
        return ceCopy(w, CeSurface{ chanSysPageVa() + PROBE_OFF, true, PROBE_PX * 4, true },
                      CeSurface{ chanVramPageVa() + PROBE_OFF, false, PROBE_PX * 4, true }, PROBE_PX * 4, 1);
    default: return 0;
    }
}

bool probe(const Info& card, Probe p, volatile u8* test, FwsecLog log) {
    u32 color = 0xC0DE0000u | (u32)p << 8 | 0x5A;
    u32 rows = p == FILL_PHYS_LINES || p == COPY_PHYS_LINES ? 4 : 1;
    volatile u32* dst = probeTarget(p, test);
    for (u32 y = 0; y < rows; ++y) for (u32 x = 0; x < PROBE_PX; ++x) dst[y * TEST_PITCH / 4 + x] = 0;
    auto* src = reinterpret_cast<volatile u32*>(chanSysPage() + PROBE_OFF);
    for (u32 x = 0; x < PROBE_PX * 4; ++x) src[x] = pattern(x);
    bool copy = p == COPY_PHYS || p == COPY_PHYS_LINES || p == COPY_VIRT;
    u32 w[CE_FILL_WORDS];
    int n = probeWords(p, w, color);
    u32 rcBefore = gspLastRc().count;
    bool done = run(w, n, PROBE_WAIT_MS);
    u32 bad = 0;
    for (u32 y = 0; y < rows; ++y)
        for (u32 x = 0; x < PROBE_PX; ++x)
            if (dst[y * TEST_PITCH / 4 + x] != (copy ? pattern(y * PROBE_PX + x) : color)) ++bad;
    char line[120];
    int k = 0;
    for (const char* t = "проба: "; *t; ++t) line[k++] = *t;
    for (const char* t = PROBE_NAMES[p]; *t && k < 100; ++t) line[k++] = *t;
    for (const char* t = done && !bad ? ": да" : done ? ": закончилась, но данные не те" : ": канал встал"; *t && k < 118; ++t) line[k++] = *t;
    line[k] = 0;
    log(line);
    if (done) {
        if (bad) gspLogValue(log, "  неверных точек", bad);
        return !bad;
    }
    gspLogValue(log, "  неверных точек", bad);
    chanLogState(log);
    sched::nap(300);
    gspDrainMessages(log);
    GspRcEvent rc = gspLastRc();
    if (rc.count != rcBefore) {
        gspLogValue(log, "  RC, движок", rc.engine);
        gspLogValue(log, "  RC, канал", rc.chid);
        gspLogValue(log, "  RC, тип ошибки", rc.type);
        gspLogValue(log, "  RC, адрес промаха", rc.faultAddr);
        gspLogValue(log, "  RC, вид промаха", rc.faultType);
    } else log("  GSP о падении канала не сообщил");
    if (const char* e = chanReset(card, log)) log(e);
    return false;
}

const char* selfTest(const Info& card, CeTest& r, FwsecLog log) {
    if (const char* e = chanEnsure(card, log)) return e;
    if (const char* e = chanCopyObject(card, log)) return e;
    static volatile u8* test = nullptr;
    if (!test) test = static_cast<volatile u8*>(vmm::mapWc(card.bar1 + VRAM_TEST, VRAM_TEST_BYTES));
    if (!test) return "проверочная видеопамять не отобразилась";
    bool ok[PROBES];
    for (int p = 0; p < PROBES; ++p) {
        ok[p] = probe(card, (Probe)p, test, log);
        if (chanStuck()) return "канал не поднялся после пробы";
    }
    if (!ok[FILL_PHYS_LINES] || !ok[COPY_PHYS_LINES]) return "физические адреса не работают, дальше не проверяю";
    u64 sys = pmm::allocContiguous(SYS_PAGES);
    if (!sys) return "нет системной памяти под проверку";
    gspLogValue(log, "системная память проверки", sys);
    const char* e = checkFill(test, log);
    if (!e) e = checkCopy(test, sys, log);
    if (!e) bench(test, sys, r, log);
    for (u64 i = 0; i < SYS_PAGES; ++i) pmm::free(sys + i * pmm::PAGE);
    return e;
}

// Вывод кадра. Вызывается из presentRect в потоке рабочего стола.
bool blit(volatile u8* dst, u32 dstPitch, u64 srcPhys, u32 srcPitch, u32 rowBytes, u32 rows) {
    if (!g_on || !rows || (u64)rowBytes * rows < BLIT_MIN_BYTES) return false;
    u64 vram = 0;
    if (!vramFrame(dst, (u64)dstPitch * (rows - 1) + rowBytes, vram)) return false;
    if (!chanReady()) { g_on = false; return false; }
    // Процессор мог только что писать в этот кадр через WC: пусть дойдёт раньше копии.
    asm volatile("sfence" ::: "memory");
    u32 w[CE_COPY_WORDS];
    int n = ceCopy(w, CeSurface{ srcPhys, true, srcPitch }, CeSurface{ vram, false, dstPitch }, rowBytes, rows);
    if (run(w, n, BLIT_WAIT_MS)) return true;
    g_on = false;
    klog::f("nvidia: копировщик не ответил за %u мс, вывод снова через BAR1\n", BLIT_WAIT_MS);
    return false;
}
}

void ceRegisterFrame(volatile u8* virt, u64 vram, u64 bytes) {
    if (!virt || !bytes) return;
    for (int i = 0; i < g_frameCount; ++i) if (g_frames[i].virt == virt) { g_frames[i] = { virt, vram, bytes }; return; }
    if (g_frameCount < MAX_FRAMES) g_frames[g_frameCount++] = { virt, vram, bytes };
}

CeTest gspCopyTest(const Info& card, FwsecLog log) {
    CeTest r;
    r.problem = selfTest(card, r, log);
    r.ok = !r.problem;
    if (r.ok) {
        g_tested = true;
        fb::setCardBlit(blit);
    }
    gspDrainMessages(log);
    return r;
}

const char* ceSetPresent(bool on) {
    if (!on) { g_on = false; return nullptr; }
    if (!g_tested) return "сначала gpu ce: копировщик не проверен";
    if (chanStuck()) return "копировщик уже однажды завис, нужна перезагрузка";
    if (!g_frameCount) return "кадров на карте нет, сначала gpu second yes";
    g_on = true;
    return nullptr;
}

bool cePresentOn() { return g_on; }
}
