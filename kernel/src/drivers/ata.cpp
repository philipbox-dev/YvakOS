// ЫвакОС - реализация ATA PIO (LBA28, первичный канал, ведущий диск).
#include "ata.hpp"
#include "../io.h"

namespace yvak::ata {

using namespace yvak::io;

namespace {

constexpr u16 DATA = 0x1F0, SECCNT = 0x1F2;
constexpr u16 LBA0 = 0x1F3, LBA1 = 0x1F4, LBA2 = 0x1F5, DRIVE = 0x1F6;
constexpr u16 STATUS = 0x1F7, COMMAND = 0x1F7, CTRL = 0x3F6;

constexpr u8 ST_BSY = 0x80, ST_DRQ = 0x08, ST_ERR = 0x01;

bool g_present = false;

void delay400() { for (int i = 0; i < 4; ++i) inb(CTRL); }

bool waitReady() {
    for (int i = 0; i < 1000000; ++i) {
        u8 s = inb(STATUS);
        if (s & ST_ERR) return false;
        if (!(s & ST_BSY) && (s & ST_DRQ)) return true;
    }
    return false;
}

bool waitNotBusy() {
    for (int i = 0; i < 1000000; ++i)
        if (!(inb(STATUS) & ST_BSY)) return true;
    return false;
}

void selectLba(u32 lba) {
    outb(DRIVE, 0xE0 | ((lba >> 24) & 0x0F));   // ведущий, режим LBA
    delay400();
    outb(SECCNT, 1);
    outb(LBA0, lba & 0xFF);
    outb(LBA1, (lba >> 8) & 0xFF);
    outb(LBA2, (lba >> 16) & 0xFF);
}

} // namespace

bool init() {
    outb(DRIVE, 0xA0);                  // выбрать ведущий
    delay400();
    outb(SECCNT, 0); outb(LBA0, 0); outb(LBA1, 0); outb(LBA2, 0);
    outb(COMMAND, 0xEC);                // IDENTIFY
    delay400();
    u8 st = inb(STATUS);
    if (st == 0 || st == 0xFF) { g_present = false; return false; }   // нет диска
    if (!waitNotBusy()) { g_present = false; return false; }
    // дождаться DRQ или ошибки
    for (int i = 0; i < 1000000; ++i) {
        st = inb(STATUS);
        if (st & ST_ERR) { g_present = false; return false; }
        if (st & ST_DRQ) break;
    }
    for (int i = 0; i < 256; ++i) (void)inw(DATA);   // прочитать блок IDENTIFY
    g_present = true;
    return true;
}

bool present() { return g_present; }

bool readSector(u32 lba, void* buf) {
    if (!g_present) return false;
    selectLba(lba);
    outb(COMMAND, 0x20);                // READ SECTORS
    if (!waitReady()) return false;
    u16* w = static_cast<u16*>(buf);
    for (int i = 0; i < 256; ++i) w[i] = inw(DATA);
    return true;
}

bool writeSector(u32 lba, const void* buf) {
    if (!g_present) return false;
    selectLba(lba);
    outb(COMMAND, 0x30);                // WRITE SECTORS
    if (!waitReady()) return false;
    const u16* w = static_cast<const u16*>(buf);
    for (int i = 0; i < 256; ++i) outw(DATA, w[i]);
    outb(COMMAND, 0xE7);                // FLUSH CACHE
    waitNotBusy();
    return true;
}

} // namespace yvak::ata
