// ЫвакОС - пачки CDC NCM: упаковка кадра и разбор пачки с несколькими кадрами.
#include <cassert>
#include <cstdio>
#include <cstring>
#include "drivers/cdcncm.hpp"

using namespace yvak;
using namespace yvak::cdcncm;

int main() {
    u8 frame[60];
    for (int i = 0; i < 60; ++i) frame[i] = (u8)i;
    u8 ntb[256];
    u32 n = wrap(ntb, frame, 60, 7);
    assert(n == TX_HDR + 60);
    assert(rd32(ntb) == NTH && rd16(ntb + 8) == n && rd16(ntb + 10) == 12 && rd16(ntb + 6) == 7);
    assert(rd32(ntb + 12) == NDP0 && rd16(ntb + 20) == TX_HDR && rd16(ntb + 22) == 60);
    // Своя пачка разбирается обратно в тот же кадр.
    int got = 0;
    int k = unwrap(ntb, n, [&](const u8* d, u32 len) { assert(len == 60 && !memcmp(d, frame, 60)); ++got; });
    assert(k == 1 && got == 1);

    // Пачка от устройства: NDP в конце, два кадра, после них нулевая запись.
    u8 rx[512] = {};
    wr32(rx, NTH); wr16(rx + 4, 12); wr16(rx + 8, 300); wr16(rx + 10, 200);
    memset(rx + 16, 0xAA, 64);
    memset(rx + 96, 0xBB, 42);
    wr32(rx + 200, NDP0); wr16(rx + 204, 24); wr16(rx + 206, 0);
    wr16(rx + 208, 16); wr16(rx + 210, 64);
    wr16(rx + 212, 96); wr16(rx + 214, 42);
    wr16(rx + 216, 0); wr16(rx + 218, 0);
    int lens[4] = {}, m = 0;
    k = unwrap(rx, 300, [&](const u8* d, u32 len) { lens[m++] = (int)len; assert(d[0] == (len == 64 ? 0xAA : 0xBB)); });
    assert(k == 2 && lens[0] == 64 && lens[1] == 42);
    // Битые пачки: чужая подпись, кадр за краем, петля NDP на себя.
    rx[0] = 0;
    assert(unwrap(rx, 300, [](const u8*, u32) { assert(false); }) == 0);
    wr32(rx, NTH);
    wr16(rx + 214, 400);
    assert(unwrap(rx, 300, [](const u8*, u32) {}) == 1);
    wr16(rx + 206, 200);
    assert(unwrap(rx, 300, [](const u8*, u32) {}) == 1);
    printf("cdcncm: ok\n");
    return 0;
}
