// ЫвакОС - разбор таблиц разделов (см. part.hpp).
#include "part.hpp"
#include "vol.hpp"
#include "../drivers/blk.hpp"
#include "../lib/string.h"

namespace yvak::part {
using namespace yvak;

namespace {
inline u32 rd32(const u8* p) { return p[0] | ((u32)p[1] << 8) | ((u32)p[2] << 16) | ((u32)p[3] << 24); }
inline u64 rd64(const u8* p) { return rd32(p) | ((u64)rd32(p + 4) << 32); }

const char* g_table[blk::MAX_DEV];

bool isVbr(const u8* s) {
    if (!memcmp(s + 3, "EXFAT   ", 8) || !memcmp(s + 3, "NTFS    ", 8)) return true;
    if ((s[0] == 0xEB || s[0] == 0xE9) && (!memcmp(s + 54, "FAT", 3) || !memcmp(s + 82, "FAT", 3))) return true;
    return false;
}

void add(Part* out, int& n, int max, int dev, int idx, u64 first, u64 count, bool esp, const char* name) {
    if (n >= max || !count) return;
    Part& p = out[n++];
    p.dev = dev; p.index = idx; p.first = first; p.count = count; p.esp = esp;
    p.fs = vol::detect(dev, first, count);
    int k = 0;
    if (name) for (; name[k] && k < 39; ++k) p.name[k] = name[k];
    p.name[k] = 0;
    p.yvak = !strcmp(p.name, "YVAK") || p.fs == vol::FS_YVAK;
    if (p.yvak) p.fs = vol::FS_YVAK;
}
}

const char* tableName(int dev) { return dev >= 0 && dev < blk::MAX_DEV && g_table[dev] ? g_table[dev] : "нет"; }

int scan(int dev, Part* out, int max) {
    blk::Info inf = blk::info(dev);
    if (!inf.present) return 0;
    u8 s[512];
    if (!blk::readDev(dev, 0, s, 1)) return 0;
    int n = 0;
    g_table[dev] = "без таблицы";

    if (isVbr(s)) { add(out, n, max, dev, 0, 0, inf.sectors, false, nullptr); return n; }
    // Файловая система на весь диск: образы .iso, флешки и карты без разметки. У
    // загрузочного образа рядом лежит ещё и таблица, поэтому разбор на этом не кончается.
    int whole = vol::detect(dev, 0, inf.sectors);
    if (vol::readable(whole)) add(out, n, max, dev, 0, 0, inf.sectors, false, nullptr);
    if (n && whole != vol::FS_ISO) return n;
    if (s[510] != 0x55 || s[511] != 0xAA) return n;

    bool gpt = false;
    for (int i = 0; i < 4; ++i) if (s[446 + i * 16 + 4] == 0xEE) gpt = true;
    if (gpt) {
        u8 h[512];
        if (blk::readDev(dev, 1, h, 1) && !memcmp(h, "EFI PART", 8)) {
            g_table[dev] = "GPT";
            u64 lba = rd64(h + 72);
            u32 num = rd32(h + 80), esz = rd32(h + 84);
            if (esz >= 128 && esz <= 512 && num <= 256) {
                u32 per = 512 / esz;
                u8 sec[512];
                for (u32 i = 0; i < num; ++i) {
                    if (i % per == 0 && !blk::readDev(dev, lba + i / per, sec, 1)) break;
                    const u8* e = sec + (i % per) * esz;
                    bool empty = true;
                    for (int k = 0; k < 16; ++k) if (e[k]) { empty = false; break; }
                    if (empty) continue;

                    static const u8 ESP[16] = { 0x28,0x73,0x2A,0xC1,0x1F,0xF8,0xD2,0x11,0xBA,0x4B,0x00,0xA0,0xC9,0x3E,0xC9,0x3B };
                    bool esp = !memcmp(e, ESP, 16);
                    char nm[40]; int k = 0;
                    for (int c = 0; c < 36 && k < 38; ++c) {
                        u16 ch = (u16)(e[56 + c * 2] | (e[57 + c * 2] << 8));
                        if (!ch) break;
                        // Имя в GPT хранится в UTF-16; переводим в UTF-8, иначе
                        // русские метки вроде "ЫВАК" читаются как вопросы.
                        if (ch < 0x80) nm[k++] = (char)ch;
                        else if (ch < 0x800) {
                            if (k + 2 > 38) break;
                            nm[k++] = (char)(0xC0 | (ch >> 6));
                            nm[k++] = (char)(0x80 | (ch & 0x3F));
                        } else {
                            if (k + 3 > 38) break;
                            nm[k++] = (char)(0xE0 | (ch >> 12));
                            nm[k++] = (char)(0x80 | ((ch >> 6) & 0x3F));
                            nm[k++] = (char)(0x80 | (ch & 0x3F));
                        }
                    }
                    nm[k] = 0;
                    u64 f = rd64(e + 32), l = rd64(e + 40);
                    if (l >= f) add(out, n, max, dev, (int)i + 1, f, l - f + 1, esp, nm);
                }
                return n;
            }
        }
    }
    g_table[dev] = "MBR";
    for (int i = 0; i < 4; ++i) {
        const u8* e = s + 446 + i * 16;
        u8 type = e[4];
        u64 f = rd32(e + 8), c = rd32(e + 12);
        if (!type || !c) continue;
        if (type == 0x05 || type == 0x0F || type == 0x85) {
            u64 ext = f, cur = f;
            int idx = 5;
            for (int guard = 0; guard < 64; ++guard) {
                u8 eb[512];
                if (!blk::readDev(dev, cur, eb, 1) || eb[510] != 0x55 || eb[511] != 0xAA) break;
                const u8* l1 = eb + 446, *l2 = eb + 462;
                if (l1[4] && rd32(l1 + 12)) add(out, n, max, dev, idx++, cur + rd32(l1 + 8), rd32(l1 + 12), false, nullptr);
                if (!l2[4] || !rd32(l2 + 12)) break;
                cur = ext + rd32(l2 + 8);
            }
            continue;
        }
        if (whole == vol::FS_ISO && !f) continue;              // сам образ, уже есть в списке
        add(out, n, max, dev, i + 1, f, c, type == 0xEF, nullptr);
    }
    return n;
}
}
