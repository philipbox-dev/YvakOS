// ЫвакОС - погода: выбранный город, загрузка и последний прогноз на диске. Один на окно и
// виджет. Запрос уходит только после того, как город выбран руками.
#pragma once
#include "weather_data.hpp"
#include "desk.hpp"

namespace yvak::desk::weather {
const Place& place();
bool chosen();
void choose(const Place& p);
const Report& report();
u64  loadedAt();                     // rtc::epoch() прогноза, 0 - его ещё нет
bool loading();
const char* problem();               // "" - всё хорошо
// Звать из таймера, пока погода на экране: раз в полчаса обновляет, забирает готовое.
// true - есть что перерисовать.
bool tick(bool now = false);

// Поиск города: ответ придёт в found(), searching() станет false.
void search(const char* name);
bool searching();
int  found(const Place** list);

void tempText(int t, char* out);     // "+3°", "-12°", "0°"
}
namespace yvak::desk {
void weatherPaint(Painter& p, Rect r, void* st);
bool weatherClick(Rect r, int x, int y, void* st);
void weatherWidgetTick(void* st);
}
