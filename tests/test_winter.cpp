// Физика зимы без экрана: снег копится, осыпается и ниоткуда не берётся, гирлянда засыпает.
#include <cassert>
#include <cmath>
#include <cstdio>
#include <memory>
#include "../kernel/src/ui/winter_sim.hpp"

namespace yvak::ui {
float sinf_(float x) { return std::sin(x); }
float cosf_(float x) { return std::cos(x); }
}
using namespace yvak;
using namespace yvak::ui;
using namespace yvak::ui::winter;

static float sum(const Ledge& l) { float s = 0; for (int i = 0; i < l.n; ++i) s += l.h[i]; return s; }

int main() {
    constexpr float DT = 1.0f / 60, FAR = -9999;
    auto sp = std::make_unique<Snow>();
    Snow& s = *sp;
    s.resize(1920, 1080);
    s.cfg.flakes = 300;
    LedgeIn win{ 7, 400, 500, 900, 12 };
    auto run = [&](float sec) { for (int i = 0; i < (int)(sec / DT); ++i) { s.setLedges(&win, 1, DT); s.step(DT, FAR, FAR, 0, 0); } };

    // Снег ложится на окно и не вырастает выше предела.
    run(60);
    assert(s.nLedges == 1 && s.nFlakes == 300);
    float minute = sum(s.ledges[0]);
    assert(minute > 100);
    run(900);
    float full = sum(s.ledges[0]);
    assert(full > minute);
    for (int i = 0; i < s.ledges[0].n; ++i) assert(s.ledges[0].h[i] >= 0 && s.ledges[0].h[i] <= s.cfg.depth * 1.6f);
    for (int i = 0; i < s.nFlakes; ++i) assert(std::isfinite(s.flakes[i].x) && std::isfinite(s.flakes[i].y));

    // Осыпание только перекладывает снег.
    s.cfg.flakes = 0;
    for (Clump& c : s.clumps) c.alive = false;
    float before = s.total();
    LedgeIn moved = win;
    for (int i = 0; i < 6; ++i) { moved.x += 30; s.setLedges(&moved, 1, DT); }
    assert(sum(s.ledges[0]) < before * 0.8f && s.total() <= before + 0.5f);
    bool flying = false;
    for (Clump& c : s.clumps) flying = flying || c.alive;
    assert(flying);

    // Медленно ползущее окно снег не теряет.
    float calm = sum(s.ledges[0]);
    moved.x += 1; s.setLedges(&moved, 1, DT);
    assert(sum(s.ledges[0]) == calm);

    // Окно закрыли - снег падает вниз, на панель под ним.
    LedgeIn bar{ 9, 0, 1040, 1920, 0 };
    for (Clump& c : s.clumps) c.alive = false;
    s.setLedges(&bar, 1, DT);
    assert(s.nLedges == 1 && s.ledges[0].key == 9);
    for (int i = 0; i < 180; ++i) { s.setLedges(&bar, 1, DT); s.step(DT, FAR, FAR, 0, 0); }
    assert(sum(s.ledges[0]) > 1);

    // Метель не выкидывает снежинки за экран насовсем.
    s.cfg.flakes = 600; s.cfg.wind = WIND_BLIZZARD;
    int inside = 0;
    for (int i = 0; i < 1800; ++i) s.step(DT, 900, 500, 3000, -2000);
    for (int i = 0; i < s.nFlakes; ++i) inside += s.flakes[i].x > -40 && s.flakes[i].x < 1960 && s.flakes[i].y < 1100;
    assert(inside == 600);

    // Провод провисает, засыпает, от мыши просыпается, гвозди держат.
    Wire w;
    w.hang(0, 0, 1920);
    for (int i = 0; i < 1500 && w.awake; ++i) w.step(DT, 0, FAR, FAR, 0, 0);
    assert(!w.awake && w.n[0].x == 0 && w.n[0].y == 0);
    float sag = w.n[4].y;
    assert(sag > 8 && sag < 110);
    w.step(DT, 0, w.n[4].x, w.n[4].y, 800, 0);
    assert(w.awake);
    for (int i = 0; i < 1500 && w.awake; ++i) w.step(DT, 0, FAR, FAR, 0, 0);
    assert(!w.awake && std::fabs(w.n[4].y - sag) < 6);

    // Салют взлетает, рвётся и гаснет.
    Fireworks f; Rng g;
    for (int k = 0; k < Fireworks::SHAPES; ++k) f.launch(g, 1920, 1080, k);
    Point fig[3] = { { -100, 0 }, { 0, 50 }, { 100, 0 } };
    int bursts = 0, most = 0;
    for (int i = 0; i < 900; ++i) { bursts += f.step(DT, g, fig, 3); most = f.n > most ? f.n : most; }
    assert(bursts == Fireworks::SHAPES && most > 200 && !f.active());

    for (int m = 0; m < LED_MODES; ++m) for (int i = 0; i < 200; ++i) { float v = led(m, i, i * 0.37f); assert(v >= 0 && v <= 1.0001f); }
    assert(season(1, 11) && season(1, 2) && !season(1, 3) && !season(1, 10) && season(2, 7) && !season(0, 12));
    printf("зима: ok (за минуту на окно легло %.0f, предел %.0f, провис %.0f)\n", minute, full, sag);
}
