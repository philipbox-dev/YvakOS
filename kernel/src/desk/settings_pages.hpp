// ЫвакОС - страницы настроек по образцу KDE: анимации, курсор, звуки, блокировка, обои.
// Каждая строка просто ключ конфига, страницы описаны таблицей, поэтому новые пункты
// не раздувают app_settings.cpp, где и так всё на абсолютных координатах.
#pragma once
#include "../ui/widgets.hpp"

namespace yvak::desk {
// Сколько страниц: настройки ставят их в своё перечисление сразу за Оформлением.
constexpr int EXTRA_PAGES = 17;
int extraPageCount();
const char* extraPageTitle(int page);
const char* extraPageIcon(int page);

// Виджеты создаются один раз на окно настроек, показывается только страница page (-1: ни одна).
void extraPagesBuild(ui::Form* form);
void extraPagesShow(int page);
// x, y - левый верх страницы с учётом прокрутки, w - ширина колонки.
void extraPagesLayout(int page, int x, int y, int w);
void extraPagesPaint(ui::Painter& p, int page, int x, int y, int w);
int extraPageHeight(int page);

// Применить сохранённое: анимации, курсор, тему звуков. Зовётся при входе и после правок.
void applyLookSettings();
// Раз в цикл интерфейса: блокировка после простоя.
void autoLockTick();
}
