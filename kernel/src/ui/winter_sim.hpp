// ЫвакОС - физика зимы: снежинки, ветер, сугробы на окнах, снежки, гирлянда и салют.
// Ни экрана, ни окон тут нет: полки, на которые ложится снег, приходят снаружи,
// поэтому всё проверяется на обычной машине (tests/test_winter.cpp).
#pragma once
#include "core.hpp"

namespace yvak::ui::winter {
constexpr float TAU = 6.2831853f;

struct Rng {
    u32 s = 0x9E3779B9u;
    u32 next() { s ^= s << 13; s ^= s >> 17; s ^= s << 5; return s; }
    float f() { return (float)(next() >> 8) * (1.0f / 16777216.0f); }
    float in(float a, float b) { return a + (b - a) * f(); }
};

enum Wind { WIND_CALM, WIND_LIGHT, WIND_GUSTS, WIND_BLIZZARD };
struct SnowConfig {
    int flakes = 0;             // сколько снежинок держать в воздухе
    int wind = WIND_LIGHT;
    bool drifts = true;
    float depth = 14;           // до какой высоты растёт сугроб, в точках
};

struct Flake { float x, y, vx, vy, size, phase, spin; bool passes; };   // passes - летит позади окон
struct Clump { float x, y, vx, vy, vol; bool alive; };                  // комок упавшего снега
struct LedgeIn { u64 key; int x, y, w, radius; };

constexpr int COL = 3;                          // точек на столбик снега
constexpr int MAX_FLAKES = 900, MAX_CLUMPS = 260, MAX_LEDGES = 16, MAX_COLS = 1400;

struct Ledge {
    u64 key = 0;
    int x = 0, y = 0, w = 0, radius = 0, n = 0;
    float h[MAX_COLS];
    u8 drawn[MAX_COLS];                         // высота на экране в полуточках
    u8 hidden[MAX_COLS];                        // столбик закрыт окном сверху
    bool seen = false;
};

class Snow {
public:
    Rng rng;
    SnowConfig cfg;
    int W = 0, H = 0;
    Flake flakes[MAX_FLAKES];
    int nFlakes = 0;
    Clump clumps[MAX_CLUMPS];
    Ledge ledges[MAX_LEDGES];
    int nLedges = 0;
    float t = 0, gust = 0;

    void resize(int w, int h) { if (w == W && h == H) return; W = w; H = h; nFlakes = 0; nLedges = 0; for (Clump& c : clumps) c.alive = false; }

    // Предел высоты у столбика: сугроб волнистый, к краям и на скруглении сходит на нет.
    float cap(const Ledge& l, int i) const {
        float px = (float)(i * COL), edge = fminf_(px, (float)(l.w - i * COL)) / 18.0f;
        float wave = 0.72f + 0.17f * sinf_((px + (float)(l.key % 97)) * 0.031f) + 0.11f * sinf_(px * 0.083f + 2.0f);
        float k = fclamp(edge, 0, 1);
        return cfg.depth * wave * k * (2 - k);
    }
    // На сколько грань под столбиком ниже верха полки: у окна скруглены углы.
    static float drop(const Ledge& l, int i) { return dropAt(l, (float)(i * COL) + COL * 0.5f); }
    static float dropAt(const Ledge& l, float px) {
        float d = fminf_(px, (float)l.w - px), r = (float)l.radius;
        if (d >= r) return 0;
        float dx = r - d;
        return r - sqrtf_(fmaxf_(0, r * r - dx * dx));
    }

    float windAt(float y) const {
        static constexpr float BASE[4] = { 0, 14, 26, 210 }, SWAY[4] = { 5, 12, 20, 70 };
        int k = iclamp(cfg.wind, 0, 3);
        return BASE[k] + gust + SWAY[k] * sinf_(t * 0.37f + y * 0.0042f) + SWAY[k] * 0.5f * sinf_(t * 0.91f + y * 0.011f);
    }

