// ЫвакОС - чтение FAT12/16/32 и exFAT (см. vol.hpp).
#include "vol.hpp"
#include "../drivers/blk.hpp"
#include "../drivers/rtc.hpp"
#include "../mem/heap.hpp"
#include "../lib/string.h"
#include "../lib/new.hpp"
#include "../lib/lock.hpp"

namespace yvak::vol {
using namespace yvak;

const char* fsName(int t) {
    switch (t) {
        case FS_FAT12: return "FAT12"; case FS_FAT16: return "FAT16"; case FS_FAT32: return "FAT32";
        case FS_EXFAT: return "exFAT"; case FS_NTFS: return "NTFS"; case FS_EXT: return "ext2/3/4";
        case FS_ISO: return "ISO 9660"; case FS_BTRFS: return "Btrfs"; case FS_XFS: return "XFS"; case FS_YVAK: return "ЫвакФС"; case FS_UNKNOWN: return "неизвестная"; case FS_NET: return "сетевая папка";
        default: return "пусто";
    }
}

namespace {
inline u16 rd16(const u8* p) { return (u16)(p[0] | (p[1] << 8)); }
inline u32 rd32(const u8* p) { return p[0] | ((u32)p[1] << 8) | ((u32)p[2] << 16) | ((u32)p[3] << 24); }
inline u64 rd64(const u8* p) { return rd32(p) | ((u64)rd32(p + 4) << 32); }

int putUtf8(char* o, u32 c) {
    if (c < 0x80) { o[0] = (char)c; return 1; }
    if (c < 0x800) { o[0] = (char)(0xC0 | (c >> 6)); o[1] = (char)(0x80 | (c & 63)); return 2; }
    if (c < 0x10000) { o[0] = (char)(0xE0 | (c >> 12)); o[1] = (char)(0x80 | ((c >> 6) & 63)); o[2] = (char)(0x80 | (c & 63)); return 3; }
    o[0] = (char)(0xF0 | (c >> 18)); o[1] = (char)(0x80 | ((c >> 12) & 63)); o[2] = (char)(0x80 | ((c >> 6) & 63)); o[3] = (char)(0x80 | (c & 63)); return 4;
}

void utf16ToUtf8(const u16* s, int n, char* out, int cap) {
    int k = 0;
    for (int i = 0; i < n && s[i]; ++i) {
        u32 c = s[i];
        if (c >= 0xD800 && c < 0xDC00 && i + 1 < n && s[i + 1] >= 0xDC00 && s[i + 1] < 0xE000) {
            c = 0x10000 + ((c - 0xD800) << 10) + (s[i + 1] - 0xDC00);
            ++i;
        }
        if (k + 4 >= cap) break;
        k += putUtf8(out + k, c);
    }
    out[k] = 0;
}

u32 cp866(u8 b) {
    if (b < 0x80) return b;
    if (b < 0xB0) return 0x410 + (b - 0x80);
    if (b >= 0xE0 && b < 0xF0) return 0x440 + (b - 0xE0);
    if (b == 0xF0) return 0x401;
    if (b == 0xF1) return 0x451;
    return '_';
}

constexpr u8 ZONE_VALID = 0x80;     // пояс заполнен, смещение 0

// На FAT лежит местное время, так пишут Windows и камеры. У exFAT рядом есть байт пояса:
// старший бит значит, что он заполнен, дальше четверти часа со знаком.
u32 localToEpoch(u32 t) { return t ? (u32)((i64)t - (i64)rtc::tzOffset() * 60) : 0; }
u32 zonedToEpoch(u32 t, u8 zone) {
    // Без пояса файлы писала сама ЫвакОС до 2.0, и там было время по Гринвичу.
    if (!t || !(zone & ZONE_VALID)) return t;
    int quarters = zone & 0x7F;
    if (quarters >= 64) quarters -= 128;
    return (u32)((i64)t - (i64)quarters * 15 * 60);
}

u32 dosTime(u16 date, u16 time) {
    if (!date) return 0;
    rtc::DateTime t{};
    t.year = 1980 + (date >> 9); t.month = (date >> 5) & 15; t.day = date & 31;
    t.hour = time >> 11; t.minute = (time >> 5) & 63; t.second = (time & 31) * 2;
    if (t.month < 1 || t.month > 12 || t.day < 1) return 0;
    if (t.year < 2000) return 0;
    return (u32)rtc::toEpoch(t);
}

struct Disk {
    int dev; u64 first, count;
    u32 writes = 0;                 // по нему кэш чтения узнаёт, что на диск писали
    bool read(u64 sec, void* buf, u32 n) {
        if (sec + n > count) return false;
        return blk::readDev(dev, first + sec, buf, n);
    }
    bool write(u64 sec, const void* buf, u32 n) {
        if (sec + n > count) return false;
        ++writes;
        return blk::writeDev(dev, first + sec, buf, n);
    }
};

inline void wr16(u8* p, u16 v) { p[0] = (u8)v; p[1] = (u8)(v >> 8); }
inline void wr32(u8* p, u32 v) { p[0] = (u8)v; p[1] = (u8)(v >> 8); p[2] = (u8)(v >> 16); p[3] = (u8)(v >> 24); }

int getUtf8(const char*& s) {
    u8 c = (u8)*s++;
    if (c < 0x80) return c;
    int n = c >= 0xF0 ? 3 : c >= 0xE0 ? 2 : c >= 0xC0 ? 1 : 0;
    u32 v = c & (0x3F >> n);
    for (int i = 0; i < n && (*s & 0xC0) == 0x80; ++i) v = (v << 6) | ((u8)*s++ & 0x3F);
    return (int)v;
}

int toUtf16(const char* s, u16* out, int cap) {
    int n = 0;
    while (*s && n < cap) {
        u32 c = (u32)getUtf8(s);
        if (c >= 0x10000) { if (n + 2 > cap) break; c -= 0x10000; out[n++] = (u16)(0xD800 + (c >> 10)); out[n++] = (u16)(0xDC00 + (c & 0x3FF)); }
        else out[n++] = (u16)c;
    }
    return n;
}

u32 fold(u32 c) {
    if (c >= 'a' && c <= 'z') return c - 32;
    if (c >= 0x430 && c <= 0x44F) return c - 32;
    if (c == 0x451) return 0x401;
    return c;
}

bool sameName(const char* a, const char* b) {
    while (*a && *b) if (fold((u32)getUtf8(a)) != fold((u32)getUtf8(b))) return false;
    return !*a && !*b;
}

u8 lfnSum(const u8* sn) {
    u8 sum = 0;
    for (int i = 0; i < 11; ++i) sum = (u8)(((sum & 1) << 7) + (sum >> 1) + sn[i]);
    return sum;
}

void dosNow(u16& date, u16& time, bool local) {
    rtc::DateTime t = local ? rtc::local() : rtc::fromEpoch(rtc::epoch());
    int y = t.year < 1980 ? 1980 : t.year;
    date = (u16)(((y - 1980) << 9) | (t.month << 5) | t.day);
    time = (u16)((t.hour << 11) | (t.minute << 5) | (t.second / 2));
}

// Повторный захват тем же потоком разрешён: копирование внутри одного тома читает его же.
struct RLock {
    static constexpr int YIELDS = 100;
    Lock l;
    volatile int owner = -1, waiting = 0;
    int depth = 0;
    void lock() {
        int me = sched::current();
        if (owner == me) { ++depth; return; }
        // Держат, пока отвечает диск: ждём во сне, а не крутясь на ядре.
        if (!l.tryLock()) {
            __atomic_add_fetch(&waiting, 1, __ATOMIC_RELAXED);
            for (int tries = 0; !l.tryLock(); ++tries) { if (tries < YIELDS) sched::yield(); else sched::nap(1); }
            __atomic_sub_fetch(&waiting, 1, __ATOMIC_RELAXED);
        }
        owner = me; depth = 1;
    }
    void unlock() { if (--depth == 0) { owner = -1; l.unlock(); } }
};

struct RGuard {
    RLock& r;
    explicit RGuard(RLock& x) : r(x) { r.lock(); }
    ~RGuard() { r.unlock(); }
};

// Последние кластеры, прочитанные ради куска. Разбор тегов и заголовков берёт по нескольку
// байт подряд, и каждый раз с флешки ехал кластер целиком, а это до 128 КБ.
struct ClusterCache {
    static constexpr int SLOTS = 4;            // читают вперемешку: плеер, поиск музыки, стол
    struct Slot { u8* data = nullptr; u64 sector = ~0ull; u32 used = 0; };
    Slot slot[SLOTS];
    u32 writes = 0, tick = 0;
    ~ClusterCache() { for (Slot& s : slot) if (s.data) heap::kfree(s.data); }
    const u8* get(Disk& d, u64 sec, u32 sectors) {
        if (writes != d.writes) { for (Slot& s : slot) s.sector = ~0ull; writes = d.writes; }
        Slot* old = &slot[0];
        for (Slot& s : slot) {
            if (s.sector == sec) { s.used = ++tick; return s.data; }
            if (s.used < old->used) old = &s;
        }
        if (!old->data && !(old->data = static_cast<u8*>(heap::kmalloc((u64)sectors * 512)))) return nullptr;
        old->sector = ~0ull;
        if (!d.read(sec, old->data, sectors)) return nullptr;
        old->sector = sec; old->used = ++tick;
        return old->data;
    }
};

// Большое чтение отпускает том между кусками, если его кто-то ждёт.
constexpr u64 READ_PIECE = 256u << 10;
template <class F> i64 readByPieces(RLock& lk, u64 off, void* buf, u64 len, F read) {
    u64 done = 0;
    do {
        const u64 want = len - done < READ_PIECE ? len - done : READ_PIECE;
        i64 n;
        { RGuard g(lk); n = read(off + done, static_cast<u8*>(buf) + done, want); }
        if (n < 0) return done ? (i64)done : -1;
        done += (u64)n;
        if ((u64)n < want) break;
        if (done < len && lk.waiting && lk.owner != sched::current()) sched::nap(1);
    } while (done < len);
    return (i64)done;
}

// Данные для записи: из памяти или по кускам через ReadFn.
struct Src {
    const u8* mem = nullptr;
    ReadFn fn = nullptr;
    void* ctx = nullptr;
    u8* buf = nullptr;
    u64 cap = 0;
    u64 runMax(u64 cb) const { if (mem) return 64; u64 r = cap / cb; return r ? (r > 64 ? 64 : r) : 1; }
    const u8* get(u64 off, u64 n) {
        if (mem) return mem + off;
        if (n > cap || !fn(ctx, off, buf, n)) return nullptr;
        return buf;
    }
};

class Fat : public Volume {
public:
    Disk d;
    u32 bps = 512;
    u32 spc512 = 1;
    u64 fatStart = 0;
    u64 fatSecs = 0;
    u32 nfats = 1;
    u64 rootStart = 0, rootSecs = 0;
    u64 dataStart = 0;
    u32 clusters = 0;
    u32 rootClus = 0;
    u32 fsinfoSec = 0;
    u32 fsinfoFree = 0xFFFFFFFF;
    u32 nextFree = 2;
    u64 freeCache = ~0ull;
    bool fsinfoDirty = false;
    RLock lk;
    ClusterCache recent;
    bool readsUnlocked() override { return true; }

