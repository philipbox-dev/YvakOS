// ЫвакОС - движок заставок загрузки.
//
// Кадры рисует прерывание таймера: загрузка синхронная, и между стадиями никто другой
// экран не обновит. Поэтому здесь только целые числа (-mgeneral-regs-only, см.
// gearframe.hpp), а всё красивое и медленное (фон, спрайты, порядок штрихов) заранее
// готовит ui/bootscene.cpp.
//
// Кадр режется на полосы: за один тик рисуется столько, сколько влезает в отведённую
// долю тика. На 4K целый кадр сияния занял бы 10 мс, и часы ядра теряли бы тики.
#pragma once
#include "../types.h"

namespace yvak::bootanim {
struct Sprite { const u32* px = nullptr; int w = 0, h = 0, stride = 0; };   // цвет умножен на альфу
struct Box { int x0 = 0, y0 = 0, x1 = 0, y1 = 0; };

constexpr u32 TURN = 65536;          // полный оборот
constexpr int FULL = 65536;          // загрузка на 100%
constexpr int STEPS = 1024;          // на столько долей поделены штрихи и путь пера

// Вращающийся спрайт. Скорость в долях оборота за секунду, плюс - против часовой.
struct Rotor {
    Sprite s;
    int cx = 0, cy = 0, radius = 0;
    int axisX = 0, axisY = 0;        // ось внутри картинки, 16.16
    int speed = 0;
    u32 phase = 0;
    int clipLeft = -100000;          // левее этого столбца не рисуется
    int travel = 0;                  // сколько пикселей проезжает вправо за всю загрузку
    int turnPerPx = 0;               // и сколько при этом поворачивается, 24.8
    int stepMs = 0;                  // крутится рывками раз в столько мс, 0 - плавно
};

// Точка штриха. Точки лежат в порядке появления, готовые навсегда уходят в фон.
struct Ink { u32 at; u32 color; };

constexpr int AURORA_COLS = 128;
struct Aurora { Box box; int bands = 3; };

constexpr int FLAP_COLS = 26, FLAP_ROWS = 5;
struct Flaps {
    Sprite glyphs;                   // пластинки столбиком, по одной на знак
    int count = 0, cw = 0, ch = 0, gapX = 0, gapY = 0, x = 0, y = 0;
    u8 now[FLAP_ROWS][FLAP_COLS] = {}, want[FLAP_ROWS][FLAP_COLS] = {};
    u8 phase[FLAP_ROWS][FLAP_COLS] = {};
};

struct Eye {                         // зелёный "глаз" настройки приёмника
    Sprite lit, dark;
    const u8* angle = nullptr;       // 0 у середины тени, 255 напротив
    int x = 0, y = 0;
};

struct Lamps { int x = 0, y = 0, cols = 0, rows = 0, stepX = 0, stepY = 0; Sprite on[3]; };

constexpr int MAX_PULSES = 24;
struct Pulse { int x0, y0, x1, y1, period, delay, from; };   // from: с какой доли загрузки бежит
struct Pulses { Sprite s; int n = 0; Pulse p[MAX_PULSES] = {}; };

constexpr int MAX_ROTORS = 8;
struct Scene {
    u32* dst = nullptr;   int dstStride = 0;      // задний буфер
    u32* under = nullptr; int underStride = 0;    // фон размером с экран
    int w = 0, h = 0;

    Rotor rot[MAX_ROTORS]; int nrot = 0;

    const Ink* ink = nullptr;
    const u32* inkAt = nullptr;                   // STEPS + 1 границ в списке точек
    // Кто рисует штрихи: мел, черепашка, самолётик. Место на каждой доле загрузки.
    Sprite head;
    const int *headX = nullptr, *headY = nullptr;
    const u16* headTurn = nullptr;                // нет - спрайт не поворачивается
    int headHotX = 0, headHotY = 0;               // какая точка спрайта стоит на пути

    Aurora aurora;  bool hasAurora = false;
    Flaps flaps;    bool hasFlaps = false;
    Eye eye;        bool hasEye = false;
    Lamps lamps;    bool hasLamps = false;
    Pulses pulses;  bool hasPulses = false;
};

// Поставить сцену. keep - продолжить с того же места (сменился буфер кадра).
void set(const Scene& scene, bool keep);
void clear();
bool active();

void percent(int value);
// Знаки для табло уже переведены в номера пластинок.
void flapText(int row, const u8* glyphs, int n);

// Кадры из прерывания таймера.
void start();
void stop();
// Пока фон меняет кто-то другой, таймер ждёт.
void hold(bool on);
// Один целый кадр сейчас же: ms прошло с прошлого.
void frame(int ms);
// Показать прямоугольник фона вместе со всем, что на нём движется.
void refresh(Box b);
}