    // Полки этого кадра. Окно уехало - снег с него осыпается, пропало - падает весь.
    void setLedges(const LedgeIn* in, int count, float dt) {
        for (int i = 0; i < nLedges; ++i) ledges[i].seen = false;
        for (int k = 0; k < count; ++k) {
            const LedgeIn& s = in[k];
            int n = iclamp(s.w / COL, 0, MAX_COLS);
            if (n < 8) continue;
            Ledge* l = nullptr;
            for (int i = 0; i < nLedges; ++i) if (ledges[i].key == s.key) l = &ledges[i];
            if (!l) {
                if (nLedges == MAX_LEDGES) continue;
                l = &ledges[nLedges++];
                l->key = s.key; l->n = n;
                for (int i = 0; i < MAX_COLS; ++i) { l->h[i] = 0; l->drawn[i] = l->hidden[i] = 0; }
            } else {
                float vx = (float)(s.x - l->x) / dt, vy = (float)(s.y - l->y) / dt;
                float speed = fabsf_(vx) + fabsf_(vy);
                if (speed > 120) shake(*l, vx, vy, fclamp(speed * dt / 420, 0, 0.6f));
                for (int i = n; i < l->n; ++i) { spill(*l, i, l->h[i], 0, 0); l->h[i] = 0; }
                for (int i = l->n; i < n; ++i) l->h[i] = 0;
                l->n = n;
            }
            l->x = s.x; l->y = s.y; l->w = s.w; l->radius = s.radius; l->seen = true;
        }
        for (int i = 0; i < nLedges;) {
            if (ledges[i].seen) { ++i; continue; }
            shake(ledges[i], 0, 0, 1);
            if (i != nLedges - 1) ledges[i] = ledges[nLedges - 1];
            --nLedges;
        }
    }

    // Стряхнуть долю снега. Комки отстают от окна, поэтому летят против его движения.
    void shake(Ledge& l, float vx, float vy, float part) {
        constexpr int LUMP = 5;
        for (int i = 0; i < l.n; i += LUMP) {
            float vol = 0;
            for (int k = i; k < imin(l.n, i + LUMP); ++k) { float d = l.h[k] * part * rng.in(0.4f, 1.0f); if (part >= 1) d = l.h[k]; l.h[k] -= d; vol += d; }
            if (vol > 1.5f) toss((float)(l.x + i * COL) + rng.in(0, LUMP * COL), (float)l.y - 3, -vx * 0.12f + rng.in(-25, 25), -vy * 0.08f - rng.in(0, 30), vol);
        }
    }

    void toss(float x, float y, float vx, float vy, float vol) {
        for (Clump& c : clumps) if (!c.alive) { c = { x, y, fclamp(vx, -420, 420), fclamp(vy, -420, 420), vol, true }; return; }
    }

    void step(float dt, float mx, float my, float mvx, float mvy) {
        t += dt;
        // Порыв приходит сам раз в десяток секунд и стихает.
        if (cfg.wind >= WIND_GUSTS && rng.f() < dt * 0.12f) gust += rng.in(60, 170);
        gust -= gust * fminf_(1, dt * 0.7f);
        populate();
        for (int i = 0; i < nFlakes; ++i) moveFlake(flakes[i], dt, mx, my, mvx, mvy);
        for (Clump& c : clumps) if (c.alive) moveClump(c, dt);
        for (int i = 0; i < nLedges; ++i) relax(ledges[i]);
        sweep(mx, my, mvx, mvy);
    }

