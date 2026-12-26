// ЫвакОС - геометрия слоёв логотипа. Файл пишет tools/mklogo.py, руками не править.
#pragma once

namespace yvak::ui::splash::logo {
constexpr int WIDTH = 1000, HEIGHT = 694;
// Ось шестерни в единицах 1/256 пикселя.
constexpr int GEAR_CX = 180349, GEAR_CY = 61057;
constexpr int GEAR_RADIUS = 156;
// Левее этого столбца шестерня не рисуется: там черта буквы и зазор перед ней.
constexpr int GEAR_CLIP = 718;
constexpr int TEXT_X = 43, TEXT_Y = 512, TEXT_W = 926, TEXT_H = 162;
}
