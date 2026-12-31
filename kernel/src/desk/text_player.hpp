// ЫвакОС - музыкальный плеер текстового режима: список треков из папок "Музыка" и с флешек,
// управление и визуализаторы символами, как в проигрывателях под DOS.
#pragma once
#include "text_grid.hpp"
#include "spectrum.hpp"
#include "../ui/wm.hpp"
#include "../fs/ramfs.hpp"

namespace yvak::desk::tgrid {

class TextPlayer {
public:
    void open();                                 // экран показали: начать поиск музыки
    void tick();                                 // каждый проход, и когда экран другой: музыка играет дальше
    void paint(Grid& g, int c, int r, int w, int h);
    bool key(const ui::KeyEvent& e);             // false - клавиша не нужна (Esc: выйти)
    void click(int col, int row, bool dbl);
    void wheel(int dz);
    void forget();                               // вышли из системы: музыка молчит, список чужой
    void playFile(fs::Node* f);                  // открыли из Командира
    const char* keysHint() const;

private:
    enum Look { L_BARS, L_SCOPE, L_FALL, L_FIRE, L_STARS, L_METER, LOOKS };
    static constexpr int MAX_W = 256, MAX_H = 128, STARS = 160;
    struct Star { float x, y, z; };

    int sel_ = 0, top_ = 0, playing_ = -1;
    int look_ = L_BARS;
    bool waiting_ = false, full_ = false, shuffle_ = false;
    int listR_ = 0, listH_ = 0, barR_ = 0, barC_ = 0, barW_ = 0;
    char note_[96] = "";
    u32 seed_ = 0x59564b31;

    Spectrum spec_;
    float loud_ = 0, hold_ = 0;
    int scale_ = 2500;                           // осциллограф: громкость на всю высоту
    u8 heat_[MAX_H][MAX_W] = {};
    u8 fall_[MAX_H][BANDS] = {};
    Star star_[STARS] = {};

    u32 rnd() { seed_ ^= seed_ << 13; seed_ ^= seed_ >> 17; seed_ ^= seed_ << 5; return seed_; }
    void start(int i);
    void step(int dir);
    void seekBy(int ms);
    void volumeBy(int d);
    void advance();                              // следующий кадр визуализатора
    float bandAt(int i, int n) const;
    void paintList(Grid& g, int c, int r, int w, int h);
    void paintDeck(Grid& g, int c, int r, int w);
    void paintLook(Grid& g, int c, int r, int w, int h);
    void bars(int c, int r, int w, int h);
    void scope(int c, int r, int w, int h);
    void waterfall(int c, int r, int w, int h);
    void fire(int c, int r, int w, int h);
    void stars(int c, int r, int w, int h);
    void meter(Grid& g, int c, int r, int w, int h);
};
}
