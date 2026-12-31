// ЫвакОС - клавиатура в Настройках: список раскладок, окно добавления, таблица сочетаний.
// Переключатели и списки рядом с ними обычные строки settings_pages.cpp.
#pragma once
#include "../ui/widgets.hpp"

namespace yvak::desk {
// Свои виджеты страниц: "layouts" или "hotkeys".
ui::Widget* keysWidget(ui::Form* form, const char* what);
int keysWidgetHeight(const char* what);

// Раскладки и поведение клавиш из настроек. fresh - вошёл пользователь: взять первую раскладку.
void applyKeyboard(bool fresh = false);
// Своя раскладка у каждого окна, если так настроено. Раз в цикл интерфейса.
void layoutPerWindowTick();
}
