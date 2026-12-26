// ЫвакОС - "Показ": система сама открывает программы и подписывает, что на экране.
// Для Мостеха в школе и выставки. Шаги по кругу; любое движение мыши, касание или
// клавиша останавливают показ и закрывают окна, которые он открыл.
#include "applist.hpp"
#include "../version.hpp"

namespace yvak::desk {
namespace {
constexpr u64 STEP_MS = 7000, TICK_MS = 100;
constexpr u64 ARM_MS = 1500;          // столько после старта ввод не останавливает показ
constexpr int BANNER_H = 92, MAX_KEEP = 64;

enum Act { A_NONE, A_APP, A_PROG };
struct Step { Act act; const char* app; const char* arg; const char* title; const char* text; };
const Step STEPS[] = {
    { A_NONE, nullptr, nullptr, YVAK_VERSION_FULL, "Своё ядро Ыдро, своя графика, свой звук. Всё на экране работает без Linux и Windows." },
    { A_APP,  "files", nullptr, "Файлы", "Флешки, корзина, миниатюры видео и обложки музыки." },
    { A_APP,  "terminal", "neofetch", "Терминал", "Свой шелл: команды, конвейеры, панели. neofetch рассказывает о компьютере." },
    { A_APP,  "about", nullptr, "О системе", "Из чего состоит ЫвакОС: блоки Ыдро, драйверы, цифры проекта." },
    { A_APP,  "settings", "Оформление", "Оформление", "Светлая и тёмная темы, Ывак-95, Московская школа, акценты и обои." },
    { A_PROG, "tetris", nullptr, "Игры", "Программы на Си работают в кольце 3, отдельно от ядра: упадут - система живёт." },
    { A_APP,  "calendar", nullptr, "Календарь и задачи", "События, напоминания, задачи на день." },
    { A_NONE, nullptr, nullptr, "ЫвакОС", "Подойдите и попробуйте: тронь экран или мышь, и система ваша." },
};
constexpr int NSTEPS = sizeof(STEPS) / sizeof(STEPS[0]);

class Demo : public Window {
public:
    int step = -1;
    u64 stepStart = 0, t0;
    u64 idleAtStart;
    Window* keep[MAX_KEEP];
    int nkeep = 0;

    Demo() : Window("Показ", wm::screenW(), wm::screenH(), WF_TOPMOST | WF_NOSHADOW | WF_NOTASKBAR | WF_TRANSPARENT | WF_POPUP | WF_NOFOCUS) {
        frame = wm::primaryArea();
        radius = 0;
        t0 = wm::nowMs();
        for (int i = 0; i < wm::count() && nkeep < MAX_KEEP; ++i) keep[nkeep++] = wm::at(i);
        setTimer(TICK_MS);
        next();
    }
    Color background() const override { return rgba(0, 0); }

    bool kept(Window* w) const {
        if (w == this) return true;
        for (int i = 0; i < nkeep; ++i) if (keep[i] == w) return true;
        return false;
    }
    // Закрыть всё, что открыл показ (что было до него, не трогаем).
    void closeOurs() {
        for (int i = wm::count() - 1; i >= 0; --i) {
            Window* w = wm::at(i);
            if (w && !w->dead && !kept(w)) w->destroy();
        }
    }
    void next() {
        closeOurs();
        step = (step + 1) % NSTEPS;
        stepStart = wm::nowMs();
        const Step& s = STEPS[step];
        if (s.act == A_APP) launch(s.app, s.arg);
        else if (s.act == A_PROG) launchProgram(s.app);
        wm::raise(this);
        invalidate();
    }
    void stop() {
        closeOurs();
        destroy();
    }
    void onTimer() override {
        u64 now = wm::nowMs();
        // Человек тронул мышь или клавиатуру - показ заканчивается.
        if (now - t0 > ARM_MS && wm::idleMs() < TICK_MS * 3) { stop(); return; }
        if (now - stepStart >= STEP_MS) next();
        else invalidate();
    }

    void paint(Painter& p) override {
        const Theme& t = theme();
        const Fonts& F = fonts();
        const Step& s = STEPS[step < 0 ? 0 : step];
        int w = imin(980, frame.w - 64);
        Rect b((frame.w - w) / 2, frame.h - BANNER_H - 96, w, BANNER_H);
        p.fillRound(b.offset(6, 6), RADIUS_L, withAlpha(rgb(0), 90));
        p.fillRound(b, RADIUS_L, withAlpha(t.card, 245));
        p.strokeRound(b, RADIUS_L, 2, t.ink);
        p.fillRound(Rect(b.x, b.y, 10, b.h), 5, t.accent);
        p.text(b.x + 32, b.y + 14, s.title, F.sub, t.text);
        p.textIn(Rect(b.x + 32, b.y + 46, b.w - 64, 30), s.text, F.body, t.textDim, AL_LEFT | AL_VCENTER | AL_ELLIPSIS);
        int el = (int)imin(STEP_MS, wm::nowMs() - stepStart);
        p.fill(Rect(b.x + 16, b.bottom() - 6, (b.w - 32) * el / (int)STEP_MS, 3), t.accent);
    }
    void onMouse(const MouseEvent& e) override { if (e.type == MOUSE_DOWN) stop(); }
    bool onKey(const KeyEvent&) override { stop(); return true; }
};
Window* g_demo = nullptr;
}

Window* launchDemo(const char*) {
    for (int i = 0; i < wm::count(); ++i) if (wm::at(i) == g_demo && !g_demo->dead) return g_demo;
    g_demo = new Demo();
    wm::add(g_demo, false);
    return g_demo;
}
}
