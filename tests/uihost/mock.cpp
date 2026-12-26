// Проверка графики ui/ на хосте: рисует макет экрана в PPM.
#include <cstdio>
#include "ui/gfx.hpp"
#include "ui/icons.hpp"
#include "ui/theme.hpp"

using namespace yvak;
using namespace yvak::ui;

static void save(const Surface& s, const char* path) {
    FILE* f = fopen(path, "wb");
    fprintf(f, "P6\n%d %d\n255\n", s.w, s.h);
    for (int y = 0; y < s.h; ++y)
        for (int x = 0; x < s.w; ++x) {
            u32 p = s.row(y)[x];
            unsigned char c[3] = { (unsigned char)(p >> 16), (unsigned char)(p >> 8), (unsigned char)p };
            fwrite(c, 1, 3, f);
        }
    fclose(f);
}

int main(int argc, char** argv) {
    if (!fontsInit()) { printf("fonts fail\n"); return 1; }
    if (!icons::init()) { printf("icons fail\n"); return 1; }
    bool dark = argc < 2 || argv[1][0] != 'l';
    setTheme(dark, 0);
    fontsSetup();
    const Theme& t = theme();
    const Fonts& F = fonts();
    Surface s; s.alloc(1280, 800);
    Painter p(s);
    p.gradientV(Rect(0, 0, 1280, 800), rgb(0x141B2E), rgb(0x5A2A3A));
    p.fillCircle(640, 900, 380, rgba(0xE0533F, 120));

    Rect w(80, 60, 760, 520);
    p.shadow(w, RADIUS, 28, t.shadow, 8);
    p.fillRound(w, RADIUS, t.window);
    p.strokeRound(w, RADIUS, 1, t.border);
    p.icon("app-settings", 16, w.x + 14, w.y + 12);
    p.text(w.x + 40, w.y + 10, "Настройки", F.windowTitle, t.text);
    p.icon("minus", 16, w.right() - 130, w.y + 12, t.text);
    p.icon("square", 14, w.right() - 84, w.y + 13, t.text);
    p.icon("x", 16, w.right() - 36, w.y + 12, t.text);
    Rect side(w.x, w.y + TITLE_H, 220, w.h - TITLE_H);
    p.text(side.x + 20, side.y + 8, "Настройки", F.title, t.text);
    const char* items[] = { "Персонализация", "Учётная запись", "Экран", "Звук", "Дата и время", "О системе" };
    const char* ic[] = { "palette", "user", "monitor", "volume-2", "clock", "info" };
    for (int i = 0; i < 6; ++i) {
        Rect r(side.x + 10, side.y + 48 + i * 38, 200, 34);
        if (i == 0) { p.fillRound(r, RADIUS_S, t.selected); p.fillRound(Rect(r.x, r.y + 9, 3, 16), 1.5f, t.accent); }
        p.icon(ic[i], 16, r.x + 14, r.y + 9, t.text);
        p.text(r.x + 42, r.y + 7, items[i], F.body, t.text);
    }
    int cx = side.right() + 24;
    p.text(cx, side.y + 8, "Персонализация", F.header, t.text);
    p.text(cx, side.y + 52, "Выберите обои рабочего стола. Изменения применяются сразу.", F.body, t.textDim);
    for (int i = 0; i < 3; ++i) {
        Rect th(cx + i * 166, side.y + 86, 152, 92);
        p.fillRoundGradientV(th, 6, rgb(i == 1 ? 0x10263F : 0x1C1A33), rgb(i == 1 ? 0x2A6FA0 : 0x8A3A48));
        if (i == 2) p.strokeRound(th.inset(-3), 8, 2, t.accent);
        p.text(th.x, th.bottom() + 6, i == 0 ? "Закат" : i == 1 ? "Синий час" : "Рассвет", F.body, t.text);
    }
    Rect card(cx, side.y + 214, 490, 120);
    p.fillRound(card, RADIUS, t.card);
    p.text(card.x + 16, card.y + 12, "Цвета", F.bodySemi, t.text);
    p.text(card.x + 16, card.y + 40, "Режим", F.body, t.textDim);
    p.text(card.x + 200, card.y + 40, "Тёмный", F.body, t.text);
    p.text(card.x + 16, card.y + 66, "Акцент", F.body, t.textDim);
    for (int i = 0; i < ACCENT_COUNT; ++i) p.fillCircle(card.x + 210 + i * 30, card.y + 76, 10, accentColor(i));
    Rect btn(cx, side.y + 360, 120, 34);
    p.fillRound(btn, RADIUS_S, t.accent);
    p.textIn(btn, "Применить", F.bodyMed, t.onAccent, AL_CENTER | AL_VCENTER);
    Rect btn2(cx + 132, side.y + 360, 120, 34);
    p.fillRound(btn2, RADIUS_S, t.card);
    p.strokeRound(btn2, RADIUS_S, 1, t.border);
    p.textIn(btn2, "Отмена", F.bodyMed, t.text, AL_CENTER | AL_VCENTER);
    p.arc(cx + 330, side.y + 377, 16, 4, 0, 4.2f, t.accent);
    p.line(cx + 380, side.y + 360, cx + 440, side.y + 394, 2, t.text);

    Rect cw(880, 60, 340, 520);
    p.shadow(cw, RADIUS, 28, t.shadow, 8);
    p.fillRound(cw, RADIUS, t.window);
    p.icon("app-calc", 16, cw.x + 14, cw.y + 12);
    p.text(cw.x + 40, cw.y + 10, "Калькулятор", F.windowTitle, t.text);
    p.textIn(Rect(cw.x + 16, cw.y + 60, cw.w - 32, 70), "1 234,5", F.display, t.text, AL_RIGHT | AL_VCENTER);
    const char* keys[] = { "%","CE","C","⌫","1/x","x²","√x","÷","7","8","9","×","4","5","6","−","1","2","3","+","±","0",",","=" };
    for (int i = 0; i < 24; ++i) {
        int col = i % 4, row = i / 4;
        Rect k(cw.x + 8 + col * 81, cw.y + 150 + row * 60, 77, 56);
        bool eqk = i == 23;
        p.fillRound(k, RADIUS_S, eqk ? t.accent : (col == 3 || row < 2 ? t.card : mix(t.card, rgb(0xFFFFFF), dark ? 10 : 0)));
        p.textIn(k, keys[i], F.sub, eqk ? t.onAccent : t.text, AL_CENTER | AL_VCENTER);
    }

    Rect tb(0, 800 - TASKBAR_H, 1280, TASKBAR_H);
    p.fill(tb, t.taskbar);
    p.hline(0, tb.y, 1280, t.divider);
    const char* apps[] = { "app-welcome", "app-files", "app-terminal", "app-notepad", "app-tasks", "app-calc", "app-settings" };
    for (int i = 0; i < 7; ++i) {
        Rect r(1280 / 2 - 7 * 22 + i * 44, tb.y + 4, 40, 40);
        if (i == 6) p.fillRound(r, 6, t.hover);
        p.icon(apps[i], 24, r.x + 8, r.y + 8);
        if (i >= 5) p.fillRound(Rect(r.x + 14 + (i == 6 ? -2 : 2), r.bottom() - 4, i == 6 ? 16 : 8, 3), 1.5f, i == 6 ? t.accent : t.textFaint);
    }
    p.textIn(Rect(1280 - 120, tb.y, 100, 24), "14:37", F.small, t.text, AL_RIGHT | AL_BOTTOM);
    p.textIn(Rect(1280 - 120, tb.y + 24, 100, 20), "23.10.2026", F.caption, t.textDim, AL_RIGHT | AL_TOP);
    p.textIn(Rect(1280 - 200, tb.y, 60, TASKBAR_H), "RU", F.small, t.text, AL_CENTER | AL_VCENTER);
    save(s, argc > 2 ? argv[2] : "mock.ppm");
    return 0;
}
