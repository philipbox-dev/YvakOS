// ЫвакОС - куда прилипнет перетаскиваемое окно. Отдельно от wm ради теста без ядра.
#pragma once

namespace yvak::ui {
enum SnapZone { SNAP_NONE = 0, SNAP_TOP = 1, SNAP_LEFT = 2, SNAP_RIGHT = 3,
                SNAP_TOP_LEFT = 4, SNAP_TOP_RIGHT = 5, SNAP_BOTTOM_LEFT = 6, SNAP_BOTTOM_RIGHT = 7 };

// Рабочая область монитора под курсором. Флаги outer* значат, что за этим краем нет
// другого монитора.
struct SnapArea {
    int left = 0, top = 0, right = 0;
    bool outerLeft = true, outerRight = true, outerTop = true;
    int bottom = 0;     // без нуля у краёв появляются четверти экрана
};

// Край между двумя мониторами не прилипает: там окно просто переезжает на соседний.
inline int snapZone(const SnapArea& a, int x, int y) {
    constexpr int NEAR = 1, CORNER = 96;
    bool left = a.outerLeft && x <= a.left + NEAR, right = a.outerRight && x >= a.right - NEAR - 1;
    if ((left || right) && a.bottom) {
        if (y < a.top + CORNER) return left ? SNAP_TOP_LEFT : SNAP_TOP_RIGHT;
        if (y >= a.bottom - CORNER) return left ? SNAP_BOTTOM_LEFT : SNAP_BOTTOM_RIGHT;
    }
    if (a.outerTop && y <= a.top + NEAR) return SNAP_TOP;
    if (left) return SNAP_LEFT;
    if (right) return SNAP_RIGHT;
    return SNAP_NONE;
}
}
