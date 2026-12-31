// ЫвакОС - встроенные виджеты рабочего стола: виды, размеры и рисование. Вынесены из
// desktop.cpp: вместе с режимом правки он дорос почти до полутора тысяч строк.
#pragma once
#include "widgets_ext.hpp"
#include "widget_look.hpp"
#include "../ui/editor.hpp"

namespace yvak::desk {
enum WidgetKind { WK_CLOCK = 1, WK_CALENDAR, WK_NOTE, WK_SYSTEM, WK_PLAYER, WK_BIG, WK_ROUND, WK_COUNT };
inline constexpr WidgetInfo WINFO[] = {
    { WK_CLOCK,    "Часы",      "clock",       260, 150 },
    { WK_CALENDAR, "Календарь", "calendar",    286, 270 },
    { WK_NOTE,     "Заметка",   "sticky-note", 260, 220 },
    { WK_SYSTEM,   "Система",   "activity",    300, 176 },
    { WK_PLAYER,   "Музыка",    "music",       310, 132 },
    { WK_BIG,      "Большие часы", "clock",    520, 230 },
    { WK_ROUND,    "Круглые часы", "clock",    260, 260 },
};
inline const WidgetInfo* winfo(int kind) {
    for (const WidgetInfo& w : WINFO) if (w.kind == kind) return &w;
    const ExtWidget* e = extWidgetByKind(kind);
    return e ? &e->info : nullptr;
}
constexpr int WINFO_N = sizeof(WINFO) / sizeof(WINFO[0]);

struct DeskWidget {
    int kind = 0, id = 0;
    Rect r;
    TextEditor* ed = nullptr;
    bool dirty = false;
    u64 editedMs = 0;
    const ExtWidget* ext = nullptr;
    void* st = nullptr;
    u64 nextTick = 0;
};

// Карточка с заголовком: общая рамка обычных виджетов. head 0 - без цветной шапки.
void widgetFrame(ui::Painter& p, const DeskWidget& w, ui::Color head);
// Вид рамки всех виджетов (ui::WidgetStyle) из настройки widget.style.
int widgetStyle();
// Кнопка пуска у виджета Музыка: её же ловит щелчок на рабочем столе.
ui::Rect widgetPlayBtn(const DeskWidget& w);
enum PlayerMode { PM_ICON, PM_STRIP, PM_BIG };
int playerMode(const DeskWidget& w);
// Перемотка на 10 с назад (dir < 0) или вперёд; есть только у большого вида.
ui::Rect widgetSkipBtn(const DeskWidget& w, int dir);
void paintDeskWidget(ui::Painter& p, const DeskWidget& w);

// Оформление экземпляра по его id: читается из конфига один раз и держится в памяти.
const WidgetLook& widgetLook(int id);
void saveWidgetLook(int id, const WidgetLook& l);
void forgetWidgetLook(int id);
int  todayYmd();
// Секунды у часов нужны каждую секунду, а не раз в минуту.
bool widgetWantsSeconds(const DeskWidget& w);
// Окно "Настроить виджет".
void openWidgetConfig(int id, int kind, Fn<void()> onChange);
}
