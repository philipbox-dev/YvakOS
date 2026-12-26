#include "skin.hpp"
#include "../ui/locale.hpp"
// ЫвакОС - реализация рисования (сглаживание через расстояние до края фигуры).
#include "gfx.hpp"
#include "blit.hpp"
#include "emoji.hpp"
#include "icons.hpp"
#include "../mem/heap.hpp"
#include "../lib/string.h"

namespace yvak::ui {
Color mix(Color a, Color b, u32 t) {
    if (t >= 255) return b;
    u32 it = 255 - t;
    u32 ra = (a >> 16) & 255, ga = (a >> 8) & 255, ba = a & 255, aa = a >> 24;
    u32 rb = (b >> 16) & 255, gb = (b >> 8) & 255, bb = b & 255, ab = b >> 24;
    u32 r = (ra * it + rb * t + 127) / 255;
    u32 g = (ga * it + gb * t + 127) / 255;
    u32 bl = (ba * it + bb * t + 127) / 255;
    u32 al = (aa * it + ab * t + 127) / 255;
    return (al << 24) | (r << 16) | (g << 8) | bl;
}

float sinf_(float x) {
    const float PI = 3.14159265f, TWO_PI = 6.2831853f;
    while (x > PI) x -= TWO_PI;
    while (x < -PI) x += TWO_PI;

    float y = 1.27323954f * x - 0.405284735f * x * fabsf_(x);
    return 0.225f * (y * fabsf_(y) - y) + y;
}
float cosf_(float x) { return sinf_(x + 1.57079632f); }
float atan2f_(float y, float x) {
    const float PI = 3.14159265f;
    float ax = fabsf_(x), ay = fabsf_(y);
    float mx = fmaxf_(ax, ay), mn = fminf_(ax, ay);
    if (mx < 1e-9f) return 0;
    float a = mn / mx;
    float s = a * a;
    float r = ((-0.0464964749f * s + 0.15931422f) * s - 0.327622764f) * s * a + a;
    if (ay > ax) r = 1.57079637f - r;
    if (x < 0) r = PI - r;
    if (y < 0) r = -r;
    return r;
}

namespace {

inline u32 cov255(float v) {
    if (v <= 0) return 0;
    if (v >= 1) return 255;
    return (u32)(v * 255.0f + 0.5f);
}

u8 g_textLut[256];
bool g_lutReady = false;
void buildLut() {
    for (int i = 0; i < 256; ++i) {
        float v = (float)i / 255.0f;
        float g = sqrtf_(v);
        float m = v * 0.62f + g * 0.38f;
        g_textLut[i] = (u8)cov255(m);
    }
    g_lutReady = true;
}
}

void* allocBytes(u64 n) { return heap::kmallocFrom(n, __builtin_return_address(0)); }
void  freeBytes(void* p) { heap::kfree(p); }

bool Surface::alloc(int w_, int h_) {
    release();
    if (w_ <= 0 || h_ <= 0) return false;
    px = (u32*)allocBytes((u64)w_ * h_ * 4);
    if (!px) return false;
    w = w_; h = h_; stride = w_; owned = true;
    memset(px, 0, (u64)w * h * 4);
    return true;
}

void Surface::release() {
    if (owned && px) freeBytes(px);
    px = nullptr; w = h = stride = 0; owned = false;
}

bool Surface::resize(int w_, int h_) {
    if (px && w == w_ && h == h_) return true;
    return alloc(w_, h_);
}

void Surface::clear(u32 v) {
    for (int y = 0; y < h; ++y) {
        u32* r = row(y);
        if (v == 0) memset(r, 0, (u64)w * 4);
        else for (int x = 0; x < w; ++x) r[x] = v;
    }
}

Painter::Painter(Surface& s) : s_(s), clip_(0, 0, s.w, s.h), k_(s.scale > 0 ? s.scale : 1) {
    if (!g_lutReady) buildLut();
}

void Painter::clipRect(Rect r) { clip_ = clip_.intersect(up(r).offset(ox_, oy_)); }

namespace {
int divDown(int a, int k) { return a >= 0 ? a / k : -((-a + k - 1) / k); }
int divUp(int a, int k) { return -divDown(-a, k); }
}

Rect Painter::clipLocal() const {
    Rect c = clip_.offset(-ox_, -oy_);
    if (k_ == 1) return c;
    int x0 = divDown(c.x, k_), y0 = divDown(c.y, k_);
    return Rect(x0, y0, divUp(c.right(), k_) - x0, divUp(c.bottom(), k_) - y0);
}

void Painter::span(int x0, int x1, int y, u32 pc) {
    if (y < clip_.y || y >= clip_.bottom()) return;
    if (x0 < clip_.x) x0 = clip_.x;
    if (x1 > clip_.right()) x1 = clip_.right();
    if (x1 <= x0) return;
    u32* p = s_.row(y) + x0;
    int n = x1 - x0;
    if ((pc >> 24) == 255) {
        u64 v = ((u64)pc << 32) | pc;
        if (((u64)p & 7) && n) { *p++ = pc; --n; }
        u64* q = (u64*)p;
        for (int i = 0; i < n / 2; ++i) q[i] = v;
        if (n & 1) p[n - 1] = pc;
    } else {
        for (int i = 0; i < n; ++i) p[i] = over(p[i], pc);
    }
}

void Painter::plot(int x, int y, u32 pc, u32 cov) {
    if (!cov) return;
    if (!clip_.contains(x, y)) return;
    u32* p = s_.row(y) + x;
    *p = over(*p, cov >= 255 ? pc : scalePx(pc, cov + (cov >> 7)));
}

void Painter::fill(Rect r, Color c) {
    c = fade(c, alpha_);
    if (!(c >> 24)) return;
    Rect a = up(r).offset(ox_, oy_).intersect(clip_);
    if (a.empty()) return;
    u32 pc = premul(c);
    for (int y = a.y; y < a.bottom(); ++y) span(a.x, a.right(), y, pc);
}

void Painter::gradientV(Rect r, Color top, Color bottom) {
    Rect a = up(r).offset(ox_, oy_);
    Rect v = a.intersect(clip_);
    if (v.empty()) return;
    for (int y = v.y; y < v.bottom(); ++y) {
        u32 t = a.h > 1 ? (u32)((y - a.y) * 255 / (a.h - 1)) : 0;
        span(v.x, v.right(), y, premul(fade(mix(top, bottom, t), alpha_)));
    }
}

void Painter::gradientH(Rect r, Color left, Color right) {
    Rect a = up(r).offset(ox_, oy_);
    Rect v = a.intersect(clip_);
    if (v.empty()) return;
    for (int x = v.x; x < v.right(); ++x) {
        u32 t = a.w > 1 ? (u32)((x - a.x) * 255 / (a.w - 1)) : 0;
        u32 pc = premul(fade(mix(left, right, t), alpha_));
        for (int y = v.y; y < v.bottom(); ++y) { u32* p = s_.row(y) + x; *p = over(*p, pc); }
    }
}

void Painter::roundImpl(Rect rr, float tl, float tr, float br, float bl, Color c, float sw,
                        Color c2, bool grad) {
    Rect r = up(rr).offset(ox_, oy_);
    Rect v = r.intersect(clip_);
    if (v.empty()) return;
    tl *= k_; tr *= k_; br *= k_; bl *= k_; sw *= k_;
    float maxR = fminf_((float)r.w, (float)r.h) * 0.5f;
    tl = fclamp(tl, 0, maxR); tr = fclamp(tr, 0, maxR);
    br = fclamp(br, 0, maxR); bl = fclamp(bl, 0, maxR);
    float cx = r.x + r.w * 0.5f, cy = r.y + r.h * 0.5f;
    float hw = r.w * 0.5f, hh = r.h * 0.5f;
    bool stroke = sw > 0;
    int topBand = iceil(fmaxf_(tl, tr)) + 1, botBand = iceil(fmaxf_(bl, br)) + 1;
    int edge = stroke ? iceil(sw) + 1 : 0;
    Color c0 = fade(c, alpha_), c1 = fade(c2, alpha_);

    auto sdf = [&](float px, float py) -> float {
        float rc = px < cx ? (py < cy ? tl : bl) : (py < cy ? tr : br);
        float qx = fabsf_(px - cx) - (hw - rc);
        float qy = fabsf_(py - cy) - (hh - rc);
        float ox = fmaxf_(qx, 0), oy = fmaxf_(qy, 0);
        float outside = (ox > 0 || oy > 0) ? sqrtf_(ox * ox + oy * oy) : 0;
        float inside = fminf_(fmaxf_(qx, qy), 0);
        return outside + inside - rc;
    };
    auto covAt = [&](float d) -> u32 {
        float f = fclamp(0.5f - d, 0, 1);
        if (stroke) f -= fclamp(0.5f - (d + sw), 0, 1);
        return cov255(f);
    };

    for (int y = v.y; y < v.bottom(); ++y) {
        u32 pc;
        if (grad) {
            u32 t = r.h > 1 ? (u32)((y - r.y) * 255 / (r.h - 1)) : 0;
            pc = premul(mix(c0, c1, t));
        } else pc = premul(c0);
        if (!(pc >> 24)) continue;
        float py = y + 0.5f;
        int ry = y - r.y;
        bool band = ry < topBand || ry >= r.h - botBand;
        bool strokeRow = stroke && (ry < edge || ry >= r.h - edge);
        if (!band && !stroke) {
            span(v.x, v.right(), y, pc);
            continue;
        }
        if (!band && stroke && !strokeRow) {
            for (int x = v.x; x < imin(v.right(), r.x + edge); ++x)
                plot(x, y, pc, covAt(sdf(x + 0.5f, py)));
            for (int x = imax(v.x, r.right() - edge); x < v.right(); ++x)
                plot(x, y, pc, covAt(sdf(x + 0.5f, py)));
            continue;
        }

        int lr = iceil(py < cy ? tl : bl) + 1, rrad = iceil(py < cy ? tr : br) + 1;
        if (stroke) { lr = imax(lr, edge); rrad = imax(rrad, edge); }
        int midL = r.x + lr, midR = r.right() - rrad;
        if (strokeRow || midL >= midR) {
            for (int x = v.x; x < v.right(); ++x) plot(x, y, pc, covAt(sdf(x + 0.5f, py)));
        } else {
            for (int x = v.x; x < imin(v.right(), midL); ++x) plot(x, y, pc, covAt(sdf(x + 0.5f, py)));
            if (!stroke) span(imax(v.x, midL), imin(v.right(), midR), y, pc);
            for (int x = imax(v.x, midR); x < v.right(); ++x) plot(x, y, pc, covAt(sdf(x + 0.5f, py)));
        }
    }
}

void Painter::fillRound(Rect r, float radius, Color c) {
    if (radius <= 0.01f) { fill(r, c); return; }
    roundImpl(r, radius, radius, radius, radius, c, 0, c, false);
}
void Painter::fillRound4(Rect r, float tl, float tr, float br, float bl, Color c) {
    roundImpl(r, tl, tr, br, bl, c, 0, c, false);
}
static float g_strokeK = 1.0f;
void Painter::setStrokeScale(int borderPx) { g_strokeK = borderPx / 2.0f; }
void Painter::strokeRound(Rect r, float radius, float width, Color c) {
    if (g_strokeK <= 0.0f) return;
    roundImpl(r, radius, radius, radius, radius, c, width * g_strokeK, c, false);
}
void Painter::strokeRound4(Rect r, float tl, float tr, float br, float bl, float width, Color c) {
    if (g_strokeK <= 0.0f) return;
    roundImpl(r, tl, tr, br, bl, c, width * g_strokeK, c, false);
}
void Painter::fillRoundGradientV(Rect r, float radius, Color top, Color bottom) {
    roundImpl(r, radius, radius, radius, radius, top, 0, bottom, true);
}

void Painter::fillCircle(float cx, float cy, float r, Color c) {
    c = fade(c, alpha_);
    u32 pc = premul(c);
    if (!(pc >> 24)) return;
    cx = cx * k_ + ox_; cy = cy * k_ + oy_; r *= k_;
    int x0 = ifloor(cx - r - 1), x1 = iceil(cx + r + 1), y0 = ifloor(cy - r - 1), y1 = iceil(cy + r + 1);
    Rect v = Rect(x0, y0, x1 - x0, y1 - y0).intersect(clip_);
    for (int y = v.y; y < v.bottom(); ++y) {
        float dy = y + 0.5f - cy;

        float in2 = (r - 1) * (r - 1) - dy * dy;
        int sx0 = v.right(), sx1 = v.right();
        if (in2 > 0 && r > 1) {
            float hwid = sqrtf_(in2);
            sx0 = iceil(cx - hwid); sx1 = ifloor(cx + hwid);
        }
        for (int x = v.x; x < v.right(); ++x) {
            if (x >= sx0 && x < sx1) { span(x, sx1, y, pc); x = sx1 - 1; continue; }
            float dx = x + 0.5f - cx;
            float d = sqrtf_(dx * dx + dy * dy) - r;
            plot(x, y, pc, cov255(0.5f - d));
        }
    }
}

void Painter::strokeCircle(float cx, float cy, float r, float w, Color c) {
    c = fade(c, alpha_);
    u32 pc = premul(c);
    if (!(pc >> 24)) return;
    cx = cx * k_ + ox_; cy = cy * k_ + oy_; r *= k_; w *= k_;
    float R = r + w * 0.5f + 1;
    int x0 = ifloor(cx - R), x1 = iceil(cx + R), y0 = ifloor(cy - R), y1 = iceil(cy + R);
    Rect v = Rect(x0, y0, x1 - x0, y1 - y0).intersect(clip_);
    float hw = w * 0.5f;
    for (int y = v.y; y < v.bottom(); ++y) {
        float dy = y + 0.5f - cy;
        for (int x = v.x; x < v.right(); ++x) {
            float dx = x + 0.5f - cx;
            float d = fabsf_(sqrtf_(dx * dx + dy * dy) - r) - hw;
            if (d < 0.5f) plot(x, y, pc, cov255(0.5f - d));
        }
    }
}

void Painter::arc(float cx, float cy, float r, float w, float a0, float a1, Color c) {
    c = fade(c, alpha_);
    u32 pc = premul(c);
    if (!(pc >> 24) || a1 <= a0) return;
    const float TWO_PI = 6.2831853f;
    if (a1 - a0 >= TWO_PI - 0.001f) { strokeCircle(cx, cy, r, w, c); return; }
    cx = cx * k_ + ox_; cy = cy * k_ + oy_; r *= k_; w *= k_;
    float R = r + w * 0.5f + 1;
    int x0 = ifloor(cx - R), x1 = iceil(cx + R), y0 = ifloor(cy - R), y1 = iceil(cy + R);
    Rect v = Rect(x0, y0, x1 - x0, y1 - y0).intersect(clip_);
    float hw = w * 0.5f;

    float e0x = cx + sinf_(a0) * r, e0y = cy - cosf_(a0) * r;
    float e1x = cx + sinf_(a1) * r, e1y = cy - cosf_(a1) * r;
    for (int y = v.y; y < v.bottom(); ++y) {
        float py = y + 0.5f;
        for (int x = v.x; x < v.right(); ++x) {
            float px = x + 0.5f;
            float dx = px - cx, dy = py - cy;
            float ang = atan2f_(dx, -dy);
            if (ang < 0) ang += TWO_PI;
            float a = ang;
            while (a < a0) a += TWO_PI;
            float d;
            if (a <= a1) d = fabsf_(sqrtf_(dx * dx + dy * dy) - r) - hw;
            else {
                float d0x = px - e0x, d0y = py - e0y, d1x = px - e1x, d1y = py - e1y;
                float q0 = sqrtf_(d0x * d0x + d0y * d0y), q1 = sqrtf_(d1x * d1x + d1y * d1y);
                d = fminf_(q0, q1) - hw;
            }
            if (d < 0.5f) plot(x, y, pc, cov255(0.5f - d));
        }
    }
}

void Painter::line(float x0, float y0, float x1, float y1, float w, Color c) {
    c = fade(c, alpha_);
    u32 pc = premul(c);
    if (!(pc >> 24)) return;
    x0 = x0 * k_ + ox_; y0 = y0 * k_ + oy_; x1 = x1 * k_ + ox_; y1 = y1 * k_ + oy_;
    float hw = w * k_ * 0.5f;
    int bx0 = ifloor(fminf_(x0, x1) - hw - 1), bx1 = iceil(fmaxf_(x0, x1) + hw + 1);
    int by0 = ifloor(fminf_(y0, y1) - hw - 1), by1 = iceil(fmaxf_(y0, y1) + hw + 1);
    Rect v = Rect(bx0, by0, bx1 - bx0, by1 - by0).intersect(clip_);
    float vx = x1 - x0, vy = y1 - y0;
    float len2 = vx * vx + vy * vy;

    for (int y = v.y; y < v.bottom(); ++y) {
        float py = y + 0.5f;
        for (int x = v.x; x < v.right(); ++x) {
            float px = x + 0.5f;
            float t = len2 > 0 ? ((px - x0) * vx + (py - y0) * vy) / len2 : 0;
            t = fclamp(t, 0, 1);
            float qx = px - (x0 + vx * t), qy = py - (y0 + vy * t);
            float d = sqrtf_(qx * qx + qy * qy) - hw;
            if (d < 0.5f) plot(x, y, pc, cov255(0.5f - d));
        }
    }
}

void Painter::polygon(const float* xy, int n, Color c) {
    if (n < 3) return;
    c = fade(c, alpha_);
    u32 pc = premul(c);
    float minx = xy[0], maxx = xy[0], miny = xy[1], maxy = xy[1];
    for (int i = 1; i < n; ++i) {
        minx = fminf_(minx, xy[2 * i]); maxx = fmaxf_(maxx, xy[2 * i]);
        miny = fminf_(miny, xy[2 * i + 1]); maxy = fmaxf_(maxy, xy[2 * i + 1]);
    }
    int bx0 = ifloor(minx * k_) + ox_, bx1 = iceil(maxx * k_) + ox_ + 1;
    int by0 = ifloor(miny * k_) + oy_, by1 = iceil(maxy * k_) + oy_ + 1;
    Rect v = Rect(bx0, by0, bx1 - bx0, by1 - by0).intersect(clip_);
    if (v.empty() || v.w > 4096) return;
    float* acc = (float*)allocBytes((u64)v.w * sizeof(float));
    if (!acc) return;
    const int SUB = 4;
    for (int y = v.y; y < v.bottom(); ++y) {
        for (int i = 0; i < v.w; ++i) acc[i] = 0;
        for (int s = 0; s < SUB; ++s) {
            float sy = y + (s + 0.5f) / SUB - oy_;
            float xs[32]; int nx = 0;
            for (int i = 0; i < n && nx < 32; ++i) {
                float ax = xy[2 * i] * k_, ay = xy[2 * i + 1] * k_;
                float bx = xy[2 * ((i + 1) % n)] * k_, by = xy[2 * ((i + 1) % n) + 1] * k_;
                if ((ay <= sy && by > sy) || (by <= sy && ay > sy)) {
                    xs[nx++] = ax + (sy - ay) * (bx - ax) / (by - ay) + ox_;
                }
            }
            for (int i = 1; i < nx; ++i) { float t = xs[i]; int j = i - 1; while (j >= 0 && xs[j] > t) { xs[j + 1] = xs[j]; --j; } xs[j + 1] = t; }
            for (int i = 0; i + 1 < nx; i += 2) {
                float xa = fmaxf_(xs[i], (float)v.x), xb = fminf_(xs[i + 1], (float)v.right());
                if (xb <= xa) continue;
                int ia = ifloor(xa), ib = ifloor(xb);
                if (ia == ib) { acc[ia - v.x] += (xb - xa) / SUB; continue; }
                acc[ia - v.x] += (ia + 1 - xa) / SUB;
                for (int k = ia + 1; k < ib; ++k) acc[k - v.x] += 1.0f / SUB;
                if (ib < v.right()) acc[ib - v.x] += (xb - ib) / SUB;
            }
        }
        for (int i = 0; i < v.w; ++i) if (acc[i] > 0) plot(v.x + i, y, pc, cov255(acc[i]));
    }
    freeBytes(acc);
}

void Painter::shadow(Rect rr, float radius, int blur, Color c, int dy) {
    c = fade(c, alpha_);
    if (!(c >> 24) || blur <= 0) return;
    Rect r = up(rr).offset(ox_, oy_ + dy * k_);
    radius *= k_; blur *= k_;
    Rect bb = r.inset(-blur);
    Rect v = bb.intersect(clip_);
    if (v.empty()) return;
    float cx = r.x + r.w * 0.5f, cy = r.y + r.h * 0.5f, hw = r.w * 0.5f, hh = r.h * 0.5f;
    float rc = fminf_(radius, fminf_(hw, hh));
    float inv = 1.0f / blur;
    u32 base = premul(c);
    for (int y = v.y; y < v.bottom(); ++y) {
        float py = y + 0.5f;
        bool midRow = py > r.y + rc && py < r.bottom() - rc;
        for (int x = v.x; x < v.right(); ++x) {
            if (midRow && x >= r.x && x < r.right()) { x = r.right() - 1; continue; }
            float px = x + 0.5f;
            float qx = fabsf_(px - cx) - (hw - rc), qy = fabsf_(py - cy) - (hh - rc);
            float ox = fmaxf_(qx, 0), oy = fmaxf_(qy, 0);
            float d = ((ox > 0 || oy > 0) ? sqrtf_(ox * ox + oy * oy) : fmaxf_(qx, qy)) - rc;

            float t = fclamp((d + blur * 0.35f) * inv * 0.74f, 0, 1);
            if (t >= 1) continue;
            float a = 1 - t * t * (3 - 2 * t);
            plot(x, y, base, cov255(a));
        }
    }
}

void Painter::blit(const Surface& src, int x, int y) {
    blitPart(src, Rect(0, 0, src.w / src.scale, src.h / src.scale), x, y);
}

// Поверхность того же масштаба копируется точка в точку, чужая растягивается. Сюда
// попадают обои программ и картинки: они гладко размываются, а не идут ступеньками.
void Painter::blitPart(const Surface& src, Rect sr, int x, int y) {
    int ss = src.scale;
    sr = sr.intersect(Rect(0, 0, src.w / ss, src.h / ss));
    if (ss == k_) { copyPixels(src, up(sr), x * k_, y * k_); return; }
    Surface part;
    part.px = src.row(sr.y * ss) + sr.x * ss;
    part.w = sr.w * ss; part.h = sr.h * ss; part.stride = src.stride;
    blitScaled(part, Rect(x, y, sr.w, sr.h), true);
}

void Painter::blitPixels(const Surface& src, int px, int py) {
    Rect d = Rect(px + ox_, py + oy_, src.w, src.h);
    Rect v = d.intersect(clip_);
    if (v.empty()) return;
    if (alpha_ < 255) { copyPixels(src, src.rect(), px, py); return; }
    int sx = v.x - d.x, sy = v.y - d.y;
    for (int j = 0; j < v.h; ++j) blit::blendRow(s_.row(v.y + j) + v.x, src.row(sy + j) + sx, v.w);
}

void Painter::copyPixels(const Surface& src, Rect sr, int x, int y) {
    sr = sr.intersect(src.rect());
    Rect d = Rect(x + ox_, y + oy_, sr.w, sr.h);
    Rect v = d.intersect(clip_);
    if (v.empty()) return;
    int sx = sr.x + (v.x - d.x), sy = sr.y + (v.y - d.y);
    u32 k = alpha_ + (alpha_ >> 7);
    for (int j = 0; j < v.h; ++j) {
        const u32* s = src.row(sy + j) + sx;
        u32* p = s_.row(v.y + j) + v.x;
        if (alpha_ >= 255) blit::compositeRow(p, s, v.w);
        else for (int i = 0; i < v.w; ++i) p[i] = over(p[i], scalePx(s[i], k));
    }
}

namespace {
inline u32 lerpPx(u32 a, u32 b, u32 t) {
    u32 it = 256 - t;
    u32 rb = (((a & 0xFF00FFu) * it + (b & 0xFF00FFu) * t) >> 8) & 0xFF00FFu;
    u32 ag = (((a >> 8) & 0xFF00FFu) * it + ((b >> 8) & 0xFF00FFu) * t) & 0xFF00FF00u;
    return rb | ag;
}
inline u32 sampleBilinear(const Surface& s, int fx, int fy) {
    int x0 = fx >> 16, y0 = fy >> 16;
    u32 tx = (fx >> 8) & 255, ty = (fy >> 8) & 255;
    int x1 = x0 + 1 < s.w ? x0 + 1 : x0, y1 = y0 + 1 < s.h ? y0 + 1 : y0;
    if (x0 < 0) x0 = 0;
    if (y0 < 0) y0 = 0;
    const u32* r0 = s.row(y0); const u32* r1 = s.row(y1);
    u32 a = lerpPx(r0[x0], r0[x1], tx + (tx >> 7));
    u32 b = lerpPx(r1[x0], r1[x1], tx + (tx >> 7));
    return lerpPx(a, b, ty + (ty >> 7));
}
}

void Painter::blitScaled(const Surface& src, Rect dst, bool smooth) {
    if (src.w <= 0 || src.h <= 0 || dst.w <= 0 || dst.h <= 0) return;
    Rect device = up(dst);
    if (device.w == src.w && device.h == src.h) { copyPixels(src, src.rect(), device.x, device.y); return; }
    Rect d = device.offset(ox_, oy_);
    Rect v = d.intersect(clip_);
    if (v.empty()) return;
    i64 stepX = ((i64)src.w << 16) / d.w, stepY = ((i64)src.h << 16) / d.h;
    u32 k = alpha_ + (alpha_ >> 7);
    for (int y = v.y; y < v.bottom(); ++y) {
        i64 fy = (y - d.y) * stepY + (smooth ? (stepY >> 1) - 32768 : 0);
        if (fy < 0) fy = 0;
        if (fy > ((i64)(src.h - 1) << 16)) fy = (i64)(src.h - 1) << 16;
        u32* p = s_.row(y);
        if (!smooth && alpha_ == 255) {
            blit::nearestRow(p+v.x, src.row((int)(fy>>16)), v.w, (v.x-d.x)*stepX, stepX);
            continue;
        }
        for (int x = v.x; x < v.right(); ++x) {
            i64 fx = (x - d.x) * stepX + (smooth ? (stepX >> 1) - 32768 : 0);
            if (fx < 0) fx = 0;
            if (fx > ((i64)(src.w - 1) << 16)) fx = (i64)(src.w - 1) << 16;
            u32 s = smooth ? sampleBilinear(src, (int)fx, (int)fy) : src.row((int)(fy >> 16))[fx >> 16];
            if (alpha_ < 255) s = scalePx(s, k);
            p[x] = over(p[x], s);
        }
    }
}

void Painter::blitScaledRound(const Surface& src, Rect dst, float radius) {
    if (src.w <= 0 || src.h <= 0 || dst.w <= 0 || dst.h <= 0) return;
    Rect d = up(dst).offset(ox_, oy_);
    Rect v = d.intersect(clip_);
    if (v.empty()) return;
    radius *= k_;
    i64 stepX = ((i64)src.w << 16) / d.w, stepY = ((i64)src.h << 16) / d.h;
    float cx = d.x + d.w * 0.5f, cy = d.y + d.h * 0.5f, hw = d.w * 0.5f, hh = d.h * 0.5f;
    float rc = fminf_(radius, fminf_(hw, hh));
    for (int y = v.y; y < v.bottom(); ++y) {
        i64 fy = (y - d.y) * stepY + (stepY >> 1) - 32768;
        if (fy < 0) fy = 0;
        if (fy > ((i64)(src.h - 1) << 16)) fy = (i64)(src.h - 1) << 16;
        float py = y + 0.5f;
        u32* p = s_.row(y);
        for (int x = v.x; x < v.right(); ++x) {
            i64 fx = (x - d.x) * stepX + (stepX >> 1) - 32768;
            if (fx < 0) fx = 0;
            if (fx > ((i64)(src.w - 1) << 16)) fx = (i64)(src.w - 1) << 16;
            float px = x + 0.5f;
            float qx = fabsf_(px - cx) - (hw - rc), qy = fabsf_(py - cy) - (hh - rc);
            float ox = fmaxf_(qx, 0), oy = fmaxf_(qy, 0);
            float dd = ((ox > 0 || oy > 0) ? sqrtf_(ox * ox + oy * oy) : fmaxf_(qx, qy)) - rc;
            u32 cov = cov255(0.5f - dd);
            if (!cov) continue;
            u32 s = sampleBilinear(src, (int)fx, (int)fy);
            u32 k = (cov * alpha_ + 127) / 255;
            if (k < 255) s = scalePx(s, k + (k >> 7));
            p[x] = over(p[x], s);
        }
    }
}

void Painter::mask(const u8* cov, int w, int h, int stride, int x, int y, Color c) {
    if (k_ == 1) { maskPixels(cov, w, h, stride, x, y, c); return; }
    int dw = w * k_, dh = h * k_;
    u8* big = (u8*)allocBytes((u64)dw * dh);
    if (!big) return;
    for (int j = 0; j < dh; ++j)
        for (int i = 0; i < dw; ++i) big[j * dw + i] = cov[(j / k_) * stride + i / k_];
    maskPixels(big, dw, dh, dw, x * k_, y * k_, c);
    freeBytes(big);
}

void Painter::maskPixels(const u8* cov, int w, int h, int stride, int x, int y, Color c) {
    c = fade(c, alpha_);
    u32 pc = premul(c);
    if (!(pc >> 24)) return;
    Rect d = Rect(x + ox_, y + oy_, w, h);
    Rect v = d.intersect(clip_);
    if (v.empty()) return;
    for (int j = v.y; j < v.bottom(); ++j) {
        const u8* m = cov + (j - d.y) * stride + (v.x - d.x);
        u32* p = s_.row(j) + v.x;
        for (int i = 0; i < v.w; ++i) {
            u32 a = m[i];
            if (!a) continue;
            p[i] = over(p[i], a >= 255 ? pc : scalePx(pc, a + (a >> 7)));
        }
    }
}

void Painter::image(const Image* img, int x, int y, Color tint) {
    if (!img) return;
    if (img->kind == 0) { mask(img->data, img->w, img->h, img->w, x, y, tint); return; }
    Surface s;
    s.px = (u32*)img->data; s.w = img->w; s.h = img->h; s.stride = img->w;
    u32 save = alpha_;
    alpha_ = (alpha_ * (tint >> 24) + 127) / 255;
    blit(s, x, y);
    alpha_ = save;
}

void Painter::imageAtHotspot(const Image* img, int x, int y) {
    if (!img || img->kind != 1) return;
    Surface s;
    s.px = (u32*)img->data; s.w = img->w; s.h = img->h; s.stride = img->w;
    copyPixels(s, s.rect(), x * k_ - img->hotX, y * k_ - img->hotY);
}

void Painter::icon(const char* name, int size, int x, int y, Color c) {
    if (skin::appIcon(*this, name, size, x, y)) return;
    int pixels = size * k_;
    const Image* img = icons::find(name, pixels);
    if (!img) return;
    Surface s;
    s.px = (u32*)img->data; s.w = img->w; s.h = img->h; s.stride = img->w;
    if (img->w != pixels && img->kind == 1 && (img->w > pixels || k_ > 1)) {
        blitScaled(s, Rect(x, y, size, size), true);
        return;
    }
    int off = (pixels - img->w) / 2, px = x * k_ + off, py = y * k_ + off;
    if (img->kind == 0) { maskPixels(img->data, img->w, img->h, img->w, px, py, c); return; }
    u32 save = alpha_;
    alpha_ = (alpha_ * (c >> 24) + 127) / 255;
    copyPixels(s, s.rect(), px, py);
    alpha_ = save;
}

void Painter::iconCentered(const char* name, int size, Rect r, Color c) {
    icon(name, size, r.x + (r.w - size) / 2, r.y + (r.h - size) / 2, c);
}

// Верх буквы уезжает вправо, низ остаётся на линии: так буква наклоняется, а не сдвигается.
void Painter::slantGlyph(const Glyph& g, int gx, int gy, int baseline, u32 pc) {
    for (int j = imax(gy, clip_.y); j < imin(gy + g.h, clip_.bottom()); ++j) {
        int x0 = gx + (baseline - j) * slant_ / 16;
        int from = imax(x0, clip_.x), to = imin(x0 + g.w, clip_.right());
        const u8* m = g.bmp + (j - gy) * g.w - x0;
        u32* p = s_.row(j);
        for (int x = from; x < to; ++x) {
            u32 a = m[x];
            if (!a) continue;
            a = g_textLut[a];
            p[x] = over(p[x], a >= 255 ? pc : scalePx(pc, a + (a >> 7)));
        }
    }
}

// Кегля нужного размера в наборе нет (цифры на весь экран), поэтому буква растягивается.
void Painter::glyphEnlarged(const Glyph& g, int gx, int gy, u32 pc) {
    Rect d(gx, gy, g.w * k_, g.h * k_);
    Rect v = d.intersect(clip_);
    for (int j = v.y; j < v.bottom(); ++j) {
        int fy = ((j - d.y) << 8) / k_ - 128 + (128 / k_);
        int y0 = imax(fy >> 8, 0), y1 = imin(y0 + 1, g.h - 1), ty = fy < 0 ? 0 : fy & 255;
        const u8* r0 = g.bmp + y0 * g.w;
        const u8* r1 = g.bmp + y1 * g.w;
        u32* p = s_.row(j);
        for (int i = v.x; i < v.right(); ++i) {
            int fx = ((i - d.x) << 8) / k_ - 128 + (128 / k_);
            int x0 = imax(fx >> 8, 0), x1 = imin(x0 + 1, g.w - 1), tx = fx < 0 ? 0 : fx & 255;
            int top = r0[x0] * (256 - tx) + r0[x1] * tx, bottom = r1[x0] * (256 - tx) + r1[x1] * tx;
            u32 a = (u32)((top * (256 - ty) + bottom * ty) >> 16);
            if (!a) continue;
            a = g_textLut[a];
            p[i] = over(p[i], a >= 255 ? pc : scalePx(pc, a + (a >> 7)));
        }
    }
}

int Painter::textBaseline(int x, int baseline, const char* s, const Face* f, Color c, int len) {
    if (len < 0) s = locale::tr(s);
    if (!s || !f) return x;
    if (len < 0) { len = 0; while (s[len]) ++len; }
    c = fade(c, alpha_);
    u32 pc = premul(c);
    int pen = (x * k_) << 6;
    u32 prev = 0;
    int bx = baseline * k_ + oy_;
    const Face* exact = scaledFace(f, k_);
    const Face* mf = exact ? exact : f;
    int metricK = exact ? 1 : k_;

    if (bx - faceSize(f) * k_ * 2 > clip_.bottom() || bx + faceSize(f) * k_ < clip_.y) return x + textWidth(f, s, len);
    for (int i = 0; i < len;) {
        int ei, en = emojiMatch(s + i, len - i, ei);
        if (en) {
            i += en;
            prev = 0;
            if (ei < 0) continue;
            int size = faceSize(f) + faceSize(f) / 4;
            emojiDraw(*this, ei, Rect(((pen + 32) >> 6) / k_, baseline - size + size / 6, size, size));
            pen += emojiAdvance64(faceSize(f)) * k_;
            continue;
        }
        u32 cp; i += utf8Decode(s + i, len - i, cp);
        if (cp == '\n') break;
        if (prev) pen += kern64(mf, prev, cp) * metricK;
        Glyph g{};
        if (glyph(mf, cp, g) && g.bmp && (pc >> 24)) {
            int gx = ((pen + 32) >> 6) + g.bx * metricK + ox_;
            int gy = bx - g.by * metricK;
            Rect d(gx, gy, g.w, g.h);
            Rect v = slant_ || !exact ? Rect() : d.intersect(clip_);
            if (!exact) glyphEnlarged(g, gx, gy, pc);
            else if (slant_) slantGlyph(g, gx, gy, bx, pc);
            if (!v.empty()) {
                for (int j = v.y; j < v.bottom(); ++j) {
                    const u8* m = g.bmp + (j - gy) * g.w + (v.x - gx);
                    u32* p = s_.row(j) + v.x;
                    for (int k = 0; k < v.w; ++k) {
                        u32 a = m[k];
                        if (!a) continue;
                        a = g_textLut[a];
                        p[k] = over(p[k], a >= 255 ? pc : scalePx(pc, a + (a >> 7)));
                    }
                }
            }
        }
        pen += (g.adv64 ? g.adv64 : advance64(mf, cp)) * metricK;
        prev = cp;
    }
    return (((pen + 32) >> 6) + k_ - 1) / k_;
}

int Painter::text(int x, int y, const char* s, const Face* f, Color c, int len) {
    int lh = lineHeight(f);
    int asc = ascent(f), desc = descent(f);
    int base = y + (lh - (asc + desc)) / 2 + asc;
    return textBaseline(x, base, s, f, c, len);
}

int ellipsize(const Face* f, const char* s, int len, int maxW, bool& need) {
    if (len < 0) { len = 0; while (s[len]) ++len; }
    need = false;
    if (textWidth(f, s, len) <= maxW) return len;
    need = true;
    int ew = textWidth(f, "…");
    int n = fitBytes(f, s, len, maxW - ew);
    while (n > 0 && s[n - 1] == ' ') --n;
    return n;
}

void Painter::textIn(Rect r, const char* s, const Face* f, Color c, int align, int len) {
    if (len < 0) s = locale::tr(s);
    if (!s) return;
    if (len < 0) { len = 0; while (s[len]) ++len; }
    bool ell = false;
    int n = len;
    if (align & AL_ELLIPSIS) n = ellipsize(f, s, len, r.w, ell);
    int w = textWidth(f, s, n) + (ell ? textWidth(f, "…") : 0);
    int x = r.x;
    if ((align & 3) == AL_CENTER) x = r.x + (r.w - w) / 2;
    else if ((align & 3) == AL_RIGHT) x = r.right() - w;
    int lh = lineHeight(f);
    int y = r.y;
    if (align & AL_VCENTER) y = r.y + (r.h - lh) / 2;
    else if (align & AL_BOTTOM) y = r.bottom() - lh;
    int ex = text(x, y, s, f, c, n);
    if (ell) text(ex, y, "…", f, c);
}

namespace {
template <typename Fn>
int wrapLines(int w, const char* s, int len, const Face* f, Fn&& fn) {
    int lines = 0;
    int i = 0;
    while (i < len) {
        int e = i;
        while (e < len && s[e] != '\n') ++e;

        if (e == i) { fn(i, 0); ++lines; i = e + 1; continue; }
        int p = i;
        while (p < e) {
            int n = fitBytes(f, s + p, e - p, w);
            if (n <= 0) n = utf8Next(s + p, e - p, 0);
            if (p + n < e) {
                int b = n;
                // Рвём по пробелу или после дефиса: "Ындекс-WK" делилось как "Ындекс-W" и "K".
                while (b > 0 && s[p + b] != ' ' && s[p + b - 1] != ' ' && s[p + b - 1] != '-') --b;
                if (b > 0) n = b;
            }
            int drawn = n;
            while (drawn > 0 && s[p + drawn - 1] == ' ') --drawn;
            fn(p, drawn);
            ++lines;
            p += n;
            while (p < e && s[p] == ' ') ++p;
        }
        i = e + 1;
    }
    return lines;
}
}

int Painter::textWrap(Rect r, const char* s, const Face* f, Color c, int lineH, bool draw, int len) {
    if (len < 0) s = locale::tr(s);
    if (!s) return 0;
    if (len < 0) { len = 0; while (s[len]) ++len; }
    if (lineH <= 0) lineH = lineHeight(f);
    int y = r.y;
    wrapLines(r.w, s, len, f, [&](int off, int n) {
        if (draw && n > 0) text(r.x, y, s + off, f, c, n);
        y += lineH;
    });
    return y - r.y;
}

int wrapLastLine(int w, const char* s, const Face* f, int len) {
    if (len < 0) s = locale::tr(s);
    if (!s) return 0;
    if (len < 0) { len = 0; while (s[len]) ++len; }
    int last = 0;
    wrapLines(w, s, len, f, [&](int off, int n) { last = textWidth(f, s + off, n); });
    return last;
}

int measureWrap(int w, const char* s, const Face* f, int lineH, int len) {
    if (len < 0) s = locale::tr(s);
    if (!s) return 0;
    if (len < 0) { len = 0; while (s[len]) ++len; }
    if (lineH <= 0) lineH = lineHeight(f);
    return wrapLines(w, s, len, f, [](int, int) {}) * lineH;
}
}
