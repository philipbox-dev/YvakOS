// ЫвакОС - растровый шрифт YKF1 (сглаженный, кириллица, UTF-8).
#pragma once
#include "types.h"

namespace yvak::font {

bool init();             // разобрать встроенный YKF1
yvak::u32 width();       // ширина ячейки глифа в пикселях
yvak::u32 height();      // высота ячейки глифа в пикселях

// Битмап покрытия для кодовой точки Unicode (или для '?', если нет).
// height()*width() байт, построчно сверху вниз, по одному байту на пиксель
// (0 = прозрачно, 255 = непрозрачно) - НЕ битовая упаковка.
const yvak::u8* glyph(yvak::u32 codepoint);

// Декодировать одну кодовую точку UTF-8. Возвращает число съеденных байт
// (>=1), результат в out. При ошибке возвращает 1 и out = 0xFFFD.
int decodeUtf8(const char* s, yvak::u32& out);

// Универсальный блиттер глифа: вызывает plot(dx, dy, coverage) для каждого
// пикселя ячейки. SkipZero=true пропускает вызовы с coverage==0 (быстрее,
// подходит для прозрачного текста); SkipZero=false нужен там, где вызывающий
// сам должен решить, что делать с прозрачными пикселями (например, залить bg).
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

} // namespace yvak::font
