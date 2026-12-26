// ЫвакОС - подбор масштаба по физическому размеру монитора. Отдельно ради теста без ядра.
#pragma once

namespace yvak::desk {
inline int integerSqrt(long long v) {
    long long r = 0;
    while ((r + 1) * (r + 1) <= v) ++r;
    return (int)r;
}

// Как в Wayland: 96 точек на дюйм это 100%, дальше шаг в четверть. Диагональ в десятых
// дюйма задаёт пользователь и она важнее EDID: дешёвые мониторы пишут туда что попало.
// Если ничего не известно, остаётся старое правило про 4K.
inline int autoScalePercent(int pxW, int pxH, int mmW, int diagonalTenths) {
    constexpr int BASE_DPI = 96, STEP = 25, MIN_PERCENT = 100, MAX_PERCENT = 300, BIG_SCREEN = 3200;
    int dpi = 0;
    if (diagonalTenths > 0) dpi = integerSqrt((long long)pxW * pxW + (long long)pxH * pxH) * 10 / diagonalTenths;
    else if (mmW > 0) dpi = pxW * 254 / (mmW * 10);
    if (!dpi) return pxW >= BIG_SCREEN ? 200 : 100;
    int percent = (dpi * 100 / BASE_DPI + STEP / 2) / STEP * STEP;
    return percent < MIN_PERCENT ? MIN_PERCENT : percent > MAX_PERCENT ? MAX_PERCENT : percent;
}
}
