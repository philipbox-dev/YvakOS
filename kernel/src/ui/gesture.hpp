// ЫвакОС - жесты двумя пальцами для сенсорной панели: прокрутка и щипок (масштаб).
// Только арифметика над касаниями, окон нет: проверяет test_gesture на хосте.
//
// Что за жест, решается один раз по первому заметному движению и держится, пока пальцы
// на экране: иначе при прокрутке пальцы чуть расходятся, и страница начинает дёргаться
// масштабом. Так же делают Android и libinput.
#pragma once
#include "../types.h"

namespace yvak::gesture {

struct Action {
    enum Kind { NONE, CANCEL_TAP, SCROLL, ZOOM } kind = NONE;
    int steps = 0;      // SCROLL: >0 - содержимое едет вниз за пальцами (колесо вверх); ZOOM: >0 крупнее
    int x = 0, y = 0;   // где: середина между пальцами, в точках экрана
};

class Tracker {
public:
    static constexpr int MAX = 10;
    // Шаг прокрутки и порог щипка задаются под экран (на 4K пальцы проходят больше точек).
    int scrollStep = 40;     // точек на один щелчок колеса
    int decide = 18;         // сдвиг или изменение расстояния до выбора жеста
    int pinchStep = 12;      // изменение расстояния в процентах на один шаг масштаба

    // Касание пальца (key - устройство и номер касания). Возвращает, что сделать.
    // Действий за одно касание может быть несколько: смотрите out[0..n).
    int feed(int key, bool down, int x, int y, Action* out, int cap) {
        int n = 0;
        int i = find(key);
        if (down) {
            if (i < 0) { i = freeSlot(); if (i < 0) return 0; c_[i] = { true, key, x, y }; }
            else { c_[i].x = x; c_[i].y = y; }
        } else if (i >= 0) {
            c_[i].used = false;
        }
        int cnt = active();
        if (cnt >= 2 && !on_) {
            on_ = true; mode_ = M_UNKNOWN;
            centroid(cx0_, cy0_); dist0_ = dist(); lastD_ = dist0_;
            accY_ = 0;
            if (n < cap) out[n++] = Action{ Action::CANCEL_TAP, 0, cx0_, cy0_ };
            return n;
        }
        if (cnt < 2) {
            // Палец убрали: жест закончен, пока не уберут все - не начинаем снова.
            if (cnt == 0) on_ = false;
            return n;
        }
        int cx, cy; centroid(cx, cy);
        int d = dist();
        if (mode_ == M_UNKNOWN) {
            int moved = iabs(cy - cy0_) > iabs(cx - cx0_) ? iabs(cy - cy0_) : iabs(cx - cx0_);
            int spread = iabs(d - dist0_);
            // Отсчёт от начала касания: путь до распознавания жеста не теряется.
            if (spread >= decide && spread > moved) { mode_ = M_PINCH; lastD_ = dist0_; }
            else if (moved >= decide) { mode_ = M_SCROLL; lastCy_ = cy0_; }
            else return n;
        }
        if (mode_ == M_SCROLL) {
            accY_ += cy - lastCy_;
            lastCy_ = cy;
            int steps = 0;
            while (accY_ >= scrollStep) { accY_ -= scrollStep; ++steps; }
            while (accY_ <= -scrollStep) { accY_ += scrollStep; --steps; }
            if (steps && n < cap) out[n++] = Action{ Action::SCROLL, steps, cx, cy };
        } else if (mode_ == M_PINCH) {
            int steps = 0;
            // Шаг масштаба - на каждые pinchStep процентов к последнему шагу.
            while (lastD_ > 0 && d * 100 >= lastD_ * (100 + pinchStep)) { lastD_ = lastD_ * (100 + pinchStep) / 100; ++steps; }
            while (lastD_ > 0 && d * (100 + pinchStep) <= lastD_ * 100) { lastD_ = lastD_ * 100 / (100 + pinchStep); --steps; }
            if (steps && n < cap) out[n++] = Action{ Action::ZOOM, steps, cx, cy };
        }
        return n;
    }

    bool inGesture() const { return on_; }
    int fingers() const { return active(); }
    void reset() { for (auto& c : c_) c.used = false; on_ = false; }

private:
    struct C { bool used; int key, x, y; };
    C c_[MAX] = {};
    bool on_ = false;
    enum { M_UNKNOWN, M_SCROLL, M_PINCH } mode_ = M_UNKNOWN;
    int cx0_ = 0, cy0_ = 0, dist0_ = 0, lastD_ = 0, lastCy_ = 0, accY_ = 0;

    static int iabs(int v) { return v < 0 ? -v : v; }
    int find(int key) const { for (int i = 0; i < MAX; ++i) if (c_[i].used && c_[i].key == key) return i; return -1; }
    int freeSlot() const { for (int i = 0; i < MAX; ++i) if (!c_[i].used) return i; return -1; }
    int active() const { int n = 0; for (const C& c : c_) n += c.used; return n; }
    // Два первых пальца: третий на жест не влияет (ладонь, случайное касание).
    void two(const C*& a, const C*& b) const {
        a = b = nullptr;
        for (const C& c : c_) if (c.used) { if (!a) a = &c; else if (!b) { b = &c; break; } }
    }
    void centroid(int& x, int& y) const {
        const C *a, *b; two(a, b);
        if (!a || !b) { x = y = 0; return; }
        x = (a->x + b->x) / 2; y = (a->y + b->y) / 2;
    }
    int dist() const {
        const C *a, *b; two(a, b);
        if (!a || !b) return 0;
        // Целый корень: для порогов в процентах точности хватает.
        u64 dx = (u64)iabs(a->x - b->x), dy = (u64)iabs(a->y - b->y);
        u64 v = dx * dx + dy * dy, r = 0, bit = 1ull << 40;
        while (bit > v) bit >>= 2;
        while (bit) { if (v >= r + bit) { v -= r + bit; r = (r >> 1) + bit; } else r >>= 1; bit >>= 2; }
        return (int)r;
    }
};
}
