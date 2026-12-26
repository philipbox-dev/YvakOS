// ЫвакОС - Радиоточка: как выглядит ламповый приёмник. Раскладка и рисование.
#pragma once
#include "desk.hpp"

namespace yvak::desk::radio {
constexpr int KEYS = 6;
constexpr float DIAL_SWEEP = 0.75f;        // какую часть круга проходит ручка

struct Layout {
    int w = 0, h = 0;
    Rect dial, glass, scale;               // латунная рамка, стекло, полоса со станциями
    Rect deck, vu[2], eye, key[KEYS];
    int knobX[2], knobY = 0, knobR = 0;
    float u = 1;                           // доля от экрана высотой 1080
    void set(int w, int h);
    Rect knob(int i) const { return Rect(knobX[i] - knobR, knobY - knobR, knobR * 2, knobR * 2); }
};

// Всё неподвижное: дерево, рамки, ткань, стекло, шкала приборов. Один раз на размер экрана.
bool paintCabinet(Surface& s, const Layout& l);
void paintKnob(Painter& p, const Layout& l, int i, float turn, bool hot);
void paintNeedle(Painter& p, const Layout& l, float x);
void paintVu(Painter& p, Rect r, float level);
void paintEye(Painter& p, Rect r, float open, bool on);
void paintKey(Painter& p, Rect r, const char* icon, const char* label, bool down, bool hot, bool lamp);
}
