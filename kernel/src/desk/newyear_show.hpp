// ЫвакОС - новогодний отсчёт: само представление. Чистый код без ядра, тот же файл
// собирается в WebAssembly для телефонов (tools/newyear_web).
//
// За 20 минут до полуночи на экране год 827, каждую секунду он растёт на единицу и в полночь
// становится 2027. Время приходит снаружи, поэтому на всех устройствах кадр один и тот же.
#pragma once
#include "../types.h"

namespace yvak::newyear {
constexpr int YEAR = 2027, LEAD_S = 1200;                  // год и за сколько секунд начинаем
// За 57 секунд проходим первые 19 минут. Дальше и звук, и картинка идут вживую.
constexpr double fastTime(double elapsed) {
    constexpr double split = (LEAD_S - 60) / 20.0;
    return elapsed < split ? elapsed * 20 - LEAD_S : elapsed - split - 60;
}
constexpr int secondsLeft(double left) {
    return (int)left + (left > (int)left);
}
constexpr int MAX_PRIMS = 9000, MAX_SHARP = 900, STARS = 760, SPARKS = 3600, MORPH = 5200, SHELLS = 24;

struct Pack {                                              // newyear.bin
    int dw, dh, dspread, glyphs, em, ascent, tspread;
    struct Logo { int w, h; const u32* px; } logo[2];      // ЫвакОС, Ывак Inc.
    int envN, envHz, kicksN;
    float drop;                                            // секунда трека, на которой полночь
    struct Glyph { u32 cp; float adv; i16 x, y, w, h; u32 off; };
    const u8 *digits, *text, *env;
    const Glyph* glyph;
    const float* kicks;                                    // секунды от полуночи
    bool open(const u8* p, u32 n);
};

struct Target { u32* px; int w, h, stride; };              // 0xAARRGGBB, stride в точках

// Делит работу на куски. Одно ядро - просто цикл.
using Run = void (*)(void (*job)(int piece, void* ctx), void* ctx, int pieces);

class Show {
public:
    // mem - память под кадр, needed() байт. role: 0 - всё сразу, 1 - второй монитор рядом с первым.
    static u32 needed(int w, int h);
    bool begin(const Pack* pack, int w, int h, void* mem, int role, int quality);
    // t - секунды от полуночи, до неё меньше нуля.
    void frame(const Target& out, double t, Run run);
    void setQuality(int q) { quality_ = q; }                // 2 всё, 1 меньше частиц, 0 совсем мало
    int width() const { return w_; }
    int height() const { return h_; }
private:
    enum Kind : u8 { DOT, LINE, RING };
    struct Prim { float x, y, x1, y1, r; u32 c; Kind kind; };
    struct Star { float x, y, z; };
    struct Spark { float x, y, vx, vy, life, max, size; u32 c; u8 kind; };
    struct Grain { float x, y, vx, vy, tx, ty, delay; u32 c, tc; };
    struct Shell { float x, y, vx, vy, fuse; u32 c; u8 style; bool on; };
    struct Digit { int g; float cx, cy, scale, sx, rot; int extrude; float glow; int style; float alpha; };
    static constexpr int CELL = 4;                          // клетка, внутри которой цвет цифры плавный
    struct Label { const char* s; float cx, cy, size; u32 c; float alpha; };
    struct Pic { int which; float cx, cy, scale, alpha; };

    // сцена
    void update(double t, float dt);
    void before(double t, float dt);
    void after(double t, float dt);
    void sky(double t);
    void stars(float dt, float speed, float bright);
    void number(int value, int digits, float cx, float cy, float h, int style, float pop, float alpha, float glow);
    void clock(double left, float cx, float cy, float h, float pop, float alpha);
    void gear(double t, float cx, float cy, float r, float bright);
    void snow(double t, float bright);
    void sparks(float dt);
    void shells(float dt);
    void launch(float x, float y, u32 c, int style);
    void burst(float x, float y, u32 c, int n, float power, int style);
    void gather(int what);                                  // 0 - год, 1 - ЫвакОС, 2 - Ывак Inc.
    void grains(double t, float dt, float pull, float bright);
    void corners(float alpha);
    void prim(Kind k, float x, float y, float x1, float y1, float r, u32 c, bool sharp = false);
    void label(const char* s, float cx, float cy, float size, u32 c, float alpha);
    float env(double t, int band) const;
    float textWidth(const char* s, float size) const;
    float rnd() { seed_ ^= seed_ << 13; seed_ ^= seed_ >> 17; seed_ ^= seed_ << 5; return (float)(seed_ >> 8) * (1.f / 16777216.f); }
    float rnd(float a, float b) { return a + (b - a) * rnd(); }

    // картинка
    static void glowJob(int piece, void* self);
    static void finalJob(int piece, void* self);
    void glowRows(int y0, int y1);
    void finalRows(int y0, int y1);
    void paintPrim(u32* px, int w, int stride, int y0, int y1, const Prim& p, float k) const;
    void paintDigit(int y0, int y1, const Digit& d) const;
    void glowDigit(int y0, int y1, const Digit& d) const;
    void paintLabel(int y0, int y1, const Label& l) const;
    void paintPic(int y0, int y1, const Pic& p) const;

    const Pack* pk_ = nullptr;
    int w_ = 0, h_ = 0, gw_ = 0, gh_ = 0, role_ = 0, quality_ = 2, pieces_ = 1;
    float u_ = 1;                                           // единица размера: меньшая сторона с учётом ширины
    u32 *glow_ = nullptr, *prev_ = nullptr;
    static constexpr int SW = 48, SH = 30;                  // небо, грубая сетка в 8.8
    u16 sky_[(SH + 1) * (SW + 1)][3];
    Target out_{};
    double last_ = 1e9;
    u32 seed_ = 0x59564B31;
    u32 flash_ = 0;                                         // прибавка к кадру
    float zoom_ = 1, turn_ = 0, fade_ = .9f, skyDim_ = 1, shakeX_ = 0, shakeY_ = 0, sweep_ = 0, light_ = 0;
    int beat_ = -1000000, morph_ = -1, second_ = -1000000;
    float grainAge_ = 0;
    char small_[40];
    Prim prim_[MAX_PRIMS], sharp_[MAX_SHARP];
    int prims_ = 0, sharps_ = 0;
    Star star_[STARS];
    Spark spark_[SPARKS];
    int sparkAt_ = 0;
    Grain grain_[MORPH];
    Shell shell_[SHELLS];
    Digit digit_[12];
    int digits_ = 0;
    Label label_[8];
    int labels_ = 0;
    Pic pic_[4];
    int pics_ = 0;
};
}
