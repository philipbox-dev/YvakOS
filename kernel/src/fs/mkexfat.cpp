// ЫвакОС - создание exFAT (см. mkexfat.hpp). Раскладка по спецификации Microsoft:
//   сектора 0-11   загрузочная область (загрузочный, 8 расширенных, OEM, резерв, сумма)
//   сектора 12-23  её копия
//   FatOffset      таблица FAT (одна)
//   ClusterHeap    кластер 2: карта занятости, дальше таблица регистра, дальше корень
#include "mkexfat.hpp"

namespace yvak::mkexfat {
namespace {
constexpr u32 SECTOR = 512;
constexpr u32 BOOT_REGION = 12;
constexpr u32 FAT_OFFSET = 2048;          // 1 МБ: выравнивание для SSD и флешек
constexpr u32 FAT_EOC = 0xFFFFFFFF, FAT_MEDIA = 0xFFFFFFF8;
constexpr u32 FIRST_CLUSTER = 2;
constexpr u32 CHUNK_SECTORS = 128;        // по 64 КБ за запись

void put16(u8* p, u16 v) { p[0] = (u8)v; p[1] = (u8)(v >> 8); }
void put32(u8* p, u32 v) { for (int i = 0; i < 4; ++i) p[i] = (u8)(v >> (i * 8)); }
void put64(u8* p, u64 v) { for (int i = 0; i < 8; ++i) p[i] = (u8)(v >> (i * 8)); }
void zero(u8* p, u32 n) { for (u32 i = 0; i < n; ++i) p[i] = 0; }

// Таблица регистра в сжатом виде: 0xFFFF и число - столько знаков подряд остаются собой.
// Меняются только a-z на A-Z; остальное как есть (кириллицу драйверы сравнивают сами).
constexpr u16 UPCASE[] = { 0xFFFF, 0x0061,
    'A','B','C','D','E','F','G','H','I','J','K','L','M','N','O','P','Q','R','S','T','U','V','W','X','Y','Z',
    0xFFFF, (u16)(0x10000 - 0x7B) };
constexpr u32 UPCASE_BYTES = sizeof(UPCASE);

u32 upcaseChecksum() {
    u32 c = 0;
    for (u32 i = 0; i < UPCASE_BYTES; ++i) {
        u8 b = (u8)(UPCASE[i / 2] >> ((i & 1) * 8));
        c = ((c & 1) ? 0x80000000u : 0) + (c >> 1) + b;
    }
    return c;
}

bool same(const char* a, const char* b) { while (*a && *a == *b) { ++a; ++b; } return *a == *b; }

struct Layout {
    u32 spc, shift;              // секторов в кластере и его степень двойки
    u32 fatLength, heapOffset, clusterCount;
    u32 bitmapClusters, upcaseClusters;
    u32 bitmapCluster, upcaseCluster, rootCluster;
    u32 dirCluster[MAX_SEEDS], seedCluster[MAX_SEEDS];     // идут подряд сразу за корнем
    u32 end;                                               // первый свободный кластер
    u64 bitmapBytes;
};

bool plan(const Params& p, Layout& l) {
    l.spc = clusterSectors(p.sectors);
    l.shift = 0;
    while ((1u << l.shift) < l.spc) ++l.shift;
    if (p.sectors < FAT_OFFSET + 64 * l.spc) return false;
    // Длина FAT зависит от числа кластеров и наоборот: два прохода хватает с запасом.
    u64 clusters = (p.sectors - FAT_OFFSET) / l.spc;
    for (int pass = 0; pass < 3; ++pass) {
        u64 fatBytes = (clusters + 2) * 4;
        l.fatLength = (u32)((fatBytes + SECTOR - 1) / SECTOR);
        u64 heap = FAT_OFFSET + l.fatLength;
        heap = (heap + l.spc - 1) / l.spc * l.spc;
        if (heap >= p.sectors) return false;
        l.heapOffset = (u32)heap;
        clusters = (p.sectors - heap) / l.spc;
    }
    if (clusters > 0xFFFFFFF5u) return false;
    l.clusterCount = (u32)clusters;
    u32 clusterBytes = l.spc * SECTOR;
    l.bitmapBytes = (l.clusterCount + 7) / 8;
    l.bitmapClusters = (u32)((l.bitmapBytes + clusterBytes - 1) / clusterBytes);
    l.upcaseClusters = (UPCASE_BYTES + clusterBytes - 1) / clusterBytes;
    l.bitmapCluster = FIRST_CLUSTER;
    l.upcaseCluster = l.bitmapCluster + l.bitmapClusters;
    l.rootCluster = l.upcaseCluster + l.upcaseClusters;
    if (p.nseeds < 0 || p.nseeds > MAX_SEEDS) return false;
    u64 next = (u64)l.rootCluster + 1;
    for (int i = 0; i < p.nseeds; ++i) {
        const Seed& s = p.seeds[i];
        l.dirCluster[i] = 0;
        for (int k = 0; s.dir && k < i; ++k) if (p.seeds[k].dir && same(p.seeds[k].dir, s.dir)) l.dirCluster[i] = l.dirCluster[k];
        if (s.dir && !l.dirCluster[i]) l.dirCluster[i] = (u32)next++;
        if (s.size / clusterBytes > l.clusterCount) return false;
        l.seedCluster[i] = s.size ? (u32)next : 0;
        next += (s.size + clusterBytes - 1) / clusterBytes;
        if (next > (u64)FIRST_CLUSTER + l.clusterCount) return false;
    }
    l.end = (u32)next;
    return true;
}

u64 clusterLba(const Layout& l, u32 cluster) { return l.heapOffset + (u64)(cluster - FIRST_CLUSTER) * l.spc; }

void bootSector(u8* s, const Params& p, const Layout& l) {
    zero(s, SECTOR);
    s[0] = 0xEB; s[1] = 0x76; s[2] = 0x90;
    const char* name = "EXFAT   ";
    for (int i = 0; i < 8; ++i) s[3 + i] = (u8)name[i];
    put64(s + 64, p.partitionOffset);
    put64(s + 72, p.sectors);
    put32(s + 80, FAT_OFFSET);
    put32(s + 84, l.fatLength);
    put32(s + 88, l.heapOffset);
    put32(s + 92, l.clusterCount);
    put32(s + 96, l.rootCluster);
    put32(s + 100, p.serial);
    put16(s + 104, 0x0100);
    s[108] = 9;
    s[109] = (u8)l.shift;
    s[110] = 1;
    s[111] = 0x80;
    s[112] = 0;
    for (u32 i = 120; i < 510; ++i) s[i] = 0xF4;   // hlt: с раздела данных не грузятся
    s[510] = 0x55; s[511] = 0xAA;
}

// Сумма загрузочной области: все байты секторов 0-10, кроме VolumeFlags и PercentInUse.
u32 bootChecksum(const u8* region) {
    u32 c = 0;
    for (u32 i = 0; i < 11 * SECTOR; ++i) {
        if (i == 106 || i == 107 || i == 112) continue;
        c = ((c & 1) ? 0x80000000u : 0) + (c >> 1) + region[i];
    }
    return c;
}

bool writeZeros(WriteFn w, void* ctx, u64 lba, u64 count, u8* buf) {
    zero(buf, CHUNK_SECTORS * SECTOR);
    while (count) {
        u32 n = count < CHUNK_SECTORS ? (u32)count : CHUNK_SECTORS;
        if (!w(ctx, lba, buf, n)) return false;
        lba += n; count -= n;
    }
    return true;
}

// Цепочка в FAT от first длиной n кластеров. Пишется кусками по сектору FAT.
bool writeFat(WriteFn w, void* ctx, const Layout& l, u8* buf) {
    u32 used = l.rootCluster + 1;                         // всё до корня включительно
    u32 entries = used;
    u32 sectors = (entries * 4 + SECTOR - 1) / SECTOR;
    for (u32 sec = 0; sec < sectors; ++sec) {
        zero(buf, SECTOR);
        for (u32 k = 0; k < SECTOR / 4; ++k) {
            u32 e = sec * (SECTOR / 4) + k;
            if (e >= entries) break;
            u32 v = 0;
            if (e == 0) v = FAT_MEDIA;
            else if (e == 1) v = FAT_EOC;
            else {
                u32 endBitmap = l.bitmapCluster + l.bitmapClusters - 1;
                u32 endUpcase = l.upcaseCluster + l.upcaseClusters - 1;
                v = (e == endBitmap || e == endUpcase || e == l.rootCluster) ? FAT_EOC : e + 1;
            }
            put32(buf + k * 4, v);
        }
        if (!w(ctx, FAT_OFFSET + sec, buf, 1)) return false;
    }
    return true;
}

bool writeBitmap(WriteFn w, void* ctx, const Layout& l, u8* buf) {
    u32 used = l.end - FIRST_CLUSTER;                     // занятые кластеры с начала кучи
    u64 bytes = (u64)l.bitmapClusters * l.spc * SECTOR;
    u64 lba = clusterLba(l, l.bitmapCluster);
    for (u64 off = 0; off < bytes; off += SECTOR) {
        zero(buf, SECTOR);
        for (u32 i = 0; i < SECTOR; ++i) {
            u64 bit0 = (off + i) * 8;
            for (u32 b = 0; b < 8; ++b) if (bit0 + b < used) buf[i] |= (u8)(1u << b);
        }
        if (!w(ctx, lba + off / SECTOR, buf, 1)) return false;
    }
    return true;
}

bool writeUpcase(WriteFn w, void* ctx, const Layout& l, u8* buf) {
    u64 lba = clusterLba(l, l.upcaseCluster);
    if (!writeZeros(w, ctx, lba, (u64)l.upcaseClusters * l.spc, buf)) return false;
    zero(buf, SECTOR);
    for (u32 i = 0; i < UPCASE_BYTES / 2; ++i) put16(buf + i * 2, UPCASE[i]);
    return w(ctx, lba, buf, 1);
}

// Набор записей об одном файле или папке: 0x85, 0xC0 и имя по 15 знаков в 0xC1. Возвращает длину.
u32 entrySet(u8* e, const char* name, bool dir, u32 cluster, u64 size) {
    constexpr u32 DAY = (46u << 9 | 12u << 5 | 29u) << 16;   // 29.12.2026
    u32 len = 0;
    while (name[len]) ++len;
    u32 names = (len + 14) / 15, total = (2 + names) * 32;
    zero(e, total);
    e[0] = 0x85; e[1] = (u8)(1 + names);
    put16(e + 4, dir ? 0x10 : 0x20);
    for (int k = 0; k < 3; ++k) put32(e + 8 + k * 4, DAY);
    u8* s = e + 32;
    s[0] = 0xC0; s[1] = size ? 3 : 1;                        // место есть, цепочки в FAT нет: лежит подряд
    s[3] = (u8)len;
    u16 hash = 0;
    for (u32 i = 0; i < len; ++i) {
        u8 c = (u8)name[i], up = c >= 'a' && c <= 'z' ? (u8)(c - 32) : c;
        hash = (u16)((hash << 15 | hash >> 1) + up);
        hash = (u16)(hash << 15 | hash >> 1);              // старший байт UTF-16 всегда ноль
        put16(e + 64 + i / 15 * 32 + 2 + i % 15 * 2, c);
    }
    for (u32 i = 0; i < names; ++i) e[64 + i * 32] = 0xC1;
    put16(s + 4, hash);
    put64(s + 8, size); put32(s + 20, cluster); put64(s + 24, size);
    u16 sum = 0;
    for (u32 i = 0; i < total; ++i) if (i != 2 && i != 3) sum = (u16)((sum << 15 | sum >> 1) + e[i]);
    put16(e + 2, sum);
    return total;
}

// Содержимое файлов и их папок. Записи в корне делает writeRoot.
bool writeSeeds(WriteFn w, void* ctx, const Params& p, const Layout& l, u8* buf) {
    for (int i = 0; i < p.nseeds; ++i) {
        const Seed& s = p.seeds[i];
        u64 lba = l.seedCluster[i] ? clusterLba(l, l.seedCluster[i]) : 0;
        for (u64 off = 0; off < s.size; off += CHUNK_SECTORS * SECTOR) {
            u32 n = s.size - off < CHUNK_SECTORS * SECTOR ? (u32)(s.size - off) : CHUNK_SECTORS * SECTOR;
            u32 sectors = (n + SECTOR - 1) / SECTOR;
            if (!s.read(s.ctx, off, buf, n)) return false;
            zero(buf + n, sectors * SECTOR - n);
            if (!w(ctx, lba + off / SECTOR, buf, sectors)) return false;
        }
        bool first = s.dir;
        for (int k = 0; k < i; ++k) if (l.dirCluster[k] == l.dirCluster[i]) first = false;
        if (!first) continue;
        if (!writeZeros(w, ctx, clusterLba(l, l.dirCluster[i]), l.spc, buf)) return false;
        zero(buf, 2 * SECTOR);
        u32 at = 0;
        for (int k = i; k < p.nseeds; ++k)
            if (l.dirCluster[k] == l.dirCluster[i]) at += entrySet(buf + at, p.seeds[k].name, false, l.seedCluster[k], p.seeds[k].size);
        if (!w(ctx, clusterLba(l, l.dirCluster[i]), buf, 2)) return false;
    }
    return true;
}

bool writeRoot(WriteFn w, void* ctx, const Params& p, const Layout& l, u8* buf) {
    u64 lba = clusterLba(l, l.rootCluster);
    if (!writeZeros(w, ctx, lba, l.spc, buf)) return false;
    zero(buf, 4 * SECTOR);
    u8* e = buf;
    e[0] = 0x83;                                           // метка тома
    int n = 0;
    while (p.label && p.label[n] && n < 11) { put16(e + 2 + n * 2, (u8)p.label[n]); ++n; }
    e[1] = (u8)n;
    e += 32;
    e[0] = 0x81;                                           // карта занятости
    put32(e + 20, l.bitmapCluster);
    put64(e + 24, l.bitmapBytes);
    e += 32;
    e[0] = 0x82;                                           // таблица регистра
    put32(e + 4, upcaseChecksum());
    put32(e + 20, l.upcaseCluster);
    put64(e + 24, UPCASE_BYTES);
    e += 32;
    for (int i = 0; i < p.nseeds; ++i) {
        const Seed& s = p.seeds[i];
        bool seen = false;
        for (int k = 0; s.dir && k < i; ++k) if (l.dirCluster[k] == l.dirCluster[i]) seen = true;
        if (!s.dir) e += entrySet(e, s.name, false, l.seedCluster[i], s.size);
        else if (!seen) e += entrySet(e, s.dir, true, l.dirCluster[i], (u64)l.spc * SECTOR);
    }
    return w(ctx, lba, buf, 4);
}
}

u32 clusterSectors(u64 sectors) {
    constexpr u64 MB = 2048;                               // секторов в мегабайте
    if (sectors <= 256 * MB) return 8;                     // 4 КБ
    if (sectors <= 32 * 1024 * MB) return 64;              // 32 КБ
    return 256;                                            // 128 КБ
}

u64 seedLba(const Params& p, int i) {
    Layout l;
    if (!plan(p, l) || i < 0 || i >= p.nseeds || !l.seedCluster[i]) return 0;
    return clusterLba(l, l.seedCluster[i]);
}

bool format(const Params& p, WriteFn write, void* ctx) {
    Layout l;
    if (!plan(p, l)) return false;
    static u8 buf[CHUNK_SECTORS * SECTOR];
    static u8 region[BOOT_REGION * SECTOR];
    // Загрузочная область: сектор, восемь расширенных (с подписью в конце), OEM, резерв, сумма.
    zero(region, sizeof region);
    bootSector(region, p, l);
    for (u32 i = 1; i <= 8; ++i) { u8* s = region + i * SECTOR; s[510] = 0x55; s[511] = 0xAA; }
    u32 sum = bootChecksum(region);
    for (u32 i = 0; i < SECTOR / 4; ++i) put32(region + 11 * SECTOR + i * 4, sum);
    // Сначала FAT и куча, загрузочный сектор последним: оборвётся посреди - тома просто нет.
    if (!writeZeros(write, ctx, FAT_OFFSET, l.fatLength, buf)) return false;
    if (!writeFat(write, ctx, l, buf)) return false;
    if (!writeBitmap(write, ctx, l, buf)) return false;
    if (!writeUpcase(write, ctx, l, buf)) return false;
    if (!writeSeeds(write, ctx, p, l, buf)) return false;
    if (!writeRoot(write, ctx, p, l, buf)) return false;
    if (!writeZeros(write, ctx, BOOT_REGION * 2, FAT_OFFSET - BOOT_REGION * 2, buf)) return false;
    if (!write(ctx, BOOT_REGION, region, BOOT_REGION)) return false;
    return write(ctx, 0, region, BOOT_REGION);
}
}
