// ЫвакОС - Доска: модель без окон. Страницы, штрихи в мировых координатах, ластик,
// который режет штрихи, отмена и повтор. Проверяет test_board на хосте.
#pragma once
#include "../types.h"

namespace yvak::desk::board {
enum Tool : u8 { T_PEN, T_MARKER, T_LINE, T_RECT, T_ELLIPSE, T_ARROW, T_ERASER, T_MOVE, T_LASER };

struct Pt { i32 x, y; };     // мировые координаты в 1/16 точки

constexpr i32 SUB = 16;

// Простой растущий массив: в ядре нет std::vector.
template <class T> struct Vec {
    T* p = nullptr;
    int n = 0, cap = 0;
    Vec() = default;
    Vec(const Vec&) = delete;
    Vec& operator=(const Vec&) = delete;
    ~Vec() { delete[] p; }
    bool push(const T& v) {
        if (n == cap) {
            int nc = cap ? cap * 2 : 16;
            T* np = new T[nc];
            if (!np) return false;
            for (int i = 0; i < n; ++i) np[i] = p[i];
            delete[] p; p = np; cap = nc;
        }
        p[n++] = v;
        return true;
    }
    void clear() { n = 0; }
    T& operator[](int i) { return p[i]; }
    const T& operator[](int i) const { return p[i]; }
};

struct Stroke {
    Tool tool = T_PEN;
    u32 color = 0xFF000000;
    i32 width = 4 * SUB;
    bool alive = true;
    Vec<Pt> pts;
    i32 x0 = 0, y0 = 0, x1 = 0, y1 = 0;      // рамка, для ластика и перерисовки

    void bounds() {
        if (!pts.n) return;
        x0 = x1 = pts[0].x; y0 = y1 = pts[0].y;
        for (int i = 1; i < pts.n; ++i) {
            if (pts[i].x < x0) x0 = pts[i].x;
            if (pts[i].x > x1) x1 = pts[i].x;
            if (pts[i].y < y0) y0 = pts[i].y;
            if (pts[i].y > y1) y1 = pts[i].y;
        }
    }
    bool freehand() const { return tool == T_PEN || tool == T_MARKER; }
};

// Действие для отмены: какие штрихи умерли и какие появились.
struct Action {
    Vec<int> killed, added;
};

constexpr int MAX_UNDO = 200;

class Page {
public:
    Vec<Stroke*> strokes;
    Action* undo[MAX_UNDO] = {};
    int nUndo = 0;
    Action* redo[MAX_UNDO] = {};
    int nRedo = 0;
    // Вид страницы: где камера и масштаб (в процентах).
    i32 viewX = 0, viewY = 0;
    int zoom = 100;

    ~Page() {
        for (int i = 0; i < strokes.n; ++i) delete strokes[i];
        for (int i = 0; i < nUndo; ++i) delete undo[i];
        for (int i = 0; i < nRedo; ++i) delete redo[i];
    }

    // Новый штрих. Отменяется одним действием, когда закончен (commit).
    int begin(Tool t, u32 color, i32 width, Pt at) {
        Stroke* s = new Stroke();
        if (!s) return -1;
        s->tool = t; s->color = color; s->width = width;
        s->pts.push(at);
        if (!s->freehand()) s->pts.push(at);   // у фигур вторая точка - тянущийся угол
        s->bounds();
        if (!strokes.push(s)) { delete s; return -1; }
        return strokes.n - 1;
    }
    // Добавить точку; для фигур - сдвинуть второй угол. Возвращает false, если точка
    // слишком близко к прошлой и не нужна.
    bool extend(int idx, Pt at) {
        if (idx < 0 || idx >= strokes.n) return false;
        Stroke& s = *strokes[idx];
        if (!s.freehand()) { s.pts[1] = at; s.bounds(); return true; }
        Pt last = s.pts[s.pts.n - 1];
        i32 dx = at.x - last.x, dy = at.y - last.y;
        if (dx * dx + dy * dy < SUB * SUB) return false;   // меньше точки
        s.pts.push(at);
        if (at.x < s.x0) s.x0 = at.x;
        if (at.x > s.x1) s.x1 = at.x;
        if (at.y < s.y0) s.y0 = at.y;
        if (at.y > s.y1) s.y1 = at.y;
        return true;
    }
    void commit(int idx) {
        if (idx < 0 || idx >= strokes.n) return;
        Action* a = new Action();
        if (!a) return;
        a->added.push(idx);
        record(a);
    }

