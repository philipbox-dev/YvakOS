// ЫвакОС - зима на рабочем столе: снег, сугробы на окнах, гирлянды, снежки, кот и салют.
// Физика лежит в winter_sim.hpp, тут рисование и связь с окнами.
//
// Почему не тормозит: снежинка не портит кадр целиком. Каждый кадр отсюда приходит список
// мелких прямоугольников (где было, где стало), композитор восстанавливает только их, а
// под окнами, где снега не видно, не делает ничего. Если на снег всё равно уходит слишком
// много времени процессора, снежинок становится меньше само собой.
#pragma once
#include "gfx.hpp"

namespace yvak::ui::winter {
enum Garland { GAR_NONE, GAR_TOP, GAR_PANEL, GAR_WINDOW, GAR_ALL };
enum FlakeLook { LOOK_MIXED, LOOK_FLUFF, LOOK_CRYSTAL };

struct Config {
    bool on = false;
    int density = 45;           // проценты
    int look = LOOK_MIXED;
    int wind = 1;               // winter_sim.hpp: Wind
    bool drifts = true;
    int depth = 1;              // 0 тонкий слой, 1 сугробы, 2 по колено
    bool snowballs = true;
    int garland = GAR_TOP;
    int palette = 0, mode = 0;  // winter_sim.hpp: LedPalette, LedMode
    int speed = 50;             // проценты
    bool dance = true;          // гирлянда отзывается на звук и на окна
    bool cat = true;
};
void configure(const Config& c);
const Config& config();

// Для оконного менеджера. tick двигает мир, true - кадр нужен.
bool tick(u64 now);
bool active();
// Что поменялось с прошлого кадра. Прямоугольники живут до следующего вызова.
int  collect(const Rect*& out);
void paintFixed(Painter& p, Rect area);         // лежит: сугробы и гирлянды
void paintFlying(Painter& p);                   // летит: снег, снежки, кот, салют
void frameCost(u64 tscSnow, u64 tscNow);        // сколько тактов ушло на снег в этом кадре

// Громкость играющей музыки или видео, 0..1: гирлянда мигает и подпрыгивает в такт.
void setLevelHook(float (*level)());

bool throwBall(int x, int y);
void callCat();
// Салют на ms миллисекунд, буквы text складываются из искр.
void fireworks(u32 ms, const char* text);
bool celebrating();
void setSoundHook(void (*hook)(int what));      // 0 - салют, 1 - снежок
int  quality();                                 // проценты от заказанного снега
}
