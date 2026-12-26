// ЫвакОС - чужие файловые системы на разделах дисков (флешки, вторые диски).

#pragma once
#include "../types.h"

namespace yvak::vol {
enum FsType { FS_NONE, FS_FAT12, FS_FAT16, FS_FAT32, FS_EXFAT, FS_NTFS, FS_EXT, FS_ISO, FS_BTRFS, FS_XFS, FS_YVAK, FS_UNKNOWN };
const char* fsName(int t);
// Умеем открыть и показать в Файлах (на запись только FAT и exFAT).
inline bool readable(int t) { return t >= FS_FAT12 && t <= FS_XFS; }

struct Entry {
    char name[256];
    bool dir;
    bool hidden;
    yvak::u64 size;
    yvak::u32 mtime;
    yvak::u64 loc;
    yvak::u32 slot;
};

struct Cursor {
    yvak::u64 index = ~0ull;
    yvak::u32 cluster = 0;
};

using EntryFn = bool (*)(void* ctx, const Entry& e);
// Источник данных для потоковой записи: заполнить buf байтами [off, off+n).
using ReadFn = bool (*)(void* ctx, yvak::u64 off, void* buf, yvak::u64 n);

// Каталог для записи: где он лежит и где его собственная запись в родителе.
struct Dir {
    yvak::u64 loc = 0, size = 0;
    bool root = true;
    yvak::u64 parentLoc = 0, parentSize = 0;
    yvak::u32 slot = 0;
};

class Volume {
public:
    virtual ~Volume() {}
    int dev = -1;
    yvak::u64 first = 0, count = 0;
    int type = FS_NONE;
    char label[64] = {};
    yvak::u64 clusterBytes = 0;

    virtual yvak::u64 rootLoc() = 0;
    virtual yvak::u64 rootSize() { return 0; }

    virtual bool list(yvak::u64 loc, yvak::u64 dirSize, EntryFn fn, void* ctx) = 0;

    virtual yvak::i64 read(yvak::u64 loc, yvak::u64 fileSize, yvak::u64 off, void* buf, yvak::u64 len, Cursor* cur) = 0;
    virtual yvak::u64 totalBytes() = 0;
    virtual yvak::u64 freeBytes() = 0;
    // Чтение под своим замком, общий замок ФС ему не нужен (корень Linux: только чтение,
    // не отключается). Остальные тома делят кэши и курсоры и читаются под treeLock.
    virtual bool selfLocked() { return false; }

    // Запись. slot - номер записи в каталоге (из Entry). Каталог может вырасти: loc и size в Dir обновятся.
    bool readOnlyMount = false;
    virtual bool writable() { return false; }
    virtual bool create(Dir& dir, const char* name, bool isDir, yvak::u64& loc, yvak::u64& size, yvak::u32& slot) { (void)dir; (void)name; (void)isDir; (void)loc; (void)size; (void)slot; return false; }
    virtual bool writeFile(Dir& dir, yvak::u32 slot, yvak::u64& loc, const void* data, yvak::u64 len) { (void)dir; (void)slot; (void)loc; (void)data; (void)len; return false; }
    virtual bool writeStream(Dir& dir, yvak::u32 slot, yvak::u64& loc, yvak::u64 len, ReadFn fn, void* ctx) { (void)dir; (void)slot; (void)loc; (void)len; (void)fn; (void)ctx; return false; }
    // Большой файл по частям, без общего замка ФС (сейчас только exFAT): reserve занимает
    // место, writePart пишет кусок (off кратно кластеру), commit вешает его на запись slot,
    // unreserve отдаёт место, если копирование не дошло до конца.
    virtual bool reserve(yvak::u64 len, yvak::u64& loc) { (void)len; (void)loc; return false; }
    virtual bool writePart(yvak::u64 loc, yvak::u64 off, const void* data, yvak::u64 n) { (void)loc; (void)off; (void)data; (void)n; return false; }
    virtual bool commit(Dir& dir, yvak::u32 slot, yvak::u64 loc, yvak::u64 len) { (void)dir; (void)slot; (void)loc; (void)len; return false; }
    virtual void unreserve(yvak::u64 loc, yvak::u64 len) { (void)loc; (void)len; }
    virtual bool remove(Dir& dir, yvak::u32 slot) { (void)dir; (void)slot; return false; }
    virtual bool rename(Dir& dir, yvak::u32 slot, Dir& newDir, const char* name, yvak::u32& newSlot) { (void)dir; (void)slot; (void)newDir; (void)name; (void)newSlot; return false; }
};

int  detect(int dev, yvak::u64 first, yvak::u64 count);

Volume* open(int dev, yvak::u64 first, yvak::u64 count);
// Файловые системы только для чтения, каждая в своём файле.
Volume* openExt(int dev, yvak::u64 first, yvak::u64 count);
Volume* openNtfs(int dev, yvak::u64 first, yvak::u64 count);
Volume* openIso(int dev, yvak::u64 first, yvak::u64 count);
Volume* openBtrfs(int dev, yvak::u64 first, yvak::u64 count);
Volume* openXfs(int dev, yvak::u64 first, yvak::u64 count);
}
