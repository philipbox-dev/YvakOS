// ЫвакОС - папка одним куском памяти: содержимое сейфа до шифрования.
// Без зависимостей от ядра (tests/test_bundle.cpp).
//
// "YBUNDLE1", дальше записи: вид 1 (1 папка, 2 файл, 0 конец), длина имени 2, права 2, время 4,
// размер 8, имя (путь от корня через "/"), данные. Папка всегда раньше своего содержимого.
#pragma once
#include "../types.h"

namespace yvak::bundle {
constexpr u64 MAGIC = 8, HEAD = 17;
constexpr int PATH_CAP = 1024;
enum Kind : u8 { IS_END = 0, IS_DIR = 1, IS_FILE = 2 };

struct Entry { u8 kind = IS_END; u16 mode = 0; u32 mtime = 0; u64 size = 0; char path[PATH_CAP] = {}; const u8* data = nullptr; };

// out = nullptr - только посчитать размер.
struct Writer {
    u8* out;
    u64 cap, at = 0;
    bool full = false;
    Writer(u8* o, u64 c) : out(o), cap(c) { raw("YBUNDLE1", MAGIC); }
    u8* room(u64 n) {
        if (out && (n > cap || at > cap - n)) { full = true; return nullptr; }
        u8* p = out ? out + at : nullptr;
        at += n;
        return p;
    }
    void raw(const void* s, u64 n) { if (u8* p = room(n)) __builtin_memcpy(p, s, n); }
    // Возвращает место под данные файла: копировать их дважды незачем.
    u8* put(Kind kind, const char* path, u16 mode, u32 mtime, u64 size) {
        u16 n = (u16)__builtin_strlen(path);
        raw(&kind, 1); raw(&n, 2); raw(&mode, 2); raw(&mtime, 4); raw(&size, 8); raw(path, n);
        return room(size);
    }
    void end() { put(IS_END, "", 0, 0, 0); }
};

// Имя из чужого файла не должно увести запись из сейфа.
inline bool goodPath(const char* p, u64 n) {
    if (!n || n >= PATH_CAP) return false;
    for (u64 i = 0, s = 0; i <= n; ++i) {
        if (i < n && p[i] != '/') { if ((u8)p[i] < 32) return false; continue; }
        u64 l = i - s;
        if (!l || l > 255 || (p[s] == '.' && (l == 1 || (l == 2 && p[s + 1] == '.')))) return false;
        s = i + 1;
    }
    return true;
}

enum Step { DONE, ITEM, BROKEN };
struct Reader {
    const u8* d;
    u64 n, at = 0;
    Reader(const u8* data, u64 len) : d(data), n(len) {}
    Step next(Entry& e) {
        if (!at) { if (n < MAGIC || __builtin_memcmp(d, "YBUNDLE1", MAGIC)) return BROKEN; at = MAGIC; }
        if (n - at < HEAD) return BROKEN;
        const u8* p = d + at;
        u16 l;
        e.kind = p[0];
        __builtin_memcpy(&l, p + 1, 2); __builtin_memcpy(&e.mode, p + 3, 2);
        __builtin_memcpy(&e.mtime, p + 5, 4); __builtin_memcpy(&e.size, p + 9, 8);
        at += HEAD;
        if (e.kind == IS_END) return DONE;
        if (e.kind > IS_FILE || (e.kind == IS_DIR && e.size) || n - at < l || !goodPath(reinterpret_cast<const char*>(d + at), l)) return BROKEN;
        __builtin_memcpy(e.path, d + at, l); e.path[l] = 0;
        at += l;
        if (n - at < e.size) return BROKEN;
        e.data = d + at;
        at += e.size;
        return ITEM;
    }
};
}
