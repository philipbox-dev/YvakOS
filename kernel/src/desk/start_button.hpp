// ЫвакОС - кнопка "Пуск": какой на ней значок и есть ли подпись. Значок можно взять
// любой из набора, логотип, букву или свою картинку, подпись пишется любая.

#pragma once
#include "desk.hpp"

namespace yvak::desk {
int  startIconCount();
const char* startIconLabel(int i);
// Номер выбранного значка в списке (настройка start.icon).
int  startIconIndex();
void setStartIcon(int i);
// Значок по имени из списка ("logo", "menu"...) или путь к картинке, как в .ytheme.
void setStartIconByName(const char* nameOrPath);
// Своя картинка: путь в start.image, значок переключается на "Своя картинка".
void setStartImage(const char* path);
const char* startLabel();
void setStartLabel(const char* text);

// Ширина кнопки при толщине значка side: с подписью кнопка длиннее.
int  startButtonWidth(int side, bool vertical);
void paintStartButton(Painter& p, Rect r, bool hover, bool vertical);
}
