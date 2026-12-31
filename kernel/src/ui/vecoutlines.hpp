// ЫвакОС - контуры системных шрифтов для тех, кто рисует буквы сам (PDF). Отдельно от
// vecface.hpp: имя yvak::font там спорит с функцией ui::font.
#pragma once
#include "../font/vecfont.hpp"

namespace yvak::ui {
// Начертание, ближайшее к просьбе. nullptr - семейства нет или файл не открылся.
const yvak::font::VecFont* vecOutlines(int family, int weight, bool italic);
}
