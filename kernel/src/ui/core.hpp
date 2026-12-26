// ЫвакОС - базовые типы нового интерфейса: цвет, прямоугольник, поверхность.

#pragma once
#include "../types.h"

namespace yvak::ui {
using Color = u32;

constexpr Color rgb(u32 hex) { return 0xFF000000u | (hex & 0xFFFFFFu); }
constexpr Color rgba(u32 hex, u32 a) { return (a << 24) | (hex & 0xFFFFFFu); }
constexpr u32 alphaOf(Color c) { return c >> 24; }
constexpr Color withAlpha(Color c, u32 a) { return (a << 24) | (c & 0xFFFFFFu); }

constexpr Color fade(Color c, u32 k) { return ((((c >> 24) * k + 127) / 255) << 24) | (c & 0xFFFFFFu); }

Color mix(Color a, Color b, u32 t);

inline int imin(int a, int b) { return a < b ? a : b; }
inline int imax(int a, int b) { return a > b ? a : b; }
inline int iclamp(int v, int lo, int hi) { return v < lo ? lo : (v > hi ? hi : v); }
inline float fminf_(float a, float b) { return a < b ? a : b; }
inline float fmaxf_(float a, float b) { return a > b ? a : b; }
inline float fclamp(float v, float lo, float hi) { return v < lo ? lo : (v > hi ? hi : v); }
inline float fabsf_(float v) { return v < 0 ? -v : v; }
inline float sqrtf_(float x) { float r; asm("sqrtss %1, %0" : "=x"(r) : "x"(x)); return r; }
inline int iabs(int v) { return v < 0 ? -v : v; }
inline int iround(float v) { return (int)(v >= 0 ? v + 0.5f : v - 0.5f); }
inline int ifloor(float v) { int i = (int)v; return (v < (float)i) ? i - 1 : i; }
inline int iceil(float v) { int i = (int)v; return (v > (float)i) ? i + 1 : i; }
float sinf_(float x);
float cosf_(float x);
float atan2f_(float y, float x);

struct Point { int x = 0, y = 0; };

struct Rect {
    int x = 0, y = 0, w = 0, h = 0;
    constexpr Rect() = default;
    constexpr Rect(int x_, int y_, int w_, int h_) : x(x_), y(y_), w(w_), h(h_) {}
    int right() const  { return x + w; }
    int bottom() const { return y + h; }
    bool empty() const { return w <= 0 || h <= 0; }
    bool contains(int px, int py) const { return px >= x && py >= y && px < x + w && py < y + h; }
    bool contains(Point p) const { return contains(p.x, p.y); }
    Rect intersect(const Rect& o) const {
        int x0 = imax(x, o.x), y0 = imax(y, o.y);
        int x1 = imin(right(), o.right()), y1 = imin(bottom(), o.bottom());
        if (x1 <= x0 || y1 <= y0) return Rect(x0, y0, 0, 0);
        return Rect(x0, y0, x1 - x0, y1 - y0);
    }
    bool intersects(const Rect& o) const { return !intersect(o).empty(); }
    Rect unite(const Rect& o) const {
        if (empty()) return o;
        if (o.empty()) return *this;
        int x0 = imin(x, o.x), y0 = imin(y, o.y);
        int x1 = imax(right(), o.right()), y1 = imax(bottom(), o.bottom());
        return Rect(x0, y0, x1 - x0, y1 - y0);
    }
    Rect inset(int dx, int dy) const { return Rect(x + dx, y + dy, w - 2 * dx, h - 2 * dy); }
    Rect inset(int d) const { return inset(d, d); }
    Rect offset(int dx, int dy) const { return Rect(x + dx, y + dy, w, h); }
    bool operator==(const Rect& o) const { return x == o.x && y == o.y && w == o.w && h == o.h; }
    bool operator!=(const Rect& o) const { return !(*this == o); }
};

struct Surface {
    u32* px = nullptr;
    int w = 0, h = 0, stride = 0;   // в настоящих пикселях
    bool owned = false;
    int scale = 1;                  // пикселей на логическую точку, см. Painter

    bool alloc(int w_, int h_);
    void release();
    bool resize(int w_, int h_);
    u32* row(int y) const { return px + (i64)y * stride; }
    Rect rect() const { return Rect(0, 0, w, h); }
    void clear(u32 premul = 0);
};

void* allocBytes(u64 n);
void  freeBytes(void* p);

inline u32 premul(Color c) {
    u32 a = c >> 24;
    if (a == 255) return c;
    if (a == 0) return 0;
    u32 rb = ((c & 0xFF00FFu) * a + 0x800080u) >> 8 & 0xFF00FFu;
    u32 g  = ((c & 0x00FF00u) * a + 0x008000u) >> 8 & 0x00FF00u;
    return (a << 24) | rb | g;
}

inline u32 over(u32 dst, u32 src) {
    u32 sa = src >> 24;
    if (sa == 255) return src;
    if (sa == 0) return dst;
    u32 inv = 256 - sa - (sa >> 7);
    u32 rb = ((dst & 0xFF00FFu) * inv >> 8) & 0xFF00FFu;
    u32 ag = ((dst >> 8) & 0xFF00FFu) * inv & 0xFF00FF00u;
    return src + rb + ag;
}

inline u32 scalePx(u32 p, u32 k) {
    u32 rb = ((p & 0xFF00FFu) * k >> 8) & 0xFF00FFu;
    u32 ag = ((p >> 8) & 0xFF00FFu) * k & 0xFF00FF00u;
    return rb | ag;
}
}
