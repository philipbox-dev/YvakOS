// ЫвакЛейер: точный режим возвращает звук бит в бит, перемотка попадает в тот же отсчёт,
// обычный режим шумит в меру, второй слой срезается, порченые файлы не роняют плеер.
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <algorithm>
#include <vector>
#include "media/ylayerenc.hpp"
using namespace yvak;
using namespace yvak::media;
namespace yvak::heap { void* kmalloc(u64 n) { return malloc(n ? n : 1); } void kfree(void* p) { free(p); } }
namespace yvak::media { Decoder* openYLayer(Source*); bool readYLayerTags(Source*, Tags&, bool); }

static int fails = 0;
#define CHECK(c) do { if (!(c)) { printf("ПРОВАЛ %s:%d %s\n", __FILE__, __LINE__, #c); ++fails; } } while (0)
typedef std::vector<i16> Pcm;                       // пары
struct Mem : Source, yl::Sink {
    std::vector<u8> d;
    i64 readAt(u64 off, void* b, u64 n) override { if (off >= d.size()) return 0; if (n > d.size() - off) n = d.size() - off; memcpy(b, &d[off], n); return (i64)n; }
    u64 size() override { return d.size(); }
    bool write(const void* p, u64 n) override { d.insert(d.end(), (const u8*)p, (const u8*)p + n); return true; }
    bool patch(u64 at, const void* p, u64 n) override { memcpy(&d[at], p, n); return true; }
};
static Mem pack(const Pcm& x, u32 rate, int ch, int quality, bool exact, const Tags* t = nullptr) {
    Mem m; yl::Encoder e;
    CHECK(e.begin(&m, rate, ch, quality, exact, t));
    const int n = (int)x.size() / 2;
    for (int i = 0; i < n;) { int k = 1 + rand() % 5000; if (k > n - i) k = n - i; CHECK(e.feed(&x[(size_t)i * 2], k)); i += k; }
    CHECK(e.finish());
    CHECK(e.bytes() == m.d.size());
    return m;
}
static Pcm unpack(Decoder* d, size_t limit = ~size_t(0)) {
    Pcm o, b(2 * 3000);
    while (o.size() < limit) { int n = d->decode(b.data(), 1 + rand() % 3000); if (n <= 0) break; o.insert(o.end(), b.begin(), b.begin() + n * 2); }
    return o;
}
static double noiseDb(const Pcm& a, const Pcm& b) {
    double s = 0, n = 0;
    for (size_t i = 0; i < a.size(); ++i) { s += (double)a[i] * a[i]; n += ((double)a[i] - b[i]) * ((double)a[i] - b[i]); }
    return 10 * log10((s + 1) / (n + 1));
}
static Pcm song(int frames, u32 rate, int ch) {
    Pcm x((size_t)frames * 2);
    for (int i = 0; i < frames; ++i) {
        const double t = (double)i / rate, beat = fmod(t, .4);
        const double hit = beat < .05 ? (rand() % 20001 - 10000) * exp(-beat * 90) : 0;
        const double l = 6000 * sin(6.2831853 * 220 * t) + 3000 * sin(6.2831853 * 1330 * t) + hit, r = l * .6 + 2500 * sin(6.2831853 * 587 * t);
        x[(size_t)i * 2] = yl::sat16((i64)l); x[(size_t)i * 2 + 1] = ch == 1 ? x[(size_t)i * 2] : yl::sat16((i64)r);
    }
    return x;
}

static void bitExact() {
    // Бит в бит на всём, что бывает: длины около границ кадра и пачки, моно, край шкалы, шум, тишина.
    const int F = yl::FRAME, G = yl::FRAME * yl::GROUP;
    const int LENGTHS[] = { 1, 100, F - 1, F, F + 1, 3 * F, G - 1, G, G + 1, G + F, 2 * G, 2 * G + 777 };
    for (int n : LENGTHS) for (int ch = 1; ch <= 2; ++ch) {
        Pcm x = song(n, 44100, ch);
        Mem m = pack(x, 44100, ch, 6, true);
        Decoder* d = openYLayer(&m);
        CHECK(d && d->totalFrames == (u64)n && d->channels == ch && d->rate == 44100);
        if (!d) continue;
        CHECK(unpack(d) == x);
        for (int k = 0; k < 6; ++k) {                   // перемотка внутри точного файла
            const size_t to = (size_t)(rand() % (n + 1));
            CHECK(d->seek(to));
            Pcm rest = unpack(d, 9000);
            CHECK(rest.size() >= std::min<size_t>(9000, x.size() - to * 2) && std::equal(rest.begin(), rest.end(), x.begin() + (long)to * 2));
        }
        delete d;
    }
    for (int kind = 0; kind < 3; ++kind) {
        Pcm x((size_t)(G + 5000) * 2);
        for (size_t i = 0; i < x.size(); ++i) x[i] = kind == 0 ? 0 : kind == 1 ? (i16)rand() : (i16)(i / 180 % 2 ? 32767 : -32768);
        Mem m = pack(x, 48000, 2, kind * 4 + 1, true);
        Decoder* d = openYLayer(&m); CHECK(d && unpack(d) == x); delete d;
    }
}

