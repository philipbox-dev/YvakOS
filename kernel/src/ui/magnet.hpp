// ЫвакОС - магниты окон, как в KWin: край окна встаёт в паз к краю экрана или соседа.
// Отдельно ради теста без ядра.
#pragma once
#include "core.hpp"

namespace yvak::ui {
constexpr int MAGNET_REACH = 12;

// Ближайшая цель в пределах досягаемости, иначе значение как было.
struct MagnetPick {
    int best, gap;
    explicit MagnetPick(int value) : best(value), gap(MAGNET_REACH + 1), value_(value) {}
    void offer(int target) {
        int d = target > value_ ? target - value_ : value_ - target;
        if (d < gap) { gap = d; best = target; }
    }
private:
    int value_;
};
// Неодимовые магниты больно дорогие
inline bool spansOverlap(int a0, int a1, int b0, int b1) { return a0 <= b1 && b0 <= a1; }

// Перетаскивание: двигается всё окно, поэтому в паз встаёт ближний из двух краёв.
inline Rect magnetMove(Rect r, const Rect& area, const Rect* others, int count) {
    MagnetPick x(r.x), y(r.y);
    x.offer(area.x); x.offer(area.right() - r.w);
    y.offer(area.y); y.offer(area.bottom() - r.h);
    for (int i = 0; i < count; ++i) {
        const Rect& o = others[i];
        if (spansOverlap(r.y, r.bottom(), o.y, o.bottom())) {
            x.offer(o.right()); x.offer(o.x - r.w);     // вплотную к соседу
            x.offer(o.x); x.offer(o.right() - r.w);     // вровень с ним
        }
        if (spansOverlap(r.x, r.right(), o.x, o.right())) {
            y.offer(o.bottom()); y.offer(o.y - r.h);
            y.offer(o.y); y.offer(o.bottom() - r.h);
        }
    }
    r.x = x.best;
    r.y = y.best;
    return r;
}

// Растягивание: едет один край, второй стоит на месте.
inline int magnetEdgeX(int value, const Rect& r, const Rect& area, const Rect* others, int count) {
    MagnetPick x(value);
    x.offer(area.x); x.offer(area.right());
    for (int i = 0; i < count; ++i)
        if (spansOverlap(r.y, r.bottom(), others[i].y, others[i].bottom())) { x.offer(others[i].x); x.offer(others[i].right()); }
    return x.best;
}

inline int magnetEdgeY(int value, const Rect& r, const Rect& area, const Rect* others, int count) {
    MagnetPick y(value);
    y.offer(area.y); y.offer(area.bottom());
    for (int i = 0; i < count; ++i)
        if (spansOverlap(r.x, r.right(), others[i].x, others[i].right())) { y.offer(others[i].y); y.offer(others[i].bottom()); }
    return y.best;
}
}
