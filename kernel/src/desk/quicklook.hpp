// ЫвакОС - быстрый просмотр по пробелу (quicklook.cpp): картинка, видео, музыка, PDF,
// документ или текст, не запуская программу. Повторный пробел или Esc закрывает.
#pragma once
#include "desk.hpp"

namespace yvak::desk {
// step(+1/-1) выделяет соседний файл и возвращает его, nullptr - дальше некуда.
// Окно живёт не дольше owner, поэтому step может держать указатель на него.
void quickLook(Window* owner, fs::Node* f, Fn<fs::Node*(int)> step);
}
