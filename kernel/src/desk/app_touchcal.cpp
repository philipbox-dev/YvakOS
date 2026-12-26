// ЫвакОС - калибровка сенсорного экрана по четырём точкам. Касания читаются сырыми
// (touch::pollContact), поэтому старая калибровка не мешает новой. По точкам видно,
// перепутаны ли оси (рамка повёрнута), а прямая через две точки на ось сама учитывает
// отражение. Результат: touch.swap, touch.cal и touch.cal.x10/x90/y10/y90.
#include "applist.hpp"
#include "settings_pages.hpp"
#include "../drivers/touch.hpp"
#include "../drivers/keyboard.hpp"

namespace yvak::desk {
namespace {
using namespace yvak::ui;

struct Raw { i32 x, y; };

class TouchCal : public Window {
public:
    int step = 0;               // 0..3 мишени, 4 проверка
    Raw pts[4] = {};
    bool holding = false;
    u32 holdKey = 0;
    i64 sx = 0, sy = 0; int sn = 0;
    int probeX = -1, probeY = -1;
    char msg[120] = "";
    bool saved = false;

    TouchCal() : Window("Калибровка сенсора", 1000, 700, WF_NORMAL) {
        setIcon("mouse-pointer-2");
        touch::wantContacts();
        touch::Contact junk;
        while (touch::pollContact(junk)) {}
        wm::setTouchGrab(this);
        setTimer(10);
    }
    ~TouchCal() override {
        if (wm::touchGrab() == this) wm::setTouchGrab(nullptr);
        if (!saved) applyLookSettings();       // вышли без "Готово": прежняя калибровка
    }

    // Мишень в экранных координатах: 10% и 90% экрана.
    void target(int i, int& x, int& y) {
        int W = wm::screenW(), H = wm::screenH();
        bool right = i == 1 || i == 2, bottom = i == 2 || i == 3;
        x = right ? W * 9 / 10 : W / 10;
        y = bottom ? H * 9 / 10 : H / 10;
    }

    void paint(Painter& p) override {
        const Fonts& F = fonts();
        int W = clientW(), H = clientH();
        Rect cr = clientRect();
        p.fill(Rect(0, 0, W, H), 0xFFFBF7EE);
        if (step < 4) {
            int tx, ty;
            target(step, tx, ty);
            tx -= cr.x; ty -= cr.y;
            p.fill(Rect(tx - 30, ty - 1, 60, 3), 0xFF1A1E29);
            p.fill(Rect(tx - 1, ty - 30, 3, 60), 0xFF1A1E29);
            p.strokeCircle((float)tx, (float)ty, 18, 3, holding ? 0xFF2F8A4E : 0xFFE04A33);
            char t[96];
            const char* s = "Коснитесь центра крестика и отпустите. Точка ";
            int k = 0; while (s[k]) { t[k] = s[k]; ++k; }
            t[k++] = (char)('1' + step);
            for (const char* e = " из 4"; *e; ++e) t[k++] = *e;
            t[k] = 0;
            p.textIn(Rect(0, H / 2 - 40, W, 30), t, F.sub, 0xFF1A1E29, AL_CENTER | AL_VCENTER);
            p.textIn(Rect(0, H / 2, W, 24), "Лучше стилусом или кончиком пальца. Esc - выйти без изменений", F.small, 0xFF5E6475, AL_CENTER | AL_VCENTER);
        } else {
            p.textIn(Rect(0, 40, W, 30), "Проверка: касайтесь экрана, точка должна быть под пальцем", F.sub, 0xFF1A1E29, AL_CENTER | AL_VCENTER);
            if (msg[0]) p.textIn(Rect(0, 76, W, 24), msg, F.small, 0xFF5E6475, AL_CENTER | AL_VCENTER);
            if (probeX >= 0) {
                p.fillCircle((float)probeX, (float)probeY, 10, 0xFFE04A33);
                p.fill(Rect(probeX - 40, probeY, 80, 1), 0xFFE04A33);
                p.fill(Rect(probeX, probeY - 40, 1, 80), 0xFFE04A33);
            }
            for (int i = 0; i < 3; ++i) {
                Rect b = btn(i);
                p.fillRound(b, 10, i == 0 ? 0xFFE04A33 : 0xFFEDE8DC);
                static const char* L[3] = { "Готово", "Заново", "Сбросить" };
                p.textIn(b, L[i], F.bodySemi, i == 0 ? 0xFFFFFFFF : 0xFF1A1E29, AL_CENTER | AL_VCENTER);
            }
        }
    }

    Rect btn(int i) { int W = clientW(), H = clientH(); return Rect(W / 2 - 330 + i * 230, H - 110, 200, 64); }

