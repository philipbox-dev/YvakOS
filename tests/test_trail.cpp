// ЫвакОС - след за курсором (ui/trail.hpp): рисует только внутри своих границ, тает за
// своё время, без стиля ничего не делает.
#include <cassert>
#include <cstdio>
#include <initializer_list>
#include "ui/trail.hpp"

using namespace yvak;
using namespace yvak::ui;

struct Probe { Rect bounds; int discs = 0; bool outside = false; };

static void disc(void* ctx, float x, float y, float r, Color c) {
    auto* p = static_cast<Probe*>(ctx);
    ++p->discs;
    (void)c;
    Rect d((int)(x - r), (int)(y - r), (int)(2 * r) + 1, (int)(2 * r) + 1);
    if (d.intersect(p->bounds) != d) p->outside = true;
}

static void eachStyleStaysInsideItsBounds() {
    for (int st = trail::DOTS; st < trail::STYLE_COUNT; ++st) {
        auto* s = new trail::State;
        trail::setStyle(*s, st);
        for (int i = 0; i < 30; ++i) trail::push(*s, 100 + i * 9, 300 + (i % 5) * 7, 1000 + (u64)i * 8, 0xFF3080FFu);
        for (u64 t : { 1240ull, 1400ull, 1600ull, 1800ull }) {
            Probe p;
            p.bounds = trail::bounds(*s, t);
            trail::draw(*s, t, 0xFF3080FFu, disc, &p);
            assert(!p.outside);
            if (t == 1240) assert(p.discs > 0 && trail::active(*s, t));
        }
        assert(!trail::active(*s, 1000 + 30 * 8 + trail::SPARK_MS + trail::LIFE_MS));
        Probe late;
        late.bounds = Rect();
        trail::draw(*s, 5000, 0xFF3080FFu, disc, &late);
        assert(late.discs == 0);
        delete s;
    }
}

static void noneDoesNothing() {
    auto* s = new trail::State;
    trail::push(*s, 10, 10, 5, 0xFFFFFFFFu);
    assert(!trail::active(*s, 6) && trail::bounds(*s, 6).empty());
    delete s;
}

static void rainbowCoversHues() {
    assert(trail::detail::hue(0) == 0xFFFF0000u);
    assert(trail::detail::hue(1.0f / 3) == 0xFF00FF00u);
    assert(trail::detail::hue(2.0f / 3) == 0xFF0000FFu);
}

int main() {
    noneDoesNothing();
    rainbowCoversHues();
    eachStyleStaysInsideItsBounds();
    std::puts("test_trail: ok");
}