    // Ластик кругом радиуса r: точки внутри выкидываются, штрих рвётся на куски.
    // Фигуры стираются целиком, если круг задел их рамку и линию. Возвращает, стёрто ли.
    bool erase(Pt c, i32 r, Action*& acc) {
        bool any = false;
        int count = strokes.n;
        for (int i = 0; i < count; ++i) {
            Stroke& s = *strokes[i];
            if (!s.alive) continue;
            i32 pad = r + s.width / 2;
            if (c.x < s.x0 - pad || c.x > s.x1 + pad || c.y < s.y0 - pad || c.y > s.y1 + pad) continue;
            if (!s.freehand()) {
                if (!shapeHit(s, c, pad)) continue;
                kill(i, acc); any = true;
                continue;
            }
            bool hit = false;
            for (int k = 0; k < s.pts.n && !hit; ++k) hit = near(s.pts[k], c, pad);
            if (!hit) continue;
            kill(i, acc); any = true;
            // Куски вне круга становятся новыми штрихами.
            int start = -1;
            for (int k = 0; k <= s.pts.n; ++k) {
                bool in = k < s.pts.n && near(s.pts[k], c, pad);
                if (k < s.pts.n && !in) { if (start < 0) start = k; continue; }
                if (start >= 0) {
                    Stroke* f = new Stroke();
                    if (f) {
                        f->tool = s.tool; f->color = s.color; f->width = s.width;
                        for (int j = start; j < k; ++j) f->pts.push(s.pts[j]);
                        f->bounds();
                        if (strokes.push(f)) { if (!acc) acc = new Action(); if (acc) acc->added.push(strokes.n - 1); }
                        else delete f;
                    }
                    start = -1;
                }
            }
        }
        return any;
    }
    void finishErase(Action* acc) { if (acc) record(acc); }

    void clearAll() {
        Action* a = nullptr;
        for (int i = 0; i < strokes.n; ++i) if (strokes[i]->alive) kill(i, a);
        if (a) record(a);
    }

    bool canUndo() const { return nUndo > 0; }
    bool canRedo() const { return nRedo > 0; }
    void undoOne() {
        if (!nUndo) return;
        Action* a = undo[--nUndo];
        for (int i = 0; i < a->added.n; ++i) strokes[a->added[i]]->alive = false;
        for (int i = 0; i < a->killed.n; ++i) strokes[a->killed[i]]->alive = true;
        if (nRedo < MAX_UNDO) redo[nRedo++] = a; else delete a;
    }
    void redoOne() {
        if (!nRedo) return;
        Action* a = redo[--nRedo];
        for (int i = 0; i < a->killed.n; ++i) strokes[a->killed[i]]->alive = false;
        for (int i = 0; i < a->added.n; ++i) strokes[a->added[i]]->alive = true;
        pushUndo(a);
    }
    int alive() const { int k = 0; for (int i = 0; i < strokes.n; ++i) k += strokes[i]->alive; return k; }

private:
    static bool near(Pt a, Pt c, i32 r) {
        i64 dx = a.x - c.x, dy = a.y - c.y;
        return dx * dx + dy * dy <= (i64)r * r;
    }
    // Расстояние от точки до отрезка, в квадрате.
    static i64 segDist2(Pt a, Pt b, Pt c) {
        i64 vx = b.x - a.x, vy = b.y - a.y, wx = c.x - a.x, wy = c.y - a.y;
        i64 l2 = vx * vx + vy * vy;
        i64 t = l2 ? (wx * vx + wy * vy) : 0;
        if (t <= 0 || !l2) return wx * wx + wy * wy;
        if (t >= l2) { i64 ex = c.x - b.x, ey = c.y - b.y; return ex * ex + ey * ey; }
        i64 px = a.x + vx * t / l2 - c.x, py = a.y + vy * t / l2 - c.y;
        return px * px + py * py;
    }
    static bool shapeHit(const Stroke& s, Pt c, i32 r) {
        Pt a = s.pts[0], b = s.pts[1];
        i64 rr = (i64)r * r;
        if (s.tool == T_LINE || s.tool == T_ARROW) return segDist2(a, b, c) <= rr;
        Pt p1{ b.x, a.y }, p2{ a.x, b.y };
        if (s.tool == T_RECT)
            return segDist2(a, p1, c) <= rr || segDist2(p1, b, c) <= rr || segDist2(b, p2, c) <= rr || segDist2(p2, a, c) <= rr;
        // Эллипс: попадание в кольцо около контура, по нормированному радиусу.
        i64 cx = ((i64)a.x + b.x) / 2, cy = ((i64)a.y + b.y) / 2;
        i64 rx = (b.x > a.x ? b.x - a.x : a.x - b.x) / 2, ry = (b.y > a.y ? b.y - a.y : a.y - b.y) / 2;
        if (rx < 1) rx = 1;
        if (ry < 1) ry = 1;
        i64 dx = c.x - cx, dy = c.y - cy;
        // (dx/rx)^2 + (dy/ry)^2 около 1, допуск по r относительно меньшего радиуса
        i64 v = dx * dx * 1024 / (rx * rx) + dy * dy * 1024 / (ry * ry);
        i64 mn = rx < ry ? rx : ry;
        i64 tol = 1024 * 2 * r / (mn + 1) + 64;
        return v > 1024 - tol && v < 1024 + tol;
    }
    void kill(int i, Action*& acc) {
        strokes[i]->alive = false;
        if (!acc) acc = new Action();
        if (acc) acc->killed.push(i);
    }
    void pushUndo(Action* a) {
        if (nUndo == MAX_UNDO) { delete undo[0]; for (int i = 1; i < MAX_UNDO; ++i) undo[i - 1] = undo[i]; --nUndo; }
        undo[nUndo++] = a;
    }
    void record(Action* a) {
        pushUndo(a);
        for (int i = 0; i < nRedo; ++i) delete redo[i];
        nRedo = 0;
    }
};
}
