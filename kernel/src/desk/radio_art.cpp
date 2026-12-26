// ЫвакОС - внешность Радиоточки (см. radio_art.hpp).
#include "radio_art.hpp"
#include "../ui/glow.hpp"
#include "../ui/image.hpp"

namespace yvak::desk::radio {
namespace {
constexpr Color BRASS_HI = rgb(0xF6DFA0), BRASS = rgb(0xC1923F), BRASS_LOW = rgb(0x6B4715);
constexpr float PI_F = 3.14159265f, TAU_F = 6.2831853f;

u32 hash(int x, int y) {
    u32 h = (u32)x * 374761393u + (u32)y * 668265263u;
    h = (h ^ (h >> 13)) * 1274126177u;
    return h ^ (h >> 16);
}

// Плавный шум 0..255 на решётке, координаты с восемью дробными битами.
int noise(int x, int y) {
    int xi = x >> 8, yi = y >> 8, fx = x & 255, fy = y & 255;
    fx = fx * fx * (768 - 2 * fx) >> 16;
    fy = fy * fy * (768 - 2 * fy) >> 16;
    int a = (int)(hash(xi, yi) & 255), b = (int)(hash(xi + 1, yi) & 255);
    int c = (int)(hash(xi, yi + 1) & 255), d = (int)(hash(xi + 1, yi + 1) & 255);
    int top = a + ((b - a) * fx >> 8), low = c + ((d - c) * fx >> 8);
    return top + ((low - top) * fy >> 8);
}

// Орех: длинные волокна вдоль, поперёк них плавно изогнутые годовые кольца. Рисую вдвое
// мельче и растягиваю: дерево от этого только мягче, а экран 4K готов вчетверо быстрее.
bool walnut(Surface& out) {
    Surface s;
    int w = imax(2, out.w / 2), h = imax(2, out.h / 2);
    if (!s.alloc(w, h)) return false;
    float k = 540.0f / (float)h;
    static u32 ramp[256];
    for (int i = 0; i < 256; ++i) ramp[i] = i < 128 ? mix(rgb(0x24100A), rgb(0x5A2C16), (u32)i * 2) : mix(rgb(0x5A2C16), rgb(0x92532A), (u32)(i - 128) * 2);
    for (int y = 0; y < h; ++y) {
        u32* row = s.row(y);
        int yy = (int)((float)y * k * 256);
        for (int x = 0; x < w; ++x) {
            int xx = (int)((float)x * k * 256);
            int bend = noise(xx / 260, yy / 90) * 5 + noise(xx / 90, yy / 40);
            int ring = (yy / 5 + bend * 30) >> 2;
            int band = ring & 1023; if (band > 511) band = 1023 - band;
            int fibre = noise(xx / 60, yy / 2);
            int pore = noise(xx / 22, yy) > 214 ? 34 : 0;
            int v = 40 + band * 120 / 511 + fibre * 60 / 255 - pore;
            // Свет сверху, к краям темнее.
            int shade = 256 - y * 90 / h - (x < w / 2 ? w / 2 - x : x - w / 2) * 70 / w;
            row[x] = ramp[iclamp(v * shade >> 8, 0, 255)];
        }
    }
    scaleInto(s, out, true);
    s.release();
    return true;
}

// Радиоткань: переплетение светлых и тёмных нитей с золотой.
void cloth(Painter& p, Rect r) {
    Surface& s = p.surface();
    int k = p.pixelScale();
    for (int y = r.y * k; y < r.bottom() * k; ++y) {
        u32* row = s.row(y);
        for (int x = r.x * k; x < r.right() * k; ++x) {
            int cx = x / (3 * k), cy = y / (3 * k);
            bool over = (cx + cy) & 1;
            int v = (over ? 128 : 84) + (int)(hash(cx, over ? cy : 0) % 26) + (int)(hash(over ? 0 : cx, cy) % 18);
            bool gold = over ? cy % 9 == 0 : cx % 13 == 0;
            int dy = y - r.y * k, sh = 200 + imin(56, dy * 56 / (30 * k));
            v = v * sh >> 8;
            row[x] = gold ? rgb((u32)(v * 3 / 2 > 255 ? 255 : v * 3 / 2) << 16 | (u32)(v * 6 / 5) << 8 | (u32)(v / 2))
                          : rgb((u32)v << 16 | (u32)(v * 13 / 16) << 8 | (u32)(v * 9 / 16));
        }
    }
}

void brassFrame(Painter& p, Rect r, float rad, int t) {
    p.shadow(r, rad, 26, rgba(0x000000, 170), 8);
    p.fillRoundGradientV(r, rad, BRASS_HI, BRASS_LOW);
    p.fillRoundGradientV(r.inset(imax(1, t / 4)), rad - 1, BRASS, rgb(0xA87A30));
    p.fillRoundGradientV(r.inset(t - imax(1, t / 4)), rad - (float)t * 0.7f, BRASS_LOW, BRASS_HI);
}

// Точёная латунь: блик расходится от центра клиньями и мелкие круги от резца.
void brassDisc(Painter& p, float cx, float cy, float r) {
    p.fillCircle(cx, cy, r * 1.03f, BRASS_LOW);
    p.fillCircle(cx, cy, r, BRASS);
    Surface& s = p.surface();
    float k = (float)p.pixelScale(), R = r * k - 1.5f, X = cx * k, Y = cy * k;
    for (int y = (int)(Y - R); y <= (int)(Y + R); ++y) {
        u32* row = s.row(y);
        for (int x = (int)(X - R); x <= (int)(X + R); ++x) {
            float dx = (float)x - X, dy = (float)y - Y, d = sqrtf_(dx * dx + dy * dy);
            if (d > R) continue;
            float a = atan2f_(dy, dx);
            float v = 0.5f + 0.34f * cosf_(2 * a + 1.5f) + 0.12f * cosf_(6 * a + 0.4f);
            v += ((int)(d / k * 0.9f) & 1 ? 0.025f : -0.025f) + (float)((int)(hash((int)(d / k), 5) & 15) - 8) * 0.006f;
            row[x] = mix(rgb(0x8C5F20), rgb(0xFFE9AE), (u32)iclamp((int)(v * 255), 0, 255));
        }
    }
    p.strokeCircle(cx, cy, r, 2, rgba(0xFFF4D0, 170));
}

void vuFace(Painter& p, const Layout& l, Rect r) {
    brassFrame(p, r.inset(-6), 12, 6);
    p.fillRoundGradientV(r, 7, rgb(0xFFF3CF), rgb(0xEFCB82));
    float cx = (float)r.x + (float)r.w / 2, cy = (float)r.bottom() + (float)r.h * 0.18f, rad = (float)r.h * 0.92f;
    p.arc(cx, cy, rad, 2, -PI_F * 0.26f, PI_F * 0.10f, rgb(0x3A2A18));
    p.arc(cx, cy, rad, 5, PI_F * 0.10f, PI_F * 0.26f, rgb(0xC0281C));
    for (int i = 0; i <= 20; ++i) {
        float a = -PI_F * 0.76f + PI_F * 0.52f * (float)i / 20;
        float in = i % 5 ? 0.94f : 0.86f;
        p.line(cx + cosf_(a) * rad, cy + sinf_(a) * rad, cx + cosf_(a) * rad * in, cy + sinf_(a) * rad * in, i % 5 ? 1.2f : 2.4f,
               i > 14 ? rgb(0xC0281C) : rgb(0x3A2A18));
    }
    p.textIn(Rect(r.x, r.y + r.h * 52 / 100, r.w, 20), "УРОВЕНЬ", font(imax(11, (int)(13 * l.u)), SEMIBOLD), rgb(0x6A5030), AL_CENTER | AL_VCENTER);
}
}

void Layout::set(int w_, int h_) {
    w = w_; h = h_;
    u = (float)h / 1080;
    int mx = w * 45 / 1000, t = imax(8, (int)(14 * u));
    dial = Rect(mx, h * 55 / 1000, w - 2 * mx, h * 485 / 1000);
    glass = dial.inset(t);
    scale = Rect(glass.x + glass.w * 4 / 100, glass.y + glass.h * 47 / 100, glass.w * 92 / 100, glass.h * 47 / 100);
    knobR = imin(h * 98 / 1000, w * 62 / 1000);
    knobY = h * 725 / 1000;
    knobX[0] = mx + knobR + w * 2 / 100;
    knobX[1] = w - knobX[0];
    int dx = knobX[0] + knobR + w * 45 / 1000;
    deck = Rect(dx, h * 590 / 1000, w - 2 * dx, h * 215 / 1000);
    int eh = deck.h * 74 / 100, vw = imin(deck.w * 31 / 100, eh * 7 / 4), y = deck.y + (deck.h - eh) / 2;
    int air = (deck.w - 2 * vw - eh) / 4;
    vu[0] = Rect(deck.x + air, y, vw, eh);
    eye = Rect(vu[0].right() + air, y, eh, eh);
    vu[1] = Rect(eye.right() + air, y, vw, eh);
    int gap = imax(6, w / 220), kw = (deck.w - gap * (KEYS - 1)) / KEYS;
    for (int i = 0; i < KEYS; ++i) key[i] = Rect(deck.x + i * (kw + gap), h * 845 / 1000, kw, h * 100 / 1000);
}

bool paintCabinet(Surface& s, const Layout& l) {
    if (!walnut(s)) return false;
    Painter p(s);
    int k = p.pixelScale();
    // Рамка со стеклом. Лампы подсветки стоят снизу за шкалой.
    brassFrame(p, l.dial, 34 * l.u, l.glass.x - l.dial.x);
    p.fillRoundGradientV(l.glass, 22 * l.u, rgb(0x140B05), rgb(0x3A1D08));
    for (int i = 0; i < 4; ++i)
        glow(s, (l.glass.x + l.glass.w * (i * 2 + 1) / 8) * k, (l.glass.bottom() - l.glass.h / 5) * k, l.glass.h * 58 / 100 * k, 0xFF9A2E, 120);
    // Свечение вышло за скругления стекла, рамку поверх обвожу ещё раз.
    int t = l.glass.x - l.dial.x;
    p.strokeRound(l.dial, 34 * l.u, (float)t, BRASS);
    p.strokeRound(l.dial, 34 * l.u, 2, BRASS_HI);
    p.strokeRound(l.glass.inset(-2), 23 * l.u, 3, BRASS_LOW);
    // Деления шкалы в две линейки.
    Rect c = l.scale;
    int step = imax(5, (int)(9 * l.u));
    for (int x = c.x, i = 0; x <= c.right(); x += step, ++i) {
        int len = i % 10 == 0 ? 20 : i % 5 == 0 ? 14 : 8;
        len = (int)((float)len * l.u);
        p.vline(x, c.y, len, rgba(0xFFE6B0, i % 5 ? 120 : 230));
        p.vline(x, c.bottom() - len, len, rgba(0xFFE6B0, i % 5 ? 120 : 230));
    }
    p.hline(c.x, c.y, c.w, rgba(0xFFE6B0, 200));
    p.hline(c.x, c.bottom(), c.w, rgba(0xFFE6B0, 200));
    // Блик на стекле.
    Rect g = l.glass;
    float hi[8] = { (float)g.x + (float)g.w * 0.60f, (float)g.y, (float)g.x + (float)g.w * 0.80f, (float)g.y,
                    (float)g.x + (float)g.w * 0.66f, (float)g.bottom(), (float)g.x + (float)g.w * 0.46f, (float)g.bottom() };
    p.polygon(hi, 4, rgba(0xFFFFFF, 9));
    p.fillRound4(Rect(g.x + 4, g.y + 3, g.w - 8, g.h / 12), 20 * l.u, 20 * l.u, 40, 40, rgba(0xFFFFFF, 10));

    brassFrame(p, l.deck.inset(-8), 20, 8);
    cloth(p, l.deck);
    for (const Rect& r : l.vu) vuFace(p, l, r);
    const char* names[] = { "ГРОМКОСТЬ", "НАСТРОЙКА" };
    for (int i = 0; i < 2; ++i) {
        p.fillCircle((float)l.knobX[i], (float)l.knobY, (float)l.knobR * 1.12f, rgba(0x000000, 90));
        p.fillCircle((float)l.knobX[i], (float)l.knobY, (float)l.knobR * 0.98f, rgb(0x2A1A10));
        brassDisc(p, (float)l.knobX[i], (float)l.knobY, (float)l.knobR * 0.82f);
        // Риски вокруг ручки.
        for (int j = 0; j <= 20; ++j) {
            float a = PI_F * 0.5f + TAU_F * (0.5f - DIAL_SWEEP / 2) + TAU_F * DIAL_SWEEP * (float)j / 20 ;
            float r0 = (float)l.knobR * 1.16f, r1 = (float)l.knobR * (j % 5 ? 1.21f : 1.27f);
            p.line((float)l.knobX[i] + cosf_(a) * r0, (float)l.knobY + sinf_(a) * r0, (float)l.knobX[i] + cosf_(a) * r1, (float)l.knobY + sinf_(a) * r1,
                   j % 5 ? 2.0f : 3.0f, BRASS_HI);
        }
        p.textIn(Rect(l.knobX[i] - l.knobR * 2, l.knobY + l.knobR * 134 / 100, l.knobR * 4, 30), names[i],
                 font(imax(12, (int)(18 * l.u)), BOLD), BRASS_HI, AL_CENTER | AL_VCENTER);
    }
    return true;
}

void paintKnob(Painter& p, const Layout& l, int i, float turn, bool hot) {
    float cx = (float)l.knobX[i], cy = (float)l.knobY, r = (float)l.knobR;
    // Насечка по ободу крутится вместе с ручкой.
    float a0 = PI_F * 0.5f + TAU_F * (0.5f - DIAL_SWEEP / 2) + TAU_F * DIAL_SWEEP * turn;
    for (int j = 0; j < 60; ++j) {
        float a = a0 + TAU_F * (float)j / 60;
        p.line(cx + cosf_(a) * r * 0.88f, cy + sinf_(a) * r * 0.88f, cx + cosf_(a) * r * 0.97f, cy + sinf_(a) * r * 0.97f, 2.2f,
               sinf_(a) < 0 ? rgb(0x7A5434) : rgb(0x3E2817));
    }
    if (hot) p.fillCircle(cx, cy, r * 0.82f, rgba(0xFFF4D0, 40));
    p.line(cx + cosf_(a0) * r * 0.34f, cy + sinf_(a0) * r * 0.34f, cx + cosf_(a0) * r * 0.74f, cy + sinf_(a0) * r * 0.74f, r * 0.07f, rgb(0x8E1D12));
    p.fillCircle(cx, cy, r * 0.12f, BRASS_LOW);
    p.fillCircle(cx, cy - r * 0.01f, r * 0.10f, BRASS_HI);
}

void paintNeedle(Painter& p, const Layout& l, float x) {
    Rect c = l.scale;
    int xi = (int)x, w = imax(10, (int)(26 * l.u));
    int y0 = c.y - (int)(12 * l.u), h = c.h + (int)(24 * l.u);
    p.gradientH(Rect(xi - w, y0, w, h), rgba(0xFF3A1E, 0), rgba(0xFF3A1E, 80));
    p.gradientH(Rect(xi, y0, w, h), rgba(0xFF3A1E, 80), rgba(0xFF3A1E, 0));
    p.line(x, (float)y0, x, (float)(y0 + h), imax(3, (int)(4 * l.u)), rgb(0xFF4A2A));
    p.line(x - 0.7f, (float)y0, x - 0.7f, (float)(y0 + h), 1, rgb(0xFFC0A0));
}

void paintVu(Painter& p, Rect r, float level) {
    float cx = (float)r.x + (float)r.w / 2, cy = (float)r.bottom() + (float)r.h * 0.18f, rad = (float)r.h * 0.98f;
    float a = -PI_F * 0.78f + PI_F * 0.54f * (level < 0 ? 0 : level > 1.05f ? 1.05f : level);
    Painter::State st = p.save();
    p.clipRect(r);
    p.line(cx + 3, cy + 4, cx + cosf_(a) * rad + 3, cy + sinf_(a) * rad + 4, 2.5f, rgba(0x3A2A18, 60));
    p.line(cx, cy, cx + cosf_(a) * rad, cy + sinf_(a) * rad, 2.5f, rgb(0x1C120A));
    p.fillCircle(cx, cy, (float)r.h * 0.30f, rgb(0x2A1A10));
    p.fillRound4(Rect(r.x, r.y, r.w, r.h / 3), 7, 7, 30, 30, rgba(0xFFFFFF, 40));
    p.restore(st);
}

// Оптический индикатор 6Е5С: зелёный веер, тень сужается, когда станция поймана точно.
void paintEye(Painter& p, Rect r, float open, bool on) {
    float cx = (float)r.x + (float)r.w / 2, cy = (float)r.y + (float)r.h / 2, R = (float)r.w / 2;
    p.fillCircle(cx, cy, R, BRASS_LOW);
    p.fillCircle(cx, cy - 1, R * 0.97f, BRASS);
    p.fillCircle(cx, cy, R * 0.88f, rgb(0x050805));
    if (on) {
        float half_ = 0.06f + 0.80f * (open < 0 ? 0 : open > 1 ? 1 : open);     // половина тени, радиан
        float a0 = -PI_F + half_, a1 = PI_F - half_;          // у arc ноль сверху
        p.fillCircle(cx, cy, R * 0.86f, rgba(0x1E7A3A, 70));
        for (int i = 0; i < 6; ++i)
            p.arc(cx, cy, R * (0.34f + 0.09f * (float)i), R * 0.10f, a0, a1, mix(rgb(0x1FA050), rgb(0x8CFFB0), (u32)(60 + i * 36)));
        p.arc(cx, cy, R * 0.83f, R * 0.03f, a0, a1, rgb(0xD8FFE4));
    }
    p.fillCircle(cx, cy, R * 0.27f, rgb(0x0A0F0B));
    p.strokeCircle(cx, cy, R * 0.27f, 2, rgb(0x2C3A30));
    p.arc(cx, cy, R * 0.70f, R * 0.05f, -PI_F * 0.35f, -PI_F * 0.12f, rgba(0xFFFFFF, 60));
}

void paintKey(Painter& p, Rect r, const char* icon, const char* label, bool down, bool hot, bool lamp) {
    int sink = down ? r.h / 14 : 0, side = r.h / 9;
    p.fillRound(Rect(r.x - 3, r.y - 3, r.w + 6, r.h + 6), 10, rgba(0x0A0502, 220));
    Rect top(r.x, r.y + sink, r.w, r.h - side);
    p.fillRound(Rect(r.x, r.y + sink, r.w, r.h - sink), 8, rgb(0x8F7B58));
    p.fillRoundGradientV(top, 8, hot ? rgb(0xFFFBEC) : rgb(0xFAF0D8), down ? rgb(0xD6C49C) : rgb(0xE9DAB6));
    p.hline(top.x + 8, top.y + 1, top.w - 16, rgba(0xFFFFFF, 200));
    Color ink = down ? rgb(0x8E1D12) : rgb(0x3B2413);
    int is = iclamp(r.h * 36 / 100, 18, 48);
    p.iconCentered(icon, is, Rect(top.x, top.y + top.h * 8 / 100, top.w, top.h / 2), ink);
    p.textIn(Rect(top.x + 4, top.y + top.h * 60 / 100, top.w - 8, top.h * 34 / 100), label, font(imax(12, r.h * 18 / 100), BOLD), ink,
             AL_CENTER | AL_VCENTER | AL_ELLIPSIS);
    float lr = imax(3, r.h / 26);
    float lx = (float)top.right() - lr * 3, ly = (float)top.y + lr * 3;
    if (lamp) p.fillCircle(lx, ly, lr * 2.2f, rgba(0xFF9A2E, 90));
    p.fillCircle(lx, ly, lr, lamp ? rgb(0xFFB43C) : rgb(0xA58E66));
}
}
