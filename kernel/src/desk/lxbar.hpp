// ЫвакОС - панель Ындекса на WebKit: вкладки сверху, под ними кнопки и строка адреса.
// Рисует и отвечает "что под точкой" окно браузера (app_lxwin.cpp), страница своя у WebKit.
#pragma once
#include "../ui/gfx.hpp"
#include "../lx/yvakwin.h"

namespace yvak::desk::lxbar {
using ui::Painter;

constexpr int TABS_H = 40, TOOL_H = 48, HEIGHT = TABS_H + TOOL_H;

// Что под точкой. Вкладки: TAB + 2 * номер, крестик вкладки - на единицу больше.
enum Hit { H_NONE = -1, H_LOGO, H_BACK, H_FORWARD, H_RELOAD, H_HOME, H_URL, H_STAR, H_MENU, H_NEWTAB, H_TAB = 100 };
inline bool isTab(int h) { return h >= H_TAB && ((h - H_TAB) & 1) == 0; }
inline bool isTabClose(int h) { return h >= H_TAB && ((h - H_TAB) & 1) == 1; }
inline int tabOf(int h) { return (h - H_TAB) / 2; }

struct Tab { char title[64]; u8 flags; };

struct Model {
    Tab tabs[YW_MAX_TABS];
    int count = 0, active = 0;
    const char* url = "";
    const char* edit = "";
    bool editing = false, editFresh = false;
    bool caret = true;            // мигающий курсор в фазе "виден"
    bool marked = false;          // адрес в закладках
    u32 state = 0, progress = 0;  // YW_ST_*, загрузка 0..1000
    int hover = H_NONE;
};

int hit(const Model& m, int width, int x, int y);
void paint(Painter& p, const Model& m, int width);
// Строка адреса в точках окна: экранной клавиатуре и касаниям.
ui::Rect urlRect(int width);
}
