// ЫвакОС - объёмные рамки в духе 95-го (ключ темы bevel=1).
//
// Две линии с каждой стороны: снаружи свет и чёрный, внутри полусвет и полутень.
// Выпуклое - свет сверху-слева, вдавленное - наоборот. Цвета выводятся из цвета
// окна темы, так что рамка годится и для серого НИИ, и для бежевого ГОСТа.
#pragma once
#include "gfx.hpp"
#include "theme.hpp"

namespace yvak::ui::bevel {

struct Edges { Color light, lite, dim, dark; };

inline Edges edges(const Theme& t) {
    Color base = t.window;
    return { mix(base, rgb(0xFFFFFF), 230), mix(base, rgb(0xFFFFFF), 90),
             mix(base, rgb(0x000000), 100), mix(t.ink, rgb(0x000000), 128) };
}

// Одна пара линий: верх и лево цветом a, низ и право цветом b.
inline void pair(Painter& p, Rect r, Color a, Color b) {
    if (r.w < 2 || r.h < 2) return;
    p.hline(r.x, r.y, r.w - 1, a);
    p.vline(r.x, r.y, r.h - 1, a);
    p.hline(r.x, r.y + r.h - 1, r.w, b);
    p.vline(r.x + r.w - 1, r.y, r.h, b);
}

// Выпуклая рамка (кнопка, окно, панель). Залить нутро - забота вызывающего.
inline void raised(Painter& p, Rect r, const Theme& t) {
    Edges e = edges(t);
    pair(p, r, e.light, e.dark);
    pair(p, r.inset(1), e.lite, e.dim);
}

// Вдавленная (поле ввода, нажатая кнопка, колодец под прогрессом).
inline void sunken(Painter& p, Rect r, const Theme& t) {
    Edges e = edges(t);
    pair(p, r, e.dim, e.light);
    pair(p, r.inset(1), e.dark, e.lite);
}

// Тонкая рамка в одну линию: разделители, строка состояния, ячейки панели.
inline void thin(Painter& p, Rect r, const Theme& t, bool in) {
    Edges e = edges(t);
    if (in) pair(p, r, e.dim, e.light); else pair(p, r, e.light, e.dim);
}

// Кнопка целиком: заливка, рамка, при нажатии содержимое уезжает на точку.
inline Rect button(Painter& p, Rect r, Color face, bool pressed, const Theme& t) {
    p.fill(r, face);
    if (pressed) sunken(p, r, t); else raised(p, r, t);
    return pressed ? r.offset(1, 1) : r;
}
}
