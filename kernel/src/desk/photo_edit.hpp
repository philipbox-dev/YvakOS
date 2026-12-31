// ЫвакОС - окно правки снимка: кадр, поворот, отражение, цвет.
#pragma once
#include "desk.hpp"

namespace yvak::desk {
Window* openPhotoEdit(fs::Node* f);
// Растёт с каждым сохранением; path - что сохранили последним. Фото по нему обновляет папку.
int photoEditCount(const char** path);
}
