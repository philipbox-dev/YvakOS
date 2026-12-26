// ЫвакОС - след за курсором: точки, комета, искры, радуга. Хранит последние положения
// курсора и искры, говорит, где сейчас рисует, и рисует через обратный вызов кружка, так
// что о Painter и кадре ничего не знает. Проверяется tests/test_trail.cpp.
#pragma once
#include "core.hpp"

namespace yvak::ui::trail {
enum Style { NONE, DOTS, COMET, SPARKS, RAINBOW, STYLE_COUNT };

inline const char* name(int s) {
    static const char* const n[] = { "Нет", "Точки", "Комета", "Искры", "Радуга" };
    return s >= 0 && s < STYLE_COUNT ? n[s] : n[0];
}

constexpr int MAX_POINTS = 48, MAX_SPARKS = 96;
constexpr u32 LIFE_MS = 380, SPARK_MS = 650;

struct Point { int x, y; u64 t; };
struct Spark { float x, y, vx, vy; u64 born; u32 color; };

struct State {
    int style = NONE;
    Point pts[MAX_POINTS];
    int head = 0, count = 0;
    Spark sparks[MAX_SPARKS];
    int nextSpark = 0;
    u32 rng = 0x2545F491u;
    Rect lastBounds;
};

// Кружок: центр в точках экрана, радиус в точках, цвет с прозрачностью (не премультиплицирован).
using Disc = void (*)(void* ctx, float x, float y, float r, Color c);

namespace detail {
inline u32 next(u32& s) { s ^= s << 13; s ^= s >> 17; s ^= s << 5; return s; }
inline float rnd(u32& s) { return (float)(next(s) >> 8) * (1.0f / 16777216.0f); }
inline const Point& at(const State& s, int i) { return s.pts[(s.head - 1 - i + MAX_POINTS) % MAX_POINTS]; }   // 0 - самая свежая

// Цвет радуги по доле круга 0..1: шесть опорных цветов, между ними прямая.
inline Color hue(float h) {
    h -= (float)ifloor(h);
    float x = h * 6;
    int i = (int)x;
    float f = x - (float)i;
    auto ch = [](float v) { return (u32)iclamp((int)(v * 255 + 0.5f), 0, 255); };
    float r = 0, g = 0, b = 0;
    switch (i % 6) {
        case 0: r = 1; g = f; break;
        case 1: r = 1 - f; g = 1; break;
        case 2: g = 1; b = f; break;
        case 3: g = 1 - f; b = 1; break;
        case 4: r = f; b = 1; break;
        default: r = 1; b = 1 - f; break;
    }
    return 0xFF000000u | (ch(r) << 16) | (ch(g) << 8) | ch(b);
}
inline Color withA(Color c, float a) { return withAlpha(c, (u32)iclamp((int)(a * 255 + 0.5f), 0, 255)); }

inline void spawn(State& s, int x, int y, u64 now, Color accent) {
    for (int k = 0; k < 2; ++k) {
        Spark& p = s.sparks[s.nextSpark];
        s.nextSpark = (s.nextSpark + 1) % MAX_SPARKS;
        float ang = rnd(s.rng) * 6.2831853f;
        float sp = 40 + rnd(s.rng) * 110;
        // Направление без синуса из библиотеки: точка на окружности по случайному углу
        // приближённо, ровность круга здесь не важна.
        float t = ang / 6.2831853f * 4;
        int q = (int)t;
        float f = t - (float)q;
        float cx = q == 0 ? 1 - f : q == 1 ? -f : q == 2 ? -1 + f : f;
        float cy = q == 0 ? f : q == 1 ? 1 - f : q == 2 ? -f : -1 + f;
        p.x = (float)x; p.y = (float)y;
        p.vx = cx * sp; p.vy = cy * sp - 60;
        p.born = now;
        p.color = rnd(s.rng) < 0.5f ? accent : rnd(s.rng) < 0.5f ? 0xFFFFE08Au : 0xFFFFFFFFu;
    }
}

inline bool sparkAlive(const Spark& p, u64 now) { return p.born && now >= p.born && now - p.born < SPARK_MS; }
inline void sparkPos(const Spark& p, u64 now, float& x, float& y) {
    float t = (float)(now - p.born) / 1000.0f;
    x = p.x + p.vx * t;
    y = p.y + p.vy * t + 0.5f * 520 * t * t;
}
}

inline void setStyle(State& s, int style) {
    s.style = style >= 0 && style < STYLE_COUNT ? style : NONE;
    s.count = 0;
    for (Spark& p : s.sparks) p.born = 0;
}

// Курсор сдвинулся. accent - цвет темы для точек и части искр.
inline void push(State& s, int x, int y, u64 now, Color accent) {
    if (s.style == NONE) return;
    if (s.count) {
        const Point& last = detail::at(s, 0);
        if (last.x == x && last.y == y) return;
    }
    s.pts[s.head] = { x, y, now };
    s.head = (s.head + 1) % MAX_POINTS;
    if (s.count < MAX_POINTS) ++s.count;
    if (s.style == SPARKS) detail::spawn(s, x, y, now, accent);
}

// Есть ли что рисовать: пока след не истаял, кадр надо перерисовывать.
inline bool active(const State& s, u64 now) {
    if (s.style == NONE) return false;
    for (int i = 0; i < s.count; ++i) if (now - detail::at(s, i).t < LIFE_MS) return true;
    for (const Spark& p : s.sparks) if (detail::sparkAlive(p, now)) return true;
    return false;
}

constexpr int MARGIN = 14;

// Где след рисует сейчас, в точках экрана (пусто, если нигде).
inline Rect bounds(const State& s, u64 now) {
    Rect r;
    for (int i = 0; i < s.count; ++i) {
        const Point& p = detail::at(s, i);
        if (now - p.t >= LIFE_MS) break;
        r = r.unite(Rect(p.x - MARGIN, p.y - MARGIN, 2 * MARGIN, 2 * MARGIN));
    }
    for (const Spark& p : s.sparks) {
        if (!detail::sparkAlive(p, now)) continue;
        float x, y;
        detail::sparkPos(p, now, x, y);
        r = r.unite(Rect((int)x - 4, (int)y - 4, 9, 9));
    }
    return r;
}

// Нарисовать след. Свежие точки крупнее и плотнее, старые тают.
inline void draw(const State& s, u64 now, Color accent, Disc disc, void* ctx) {
    if (s.style == NONE) return;
    if (s.style == SPARKS) {
        for (const Spark& p : s.sparks) {
            if (!detail::sparkAlive(p, now)) continue;
            float life = 1 - (float)(now - p.born) / SPARK_MS;
            float x, y;
            detail::sparkPos(p, now, x, y);
            disc(ctx, x, y, 1.2f + 2.0f * life, detail::withA(p.color, life));
        }
        return;
    }
    // Точки и комета идут от старой к свежей, чтобы свежая легла сверху.
    int live = 0;
    while (live < s.count && now - detail::at(s, live).t < LIFE_MS) ++live;
    for (int i = live - 1; i >= 0; --i) {
        const Point& p = detail::at(s, i);
        float life = 1 - (float)(now - p.t) / LIFE_MS;
        float along = live > 1 ? 1 - (float)i / (float)(live - 1) : 1;
        switch (s.style) {
            case DOTS:
                if (i % 2) break;
                disc(ctx, (float)p.x, (float)p.y, 2 + 4 * life, detail::withA(accent, 0.75f * life));
                break;
            case COMET: {
                // Между соседними точками ставлю промежуточные, иначе на быстром движении бусы.
                const Point& q = i + 1 < live ? detail::at(s, i + 1) : p;
                for (int k = 0; k < 3; ++k) {
                    float f = (float)k / 3;
                    float x = (float)p.x + (float)(q.x - p.x) * f, y = (float)p.y + (float)(q.y - p.y) * f;
                    disc(ctx, x, y, 1 + 6 * life * along, detail::withA(accent, 0.55f * life));
                }
                break;
            }
            case RAINBOW: {
                const Point& q = i + 1 < live ? detail::at(s, i + 1) : p;
                Color c = detail::hue((float)(p.t % 1200) / 1200.0f);
                for (int k = 0; k < 3; ++k) {
                    float f = (float)k / 3;
                    float x = (float)p.x + (float)(q.x - p.x) * f, y = (float)p.y + (float)(q.y - p.y) * f;
                    disc(ctx, x, y, 1.5f + 5 * life, detail::withA(c, 0.8f * life));
                }
                break;
            }
            default: break;
        }
    }
}
}
