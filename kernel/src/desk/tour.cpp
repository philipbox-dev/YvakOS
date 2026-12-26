// ЫвакОС - экскурсия первого запуска: шесть шагов по пять секунд. Экран темнеет,
// светлым остаётся то, о чём речь (Пуск, окна на панели, значки в углу, часы,
// значки стола), рядом карточка. Шаг идёт сам, Enter и стрелка - дальше, Esc - хватит.
// После мастера первого запуска экскурсия открывает "Добро пожаловать".
#include "applist.hpp"
#include "../drivers/keyboard.hpp"

namespace yvak::desk {
namespace {
constexpr u64 STEP_MS = 5000, TICK_MS = 40;
constexpr int CARD_W = 440, CARD_H = 196, PAD = 22, GLOW = 8;
constexpr u32 DIM_ALPHA = 165;

enum Spot { SP_START, SP_APPS, SP_TRAY, SP_CLOCK, SP_DESK, SP_NONE };
struct Step { Spot spot; const char* title; const char* text; };
const Step STEPS[] = {
    { SP_START, "Пуск", "Все программы и поиск. Нажмите Win и сразу печатайте: найдутся программы, разделы настроек, файлы и команды." },
    { SP_APPS,  "Открытые окна", "Каждое окно здесь. Щелчок сворачивает и разворачивает, правая кнопка - закрепить или закрыть." },
    { SP_TRAY,  "Значки в углу", "Звук, сеть, батарея, уведомления. Щелчок открывает панель с подробностями и графиками." },
    { SP_CLOCK, "Часы", "Щелчок покажет календарь, события и задачи на день." },
    { SP_NONE,  "Окна с клавиатуры", "Win+стрелки прижимают окно к краю, Alt+Tab переключает окна, Win+D показывает стол, Win+L блокирует." },
    { SP_DESK,  "Стол", "Двойной щелчок по значку открывает программу. Правая кнопка по столу - обои, вид и виджеты." },
};
constexpr int NSTEPS = sizeof(STEPS) / sizeof(STEPS[0]);

class Tour : public Window {
public:
    int step = 0;
    u64 stepStart, t0;
    bool welcomeAfter;
    Rect nextR, skipR;

    explicit Tour(bool welcome) : Window("Экскурсия", wm::screenW(), wm::screenH(), WF_TOPMOST | WF_NOSHADOW | WF_NOTASKBAR | WF_TRANSPARENT | WF_POPUP), welcomeAfter(welcome) {
        frame = wm::primaryArea();
        radius = 0;
        stepStart = t0 = wm::nowMs();
        setTimer(TICK_MS);
    }
    Color background() const override { return rgba(0, 0); }

    void finish() {
        setCfgInt("tour.done", 1);
        if (welcomeAfter) { launch("welcome"); installOfferCheck(); }
        destroy();
    }
    void go(int s) {
        if (s >= NSTEPS) { finish(); return; }
        step = s < 0 ? 0 : s;
        stepStart = wm::nowMs();
        invalidate();
    }
    void onTimer() override {
        if (wm::nowMs() - stepStart >= STEP_MS) go(step + 1);
        else invalidate();
    }

    // Прямоугольник подсветки в координатах окна; пустой - подсветки нет.
    Rect spotRect() const {
        Rect r;
        switch (STEPS[step].spot) {
            case SP_START: if (!taskbarPart(TB_START, r)) return Rect(); break;
            case SP_APPS:  if (!taskbarPart(TB_APPS, r)) return Rect(); break;
            case SP_TRAY:  if (!taskbarPart(TB_TRAY, r)) return Rect(); break;
            case SP_CLOCK: if (!taskbarPart(TB_CLOCK, r)) return Rect(); break;
            case SP_DESK:  r = Rect(frame.x + 8, frame.y + 8, 120, imin(560, frame.h / 2)); break;
            default: return Rect();
        }
        return r.offset(-frame.x, -frame.y).inset(-GLOW);
    }

