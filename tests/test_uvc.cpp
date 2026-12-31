// Проверка разбора USB-камер: описания, выбор режима, сборка кадров, JPEG без таблиц.
#include "../kernel/src/drivers/uvc.hpp"
#include <cstdio>
#include <cstdlib>
#include <vector>
using namespace yvak;
static int bad = 0;
#define CHECK(x) do { if (!(x)) { std::printf("НЕТ: %s, строка %d\n", #x, __LINE__); ++bad; } } while (0)
using V = std::vector<u8>;
static void add(V& v, V p) { p.insert(p.begin(), (u8)(p.size() + 1)); v.insert(v.end(), p.begin(), p.end()); }
static V frameDesc(u8 sub, u8 idx, int w, int h, std::vector<u32> iv) {
    V p{ 0x24, sub, idx, 0, (u8)w, (u8)(w >> 8), (u8)h, (u8)(h >> 8) };
    p.resize(20);
    auto p32 = [&](u32 x) { for (int i = 0; i < 4; ++i) p.push_back((u8)(x >> (i * 8))); };
    p32(iv[0]); p.push_back((u8)iv.size());
    for (u32 x : iv) p32(x);
    return p;
}
static V camera() {
    V c;
    add(c, { 2, 0, 0, 2, 1, 0, 0x80, 250 });
    add(c, { 4, 0, 0, 1, 14, 1, 0, 0 });
    add(c, { 0x24, 1, 0x10, 0x01, 13, 0, 0, 0, 0, 0, 1, 1 });
    add(c, { 4, 1, 0, 0, 14, 2, 0, 0 });
    add(c, { 0x24, 6, 1, 3, 0, 1, 0, 0, 0, 0 });
    add(c, frameDesc(7, 1, 640, 480, { 333333, 666666 }));
    add(c, frameDesc(7, 2, 1280, 720, { 166666, 333333 }));
    add(c, frameDesc(7, 3, 1920, 1080, { 333333 }));
    V u{ 0x24, 4, 2, 1, 'Y', 'U', 'Y', '2' }; u.resize(26); add(c, u);
    add(c, frameDesc(5, 1, 640, 480, { 333333 }));
    add(c, { 4, 1, 1, 1, 14, 2, 0, 0 }); add(c, { 5, 0x81, 5, 0x00, 0x02, 1 });
    add(c, { 4, 1, 2, 1, 14, 2, 0, 0 }); add(c, { 5, 0x81, 5, 0x00, 0x0C, 1 });
    add(c, { 4, 1, 3, 1, 14, 2, 0, 0 }); add(c, { 5, 0x81, 5, 0x00, 0x14, 1 });
    // второй поток, инфракрасный: не наш
    add(c, { 4, 2, 0, 0, 14, 2, 0, 0 });
    add(c, { 0x24, 6, 1, 1, 0, 1, 0, 0, 0, 0 });
    add(c, frameDesc(7, 1, 320, 240, { 333333 }));
    add(c, { 4, 2, 1, 1, 14, 2, 0, 0 }); add(c, { 5, 0x82, 5, 0x00, 0x04, 1 });
    return c;
}
int main() {
    V c = camera();
    uvc::Desc d;
    CHECK(uvc::parse(c.data(), (int)c.size(), d));
    CHECK(d.vcIf == 0 && d.vsIf == 1 && d.version == 0x110 && d.probeLen() == 34 && !d.bulk);
    CHECK(d.nframe == 4 && d.nalt == 3);
    CHECK(d.alt[0].bytes() == 512 && d.alt[1].bytes() == 2048 && d.alt[2].bytes() == 3072);
    int f = uvc::pick(d, 1280, 720);
    CHECK(f == 1 && d.frame[f].interval == 333333);          // 60 кадров не берём
    CHECK(d.frame[uvc::pick(d, 1920, 1080)].w == 1920);
    CHECK(uvc::pick(d, 100, 100) < 0);
    CHECK(uvc::pickAlt(d, 1000) == 1 && uvc::pickAlt(d, 0) == 2 && uvc::pickAlt(d, 9000) == 2);
    u8 pr[uvc::PROBE_15];
    uvc::fillProbe(pr, d.frame[f]);
    CHECK(pr[0] == 1 && pr[2] == 1 && pr[3] == 2 && uvc::le32(pr + 4) == 333333);

    // Обрезанные и испорченные описания: без выхода за край (ASan).
    for (size_t n = 0; n < c.size(); ++n) { V t(c.begin(), c.begin() + (long)n); uvc::parse(t.data(), (int)n, d); }
    std::srand(7);
    for (int k = 0; k < 20000; ++k) { V t = c; for (int j = 0; j < 6; ++j) t[(size_t)std::rand() % t.size()] = (u8)std::rand(); if (uvc::parse(t.data(), (int)t.size(), d)) { uvc::pick(d, 1280, 720); uvc::pickAlt(d, 700); } }

    // Сборка: конец кадра признаком, конец сменой чётности, ошибка, потеря, переполнение.
    V buf(16);
    std::vector<V> got;
    auto done = [&](const u8* p, u32 n) { got.emplace_back(p, p + n); };
    uvc::Assembler a;
    a.start(buf.data(), 16);
    auto send = [&](V p) { V x(p); a.packet(x.data(), (u32)x.size(), done); };
    send({ 2, 0, 1, 2 }); send({ 2, 0 }); send({ 2, 2, 3 });
    CHECK(got.size() == 1 && got[0] == (V{ 1, 2, 3 }));
    send({ 2, 1, 4 }); send({ 2, 0, 5 });
    CHECK(got.size() == 2 && got[1] == V{ 4 });
    send({ 2, 0x42, 6 }); CHECK(got.size() == 2 && a.broken == 1);
    send({ 2, 1, 7 }); a.lost(); send({ 2, 3, 8 }); CHECK(got.size() == 2 && a.broken == 2);
    V big(20, 9); big[0] = 2; big[1] = 0; send(big); send({ 2, 2, 1 }); CHECK(got.size() == 2);
    send({ 2, 3, 1 }); CHECK(got.size() == 3);
    send({ 9, 0, 1 }); send({ 0, 0 }); send({ 1 });          // кривые заголовки

    // JPEG без таблиц: добавлены перед SOS, хвост отрезан.
    V j{ 0xFF, 0xD8, 0xFF, 0xDB, 0, 3, 1, 0xFF, 0xDA, 0, 2, 5, 6, 7, 0xFF, 0xD9, 0, 0 };
    V out(1000);
    u32 n = uvc::fixJpeg(j.data(), (u32)j.size(), out.data(), 1000);
    CHECK(n == 16 + sizeof(uvc::DHT) && out[7] == 0xFF && out[8] == 0xC4 && out[n - 1] == 0xD9);
    V again(1000);
    CHECK(uvc::fixJpeg(out.data(), n, again.data(), 1000) == n);
    CHECK(!uvc::fixJpeg(j.data(), (u32)j.size(), out.data(), 100));
    CHECK(!uvc::fixJpeg(j.data(), 13, out.data(), 1000));     // оборван
    for (int k = 0; k < 20000; ++k) { V t = j; t[(size_t)std::rand() % t.size()] = (u8)std::rand(); uvc::fixJpeg(t.data(), (u32)t.size(), out.data(), 1000); }

    u8 yuv[] = { 235, 128, 16, 128 };
    u32 px[2];
    uvc::yuy2Row(yuv, px, 2);
    CHECK(px[0] == 0xFFFFFFFF && px[1] == 0xFF000000);
    std::printf(bad ? "test_uvc: провалов %d\n" : "test_uvc: ок\n", bad);
    return bad != 0;
}