    struct Block { u64 base; bool valid, dirty; u32 used; u8 data[4096]; };
    static constexpr int NBLK = 16;
    Block* cache = nullptr;
    u32 tick = 0;
    u8* clusBuf = nullptr;

    ~Fat() override {
        if (cache) heap::kfree(cache);
        if (clusBuf) heap::kfree(clusBuf);
    }

    bool init(u8* bs) {
        bps = rd16(bs + 11);
        u32 spc = bs[13];
        u32 rsvd = rd16(bs + 14), rootEnt = rd16(bs + 17);
        nfats = bs[16];
        u32 tot = rd16(bs + 19); if (!tot) tot = rd32(bs + 32);
        u32 fatSz = rd16(bs + 22); if (!fatSz) fatSz = rd32(bs + 36);
        if (bps < 512 || bps > 4096 || (bps & (bps - 1)) || !spc || (spc & (spc - 1)) || !nfats || !fatSz || !tot) return false;
        u32 k = bps / 512;
        spc512 = spc * k;
        clusterBytes = (u64)spc512 * 512;
        u32 rootDirSecs = ((rootEnt * 32) + (bps - 1)) / bps;
        fatStart = (u64)rsvd * k;
        fatSecs = (u64)fatSz * k;
        rootStart = (u64)(rsvd + nfats * fatSz) * k;
        rootSecs = (u64)rootDirSecs * k;
        dataStart = rootStart + rootSecs;
        u32 dataSecs = tot - (rsvd + nfats * fatSz + rootDirSecs);
        clusters = dataSecs / spc;
        if (clusters < 4085) type = FS_FAT12;
        else if (clusters < 65525) type = FS_FAT16;
        else type = FS_FAT32;
        if (type == FS_FAT32) {
            rootClus = rd32(bs + 44);
            u32 fsi = rd16(bs + 48);
            u8 s[512];
            if (fsi && fsi != 0xFFFF && d.read((u64)fsi * k, s, 1) && rd32(s) == 0x41615252 && rd32(s + 484) == 0x61417272) {
                fsinfoSec = fsi * k;
                fsinfoFree = rd32(s + 488);
                u32 nx = rd32(s + 492);
                if (nx >= 2 && nx < clusters + 2) nextFree = nx;
            }
        }

        const u8* lb = bs + (type == FS_FAT32 ? 71 : 43);
        setShortLabel(lb);
        clusBuf = (u8*)heap::kmalloc(clusterBytes);
        cache = (Block*)heap::kmalloc(sizeof(Block) * NBLK);
        if (!clusBuf || !cache) return false;
        for (int i = 0; i < NBLK; ++i) { cache[i].valid = false; cache[i].dirty = false; }
        findRootLabel();
        return true;
    }

    void setShortLabel(const u8* lb) {
        int k = 0;
        for (int i = 0; i < 11; ++i) k += putUtf8(label + k, cp866(lb[i]));
        while (k && label[k - 1] == ' ') --k;
        label[k] = 0;
        if (!strcmp(label, "NO NAME")) label[0] = 0;
    }

    static bool labelCb(void* ctx, const Entry& e) { (void)ctx; (void)e; return true; }
    void findRootLabel() { scanLabel = true; listImpl(rootLoc(), labelCb, nullptr); scanLabel = false; }
    bool scanLabel = false;

    u64 rootLoc() override { return type == FS_FAT32 ? rootClus : 0; }

    u64 clusLba(u32 c) { return dataStart + (u64)(c - 2) * spc512; }

    // Таблица FAT: блоки по 8 секторов, грязные пишутся во все копии в flush().
    Block* block(u64 sec) {
        u64 base = sec & ~7ull;
        Block* victim = nullptr;
        for (int i = 0; i < NBLK; ++i) {
            Block& b = cache[i];
            if (b.valid && b.base == base) { b.used = ++tick; return &b; }
            if (!victim || !b.valid || (victim->valid && b.used < victim->used)) victim = &b;
        }
        if (victim->valid && victim->dirty && !writeBlock(*victim)) return nullptr;
        u32 n = (u32)(fatSecs - base < 8 ? fatSecs - base : 8);
        memset(victim->data, 0, 4096);
        if (!d.read(fatStart + base, victim->data, n)) { victim->valid = false; return nullptr; }
        victim->base = base; victim->valid = true; victim->dirty = false; victim->used = ++tick;
        return victim;
    }

    bool writeBlock(Block& b) {
        u32 n = (u32)(fatSecs - b.base < 8 ? fatSecs - b.base : 8);
        for (u32 k = 0; k < nfats; ++k)
            if (!d.write(fatStart + k * fatSecs + b.base, b.data, n)) return false;
        b.dirty = false;
        return true;
    }

    bool flush() {
        bool ok = true;
        for (int i = 0; i < NBLK; ++i) if (cache[i].valid && cache[i].dirty) ok = writeBlock(cache[i]) && ok;
        if (type == FS_FAT32 && fsinfoSec && fsinfoDirty) {
            u8 s[512];
            if (d.read(fsinfoSec, s, 1) && rd32(s) == 0x41615252) {
                wr32(s + 488, freeCache != ~0ull ? (u32)(freeCache / clusterBytes) : 0xFFFFFFFF);
                wr32(s + 492, nextFree);
                ok = d.write(fsinfoSec, s, 1) && ok;
            }
            fsinfoDirty = false;
        }
        return ok;
    }

    int fatByte(u64 off, int set = -1) {
        u64 sec = off / 512;
        if (sec >= fatSecs) return -1;
        Block* b = block(sec);
        if (!b) return -1;
        u8* p = b->data + (sec - b->base) * 512 + off % 512;
        if (set >= 0) { *p = (u8)set; b->dirty = true; }
        return *p;
    }

    u32 getFat(u32 c) {
        if (type == FS_FAT12) {
            u64 off = c + c / 2;
            int a = fatByte(off), b = fatByte(off + 1);
            if (a < 0 || b < 0) return 0x0FFFFFF7;
            u32 v = (u32)a | ((u32)b << 8);
            return (c & 1) ? (v >> 4) : (v & 0xFFF);
        }
        u64 off = type == FS_FAT16 ? (u64)c * 2 : (u64)c * 4;
        u64 sec = off / 512;
        if (sec >= fatSecs) return 0x0FFFFFF7;
        Block* b = block(sec);
        if (!b) return 0x0FFFFFF7;
        const u8* p = b->data + (sec - b->base) * 512 + off % 512;
        return type == FS_FAT16 ? rd16(p) : (rd32(p) & 0x0FFFFFFF);
    }

    bool setFat(u32 c, u32 v) {
        if (type == FS_FAT12) {
            u64 off = c + c / 2;
            int a = fatByte(off), b = fatByte(off + 1);
            if (a < 0 || b < 0) return false;
            v &= 0xFFF;
            if (c & 1) { a = (a & 0x0F) | (int)((v << 4) & 0xF0); b = (int)(v >> 4); }
            else { a = (int)(v & 0xFF); b = (b & 0xF0) | (int)(v >> 8); }
            return fatByte(off, a) >= 0 && fatByte(off + 1, b) >= 0;
        }
        u64 off = type == FS_FAT16 ? (u64)c * 2 : (u64)c * 4;
        u64 sec = off / 512;
        if (sec >= fatSecs) return false;
        Block* b = block(sec);
        if (!b) return false;
        u8* p = b->data + (sec - b->base) * 512 + off % 512;
        if (type == FS_FAT16) wr16(p, (u16)v);
        else wr32(p, (rd32(p) & 0xF0000000u) | (v & 0x0FFFFFFF));
        b->dirty = true;
        return true;
    }

    u32 eoc() const { return type == FS_FAT12 ? 0xFFF : type == FS_FAT16 ? 0xFFFF : 0x0FFFFFFF; }
    bool isEnd(u32 v) const { return type == FS_FAT12 ? v >= 0xFF8 : type == FS_FAT16 ? v >= 0xFFF8 : v >= 0x0FFFFFF8; }

    u32 next(u32 c) {
        if (c < 2 || c >= clusters + 2) return 0;
        u32 v = getFat(c);
        if (isEnd(v) || v < 2 || v >= clusters + 2) return 0;
        return v;
    }

    void countFree() {
        if (freeCache != ~0ull) return;
        if (type == FS_FAT32 && fsinfoFree != 0xFFFFFFFF && fsinfoFree <= clusters) { freeCache = (u64)fsinfoFree * clusterBytes; return; }
        u64 fr = 0;
        for (u32 c = 2; c < clusters + 2; ++c) if (!getFat(c)) ++fr;
        freeCache = fr * clusterBytes;
    }

    void freeChain(u32 c) {
        for (u32 guard = 0; c >= 2 && c < clusters + 2 && guard < clusters; ++guard) {
            u32 nx = getFat(c);
            setFat(c, 0);
            if (freeCache != ~0ull) freeCache += clusterBytes;
            if (isEnd(nx) || nx < 2) break;
            c = nx;
        }
        fsinfoDirty = true;
    }

