// ЫвакОС - часы кадра. Анимация считает время не от таймера, а от кадров экрана: шаг движения
// всегда кратен периоду, поэтому на 60 и на 144 Гц оно идёт ровно. Без зависимостей от ядра.
#pragma once
#include "../types.h"

namespace yvak::ui {
struct FrameClock {
    static constexpr u32 FALLBACK_MILLI_HZ = 60000;
    u64 periodUs = 1000000000ull / FALLBACK_MILLI_HZ;
    u64 anchorUs = 0;   // когда начался известный кадр

    void setRefresh(u32 milliHz) {
        if (milliHz < 1000) milliHz = FALLBACK_MILLI_HZ;
        periodUs = 1000000000ull / milliHz;
    }

    // Карта сообщила настоящий кадр: сетка садится на него и перестаёт уплывать.
    void anchor(u64 us) { anchorUs = us; }

    u64 frameIndex(u64 us) const { return us < anchorUs ? 0 : (us - anchorUs) / periodUs; }
    // Начало текущего кадра. Им и питаются анимации.
    u64 frameStart(u64 us) const { return anchorUs + frameIndex(us) * periodUs; }
    u64 nextFrame(u64 us) const { return frameStart(us) + periodUs; }
    bool sameFrame(u64 a, u64 b) const { return frameIndex(a) == frameIndex(b); }
};
}
