// ЫвакОС - разбор дескрипторов USB Audio Class 1.
#include <cassert>
#include <cstdio>
#include <vector>
#include "drivers/uac.hpp"

using namespace yvak;
using V = std::vector<u8>;

static void add(V& c, V d) { c.insert(c.end(), d.begin(), d.end()); }
static V iface(u8 no, u8 alt, u8 cls, u8 sub, u8 nep) { return { 9, 4, no, alt, nep, cls, sub, 0, 0 }; }
static V fmt1(u8 ch, u8 bytes, std::vector<u32> rates) {
    V f = { (u8)(8 + rates.size() * 3), 0x24, 2, 1, ch, bytes, (u8)(bytes * 8), (u8)rates.size() };
    for (u32 r : rates) { f.push_back(r & 0xFF); f.push_back((r >> 8) & 0xFF); f.push_back(r >> 16); }
    return f;
}
static V ep(u8 addr, u8 attr, u16 mps, u8 ival) { return { 9, 5, addr, attr, (u8)mps, (u8)(mps >> 8), ival, 0, 0 }; }

int main() {
    // Гарнитура: AC с терминалами, вывод (2 канала, 48 и 44.1), запись (1 канал, 48), HID.
    V c = { 9, 2, 0, 0, 4, 1, 0, 0x80, 50 };
    add(c, iface(0, 0, 1, 1, 0));
    add(c, { 10, 0x24, 1, 0, 1, 0, 0, 2, 1, 2 });          // HEADER
    add(c, { 12, 0x24, 2, 1, 0x01, 0x01, 0, 2, 3, 0, 0, 0 });  // IT 1: USB streaming
    add(c, { 10, 0x24, 6, 2, 1, 1, 3, 0, 0, 0 });           // FU 2 <- IT 1
    add(c, { 9, 0x24, 3, 3, 0x02, 0x04, 0, 2, 0 });         // OT 3: гарнитура
    add(c, { 12, 0x24, 2, 4, 0x01, 0x02, 0, 1, 0, 0, 0, 0 });  // IT 4: микрофон
    add(c, { 9, 0x24, 6, 5, 4, 1, 3, 0, 0 });              // FU 5 <- IT 4
    add(c, { 9, 0x24, 3, 6, 0x01, 0x01, 0, 5, 0 });         // OT 6: USB streaming
    add(c, iface(1, 0, 1, 2, 0));
    add(c, iface(1, 1, 1, 2, 1));
    add(c, { 7, 0x24, 1, 1, 1, 1, 0 });
    add(c, fmt1(2, 2, { 48000, 44100 }));
    add(c, ep(0x01, 0x09, 192, 1));
    add(c, { 7, 0x25, 1, 1, 0, 0, 0 });
    add(c, iface(1, 2, 1, 2, 1));
    add(c, { 7, 0x24, 1, 1, 1, 1, 0 });
    add(c, fmt1(2, 3, { 48000 }));
    add(c, ep(0x01, 0x09, 288, 1));
    add(c, { 7, 0x25, 1, 1, 0, 0, 0 });
    add(c, iface(2, 0, 1, 2, 0));
    add(c, iface(2, 1, 1, 2, 1));
    add(c, { 7, 0x24, 1, 6, 1, 1, 0 });
    add(c, fmt1(1, 2, { 48000 }));
    add(c, ep(0x82, 0x05, 96, 1));
    add(c, { 7, 0x25, 1, 0, 0, 0, 0 });
    add(c, iface(3, 0, 3, 0, 1));
    add(c, { 9, 0x21, 0x11, 1, 0, 1, 0x22, 50, 0 });
    add(c, ep(0x83, 0x03, 4, 10));
    c[2] = (u8)c.size(); c[3] = (u8)(c.size() >> 8);

    uac::Desc d;
    assert(uac::parse(c.data(), (int)c.size(), d));
    assert(d.audio && !d.uac2 && d.acIf == 0);
    assert(d.play.ifNo == 1 && d.play.nalt == 2);
    assert(d.play.alt[0].alt == 1 && d.play.alt[0].ep == 1 && d.play.alt[0].mps == 192);
    assert(d.play.alt[0].channels == 2 && d.play.alt[0].bytes == 2 && d.play.alt[0].nrates == 2);
    assert(d.play.alt[0].freqCtl && d.play.alt[0].sync == 2);
    assert(d.play.alt[1].bytes == 3 && d.play.alt[1].mps == 288);
    assert(d.cap.ifNo == 2 && d.cap.nalt == 1 && d.cap.alt[0].ep == 2 && d.cap.alt[0].channels == 1);
    assert(!d.cap.alt[0].freqCtl && d.cap.alt[0].sync == 1);
    assert(d.playFu == 2 && d.capFu == 5);
    assert(d.playCtl[0] == 3 && !d.playCtl[1] && !d.playCtl[2] && d.capCtl[0] == 3);
    u32 rate = 0;
    assert(uac::pick(d.play, rate) == 0 && rate == 48000);
    assert(uac::pick(d.cap, rate) == 0 && rate == 48000);

    // Только 44.1 и непрерывный диапазон.
    V e = { 9, 2, 0, 0, 2, 1, 0, 0x80, 50 };
    add(e, iface(0, 0, 1, 1, 0));
    add(e, iface(1, 0, 1, 2, 0));
    add(e, iface(1, 1, 1, 2, 1));
    add(e, { 14, 0x24, 2, 1, 2, 2, 16, 0, 0x40, 0x1F, 0, 0x44, 0xAC, 0 });  // 8000..44100
    add(e, ep(0x01, 0x05, 180, 1));
    uac::Desc d2;
    assert(uac::parse(e.data(), (int)e.size(), d2));
    assert(d2.play.alt[0].continuous && d2.play.alt[0].rmin == 8000 && d2.play.alt[0].rmax == 44100);
    assert(uac::pick(d2.play, rate) == 0 && rate == 44100);

    // UAC2 замечаем, но потока не находим, если формат не первого типа.
    V f = { 9, 2, 0, 0, 1, 1, 0, 0x80, 50 };
    V a2 = iface(0, 0, 1, 1, 0); a2[7] = 0x20; add(f, a2);
    uac::Desc d3;
    assert(!uac::parse(f.data(), (int)f.size(), d3) && d3.uac2);

    // Как у C-Media 0d8c:0014 на панели Мостех: микрофон подмешан к выводу через
    // микшер, блок громкости динамика стоит ПОСЛЕ микшера, а не сразу за входом USB.
    // Раньше такой блок записывался в запись, и громкость/mute динамика не трогались.
    V m = { 9, 2, 0, 0, 2, 1, 0, 0x80, 50 };
    add(m, iface(0, 0, 1, 1, 0));
    add(m, { 10, 0x24, 1, 0, 1, 0, 0, 2, 1, 2 });             // HEADER
    add(m, { 12, 0x24, 2, 1, 0x01, 0x01, 0, 2, 3, 0, 0, 0 }); // IT 1: USB streaming
    add(m, { 12, 0x24, 2, 2, 0x01, 0x02, 0, 1, 0, 0, 0, 0 }); // IT 2: микрофон
    add(m, { 9, 0x24, 6, 10, 2, 1, 3, 0, 0 });               // FU 10 <- IT 2 (подмес микрофона)
    add(m, { 13, 0x24, 4, 13, 2, 1, 10, 2, 3, 0, 0, 0, 0 });  // MU 13 <- IT 1, FU 10
    add(m, { 10, 0x24, 6, 9, 13, 1, 3, 0, 0, 0 });            // FU 9 <- MU 13
    add(m, { 9, 0x24, 3, 6, 0x01, 0x03, 0, 9, 0 });           // OT 6: динамик <- FU 9
    add(m, { 9, 0x24, 6, 11, 2, 1, 3, 0, 0 });               // FU 11 <- IT 2 (запись)
    add(m, { 9, 0x24, 3, 7, 0x01, 0x01, 0, 11, 0 });          // OT 7: USB streaming
    add(m, iface(1, 0, 1, 2, 0));
    add(m, iface(1, 1, 1, 2, 1));
    add(m, { 7, 0x24, 1, 1, 1, 1, 0 });
    add(m, fmt1(2, 2, { 48000 }));
    add(m, ep(0x01, 0x09, 192, 1));
    add(m, { 7, 0x25, 1, 1, 0, 0, 0 });
    m[2] = (u8)m.size(); m[3] = (u8)(m.size() >> 8);
    uac::Desc d5;
    assert(uac::parse(m.data(), (int)m.size(), d5));
    assert(d5.playFu == 9);
    assert(d5.capFu == 11);

    // Обрезанный дескриптор не роняет разбор.
    uac::Desc d4;
    uac::parse(c.data(), 40, d4);
    puts("test_uac: ok");
    return 0;
}
