// ЫвакОС - оценки для игр у доски: насколько круг круглый, прямая прямая и
// сколько промахнулись мимо середины. Чистая математика без окон, проверяется тестом.
#pragma once

namespace yvak::desk::bgame {

struct Pt { float x, y; long long t; };   // t - миллисекунды

enum Verdict {
    V_OK,
    V_SHORT,      // почти ничего не нарисовано
    V_OPEN,       // круг не замкнут
    V_PARTIAL,    // обошли меньше полного оборота
    V_SLOW,       // остановился посередине
    V_SMALL,      // слишком маленький круг: дрожь руки решает всё
};

struct Result { int score; Verdict v; float cx, cy, r; };

// Остановка дольше этого посреди штриха - "затормозил".
constexpr long long STOP_MS = 220;
constexpr float STOP_MOVE = 3.0f;
constexpr float MIN_RADIUS = 40.0f;

inline float fabsf_(float v) { return v < 0 ? -v : v; }
inline float sqrtf_(float v) {
    if (v <= 0) return 0;
    float g = v > 1 ? v / 2 : 1;
    for (int i = 0; i < 24; ++i) g = 0.5f * (g + v / g);
    return g;
}
// atan2 без libm: точности в доли градуса хватает для подсчёта оборотов.
inline float atan2f_(float y, float x) {
    constexpr float PI = 3.14159265f;
    if (x == 0 && y == 0) return 0;
    float ax = fabsf_(x), ay = fabsf_(y);
    float a = ax > ay ? ay / ax : ax / ay;
    float s = a * a;
    float r = ((-0.0464964749f * s + 0.15931422f) * s - 0.327622764f) * s * a + a;
    if (ay > ax) r = PI / 2 - r;
    if (x < 0) r = PI - r;
    if (y < 0) r = -r;
    return r;
}

// Был ли посреди штриха простой: точки за STOP_MS почти не сдвинулись.
inline bool stalled(const Pt* p, int n) {
    // Рука встала - мышь молчит: между соседними точками дыра во времени.
    for (int i = 1; i < n - 1; ++i) if (p[i].t - p[i - 1].t > STOP_MS) return true;
    int j = 0;
    for (int i = 1; i < n; ++i) {
        while (j < i && p[i].t - p[j].t > STOP_MS) ++j;
        if (p[i].t - p[j].t < STOP_MS || j == 0) continue;
        float dx = p[i].x - p[j].x, dy = p[i].y - p[j].y;
        if (dx * dx + dy * dy < STOP_MOVE * STOP_MOVE && i < n - 2) return true;
    }
    return false;
}

// Идеальный круг. Центр - среднее точек, радиус - средний; оценка падает от
// разброса расстояний до центра. 100 - циркуль, 90 - очень хорошо рукой.
inline Result circle(const Pt* p, int n) {
    Result res{ 0, V_SHORT, 0, 0, 0 };
    if (n < 12) return res;
    float sx = 0, sy = 0;
    for (int i = 0; i < n; ++i) { sx += p[i].x; sy += p[i].y; }
    res.cx = sx / n; res.cy = sy / n;
    float sum = 0;
    for (int i = 0; i < n; ++i) { float dx = p[i].x - res.cx, dy = p[i].y - res.cy; sum += sqrtf_(dx * dx + dy * dy); }
    res.r = sum / n;
    if (res.r < MIN_RADIUS) { res.v = V_SMALL; return res; }
    // Сколько оборотов прошли вокруг центра.
    constexpr float PI = 3.14159265f;
    float turned = 0, prev = atan2f_(p[0].y - res.cy, p[0].x - res.cx);
    for (int i = 1; i < n; ++i) {
        float a = atan2f_(p[i].y - res.cy, p[i].x - res.cx), d = a - prev;
        if (d > PI) d -= 2 * PI;
        if (d < -PI) d += 2 * PI;
        turned += d; prev = a;
    }
    if (fabsf_(turned) < 2 * PI * 0.9f) { res.v = V_PARTIAL; return res; }
    float gx = p[n - 1].x - p[0].x, gy = p[n - 1].y - p[0].y;
    if (sqrtf_(gx * gx + gy * gy) > res.r * 0.5f) { res.v = V_OPEN; return res; }
    if (stalled(p, n)) { res.v = V_SLOW; return res; }
    float var = 0;
    for (int i = 0; i < n; ++i) {
        float dx = p[i].x - res.cx, dy = p[i].y - res.cy;
        float e = sqrtf_(dx * dx + dy * dy) - res.r;
        var += e * e;
    }
    float rel = sqrtf_(var / n) / res.r;          // 0.0 - идеально, 0.1 - уже яйцо
    float sc = 100.0f * (1.0f - rel * 4.0f);
    res.score = sc < 0 ? 0 : (int)(sc + 0.5f);
    res.v = V_OK;
    return res;
}

// Ровная прямая: наибольшее отклонение от отрезка "начало-конец" против длины.
inline Result line(const Pt* p, int n) {
    Result res{ 0, V_SHORT, 0, 0, 0 };
    if (n < 6) return res;
    float dx = p[n - 1].x - p[0].x, dy = p[n - 1].y - p[0].y, len = sqrtf_(dx * dx + dy * dy);
    if (len < 150) return res;
    if (stalled(p, n)) { res.v = V_SLOW; return res; }
    float worst = 0, sum = 0;
    for (int i = 0; i < n; ++i) {
        float d = fabsf_((p[i].x - p[0].x) * dy - (p[i].y - p[0].y) * dx) / len;
        sum += d;
        if (d > worst) worst = d;
    }
    float rel = (worst * 0.5f + sum / n * 0.5f) / len;
    float sc = 100.0f * (1.0f - rel * 12.0f);
    res.score = sc < 0 ? 0 : (int)(sc + 0.5f);
    res.r = len;
    res.v = V_OK;
    return res;
}

// Середина на глаз: насколько далеко от настоящей середины, в долях длины отрезка.
inline int midpoint(float ax, float ay, float bx, float by, float tx, float ty) {
    float mx = (ax + bx) / 2, my = (ay + by) / 2;
    float dx = bx - ax, dy = by - ay, len = sqrtf_(dx * dx + dy * dy);
    if (len < 1) return 0;
    float ex = tx - mx, ey = ty - my;
    float sc = 100.0f * (1.0f - sqrtf_(ex * ex + ey * ey) / len * 5.0f);
    return sc < 0 ? 0 : (int)(sc + 0.5f);
}
}