    // n свободных кластеров в цепочку. 0 - места нет (ничего не занято).
    u32 allocChain(u32 n) {
        if (!n) return 0;
        countFree();
        if (freeCache != ~0ull && freeCache / clusterBytes < n) return 0;
        u32 first = 0, prev = 0, got = 0;
        u32 c = nextFree >= 2 && nextFree < clusters + 2 ? nextFree : 2;
        for (u32 scanned = 0; scanned < clusters && got < n; ++scanned) {
            if (!getFat(c)) {
                setFat(c, eoc());
                if (prev) setFat(prev, c); else first = c;
                prev = c;
                ++got;
            }
            if (++c >= clusters + 2) c = 2;
        }
        if (got < n) { if (first) freeChain(first); return 0; }
        nextFree = c;
        if (freeCache != ~0ull) freeCache -= (u64)n * clusterBytes;
        fsinfoDirty = true;
        return first;
    }

    bool zeroCluster(u32 c) {
        dsecLba = ~0ull;
        memset(clusBuf, 0, clusterBytes);
        return d.write(clusLba(c), clusBuf, spc512);
    }

    // Записи каталога: номер -> сектор. extend - дописать кластер в конец каталога.
    bool slotPos(u64 dir, u32 slot, u64& sec, u32& off, bool extend = false) {
        off = (slot % 16) * 32;
        if (dir == 0 && type != FS_FAT32) {
            if ((u64)slot >= rootSecs * 16) return false;
            sec = rootStart + slot / 16;
            return true;
        }
        u32 epc = (u32)(clusterBytes / 32);
        u32 ci = slot / epc;
        u32 c = (u32)dir;
        for (u32 i = 0; i < ci; ++i) {
            u32 nx = next(c);
            if (!nx) {
                if (!extend) return false;
                u32 nc = allocChain(1);
                if (!nc || !zeroCluster(nc)) return false;
                setFat(c, nc);
                nx = nc;
            }
            c = nx;
        }
        sec = clusLba(c) + ((slot % epc) * 32) / 512;
        return true;
    }

    u8 dsec[512];
    u64 dsecLba = ~0ull;

    bool dirSector(u64 sec) {
        if (sec == dsecLba) return true;
        if (!d.read(sec, dsec, 1)) { dsecLba = ~0ull; return false; }
        dsecLba = sec;
        return true;
    }

    bool readSlot(u64 dir, u32 slot, u8* e) {
        u64 sec; u32 off;
        if (!slotPos(dir, slot, sec, off) || !dirSector(sec)) return false;
        memcpy(e, dsec + off, 32);
        return true;
    }

    bool writeSlot(u64 dir, u32 slot, const u8* e, bool extend = false) {
        u64 sec; u32 off;
        if (!slotPos(dir, slot, sec, off, extend) || !dirSector(sec)) return false;
        memcpy(dsec + off, e, 32);
        if (d.write(sec, dsec, 1)) return true;
        dsecLba = ~0ull;
        return false;
    }

    u32 slotCount(u64 dir) {
        if (dir == 0 && type != FS_FAT32) return (u32)(rootSecs * 16);
        u32 n = 0;
        for (u32 c = (u32)dir, g = 0; c && g < clusters; c = next(c), ++g) n += (u32)(clusterBytes / 32);
        return n;
    }

    u32 entCluster(const u8* e) {
        u32 c = rd16(e + 26);
        if (type == FS_FAT32) c |= (u32)rd16(e + 20) << 16;
        return c;
    }
    void setEntCluster(u8* e, u32 c) { wr16(e + 26, (u16)c); wr16(e + 20, type == FS_FAT32 ? (u16)(c >> 16) : 0); }

    bool listImpl(u64 loc, EntryFn fn, void* ctx) {
        u16 lfn[260]; int lfnLen = 0; u8 lfnS = 0; bool lfnOk = false;
        u32 slotIdx = 0;
        auto handle = [&](const u8* e) -> int {
            u32 slot = slotIdx++;
            u8 c0 = e[0];
            if (c0 == 0) return 1;
            if (c0 == 0xE5) { lfnOk = false; return 0; }
            u8 attr = e[11];
            if ((attr & 0x3F) == 0x0F) {
                u8 ord = c0 & 0x3F;
                if (c0 & 0x40) { lfnOk = ord >= 1 && ord <= 20; lfnLen = ord * 13; lfnS = e[13]; for (int i = 0; i < 260; ++i) lfn[i] = 0; }
                // Номер куска сверяем с длиной из первой записи: иначе запись с ord 63 на чужой
                // флешке писала за lfn[260] прямо по стеку ядра.
                if (!lfnOk || ord < 1 || ord * 13 > lfnLen || e[13] != lfnS) { lfnOk = false; return 0; }
                static const int pos[13] = { 1, 3, 5, 7, 9, 14, 16, 18, 20, 22, 24, 28, 30 };
                int base = (ord - 1) * 13;
                for (int i = 0; i < 13; ++i) { u16 ch = rd16(e + pos[i]); lfn[base + i] = (ch == 0xFFFF) ? 0 : ch; }
                return 0;
            }
            if (attr & 0x08) {
                if (scanLabel && !(attr & 0x10)) setShortLabel(e);
                lfnOk = false;
                return 0;
            }
            if (scanLabel) { lfnOk = false; return 0; }
            Entry en{};
            if (lfnOk && lfnSum(e) == lfnS) utf16ToUtf8(lfn, lfnLen, en.name, sizeof(en.name));
            else {
                int k = 0;
                bool lowBase = e[12] & 0x08, lowExt = e[12] & 0x10;
                int bl = 8; while (bl && e[bl - 1] == ' ') --bl;
                for (int i = 0; i < bl; ++i) { u32 ch = cp866(i == 0 && e[0] == 0x05 ? 0xE5 : e[i]); if (lowBase && ch >= 'A' && ch <= 'Z') ch += 32; k += putUtf8(en.name + k, ch); }
                int xl = 3; while (xl && e[8 + xl - 1] == ' ') --xl;
                if (xl) { en.name[k++] = '.'; for (int i = 0; i < xl; ++i) { u32 ch = cp866(e[8 + i]); if (lowExt && ch >= 'A' && ch <= 'Z') ch += 32; k += putUtf8(en.name + k, ch); } }
                en.name[k] = 0;
            }
            lfnOk = false;
            if (!strcmp(en.name, ".") || !strcmp(en.name, "..")) return 0;
            en.dir = attr & 0x10;
            en.hidden = attr & 0x02;
            en.size = en.dir ? 0 : rd32(e + 28);
            en.loc = entCluster(e);
            en.mtime = localToEpoch(dosTime(rd16(e + 24), rd16(e + 22)));
            en.slot = slot;
            return fn && !fn(ctx, en) ? 2 : 0;
        };
        u8 sec[512];
        if (loc == 0 && type != FS_FAT32) {
            for (u64 s = 0; s < rootSecs; ++s) {
                if (!d.read(rootStart + s, sec, 1)) return false;
                for (int i = 0; i < 16; ++i) { int r = handle(sec + i * 32); if (r) return true; }
            }
            return true;
        }
        u32 c = (u32)loc;
        for (u32 guard = 0; c && guard < clusters; ++guard) {
            for (u32 s = 0; s < spc512; ++s) {
                if (!d.read(clusLba(c) + s, sec, 1)) return false;
                for (int i = 0; i < 16; ++i) { int r = handle(sec + i * 32); if (r) return true; }
            }
            c = next(c);
        }
        return true;
    }

    bool list(u64 loc, u64 dirSize, EntryFn fn, void* ctx) override {
        (void)dirSize;
        RGuard g(lk);
        return listImpl(loc, fn, ctx);
    }

    i64 read(u64 loc, u64 fileSize, u64 off, void* buf, u64 len, Cursor* cur) override {
        Cursor own;
        if (!cur) cur = &own;
        return readByPieces(lk, off, buf, len, [&](u64 o, u8* b, u64 n) { return readRaw(loc, fileSize, o, b, n, cur); });
    }

    i64 readRaw(u64 loc, u64 fileSize, u64 off, void* buf, u64 len, Cursor* cur) {
        if (off >= fileSize) return 0;
        if (len > fileSize - off) len = fileSize - off;
        u8* out = static_cast<u8*>(buf);
        u64 done = 0;
        Cursor local;
        if (!cur) cur = &local;
        while (done < len) {
            u64 pos = off + done;
            u64 ci = pos / clusterBytes;

            if (cur->index == ~0ull || ci < cur->index || cur->cluster < 2) { cur->index = 0; cur->cluster = (u32)loc; }
            while (cur->index < ci) { u32 nx = next(cur->cluster); if (!nx) return done ? (i64)done : -1; cur->cluster = nx; cur->index++; }
            u32 c = cur->cluster;
            if (c < 2) return done ? (i64)done : -1;
            u64 inC = pos % clusterBytes;
            u64 want = len - done;
            if (inC == 0 && want >= clusterBytes) {
                u32 run = 1;
                u64 maxRun = want / clusterBytes;
                if (maxRun > 64) maxRun = 64;
                u32 last = c;
                while (run < maxRun) { u32 nx = next(last); if (nx != last + 1) break; last = nx; ++run; }
                if (!d.read(clusLba(c), out + done, run * spc512)) return done ? (i64)done : -1;
                done += (u64)run * clusterBytes;
                cur->cluster = last; cur->index = ci + run - 1;
            } else {
                const u8* whole = recent.get(d, clusLba(c), spc512);
                if (!whole) return done ? (i64)done : -1;
                u64 n = clusterBytes - inC;
                if (n > want) n = want;
                memcpy(out + done, whole + inC, n);
                done += n;
            }
        }
        return (i64)done;
    }

    u64 totalBytes() override { return (u64)clusters * clusterBytes; }
    u64 freeBytes() override { RGuard g(lk); countFree(); return freeCache; }

    // ---- запись ----

    bool writable() override { return !readOnlyMount && bps == 512; }

    static bool badChar(u32 c) { return c < 32 || c == '"' || c == '*' || c == '/' || c == ':' || c == '<' || c == '>' || c == '?' || c == '\\' || c == '|'; }

