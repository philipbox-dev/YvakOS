// ЫвакОС - деформация окна на время анимации: куда ляжет каждая строка его поверхности.
// Лампа, приближение и растяжение сводятся к одному: для строки источника известны
// высота на экране и левый и правый край. Сборка кадра потом идёт по строкам экрана.
#pragma once
#include "core.hpp"

namespace yvak::ui {

struct WarpRow {
    int src = -1;       // строка окна в точках, -1 значит пусто
    int x0 = 0, x1 = 0; // края на экране в точках
};

struct Warp {
    Rect bounds;
    WarpRow* rows = nullptr;
    int cap = 0, count = 0;
};

// Кривые в 1/256: так и считает остальная анимация.
inline int warpClamp(int v) { return v < 0 ? 0 : v > 256 ? 256 : v; }
inline int warpSmooth(int t) {
    t = warpClamp(t);
    return (t * t * (768 - 2 * t)) >> 16;
}
inline int warpLerp(int a, int b, int t) { return a + (int)((long long)(b - a) * t / 256); }

inline Rect warpRect(Rect a, Rect b, int t) {
    int x0 = warpLerp(a.x, b.x, t), y0 = warpLerp(a.y, b.y, t);
    int x1 = warpLerp(a.right(), b.right(), t), y1 = warpLerp(a.bottom(), b.bottom(), t);
    return Rect(x0, y0, x1 - x0 < 1 ? 1 : x1 - x0, y1 - y0 < 1 ? 1 : y1 - y0);
}

// Середина окна, уменьшенная до scale/256: откуда растёт окно при открытии.
inline Rect warpShrunk(Rect r, int scale) {
    int w = r.w * scale / 256, h = r.h * scale / 256;
    return Rect(r.x + (r.w - w) / 2, r.y + (r.h - h) / 2, w < 1 ? 1 : w, h < 1 ? 1 : h);
}

// Форма строки s (0..src.h) задаётся функцией: верх строки на экране и края.
template <class Shape>
void warpBuild(Warp& w, Rect src, Shape shape) {
    int y, x0, x1;
    int minY = 1 << 30, maxY = -(1 << 30), minX = 1 << 30, maxX = -(1 << 30);
    for (int s = 0; s <= src.h; ++s) {
        shape(s, y, x0, x1);
        if (y < minY) minY = y;
        if (y > maxY) maxY = y;
        if (s == src.h) continue;
        if (x0 < minX) minX = x0;
        if (x1 > maxX) maxX = x1;
    }
    if (maxY <= minY) maxY = minY + 1;
    if (maxX <= minX) maxX = minX + 1;
    w.bounds = Rect(minX, minY, maxX - minX, maxY - minY);
    w.count = w.bounds.h < w.cap ? w.bounds.h : w.cap;
    for (int i = 0; i < w.count; ++i) w.rows[i] = WarpRow();
    // Строка источника занимает экран от своего верха до верха следующей. Сжатые строки
    // ложатся друг на друга, побеждает нижняя: на глаз разницы нет.
    int top, nextTop, nx0, nx1;
    shape(0, top, x0, x1);
    for (int s = 0; s < src.h; ++s) {
        shape(s + 1, nextTop, nx0, nx1);
        int a = top - w.bounds.y, b = nextTop - w.bounds.y;
        if (b <= a) b = a + 1;
        for (int r = a < 0 ? 0 : a; r < b && r < w.count; ++r) {
            w.rows[r].src = s;
            w.rows[r].x0 = x0;
            w.rows[r].x1 = x1 > x0 ? x1 : x0 + 1;
        }
        top = nextTop;
        x0 = nx0;
        x1 = nx1;
    }
}

// Окно ровно переходит из одного прямоугольника в другой: приближение и растяжение.
inline void warpBetween(Warp& w, Rect src, Rect from, Rect to, int t) {
    Rect r = warpRect(from, to, t);
    int h = src.h ? src.h : 1;
    warpBuild(w, src, [&](int s, int& y, int& x0, int& x1) {
        y = r.y + (int)((long long)s * r.h / h);
        x0 = r.x;
        x1 = r.right();
    });
}

// Волшебная лампа: край окна у значка первым сужается и стекает в него, дальний догоняет.
// Значок обычно ниже окна; панель сверху тоже работает, считаю от ближнего края.
inline void warpLamp(Warp& w, Rect src, Rect icon, int t) {
    bool down = icon.y + icon.h / 2 >= src.y + src.h / 2;
    int h = src.h ? src.h : 1;
    warpBuild(w, src, [&](int s, int& y, int& x0, int& x1) {
        int along = s * 256 / h;                  // 0 верх, 256 низ
        int lead = down ? along : 256 - along;    // ближе к значку, значит раньше
        int squeeze = warpSmooth(t * 2 - (256 - lead) * 3 / 4);
        int fall = warpSmooth(t * 3 / 2 - (256 - lead) / 2);
        int srcY = src.y + (int)((long long)s * src.h / h);
        int iconY = icon.y + (int)((long long)s * icon.h / h);
        y = warpLerp(srcY, iconY, fall);
        x0 = warpLerp(src.x, icon.x, squeeze);
        x1 = warpLerp(src.right(), icon.right(), squeeze);
    });
}
}
