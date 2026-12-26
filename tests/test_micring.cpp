// ЫвакОС - кольцо и пересчёт микрофона (audio/micring.hpp).
#include <cassert>
#include <cstdio>
#include <vector>
#include "audio/micring.hpp"

using namespace yvak;
using namespace yvak::audio;

int main() {
    // Два читателя видят одно и то же, каждый со своей позиции.
    MicRing<8> r;
    i16 a[4] = { 1, 2, 3, 4 };
    r.push(a, 4);
    u64 p1 = 0, p2 = 2;
    i16 out[16];
    assert(r.read(p1, out, 16) == 4 && out[0] == 1 && out[3] == 4);
    assert(r.read(p2, out, 16) == 2 && out[0] == 3);
    // Переполнение: отставший читатель получает только последние N.
    i16 b[10] = { 5, 6, 7, 8, 9, 10, 11, 12, 13, 14 };
    r.push(b, 10);
    assert(r.available(p1) == 8);
    assert(r.read(p1, out, 16) == 8 && out[0] == 7 && out[7] == 14);

    // 48 кГц стерео -> моно 48 кГц: среднее каналов, число отсчётов то же.
    MicConvert cv;
    std::vector<u8> st;
    for (int i = 0; i < 48; ++i) { i16 l = 100, rr = 300; st.push_back(l & 0xFF); st.push_back(l >> 8); st.push_back(rr & 0xFF); st.push_back(rr >> 8); }
    i16 m[128];
    u32 n = cv.run(st.data(), 48, 2, 2, 48000, m, 128);
    assert(n == 48);
    assert(m[47] == 200);
    // 16 кГц моно -> 48 кГц: втрое больше отсчётов.
    MicConvert c2;
    std::vector<u8> lo(32, 0);
    n = c2.run(lo.data(), 16, 1, 2, 16000, m, 128);
    assert(n >= 47 && n <= 49);
    // Долгий поток 16 кГц: за секунду ровно около 48000, без ухода счётчика в минус.
    MicConvert c4;
    std::vector<u8> sec(16000 * 2, 0);
    std::vector<i16> big(60000);
    n = c4.run(sec.data(), 16000, 1, 2, 16000, big.data(), 60000);
    assert(n >= 47990 && n <= 48010);
    // 44.1 кГц, 441 кадр (10 мс) -> около 480.
    MicConvert c3;
    std::vector<u8> cd(441 * 2, 0);
    n = c3.run(cd.data(), 441, 1, 2, 44100, m, 128);
    assert(n == 128);   // упёрлось в cap, не вышло за буфер
    puts("test_micring: ok");
    return 0;
}