    bool validFatName(const char* name) {
        int n = (int)strlen(name);
        if (!n || n > 255 * 3) return false;
        if (name[n - 1] == '.' || name[n - 1] == ' ') return false;
        if (!strcmp(name, ".") || !strcmp(name, "..")) return false;
        const char* s = name;
        int u16n = 0;
        while (*s) { u32 c = (u32)getUtf8(s); if (badChar(c)) return false; u16n += c >= 0x10000 ? 2 : 1; }
        return u16n <= 255;
    }

    struct NameScan { const char* name; u32 skip; bool found; u8 (*shorts)[11]; u32 nshort, cap; };

    // Есть ли в каталоге такое имя (без учёта регистра), заодно собрать короткие имена.
    bool scanDir(u64 dir, NameScan& ns) {
        u16 lfn[260]; int lfnLen = 0; u8 lfnS = 0; bool lfnOk = false;
        u32 n = slotCount(dir);
        u8 e[32];
        for (u32 i = 0; i < n; ++i) {
            if (!readSlot(dir, i, e)) return false;
            if (e[0] == 0) break;
            if (e[0] == 0xE5) { lfnOk = false; continue; }
            if ((e[11] & 0x3F) == 0x0F) {
                u8 ord = e[0] & 0x3F;
                if (e[0] & 0x40) { lfnOk = ord >= 1 && ord <= 20; lfnLen = ord * 13; lfnS = e[13]; for (int k = 0; k < 260; ++k) lfn[k] = 0; }
                if (!lfnOk || ord < 1 || ord * 13 > lfnLen || e[13] != lfnS) { lfnOk = false; continue; }
                static const int pos[13] = { 1, 3, 5, 7, 9, 14, 16, 18, 20, 22, 24, 28, 30 };
                for (int k = 0; k < 13; ++k) { u16 ch = rd16(e + pos[k]); lfn[(ord - 1) * 13 + k] = ch == 0xFFFF ? 0 : ch; }
                continue;
            }
            if (e[11] & 0x08) { lfnOk = false; continue; }
            if (ns.shorts && ns.nshort < ns.cap) memcpy(ns.shorts[ns.nshort++], e, 11);
            if (i != ns.skip && ns.name) {
                char nm[800];
                if (lfnOk && lfnSum(e) == lfnS) utf16ToUtf8(lfn, lfnLen, nm, sizeof(nm));
                else {
                    int k = 0;
                    int bl = 8; while (bl && e[bl - 1] == ' ') --bl;
                    for (int q = 0; q < bl; ++q) k += putUtf8(nm + k, cp866(q == 0 && e[0] == 0x05 ? 0xE5 : e[q]));
                    int xl = 3; while (xl && e[8 + xl - 1] == ' ') --xl;
                    if (xl) { nm[k++] = '.'; for (int q = 0; q < xl; ++q) k += putUtf8(nm + k, cp866(e[8 + q])); }
                    nm[k] = 0;
                }
                if (sameName(nm, ns.name)) ns.found = true;
            }
            lfnOk = false;
        }
        return true;
    }

    // Короткое имя 8.3 вида ИМЯ~N.EXT, которого нет в каталоге.
    bool makeShort(const char* name, u8 (*shorts)[11], u32 nshort, u8* out) {
        const char* dot = nullptr;
        for (const char* p = name; *p; ++p) if (*p == '.') dot = p;
        if (dot == name) dot = nullptr;
        char base[9] = {}, ext[4] = {};
        int bl = 0, xl = 0;
        for (const char* p = name; *p && (!dot || p < dot);) {
            u32 c = (u32)getUtf8(p);
            if (c == ' ' || c == '.') continue;
            if (bl < 6) {
                if (c < 128 && !badChar(c) && c != '+' && c != ',' && c != ';' && c != '=' && c != '[' && c != ']') base[bl++] = (char)fold(c);
                else base[bl++] = '_';
            }
        }
        if (dot) for (const char* p = dot + 1; *p && xl < 3;) {
            u32 c = (u32)getUtf8(p);
            if (c == ' ') continue;
            ext[xl++] = (c < 128 && !badChar(c) && c != '+' && c != ',' && c != ';' && c != '=' && c != '[' && c != ']' && c != '.') ? (char)fold(c) : '_';
        }
        if (!bl) { memcpy(base, "FILE", 4); bl = 4; }
        for (u32 n = 1; n < 1000000; ++n) {
            char num[8]; int nl = 0;
            for (u32 v = n; v; v /= 10) num[nl++] = (char)('0' + v % 10);
            int keep = bl; if (keep > 8 - 1 - nl) keep = 8 - 1 - nl;
            memset(out, ' ', 11);
            memcpy(out, base, (u64)keep);
            out[keep] = '~';
            for (int i = 0; i < nl; ++i) out[keep + 1 + i] = (u8)num[nl - 1 - i];
            memcpy(out + 8, ext, (u64)xl);
            bool clash = false;
            for (u32 i = 0; i < nshort && !clash; ++i) clash = !memcmp(shorts[i], out, 11);
            if (!clash) return true;
        }
        return false;
    }

    // Найти (или дописать в каталог) n подряд свободных записей.
    bool freeRun(u64 dir, u32 n, u32& first) {
        u32 total = slotCount(dir);
        u32 run = 0;
        u8 e[32];
        for (u32 i = 0; i < total; ++i) {
            if (!readSlot(dir, i, e)) return false;
            if (e[0] == 0 || e[0] == 0xE5) { if (!run) first = i; if (++run == n) return true; }
            else run = 0;
        }
        if (dir == 0 && type != FS_FAT32) return false;
        if (!run) first = total;
        u32 lastNeeded = first + n - 1;
        u64 sec; u32 off;
        return slotPos(dir, lastNeeded, sec, off, true);
    }

    // Записать длинное имя и короткую запись sh (уже с атрибутами и кластером).
    bool putEntries(u64 dir, const char* name, u8* sh, u32& slot) {
        u16 w[260];
        int wl = toUtf16(name, w, 255);
        int nl = (wl + 12) / 13;
        u8 (*shorts)[11] = nullptr;
        u32 cap = slotCount(dir);
        shorts = (u8 (*)[11])heap::kmalloc((u64)(cap ? cap : 1) * 11);
        if (!shorts) return false;
        NameScan ns{ nullptr, ~0u, false, shorts, 0, cap };
        bool ok = scanDir(dir, ns) && makeShort(name, shorts, ns.nshort, sh);
        heap::kfree(shorts);
        if (!ok) return false;
        u32 first;
        if (!freeRun(dir, (u32)nl + 1, first)) return false;
        u8 sum = lfnSum(sh);
        static const int pos[13] = { 1, 3, 5, 7, 9, 14, 16, 18, 20, 22, 24, 28, 30 };
        for (int k = 0; k < nl; ++k) {
            int ord = nl - k;
            u8 e[32]; memset(e, 0, 32);
            e[0] = (u8)(ord | (k == 0 ? 0x40 : 0));
            e[11] = 0x0F; e[13] = sum;
            for (int q = 0; q < 13; ++q) {
                int idx = (ord - 1) * 13 + q;
                u16 ch = idx < wl ? w[idx] : idx == wl ? 0 : 0xFFFF;
                wr16(e + pos[q], ch);
            }
            if (!writeSlot(dir, first + (u32)k, e)) return false;
        }
        slot = first + (u32)nl;
        return writeSlot(dir, slot, sh);
    }

    bool exists(u64 dir, const char* name, u32 skip) {
        NameScan ns{ name, skip, false, nullptr, 0, 0 };
        return !scanDir(dir, ns) || ns.found;
    }

    bool create(Dir& dr, const char* name, bool isDir, u64& loc, u64& size, u32& slot) override {
        RGuard g(lk);
        u64 dir = dr.loc;
        size = 0;
        if (!writable() || !validFatName(name) || exists(dir, name, ~0u)) return false;
        u8 sh[32]; memset(sh, 0, 32);
        u16 date, time; dosNow(date, time, true);
        sh[11] = isDir ? 0x10 : 0x20;
        wr16(sh + 14, time); wr16(sh + 16, date); wr16(sh + 18, date); wr16(sh + 22, time); wr16(sh + 24, date);
        u32 c = 0;
        if (isDir) {
            c = allocChain(1);
            if (!c) { flush(); return false; }
            memset(clusBuf, 0, clusterBytes);
            u8* dot = clusBuf; u8* dd = clusBuf + 32;
            memset(dot, ' ', 11); dot[0] = '.';
            memset(dd, ' ', 11); dd[0] = '.'; dd[1] = '.';
            dot[11] = dd[11] = 0x10;
            wr16(dot + 14, time); wr16(dot + 16, date); wr16(dot + 18, date); wr16(dot + 22, time); wr16(dot + 24, date);
            memcpy(dd + 12, dot + 12, 14);
            setEntCluster(dot, c);
            u32 parent = (u32)dir;
            if (type == FS_FAT32 && parent == rootClus) parent = 0;
            setEntCluster(dd, parent);
            dsecLba = ~0ull;
            if (!d.write(clusLba(c), clusBuf, spc512)) { freeChain(c); flush(); return false; }
            setEntCluster(sh, c);
        }
        bool ok = flush() && putEntries(dir, name, sh, slot);
        if (!ok && c) freeChain(c);
        ok = flush() && ok;
        loc = c;
        return ok;
    }

    bool writeData(u32 first, Src& src, u64 len) {
        dsecLba = ~0ull;
        u64 done = 0;
        u32 c = first;
        while (done < len && c) {
            u64 left = len - done;
            if (left >= clusterBytes) {
                u32 run = 1, last = c;
                u64 maxRun = left / clusterBytes; if (maxRun > src.runMax(clusterBytes)) maxRun = src.runMax(clusterBytes);
                while (run < maxRun) { u32 nx = next(last); if (nx != last + 1) break; last = nx; ++run; }
                const u8* p = src.get(done, (u64)run * clusterBytes);
                if (!p || !d.write(clusLba(c), p, run * spc512)) return false;
                done += (u64)run * clusterBytes;
                c = next(last);
            } else {
                const u8* p = src.get(done, left);
                if (!p) return false;
                memset(clusBuf, 0, clusterBytes);
                memcpy(clusBuf, p, left);
                if (!d.write(clusLba(c), clusBuf, spc512)) return false;
                done = len;
            }
        }
        return done == len;
    }

