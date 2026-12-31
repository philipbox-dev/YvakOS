// ЫвакОС - Ыустановка (см. install.hpp).
//
// Флешка, с которой загрузились, уже размечена как надо (Makefile, flash_write.py):
//   раздел 4 "BIOS" (34-2047), 1 EFI, 2 YVAK, 3 "Данные" до конца диска; в MBR - Limine.
// Поэтому начало диска до конца YVAK копируется байт в байт, затем:
//   - снимок в YVAK стирается: новая система встаёт чистой, с мастером первого запуска;
//   - GPT пишется заново под размер диска, с новыми GUID (иначе флешку и диск не различить);
//   - раздел "Данные" занимает остаток диска и форматируется в exFAT.
#include "install.hpp"
#include "part.hpp"
#include "mount.hpp"
#include "mkexfat.hpp"
#include "../drivers/blk.hpp"
#include "../mem/heap.hpp"
#include "../net/tls.hpp"
#include "../ui/deflate.hpp"
#include "../lib/string.h"
#include "../lib/klog.hpp"
#include "../sched/sched.hpp"

namespace yvak::install {
namespace {
constexpr u32 SECTOR = 512;
constexpr u32 COPY_SECTORS = 2048;                  // по мегабайту
constexpr u64 MIN_DATA_SECTORS = 2ull << 21;        // раздел данных не меньше 2 ГБ
constexpr u32 GPT_ENTRIES = 128, GPT_ENTRY = 128;
constexpr u32 GPT_ENTRY_SECTORS = GPT_ENTRIES * GPT_ENTRY / SECTOR;   // 32
constexpr u64 ALIGN = 2048;
constexpr int DATA_INDEX = 3;                       // номер раздела данных, как на флешке
constexpr u32 SNAPSHOT_HEAD = 8;                    // столько секторов стираем в начале каждого слота

// Тип "Microsoft basic data" EBD0A0A2-B9E5-4433-87C0-68B6B72699C7 в порядке байт на диске.
constexpr u8 BASIC_DATA[16] = { 0xA2, 0xA0, 0xD0, 0xEB, 0xE5, 0xB9, 0x33, 0x44, 0x87, 0xC0, 0x68, 0xB6, 0xB7, 0x26, 0x99, 0xC7 };

volatile State g_state = ST_IDLE;
volatile u64 g_done = 0, g_total = 0;
const char* volatile g_stage = "";
char g_error[120] = "";

void fail(const char* msg) {
    int i = 0;
    for (; msg[i] && i < (int)sizeof g_error - 1; ++i) g_error[i] = msg[i];
    g_error[i] = 0;
    klog::f("установка: %s\n", g_error);
    g_state = ST_FAILED;
}

u32 rd32(const u8* p) { return p[0] | ((u32)p[1] << 8) | ((u32)p[2] << 16) | ((u32)p[3] << 24); }
u64 rd64(const u8* p) { return (u64)rd32(p) | ((u64)rd32(p + 4) << 32); }
void wr32(u8* p, u32 v) { for (int i = 0; i < 4; ++i) p[i] = (u8)(v >> (i * 8)); }
void wr64(u8* p, u64 v) { for (int i = 0; i < 8; ++i) p[i] = (u8)(v >> (i * 8)); }

// Случайный GUID версии 4 (в байтах на диске версия в старшей тетраде седьмого байта).
void newGuid(u8* g) {
    net::tls::randomBytes(g, 16);
    g[7] = (u8)((g[7] & 0x0F) | 0x40);
    g[8] = (u8)((g[8] & 0x3F) | 0x80);
}

struct Layout {
    u64 copyEnd = 0;        // первый сектор, который уже не копируем (начало данных на флешке)
    u64 yvakFirst = 0, yvakCount = 0;
    u64 dataFirst = 0, dataLast = 0;
};

bool sourceLayout(int src, Layout& l) {
    part::Part ps[part::MAX_PARTS];
    int np = part::scan(src, ps, part::MAX_PARTS);
    bool esp = false, yvak = false;
    for (int i = 0; i < np; ++i) {
        if (ps[i].esp) esp = true;
        if (ps[i].yvak) { yvak = true; l.yvakFirst = ps[i].first; l.yvakCount = ps[i].count; }
        if (ps[i].esp || ps[i].yvak || !strcmp(ps[i].name, "BIOS")) {
            u64 end = ps[i].first + ps[i].count;
            if (end > l.copyEnd) l.copyEnd = end;
        }
    }
    if (!esp || !yvak) { fail("загрузились не с флешки ЫвакОС: нет раздела EFI или YVAK"); return false; }
    return true;
}

bool copyRange(int src, int dst, u64 count, u8* buf) {
    g_stage = "Копирую систему";
    for (u64 lba = 0; lba < count; lba += COPY_SECTORS) {
        u32 n = count - lba < COPY_SECTORS ? (u32)(count - lba) : COPY_SECTORS;
        if (!blk::readDev(src, lba, buf, n)) { fail("не прочиталась флешка"); return false; }
        if (!blk::writeDev(dst, lba, buf, n)) { fail("не записался диск"); return false; }
        g_done = g_done + (u64)n * SECTOR;
    }
    return true;
}

// Снимок в YVAK: заголовки обоих слотов в ноль, первая загрузка разметит раздел заново.
bool wipeSnapshot(int dst, const Layout& l, u8* buf) {
    memset(buf, 0, SNAPSHOT_HEAD * SECTOR);
    u64 half = l.yvakCount / 2;
    return blk::writeDev(dst, l.yvakFirst, buf, SNAPSHOT_HEAD) && blk::writeDev(dst, l.yvakFirst + half, buf, SNAPSHOT_HEAD);
}

// GPT с флешки (заголовок в секторе 1, записи с сектора 2), переписанная под диск.
bool writeGpt(int src, int dst, u64 dstSectors, Layout& l, u8* buf) {
    g_stage = "Размечаю диск";
    u8* hdr = buf;
    u8* ent = buf + SECTOR;
    if (!blk::readDev(src, 1, hdr, 1) || memcmp(hdr, "EFI PART", 8)) { fail("на флешке нет GPT"); return false; }
    u64 entLba = rd64(hdr + 72);
    u32 nEnt = rd32(hdr + 80), entSize = rd32(hdr + 84);
    if (nEnt != GPT_ENTRIES || entSize != GPT_ENTRY) { fail("GPT флешки не того вида"); return false; }
    if (!blk::readDev(src, entLba, ent, GPT_ENTRY_SECTORS)) { fail("не прочитались разделы флешки"); return false; }

    u64 last = dstSectors - 1;
    u64 lastUsable = last - GPT_ENTRY_SECTORS - 1;
    l.dataFirst = (l.copyEnd + ALIGN - 1) / ALIGN * ALIGN;
    l.dataLast = lastUsable / ALIGN * ALIGN - 1;
    if (l.dataLast <= l.dataFirst || l.dataLast - l.dataFirst + 1 < MIN_DATA_SECTORS) { fail("диск слишком маленький"); return false; }

    // Записи: свои GUID каждому разделу, раздел данных - на остаток диска.
    for (u32 i = 0; i < GPT_ENTRIES; ++i) {
        u8* e = ent + i * GPT_ENTRY;
        bool used = false;
        for (int k = 0; k < 16; ++k) used = used || e[k];
        if (i == DATA_INDEX - 1) {
            memset(e, 0, GPT_ENTRY);
            memcpy(e, BASIC_DATA, 16);
            newGuid(e + 16);
            wr64(e + 32, l.dataFirst);
            wr64(e + 40, l.dataLast);
            static const u16 NAME[] = { 0x0414, 0x0430, 0x043D, 0x043D, 0x044B, 0x0435 };   // "Данные" в UTF-16
            for (int k = 0; k < 6; ++k) { e[56 + k * 2] = (u8)NAME[k]; e[57 + k * 2] = (u8)(NAME[k] >> 8); }
            continue;
        }
        if (used) newGuid(e + 16);
    }
    u32 entCrc = deflate::crc32(ent, GPT_ENTRIES * GPT_ENTRY);

    auto header = [&](u64 my, u64 alt, u64 entriesAt) {
        wr64(hdr + 24, my);
        wr64(hdr + 32, alt);
        wr64(hdr + 40, 34);
        wr64(hdr + 48, lastUsable);
        wr64(hdr + 72, entriesAt);
        wr32(hdr + 88, entCrc);
        wr32(hdr + 16, 0);
        wr32(hdr + 16, deflate::crc32(hdr, rd32(hdr + 12)));
    };
    newGuid(hdr + 56);
    // Запасная копия в конце диска, потом основная: оборвётся - основная ещё старая.
    if (!blk::writeDev(dst, last - GPT_ENTRY_SECTORS, ent, GPT_ENTRY_SECTORS)) { fail("не записалась запасная GPT"); return false; }
    header(last, 1, last - GPT_ENTRY_SECTORS);
    if (!blk::writeDev(dst, last, hdr, 1)) { fail("не записалась запасная GPT"); return false; }
    if (!blk::writeDev(dst, 2, ent, GPT_ENTRY_SECTORS)) { fail("не записалась GPT"); return false; }
    header(1, last, 2);
    if (!blk::writeDev(dst, 1, hdr, 1)) { fail("не записалась GPT"); return false; }

    // Защитный MBR: код Limine остаётся, размер раздела 0xEE - по диску.
    u8* mbr = buf;
    if (!blk::readDev(dst, 0, mbr, 1)) { fail("не прочитался MBR"); return false; }
    for (int i = 0; i < 4; ++i) {
        u8* pe = mbr + 446 + i * 16;
        if (pe[4] != 0xEE) continue;
        u64 size = dstSectors - 1;
        wr32(pe + 12, size > 0xFFFFFFFFull ? 0xFFFFFFFFu : (u32)size);
    }
    if (!blk::writeDev(dst, 0, mbr, 1)) { fail("не записался MBR"); return false; }
    return true;
}

struct DataCtx { int dev; u64 base; };
bool dataWrite(void* ctx, u64 lba, const void* buf, u32 count) {
    auto* c = static_cast<DataCtx*>(ctx);
    return blk::writeDev(c->dev, c->base + lba, buf, count);
}

int g_src = -1, g_dst = -1;
void run();

// Поток на каждую установку; потоки у нас не завершаются, после работы он спит.
[[noreturn]] void thread() {
    run();
    for (;;) sched::nap(3600 * 1000);
}

void run() {
    // Разделы внутренних дисков система открывает сама, перед стиранием их надо закрыть.
    // Здесь, а не в start(): дописать хвосты на медленную флешку может занять секунды.
    g_stage = "Закрываю разделы";
    for (int i = 0; i < mount::count(); ++i)
        if (const mount::Mounted* m = mount::at(i); m && m->dev == g_dst) mount::eject(i);
    Layout l;
    if (!sourceLayout(g_src, l)) return;
    u64 dstSectors = blk::info(g_dst).sectors;
    g_total = l.copyEnd * SECTOR;
    g_done = 0;
    u8* buf = static_cast<u8*>(heap::kmalloc(COPY_SECTORS * SECTOR));
    if (!buf) { fail("нет памяти"); return; }
    klog::f("установка: с диска %d на диск %d, копирую %llu МБ\n", g_src, g_dst, (unsigned long long)(l.copyEnd >> 11));
    bool ok = copyRange(g_src, g_dst, l.copyEnd, buf) && wipeSnapshot(g_dst, l, buf) && writeGpt(g_src, g_dst, dstSectors, l, buf);
    if (ok) {
        g_stage = "Готовлю раздел данных";
        mkexfat::Params p;
        p.sectors = l.dataLast - l.dataFirst + 1;
        p.partitionOffset = l.dataFirst;
        DataCtx c{ g_dst, l.dataFirst };
        if (!mkexfat::format(p, dataWrite, &c)) { fail("не создался раздел данных"); ok = false; }
    }
    heap::kfree(buf);
    if (!ok) return;
    klog::f("установка: готово, данные %llu МБ\n", (unsigned long long)((l.dataLast - l.dataFirst + 1) >> 11));
    g_stage = "Готово";
    g_state = ST_DONE;
}
}

int sourceDev() { return blk::systemDev(); }

const char* refuse(int dst) {
    int src = sourceDev();
    if (src < 0) return "непонятно, с какого диска загрузились";
    if (dst == src) return "это диск, с которого загрузились";
    blk::Info inf = blk::info(dst);
    if (!inf.present) return "диска нет";
    if (inf.sectors < 8ull << 21) return "меньше 8 ГБ";
    if (inf.kind == blk::K_LOOP) return "это образ, а не диск";
    if (inf.native) return "секторы по 4 КБ, с такого диска система не загрузится";
    return nullptr;
}

bool start(int dst) {
    if (g_state == ST_RUNNING) return false;
    if (const char* why = refuse(dst)) { fail(why); return false; }
    g_src = sourceDev();
    g_dst = dst;
    g_error[0] = 0;
    g_done = g_total = 0;
    g_state = ST_RUNNING;
    int t = sched::create(thread, 64 * 1024);
    if (t < 0) { fail("не создался поток"); return false; }
    sched::setName(t, "Ыустановка");
    return true;
}

bool runningLive() {
    int src = sourceDev();
    return src >= 0 && blk::info(src).kind == blk::K_USB;
}

int firstTarget() {
    for (int d = 0; d < blk::MAX_DEV; ++d)
        if (blk::info(d).present && !refuse(d)) return d;
    return -1;
}

State state() { return g_state; }
const char* stage() { return g_stage; }
const char* error() { return g_error; }
u64 doneBytes() { return g_done; }
u64 totalBytes() { return g_total; }
}
