// ЫвакОС - разбор GPT (см. gpt.hpp).
#include "gpt.hpp"
#include "../drivers/blk.hpp"
#include "../lib/string.h"

namespace yvak::gpt {

using yvak::u8;
using yvak::u16;
using yvak::u32;
using yvak::u64;

namespace {

// Заголовок GPT лежит в LBA 1. Нужные поля:
struct Header {
    u64 partEntryLba;      // LBA массива записей о разделах
    u32 numEntries;        // число записей
    u32 entrySize;         // размер одной записи (обычно 128)
    bool valid;
};

Header g_hdr = { 0, 0, 0, false };

u32 rdU32(const u8* p) { return p[0] | ((u32)p[1] << 8) | ((u32)p[2] << 16) | ((u32)p[3] << 24); }
u64 rdU64(const u8* p) { return (u64)rdU32(p) | ((u64)rdU32(p + 4) << 32); }

} // namespace

bool init() {
    g_hdr.valid = false;
    if (!blk::present()) return false;

    u8 sec[512];
    if (!blk::read(1, sec)) return false;   // LBA 1 - заголовок GPT

    // Сигнатура "EFI PART".
    static const char sig[8] = { 'E','F','I',' ','P','A','R','T' };
    if (memcmp(sec, sig, 8) != 0) return false;

    g_hdr.partEntryLba = rdU64(sec + 72);
    g_hdr.numEntries   = rdU32(sec + 80);
    g_hdr.entrySize    = rdU32(sec + 84);
    if (g_hdr.entrySize < 128 || g_hdr.entrySize > 512) return false;
    if (g_hdr.numEntries == 0 || g_hdr.numEntries > 256) return false;
    g_hdr.valid = true;
    return true;
}

Part findByName(const char* name) {
    Part none = { 0, 0, false };
    if (!g_hdr.valid) return none;

    const u32 esz = g_hdr.entrySize;
    const u32 perSector = 512 / esz;        // сколько записей в секторе
    if (perSector == 0) return none;

    u8 sec[512];
    u32 done = 0;
    for (u32 s = 0; done < g_hdr.numEntries; ++s) {
        if (!blk::read((u32)(g_hdr.partEntryLba + s), sec)) break;

        for (u32 i = 0; i < perSector && done < g_hdr.numEntries; ++i, ++done) {
            const u8* e = sec + i * esz;

            // Пустая запись - тип-GUID из нулей.
            bool empty = true;
            for (int k = 0; k < 16; ++k) if (e[k]) { empty = false; break; }
            if (empty) continue;

            // Имя раздела: 72 байта UTF-16LE со смещения 56. Сравниваем ASCII.
            const u8* nm = e + 56;
            bool match = true;
            for (int k = 0; name[k]; ++k) {
                if (nm[k * 2] != (u8)name[k] || nm[k * 2 + 1] != 0) { match = false; break; }
            }
            if (match) {
                Part p;
                p.firstLba = rdU64(e + 32);
                p.lastLba  = rdU64(e + 40);
                p.valid    = p.lastLba >= p.firstLba;
                return p;
            }
        }
    }
    return none;
}

} // namespace yvak::gpt
