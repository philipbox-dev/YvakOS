// ЫвакОС - поиск круга на картинке рядом с точкой: круглые часы встают ровно в круг
// обоев, будь то втулка шестерни или кружка сверху. Перебор окрестности: в каждой точке
// и для каждого радиуса сравнивается яркость чуть внутри и чуть снаружи окружности.
// Настоящий круг даёт перепад по всей окружности, прямая граница только с одной стороны.
#pragma once
#include "../types.h"

namespace yvak::ui {

struct CircleHit { int x = 0, y = 0, r = 0, score = 0; };

struct CircleSearch {
    int cx, cy;          // где отпустили, в пикселях картинки
    int reach;           // насколько далеко от точки может лежать центр
    int rMin, rMax;
};

constexpr int CIRCLE_ANGLES = 48;
// Средний перепад яркости и доля точек с заметным перепадом. Ниже этого кругом не считаю.
constexpr int CIRCLE_MIN_SCORE = 20, CIRCLE_MIN_SHARE = 75, CIRCLE_EDGE = 12;

// cos и sin через 7.5 градуса в 1/1024.
constexpr int CIRCLE_COS[CIRCLE_ANGLES] = {
    1024, 1015, 989, 946, 887, 812, 724, 623, 512, 392, 265, 134, 0, -134, -265, -392, -512, -623, -724, -812, -887, -946, -989, -1015,
    -1024, -1015, -989, -946, -887, -812, -724, -623, -512, -392, -265, -134, 0, 134, 265, 392, 512, 623, 724, 812, 887, 946, 989, 1015,
};
constexpr int CIRCLE_SIN[CIRCLE_ANGLES] = {
    0, 134, 265, 392, 512, 623, 724, 812, 887, 946, 989, 1015, 1024, 1015, 989, 946, 887, 812, 724, 623, 512, 392, 265, 134,
    0, -134, -265, -392, -512, -623, -724, -812, -887, -946, -989, -1015, -1024, -1015, -989, -946, -887, -812, -724, -623, -512, -392, -265, -134,
};

inline int circleLum(u32 px) { return (int)(((px >> 16) & 255) * 77 + ((px >> 8) & 255) * 150 + (px & 255) * 29) >> 8; }

template <class Px>
int circleScore(Px px, int w, int h, int x, int y, int r) {
    constexpr int BAND = 3;
    if (r <= BAND + 1 || x - r - BAND < 0 || y - r - BAND < 0 || x + r + BAND >= w || y + r + BAND >= h) return 0;
    int sum = 0, strong = 0;
    for (int i = 0; i < CIRCLE_ANGLES; ++i) {
        int ix = x + CIRCLE_COS[i] * (r - BAND) / 1024, iy = y + CIRCLE_SIN[i] * (r - BAND) / 1024;
        int ox = x + CIRCLE_COS[i] * (r + BAND) / 1024, oy = y + CIRCLE_SIN[i] * (r + BAND) / 1024;
        int d = circleLum(px(ix, iy)) - circleLum(px(ox, oy));
        if (d < 0) d = -d;
        sum += d;
        if (d >= CIRCLE_EDGE) ++strong;
    }
    if (strong * 100 < CIRCLE_ANGLES * CIRCLE_MIN_SHARE) return 0;
    return sum / CIRCLE_ANGLES;
}

// px(x, y) отдаёт пиксель 0xAARRGGBB. Грубый проход с шагом, потом уточнение вокруг лучшего.
template <class Px>
bool findCircle(Px px, int w, int h, const CircleSearch& q, CircleHit& out) {
    constexpr int COARSE = 4, RADIUS_STEP = 2;
    CircleHit best;
    for (int y = q.cy - q.reach; y <= q.cy + q.reach; y += COARSE)
        for (int x = q.cx - q.reach; x <= q.cx + q.reach; x += COARSE)
            for (int r = q.rMin; r <= q.rMax; r += RADIUS_STEP) {
                int sc = circleScore(px, w, h, x, y, r);
                if (sc > best.score) best = CircleHit{ x, y, r, sc };
            }
    if (best.score < CIRCLE_MIN_SCORE) return false;
    CircleHit fine = best;
    for (int y = best.y - COARSE; y <= best.y + COARSE; ++y)
        for (int x = best.x - COARSE; x <= best.x + COARSE; ++x)
            for (int r = best.r - RADIUS_STEP; r <= best.r + RADIUS_STEP; ++r) {
                int sc = circleScore(px, w, h, x, y, r);
                if (sc > fine.score) fine = CircleHit{ x, y, r, sc };
            }
    out = fine;
    return true;
}
}
