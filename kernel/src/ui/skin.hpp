// ЫвакОС - скины Aurora и Zen: как рисуются рамка окна, кнопки, поля, списки, панель.
// Устроено как bevel.hpp у Ывак-95: виджет спрашивает theme().skin и отдаёт рисование сюда.
// Цвета берутся из темы, здесь только форма и свет.
#pragma once
#include "gfx.hpp"
#include "theme.hpp"
#include "liquid.hpp"

namespace yvak::ui::skin {
constexpr int AERO_CAP_W = 29, AERO_CLOSE_W = 47, AERO_CAP_H = 20;

struct Caption {
    Rect b[3];              // свернуть, развернуть, закрыть
    int mask = 0, hover = -1, press = -1;
    const char* title = "";
    const char* icon = "";
    bool maximized = false, focused = false;
    int w = 0, h = 0, radius = 0, frame = 0;
};

const liquid::Look& glassLook();
void decor(Painter& p, const Caption& c);
void outline(Painter& p, int w, int h, float radius, bool focused, bool decorated);

struct State { bool hover = false, press = false, focus = false, on = false, enabled = true; };
enum ButtonFace { BF_NORMAL, BF_PRIMARY, BF_DANGER, BF_FLAT };
// Рисует кнопку и возвращает цвет надписи на ней.
Color button(Painter& p, Rect r, ButtonFace face, State s, Color custom = 0);
void field(Painter& p, Rect r, State s);
void check(Painter& p, Rect box, State s);
void toggle(Painter& p, Rect r, State s);
void slider(Painter& p, Rect track, int knobX, State s);
void progress(Painter& p, Rect r, int fill, u64 nowMs);
void scrollThumb(Painter& p, Rect r, bool hot);
// Подложка строки списка или пункта меню. Возвращает цвет текста на ней.
Color row(Painter& p, Rect r, State s);
void segment(Painter& p, Rect whole, Rect cell, bool on);

void bar(Painter& p, int w, int h, float radius);
void barItem(Painter& p, Rect r, bool active, bool running, bool many, bool hover, bool press);
// Значок программы у Zen: галька приглушённого цвета с кремовым рисунком. false - рисовать как обычно.
bool appIcon(Painter& p, const char* name, int size, int x, int y);
void panel(Painter& p, Rect r, float radius);
// Надпись прямо на обоях: у Aurora белая с тенью, у Zen тёмная в светлой дымке.
void haloText(Painter& p, Rect r, const char* s, const Face* f, int align, bool wrap = false, int lineH = 0, int lum = 255);
}