    // Снежок попал рядом: снег с полок вокруг разлетается.
    void burst(float x, float y, float reach) {
        for (int k = 0; k < 16; ++k) { float a = rng.in(0, TAU), v = rng.in(40, 230); toss(x, y, cosf_(a) * v, sinf_(a) * v - 60, rng.in(2, 9)); }
        for (int i = 0; i < nLedges; ++i) {
            Ledge& l = ledges[i];
            if (fabsf_((float)l.y - y) > reach) continue;
            for (int c = imax(0, (int)(x - reach - (float)l.x) / COL); c < imin(l.n, (int)(x + reach - (float)l.x) / COL); ++c) {
                float d = l.h[c] * 0.7f;
                l.h[c] -= d;
                if (d > 2) toss((float)(l.x + c * COL), (float)l.y - 4, rng.in(-140, 140), rng.in(-190, -40), d);
            }
        }
    }

    // Лапа или рука продавила снег.
    void press(u64 key, float x, float width, float keep) {
        for (int i = 0; i < nLedges; ++i) if (ledges[i].key == key) {
            Ledge& l = ledges[i];
            int a = (int)(x - width / 2 - (float)l.x) / COL, b = (int)(x + width / 2 - (float)l.x) / COL;
            for (int c = imax(0, a); c <= imin(l.n - 1, b); ++c) l.h[c] *= keep;
        }
    }

    // Весь снег: и лежачий, и в комках. Нужен тестам: из ниоткуда он не берётся.
    float total() const {
        float s = 0;
        for (int i = 0; i < nLedges; ++i) for (int k = 0; k < ledges[i].n; ++k) s += ledges[i].h[k];
        for (const Clump& c : clumps) if (c.alive) s += c.vol;
        return s;
    }

private:
    void populate() {
        int want = iclamp(cfg.flakes, 0, MAX_FLAKES);
        if (nFlakes > want) nFlakes = want;
        bool first = nFlakes == 0;
        while (nFlakes < want) { spawn(flakes[nFlakes]); if (first) flakes[nFlakes].y = rng.in(-60, (float)H); ++nFlakes; }
    }

    void spawn(Flake& f) {
        float z = rng.f();
        f.size = 0.9f + 3.9f * z * z * z;          // мелких много, крупных единицы
        f.passes = f.size < 1.5f;
        f.phase = rng.in(0, TAU);
        f.spin = rng.in(-1.4f, 1.4f);
        f.vx = 0; f.vy = 26 + f.size * 19;
        float fall = (float)H / f.vy, lead = fclamp(windAt(0) * fall * 0.5f, -(float)W, (float)W);
        f.x = rng.in(-30, (float)W + 30) - lead * rng.f();
        if (f.x < -30) f.x += (float)W + 60;
        f.y = rng.in(-70, -6);
    }

    void moveFlake(Flake& f, float dt, float mx, float my, float mvx, float mvy) {
        float fall = 26 + f.size * 19;
        if (cfg.wind == WIND_BLIZZARD) fall *= 1.7f;
        float wx = windAt(f.y) * (0.45f + f.size * 0.22f) + 15 * sinf_(t * (1.1f + f.spin * 0.3f) + f.phase);
        float vy = fall + 7 * cosf_(t * 1.7f + f.phase);
        // Курсор тянет воздух за собой: снежинки рядом закручивает вслед.
        float dx = f.x - mx, dy = f.y - my, d2 = dx * dx + dy * dy;
        constexpr float REACH = 95;
        if (d2 < REACH * REACH && d2 > 1) {
            float k = 1 - sqrtf_(d2) / REACH;
            wx += fclamp(mvx, -900, 900) * 0.55f * k;
            vy += fclamp(mvy, -900, 900) * 0.55f * k;
        }
        float ease = fminf_(1, dt * 3.2f);
        f.vx += (wx - f.vx) * ease;
        f.vy += (vy - f.vy) * ease;
        float y0 = f.y;
        f.x += f.vx * dt; f.y += f.vy * dt;
        f.phase += f.spin * dt;
        if (f.x > (float)W + 34) f.x -= (float)W + 66;
        if (f.x < -34) f.x += (float)W + 66;
        if (f.y > (float)H + 12 || f.y < -160) { spawn(f); return; }
        if (cfg.drifts && !f.passes && f.vy > 0 && land(f.x, y0, f.y, f.size * 1.9f)) spawn(f);
    }