    bool writeFile(Dir& dr, u32 slot, u64& loc, const void* data, u64 len) override {
        Src src; src.mem = static_cast<const u8*>(data);
        return writeImpl(dr, slot, loc, src, len);
    }

    bool writeStream(Dir& dr, u32 slot, u64& loc, u64 len, ReadFn fn, void* ctx) override {
        Src src; src.fn = fn; src.ctx = ctx;
        src.cap = clusterBytes > (1u << 20) ? clusterBytes : (1u << 20);
        src.buf = (u8*)heap::kmalloc(src.cap);
        if (!src.buf) return false;
        bool ok = writeImpl(dr, slot, loc, src, len);
        heap::kfree(src.buf);
        return ok;
    }

    bool writeImpl(Dir& dr, u32 slot, u64& loc, Src& src, u64 len) {
        RGuard g(lk);
        u64 dir = dr.loc;
        if (!writable() || len > 0xFFFFFFFFull) return false;
        u8 sh[32];
        if (!readSlot(dir, slot, sh) || sh[0] == 0 || sh[0] == 0xE5 || (sh[11] & 0x18)) return false;
        u32 old = entCluster(sh);
        u32 n = (u32)((len + clusterBytes - 1) / clusterBytes);
        u32 c = n ? allocChain(n) : 0;
        if (n && !c) { flush(); return false; }
        if (n && (!writeData(c, src, len) || !flush())) { freeChain(c); flush(); return false; }
        u16 date, time; dosNow(date, time, true);
        setEntCluster(sh, c);
        wr32(sh + 28, (u32)len);
        wr16(sh + 22, time); wr16(sh + 24, date); wr16(sh + 18, date);
        sh[11] |= 0x20;
        if (!writeSlot(dir, slot, sh)) { if (c) freeChain(c); flush(); return false; }
        if (old >= 2) freeChain(old);
        loc = c;
        return flush();
    }

    bool killEntries(u64 dir, u32 slot) {
        u8 e[32];
        if (!readSlot(dir, slot, e)) return false;
        u8 sum = lfnSum(e);
        e[0] = 0xE5;
        if (!writeSlot(dir, slot, e)) return false;
        for (u32 s = slot; s-- > 0;) {
            if (!readSlot(dir, s, e) || e[0] == 0xE5 || (e[11] & 0x3F) != 0x0F || e[13] != sum) break;
            bool last = e[0] & 0x40;
            e[0] = 0xE5;
            if (!writeSlot(dir, s, e)) return false;
            if (last) break;
        }
        return true;
    }

    bool removeTree(u32 c, int depth) {
        if (depth > 32) return false;
        u8 e[32];
        u32 n = slotCount(c);
        for (u32 i = 0; i < n; ++i) {
            if (!readSlot(c, i, e)) return false;
            if (e[0] == 0) break;
            if (e[0] == 0xE5 || (e[11] & 0x3F) == 0x0F || (e[11] & 0x08) || e[0] == '.') continue;
            u32 cc = entCluster(e);
            if ((e[11] & 0x10) && cc >= 2 && !removeTree(cc, depth + 1)) return false;
            if (cc >= 2) freeChain(cc);
        }
        return true;
    }

    bool remove(Dir& dr, u32 slot) override {
        RGuard g(lk);
        u64 dir = dr.loc;
        if (!writable()) return false;
        u8 e[32];
        if (!readSlot(dir, slot, e) || e[0] == 0 || e[0] == 0xE5 || (e[11] & 0x08)) return false;
        u32 c = entCluster(e);
        if ((e[11] & 0x10) && c >= 2 && !removeTree(c, 0)) { flush(); return false; }
        if (!killEntries(dir, slot)) { flush(); return false; }
        if (c >= 2) freeChain(c);
        return flush();
    }

    bool rename(Dir& dr, u32 slot, Dir& ndr, const char* name, u32& newSlot) override {
        RGuard g(lk);
        u64 dir = dr.loc, newDir = ndr.loc;
        if (!writable() || !validFatName(name)) return false;
        u8 sh[32];
        if (!readSlot(dir, slot, sh) || sh[0] == 0 || sh[0] == 0xE5 || (sh[11] & 0x08)) return false;
        if (exists(newDir, name, newDir == dir ? slot : ~0u)) return false;
        u8 ne[32]; memcpy(ne, sh, 32);
        ne[12] = 0;
        if (!putEntries(newDir, name, ne, newSlot)) { flush(); return false; }
        if (!killEntries(dir, slot)) { flush(); return false; }
        u32 c = entCluster(sh);
        if ((sh[11] & 0x10) && c >= 2 && newDir != dir) {
            u8 dd[32];
            if (readSlot(c, 1, dd) && dd[0] == '.' && dd[1] == '.') {
                u32 parent = (u32)newDir;
                if (type == FS_FAT32 && parent == rootClus) parent = 0;
                setEntCluster(dd, parent);
                writeSlot(c, 1, dd);
            }
        }
        return flush();
    }
};

constexpr u64 NOCHAIN = 1ull << 63;

class ExFat : public Volume {
public:
    Disk d;
    u32 spc512 = 1;
    u64 fatStart = 0, heapStart = 0;
    u32 clusters = 0, rootClus = 0;
    u32 bitmapClus = 0; u64 bitmapLen = 0;
    u8 percent = 0xFF;
    u64 freeCache = ~0ull;
    u8  fatBuf[4096];
    u64 fatBufSec = ~0ull;
    u8* clusBuf = nullptr;

    ~ExFat() override {
        if (clusBuf) heap::kfree(clusBuf);
        if (bm) heap::kfree(bm);
        if (bmDirty) heap::kfree(bmDirty);
        if (up) heap::kfree(up);
    }

    bool init(u8* bs) {
        u32 bpsShift = bs[108], spcShift = bs[109];
        if (bpsShift < 9 || bpsShift > 12 || spcShift > 25 - bpsShift) return false;
        u32 k = 1u << (bpsShift - 9);
        spc512 = (1u << spcShift) * k;
        clusterBytes = (u64)spc512 * 512;
        if (clusterBytes > (32u << 20)) return false;
        fatStart = (u64)rd32(bs + 80) * k;
        heapStart = (u64)rd32(bs + 88) * k;
        clusters = rd32(bs + 92);
        rootClus = rd32(bs + 96);
        percent = bs[112];
        type = FS_EXFAT;
        clusBuf = (u8*)heap::kmalloc(clusterBytes);
        if (!clusBuf) return false;

        scanRoot = true;
        listRaw(rootLoc(), 0, nullptr, nullptr);
        scanRoot = false;
        return true;
    }
    bool scanRoot = false;

    u64 rootLoc() override { return rootClus; }
    u64 clusLba(u32 c) { return heapStart + (u64)(c - 2) * spc512; }

    u32 next(u32 c) {
        if (c < 2 || c >= clusters + 2) return 0;
        u64 off = (u64)c * 4;
        u64 sec = fatStart + off / 512;
        if (fatBufSec == ~0ull || sec < fatBufSec || sec >= fatBufSec + 8) {
            if (!d.read(sec, fatBuf, 8) && !d.read(sec, fatBuf, 1)) return 0;
            fatBufSec = sec;
        }
        u32 v = rd32(fatBuf + (sec - fatBufSec) * 512 + off % 512);
        if (v < 2 || v >= clusters + 2) return 0;
        return v;
    }

    u32 clusterAt(u64 loc, u64 i, Cursor* cur) {
        u32 first = (u32)loc;
        if (loc & NOCHAIN) return first + (u32)i;
        if (cur->index == ~0ull || i < cur->index) { cur->index = 0; cur->cluster = first; }
        while (cur->index < i) { u32 nx = next(cur->cluster); if (!nx) return 0; cur->cluster = nx; cur->index++; }
        return cur->cluster;
    }

    bool list(u64 loc, u64 dirSize, EntryFn fn, void* ctx) override {
        RGuard g(lk);
        return listRaw(loc, dirSize, fn, ctx);
    }

    bool listRaw(u64 loc, u64 dirSize, EntryFn fn, void* ctx) {
        int need = 0, have = 0;
        u32 slotIdx = 0;
        Entry en{};
        u16 nm[256]; int nameLen = 0, namePos = 0;
        bool stop = false;
        auto handle = [&](const u8* e) -> bool {
            u32 slot = slotIdx++;
            u8 t = e[0];
            if (t == 0) return false;
            if (!(t & 0x80)) { need = 0; return true; }
            if (t == 0x83 && scanRoot) {
                u16 l[11]; int n = e[1] > 11 ? 11 : e[1];
                for (int i = 0; i < n; ++i) l[i] = rd16(e + 2 + i * 2);
                utf16ToUtf8(l, n, label, sizeof(label));
                return true;
            }
            if (t == 0x81 && scanRoot) { bitmapClus = rd32(e + 20); bitmapLen = rd64(e + 24); return true; }
            if (t == 0x82 && scanRoot) { upClus = rd32(e + 20); upLen = rd64(e + 24); return true; }
            if (t == 0x85) {
                need = e[1]; have = 0;
                en = Entry{};
                en.slot = slot;
                u16 attr = rd16(e + 4);
                en.dir = attr & 0x10;
                en.hidden = attr & 0x02;
                u32 ts = rd32(e + 12);
                en.mtime = zonedToEpoch(dosTime((u16)(ts >> 16), (u16)ts), e[23]);
                nameLen = 0; namePos = 0;
                return true;
            }
            if (!need) return true;
            if (t == 0xC0) {
                u8 fl = e[1];
                nameLen = e[3];
                en.size = rd64(e + 24);
                en.loc = rd32(e + 20) | ((fl & 2) ? NOCHAIN : 0);
                ++have;
            } else if (t == 0xC1) {
                for (int i = 0; i < 15 && namePos < nameLen && namePos < 255; ++i) nm[namePos++] = rd16(e + 2 + i * 2);
                ++have;
            } else ++have;
            if (have == need) {
                need = 0;
                utf16ToUtf8(nm, namePos, en.name, sizeof(en.name));
                if (!scanRoot && fn && !fn(ctx, en)) { stop = true; return false; }
            }
            return true;
        };
        Cursor cur;
        u64 maxClus = dirSize ? (dirSize + clusterBytes - 1) / clusterBytes : (1u << 20);
        u8 sec[512];
        for (u64 ci = 0; ci < maxClus; ++ci) {
            u32 c = clusterAt(loc, ci, &cur);
            if (!c) break;
            for (u32 s = 0; s < spc512; ++s) {
                if (!d.read(clusLba(c) + s, sec, 1)) return false;
                for (int i = 0; i < 16; ++i) if (!handle(sec + i * 32)) return true;
            }
        }
        (void)stop;
        return true;
    }