    // Карточка рядом с подсветкой, но не на ней и не за краем экрана.
    Rect cardRect(Rect s) const {
        int w = imin(CARD_W, frame.w - 32), h = CARD_H;
        if (s.empty()) return Rect((frame.w - w) / 2, (frame.h - h) / 2, w, h);
        int x = iclamp(s.x + s.w / 2 - w / 2, 16, frame.w - w - 16);
        int y = s.y - h - 24;
        if (y < 16) y = s.bottom() + 24;
        if (y + h > frame.h - 16) { y = iclamp(s.y, 16, frame.h - h - 16); x = s.right() + 24 + w < frame.w ? s.right() + 24 : imax(16, s.x - w - 24); }
        return Rect(x, y, w, h);
    }

    void paint(Painter& p) override {
        const Theme& t = theme();
        const Fonts& F = fonts();
        Color dim = withAlpha(rgb(0x0A0C10), DIM_ALPHA);
        Rect all(0, 0, frame.w, frame.h), s = spotRect();
        if (s.empty()) p.fill(all, dim);
        else {
            p.fill(Rect(0, 0, frame.w, s.y), dim);
            p.fill(Rect(0, s.bottom(), frame.w, frame.h - s.bottom()), dim);
            p.fill(Rect(0, s.y, s.x, s.h), dim);
            p.fill(Rect(s.right(), s.y, frame.w - s.right(), s.h), dim);
            // Кольцо дышит, чтобы глаз сразу нашёл место.
            u64 ph = (wm::nowMs() - t0) % 1200;
            int a = 120 + (int)(ph < 600 ? ph : 1200 - ph) * 135 / 600;
            p.strokeRound(s, RADIUS_L, 3, withAlpha(t.accent, (u32)a));
        }
        Rect c = cardRect(s);
        if (t.skin) p.shadow(c, RADIUS_L, 26, rgba(0x000A16, 120), 8);
        else p.fillRound(c.offset(6, 6), RADIUS_L, withAlpha(rgb(0), 90));
        p.fillRound(c, RADIUS_L, t.card);
        p.strokeRound(c, RADIUS_L, t.skin ? 1 : 2, t.ink);
        const Step& st = STEPS[step];
        p.text(c.x + PAD, c.y + PAD, st.title, F.sub, t.text);
        char cnt[16]; int k = 0;
        cnt[k++] = (char)('1' + step); for (const char* q = " из "; *q; ++q) cnt[k++] = *q; cnt[k++] = (char)('0' + NSTEPS); cnt[k] = 0;
        p.textIn(Rect(c.right() - 100 - PAD, c.y + PAD, 100, 24), cnt, F.small, t.textDim, AL_RIGHT | AL_VCENTER);
        p.textWrap(Rect(c.x + PAD, c.y + PAD + 38, c.w - 2 * PAD, 80), st.text, F.body, t.text, 22);
        // Полоска времени шага.
        int el = (int)imin((u64)STEP_MS, wm::nowMs() - stepStart);
        Rect bar(c.x + PAD, c.bottom() - 62, c.w - 2 * PAD, 4);
        p.fillRound(bar, 2, t.hover);
        p.fillRound(Rect(bar.x, bar.y, bar.w * el / (int)STEP_MS, bar.h), 2, t.accent);
        skipR = Rect(c.x + PAD, c.bottom() - 48, 130, 34);
        nextR = Rect(c.right() - PAD - 130, c.bottom() - 48, 130, 34);
        p.textIn(skipR, "Пропустить", F.body, t.textDim, AL_LEFT | AL_VCENTER);
        p.fillRound(nextR, RADIUS_S, t.accent);
        p.textIn(nextR, step + 1 == NSTEPS ? "Готово" : "Дальше", F.bold, t.onAccent, AL_CENTER | AL_VCENTER);
    }

    void onMouse(const MouseEvent& e) override {
        if (e.type != MOUSE_DOWN || e.button != BTN_LEFT) return;
        if (nextR.contains(e.x, e.y)) go(step + 1);
        else if (skipR.contains(e.x, e.y)) finish();
    }
    bool onKey(const KeyEvent& e) override {
        if (!e.down) return true;
        using namespace keyboard;
        if (e.key == K_ESC) finish();
        else if (e.key == K_ENTER || e.key == K_RIGHT || e.key == ' ') go(step + 1);
        else if (e.key == K_LEFT) go(step - 1);
        return true;
    }
};
}

// arg "first": после мастера, в конце откроется "Добро пожаловать".
Window* launchTour(const char* arg) {
    bool first = arg && arg[0] == 'f';
    Tour* w = new Tour(first);
    wm::add(w, true);
    return w;
}
}
