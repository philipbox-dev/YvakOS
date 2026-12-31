// ЫвакОС - выбор шрифта в программах и шрифты, которые поставил человек.
// Свои файлы лежат в папке .ывак/шрифты домашней папки и подключаются при входе.
#pragma once
#include "../ui/widgets.hpp"
#include "../ui/vecface.hpp"

namespace yvak::desk {
using namespace yvak::ui;
constexpr int MAX_FONT_MENU = 40;

void ownFontsTick();                                       // из цикла стола: сменился дом - читает его шрифты
int  fontInstall(const char* path, const char** why);      // семейство или -1
bool fontForget(int family);                               // убрать файлы своего шрифта
bool fontHidden(int family);                               // убран, но до перезагрузки ещё в памяти
int  fontChosen(const char* key, int def);                 // семейство из настройки key
void fontChoose(const char* key, int family);              // меньше VEC_FAMILY - вернуть обычный
u32  fontsChanged();                                       // растёт, когда выбор или набор поменялся
// Пункты меню шрифтов: base - обычный, base + 1 + n - семейство VEC_FAMILY + n.
int  fontMenuItems(MenuItem* out, int cap, int base, int current, bool monoOnly);
inline int fontFromMenu(int id, int base) { return id == base ? -1 : VEC_FAMILY + id - base - 1; }
}