static void lossy() {
    const int F = yl::FRAME, G = yl::FRAME * yl::GROUP;
    // Обычный режим: меньше файл и терпимый шум, качество растёт вместе с номером. Перемотка
    // даёт те же отсчёты, что и подряд.
    Pcm x = song(5 * 48000, 48000, 2);
    size_t was = 0; double wasDb = 0;
    for (int q = 1; q <= 10; q += 3) {
        Mem m = pack(x, 48000, 2, q, false);
        Decoder* d = openYLayer(&m); Pcm y = unpack(d);
        CHECK(y.size() == x.size());
        const double db = noiseDb(x, y);
        CHECK(m.d.size() > was && db > wasDb && db > 4 && m.d.size() * 8 / 5 < 260000);
        printf("качество %d: %d кбит/с, шум ниже звука на %.1f дБ\n", q, (int)(m.d.size() * 8 / 5000), db);
        was = m.d.size(); wasDb = db;
        for (int k = 0; k < 10; ++k) { const size_t to = (size_t)rand() % (x.size() / 2); d->seek(to); Pcm r = unpack(d, 6000); CHECK(std::equal(r.begin(), r.end(), y.begin() + (long)to * 2)); }
        delete d;
    }
    // Срезанный второй слой: звучит ровно как первый.
    Tags t{}; strcpy(t.title, "Песня"); strcpy(t.artist, "Ывак"); strcpy(t.album, "Слои"); t.track = 7; t.year = 2027;
    std::vector<u8> cover(5000, 0xAB); t.cover = cover.data(); t.coverLen = cover.size();
    Mem full = pack(x, 48000, 2, 6, true, &t), light;
    CHECK(yl::dropExact(&full, &light)); CHECK(light.d.size() * 3 < full.d.size());
    Decoder* d = openYLayer(&light); CHECK(d); Pcm y = unpack(d); CHECK(y.size() == x.size() && noiseDb(x, y) > 12); delete d;
    for (Mem* m : { &full, &light }) {
        Tags r{}; CHECK(readYLayerTags(m, r, true));
        CHECK(!strcmp(r.title, "Песня") && !strcmp(r.artist, "Ывак") && !strcmp(r.album, "Слои") && r.track == 7 && r.year == 2027 && r.durationMs == 5000);
        CHECK(r.coverLen == cover.size() && r.cover && !memcmp(r.cover, cover.data(), cover.size())); free(r.cover);
    }
    // Одна испорченная пачка молчит, остальное бит в бит.
    {
        Mem m = full; const u64 index = yl::get64(&m.d[32]), body = yl::get64(&m.d[24]);
        const u64 second = body + yl::get32(&m.d[index]);
        m.d[second + 60] ^= 1;
        d = openYLayer(&m); Pcm z = unpack(d); delete d;
        CHECK(z.size() == x.size() && std::equal(z.begin(), z.begin() + (G - F) * 2, x.begin()));
        CHECK(std::equal(z.begin() + (2 * G + F) * 2, z.end(), x.begin() + (2 * G + F) * 2));
        for (int i = G; i < 2 * G; ++i) CHECK(z[(size_t)i * 2] == 0);
    }
}

static void broken() {
    const int G = yl::FRAME * yl::GROUP;
    // Порча с исправленными суммами: счёт не должен выйти за память ни на каких числах.
    Decoder* d;
    Mem shortOne = pack(song(G + 9000, 44100, 2), 44100, 2, 5, true);
    int opened = 0;
    for (int k = 0; k < 120; ++k) {
        Mem m = shortOne;
        const u64 body = yl::get64(&m.d[24]);
        const int hits = 1 + rand() % 40;
        for (int i = 0; i < hits; ++i) m.d[k % 3 ? body + 16 + (u64)rand() % (m.d.size() - body - 16) : (u64)rand() % m.d.size()] = (u8)rand();
        if (k % 5 == 0) m.d.resize((size_t)rand() % m.d.size() + 1);
        if (m.d.size() >= yl::HEADER) yl::set32(&m.d[40], yl::crc32(m.d.data(), 40));
        if (body + 16 < m.d.size()) { const u32 n = yl::get32(&m.d[body]); if (body + 16 + n <= m.d.size()) yl::set32(&m.d[body + 8], yl::crc32(&m.d[body + 16], n)); }
        if ((d = openYLayer(&m))) { ++opened; unpack(d, 400000); d->seek((u64)rand() % (d->totalFrames + 1)); unpack(d, 9000); delete d; }
        Tags r{}; readYLayerTags(&m, r, true); free(r.cover);
        Mem out; yl::dropExact(&m, &out);
    }
    CHECK(opened > 45);
}

// Части независимы: набор тестов запускает их рядом.
int main(int argc, char** argv) {
    srand(5);
    const char part = argc > 1 ? argv[1][0] : 0;
    if (!part || part == '1') bitExact();
    if (!part || part == '2') lossy();
    if (!part || part == '3') broken();
    printf(fails ? "ylayer: провалов %d\n" : "ylayer: всё сошлось\n", fails);
    return fails != 0;
}
