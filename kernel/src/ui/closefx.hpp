// ЫвакОС - эффекты закрытия окна: стекло, вода, бумага, взрыв. Последний кадр окна живёт,
// пока идёт анимация; эффект только решает, какую точку окна показать в какой точке экрана.
// Чистая математика без окон и планировщика, её гоняет tests/test_closefx.cpp.
//
// Координаты эффекта - точки окна: (0,0) его левый верхний угол. Время - секунды от начала.
#pragma once
#include "core.hpp"

namespace yvak::ui::closefx {
enum Kind { FX_NONE, FX_GLASS, FX_WATER, FX_PAPER, FX_BOOM, FX_COUNT };
constexpr int FX_RANDOM = FX_COUNT;   // в настройке: каждый раз другой

inline const char* name(int k) {
    static const char* const n[] = { "Нет", "Стекло", "Вода", "Бумага", "Взрыв", "Каждый раз другой" };
    return k >= 0 && k <= FX_RANDOM ? n[k] : n[0];
}

inline int durationMs(int k) {
    switch (k) {
        case FX_GLASS: return 1150;
        case FX_WATER: return 950;
        case FX_PAPER: return 1400;
        case FX_BOOM:  return 1100;
        default:       return 0;
    }
}

constexpr int SECTORS = 12, RINGS = 6;
constexpr int MAX_SHARDS = SECTORS * (2 * RINGS - 1);
constexpr int MAX_SPARKS = 56;
constexpr float PI = 3.14159265f;

struct Shard {
    float ax, ay, bx, by, cx, cy;   // вершины до удара
    float mx, my;                   // центр, вокруг него осколок крутится
    float vx, vy, spin, delay;
};

struct Spark { float x, y, born, vx, vy; };

struct State {
    int kind = FX_NONE;
    float w = 0, h = 0, radius = 0;
    float ix = 0, iy = 0;           // откуда пошла трещина или огонь
    float reach = 1;                // от точки удара до дальнего угла
    u32 seed = 1;
    int shards = 0;
    Shard shard[MAX_SHARDS];
    int sparks = 0;
    Spark spark[MAX_SPARKS];
};

// Куда рисовать: кадр монитора и поверхность закрываемого окна.
struct Target {
    u32* dst = nullptr; int dstStride = 0;
    Rect clip;                      // пиксели кадра, за них не выходить
    float ox = 0, oy = 0;           // где в кадре угол окна, в пикселях
    float k = 1;                    // пикселей кадра на точку
    const u32* src = nullptr; int srcStride = 0, srcW = 0, srcH = 0;
    float srcK = 1;                 // пикселей поверхности на точку
};

namespace detail {
inline u32 nextRand(u32& s) { s ^= s << 13; s ^= s >> 17; s ^= s << 5; return s; }
inline float rnd(u32& s) { return (float)(nextRand(s) >> 8) * (1.0f / 16777216.0f); }

// Синус без библиотеки: парабола с поправкой, ошибка меньше тысячной. Для анимации хватает.
inline float fsin(float x) {
    const float TWO_PI = 2 * PI;
    x -= TWO_PI * (float)ifloor((x + PI) / TWO_PI);
    float y = (4 / PI) * x - (4 / (PI * PI)) * x * fabsf_(x);
    return 0.225f * (y * fabsf_(y) - y) + y;
}
inline float fcos(float x) { return fsin(x + PI / 2); }
inline float smooth(float a, float b, float x) { float t = fclamp((x - a) / (b - a), 0, 1); return t * t * (3 - 2 * t); }

inline float hash2(int x, int y, u32 seed) {
    u32 h = (u32)x * 374761393u + (u32)y * 668265263u + seed * 2246822519u;
    h = (h ^ (h >> 13)) * 1274126177u;
    return (float)((h ^ (h >> 16)) & 0xFFFFFF) * (1.0f / 16777216.0f);
}

inline float valueNoise(float x, float y, u32 seed) {
    int xi = ifloor(x), yi = ifloor(y);
    float fx = x - (float)xi, fy = y - (float)yi;
    fx = fx * fx * (3 - 2 * fx);
    fy = fy * fy * (3 - 2 * fy);
    float a = hash2(xi, yi, seed), b = hash2(xi + 1, yi, seed);
    float c = hash2(xi, yi + 1, seed), d = hash2(xi + 1, yi + 1, seed);
    return a + (b - a) * fx + (c - a) * fy + (a - b - c + d) * fx * fy;
}

// Насколько поздно огонь доходит до точки: 0 у места поджога, около 1 у дальнего края.
inline float burnValue(const State& s, float x, float y) {
    float dx = x - s.ix, dy = y - s.iy;
    float n = valueNoise(x / 46, y / 46, s.seed) * 0.65f + valueNoise(x / 13, y / 13, s.seed + 7) * 0.35f;
    return sqrtf_(dx * dx + dy * dy) / s.reach * 0.78f + n * 0.3f;
}
// Фронт огня в момент tau (0..1) в тех же единицах, что burnValue.
inline float burnFront(float tau) { return tau * 1.2f - 0.06f; }
constexpr float ASH = 0.075f, SCORCH = 0.09f;

// Точка окна или 0, если за краем или в скруглённом углу.
inline u32 sample(const State& s, const Target& t, float qx, float qy) {
    if (qx < 0 || qy < 0 || qx >= s.w || qy >= s.h) return 0;
    float r = s.radius;
    if (r > 0) {
        float cx = qx < r ? r : qx > s.w - r ? s.w - r : qx;
        float cy = qy < r ? r : qy > s.h - r ? s.h - r : qy;
        float dx = qx - cx, dy = qy - cy;
        if (dx * dx + dy * dy > r * r) return 0;
    }
    int sx = (int)(qx * t.srcK), sy = (int)(qy * t.srcK);
    if (sx >= t.srcW || sy >= t.srcH) return 0;
    return t.src[(i64)sy * t.srcStride + sx];
}

inline u32 packRgb(int r, int g, int b) {
    return 0xFF000000u | ((u32)iclamp(r, 0, 255) << 16) | ((u32)iclamp(g, 0, 255) << 8) | (u32)iclamp(b, 0, 255);
}
inline u32 lerpRgb(u32 a, u32 b, float t) {
    int k = iclamp((int)(t * 256), 0, 256);
    auto ch = [&](int sh) { int x = (a >> sh) & 255, y = (b >> sh) & 255; return x + ((y - x) * k >> 8); };
    return (a & 0xFF000000u) | ((u32)ch(16) << 16) | ((u32)ch(8) << 8) | (u32)ch(0);
}
// Премультиплицированная точка поверх кадра с прозрачностью a (0..256).
inline void put(u32* d, u32 p, int a) {
    if (!p || a <= 0) return;
    if (a < 256) p = scalePx(p, (u32)a);
    *d = over(*d | 0xFF000000u, p) | 0xFF000000u;
}
inline void addGlow(u32* d, int r, int g, int b) {
    u32 v = *d;
    int R = (int)((v >> 16) & 255) + r, G = (int)((v >> 8) & 255) + g, B = (int)(v & 255) + b;
    *d = packRgb(R, G, B);
}

// Положение осколка через ts секунд.
struct Pose { float px, py, c, sn, scale, life; };
inline Pose pose(const State& s, const Shard& sh, float ts) {
    float local = fmaxf_(0, ts - sh.delay);
    bool boom = s.kind == FX_BOOM;
    float g = boom ? 900.0f : 2600.0f;
    Pose p;
    p.px = sh.mx + sh.vx * local;
    p.py = sh.my + sh.vy * local + 0.5f * g * local * local;
    float ang = sh.spin * local;
    p.c = fcos(ang); p.sn = fsin(ang);
    p.scale = boom ? 1 + 0.5f * local : 1;
    p.life = local;
    return p;
}
inline void place(const Pose& p, const Shard& sh, float x, float y, float& ox, float& oy) {
    float dx = (x - sh.mx) * p.scale, dy = (y - sh.my) * p.scale;
    ox = p.px + dx * p.c - dy * p.sn;
    oy = p.py + dx * p.sn + dy * p.c;
}

inline Rect shardBox(const State& s, const Shard& sh, float ts) {
    Pose p = pose(s, sh, ts);
    float x[3], y[3];
    place(p, sh, sh.ax, sh.ay, x[0], y[0]);
    place(p, sh, sh.bx, sh.by, x[1], y[1]);
    place(p, sh, sh.cx, sh.cy, x[2], y[2]);
    float x0 = fminf_(x[0], fminf_(x[1], x[2])), x1 = fmaxf_(x[0], fmaxf_(x[1], x[2]));
    float y0 = fminf_(y[0], fminf_(y[1], y[2])), y1 = fmaxf_(y[0], fmaxf_(y[1], y[2]));
    return Rect(ifloor(x0) - 1, ifloor(y0) - 1, iceil(x1 - x0) + 3, iceil(y1 - y0) + 3);
}

inline void buildShards(State& s, u32& rng) {
    float vx[RINGS][SECTORS], vy[RINGS][SECTORS];
    float a0 = rnd(rng) * 2 * PI;
    for (int j = 0; j < RINGS; ++j) {
        float base = (float)(j + 1) / RINGS;
        base = base * (0.55f + 0.45f * base);          // у точки удара осколки мельче
        for (int i = 0; i < SECTORS; ++i) {
            float a = a0 + ((float)i + (rnd(rng) - 0.5f) * 0.55f) * (2 * PI / SECTORS);
            float r = s.reach * 1.08f * base * (j + 1 == RINGS ? 1.3f : 0.86f + rnd(rng) * 0.28f);
            vx[j][i] = s.ix + r * fcos(a);
            vy[j][i] = s.iy + r * fsin(a);
        }
    }
    s.shards = 0;
    auto add = [&](float ax, float ay, float bx, float by, float cx, float cy) {
        float x0 = fminf_(ax, fminf_(bx, cx)), x1 = fmaxf_(ax, fmaxf_(bx, cx));
        float y0 = fminf_(ay, fminf_(by, cy)), y1 = fmaxf_(ay, fmaxf_(by, cy));
        if (x1 < 0 || y1 < 0 || x0 > s.w || y0 > s.h || s.shards >= MAX_SHARDS) return;
        Shard& sh = s.shard[s.shards++];
        sh.ax = ax; sh.ay = ay; sh.bx = bx; sh.by = by; sh.cx = cx; sh.cy = cy;
        sh.mx = (ax + bx + cx) / 3; sh.my = (ay + by + cy) / 3;
        float dx = sh.mx - s.ix, dy = sh.my - s.iy, d = sqrtf_(dx * dx + dy * dy) + 0.01f;
        float ux = dx / d, uy = dy / d, near = 1 - fclamp(d / s.reach, 0, 1);
        if (s.kind == FX_BOOM) {
            float sp = (520 + rnd(rng) * 900) * (0.45f + 0.8f * near);
            sh.vx = ux * sp; sh.vy = uy * sp - 180 * rnd(rng);
            sh.spin = (rnd(rng) - 0.5f) * 16;
            sh.delay = 0.015f * rnd(rng);
        } else {
            float sp = 30 + rnd(rng) * 110 + 140 * near;
            sh.vx = ux * sp + (rnd(rng) - 0.5f) * 50; sh.vy = uy * sp * 0.6f - 70 * rnd(rng);
            sh.spin = (rnd(rng) - 0.5f) * (3 + 5 * near);
            sh.delay = 0.07f + d / s.reach * 0.16f + rnd(rng) * 0.04f;
        }
    };
    for (int i = 0; i < SECTORS; ++i) {
        int n = (i + 1) % SECTORS;
        add(s.ix, s.iy, vx[0][i], vy[0][i], vx[0][n], vy[0][n]);
        for (int j = 1; j < RINGS; ++j) {
            add(vx[j - 1][i], vy[j - 1][i], vx[j - 1][n], vy[j - 1][n], vx[j][n], vy[j][n]);
            add(vx[j - 1][i], vy[j - 1][i], vx[j][n], vy[j][n], vx[j][i], vy[j][i]);
        }
    }
}

inline void buildSparks(State& s, u32& rng) {
    float dur = durationMs(FX_PAPER) / 1000.0f;
    s.sparks = MAX_SPARKS;
    for (int i = 0; i < MAX_SPARKS; ++i) {
        Spark& p = s.spark[i];
        p.x = rnd(rng) * s.w; p.y = rnd(rng) * s.h;
        float b = burnValue(s, p.x, p.y);
        p.born = (b + 0.06f) / 1.2f * dur;
        p.vx = (rnd(rng) - 0.5f) * 60;
        p.vy = -50 - rnd(rng) * 110;
    }
}

constexpr float SPARK_LIFE = 0.55f;
constexpr float BOOM_FLASH = 0.09f;

inline float fireRadius(const State& s, float tau) {
    return fmaxf_(s.w, s.h) * (0.18f + 0.75f * sqrtf_(fclamp(tau, 0, 1)));
}

// Осколок: каждый пиксель его рамки обратным ходом находит точку окна и проверяет,
// лежит ли она в треугольнике. Края осколка блестят (стекло) или обуглены (взрыв).
inline void drawShard(const State& s, const Shard& sh, float ts, float tau, const Target& t) {
    Rect box = shardBox(s, sh, ts);
    Rect px = Rect(ifloor(t.ox + (float)box.x * t.k), ifloor(t.oy + (float)box.y * t.k),
                   iceil((float)box.w * t.k) + 1, iceil((float)box.h * t.k) + 1).intersect(t.clip);
    if (px.empty()) return;
    Pose p = pose(s, sh, ts);
    bool boom = s.kind == FX_BOOM;
    int alpha = 256;
    if (boom) alpha = (int)(256 * (1 - smooth(0.45f, 1.0f, tau)));
    else alpha = (int)(256 * (1 - smooth(0.72f, 1.0f, tau)));
    if (alpha <= 0) return;
    float heat = boom ? fclamp(p.life * 2.2f, 0, 1) : 0;
    // Обратное преобразование линейно по x: шагаем приращениями.
    float inv = 1 / (p.scale * t.k);
    float dqx = p.c * inv, dqy = -p.sn * inv;
    // Рёбра треугольника: расстояние со знаком до каждой стороны, в точках.
    float ex[3] = { sh.bx - sh.ax, sh.cx - sh.bx, sh.ax - sh.cx };
    float ey[3] = { sh.by - sh.ay, sh.cy - sh.by, sh.ay - sh.cy };
    float vx0[3] = { sh.ax, sh.bx, sh.cx }, vy0[3] = { sh.ay, sh.by, sh.cy };
    float area = ex[0] * (sh.cy - sh.ay) - ey[0] * (sh.cx - sh.ax);
    float sgn = area < 0 ? -1.0f : 1.0f;
    float il[3];
    for (int e = 0; e < 3; ++e) il[e] = sgn / (sqrtf_(ex[e] * ex[e] + ey[e] * ey[e]) + 1e-6f);
    float edgeW = boom ? 2.2f : 1.1f;
    for (int y = px.y; y < px.bottom(); ++y) {
        float Py = ((float)y + 0.5f - t.oy) / t.k, Px = ((float)px.x + 0.5f - t.ox) / t.k;
        float dx = (Px - p.px) / p.scale, dy = (Py - p.py) / p.scale;
        float qx = dx * p.c + dy * p.sn + sh.mx, qy = -dx * p.sn + dy * p.c + sh.my;
        u32* d = t.dst + (i64)y * t.dstStride + px.x;
        for (int x = px.x; x < px.right(); ++x, ++d, qx += dqx, qy += dqy) {
            float dmin = 1e9f;
            bool in = true;
            for (int e = 0; e < 3; ++e) {
                float dist = (ex[e] * (qy - vy0[e]) - ey[e] * (qx - vx0[e])) * il[e];
                if (dist < 0) { in = false; break; }
                dmin = fminf_(dmin, dist);
            }
            if (!in) continue;
            u32 v = sample(s, t, qx, qy);
            if (!v) continue;
            if (dmin < edgeW) {
                float k = 1 - dmin / edgeW;
                v = boom ? lerpRgb(v | 0xFF000000u, 0xFF1A0C04u, k * 0.8f) : lerpRgb(v | 0xFF000000u, 0xFFFFFFFFu, k * 0.55f);
            }
            if (heat > 0) v = lerpRgb(v | 0xFF000000u, 0xFF2A1408u, heat * 0.55f);
            put(d, v, alpha);
        }
    }
}

inline u32 fireColor(float g);

// Огненный шар: сначала белая вспышка, потом оранжевый огонь, к концу дым.
inline void drawFireball(const State& s, float tau, const Target& t) {
    float R = fireRadius(s, tau);
    float I = 1 - smooth(0.35f, 1.0f, tau);
    if (I <= 0.01f) return;
    float smoke = smooth(0.12f, 0.6f, tau);
    float cx = s.w / 2, cy = s.h / 2;
    Rect px = Rect(ifloor(t.ox + (cx - R) * t.k), ifloor(t.oy + (cy - R) * t.k),
                   iceil(2 * R * t.k) + 2, iceil(2 * R * t.k) + 2).intersect(t.clip);
    float flash = tau < BOOM_FLASH ? 1 - tau / BOOM_FLASH : 0;
    float sc = 1 / (16 + 50 * tau);
    for (int y = px.y; y < px.bottom(); ++y) {
        float Py = ((float)y + 0.5f - t.oy) / t.k - cy;
        u32* d = t.dst + (i64)y * t.dstStride + px.x;
        for (int x = px.x; x < px.right(); ++x, ++d) {
            float Px = ((float)x + 0.5f - t.ox) / t.k - cx;
            float q = (Px * Px + Py * Py) / (R * R);
            if (q >= 1) continue;
            // Клубы: шум плывёт наружу вместе с шаром, а не меняется скачком.
            float n = valueNoise(Px * sc, Py * sc, s.seed) * 0.6f + valueNoise(Px * sc * 2.7f, Py * sc * 2.7f, s.seed + 3) * 0.4f;
            float core = 1 - q;
            float heat = fclamp(core * (0.5f + 0.7f * n) * (1 - smoke * 0.85f) + flash, 0, 1);
            u32 c = lerpRgb(fireColor(heat), 0xFF2E2826u, smoke * (1 - heat));
            float a = fclamp(core * 2.2f * (0.7f + 0.3f * n), 0, 1) * I;
            put(d, c, (int)(a * 256));
            if (flash > 0) addGlow(d, (int)(200 * flash * core), (int)(180 * flash * core), (int)(150 * flash * core));
        }
    }
}

// Вода: окно стекает вниз столбиками разной скорости, по нему идёт рябь, оно светлеет и тает.
inline float waterDrop(const State& s, float x, float tau, float& lag) {
    float sd = (float)(s.seed & 1023);
    float n = 0.5f + 0.3f * fsin(x * 0.029f + sd) + 0.2f * fsin(x * 0.087f + sd * 1.7f);
    lag = 0.28f * (1 - n);
    float local = fmaxf_(0, tau - lag);
    return local * local * s.h * (1.3f + 0.9f * n);
}

inline void drawWater(const State& s, float tau, const Target& t) {
    float fadeAll = 1 - smooth(0.55f, 1.0f, tau);
    if (fadeAll <= 0) return;
    for (int x = t.clip.x; x < t.clip.right(); ++x) {
        float Px = ((float)x + 0.5f - t.ox) / t.k;
        float lag = 0;
        float drop = waterDrop(s, Px, tau, lag);
        float local = fmaxf_(0, tau - lag);
        float wob = 7 * tau;
        float a = fadeAll * (1 - fclamp(local * 1.1f, 0, 0.85f));
        int alpha = (int)(a * 256);
        if (alpha <= 0) continue;
        u32* d = t.dst + (i64)t.clip.y * t.dstStride + x;
        for (int y = t.clip.y; y < t.clip.bottom(); ++y, d += t.dstStride) {
            float Py = ((float)y + 0.5f - t.oy) / t.k;
            float ph = Py * 0.075f + tau * 21 + Px * 0.012f;
            float sx = fsin(ph);
            float qx = Px - sx * wob, qy = (Py - drop) / (1 + 0.6f * local);
            u32 v = sample(s, t, qx, qy);
            if (!v) continue;
            // Блик только на гребне волны: тонкая светлая линия, а не пятна по всему окну.
            float c = fcos(ph);
            float crest = c > 0 ? c * c * c * c : 0;
            crest *= crest;
            v = lerpRgb(v | 0xFF000000u, 0xFFCFEFFFu, fclamp(tau * (0.18f + 0.7f * crest), 0, 0.7f));
            put(d, v, alpha);
        }
    }
}

inline u32 fireColor(float g) {
    // 0 пепел, 1 самая кромка огня
    if (g < 0.3f) return lerpRgb(0xFF1C1612u, 0xFF8A1E08u, g / 0.3f);
    if (g < 0.65f) return lerpRgb(0xFF8A1E08u, 0xFFFF7A1Cu, (g - 0.3f) / 0.35f);
    return lerpRgb(0xFFFF7A1Cu, 0xFFFFE6A0u, (g - 0.65f) / 0.35f);
}

inline void drawPaper(const State& s, float ts, float tau, const Target& t) {
    float f = burnFront(tau);
    Rect win = Rect(ifloor(t.ox), ifloor(t.oy), iceil(s.w * t.k) + 1, iceil(s.h * t.k) + 1).intersect(t.clip);
    for (int y = win.y; y < win.bottom(); ++y) {
        float Py = ((float)y + 0.5f - t.oy) / t.k;
        u32* d = t.dst + (i64)y * t.dstStride + win.x;
        for (int x = win.x; x < win.right(); ++x, ++d) {
            float Px = ((float)x + 0.5f - t.ox) / t.k;
            u32 v = sample(s, t, Px, Py);
            if (!v) continue;
            float diff = burnValue(s, Px, Py) - f;
            if (diff < -ASH) continue;
            if (diff < 0) {
                float g = (diff + ASH) / ASH;
                put(d, fireColor(g), (int)(fclamp(g * 2.2f, 0, 1) * 256));
                continue;
            }
            if (diff < SCORCH) v = lerpRgb(v | 0xFF000000u, 0xFF3C2410u, (1 - diff / SCORCH) * 0.9f);
            put(d, v, 256);
        }
    }
    for (int i = 0; i < s.sparks; ++i) {
        const Spark& p = s.spark[i];
        float age = ts - p.born;
        if (age < 0 || age > SPARK_LIFE) continue;
        float x = p.x + p.vx * age, y = p.y + p.vy * age;
        float life = (1 - age / SPARK_LIFE) * (1 - smooth(0.8f, 1.0f, tau));
        if (life <= 0.004f) continue;
        int size = imax(1, (int)(2 * t.k));
        int X = (int)(t.ox + x * t.k), Y = (int)(t.oy + y * t.k);
        Rect r = Rect(X, Y, size, size).intersect(t.clip);
        for (int yy = r.y; yy < r.bottom(); ++yy)
            for (int xx = r.x; xx < r.right(); ++xx)
                addGlow(t.dst + (i64)yy * t.dstStride + xx, (int)(255 * life), (int)(150 * life), (int)(40 * life));
    }
}
}

// Новый эффект. ix, iy - точка окна, откуда он пойдёт (для стекла - место удара).
inline void setup(State& s, int kind, float w, float h, float radius, float ix, float iy, u32 seed) {
    s.kind = kind; s.w = w; s.h = h; s.radius = radius;
    s.seed = seed ? seed : 1;
    s.ix = fclamp(ix, 0, w); s.iy = fclamp(iy, 0, h);
    if (kind == FX_BOOM) { s.ix = w / 2; s.iy = h / 2; }
    float fx = s.ix < w / 2 ? w - s.ix : s.ix, fy = s.iy < h / 2 ? h - s.iy : s.iy;
    s.reach = sqrtf_(fx * fx + fy * fy) + 1;
    s.shards = s.sparks = 0;
    u32 rng = s.seed * 2654435761u + 12345;
    if (!rng) rng = 1;
    if (kind == FX_GLASS || kind == FX_BOOM) detail::buildShards(s, rng);
    if (kind == FX_PAPER) detail::buildSparks(s, rng);
}

// Где эффект рисует в момент ts, в точках окна. Вне этого прямоугольника кадр не трогается.
inline Rect bounds(const State& s, float ts) {
    float dur = durationMs(s.kind) / 1000.0f;
    float tau = dur > 0 ? fclamp(ts / dur, 0, 1) : 1;
    Rect win(0, 0, iceil(s.w), iceil(s.h));
    switch (s.kind) {
        case FX_GLASS: case FX_BOOM: {
            Rect r;
            for (int i = 0; i < s.shards; ++i) r = r.unite(detail::shardBox(s, s.shard[i], ts));
            if (s.kind == FX_BOOM) {
                float R = detail::fireRadius(s, tau);
                r = r.unite(Rect(ifloor(s.w / 2 - R), ifloor(s.h / 2 - R), iceil(2 * R) + 2, iceil(2 * R) + 2));
            }
            return r;
        }
        case FX_WATER: {
            // Столбик падает на local^2 * h * (1.3 + 0.9n) и вытягивается в (1 + 0.6 local) раз.
            float drop = tau * tau * s.h * 2.25f + s.h * 0.6f * tau;
            return Rect(-10, 0, win.w + 20, win.h + iceil(drop) + 3);
        }
        case FX_PAPER:
            return Rect(-40, -90, win.w + 80, win.h + 90);
        default:
            return win;
    }
}

// Нарисовать эффект в момент ts поверх кадра (только внутри t.clip).
inline void render(const State& s, float ts, const Target& t) {
    float dur = durationMs(s.kind) / 1000.0f;
    if (dur <= 0 || t.clip.empty() || !t.src) return;
    float tau = fclamp(ts / dur, 0, 1);
    switch (s.kind) {
        case FX_GLASS:
            for (int i = 0; i < s.shards; ++i) detail::drawShard(s, s.shard[i], ts, tau, t);
            break;
        case FX_BOOM:
            for (int i = 0; i < s.shards; ++i) detail::drawShard(s, s.shard[i], ts, tau, t);
            detail::drawFireball(s, tau, t);
            break;
        case FX_WATER: detail::drawWater(s, tau, t); break;
        case FX_PAPER: detail::drawPaper(s, ts, tau, t); break;
        default: break;
    }
}
}
