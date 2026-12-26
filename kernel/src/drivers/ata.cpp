// ЫвакОС - реализация ATA PIO (первичный канал, ведущий диск, LBA28 и LBA48).
//
// Старые ноутбуки (Dell M4800, M6800) в режиме "IDE" в BIOS отдают диск только
// так. Раньше читали по сектору на команду и по слову за раз: 200 КБ/с, таблицы
// корня Linux грузились 11 секунд. Теперь до 256 секторов одной командой и
// rep insw / rep outsw целым сектором.
#include "ata.hpp"
#include "../io.h"

namespace yvak::ata {
using namespace yvak::io;

namespace {
constexpr u16 DATA = 0x1F0, SECCNT = 0x1F2;
constexpr u16 LBA0 = 0x1F3, LBA1 = 0x1F4, LBA2 = 0x1F5, DRIVE = 0x1F6;
constexpr u16 STATUS = 0x1F7, COMMAND = 0x1F7, CTRL = 0x3F6;

constexpr u8 ST_BSY = 0x80, ST_DRQ = 0x08, ST_ERR = 0x01, ST_DF = 0x20;
constexpr u8 CMD_READ = 0x20, CMD_READ_EXT = 0x24, CMD_WRITE = 0x30, CMD_WRITE_EXT = 0x34;
constexpr u8 CMD_FLUSH = 0xE7, CMD_FLUSH_EXT = 0xEA, CMD_IDENTIFY = 0xEC;
constexpr u64 LBA28_LIMIT = 0x0FFFFFFF;
constexpr u32 MAX_PER_CMD = 256;   // счётчик 0 в LBA28 значит 256; в LBA48 держимся того же

bool g_present = false;
bool g_lba48 = false;
u64  g_sectors = 0;
char g_model[41] = {};

void delay400() { for (int i = 0; i < 4; ++i) inb(CTRL); }

bool waitReady() {
    for (int i = 0; i < 1000000; ++i) {
        u8 s = inb(STATUS);
        if (s & (ST_ERR | ST_DF)) return false;
        if (!(s & ST_BSY) && (s & ST_DRQ)) return true;
    }
    return false;
}

bool waitNotBusy() {
    for (int i = 0; i < 1000000; ++i)
        if (!(inb(STATUS) & ST_BSY)) return true;
    return false;
}

void insw(u16 port, void* buf, u32 words) {
    asm volatile("rep insw" : "+D"(buf), "+c"(words) : "d"(port) : "memory");
}
void outsw(u16 port, const void* buf, u32 words) {
    asm volatile("rep outsw" : "+S"(buf), "+c"(words) : "d"(port) : "memory");
}

// Адрес и число секторов. LBA48: сначала старшие байты, потом младшие.
bool issue(u64 lba, u32 count, bool write) {
    if (!waitNotBusy()) return false;
    bool ext = lba + count - 1 > LBA28_LIMIT;
    if (ext && !g_lba48) return false;
    if (ext) {
        outb(DRIVE, 0x40);
        delay400();
        outb(SECCNT, (u8)(count >> 8));
        outb(LBA0, (u8)(lba >> 24)); outb(LBA1, (u8)(lba >> 32)); outb(LBA2, (u8)(lba >> 40));
        outb(SECCNT, (u8)count);
        outb(LBA0, (u8)lba); outb(LBA1, (u8)(lba >> 8)); outb(LBA2, (u8)(lba >> 16));
        outb(COMMAND, write ? CMD_WRITE_EXT : CMD_READ_EXT);
    } else {
        outb(DRIVE, (u8)(0xE0 | ((lba >> 24) & 0x0F)));
        delay400();
        outb(SECCNT, (u8)(count == 256 ? 0 : count));
        outb(LBA0, (u8)lba); outb(LBA1, (u8)(lba >> 8)); outb(LBA2, (u8)(lba >> 16));
        outb(COMMAND, write ? CMD_WRITE : CMD_READ);
    }
    return true;
}
}

bool init() {
    outb(DRIVE, 0xA0);
    delay400();
    outb(SECCNT, 0); outb(LBA0, 0); outb(LBA1, 0); outb(LBA2, 0);
    outb(COMMAND, CMD_IDENTIFY);
    delay400();
    u8 st = inb(STATUS);
    if (st == 0 || st == 0xFF) { g_present = false; return false; }
    if (!waitNotBusy()) { g_present = false; return false; }

    for (int i = 0; i < 1000000; ++i) {
        st = inb(STATUS);
        if (st & ST_ERR) { g_present = false; return false; }
        if (st & ST_DRQ) break;
    }
    u16 w[256];
    insw(DATA, w, 256);
    g_sectors = (u64)w[60] | ((u64)w[61] << 16);
    // Слово 83, бит 10: диск понимает LBA48, тогда размер в словах 100-103.
    g_lba48 = (w[83] >> 10) & 1;
    if (g_lba48) {
        u64 big = (u64)w[100] | ((u64)w[101] << 16) | ((u64)w[102] << 32) | ((u64)w[103] << 48);
        if (big > g_sectors) g_sectors = big;
    }
    int k = 0;
    for (int i = 27; i <= 46; ++i) { g_model[k++] = (char)(w[i] >> 8); g_model[k++] = (char)(w[i] & 0xFF); }
    g_model[k] = 0;
    while (k && g_model[k - 1] == ' ') g_model[--k] = 0;
    g_present = true;
    return true;
}

bool present() { return g_present; }

bool readSectors(u64 lba, u32 count, void* buf) {
    if (!g_present) return false;
    u8* p = static_cast<u8*>(buf);
    while (count) {
        u32 n = count < MAX_PER_CMD ? count : MAX_PER_CMD;
        if (!issue(lba, n, false)) return false;
        for (u32 s = 0; s < n; ++s) {
            if (!waitReady()) return false;
            insw(DATA, p, 256);
            p += 512;
        }
        lba += n; count -= n;
    }
    return true;
}

bool writeSectors(u64 lba, u32 count, const void* buf) {
    if (!g_present) return false;
    const u8* p = static_cast<const u8*>(buf);
    while (count) {
        u32 n = count < MAX_PER_CMD ? count : MAX_PER_CMD;
        bool ext = lba + n - 1 > LBA28_LIMIT;
        if (!issue(lba, n, true)) return false;
        for (u32 s = 0; s < n; ++s) {
            if (!waitReady()) return false;
            outsw(DATA, p, 256);
            p += 512;
        }
        outb(COMMAND, ext ? CMD_FLUSH_EXT : CMD_FLUSH);
        if (!waitNotBusy()) return false;
        lba += n; count -= n;
    }
    return true;
}

bool readSector(u32 lba, void* buf) { return readSectors(lba, 1, buf); }
bool writeSector(u32 lba, const void* buf) { return writeSectors(lba, 1, buf); }

u64 sectors() { return g_sectors; }
const char* model() { return g_model; }
}
