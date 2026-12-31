// История буфера обмена: порядок, повторы, булавки, предел памяти, файл закреплённого.
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>
#include "desk/clip_ring.hpp"

using namespace yvak;
using namespace yvak::desk;

static int fails = 0;
#define CHECK(c) do { if (!(c)) { printf("ПРОВАЛ %s:%d %s\n", __FILE__, __LINE__, #c); ++fails; } } while (0)

static ClipItem text(const std::string& s) { u8* d = (u8*)malloc(s.size()); memcpy(d, s.data(), s.size()); return { d, s.size() }; }
static ClipItem image(int w, int h, u8 fill) { u64 n = (u64)w * h * 4; u8* d = (u8*)malloc(n); memset(d, fill, n); return { d, n, w, h }; }
static std::string str(const ClipItem& i) { return std::string((const char*)i.data, i.len); }
static void* alloc(u64 n) { return malloc(n); }

int main() {
    {
        ClipRing r(free);
        r.add(text("раз")); r.add(text("два")); r.add(text("три"));
        CHECK(r.count() == 3 && str(r.at(0)) == "три" && str(r.at(2)) == "раз");
        r.setPinned(2, true);
        r.add(text("раз"));                                  // повтор: наверх и с булавкой
        CHECK(r.count() == 3 && str(r.at(0)) == "раз" && r.at(0).pinned && str(r.at(1)) == "три");
        r.clear(true);
        CHECK(r.count() == 1 && str(r.at(0)) == "раз");
        r.remove(5); r.remove(-1);
        r.clear(false);
        CHECK(r.count() == 0 && r.bytes() == 0);
    }
    {   // Вытесняется самое старое без булавки; закреплено всё - новое не влезает.
        ClipRing r(free);
        for (int i = 0; i < ClipRing::MAX; ++i) r.add(text(std::to_string(i)));
        r.setPinned(ClipRing::MAX - 1, true);
        r.add(text("новое"));
        CHECK(r.count() == ClipRing::MAX && str(r.at(ClipRing::MAX - 1)) == "0" && str(r.at(ClipRing::MAX - 2)) == "2");
        for (int i = 0; i < r.count(); ++i) r.setPinned(i, true);
        r.add(text("лишнее"));
        CHECK(r.count() == ClipRing::MAX && str(r.at(0)) == "новое");
        r.clear(false);
    }
    {   // Память: большие картинки выгоняют старые, но последняя остаётся всегда.
        ClipRing r(free);
        r.add(text("закреплено")); r.setPinned(0, true);
        for (int i = 0; i < 6; ++i) r.add(image(3000, 2000, (u8)i));
        CHECK(r.bytes() <= ClipRing::LIMIT && r.at(0).data[0] == 5);
        CHECK(str(r.at(r.count() - 1)) == "закреплено");
        r.add(image(6000, 5000, 9));
        CHECK(r.at(0).w == 6000);
        // Картинка и текст с одинаковыми байтами - разные записи.
        r.clear(false);
        r.add(image(1, 1, 'a')); r.add(text("aaaa"));
        CHECK(r.count() == 2);
        r.clear(false);
    }
    {   // Файл: туда и обратно, порядок тот же, картинок и незакреплённого в нём нет.
        ClipRing r(free), q(free);
        r.add(text("нижнее\nв две строки")); r.add(text("мимо")); r.add(image(2, 2, 1)); r.add(text("верхнее"));
        r.setPinned(0, true); r.setPinned(1, true); r.setPinned(3, true);
        std::vector<u8> f(r.save(nullptr));
        CHECK(r.save(f.data()) == f.size());
        q.load(f.data(), f.size(), alloc);
        CHECK(q.count() == 2 && str(q.at(0)) == "верхнее" && str(q.at(1)) == "нижнее\nв две строки" && q.at(0).pinned);
        // Любой обрезок и любой испорченный байт не выводят чтение за край (сторожит ASan).
        for (size_t n = 0; n < f.size(); ++n) {
            std::vector<u8> cut(f.begin(), f.begin() + (long)n), bad(f);
            ClipRing a(free), b(free);
            a.load(cut.data(), n, alloc); a.clear(false);
            bad[n] ^= 0x5A;
            b.load(bad.data(), bad.size(), alloc); b.clear(false);
        }
        const char huge[] = "YVAKCLIP 1\n999999999\nабв";
        ClipRing c(free); c.load((const u8*)huge, sizeof(huge) - 1, alloc);
        CHECK(c.count() == 0);
        r.clear(false); q.clear(false);
    }
    if (fails) { printf("cliphist: провалов %d\n", fails); return 1; }
    printf("cliphist: ok\n");
}
