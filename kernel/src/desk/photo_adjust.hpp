// ЫвакОС - правка снимка: поворот, отражение, кадр и цвет. Всё хранится числами, сам снимок
// не портится. Ядра тут нет, проверяет tests/test_photo.cpp.
#pragma once
#include "../types.h"

namespace yvak::desk::photo {
struct Frame { int x = 0, y = 0, w = 0, h = 0; };
struct Params {
    int quarter = 0;                 // четверти оборота по часовой
    bool flip = false;               // отражение слева направо, до поворота
    Frame crop;                      // в уже повёрнутом снимке, w == 0 - целиком
    int light = 0, contrast = 0, shadows = 0, sat = 0, warm = 0;   // -100..100
    int sharp = 0;                   // 0..100
    bool operator==(const Params& o) const {
        return quarter == o.quarter && flip == o.flip && crop.x == o.crop.x && crop.y == o.crop.y && crop.w == o.crop.w &&
               crop.h == o.crop.h && sameColor(o);
    }
    bool sameColor(const Params& o) const {
        return light == o.light && contrast == o.contrast && shadows == o.shadows && sat == o.sat && warm == o.warm && sharp == o.sharp;
    }
};
struct Pixels { const u32* px; int w, h, stride; };

inline int turnedW(const Params& p, int w, int h) { return p.quarter & 1 ? h : w; }
inline int turnedH(const Params& p, int w, int h) { return p.quarter & 1 ? w : h; }
inline Frame fullFrame(const Params& p, int w, int h) { return { 0, 0, turnedW(p, w, h), turnedH(p, w, h) }; }

// Кадр внутри снимка и не меньше least точек.
inline Frame clampFrame(Frame f, int w, int h, int least = 16) {
    if (least > w) least = w;
    if (least > h) least = h;
    if (f.w < least) f.w = least;
    if (f.h < least) f.h = least;
    if (f.w > w) f.w = w;
    if (f.h > h) f.h = h;
    if (f.x < 0) f.x = 0;
    if (f.y < 0) f.y = 0;
    if (f.x + f.w > w) f.x = w - f.w;
    if (f.y + f.h > h) f.y = h - f.h;
    return f;
}
// Самый большой кадр с отношением rw:rh с тем же центром, что у f.
inline Frame withRatio(Frame f, int rw, int rh) {
    if (rw <= 0 || rh <= 0) return f;
    int cx = f.x * 2 + f.w, cy = f.y * 2 + f.h, w = f.w, h = (int)((i64)f.w * rh / rw);
    if (h > f.h) { h = f.h; w = (int)((i64)f.h * rw / rh); }
    return { (cx - w) / 2, (cy - h) / 2, w, h };
}

// Поворот всего снимка на четверть вместе с кадром. w, h - снимок до этого поворота.
inline void turn(Params& p, int w, int h, bool clockwise) {
    int tw = turnedW(p, w, h), th = turnedH(p, w, h);
    Frame c = p.crop;
    if (c.w) p.crop = clockwise ? Frame{ th - c.y - c.h, c.x, c.h, c.w } : Frame{ c.y, tw - c.x - c.w, c.h, c.w };
    p.quarter = (p.quarter + (clockwise ? 1 : 3)) & 3;
}
// Отражение того, что видно: слева направо или сверху вниз.
inline void mirror(Params& p, int w, int h, bool vertical) {
    int tw = turnedW(p, w, h), th = turnedH(p, w, h);
    if (p.crop.w) { if (vertical) p.crop.y = th - p.crop.y - p.crop.h; else p.crop.x = tw - p.crop.x - p.crop.w; }
    // Отражение стоит до поворота: повёрнутое на четверть отражается по другой оси.
    p.flip = !p.flip;
    p.quarter = (4 - p.quarter + (vertical ? 2 : 0)) & 3;
}

// Повёрнутый и обрезанный снимок в out (c.w на c.h).
inline void geometry(const Pixels& s, const Params& p, Frame c, u32* out, int stride) {
    // Точка снимка для угла кадра и шаг по снимку вдоль строки и столбца.
    int tw = turnedW(p, s.w, s.h), th = turnedH(p, s.w, s.h);
    auto at = [&](int x, int y, i64& sx, i64& sy) {
        switch (p.quarter & 3) {
            case 0: sx = x; sy = y; break;
            case 1: sx = y; sy = tw - 1 - x; break;
            case 2: sx = tw - 1 - x; sy = th - 1 - y; break;
            default: sx = th - 1 - y; sy = x; break;
        }
        if (p.flip) sx = s.w - 1 - sx;
    };
    i64 x0, y0, x1, y1, x2, y2;
    at(c.x, c.y, x0, y0); at(c.x + 1, c.y, x1, y1); at(c.x, c.y + 1, x2, y2);
    i64 dx = (y1 - y0) * s.stride + (x1 - x0), dy = (y2 - y0) * s.stride + (x2 - x0), start = y0 * s.stride + x0;
    for (int y = 0; y < c.h; ++y) {
        const u32* q = s.px + start + dy * y;
        u32* o = out + (i64)y * stride;
        for (int x = 0; x < c.w; ++x) o[x] = q[dx * x];
    }
}

class Tone {
public:
    explicit Tone(const Params& p) : sat_(256 + p.sat * 256 / 100) {
        for (int i = 0; i < 256; ++i) {
            float v = (float)i / 255;
            v = bend(v, (float)p.light / 100);
            float dark = 1 - v;
            v += (float)p.shadows / 100 * 0.8f * v * dark * dark * dark;
            float c = (float)p.contrast / 100;
            v = c > 0 ? v + c * (3 * v * v - 2 * v * v * v - v) : v + c * 0.5f * (v - 0.5f);
            float w = (float)p.warm / 100 * 0.45f;
            r_[i] = byte(bend(v, w)); g_[i] = byte(bend(v, w * 0.15f)); b_[i] = byte(bend(v, -w));
        }
    }
    u32 operator()(u32 c) const {
        int a = (int)(c >> 24), r = r_[c >> 16 & 255], g = g_[c >> 8 & 255], b = b_[c & 255];
        if (sat_ != 256) {
            int y = (r * 54 + g * 183 + b * 19) >> 8;
            r = clip(y + ((r - y) * sat_ >> 8)); g = clip(y + ((g - y) * sat_ >> 8)); b = clip(y + ((b - y) * sat_ >> 8));
        }
        // Цвет хранится умноженным на прозрачность и больше неё не бывает.
        if (a < 255) { r = r < a ? r : a; g = g < a ? g : a; b = b < a ? b : a; }
        return (u32)a << 24 | (u32)r << 16 | (u32)g << 8 | (u32)b;
    }
private:
    int sat_;
    u8 r_[256], g_[256], b_[256];
    static float bend(float v, float k) { return v + k * v * (1 - v); }
    static u8 byte(float v) { v = v * 255 + 0.5f; return (u8)(v < 0 ? 0 : v > 255 ? 255 : v); }
    static int clip(int v) { return v < 0 ? 0 : v > 255 ? 255 : v; }
};

inline bool plain(const Params& p) { return p.sameColor(Params()); }

// Строки from..to снимка s в out. Резкость смотрит на соседей, поэтому out - другое место.
inline void color(const Pixels& s, const Params& p, const Tone& tone, u32* out, int stride, int from, int to) {
    for (int y = from; y < to; ++y) {
        const u32* q = s.px + (i64)y * s.stride;
        u32* o = out + (i64)y * stride;
        if (!p.sharp || y == 0 || y == s.h - 1) { for (int x = 0; x < s.w; ++x) o[x] = tone(q[x]); continue; }
        for (int x = 0; x < s.w; ++x) {
            u32 c = q[x];
            if (x && x < s.w - 1) {
                u32 n[4] = { q[x - 1], q[x + 1], q[x - s.stride], q[x + s.stride] }, r = c & 0xFF000000u;
                for (int sh = 0; sh < 24; sh += 8) {
                    int v = (int)(c >> sh & 255), sum = 0;
                    for (u32 k : n) sum += (int)(k >> sh & 255);
                    v += (v * 4 - sum) * p.sharp / 200;
                    r |= (u32)(v < 0 ? 0 : v > 255 ? 255 : v) << sh;
                }
                c = r;
            }
            o[x] = tone(c);
        }
    }
}

// Цвет сам: растянуть до полного размаха и поправить среднюю яркость.
inline void autoColor(const Pixels& s, Params& p) {
    u32 hist[256] = {}, total = 0;
    for (int y = 0; y < s.h; y += 2)
        for (int x = 0; x < s.w; x += 2) {
            u32 c = s.px[(i64)y * s.stride + x];
            if (c >> 24 < 200) continue;
            ++hist[((c >> 16 & 255) * 54 + (c >> 8 & 255) * 183 + (c & 255) * 19) >> 8];
            ++total;
        }
    if (!total) return;
    int lo = -1, hi = 255;
    u32 sum = 0;
    u64 mean = 0;
    for (int i = 0; i < 256; ++i) {
        sum += hist[i];
        mean += (u64)hist[i] * (u32)i;
        if (lo < 0 && sum > total / 100) lo = i;
        if (sum <= total - total / 100) hi = i;
    }
    auto lim = [](int v, int a, int b) { return v < a ? a : v > b ? b : v; };
    p.light = lim((118 - (int)(mean / total)) * 3 / 2, -50, 70);
    p.contrast = lim((225 - (hi - lo)) / 2, 0, 60);
    p.shadows = lim((40 - lo) / 2, 0, 15);
    p.sat = 10;
}
}
