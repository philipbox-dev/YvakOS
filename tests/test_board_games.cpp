// Игры у доски: оценки круга, прямой и середины.
#include "desk/board_games.hpp"
#include <cmath>
#include <cstdio>

using namespace yvak::desk::bgame;
static int fails = 0;
#define CHECK(c) do { if (!(c)) { std::printf("FAIL %s:%d %s\n", __FILE__, __LINE__, #c); ++fails; } } while (0)

static int makeCircle(Pt* p, int n, float cx, float cy, float r, float wobble, float turns, int stopAt = -1) {
    long long t = 0;
    for (int i = 0; i < n; ++i) {
        float a = turns * 2 * 3.14159265f * i / (n - 1);
        float rr = r * (1 + wobble * std::sin(a * 3));
        if (i == stopAt) t += 600;
        p[i] = { cx + rr * std::cos(a), cy + rr * std::sin(a), t };
        t += 8;
    }
    return n;
}

int main() {
    static Pt p[2000];
    makeCircle(p, 400, 500, 400, 200, 0, 1.0f);
    Result r = circle(p, 400);
    CHECK(r.v == V_OK && r.score >= 99);
    CHECK(std::fabs(r.r - 200) < 3);
    makeCircle(p, 400, 500, 400, 200, 0.08f, 1.0f);
    r = circle(p, 400);
    CHECK(r.v == V_OK && r.score > 60 && r.score < 95);           // яйцо хуже циркуля
    makeCircle(p, 400, 500, 400, 200, 0, 0.6f);
    CHECK(circle(p, 400).v == V_PARTIAL);                          // дуга, а не круг
    makeCircle(p, 400, 500, 400, 20, 0, 1.0f);
    CHECK(circle(p, 400).v == V_SMALL);
    makeCircle(p, 400, 500, 400, 200, 0, 1.0f, 200);
    CHECK(circle(p, 400).v == V_SLOW);                             // остановка посередине
    CHECK(circle(p, 5).v == V_SHORT);

    for (int i = 0; i < 100; ++i) p[i] = { (float)(100 + i * 5), 300.0f, (long long)i * 8 };
    r = line(p, 100);
    CHECK(r.v == V_OK && r.score == 100);
    for (int i = 0; i < 100; ++i) p[i] = { (float)(100 + i * 5), 300.0f + 20.0f * std::sin(i * 0.2f), (long long)i * 8 };
    r = line(p, 100);
    CHECK(r.v == V_OK && r.score < 80);

    CHECK(midpoint(0, 0, 400, 0, 200, 0) == 100);
    CHECK(midpoint(0, 0, 400, 0, 240, 0) == 50);
    CHECK(midpoint(0, 0, 400, 0, 400, 0) == 0);
    CHECK(std::fabs(atan2f_(1, 1) - std::atan2(1.0f, 1.0f)) < 0.01f);
    CHECK(std::fabs(atan2f_(-1, -2) - std::atan2(-1.0f, -2.0f)) < 0.01f);
    if (fails) { std::printf("test_board_games: %d ошибок\n", fails); return 1; }
    std::printf("test_board_games: ok\n");
    return 0;
}
