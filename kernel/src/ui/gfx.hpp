// ЫвакОС - рисование на поверхностях: сглаженные фигуры, градиенты, текст,

#pragma once
#include "core.hpp"
#include "text.hpp"

namespace yvak::ui {
struct Image;

enum Align {
    AL_LEFT = 0, AL_CENTER = 1, AL_RIGHT = 2,
    AL_TOP = 0, AL_VCENTER = 4, AL_BOTTOM = 8,
    AL_ELLIPSIS = 16,
};

// Рисовальщик принимает логические координаты, а в поверхность пишет настоящие
// пиксели: координаты он умножает на s.scale сам. Так при 200% фигуры и буквы
// считаются в родном разрешении экрана, а программы про масштаб ничего не знают.
class Painter {
public:
    explicit Painter(Surface& s);

    struct State { Rect clip; int ox, oy; u32 alpha; };
    State save() const { return { clip_, ox_, oy_, alpha_ }; }
    void restore(const State& s) { clip_ = s.clip; ox_ = s.ox; oy_ = s.oy; alpha_ = s.alpha; }

    void translate(int dx, int dy) { ox_ += dx * k_; oy_ += dy * k_; }
    // Сколько настоящих пикселей в одной логической точке (1 или 2).
    int pixelScale() const { return k_; }
    void clipRect(Rect r);
    Rect clipLocal() const;
    bool visible(Rect r) const { return clip_.intersects(up(r).offset(ox_, oy_)); }
    void setAlpha(u32 a) { alpha_ = a; }
    Surface& surface() { return s_; }
    // В настоящих пикселях: это для тех, кто пишет в surface() напрямую.
    int originX() const { return ox_; }
    int originY() const { return oy_; }

    void fill(Rect r, Color c);
    void fillRound(Rect r, float radius, Color c);

    void fillRound4(Rect r, float tl, float tr, float br, float bl, Color c);
    void strokeRound(Rect r, float radius, float width, Color c);
    void strokeRound4(Rect r, float tl, float tr, float br, float bl, float width, Color c);
    // Толщина рамок темы: 2 - как нарисовано в коде, 0 - рамок нет совсем.
    // Так смена темы меняет все виджеты разом, их не надо переписывать.
    static void setStrokeScale(int borderPx);
    void gradientV(Rect r, Color top, Color bottom);
    void gradientH(Rect r, Color left, Color right);
    void fillRoundGradientV(Rect r, float radius, Color top, Color bottom);
    void hline(int x, int y, int w, Color c) { fill(Rect(x, y, w, 1), c); }
    void vline(int x, int y, int h, Color c) { fill(Rect(x, y, 1, h), c); }

    void fillCircle(float cx, float cy, float r, Color c);
    void strokeCircle(float cx, float cy, float r, float width, Color c);

    void arc(float cx, float cy, float r, float width, float a0, float a1, Color c);
    void line(float x0, float y0, float x1, float y1, float width, Color c);

    void polygon(const float* xy, int n, Color c);

    void shadow(Rect r, float radius, int blur, Color c, int dy = 0);

    void blit(const Surface& src, int x, int y);
    void blitPart(const Surface& src, Rect srcR, int x, int y);

    void blitScaled(const Surface& src, Rect dst, bool smooth = true);
    // Готовая картинка того же масштаба кладётся с альфой в настоящих пикселях
    // относительно начала координат: для спрайтов, стоящих на полуточке.
    void blitPixels(const Surface& src, int px, int py);
    void blitScaledRound(const Surface& src, Rect dst, float radius);

    void mask(const u8* cov, int w, int h, int stride, int x, int y, Color c);
    void image(const Image* img, int x, int y, Color tint = 0xFFFFFFFF);
    // Картинка в настоящих пикселях с точкой привязки (курсор) в логической точке x, y.
    void imageAtHotspot(const Image* img, int x, int y);

    void icon(const char* name, int size, int x, int y, Color c = 0xFFFFFFFF);

    void iconCentered(const char* name, int size, Rect r, Color c = 0xFFFFFFFF);

    // Наклон для курсива: сдвиг на slant/16 пикселя за строку. Своего начертания в шрифтах нет.
    void setSlant(int slant) { slant_ = slant; }
    int text(int x, int y, const char* s, const Face* f, Color c, int len = -1);
    int textBaseline(int x, int baseline, const char* s, const Face* f, Color c, int len = -1);

    void textIn(Rect r, const char* s, const Face* f, Color c, int align = AL_LEFT | AL_VCENTER, int len = -1);

    int textWrap(Rect r, const char* s, const Face* f, Color c, int lineH = 0, bool draw = true, int len = -1);

private:
    Surface& s_;
    Rect clip_;
    int ox_ = 0, oy_ = 0;
    u32 alpha_ = 255;
    int slant_ = 0;
    int k_ = 1;
    Rect up(Rect r) const { return Rect(r.x * k_, r.y * k_, r.w * k_, r.h * k_); }
    void slantGlyph(const struct Glyph& g, int gx, int gy, int baseline, u32 pc);
    void glyphEnlarged(const struct Glyph& g, int gx, int gy, u32 pc);
    void copyPixels(const Surface& src, Rect sr, int x, int y);
    void maskPixels(const u8* cov, int w, int h, int stride, int x, int y, Color c);

    void span(int x0, int x1, int y, u32 premulColor);
    void plot(int x, int y, u32 premulColor, u32 cov);
    void roundImpl(Rect r, float tl, float tr, float br, float bl, Color c, float strokeW,
                   Color c2, bool grad);
};

int measureWrap(int w, const char* s, const Face* f, int lineH = 0, int len = -1);
// Ширина последней строки после переноса: время в пузыре садится рядом с ней.
int wrapLastLine(int w, const char* s, const Face* f, int len = -1);

int ellipsize(const Face* f, const char* s, int len, int maxW, bool& needEllipsis);
}
