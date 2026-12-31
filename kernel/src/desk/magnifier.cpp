// ЫвакОС - экранная лупа: полоса у края экрана показывает увеличенным то, что под мышью.
// Win+= включает и увеличивает, Win+- уменьшает и в конце выключает. Когда мышь подходит
// к полосе, та переезжает к другому краю, иначе она показывала бы сама себя.
#include "applist.hpp"

namespace yvak::desk {
namespace {
constexpr int ZOOMS[] = { 150, 200, 300, 400, 600, 800 };
constexpr int ZOOM_N = sizeof(ZOOMS) / sizeof(ZOOMS[0]);
constexpr int TICK_MS = 33, LINE = 3;

class Lens;
Lens* g_lens = nullptr;

class Lens : public Window {
public:
    Lens() : Window("Лупа", 100, 100, WF_POPUP | WF_TOPMOST | WF_NOFOCUS | WF_NOTASKBAR | WF_NOSHADOW) {
        radius = 0; solidBg = true; fadeMs = -1;
        dock();
        setTimer(TICK_MS);
    }
    ~Lens() override { view_.release(); if (g_lens == this) g_lens = nullptr; }

    void onTimer() override {
        dock();
        Rect want = source();
        if (wm::copyRegion(want, view_)) { shown_ = want; invalidate(); }
    }
    void paint(Painter& p) override {
        Rect all(0, 0, frame.w, frame.h);
        p.fill(all, theme().window);
        if (view_.px) p.blitScaled(view_, all, true);
        // Перекрестие там, где мышь: на увеличенной картинке стрелку легко потерять.
        Point c = wm::cursorPos();
        if (shown_.w > 0 && shown_.contains(c.x, c.y)) {
            int x = (c.x - shown_.x) * frame.w / shown_.w, y = (c.y - shown_.y) * frame.h / shown_.h;
            p.strokeCircle((float)x, (float)y, 22, 3, theme().accent);
        }
        p.fill(Rect(0, top_ ? frame.h - LINE : 0, frame.w, LINE), theme().accent);
    }

private:
    Surface view_;
    Rect shown_;
    bool top_ = true;

    static int zoom() { return ZOOMS[iclamp(cfgInt("a11y.zoom", 1), 0, ZOOM_N - 1)]; }
    Rect source() const {
        Point c = wm::cursorPos();
        Rect a = wm::outputArea(c.x, c.y);
        int w = frame.w * 100 / zoom(), h = frame.h * 100 / zoom();
        return Rect(iclamp(c.x - w / 2, a.x, a.right() - w), iclamp(c.y - h / 2, a.y, a.bottom() - h), w, h);
    }
    void dock() {
        Point c = wm::cursorPos();
        Rect a = wm::outputArea(c.x, c.y);
        int h = a.h / 3;
        auto at = [&](bool top) { return Rect(a.x, top ? a.y : a.bottom() - h, a.w, h); };
        if (at(top_).inset(-8).intersects(source()) || at(top_).contains(c.x, c.y)) top_ = c.y > a.y + a.h / 2;
        Rect want = at(top_);
        if (want != frame) { setFrame(want); invalidate(); }
    }
};
}

bool magnifierOn() { return g_lens != nullptr; }
void magnifierSet(bool on) {
    if (on == magnifierOn()) return;
    if (!on) { g_lens->destroy(); g_lens = nullptr; return; }
    g_lens = new Lens();
    wm::add(g_lens, false);
}
void magnifierStep(int dir) {
    int z = iclamp(cfgInt("a11y.zoom", 1), 0, ZOOM_N - 1);
    if (!magnifierOn()) { if (dir > 0) magnifierSet(true); return; }
    if (z + dir < 0) { magnifierSet(false); return; }
    if (z + dir < ZOOM_N) setCfgInt("a11y.zoom", z + dir);
}
}