    i64 read(u64 loc, u64 fileSize, u64 off, void* buf, u64 len, Cursor* cur) override {
        Cursor own;
        if (!cur) cur = &own;
        return readByPieces(lk, off, buf, len, [&](u64 o, u8* b, u64 n) { return readRaw(loc, fileSize, o, b, n, cur); });
    }

    i64 readRaw(u64 loc, u64 fileSize, u64 off, void* buf, u64 len, Cursor* cur) {
        if (off >= fileSize) return 0;
        if (len > fileSize - off) len = fileSize - off;
        u8* out = static_cast<u8*>(buf);
        Cursor local;
        if (!cur) cur = &local;
        u64 done = 0;
        while (done < len) {
            u64 pos = off + done;
            u64 ci = pos / clusterBytes, inC = pos % clusterBytes;
            u32 c = clusterAt(loc, ci, cur);
            if (!c) return done ? (i64)done : -1;
            u64 want = len - done;
            if (inC == 0 && want >= clusterBytes) {
                u32 run = 1;
                u64 maxRun = want / clusterBytes; if (maxRun > 64) maxRun = 64;
                u32 last = c;
                while (run < maxRun) {
                    u32 nx = (loc & NOCHAIN) ? last + 1 : next(last);
                    if (nx != last + 1) break;
                    last = nx; ++run;
                }
                if (!d.read(clusLba(c), out + done, run * spc512)) return done ? (i64)done : -1;
                done += (u64)run * clusterBytes;
                if (!(loc & NOCHAIN)) { cur->cluster = last; cur->index = ci + run - 1; }
            } else {
                const u8* whole = recent.get(d, clusLba(c), spc512);
                if (!whole) return done ? (i64)done : -1;
                u64 n = clusterBytes - inC; if (n > want) n = want;
                memcpy(out + done, whole + inC, n);
                done += n;
            }
        }
        return (i64)done;
    }

    u64 totalBytes() override { return (u64)clusters * clusterBytes; }
    u64 freeBytes() override {
        RGuard g(lk);
        if (freeCache != ~0ull) return freeCache;
        if (bm) {
            u64 usedN = 0;
            for (u32 c = 2; c < clusters + 2; ++c) usedN += used(c);
            return freeCache = (clusters - usedN) * clusterBytes;
        }
        if (bitmapClus && bitmapLen) {
            u64 used = 0, bits = clusters;
            u8* b = (u8*)heap::kmalloc(4096);
            if (b) {
                Cursor cur;
                for (u64 off = 0; off < bitmapLen && off * 8 < bits; off += 4096) {
                    u64 n = bitmapLen - off < 4096 ? bitmapLen - off : 4096;
                    if (readRaw(bitmapClus, bitmapLen, off, b, n, &cur) <= 0) break;
                    for (u64 i = 0; i < n; ++i) {
                        u8 v = b[i];
                        if ((off + i) * 8 + 8 > bits) v &= (u8)((1u << (bits - (off + i) * 8)) - 1);
                        while (v) { used += v & 1; v >>= 1; }
                    }
                }
                heap::kfree(b);
                return freeCache = (bits - used) * clusterBytes;
            }
        }
        if (percent <= 100) return freeCache = totalBytes() * (100 - percent) / 100;
        return 0;
    }
    // ---- запись ----
    RLock lk;
    ClusterCache recent;
    bool readsUnlocked() override { return true; }
    u8* bm = nullptr;
    u64 bmBytes = 0;
    u8* bmDirty = nullptr;
    u16* up = nullptr;
    u32 upClus = 0; u64 upLen = 0;
    u32 hint = 2;
    u8 dsec[512];
    u64 dsecLba = ~0ull;

    static inline void wr64(u8* p, u64 v) { wr32(p, (u32)v); wr32(p + 4, (u32)(v >> 32)); }

    bool writable() override { return !readOnlyMount && bitmapClus && upClus; }

    bool loadWrite() {
        if (bm && up) return true;
        if (!bm) {
            bmBytes = (clusters + 7) / 8;
            if (bitmapLen < bmBytes || bmBytes > (8u << 20)) return false;
            bm = (u8*)heap::kmalloc(bmBytes);
            bmDirty = (u8*)heap::kmalloc(bmBytes / 512 + 1);
            if (!bm || !bmDirty) return false;
            memset(bmDirty, 0, bmBytes / 512 + 1);
            Cursor cur;
            if (readRaw(bitmapClus, bitmapLen, 0, bm, bmBytes, &cur) != (i64)bmBytes) { heap::kfree(bm); bm = nullptr; return false; }
        }
        if (!up) {
            up = (u16*)heap::kmalloc(65536 * 2);
            if (!up) return false;
            for (u32 i = 0; i < 65536; ++i) up[i] = (u16)i;
            if (upLen > 2 * 65536 + 4096) return false;
            u8* t = (u8*)heap::kmalloc(upLen + 2);
            if (!t) return false;
            Cursor cur;
            bool ok = readRaw(upClus, upLen, 0, t, upLen, &cur) == (i64)upLen;
            if (ok) {
                u32 i = 0;
                for (u64 k = 0; k + 1 < upLen && i < 65536; k += 2) {
                    u16 val = rd16(t + k);
                    if (val == 0xFFFF && k + 3 < upLen) { i += rd16(t + k + 2); k += 2; }
                    else up[i++] = val;
                }
            }
            heap::kfree(t);
            if (!ok) return false;
        }
        return true;
    }

    bool used(u32 c) { u32 b = c - 2; return (bm[b >> 3] >> (b & 7)) & 1; }
    void mark(u32 c, bool on) {
        u32 b = c - 2;
        if (on) bm[b >> 3] |= (u8)(1 << (b & 7)); else bm[b >> 3] &= (u8)~(1 << (b & 7));
        bmDirty[(b >> 3) / 512] = 1;
        freeCache = ~0ull;
    }

    // Сектора файла битовой карты лежат по её цепочке FAT.
    bool flushBitmap() {
        bool ok = true;
        u64 secs = (bmBytes + 511) / 512;
        Cursor cur;
        for (u64 s = 0; s < secs; ++s) {
            if (!bmDirty[s]) continue;
            u64 off = s * 512;
            u32 c = clusterAt(bitmapClus, off / clusterBytes, &cur);
            if (!c) { ok = false; break; }
            u8 buf[512]; memset(buf, 0, 512);
            u64 n = bmBytes - off < 512 ? bmBytes - off : 512;
            if (n < 512 && !d.read(clusLba(c) + (off % clusterBytes) / 512, buf, 1)) { ok = false; break; }
            memcpy(buf, bm + off, n);
            if (!d.write(clusLba(c) + (off % clusterBytes) / 512, buf, 1)) { ok = false; break; }
            bmDirty[s] = 0;
        }
        return ok;
    }

    bool setFatX(u32 c, u32 v) {
        u64 off = (u64)c * 4, sec = fatStart + off / 512;
        u8 buf[512];
        if (!d.read(sec, buf, 1)) return false;
        wr32(buf + off % 512, v);
        fatBufSec = ~0ull;
        return d.write(sec, buf, 1);
    }

    // Найти n свободных кластеров подряд (first-fit от подсказки).
    u32 findRun(u32 n) {
        if (!n || n > clusters) return 0;
        for (int pass = 0; pass < 2; ++pass) {
            u32 start = pass ? 2 : (hint >= 2 && hint < clusters + 2 ? hint : 2);
            u32 end = pass ? (hint >= 2 && hint < clusters + 2 ? hint + n : clusters + 2) : clusters + 2;
            if (end > clusters + 2) end = clusters + 2;
            u32 run = 0, first = 0;
            for (u32 c = start; c < end; ++c) {
                if (used(c)) { run = 0; continue; }
                if (!run) first = c;
                if (++run == n) return first;
            }
        }
        return 0;
    }

    // Выделение: сплошной кусок (flag NoFatChain) или цепочка FAT.
    bool alloc(u32 n, u64& loc) {
        if (!n) { loc = 0; return true; }
        u32 f = findRun(n);
        if (f) {
            for (u32 i = 0; i < n; ++i) mark(f + i, true);
            hint = f + n;
            loc = (u64)f | NOCHAIN;
            return true;
        }
        u32 got = 0, first = 0, prev = 0;
        for (u32 c = 2; c < clusters + 2 && got < n; ++c) {
            if (used(c)) continue;
            mark(c, true);
            if (prev && !setFatX(prev, c)) return false;
            if (!prev) first = c;
            prev = c; ++got;
        }
        if (got < n) { if (first) release((u64)first, (u64)got * clusterBytes); return false; }
        if (!setFatX(prev, 0xFFFFFFFF)) return false;
        loc = first;
        return true;
    }

    void release(u64 loc, u64 bytes) {
        u32 c = (u32)loc;
        if (c < 2) return;
        u64 n = bytes ? (bytes + clusterBytes - 1) / clusterBytes : 1;
        if (loc & NOCHAIN) { for (u64 i = 0; i < n && c + i < clusters + 2; ++i) mark(c + (u32)i, false); return; }
        for (u32 g = 0; c >= 2 && c < clusters + 2 && g < clusters; ++g) {
            u32 nx = next(c);
            mark(c, false);
            setFatX(c, 0);
            if (!nx) break;
            c = nx;
        }
    }

