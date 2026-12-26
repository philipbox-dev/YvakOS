// ЫвакОС - "Пауза": минута тишины на весь экран. Круг дыхания, звук чаши в начале и в конце.
// Любая клавиша или щелчок закрывают раньше.
#include "edition.hpp"
#include "applist.hpp"
#include "../audio/audio.hpp"

namespace yvak::desk {
namespace {
constexpr int FADE_MS = 900, ROUNDS = 5, TICK_MS = 33;
constexpr u64 LENGTH_MS = (u64)BREATH_MS * ROUNDS;

class Pause : public Window {
public:
    Pause() : Window("Пауза", 100, 100, WF_POPUP | WF_TOPMOST | WF_NOTASKBAR | WF_NOSHADOW) {
        frame = wm::outputArea(wm::primaryArea().x + 1, wm::primaryArea().y + 1);
        radius = 0; solidBg = true; fadeMs = 500;
        t0_ = wm::nowMs();
        audio::play(audio::SND_LOGIN);
        setTimer(TICK_MS);
    }
    void onTimer() override {
        if (!rang_ && wm::nowMs() - t0_ >= LENGTH_MS) { rang_ = true; audio::play(audio::SND_LOGIN); }
        if (wm::nowMs() - t0_ >= LENGTH_MS + 4000) { destroy(); return; }
        invalidate();
    }
    void onMouse(const MouseEvent& e) override { if (e.type == MOUSE_DOWN) destroy(); }
    bool onKey(const KeyEvent& e) override { if (e.down) destroy(); return true; }

    void paint(Painter& p) override {
        u64 t = wm::nowMs() - t0_;
        wm::paintWallpaperIn(p, frame);
        u32 in = (u32)imin(255, (int)(t * 255 / FADE_MS));
        p.fill(Rect(0, 0, frame.w, frame.h), rgba(0x16302A, 120 * in / 255));
        float cx = frame.w / 2.0f, cy = frame.h * 0.44f, R = frame.h * 0.24f;
        p.setAlpha(in);
        if (t < LENGTH_MS) {
            int ms = (int)(t % BREATH_MS);
            paintBreath(p, cx, cy, R, ms);
            p.strokeCircle(cx, cy, R * 1.24f, 2, rgba(0xFFFFFF, 50));
            p.arc(cx, cy, R * 1.24f, 3, 0, 6.2831853f * (float)t / LENGTH_MS, rgba(0xFFFDF4, 210));
            p.textIn(Rect(0, (int)(cy + R * 1.24f) + 34, frame.w, 50), breathWord(ms), font(36, 500), rgb(0xFFFDF4), AL_CENTER | AL_VCENTER);
        } else p.textIn(Rect(0, (int)cy - 30, frame.w, 60), "Вот и всё. С возвращением.", font(36, 500), rgb(0xFFFDF4), AL_CENTER | AL_VCENTER);
        p.textIn(Rect(0, frame.h - 70, frame.w, 30), "Любая клавиша возвращает к делам", fonts().small, rgba(0xFFFDF4, 170), AL_CENTER | AL_VCENTER);
        p.setAlpha(255);
    }

private:
    u64 t0_;
    bool rang_ = false;
};
}

Window* launchPause(const char*) {
    Pause* w = new Pause();
    wm::add(w, true);
    return w;
}
}
