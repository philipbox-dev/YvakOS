// ЫвакОС - отчёт USB по разобранному описанию в события клавиатуры и мыши. Общее для xHCI и USB 2.0.
#pragma once
#include "hidinput.hpp"
#include "keyboard.hpp"
#include "mouse.hpp"

namespace yvak::hidinput {
inline void deliver(const Map& m, const u8* r, int len, u8 prev[BOOT], u8 media[keyboard::USB_MEDIA]) {
    if (isMouse(m, r, len)) {
        const Mouse& a = m.mouse;
        int skip = m.ids ? 8 : 0;
        auto get = [&](int bit, int size, bool sign) { return hidtouch::bits(r, len, skip + bit, size, sign); };
        auto button = [&](int k) { return a.btnBit >= 0 && get(a.btnBit + k, 1, false); };
        mouse::injectRel(get(a.xBit, a.xSize, true), get(a.yBit, a.ySize, true), a.wSize ? get(a.wBit, a.wSize, true) : 0, button(0), button(1), button(2));
    }
    if (!m.n) return;
    Keys k = decode(m, r, len);
    if (k.keys) keyboard::usbReport(k.boot, prev);
    if (!k.media) return;
    static_assert(MAX_MEDIA == keyboard::USB_MEDIA);
    u8 codes[keyboard::USB_MEDIA];
    for (int i = 0; i < MAX_MEDIA; ++i) codes[i] = mediaCode(k.use[i]);
    keyboard::usbMedia(codes, media);
}
}
