// ЫвакОС - процессорный бэкенд кадра: исполняет список слоёв из layers.hpp. Это тот же код,
// что раньше жил внутри wm.cpp, только берёт данные из слоя, а не из окна.
#pragma once
#include "layers.hpp"

namespace yvak::ui::cpu {
// Нарисовать слои по порядку, снизу вверх.
void run(const LayerTarget& t, const Layer* layers, int count);

// Покрытие скруглённого угла радиуса r: r*r байт, 0 - снаружи, 255 - внутри.
const u8* cornerTable(int r);
}
