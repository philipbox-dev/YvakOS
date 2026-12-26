// ЫвакОС - то, что есть только у Aurora и Zen: свои Пуски, кнопка, гаджеты, перелистывание
// окон и пауза. Рисование рамок и виджетов лежит отдельно, в ui/skin.hpp.
#pragma once
#include "widgets_ext.hpp"
#include "fileutil.hpp"
#include "../ui/skin.hpp"
#include "../ui/locale.hpp"

namespace yvak::desk {
// Кнопка Пуск: у Aurora стеклянный шар, у Zen круг одним мазком.
void paintAeroOrb(Painter& p, Rect r, bool hover, bool open);
void paintZenEnso(Painter& p, Rect r, bool hover, bool open);

// Пуск редакции. search - поле, куда надо поставить фокус.
Form* editionStart(TextField** search);

// Круг дыхания: phase от 0 до 1 за полный цикл (вдох, задержка, выдох).
constexpr int BREATH_MS = 14000;
const char* breathWord(int ms);
void paintBreath(Painter& p, float cx, float cy, float r, int ms);

int gadgetCount();
const ExtWidget* gadgetAt(int i);
enum GadgetKind { GD_GLASS_CLOCK = 140, GD_GAUGES, GD_SLIDES, GD_BREATH, GD_TEA, GD_GARDEN, GD_TREE };

// Win+Tab. Повторный вызов листает дальше, flipCommit открывает выбранное.
bool flipOpen();
void flipStep(int dir);
void flipCommit();
void flipCancel();

// Уменьшенная копия окна с правильными пропорциями; false - окно ещё ничего не нарисовало.
bool windowThumb(const Window* w, Surface& out, int maxW, int maxH);

// Круги на воде от щелчка по столу.
class Ripples {
public:
    void drop(int x, int y);
    bool active() const { return n_ > 0; }
    Rect tick();                                 // что перерисовать
    void paint(Painter& p, const Window& desk);
private:
    static constexpr int MAX = 4, REACH = 150, LIFE_MS = 1500;
    struct Drop { int x, y; u64 t0; };
    Drop d_[MAX];
    int n_ = 0;
    static Rect box(const Drop& d) { return Rect(d.x - REACH, d.y - REACH, REACH * 2, REACH * 2); }
};
}