    void moveClump(Clump& c, float dt) {
        float y0 = c.y;
        c.vy += 620 * dt;
        c.vx -= c.vx * fminf_(1, dt * 1.6f);
        c.x += c.vx * dt; c.y += c.vy * dt;
        if (c.y > (float)H + 20 || c.x < -40 || c.x > (float)W + 40) { c.alive = false; return; }
        if (cfg.drifts && c.vy > 0 && land(c.x, y0, c.y, c.vol)) c.alive = false;
    }

    // Пролетел ли путь y0..y1 поверхность снега на какой-нибудь полке.
    bool land(float x, float y0, float y1, float vol) {
        for (int i = 0; i < nLedges; ++i) {
            Ledge& l = ledges[i];
            int c = ifloor((x - (float)l.x) / COL);
            if (c < 0 || c >= l.n || l.hidden[c]) continue;
            float top = (float)l.y + drop(l, c) - l.h[c];
            if (y0 > top + 2 || y1 < top) continue;
            static constexpr float SPREAD[7] = { 0.05f, 0.12f, 0.2f, 0.26f, 0.2f, 0.12f, 0.05f };
            for (int k = 0; k < 7; ++k) {
                int j = c + k - 3;
                if (j < 0 || j >= l.n) continue;
                l.h[j] = fminf_(l.h[j] + vol * SPREAD[k], fmaxf_(l.h[j], cap(l, j)));
            }
            return true;
        }
        return false;
    }

    // Крутой склон осыпается к соседу, а у края полки снег падает вниз.
    void relax(Ledge& l) {
        constexpr float SLOPE = 1.1f, SETTLE = 0.012f;     // бугорки понемногу оплывают сами
        for (int i = 0; i + 1 < l.n; ++i) {
            float d = l.h[i] - l.h[i + 1];
            l.h[i] -= d * SETTLE; l.h[i + 1] += d * SETTLE;
            if (d > SLOPE) { float m = (d - SLOPE) * 0.3f; l.h[i] -= m; l.h[i + 1] += m; }
            else if (d < -SLOPE) { float m = (-d - SLOPE) * 0.3f; l.h[i + 1] -= m; l.h[i] += m; }
        }
        const int ends[2] = { 0, l.n - 1 };
        for (int end : ends) if (l.h[end] > 3) { spill(l, end, l.h[end] - 1, end ? 24.f : -24.f, 0); l.h[end] = 1; }
    }

    void spill(const Ledge& l, int i, float vol, float vx, float vy) {
        if (vol > 0.5f) toss((float)(l.x + i * COL) + (vx < 0 ? -3.f : vx > 0 ? 3.f : 0.f), (float)l.y + 1, vx, vy, vol);
    }

    // Быстро провёл курсором по сугробу - смёл снег.
    void sweep(float mx, float my, float mvx, float mvy) {
        if (fabsf_(mvx) + fabsf_(mvy) < 260) return;
        for (int i = 0; i < nLedges; ++i) {
            Ledge& l = ledges[i];
            int c0 = ifloor((mx - (float)l.x) / COL);
            if (c0 < 0 || c0 >= l.n || l.hidden[c0]) continue;
            if (my > (float)l.y + 3 || my < (float)l.y - l.h[c0] - 7) continue;
            for (int c = imax(0, c0 - 5); c <= imin(l.n - 1, c0 + 5); ++c) {
                float d = l.h[c] * 0.55f;
                l.h[c] -= d;
                if (d > 1) toss((float)(l.x + c * COL), (float)l.y - 2, mvx * 0.3f + rng.in(-40, 40), -rng.in(20, 130), d);
            }
        }
    }
};

// Гирлянда: провод из узлов, закреплённый в нескольких точках. Верле, спит без ветра и мыши.
class Wire {
public:
    static constexpr int MAX = 200, STEP = 24, SPAN = 9;     // узлов всего, точек между ними, узлов между гвоздями
    struct Node { float x, y, px, py; bool pin; } n[MAX];
    int count = 0;
    bool awake = true;

