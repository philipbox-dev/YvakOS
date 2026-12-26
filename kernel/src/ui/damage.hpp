// ЫвакОС - что перерисовать в этом кадре. Отдельно ради теста без ядра.
#pragma once
#include "region.hpp"

namespace yvak::ui {
// Было 24 прямоугольника, которые склеивались при любом касании: курсор над длинным окном
// вырастал в полосу через весь экран. Теперь куски не пересекаются и склеиваются, только
// если лишней площади почти нет, поэтому разнесённые мелочи остаются мелочами.
template <int CAP>
struct DamageList {
    Rect rects[CAP];
    int count = 0;

    void clear() { count = 0; }

    i64 area() const {
        i64 sum = 0;
        for (int i = 0; i < count; ++i) sum += (i64)rects[i].w * rects[i].h;
        return sum;
    }

    void add(const Rect& r) {
        if (r.empty()) return;
        if (absorb(r)) return;
        Region<CAP> rest;
        rest.set(r);
        for (int i = 0; i < count && rest.count; ++i) {
            if (!rest.subtract(rects[i])) { squeezeIn(r); return; }
        }
        if (count + rest.count > CAP) { squeezeIn(r); return; }
        for (int i = 0; i < rest.count; ++i) rects[count++] = rest.rects[i];
    }

private:
    static i64 areaOf(const Rect& r) { return (i64)r.w * r.h; }

    // Лишние пиксели стоят дешевле ещё одного прохода по окнам.
    static bool cheapUnion(const Rect& a, const Rect& b) {
        return areaOf(a.unite(b)) <= (areaOf(a) + areaOf(b)) * 9 / 8;
    }

    bool absorb(const Rect& r) {
        for (int i = 0; i < count; ++i) {
            Rect both = rects[i].unite(r);
            if (areaOf(both) == areaOf(rects[i])) return true;
            if (!cheapUnion(rects[i], r)) continue;
            rects[i] = rects[--count];
            add(both);
            return true;
        }
        return false;
    }

    // Места нет: вливаю туда, где прибавится меньше всего, и убираю всё, что накрыл.
    void squeezeIn(const Rect& r) {
        int best = 0;
        i64 bestExtra = -1;
        for (int i = 0; i < count; ++i) {
            i64 extra = areaOf(rects[i].unite(r)) - areaOf(rects[i]);
            if (bestExtra < 0 || extra < bestExtra) { bestExtra = extra; best = i; }
        }
        Rect all = rects[best].unite(r);
        rects[best] = rects[--count];
        for (int i = count - 1; i >= 0; --i) {
            if (!rects[i].intersects(all)) continue;
            all = all.unite(rects[i]);
            rects[i] = rects[--count];
            i = count;
        }
        rects[count++] = all;
    }
};
}
