// ЫвакОС - "О системе": общее для вкладок. Окно в app_about.cpp, схема блоков
// и драйверы в about_blocks.cpp, ядро, цифры и лицензии в about_info.cpp.
#pragma once
#include "applist.hpp"

namespace yvak::desk::about {

void scopy(char* d, const char* s, int cap);
void cat(char* d, const char* s, int cap);
void catNum(char* d, u64 v, int cap);
void catGrouped(char* d, u64 v, int cap);   // 160186 -> "160 186"
void catSize(char* d, u64 b, int cap);
void catUptime(char* d, int cap);

// Карточка "ключ - значение" в стиле окна, возвращает свою высоту.
int kvCard(Painter& p, int x, int y, int w, const char* title, const char* const* keys, const char* const* vals, int n);

// Вкладки. Каждая рисует с (x, y) шириной w и возвращает высоту нарисованного.
// Схема блоков: sel - выбранный блок (индекс в names::BLOCKS), hits - куда
// попадает щелчок по каждому блоку, t - время для бегущих огоньков.
int pageDevice(Painter& p, int x, int y, int w, int sel, Rect* hits, u64 t);
int pageKernel(Painter& p, int x, int y, int w);
// "установлена на диск SSD 1TB" или "живая система на флешке DataTraveler 3.0".
void whereInstalled(char* out, int cap);
int pageDrivers(Painter& p, int x, int y, int w);
int pageNumbers(Painter& p, int x, int y, int w);
int pageHistory(Painter& p, int x, int y, int w);
int pageLicenses(Painter& p, int x, int y, int w);

// Строк своего кода в блоке (считает сборка, tools/genbuildinfo.py).
unsigned blockLines(const char* id);

}