    void hang(float x, float y, float w) {
        count = iclamp((int)(w / STEP) + 1, 2, MAX);
        float step = w / (float)(count - 1);
        rest_ = step * 1.10f;                    // провод длиннее расстояния, поэтому провисает
        for (int i = 0; i < count; ++i) {
            bool pin = i % SPAN == 0 || i == count - 1;
            float f = (float)(i % SPAN) / SPAN, sag = pin ? 0 : 4 * f * (1 - f) * 34;
            n[i] = { x + step * (float)i, y + sag, x + step * (float)i, y + sag, pin };
        }
        awake = true;
    }
    // Толчок: провод подпрыгивает. reach - на сколько точек вокруг cx, 0 - весь провод.
    void kick(float cx, float reach, float power) {
        for (int i = 0; i < count; ++i) {
            if (n[i].pin) continue;
            float near = reach > 0 ? fmaxf_(0, 1 - fabsf_(n[i].x - cx) / reach) : 1;
            if (near <= 0) continue;
            n[i].py += power * near;                                   // py ниже - скорость вверх
            n[i].px += power * near * ((i / SPAN) % 2 ? 0.45f : -0.45f);
        }
        awake = true;
    }
    void step(float dt, float wind, float mx, float my, float mvx, float mvy) {
        bool near = false;
        for (int i = 0; i < count; ++i) {
            float dx = n[i].x - mx, dy = n[i].y - my;
            if (dx * dx + dy * dy < 38 * 38 && fabsf_(mvx) + fabsf_(mvy) > 30) {
                near = true;
                if (!n[i].pin) { n[i].px -= fclamp(mvx, -700, 700) * dt * 0.22f; n[i].py -= fclamp(mvy, -700, 700) * dt * 0.22f; }
            }
        }
        if (near || fabsf_(wind) > 60) awake = true;
        if (!awake) return;
        float moved = 0;
        for (int i = 0; i < count; ++i) {
            Node& a = n[i];
            if (a.pin) continue;
            float vx = (a.x - a.px) * 0.965f, vy = (a.y - a.py) * 0.965f;
            a.px = a.x; a.py = a.y;
            a.x += vx + (fabsf_(wind) > 60 ? wind * 0.6f : 0) * dt * dt;
            a.y += vy + 900 * dt * dt;
        }
        for (int pass = 0; pass < 10; ++pass)
            for (int i = 0; i + 1 < count; ++i) {
                Node &a = n[i], &b = n[i + 1];
                float dx = b.x - a.x, dy = b.y - a.y, d = sqrtf_(dx * dx + dy * dy);
                if (d < 0.01f) continue;
                float f = (d - rest_) / d;
                if (a.pin && b.pin) continue;
                float ka = a.pin ? 0 : b.pin ? 1 : 0.5f, kb = b.pin ? 0 : a.pin ? 1 : 0.5f;
                a.x += dx * f * ka; a.y += dy * f * ka;
                b.x -= dx * f * kb; b.y -= dy * f * kb;
            }
        for (int i = 0; i < count; ++i) moved = fmaxf_(moved, fabsf_(n[i].x - n[i].px) + fabsf_(n[i].y - n[i].py));
        calm_ = moved < 0.05f ? calm_ + 1 : 0;
        if (calm_ > 20 && !near) awake = false;
    }
private:
    float rest_ = STEP;
    int calm_ = 0;
};

// Огни гирлянды. Яркость и цвет лампочки i в момент t.
enum LedMode { LED_CHASE, LED_WAVE, LED_TWINKLE, LED_BREATH, LED_RAINBOW, LED_STEADY, LED_MODES };
enum LedPalette { PAL_COLOR, PAL_WARM, PAL_ICE, PAL_XMAS, PAL_ACCENT, PAL_COUNT };

inline float led(int mode, int i, float t) {
    switch (mode) {
        case LED_CHASE: { float f = (float)i / 6 - t * 0.9f; f -= (float)ifloor(f); return f > 0.5f ? 0.3f + 0.7f * (f - 0.5f) / 0.5f : 0.3f; }
        case LED_WAVE: return 0.55f + 0.45f * sinf_((float)i * 0.42f - t * 2.4f);
        case LED_TWINKLE: { float a = sinf_(t * (1.1f + (float)(i * 7 % 5) * 0.23f) + (float)(i * 37 % 63)); return 0.32f + 0.68f * a * a * a * a; }
        case LED_BREATH: return 0.55f + 0.45f * sinf_(t * 1.3f);
        case LED_RAINBOW: return 0.95f;
        default: return 0.9f;
    }
}
inline u32 hueRgb(float h) {
    h = (h - (float)ifloor(h)) * 6;
    int i = (int)h; float f = h - (float)i;
    static constexpr float K[7][3] = { { 1, .16f, .1f }, { 1, .8f, .1f }, { .25f, 1, .2f }, { .1f, .95f, .95f }, { .25f, .35f, 1 }, { 1, .25f, .9f }, { 1, .16f, .1f } };
    u32 c = 0;
    for (int k = 0; k < 3; ++k) c = c << 8 | (u32)iclamp((int)((K[i][k] + (K[i + 1][k] - K[i][k]) * f) * 255), 0, 255);
    return c;
}
inline u32 ledColor(int palette, int mode, int i, float t, u32 accent) {
    static constexpr u32 COLOR[5] = { 0xFF3B30, 0xFFC21A, 0x2FD05A, 0x2E8BFF, 0xFF4FB8 }, WARM[3] = { 0xFFC977, 0xFFB450, 0xFFDDA0 };
    static constexpr u32 ICE[3] = { 0xBFE6FF, 0x6FB8FF, 0xF2FAFF }, XMAS[2] = { 0xFF2D2D, 0x23C552 };
    if (mode == LED_RAINBOW) return hueRgb((float)i * 0.045f - t * 0.16f);
    switch (palette) {
        case PAL_WARM: return WARM[i % 3];
        case PAL_ICE: return ICE[i % 3];
        case PAL_XMAS: return XMAS[i % 2];
        case PAL_ACCENT: return accent & 0xFFFFFFu;
        default: return COLOR[i % 5];
    }
}

// Ритм из громкости. Громкость сравнивается со своим недавним средним: и тихая, и громкая
// песня качают одинаково. beat вспыхивает на ударе и гаснет, loud - плавный уровень.
struct Pulse {
    float mean = 0, loud = 0, beat = 0, rest = 0;
    bool step(float level, float dt) {
        beat = fmaxf_(0, beat - dt * 3.4f);
        rest = fmaxf_(0, rest - dt);
        float target = level < 0.004f ? 0 : fclamp(level / fmaxf_(mean * 1.8f, 0.012f), 0, 1);
        loud += (target - loud) * fclamp(dt * (target > loud ? 22.0f : 7.0f), 0, 1);
        bool hit = level > 0.012f && level > mean * 1.28f && rest <= 0;
        mean += (level - mean) * fclamp(dt * (level > mean ? 2.6f : 1.6f), 0, 1);
        if (hit) { beat = 1; rest = 0.19f; }
        return hit;
    }
};

// Салют: ракета взлетает, рвётся искрами. Искры могут сложиться в заранее данную фигуру.
class Fireworks {
public:
    static constexpr int MAX_ROCKETS = 8, MAX_SPARKS = 900;
    struct Rocket { float x, y, vy, burstY; u32 color; int shape; bool alive; } r[MAX_ROCKETS] = {};
    struct Spark { float x, y, vx, vy, life, max; u32 color; } s[MAX_SPARKS];
    int n = 0;
    enum Shape { SPHERE, RING, WILLOW, HEART, FIGURE, SHAPES };

