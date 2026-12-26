// ЫвакОС - область из непересекающихся прямоугольников. Отдельно ради теста без ядра.
#pragma once
#include "core.hpp"

namespace yvak::ui {
template <int CAP>
struct Region {
    Rect rects[CAP];
    int count = 0;

    void clear() { count = 0; }
    void set(const Rect& r) { count = 0; if (!r.empty()) rects[count++] = r; }
    bool push(const Rect& r) {
        if (r.empty()) return true;
        if (count >= CAP) return false;
        rects[count++] = r;
        return true;
    }

    // Вырезает прямоугольник. Если кусков не хватит места, область остаётся как была:
    // для отсечения лишний раз нарисовать не страшно, страшно не дорисовать.
    bool subtract(const Rect& cut) {
        Rect out[CAP];
        int n = 0;
        for (int i = 0; i < count; ++i) {
            const Rect& a = rects[i];
            Rect c = a.intersect(cut);
            Rect pieces[5];
            int m = 0;
            if (c.empty()) {
                pieces[m++] = a;
            } else {
                if (c.y > a.y) pieces[m++] = Rect(a.x, a.y, a.w, c.y - a.y);
                if (c.bottom() < a.bottom()) pieces[m++] = Rect(a.x, c.bottom(), a.w, a.bottom() - c.bottom());
                if (c.x > a.x) pieces[m++] = Rect(a.x, c.y, c.x - a.x, c.h);
                if (c.right() < a.right()) pieces[m++] = Rect(c.right(), c.y, a.right() - c.right(), c.h);
            }
            if (n + m > CAP) return false;
            for (int k = 0; k < m; ++k) out[n++] = pieces[k];
        }
        for (int i = 0; i < n; ++i) rects[i] = out[i];
        count = n;
        return true;
    }

    // Куски этой области внутри clip, в другую область.
    template <int OTHER>
    void intersectInto(Region<OTHER>& out, const Rect& clip) const {
        out.clear();
        for (int i = 0; i < count; ++i) {
            if (!out.push(rects[i].intersect(clip))) {
                out.set(clip);
                return;
            }
        }
    }
};
}