    // first - с какого кластера файла начинать: большой файл пишется кусками (writePart).
    bool writeRun(u64 loc, Src& src, u64 len, u64 first = 0) {
        dsecLba = ~0ull;
        Cursor cur;
        u64 done = 0;
        for (u64 ci = 0; done < len; ++ci) {
            u32 c = clusterAt(loc, first + ci, &cur);
            if (!c) return false;
            u64 left = len - done;
            if (left >= clusterBytes) {
                u32 run = 1;
                if (loc & NOCHAIN) { u64 r = left / clusterBytes; u64 m = src.runMax(clusterBytes); run = (u32)(r > m ? m : r); }
                const u8* p = src.get(done, (u64)run * clusterBytes);
                if (!p || !d.write(clusLba(c), p, run * spc512)) return false;
                done += (u64)run * clusterBytes;
                ci += run - 1;
            } else {
                const u8* p = src.get(done, left);
                if (!p) return false;
                memset(clusBuf, 0, clusterBytes);
                memcpy(clusBuf, p, left);
                if (!d.write(clusLba(c), clusBuf, spc512)) return false;
                done = len;
            }
        }
        return true;
    }

    // Записи каталога. Размер корня не хранится: считаем по цепочке.
    u32 dirSlots(u64 loc, u64 size) {
        if (size) return (u32)(size / 32);
        u32 n = 0;
        for (u32 c = (u32)loc, g = 0; c && g < clusters; c = next(c), ++g) n += (u32)(clusterBytes / 32);
        return n;
    }

    bool slotSec(u64 loc, u32 slot, u64& sec, u32& off) {
        u32 epc = (u32)(clusterBytes / 32);
        Cursor cur;
        u32 c = clusterAt(loc, slot / epc, &cur);
        if (!c) return false;
        sec = clusLba(c) + ((slot % epc) * 32) / 512;
        off = (slot % 16) * 32;
        return true;
    }

    bool rdSlot(u64 loc, u32 slot, u8* e) {
        u64 sec; u32 off;
        if (!slotSec(loc, slot, sec, off)) return false;
        if (sec != dsecLba) { if (!d.read(sec, dsec, 1)) { dsecLba = ~0ull; return false; } dsecLba = sec; }
        memcpy(e, dsec + off, 32);
        return true;
    }

    bool wrSlot(u64 loc, u32 slot, const u8* e) {
        u64 sec; u32 off;
        if (!slotSec(loc, slot, sec, off)) return false;
        if (sec != dsecLba) { if (!d.read(sec, dsec, 1)) { dsecLba = ~0ull; return false; } dsecLba = sec; }
        memcpy(dsec + off, e, 32);
        if (d.write(sec, dsec, 1)) return true;
        dsecLba = ~0ull;
        return false;
    }

    static u16 setSum(const u8* set, int n) {
        u16 s = 0;
        for (int i = 0; i < n * 32; ++i) { if (i == 2 || i == 3) continue; s = (u16)(((s & 1) ? 0x8000 : 0) + (s >> 1) + set[i]); }
        return s;
    }

    u16 nameHash(const u16* w, int n) {
        u16 h = 0;
        for (int i = 0; i < n; ++i) {
            u16 c = up[w[i]];
            h = (u16)(((h & 1) ? 0x8000 : 0) + (h >> 1) + (c & 0xFF));
            h = (u16)(((h & 1) ? 0x8000 : 0) + (h >> 1) + (c >> 8));
        }
        return h;
    }

    // Набор записей (0x85 + вторичные) по номеру первой.
    bool readSet(u64 loc, u32 slot, u8* set, int& n) {
        if (!rdSlot(loc, slot, set) || set[0] != 0x85) return false;
        n = 1 + set[1];
        if (n < 3 || n > 19) return false;
        for (int i = 1; i < n; ++i) if (!rdSlot(loc, slot + (u32)i, set + i * 32)) return false;
        return set[32] == 0xC0;
    }

    bool writeSet(u64 loc, u32 slot, u8* set, int n) {
        wr16(set + 2, setSum(set, n));
        for (int i = 0; i < n; ++i) if (!wrSlot(loc, slot + (u32)i, set + i * 32)) return false;
        return true;
    }

    // Каталог вырос на кластер: обновить его поток в родителе (или цепочку корня).
    bool growDir(Dir& dr) {
        u32 nc = 0;
        u64 have = dr.root ? (u64)dirSlots(dr.loc, 0) * 32 : dr.size;
        u32 ncl = (u32)(have / clusterBytes);
        if (!dr.root && (dr.loc & NOCHAIN)) {
            u32 f = (u32)dr.loc;
            if (f + ncl < clusters + 2 && !used(f + ncl)) { nc = f + ncl; mark(nc, true); }
            else {
                for (u32 i = 0; i + 1 < ncl; ++i) if (!setFatX(f + i, f + i + 1)) return false;
                if (!setFatX(f + ncl - 1, 0xFFFFFFFF)) return false;
                dr.loc = f;
            }
        }
        if (!nc) {
            u32 c = findRun(1);
            if (!c) return false;
            mark(c, true);
            u32 last = (u32)dr.loc;
            for (u32 g = 0; next(last) && g < clusters; ++g) last = next(last);
            if (!setFatX(last, c) || !setFatX(c, 0xFFFFFFFF)) return false;
            nc = c;
        }
        memset(clusBuf, 0, clusterBytes);
        dsecLba = ~0ull;
        if (!d.write(clusLba(nc), clusBuf, spc512)) return false;
        if (dr.root) return true;
        dr.size = have + clusterBytes;
        u8 set[19 * 32]; int n;
        if (!readSet(dr.parentLoc, dr.slot, set, n)) return false;
        u8* st = set + 32;
        st[1] = (u8)((st[1] & ~2) | ((dr.loc & NOCHAIN) ? 2 : 0) | 1);
        wr64(st + 8, dr.size); wr64(st + 24, dr.size);
        return writeSet(dr.parentLoc, dr.slot, set, n);
    }

    bool freeSlots(Dir& dr, int n, u32& first) {
        for (int round = 0; round < 64; ++round) {
            u32 total = dirSlots(dr.loc, dr.root ? 0 : dr.size);
            u32 run = 0;
            u8 e[32];
            for (u32 i = 0; i < total; ++i) {
                if (!rdSlot(dr.loc, i, e)) return false;
                if (!(e[0] & 0x80)) { if (!run) first = i; if (++run == (u32)n) return true; }
                else run = 0;
            }
            if (!growDir(dr)) return false;
        }
        return false;
    }

    bool sameUp(const u16* a, int an, const u16* b, int bn) {
        if (an != bn) return false;
        for (int i = 0; i < an; ++i) if (up[a[i]] != up[b[i]]) return false;
        return true;
    }

    bool existsIn(Dir& dr, const u16* w, int wn, u32 skip) {
        u32 total = dirSlots(dr.loc, dr.root ? 0 : dr.size);
        u8 e[32];
        for (u32 i = 0; i < total; ++i) {
            if (!rdSlot(dr.loc, i, e)) return true;
            if (e[0] == 0) return false;
            if (e[0] != 0x85 || i == skip) continue;
            u8 set[19 * 32]; int n;
            if (!readSet(dr.loc, i, set, n)) continue;
            u16 nm[255]; int len = set[32 + 3], k = 0;
            for (int s = 2; s < n && k < len; ++s) for (int q = 0; q < 15 && k < len; ++q) nm[k++] = rd16(set + s * 32 + 2 + q * 2);
            if (sameUp(nm, k, w, wn)) return true;
            i += (u32)n - 1;
        }
        return false;
    }

    static bool badW(u16 c) { return c < 32 || c == '"' || c == '*' || c == '/' || c == ':' || c == '<' || c == '>' || c == '?' || c == '\\' || c == '|'; }

    int nameW(const char* name, u16* w) {
        int wn = toUtf16(name, w, 255);
        if (!wn || name[strlen(name) - 1] == ' ' || name[strlen(name) - 1] == '.' || !strcmp(name, ".") || !strcmp(name, "..")) return 0;
        for (int i = 0; i < wn; ++i) if (badW(w[i])) return 0;
        u16 t[256]; if (toUtf16(name, t, 256) > 255) return 0;
        return wn;
    }

    // Собрать набор записей: file + stream + имена. Поля времени и атрибуты берутся из base, если есть.
    int buildSet(u8* set, const u16* w, int wn, const u8* base) {
        int nn = (wn + 14) / 15, n = 2 + nn;
        memset(set, 0, (u64)n * 32);
        if (base) memcpy(set, base, 64);
        set[0] = 0x85; set[1] = (u8)(n - 1);
        set[32] = 0xC0;
        set[32 + 3] = (u8)wn;
        wr16(set + 32 + 4, nameHash(w, wn));
        for (int k = 0; k < nn; ++k) {
            u8* e = set + (2 + k) * 32;
            e[0] = 0xC1;
            for (int q = 0; q < 15; ++q) { int idx = k * 15 + q; wr16(e + 2 + q * 2, idx < wn ? w[idx] : 0); }
        }
        return n;
    }

    void stamp(u8* fe, bool created) {
        u16 date, time; dosNow(date, time, false);
        u32 ts = ((u32)date << 16) | time;
        if (created) { wr32(fe + 8, ts); fe[20] = 0; fe[22] = ZONE_VALID; }
        wr32(fe + 12, ts); wr32(fe + 16, ts); fe[21] = 0; fe[23] = fe[24] = ZONE_VALID;
    }

    bool create(Dir& dr, const char* name, bool isDir, u64& loc, u64& size, u32& slot) override {
        RGuard g(lk);
        if (!writable() || !loadWrite()) return false;
        u16 w[255];
        int wn = nameW(name, w);
        if (!wn || existsIn(dr, w, wn, ~0u)) return false;
        u8 set[19 * 32];
        int n = buildSet(set, w, wn, nullptr);
        wr16(set + 4, isDir ? 0x10 : 0x20);
        stamp(set, true);
        loc = 0; size = 0;
        set[32 + 1] = 1;
        if (isDir) {
            if (!alloc(1, loc)) { flushBitmap(); return false; }
            memset(clusBuf, 0, clusterBytes);
            dsecLba = ~0ull;
            if (!d.write(clusLba((u32)loc), clusBuf, spc512)) { release(loc, clusterBytes); flushBitmap(); return false; }
            size = clusterBytes;
            set[32 + 1] = (u8)(1 | ((loc & NOCHAIN) ? 2 : 0));
            wr32(set + 32 + 20, (u32)loc);
            wr64(set + 32 + 8, size); wr64(set + 32 + 24, size);
        }
        bool ok = flushBitmap() && freeSlots(dr, n, slot) && writeSet(dr.loc, slot, set, n);
        if (!ok && isDir) release(loc, clusterBytes);
        return flushBitmap() && ok;
    }

