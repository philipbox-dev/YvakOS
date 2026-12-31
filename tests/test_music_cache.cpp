// Проверка вида кеша медиатеки: записал и прочитал то же самое, испорченное не читается.
#include "../kernel/src/desk/music_cache_file.hpp"
#include <cstdio>
#include <vector>
using namespace yvak;
using namespace yvak::desk::musiccache;
static int bad = 0;
#define CHECK(x) do { if (!(x)) { printf("провал: %s:%d %s\n", __FILE__, __LINE__, #x); ++bad; } } while (0)

static Entry make(const char* path, const char* title) {
    Entry e; memset(&e, 0, sizeof(e));
    for (int i = 0; path[i]; ++i) e.path[i] = path[i];
    for (int i = 0; title[i]; ++i) e.title[i] = title[i];
    e.size = 5000000000ull; e.mtime = 814000000; e.ms = 215340; e.no = 7; e.year = 1987;
    return e;
}

int main() {
    std::vector<u8> d(4096);
    Entry a = make("/home/фил/Музыка/Группа крови.mp3", "Группа крови"), b = make("/media/FLASH/шум.wav", "");
    b.bad = true;
    Entry full = make("", "");
    memset(full.path, 'x', sizeof(full.path) - 1); memset(full.title, 'y', sizeof(full.title) - 1);
    memset(full.artist, 'z', sizeof(full.artist) - 1); memset(full.album, 'w', sizeof(full.album) - 1);
    Writer w{ d.data(), (u32)d.size() };
    w.entry(a); w.entry(b);
    const u32 two = w.n;
    w.entry(full);
    CHECK(w.ok && w.n - two <= MAX_ENTRY);
    Reader r{ d.data(), w.n };
    Entry e;
    CHECK(r.entry(e) && !memcmp(&e, &a, sizeof(e)));
    CHECK(r.entry(e) && e.bad && !strcmp(e.path, b.path) && !e.title[0]);
    CHECK(r.entry(e) && !strcmp(e.path, full.path) && !strcmp(e.album, full.album));
    CHECK(!r.entry(e));
    for (u32 cut = 0; cut < two; ++cut) {                    // обрезанный файл: ни одна запись не вылезает за край
        std::vector<u8> part(d.begin(), d.begin() + cut);
        Reader q{ part.data(), cut };
        int n = 0;
        while (q.entry(e)) ++n;
        CHECK(n < 2);
    }
    std::vector<u8> huge(NUMBERS + 1, 0);
    huge.back() = 255;                                       // строка длиннее, чем осталось
    Reader h{ huge.data(), (u32)huge.size() };
    CHECK(!h.entry(e));
    Writer small{ d.data(), 30 };
    small.entry(a);
    CHECK(!small.ok && small.n <= 30);
    printf(bad ? "кеш медиатеки: провалов %d\n" : "кеш медиатеки: ок\n", bad);
    return bad != 0;
}
