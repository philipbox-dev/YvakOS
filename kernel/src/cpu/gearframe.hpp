// ЫвакОС - кадр вращающейся шестерни на заставке.
//
// Загрузка синхронная: драйверы идут один за другим, и между вызовами заставки
// нет ни одного кадра. Поэтому вращает шестерню таймер, прямо из прерывания.
// Файл живёт в cpu/ не случайно: ui/*.cpp собираются с SSE, а обработчик
// прерывания не сохраняет регистры xmm, и код из ui/ портил бы их прерванному
// коду. Здесь действует -mgeneral-regs-only, и компилятор сам не даст ошибиться.
#pragma once
#include "../types.h"

namespace yvak::gear {
struct Scene {
    const u32* gear = nullptr;     // шестерня целиком, цвет умножен на альфу
    int gearW = 0, gearH = 0, gearStride = 0;
    int originX = 0, originY = 0;  // где на экране левый верхний угол картинки шестерни
    int centreX = 0, centreY = 0;  // ось внутри картинки, 16.16
    int radius = 0;
    const u32* under = nullptr;    // бумага под шестернёй, размером с экран
    int underStride = 0;
    u32* dst = nullptr;            // задний буфер
    int dstStride = 0;
    int x0 = 0, y0 = 0, x1 = 0, y1 = 0;  // прямоугольник на экране, правее черты буквы
};

constexpr u32 TURN = 65536;        // полный оборот
constexpr u32 TURN_PER_MS = 44;    // оборот за полторы секунды, как в интро

void init();
// Синус по таблице: 4096 шагов на оборот, единица = 65536. Нужен init().
int sinStep(int step);
void draw(const Scene& scene, u32 turn);
void start(const Scene& scene, u32 turn);
u32 stop();
// Пока заставка сама пишет в буфер, таймер кадры пропускает.
void hold(bool on);
// До запуска таймера шестерню двигают руками, на каждой стадии.
void nudge(u32 delta);
}