    void finishPoints() {
        // Оси перепутаны, если от левой мишени к правой сильнее меняется сырой Y.
        i32 dxx = iabs(pts[1].x - pts[0].x) + iabs(pts[2].x - pts[3].x);
        i32 dxy = iabs(pts[1].y - pts[0].y) + iabs(pts[2].y - pts[3].y);
        bool swap = dxy > dxx;
        Raw q[4];
        for (int i = 0; i < 4; ++i) q[i] = swap ? Raw{ pts[i].y, pts[i].x } : pts[i];
        i32 x10 = (q[0].x + q[3].x) / 2, x90 = (q[1].x + q[2].x) / 2;
        i32 y10 = (q[0].y + q[1].y) / 2, y90 = (q[2].y + q[3].y) / 2;
        if (iabs(x90 - x10) < 2000 || iabs(y90 - y10) < 2000) {
            const char* s = "Точки слишком близко друг к другу. Попробуем ещё раз.";
            int k = 0; while (s[k] && k < 119) { msg[k] = s[k]; ++k; } msg[k] = 0;
            step = 0; invalidate();
            return;
        }
        setCfgInt("touch.swap", swap ? 1 : 0);
        setCfgInt("touch.invX", 0); setCfgInt("touch.invY", 0);
        setCfgInt("touch.cal", 1);
        setCfgInt("touch.cal.x10", x10); setCfgInt("touch.cal.x90", x90);
        setCfgInt("touch.cal.y10", y10); setCfgInt("touch.cal.y90", y90);
        touch::setTransform(swap, false, false);
        touch::setCalibration(true, (u16)x10, (u16)x90, (u16)y10, (u16)y90);
        const char* s = swap ? "Оси рамки были перепутаны, это учтено." : "";
        int k = 0; while (s[k] && k < 119) { msg[k] = s[k]; ++k; } msg[k] = 0;
        step = 4;
        invalidate();
    }

    void reset() {
        setCfgInt("touch.cal", 0);
        setCfgInt("touch.swap", 0); setCfgInt("touch.invX", 0); setCfgInt("touch.invY", 0);
        applyLookSettings();
        const char* s = "Калибровка сброшена: касания как их отдаёт рамка.";
        int k = 0; while (s[k] && k < 119) { msg[k] = s[k]; ++k; } msg[k] = 0;
        saved = true;
        invalidate();
    }

    void restart() {
        // Пока снова ставим точки, касания идут сырыми: прежняя поправка выключена.
        touch::setCalibration(false, 0, 0, 0, 0);
        touch::setTransform(false, false, false);
        step = 0; msg[0] = 0; probeX = -1; holding = false;
        invalidate();
    }

    void press(int cx, int cy) {
        for (int i = 0; i < 3; ++i) if (btn(i).contains(cx, cy)) {
            if (i == 0) { saved = true; close(); }
            else if (i == 1) restart();
            else reset();
            return;
        }
    }

    void onTimer() override {
        touch::Contact c;
        while (touch::pollContact(c)) {
            u32 key = ((u32)c.dev << 8) | c.id;
            if (step < 4) {
                if (c.down) {
                    if (!holding) { holding = true; holdKey = key; sx = sy = 0; sn = 0; invalidate(); }
                    if (key != holdKey) continue;
                    // Копим последние положения: палец под конец касания стоит точнее.
                    sx += c.x; sy += c.y; ++sn;
                    if (sn > 16) { sx = sx * 15 / 16; sy = sy * 15 / 16; sn = 15; }
                } else if (holding && key == holdKey) {
                    holding = false;
                    if (sn) { pts[step] = Raw{ (i32)(sx / sn), (i32)(sy / sn) }; ++step; }
                    if (step == 4) finishPoints();
                    invalidate();
                }
            } else {
                u16 x = c.x, y = c.y;
                touch::apply(x, y);
                Rect cr = clientRect();
                int px = (int)((i64)x * (wm::screenW() - 1) / 65535) - cr.x;
                int py = (int)((i64)y * (wm::screenH() - 1) / 65535) - cr.y;
                if (c.down) { probeX = px; probeY = py; }
                else press(px, py);
                invalidate();
            }
        }
    }

    // Мышью тоже можно (для проверки без сенсора): её точки считаются "сырыми" как есть.
    void onMouse(const MouseEvent& e) override {
        if (e.type != MOUSE_UP || e.button != BTN_LEFT) return;
        Rect cr = clientRect();
        if (step < 4) {
            i32 rx = (i32)((i64)(e.x + cr.x) * 65535 / (wm::screenW() - 1));
            i32 ry = (i32)((i64)(e.y + cr.y) * 65535 / (wm::screenH() - 1));
            pts[step++] = Raw{ rx, ry };
            if (step == 4) finishPoints();
            invalidate();
        } else press(e.x, e.y);
    }

    bool onKey(const KeyEvent& e) override {
        if (e.down && e.key == keyboard::K_ESC) { close(); return true; }
        return false;
    }
};
}

Window* launchTouchCal(const char*) {
    TouchCal* w = new TouchCal();
    w->centerOn(nullptr);
    wm::add(w, true);
    wm::toggleMaximize(w);
    w->restart();
    return w;
}
}
