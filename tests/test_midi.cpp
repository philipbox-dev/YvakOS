// ЫвакОС - MIDI: разбор SMF и синтезатор.
#include <cassert>
#include <cmath>
#include <cstdio>
#include <vector>
#include "media/midi.hpp"

using namespace yvak;
using namespace yvak::media::midi;
using V = std::vector<u8>;

static void vlq(V& o, u32 v) {
    u8 b[4]; int n = 0;
    b[n++] = v & 0x7F;
    while (v >>= 7) b[n++] = (u8)(0x80 | (v & 0x7F));
    while (n) o.push_back(b[--n]);
}
static V track(const V& body) {
    V t = { 'M', 'T', 'r', 'k', 0, 0, 0, 0 };
    V b = body; b.insert(b.end(), { 0, 0xFF, 0x2F, 0 });
    t[4] = (u8)(b.size() >> 24); t[5] = (u8)(b.size() >> 16); t[6] = (u8)(b.size() >> 8); t[7] = (u8)b.size();
    t.insert(t.end(), b.begin(), b.end());
    return t;
}
static V file(int fmt, std::vector<V> tracks, int div = 480) {
    V f = { 'M', 'T', 'h', 'd', 0, 0, 0, 6, 0, (u8)fmt, 0, (u8)tracks.size(), (u8)(div >> 8), (u8)div };
    for (auto& t : tracks) { V x = track(t); f.insert(f.end(), x.begin(), x.end()); }
    return f;
}

static int crossings(const std::vector<i16>& b, u32 from, u32 to) {
    int c = 0;
    for (u32 i = from + 1; i < to; ++i) if ((b[(i - 1) * 2] < 0) != (b[i * 2] < 0)) ++c;
    return c;
}

int main() {
    // Формат 0: темп 120 (по умолчанию), программа 8 (колокольчики, синус), ля 440 на четверть.
    V t;
    vlq(t, 0); t.insert(t.end(), { 0xC0, 8 });
    vlq(t, 0); t.insert(t.end(), { 0x90, 69, 100 });
    vlq(t, 480); t.insert(t.end(), { 0x80, 69, 0 });
    V f = file(0, { t });
    Player p;
    assert(p.open(f.data(), (u32)f.size()));
    assert(p.song.n == 3);
    assert(p.total() == 24000 + RATE * 2);           // полсекунды + хвост
    std::vector<i16> out(p.total() * 2);
    u32 got = p.render(out.data(), (u32)p.total());
    assert(got == p.total());
    // Частота: 440 Гц за первые 0.2 с = 88 периодов = 176 переходов через ноль.
    int c = crossings(out, 0, 9600);
    assert(c >= 172 && c <= 180);
    i32 peak = 0; for (u32 i = 0; i < 9600; ++i) peak = std::max(peak, (i32)std::abs(out[i * 2]));
    assert(peak > 2000);
    // В конце тишина.
    i32 tail = 0; for (u32 i = (u32)p.total() - 4800; i < p.total(); ++i) tail = std::max(tail, (i32)std::abs(out[i * 2]));
    assert(tail < 50);

    // Формат 1: первая дорожка темп 60 (1 000 000 мкс), вторая - нота с бегущим статусом.
    V t1; vlq(t1, 0); t1.insert(t1.end(), { 0xFF, 0x51, 3, 0x0F, 0x42, 0x40 });
    V t2;
    vlq(t2, 0); t2.insert(t2.end(), { 0x90, 60, 90 });
    vlq(t2, 480); t2.insert(t2.end(), { 60, 0 });              // бегущий статус, скорость 0 = отпустить
    vlq(t2, 0); t2.insert(t2.end(), { 64, 90 });
    vlq(t2, 480); t2.insert(t2.end(), { 64, 0 });
    V f2 = file(1, { t1, t2 });
    Player p2;
    assert(p2.open(f2.data(), (u32)f2.size()));
    assert(p2.song.n == 5);
    assert(p2.total() == 96000 + RATE * 2);          // две четверти по секунде

    // Ударные: бочка и тарелка на 10-м канале звучат и затухают.
    V t3;
    vlq(t3, 0); t3.insert(t3.end(), { 0x99, 36, 120 });
    vlq(t3, 0); t3.insert(t3.end(), { 0x99, 49, 100 });
    vlq(t3, 960); t3.insert(t3.end(), { 0x89, 36, 0 });
    V f3 = file(0, { t3 });
    Player p3;
    assert(p3.open(f3.data(), (u32)f3.size()));
    std::vector<i16> o3(p3.total() * 2);
    p3.render(o3.data(), (u32)p3.total());
    i32 pk = 0; for (u32 i = 0; i < 4800; ++i) pk = std::max(pk, (i32)std::abs(o3[i * 2]));
    assert(pk > 1000);

    // Перемотка на середину ноты: звучит со второй половины, время верное.
    Player p4; assert(p4.open(f2.data(), (u32)f2.size()));
    p4.seek(48000);
    assert(p4.pos() == 48000);
    std::vector<i16> o4(4800 * 2);
    assert(p4.render(o4.data(), 4800) == 4800);

    // Битые файлы не роняют разбор.
    Player bad;
    V junk = { 'M', 'T', 'h', 'd', 0, 0, 0, 6, 0, 0, 0, 1, 1, 0xE0, 'M', 'T', 'r', 'k', 0, 0, 0, 3, 0x00, 0x40, 0x40 };
    assert(!bad.open(junk.data(), (u32)junk.size()) || bad.song.n == 0);
    V cut(f.begin(), f.begin() + 30);
    Player c2; c2.open(cut.data(), (u32)cut.size());
    printf("test_midi: ok (440 Гц: %d переходов за 0.2 с, пик %d)\n", c, peak);
    return 0;
}
