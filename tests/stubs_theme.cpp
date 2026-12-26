// Заглушки для теста тем: шрифты и рисование здесь не нужны.
#include "ui/gfx.hpp"
#include "ui/theme.hpp"
namespace yvak::ui {
Color mix(Color a, Color, u32) { return a; }
const Face* font(int, int, int) { return nullptr; }
void Painter::setStrokeScale(int) {}
}
