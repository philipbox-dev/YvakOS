// ЫвакОС - режим сенсорной панели (см. panel.hpp).
#include "panel.hpp"
#include "desk.hpp"
#include "../drivers/board.hpp"
#include "../drivers/touch.hpp"
#include "../ui/wm.hpp"

namespace yvak::desk {
namespace {
constexpr u64 TOUCH_RECENT_MS = 1500;   // поле тронули пальцем, а не мышью

void onTextFocus() {
    if (panelMode() && ui::wm::touchRecent(TOUCH_RECENT_MS)) oskShow();
}
}

// touch.panel: 0 сам, 1 включён, 2 выключен.
bool panelMode() {
    int v = cfgInt("touch.panel", 0);
    if (v == 1) return true;
    if (v == 2) return false;
    return board::mostech() || touch::present();
}

void panelInit() { ui::wm::setTextFocusHook(onTextFocus); }

void panelAfterLogin() {
    if (!board::mostech() || cfgInt("panel.hello", 0)) return;
    setCfgInt("panel.hello", 1);
    notify("Панель Мостех", "Касание - щелчок, долгое нажатие - правая кнопка. Клавиатура выезжает сама при касании поля ввода, вручную - Ctrl+Win+O. Калибровка: Настройки, Сенсорный экран.",
           "keyboard", N_INFO);
}
}
