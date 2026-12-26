// ЫвакОС - список подсказок ЫвакIDE под курсором редактора. Клавиши ему отдаёт
// сама IDE (через onKeyHook редактора): фокус остаётся в тексте, печатать дальше можно.
#pragma once
#include "applist.hpp"
#include "ide_complete.hpp"

namespace yvak::desk {
class CompletePopup : public Widget {
public:
    static constexpr int MAX = 12, ROWS = 8, ROW_H = 28;
    ide::Cand items[MAX];
    int n = 0, sel = 0, top = 0;
    int wordStart = 0;      // откуда в тексте начинается заменяемое слово
    Fn<void(int)> onPick;

    CompletePopup() { visible = false; }

    void show(int x, int y, int maxRight, int maxBottom) {
        const Fonts& F = fonts();
        int w = 260;
        for (int i = 0; i < n; ++i) {
            int need = textWidth(F.bodySemi, items[i].name) + textWidth(F.small, items[i].hint ? items[i].hint : "") + 48;
            if (need > w) w = need;
        }
        w = imin(w, 560);
        int h = imin(n, ROWS) * ROW_H + 8;
        if (x + w > maxRight) x = imax(0, maxRight - w);
        if (y + h > maxBottom) y = imax(0, y - h - 30);
        sel = 0; top = 0;
        // Старое место тоже перерисовать: список бывает короче прежнего, и хвост оставался.
        if (visible) invalidate();
        visible = true;
        setRect(Rect(x, y, w, h));
    }
    void hide() { if (visible) { visible = false; invalidate(); } }

    void move(int d) {
        if (!n) return;
        sel = (sel + d + n) % n;
        if (sel < top) top = sel;
        if (sel >= top + ROWS) top = sel - ROWS + 1;
        invalidate();
    }

    void paint(Painter& p) override {
        const Theme& t = theme();
        const Fonts& F = fonts();
        p.fillRound(r.offset(4, 4), RADIUS_S, t.hardShadow);
        p.fillRound(r, RADIUS_S, t.menu);
        p.strokeRound(r, RADIUS_S, 2, t.ink);
        for (int i = top; i < n && i < top + ROWS; ++i) {
            Rect row(r.x + 4, r.y + 4 + (i - top) * ROW_H, r.w - 8, ROW_H);
            bool on = i == sel;
            if (on) p.fillRound(row, RADIUS_S, t.accent);
            Color fg = on ? t.onAccent : t.text;
            p.textIn(Rect(row.x + 10, row.y, row.w - 20, row.h), items[i].name, F.bodySemi, fg, AL_LEFT | AL_VCENTER);
            if (items[i].hint && items[i].hint[0]) {
                int nx = row.x + 16 + textWidth(F.bodySemi, items[i].name);
                p.textIn(Rect(nx, row.y, row.right() - nx - 8, row.h), items[i].hint, F.small,
                         on ? withAlpha(t.onAccent, 200) : t.textDim, AL_LEFT | AL_VCENTER | AL_ELLIPSIS);
            }
        }
    }

    void onMouse(const MouseEvent& e) override {
        if (e.type != MOUSE_DOWN || e.button != BTN_LEFT) return;
        int i = top + (e.y - r.y - 4) / ROW_H;
        if (i >= 0 && i < n && onPick) onPick(i);
    }
};
}
