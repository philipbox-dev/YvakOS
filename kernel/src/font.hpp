// ЫвакОС - растровый шрифт YKF1 (сглаженный, кириллица, UTF-8).
#pragma once
#include "types.h"

namespace yvak::font {
bool init();
yvak::u32 width();
yvak::u32 height();

const yvak::u8* glyph(yvak::u32 codepoint);

int decodeUtf8(const char* s, yvak::u32& out);

template <bool SkipZero = true, typename PlotFn>
void blitGlyph(yvak::u32 codepoint, yvak::u64 x, yvak::u64 y, PlotFn&& plot) {
    const yvak::u8* bmp = glyph(codepoint);
    yvak::u32 gw = width(), gh = height();
    for (yvak::u32 ry = 0; ry < gh; ++ry) {
        for (yvak::u32 rx = 0; rx < gw; ++rx) {
            yvak::u8 cov = bmp ? bmp[ry * gw + rx] : 0;
            if (SkipZero && !cov) continue;
            plot(x + rx, y + ry, cov);
        }
    }
}
}
