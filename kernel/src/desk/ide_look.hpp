// ЫвакОС - вид ЫвакIDE: своя палитра (тёмная и светлая), цвета кода и состав меню.
// Среда не перекрашивается вместе с темой стола: код должен выглядеть одинаково всегда.
#pragma once
#include "../ui/editor.hpp"
#include "../ui/theme.hpp"

namespace yvak::desk::ide_look {
using namespace yvak::ui;

enum Mode { DARK, LIGHT, SYSTEM };

struct Colors {
    u32 editor, side, chrome, line, hover, select, text, dim, faint, accent, onAccent, selText;
    u32 bad, good, warn;
    u32 code[7];    // слово языка, строка, комментарий, число, имя, знак, прочее
};
constexpr Colors NIGHT = {
    0x1C1F26, 0x17191F, 0x121419, 0x2C313B, 0x232730, 0x2D3440, 0xD8DCE4, 0x949CAB, 0x5B6373, 0xE8604A, 0xFFFFFF, 0x2F4A73,
    0xF0675A, 0x7FBF7A, 0xE3B04F,
    { 0x7DB0F5, 0x9CCB86, 0x6C7687, 0xE6B36A, 0x62C6BE, 0xAEB6C4, 0xC6A0EE },
};
constexpr Colors DAY = {
    0xFFFFFF, 0xF5F6F8, 0xECEEF1, 0xD5D9E0, 0xE6E9EE, 0xDCE3EE, 0x20252E, 0x5C6573, 0x959DAA, 0xCF4631, 0xFFFFFF, 0xBCD4F5,
    0xC8362A, 0x2F7D3B, 0x9A6A00,
    { 0x1F5FBF, 0x33752B, 0x7D8694, 0x9C5E00, 0x0F7672, 0x4A5265, 0x7440B5 },
};

inline Theme make(const Theme& base, bool dark) {
    const Colors& c = dark ? NIGHT : DAY;
    Theme t = base;
    t.dark = dark;
    t.accent = rgb(c.accent); t.accentHover = mix(rgb(c.accent), rgb(0xFFFFFF), 24); t.accentPressed = t.accent;
    t.onAccent = rgb(c.onAccent); t.accentSoft = withAlpha(t.accent, 40);
    t.window = rgb(c.chrome); t.sidebar = rgb(c.side); t.card = rgb(c.editor);
    t.titlebar = rgb(c.chrome); t.taskbar = rgb(c.chrome); t.menu = dark ? mix(rgb(c.editor), rgb(c.text), 16) : rgb(c.editor); t.tooltip = rgb(c.side);
    t.hover = rgb(c.hover); t.pressed = rgb(c.select); t.selected = rgb(c.select);
    t.border = t.divider = rgb(c.line);
    t.text = rgb(c.text); t.textDim = rgb(c.dim); t.textFaint = rgb(c.faint);
    t.danger = rgb(c.bad); t.success = rgb(c.good); t.warning = rgb(c.warn); t.info = rgb(c.code[0]);
    t.selText = rgb(c.selText);
    t.ink = t.inkSoft = rgb(c.line); t.hardShadow = rgba(0x000000, dark ? 90 : 30);
    t.scroll = rgb(c.faint);
    t.borderPx = 1; t.shadowBtn = 0;
    t.bevel = false; t.skin = SKIN_NONE; t.flat = true;
    return t;
}

inline void paintCode(TextEditor* ed, bool dark) {
    const Colors& c = dark ? NIGHT : DAY;
    for (int i = 0; i < 7; ++i) ed->palette[i + 1] = rgb(c.code[i]);
}

// Номера команд палитры (Ide::CMDS). -1 - черта, -2 - конец.
struct Menu { const char* name; signed char ids[20]; };
constexpr Menu MENUS[] = {
    { "Файл",    { 5, 15, -1, 6, 7, -1, 3, 4, -1, 16, -1, 8, -2 } },
    { "Правка",  { 39, 40, -1, 41, 42, 43, 44, -1, 22, 23, 24, -1, 25, 32, 26, -2 } },
    { "Вид",     { 46, 24, 45, -1, 33, 34, 35, -1, 11, 12, 31, -1, 17, 18, -1, 36, 37, 38, -2 } },
    { "Переход", { 7, 10, 45, -1, 9, -2 } },
    { "Запуск",  { 0, 21, 2, 1, -1, 28, 29, 30, -1, 19, 20, -1, 13, 14, -2 } },
    { "Справка", { 47, 7, -2 } },
};
constexpr int NMENUS = sizeof(MENUS) / sizeof(MENUS[0]);
}
