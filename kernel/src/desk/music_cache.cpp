// ЫвакОС - кеш медиатеки (см. music_cache.hpp).
#include "music_cache.hpp"
#include "fileutil.hpp"
#include "../apps/shell.hpp"
#include "../fs/mount.hpp"
#include "../lib/klog.hpp"
#include "../lib/mutex.hpp"
#include "../media/media.hpp"
#include "../ui/deflate.hpp"

namespace yvak::desk::musiccache {
namespace {
constexpr int MAX = 8192, SLOTS = MAX * 2;
constexpr char FILE_NAME[] = "/.ывак/музыка.кеш";

Mutex g_lock;
Entry* g_e = nullptr;
int g_n = 0, g_cap = 0;
i32* g_slot = nullptr;                           // хеш пути -> номер записи + 1
bool g_dirty = false;
char g_home[128] = "";                           // чей кеш в памяти

void scopy(char* d, const char* s, int cap) {
    int i = 0;
    for (; s[i] && i < cap - 1; ++i) d[i] = s[i];
    while (i > 0 && s[i] && ((u8)s[i] & 0xC0) == 0x80) --i;              // букву пополам не резать
    d[i] = 0;
}
void cat(char* d, const char* s, int cap) { const int n = (int)strlen(d); scopy(d + n, s, cap - n); }

u32 hashOf(const char* s) { u32 h = 2166136261u; for (; *s; ++s) h = (h ^ (u8)*s) * 16777619u; return h; }

int indexOf(const char* path) {
    if (!g_slot) return -1;
    for (u32 h = hashOf(path) % SLOTS; g_slot[h]; h = (h + 1) % SLOTS) if (!strcmp(g_e[g_slot[h] - 1].path, path)) return g_slot[h] - 1;
    return -1;
}

Entry* add(const char* path) {
    if (g_n >= MAX || !g_slot) return nullptr;
    if (g_n == g_cap) {
        const int cap = g_cap ? g_cap * 2 : 256;
        Entry* e = static_cast<Entry*>(allocBytes(sizeof(Entry) * (u64)cap));
        if (!e) return nullptr;
        if (g_n) memcpy(e, g_e, sizeof(Entry) * (u64)g_n);
        freeBytes(g_e);
        g_e = e; g_cap = cap;
    }
    u32 h = hashOf(path) % SLOTS;
    while (g_slot[h]) h = (h + 1) % SLOTS;
    g_slot[h] = ++g_n;
    return &g_e[g_n - 1];
}

void load(const char* path) {
    fs::Node* f = fs::lookup(path, nullptr);
    const u64 size = f && !f->isDir ? fs::sizeOf(f) : 0;
    if (size < HEAD || size > (u64)HEAD + (u64)MAX * MAX_ENTRY) return;
    u8* d = static_cast<u8*>(allocBytes(size));
    if (!d) return;
    if (fs::readAt(f, 0, d, size) == (i64)size && !memcmp(d, "YMC1", 4)) {
        Reader r{ d, (u32)size }; r.n = 4;
        const u32 count = (u32)r.num(4), crc = (u32)r.num(4);
        static Entry e;                          // под g_lock
        if (crc == deflate::crc32(d + HEAD, size - HEAD))
            for (u32 i = 0; i < count && r.entry(e); ++i)
                if (indexOf(e.path) < 0) if (Entry* to = add(e.path)) *to = e;
    }
    freeBytes(d);
}

// Кеш текущего пользователя. Сменился - прежний забываем.
bool ready() {
    if (!shell::hasUser()) return false;
    if (g_slot && !strcmp(g_home, shell::userHome())) return true;
    if (!g_slot) g_slot = static_cast<i32*>(allocBytes(sizeof(i32) * SLOTS));
    if (!g_slot) return false;
    memset(g_slot, 0, sizeof(i32) * SLOTS);
    g_n = 0; g_dirty = false;
    scopy(g_home, shell::userHome(), sizeof(g_home));
    char p[192]; scopy(p, g_home, sizeof(p)); cat(p, FILE_NAME, sizeof(p));
    load(p);
    return true;
}
}

bool next(int& i, Entry& e, fs::Node*& node) {
    for (;;) {
        {
            MutexGuard g(g_lock);
            if (!ready() || i >= g_n) return false;
            e = g_e[i++];
        }
        if (e.bad) continue;
        node = fs::lookup(e.path, nullptr);       // читает только папки с музыкой
        if (node && !node->isDir && !fs::gone(node) && fs::sizeOf(node) == e.size && node->mtime == e.mtime) return true;
    }
}

namespace {
bool find(fs::Node* f, Entry& e) {
    char p[sizeof(e.path)];
    fs::pathOf(f, p, sizeof(p));
    MutexGuard g(g_lock);
    const int i = ready() ? indexOf(p) : -1;
    if (i < 0 || g_e[i].size != fs::sizeOf(f) || g_e[i].mtime != f->mtime) return false;
    e = g_e[i];
    return true;
}

void put(fs::Node* f, Entry& e) {                // путь, размер и дату ставит сама
    fs::pathOf(f, e.path, sizeof(e.path));
    if (strlen(e.path) >= sizeof(e.path) - 1) return;                    // путь обрезан, узнать файл не сможем
    e.size = fs::sizeOf(f); e.mtime = f->mtime;
    MutexGuard g(g_lock);
    if (!ready()) return;
    const int i = indexOf(e.path);
    Entry* to = i >= 0 ? &g_e[i] : add(e.path);
    if (!to) return;
    *to = e;
    g_dirty = true;
}

enum Fresh { SOUND, NOT_SOUND, UNREADABLE };
Fresh readFile(fs::Node* f, Entry& e) {
    memset(&e, 0, sizeof(e));
    media::Source* s = media::fsrc::openNode(f);
    if (!s) return UNREADABLE;
    media::Tags t;
    media::readTags(s, f->name, t, false);
    u64 ms = t.durationMs;
    if (!ms) {
        media::Decoder* d = media::open(s, f->name);
        if (!d) { delete s; return NOT_SOUND; }
        if (d->rate) ms = d->totalFrames * 1000 / d->rate;
        delete d;
    }
    delete s;
    scopy(e.title, t.title[0] ? t.title : f->name, sizeof(e.title));
    scopy(e.artist, t.artist, sizeof(e.artist));
    scopy(e.album, t.album[0] ? t.album : (f->parent ? f->parent->name : ""), sizeof(e.album));
    e.ms = (u32)ms;
    e.no = (u16)(t.track > 0 && t.track < 10000 ? t.track : 0);
    e.year = (u16)(t.year > 0 && t.year < 10000 ? t.year : 0);
    return SOUND;
}
}

bool look(fs::Node* f, Entry& e) { return find(f, e) ? !e.bad : readFile(f, e) == SOUND; }

bool read(fs::Node* f, Entry& e) {
    if (find(f, e)) return !e.bad;
    const Fresh r = readFile(f, e);
    e.bad = r != SOUND;
    // Не открылся вовсе - виновата, может быть, флешка, а не файл: такое не запоминаем.
    if (r != UNREADABLE && !fs::gone(f)) put(f, e);
    return !e.bad;
}

void save() {
    MutexGuard g(g_lock);
    if (!g_dirty || !ready() || !g_dirty) return;
    g_dirty = false;
    const u64 cap = (u64)HEAD + (u64)g_n * MAX_ENTRY;
    u8* d = static_cast<u8*>(allocBytes(cap));
    if (!d) return;
    Writer w{ d, (u32)cap };
    w.n = HEAD;
    u32 kept = 0;
    for (int i = 0; i < g_n; ++i) {
        // Файла нет, а его диск на месте - значит, удалили. Вынутую флешку помним.
        const char* p = g_e[i].path;
        if (!fs::lookup(p, nullptr)) {
            char root[256]; int k = 0, slashes = 0;
            for (; p[k] && k < 255; ++k) { if (p[k] == '/' && ++slashes == 3) break; root[k] = p[k]; }
            root[k] = 0;
            if (strncmp(p, "/media/", 7) || fs::lookup(root, nullptr)) continue;
        }
        w.entry(g_e[i]); ++kept;
    }
    const u32 n = w.n;
    w.n = 0;
    w.num(0x31434D59, 4);                                                 // YMC1
    w.num(kept, 4); w.num(deflate::crc32(d + HEAD, n - HEAD), 4);
    char path[192]; scopy(path, g_home, sizeof(path)); cat(path, FILE_NAME, sizeof(path));
    if (w.ok && fs::writePath(path, reinterpret_cast<const char*>(d), n)) klog::f("медиатека: в кеше треков %u\n", kept);
    freeBytes(d);
}
}
