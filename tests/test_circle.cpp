// ЫвакОС - поиск круга на обоях для круглых часов.
#include <cassert>
#include <cstdio>
#include <cstdlib>
#include <vector>
#include "ui/circlefind.hpp"

using namespace yvak;
using namespace yvak::ui;

struct Pic {
    int w, h;
    std::vector<u32> px;
    Pic(int w_, int h_) : w(w_), h(h_), px((size_t)w_ * h_) {
        // Шум фона: настоящие обои не бывают ровной заливкой.
        srand(7);
        for (u32& p : px) { int v = 90 + rand() % 30; p = 0xFF000000u | (u32)v << 16 | (u32)v << 8 | (u32)v; }
    }
    void disc(int cx, int cy, int r, u32 color) {
        for (int y = cy - r; y <= cy + r; ++y)
            for (int x = cx - r; x <= cx + r; ++x)
                if ((x - cx) * (x - cx) + (y - cy) * (y - cy) <= r * r) px[(size_t)y * w + x] = color;
    }
    void bar(int x0, int y0, int x1, int y1, u32 color) {
        for (int y = y0; y < y1; ++y) for (int x = x0; x < x1; ++x) px[(size_t)y * w + x] = color;
    }
    auto at() const { return [this](int x, int y) { return px[(size_t)y * w + x]; }; }
};

static void findsDiscNearDropPoint() {
    Pic p(480, 360);
    p.disc(220, 170, 70, 0xFFE0E0E0u);
    CircleHit hit;
    assert(findCircle(p.at(), p.w, p.h, CircleSearch{ 236, 158, 40, 30, 120 }, hit));
    assert(abs(hit.x - 220) <= 2 && abs(hit.y - 170) <= 2 && abs(hit.r - 70) <= 3);
}

// Тёмная дырка в светлом фоне, как втулка шестерни.
static void findsDarkHole() {
    Pic p(480, 360);
    p.bar(0, 0, 480, 360, 0xFFF0E8D8u);
    p.disc(240, 180, 48, 0xFF202830u);
    CircleHit hit;
    assert(findCircle(p.at(), p.w, p.h, CircleSearch{ 230, 190, 40, 24, 100 }, hit));
    assert(abs(hit.x - 240) <= 2 && abs(hit.y - 180) <= 2 && abs(hit.r - 48) <= 3);
}

// Прямой край не круг: часы не должны прилипать к краю прямоугольника.
static void ignoresStraightEdges() {
    Pic p(480, 360);
    p.bar(240, 0, 480, 360, 0xFFF0F0F0u);
    CircleHit hit;
    assert(!findCircle(p.at(), p.w, p.h, CircleSearch{ 240, 180, 40, 30, 120 }, hit));
}

static void ignoresPlainNoise() {
    Pic p(480, 360);
    CircleHit hit;
    assert(!findCircle(p.at(), p.w, p.h, CircleSearch{ 240, 180, 40, 30, 120 }, hit));
}

static void stopsAtPictureEdges() {
    Pic p(200, 160);
    p.disc(30, 30, 25, 0xFFFFFFFFu);
    CircleHit hit;
    findCircle(p.at(), p.w, p.h, CircleSearch{ 5, 5, 40, 10, 200 }, hit);
}

int main() {
    findsDiscNearDropPoint();
    findsDarkHole();
    ignoresStraightEdges();
    ignoresPlainNoise();
    stopsAtPictureEdges();
    std::puts("circle: ok");
}