    bool active() const { if (n) return true; for (const Rocket& k : r) if (k.alive) return true; return false; }
    void launch(Rng& g, int W, int H, int shape) {
        for (Rocket& k : r) if (!k.alive) {
            float by = (float)H * (shape == FIGURE ? 0.34f : g.in(0.14f, 0.46f));
            k = { shape == FIGURE ? (float)W * 0.5f : g.in((float)W * 0.1f, (float)W * 0.9f), (float)H + 6, 0, by, hueRgb(g.f()), shape, true };
            k.vy = -sqrtf_(2 * 260 * ((float)H - by));
            return;
        }
    }
    // figure - точки фигуры в долях от -1 до 1. Возвращает, сколько ракет разорвалось.
    int step(float dt, Rng& g, const Point* figure, int figureN) {
        int bursts = 0;
        for (Rocket& k : r) if (k.alive) {
            k.y += k.vy * dt; k.vy += 260 * dt;
            add(k.x + g.in(-1, 1), k.y + 4, g.in(-12, 12), g.in(20, 60), g.in(0.25f, 0.55f), 0xFFD9A0);
            if (k.vy >= -30) { k.alive = false; ++bursts; explode(k, g, figure, figureN); }
        }
        for (int i = 0; i < n;) {
            Spark& p = s[i];
            p.life -= dt;
            if (p.life <= 0) { s[i] = s[--n]; continue; }
            float drag = 1 - fminf_(1, dt * 1.5f);
            p.vx *= drag; p.vy = p.vy * drag + 58 * dt;
            p.x += p.vx * dt; p.y += p.vy * dt;
            ++i;
        }
        return bursts;
    }
private:
    void add(float x, float y, float vx, float vy, float life, u32 c) { if (n < MAX_SPARKS) s[n++] = { x, y, vx, vy, life, life, c }; }
    void explode(const Rocket& k, Rng& g, const Point* figure, int figureN) {
        if (k.shape == FIGURE && figureN > 0) {
            for (int i = 0; i < figureN; ++i)
                add(k.x, k.y, (float)figure[i].x * 0.62f, (float)figure[i].y * 0.62f - 26, g.in(2.3f, 2.9f), i % 7 ? 0xFFE08A : 0xFFFFFF);
            return;
        }
        int count = k.shape == RING ? 56 : 110;
        float power = g.in(210, 330);
        u32 second = hueRgb(g.f());
        for (int i = 0; i < count; ++i) {
            float a = TAU * (float)i / (float)count + g.in(-0.03f, 0.03f), v = power * sqrtf_(g.f());
            float vx = cosf_(a) * v, vy = sinf_(a) * v, life = g.in(1.1f, 1.8f);
            u32 c = i % 3 ? k.color : second;
            if (k.shape == RING) { vx = cosf_(a) * power; vy = sinf_(a) * power * 0.45f; }
            if (k.shape == WILLOW) { life = g.in(2.0f, 2.8f); c = 0xFFC860; vy -= 40; }
            if (k.shape == HEART) {
                float q = sinf_(a);
                vx = 16 * q * q * q * power / 17;
                vy = -(13 * cosf_(a) - 5 * cosf_(2 * a) - 2 * cosf_(3 * a) - cosf_(4 * a)) * power / 17;
                c = 0xFF4D6D;
            }
            add(k.x, k.y, vx, vy, life, c);
        }
    }
};

// Идёт ли зима: mode 0 - выключена, 1 - с ноября по февраль, 2 - круглый год.
inline bool season(int mode, int month) { return mode == 2 || (mode == 1 && (month >= 11 || month <= 2)); }
}