    bool writeFile(Dir& dr, u32 slot, u64& loc, const void* data, u64 len) override {
        Src src; src.mem = static_cast<const u8*>(data);
        return writeImpl(dr, slot, loc, src, len);
    }

    bool writeStream(Dir& dr, u32 slot, u64& loc, u64 len, ReadFn fn, void* ctx) override {
        Src src; src.fn = fn; src.ctx = ctx;
        src.cap = clusterBytes > (1u << 20) ? clusterBytes : (1u << 20);
        src.buf = (u8*)heap::kmalloc(src.cap);
        if (!src.buf) return false;
        bool ok = writeImpl(dr, slot, loc, src, len);
        heap::kfree(src.buf);
        return ok;
    }

    bool writeImpl(Dir& dr, u32 slot, u64& loc, Src& src, u64 len) {
        RGuard g(lk);
        if (!writable() || !loadWrite()) return false;
        u8 set[19 * 32]; int n;
        if (!readSet(dr.loc, slot, set, n) || (rd16(set + 4) & 0x10)) return false;
        u8* st = set + 32;
        u64 oldLoc = rd32(st + 20) | ((st[1] & 2) ? NOCHAIN : 0), oldLen = rd64(st + 24);
        u32 ncl = (u32)((len + clusterBytes - 1) / clusterBytes);
        u64 nl = 0;
        if (ncl && !alloc(ncl, nl)) { flushBitmap(); return false; }
        if (ncl && (!writeRun(nl, src, len) || !flushBitmap())) { release(nl, len); flushBitmap(); return false; }
        st[1] = (u8)(1 | ((nl & NOCHAIN) ? 2 : 0));
        wr32(st + 20, (u32)nl);
        wr64(st + 8, len); wr64(st + 24, len);
        wr16(set + 4, (u16)(rd16(set + 4) | 0x20));
        stamp(set, false);
        if (!writeSet(dr.loc, slot, set, n)) { if (ncl) release(nl, len); flushBitmap(); return false; }
        if ((u32)oldLoc >= 2) release(oldLoc, oldLen);
        loc = nl;
        return flushBitmap();
    }

    // Большой файл по частям: место сразу, данные кусками под замком тома, запись в
    // каталоге в конце. Общий замок ФС на время записи никому не нужен.
    bool reserve(u64 len, u64& loc) override {
        RGuard g(lk);
        if (!writable() || !loadWrite()) return false;
        u32 ncl = (u32)((len + clusterBytes - 1) / clusterBytes);
        if (!alloc(ncl, loc)) { flushBitmap(); return false; }
        return flushBitmap();
    }

    bool writePart(u64 loc, u64 off, const void* data, u64 n) override {
        if (off % clusterBytes) return false;
        RGuard g(lk);
        Src src; src.mem = static_cast<const u8*>(data);
        return writeRun(loc, src, n, off / clusterBytes);
    }

    bool commit(Dir& dr, u32 slot, u64 loc, u64 len) override {
        RGuard g(lk);
        u8 set[19 * 32]; int n;
        if (!readSet(dr.loc, slot, set, n) || (rd16(set + 4) & 0x10)) return false;
        u8* st = set + 32;
        u64 oldLoc = rd32(st + 20) | ((st[1] & 2) ? NOCHAIN : 0), oldLen = rd64(st + 24);
        st[1] = (u8)(1 | ((loc & NOCHAIN) ? 2 : 0));
        wr32(st + 20, (u32)loc);
        wr64(st + 8, len); wr64(st + 24, len);
        wr16(set + 4, (u16)(rd16(set + 4) | 0x20));
        stamp(set, false);
        if (!writeSet(dr.loc, slot, set, n)) return false;
        if ((u32)oldLoc >= 2 && oldLoc != loc) release(oldLoc, oldLen);
        return true;                                     // карту допишет settle
    }
    bool settle() override { RGuard g(lk); return flushBitmap(); }

    void unreserve(u64 loc, u64 len) override {
        RGuard g(lk);
        if ((u32)loc >= 2) release(loc, len);
        flushBitmap();
    }

    bool killSet(u64 loc, u32 slot, int n) {
        u8 e[32];
        for (int i = 0; i < n; ++i) {
            if (!rdSlot(loc, slot + (u32)i, e)) return false;
            e[0] &= 0x7F;
            if (!wrSlot(loc, slot + (u32)i, e)) return false;
        }
        return true;
    }

    bool freeTree(u64 loc, u64 size, int depth) {
        if (depth > 32) return false;
        u32 total = dirSlots(loc, size);
        u8 e[32];
        for (u32 i = 0; i < total; ++i) {
            if (!rdSlot(loc, i, e)) return false;
            if (e[0] == 0) break;
            if (e[0] != 0x85) continue;
            u8 set[19 * 32]; int n;
            if (!readSet(loc, i, set, n)) continue;
            u8* st = set + 32;
            u64 cl = rd32(st + 20) | ((st[1] & 2) ? NOCHAIN : 0), ln = rd64(st + 24);
            if ((rd16(set + 4) & 0x10) && (u32)cl >= 2 && !freeTree(cl, ln, depth + 1)) return false;
            if ((u32)cl >= 2) release(cl, ln);
            i += (u32)n - 1;
        }
        return true;
    }

    bool remove(Dir& dr, u32 slot) override {
        RGuard g(lk);
        if (!writable() || !loadWrite()) return false;
        u8 set[19 * 32]; int n;
        if (!readSet(dr.loc, slot, set, n)) return false;
        u8* st = set + 32;
        u64 cl = rd32(st + 20) | ((st[1] & 2) ? NOCHAIN : 0), ln = rd64(st + 24);
        if ((rd16(set + 4) & 0x10) && (u32)cl >= 2 && !freeTree(cl, ln, 0)) { flushBitmap(); return false; }
        if (!killSet(dr.loc, slot, n)) { flushBitmap(); return false; }
        if ((u32)cl >= 2) release(cl, ln);
        return flushBitmap();
    }

    bool rename(Dir& dr, u32 slot, Dir& nd, const char* name, u32& newSlot) override {
        RGuard g(lk);
        if (!writable() || !loadWrite()) return false;
        u16 w[255];
        int wn = nameW(name, w);
        if (!wn) return false;
        u8 set[19 * 32]; int n;
        if (!readSet(dr.loc, slot, set, n)) return false;
        bool same = nd.loc == dr.loc && nd.root == dr.root;
        if (existsIn(nd, w, wn, same ? slot : ~0u)) return false;
        u8 base[64]; memcpy(base, set, 64);
        u8 ns[19 * 32];
        int nn = buildSet(ns, w, wn, base);
        if (!freeSlots(nd, nn, newSlot) || !writeSet(nd.loc, newSlot, ns, nn)) { flushBitmap(); return false; }
        if (same) { dr.loc = nd.loc; dr.size = nd.size; }
        if (!killSet(dr.loc, slot, n)) { flushBitmap(); return false; }
        return flushBitmap();
    }

};
}

int detect(int dev, u64 first, u64 count) {
    u8 bs[512];
    if (!count || !blk::readDev(dev, first, bs, 1)) return FS_NONE;
    if (!memcmp(bs + 3, "EXFAT   ", 8)) return FS_EXFAT;
    if (!memcmp(bs + 3, "NTFS    ", 8)) return FS_NTFS;
    bool sig = bs[510] == 0x55 && bs[511] == 0xAA;
    bool jmp = bs[0] == 0xEB || bs[0] == 0xE9;
    u16 bps = rd16(bs + 11);
    if (jmp && (bps == 512 || bps == 1024 || bps == 2048 || bps == 4096) && bs[13] && bs[16] && (sig || !memcmp(bs + 54, "FAT", 3) || !memcmp(bs + 82, "FAT", 3))) {
        if (!memcmp(bs + 82, "FAT32", 5)) return FS_FAT32;
        if (!memcmp(bs + 54, "FAT12", 5)) return FS_FAT12;
        if (!memcmp(bs + 54, "FAT16", 5)) return FS_FAT16;
        return rd16(bs + 22) ? FS_FAT16 : FS_FAT32;
    }
    if (bs[0] == 'Y' && bs[1] == 'V' && bs[2] == 'K') return FS_YVAK;
    u8 s2[512];
    if (count > 3 && blk::readDev(dev, first + 2, s2, 1) && s2[56] == 0x53 && s2[57] == 0xEF) return FS_EXT;
    if (count > 65 && blk::readDev(dev, first + 64, s2, 1) && !memcmp(s2 + 1, "CD001", 5)) return FS_ISO;
    if (count > 128 && blk::readDev(dev, first + 128, s2, 1) && !memcmp(s2 + 64, "_BHRfS_M", 8)) return FS_BTRFS;
    if (!memcmp(bs, "XFSB", 4)) return FS_XFS;
    for (int i = 0; i < 512; ++i) if (bs[i]) return FS_UNKNOWN;
    return FS_NONE;
}

Volume* open(int dev, u64 first, u64 count) {
    u8 bs[512];
    if (!blk::readDev(dev, first, bs, 1)) return nullptr;
    int t = detect(dev, first, count);
    if (t == FS_EXT) return openExt(dev, first, count);
    if (t == FS_NTFS) return openNtfs(dev, first, count);
    if (t == FS_ISO) return openIso(dev, first, count);
    if (t == FS_BTRFS) return openBtrfs(dev, first, count);
    if (t == FS_XFS) return openXfs(dev, first, count);
    if (t == FS_EXFAT) {
        ExFat* v = new ExFat();
        v->d = Disk{ dev, first, count };
        v->dev = dev; v->first = first; v->count = count;
        if (v->init(bs)) return v;
        delete v;
        return nullptr;
    }
    if (t == FS_FAT12 || t == FS_FAT16 || t == FS_FAT32) {
        Fat* v = new Fat();
        v->d = Disk{ dev, first, count };
        v->dev = dev; v->first = first; v->count = count;
        if (v->init(bs)) return v;
        delete v;
    }
    return nullptr;
}
}
