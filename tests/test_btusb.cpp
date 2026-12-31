// Адаптер Bluetooth на USB: узнавание по описанию и сборка пакетов из кусков.
#include <cassert>
#include <cstdio>
#include <cstring>
#include <vector>
#include "drivers/btusb.hpp"
using namespace yvak;
using V = std::vector<unsigned char>;

static V config(const V& cls, bool voice = true) {
    V c = { 9, 2, 0, 0, 2, 1, 0, 0xE0, 50,  9, 4, 0, 0, 3, cls[0], cls[1], cls[2], 0,
            7, 5, 0x81, 3, 16, 0, 1,  7, 5, 0x82, 2, 64, 0, 0,  7, 5, 0x02, 2, 64, 0, 0 };
    if (voice) for (int b : { 9, 4, 1, 0, 2, 0xE0, 1, 1, 0,  7, 5, 0x03, 1, 0, 0, 1,  7, 5, 0x83, 1, 0, 0, 1 }) c.push_back((unsigned char)b);
    c[2] = (unsigned char)c.size();
    return c;
}
static bool find(const V& c, int vid, V cls, btusb::Desc& d) { return btusb::parse(c.data(), (int)c.size(), (u16)vid, cls.data(), d); }

static void descriptors() {
    btusb::Desc d;
    assert(find(config({ 0xE0, 1, 1 }), 0x8087, { 0xE0, 1, 1 }, d));
    assert(d.evt == 1 && d.in == 2 && d.out == 2 && d.evtMps == 16 && d.inMps == 64 && d.iface == 0 && d.interval == 1);
    assert(find(config({ 0xFF, 1, 1 }), 0x0a5c, { 0xFF, 1, 1 }, d));      // Broadcom
    assert(!find(config({ 0xFF, 1, 1 }), 0x1234, { 0xFF, 1, 1 }, d));     // чужое со своим классом
    assert(find(config({ 0xE0, 1, 1 }), 0x0cf3, { 0, 0, 0 }, d));
    assert(!find(config({ 3, 1, 1 }), 0x413c, { 0, 0, 0 }, d));           // клавиатура
    assert(!find(config({ 8, 6, 0x50 }), 0x0951, { 0, 0, 0 }, d));        // флешка
    // Обрывы и мусор: не читать дальше конца (проверяет ASan), не зависать.
    const V full = config({ 0xE0, 1, 1 });
    for (size_t n = 0; n <= full.size(); ++n) { V c(full.begin(), full.begin() + (long)n); c.shrink_to_fit(); find(c, 0x8087, { 0xE0, 1, 1 }, d); }
    unsigned r = 7;
    for (int k = 0; k < 20000; ++k) { V c = full; for (int i = 0; i < 4; ++i) { r = r * 1103515245u + 12345u; c[(r >> 8) % c.size()] = (unsigned char)(r >> 20); } find(c, 0x8087, { 0xE0, 1, 1 }, d); }
    V zero(64, 0); assert(!find(zero, 0, { 0, 0, 0 }, d));
}

static void packets() {
    static btusb::Assembler a;
    V all; std::vector<V> want;
    for (int len : { 0, 1, 14, 30, 62, 255 }) { V p = { 0x0E, (unsigned char)len }; for (int i = 0; i < len; ++i) p.push_back((unsigned char)i); want.push_back(p); }
    // Событие идёт кусками по 16 байт, кратные длины не ждут следующего.
    for (auto& w : want) {
        int seen = 0;
        for (size_t at = 0; at < w.size(); at += 16) a.feed(w.data() + at, (int)(w.size() - at < 16 ? w.size() - at : 16), true, [&](const u8* p, int n) { ++seen; assert(V(p, p + n) == w); });
        assert(seen == 1);
    }
    V d = { 1, 0x20, 0, 2 }; d.resize(4 + 512, 0x55);                      // данные на 512 байт кусками по 64
    int seen = 0;
    for (size_t at = 0; at < d.size(); at += 64) a.feed(d.data() + at, (int)(d.size() - at < 64 ? d.size() - at : 64), false, [&](const u8* p, int n) { ++seen; assert(V(p, p + n) == d); });
    assert(seen == 1);
    // Два пакета в одном куске и заголовок, разрезанный пополам.
    const u8 two[] = { 0x0E, 1, 7, 0x0F, 2, 8, 9 }; seen = 0;
    a.feed(two, 4, true, [&](const u8*, int) { ++seen; }); assert(seen == 1);
    a.feed(two + 4, 3, true, [&](const u8* p, int n) { ++seen; assert(n == 4 && p[3] == 9); }); assert(seen == 2);
    // Невозможная длина сбрасывает сборку, следующий пакет цел.
    const u8 bad[] = { 1, 0x20, 0xFF, 0xFF, 1, 2 }; seen = 0;
    a.feed(bad, 6, false, [&](const u8*, int) { ++seen; }); assert(!seen);
    const u8 good[] = { 1, 0x20, 1, 0, 5 };
    a.feed(good, 5, false, [&](const u8*, int n) { ++seen; assert(n == 5); }); assert(seen == 1);
}
int main() { descriptors(); packets(); puts("btusb: ок"); }
