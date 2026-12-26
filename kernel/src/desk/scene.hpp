// ЫвакОС - живая сцена из фигур: фон экрана входа и, если включён, рабочего
// стола. Фигуры плавают сами и разбегаются от курсора.
#pragma once
#include "desk.hpp"

namespace yvak::desk {

class Scene {
public:
    enum Kind { BLOCK, DISC, RING, SQUARE, TRI, PLUS, WAVE, DOT };
    struct Shape { int kind; float bx, by, ax, ay, sp, ph, size, rot; yvak::u32 color; yvak::ui::Rect last; int key[4]; bool drawn;
                   yvak::ui::Surface spr; float sprDx, sprDy; };
    static constexpr int N = 11;
    Shape sh[N];
    int n = 0;
    yvak::ui::Surface base;
    int W = 0, H = 0;
    bool dark = false;
    float u = 1;
    yvak::u64 t0 = 0;
    // Курсор отталкивает фигуры: сила падает с расстоянием, при push = 0
    // сцена ведёт себя как раньше.
    float push = 0, cx = -9999, cy = -9999;
    yvak::u32 INK = 0x161B26, BG = 0xEFE6D3, RED = 0xE04A33, NAVY = 0x24334D, GOLD = 0xF2B229,
        BLUE = 0x3D6FE0, TEAL = 0x22AFC4, PAPER = 0xFBF7EE;

    void add(int kind, float bx, float by, float ax, float ay, float sp, float ph, float size, yvak::u32 color, float rot = 0);
    void build(int w, int h);
    ~Scene();
    float now() const;
    float frameT = 0;
    float time() const { return frameT; }
    void setCursor(int x, int y, float strength) { cx = (float)x; cy = (float)y; push = strength; }
    void place(const Shape& s, float t, float& x, float& y, float& ang, float& k) const;
    static constexpr float STEPS = 2.0f;   // шагов на логическую точку: на 4K это один пиксель
    static constexpr float WAVE_AMP = 34.0f, WAVE_SPEED = 2.2f;
    float edgeReach(const Shape& s) const;
    void quantize(const Shape& s, float x, float y, float ang, float k, int q[4]) const;
    yvak::ui::Rect bounds(const Shape& s, float t) const;
    void poly(yvak::ui::Painter& p, const float* xy, int cnt, float cx, float cy, float bw, float shOff, yvak::ui::Color fill);
    void drawShape(yvak::ui::Painter& p, Shape& s, float t);
    void drawAt(yvak::ui::Painter& p, const Shape& s, float x, float y, float ang, float k);
    // Фигуры, которые не вращаются, рисуются один раз в картинку и дальше только
    // переносятся. Сглаженный круг в три слоя на 4K стоил кадру экрана входа 37 мс.
    static bool sprited(const Shape& s) { return s.kind == BLOCK || s.kind == DISC || s.kind == DOT || s.kind == RING; }
    bool makeSprite(Shape& s, int scale, float x, float y);
    void dropSprites();
    bool makeBase(int scale);
    void paint(yvak::ui::Painter& p);

    // Состояние фигуры, округлённое до полуточки: пока оно то же, кадр с ней не нужен.
    // Раньше каждая фигура перерисовывалась 30 раз в секунду целиком, даже сдвинувшись
    // на десятую долю точки, и на 4K экран входа захлёбывался.
    void stateKey(const Shape& s, float t, int key[4]) const;

    template <class F> void animate(F inval) {
        frameT = now();
        float t = frameT;
        for (int i = 0; i < n; ++i) {
            int key[4];
            stateKey(sh[i], t, key);
            if (sh[i].drawn && key[0] == sh[i].key[0] && key[1] == sh[i].key[1] && key[2] == sh[i].key[2] && key[3] == sh[i].key[3]) continue;
            yvak::ui::Rect b = bounds(sh[i], t);
            inval(sh[i].last.empty() ? b : sh[i].last.unite(b));
            sh[i].last = b;
            for (int k = 0; k < 4; ++k) sh[i].key[k] = key[k];
            sh[i].drawn = true;
        }
    }
};

// Живой фон рабочего стола.
bool liveWallpaper();
void setLiveWallpaper(bool on);
void liveWallpaperTick();
}
