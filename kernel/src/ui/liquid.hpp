// ЫвакОС - жидкое стекло. Под каждой стеклянной частью окна (заголовок, рамка, панель,
// Пуск) лежит кусок настоящего кадра: обои и все окна ниже. Кусок размывается, а у кромки
// преломляется, как в толстом стекле: красный гнётся слабее, синий сильнее.
//
// Профиль кромки взят из makeDisplacementMap Джареда Бикслера, MIT:
// https://github.com/jbbixler/liquid-glass/tree/c32a649024b1de44952c024ab14776a19a8abd9f
// (лицензия в third_party/liquid-glass). Там карта смещений для SVG-фильтра в браузере, тут
// то же самое считается на процессоре построчно, размытие и блики мои.
//
// Все координаты - пиксели монитора. Сетка размытия привязана к ним же, а не к куску:
// соседние куски кадра считаются на разных ядрах и обязаны сойтись без шва.
#pragma once
#include "core.hpp"

namespace yvak::ui::liquid {
constexpr int CELL = 4;             // точек экрана в клетке размытия (на плотность монитора)
constexpr int BLUR_R = 2;           // радиус прохода в клетках, проходов два
constexpr int REACH = 40;           // насколько далеко стекло "видит" вокруг себя, в точках
constexpr int CHUNK = 256;

struct Look {
    int band = 12;                  // ширина преломляющей кромки, точек
    int bend = 15;                  // сдвиг у самого края, точек
    int saturation = 300;           // 256 - цвета как есть
    int milk = 0;                   // сколько молока в стекле, 0..255
    u32 milkColor = 0xFFFFFF;
    bool streaks = false;           // косые отсветы, привязанные к экрану
    int rim = 200;                  // яркость кромки, 0..255
};

// Кусок кадра под стеклом: как есть и размытый в клетках.
struct Pane {
    Surface raw;                    // row(y)[x] в координатах монитора, годится внутри area
    Rect area;
    u32* low = nullptr;
    u32* tmp = nullptr;
    int lw = 0, lh = 0, cell = CELL;
};

// Кусок, выровненный по сетке, чтобы размытие совпало у соседей.
inline Rect paneArea(Rect want, Rect monitor, int k) {
    int c = CELL * k, m = REACH * k;
    int x0 = imax(monitor.x, want.x - m), y0 = imax(monitor.y, want.y - m);
    int x1 = imin(monitor.right(), want.right() + m), y1 = imin(monitor.bottom(), want.bottom() + m);
    x0 = x0 / c * c; y0 = y0 / c * c;
    x1 = imin(monitor.right(), (x1 + c - 1) / c * c); y1 = imin(monitor.bottom(), (y1 + c - 1) / c * c);
    return Rect(x0, y0, x1 - x0, y1 - y0);
}
inline int lowSize(Rect area, int k) {
    int c = CELL * k;
    return ((area.w + c - 1) / c) * ((area.h + c - 1) / c);
}

inline void shrink(Pane& p) {
    int c = p.cell;
    p.lw = (p.area.w + c - 1) / c; p.lh = (p.area.h + c - 1) / c;
    for (int j = 0; j < p.lh; ++j) {
        int y0 = p.area.y + j * c, y1 = imin(y0 + c, p.area.bottom());
        u32* out = p.low + (i64)j * p.lw;
        for (int i = 0; i < p.lw; ++i) {
            int x0 = p.area.x + i * c, x1 = imin(x0 + c, p.area.right());
            u32 rb = 0, g = 0, r = 0, n = (u32)((x1 - x0) * (y1 - y0));
            for (int y = y0; y < y1; ++y) {
                const u32* s = p.raw.row(y);
                for (int x = x0; x < x1; ++x) { rb += s[x] & 255; g += (s[x] >> 8) & 255; r += (s[x] >> 16) & 255; }
            }
            out[i] = 0xFF000000u | (r / n) << 16 | (g / n) << 8 | (rb / n);
        }
    }
}

// Бегущая сумма по строке и по столбцу. За краем берётся крайняя клетка.
inline void boxLine(const u32* src, u32* dst, int n, int step) {
    constexpr u32 SIZE = 2 * BLUR_R + 1;
    constexpr u32 INV = 65536 / SIZE + 1;
    u32 r = 0, g = 0, b = 0;
    auto at = [&](int i) { return src[(i64)iclamp(i, 0, n - 1) * step]; };
    for (int i = -BLUR_R; i <= BLUR_R; ++i) { u32 c = at(i); r += (c >> 16) & 255; g += (c >> 8) & 255; b += c & 255; }
    for (int i = 0; i < n; ++i) {
        dst[(i64)i * step] = 0xFF000000u | (r * INV >> 16) << 16 | (g * INV >> 16) << 8 | (b * INV >> 16);
        u32 in = at(i + BLUR_R + 1), out = at(i - BLUR_R);
        r += ((in >> 16) & 255) - ((out >> 16) & 255);
        g += ((in >> 8) & 255) - ((out >> 8) & 255);
        b += (in & 255) - (out & 255);
    }
}

inline void blur(Pane& p) {
    for (int pass = 0; pass < 2; ++pass) {
        for (int j = 0; j < p.lh; ++j) boxLine(p.low + (i64)j * p.lw, p.tmp + (i64)j * p.lw, p.lw, 1);
        for (int i = 0; i < p.lw; ++i) boxLine(p.tmp + i, p.low + i, p.lh, p.lw);
    }
}

// Насыщенность и молоко дешевле положить на клетки, чем на каждую точку.
inline void tone(Pane& p, const Look& l) {
    int mr = (int)((l.milkColor >> 16) & 255), mg = (int)((l.milkColor >> 8) & 255), mb = (int)(l.milkColor & 255);
    for (int i = 0, n = p.lw * p.lh; i < n; ++i) {
        int r = (int)((p.low[i] >> 16) & 255), g = (int)((p.low[i] >> 8) & 255), b = (int)(p.low[i] & 255);
        int y = (r * 77 + g * 150 + b * 29) >> 8;
        auto ch = [&](int c, int m) {
            c = iclamp(y + ((c - y) * l.saturation >> 8), 0, 255);
            return (u32)(c + (m - c) * l.milk / 255);
        };
        p.low[i] = 0xFF000000u | ch(r, mr) << 16 | ch(g, mg) << 8 | ch(b, mb);
    }
}

inline void prepare(Pane& p, const Look& l) { shrink(p); blur(p); tone(p, l); }

inline u32 lerp(u32 a, u32 b, u32 t) {
    u32 rb = (((a & 0xFF00FFu) * (256 - t) + (b & 0xFF00FFu) * t) >> 8) & 0xFF00FFu;
    u32 g = (((a & 0x00FF00u) * (256 - t) + (b & 0x00FF00u) * t) >> 8) & 0x00FF00u;
    return 0xFF000000u | rb | g;
}

inline u32 soft(const Pane& p, int x, int y) {
    // Середина клетки в 1/256 клетки.
    int u = ((x - p.area.x) * 256 + 128) / p.cell - 128, v = ((y - p.area.y) * 256 + 128) / p.cell - 128;
    u = iclamp(u, 0, (p.lw - 1) * 256); v = iclamp(v, 0, (p.lh - 1) * 256);
    int i = u >> 8, j = v >> 8, i1 = imin(i + 1, p.lw - 1), j1 = imin(j + 1, p.lh - 1);
    const u32* a = p.low + (i64)j * p.lw;
    const u32* b = p.low + (i64)j1 * p.lw;
    return lerp(lerp(a[i], a[i1], (u32)(u & 255)), lerp(b[i], b[i1], (u32)(u & 255)), (u32)(v & 255));
}

inline u32 sharp(const Pane& p, int x, int y) {
    return p.raw.row(iclamp(y, p.area.y, p.area.bottom() - 1))[iclamp(x, p.area.x, p.area.right() - 1)];
}

inline u32 brighten(u32 c, int d) {
    int r = (int)((c >> 16) & 255) + d, g = (int)((c >> 8) & 255) + d, b = (int)(c & 255) + d;
    return 0xFF000000u | (u32)iclamp(r, 0, 255) << 16 | (u32)iclamp(g, 0, 255) << 8 | (u32)iclamp(b, 0, 255);
}

// Косые полосы света. Окно едет, а они стоят на месте: от этого стекло и кажется стеклом.
inline int streak(int x, int y, int k) {
    struct S { int from, to, add; };
    constexpr S BANDS[] = { { 60, 190, 17 }, { 230, 270, 11 }, { 520, 800, 13 }, { 840, 870, 9 }, { 1090, 1180, 15 } };
    constexpr int PERIOD = 1320, EDGE = 14;
    int d = (x / k + y / k * 5 / 9) % PERIOD, sum = 0;
    for (const S& b : BANDS) {
        if (d < b.from || d > b.to) continue;
        int in = imin(imin(d - b.from, b.to - d), EDGE);
        sum += b.add * in / EDGE;
    }
    return sum;
}

// Точка стекла до того, как поверх легла сама поверхность окна.
inline u32 shade(const Pane& p, const Look& l, Rect f, int radius, int k, int x, int y) {
    int band = l.band * k;
    int left = x - f.x, right = f.right() - 1 - x, top = y - f.y, bottom = f.bottom() - 1 - y;
    int dx = imin(left, right), dy = imin(top, bottom);
    u32 c;
    if (dx >= band && dy >= band) {
        c = soft(p, x, y);
    } else {
        // Расстояние до края и направление внутрь. Угол скругляю не меньше кромки:
        // у острого угла преломление ломалось бы по диагонали.
        int rad = imax(radius, band);
        rad = imin(rad, imin(f.w, f.h) / 2);
        float nx = 0, ny = 0, dist;
        if (dx < rad && dy < rad) {
            float ax = (float)(rad - dx) - 0.5f, ay = (float)(rad - dy) - 0.5f, len = sqrtf_(ax * ax + ay * ay);
            dist = fmaxf_(0, (float)rad - len);
            nx = ax / len; ny = ay / len;
        } else if (dx < dy) { dist = (float)dx; nx = 1; }
        else { dist = (float)dy; ny = 1; }
        if (left > right) nx = -nx;
        if (top > bottom) ny = -ny;
        c = soft(p, x, y);
        if (dist < (float)band) {
            float u = 1 - dist / (float)band;
            float shift = (float)(l.bend * k) * u * u * (0.8f + 0.2f * u);      // (1-t)^2.2
            auto tap = [&](float scale) { return sharp(p, iround((float)x + nx * shift * scale), iround((float)y + ny * shift * scale)); };
            u32 bent = 0xFF000000u | (tap(0.84f) & 0xFF0000u) | (tap(1.0f) & 0xFF00u) | (tap(1.18f) & 0xFFu);
            c = lerp(c, bent, (u32)(u * 190));
            // Свет падает сверху слева, напротив выходит слабее.
            float lit = nx * 0.55f + ny * 0.83f;
            float edge = fclamp(1.6f - dist / (float)k, 0, 1);
            float shine = lit > 0 ? 0.22f + 0.78f * lit * lit : 0.10f + 0.34f * lit * lit;
            c = brighten(c, (int)((float)l.rim * edge * shine + 26 * u * u * u));
        }
    }
    return l.streaks ? brighten(c, streak(x, y, k)) : c;
}
}
