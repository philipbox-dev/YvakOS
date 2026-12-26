// ЫвакОС - оформление отдельного виджета: свои цвета, фон, рамка, тень, параметры
// часов и временный вид "до такого-то числа". Чистая логика без окон, её гоняет тест.
#pragma once
#include "../ui/theme.hpp"

namespace yvak::desk {
// -1 у числа и 0 у цвета значат "как в теме": пока пользователь поле не трогал,
// смена темы продолжает менять и этот виджет.
struct LookPart {
    ui::Color text = 0, bg = 0, accent = 0;
    int opacity = -1;       // фон, проценты
    int frame = -1, shadow = -1;
    bool any() const { return text || bg || accent || opacity >= 0 || frame >= 0 || shadow >= 0; }
};

struct WidgetLook {
    LookPart base;
    LookPart temp;          // действует до until включительно
    int until = 0;          // ГГГГММДД, 0 - временного вида нет
    int seconds = -1, date = -1, hours12 = -1;  // часы: -1 как задумано виджетом
};

enum LookPreset { PRESET_THEME, PRESET_NEWYEAR, PRESET_CONTRAST, PRESET_GLASS, PRESET_BARE, PRESET_COUNT };
const char* presetName(int i);
LookPart presetPart(int i);

// Вид на сегодня: временный, пока не вышел срок, иначе обычный.
const LookPart& activePart(const WidgetLook& l, int today);
// Тема, в которой рисуется виджет: цвета подменены, остальное из базы.
void applyLook(ui::Theme& t, const LookPart& p);

// Строка для конфига: "text=#ffffff;bg=#101010;op=80;...". Неизвестное пропускается.
int  formatLook(const WidgetLook& l, char* out, int cap);
void parseLook(const char* s, WidgetLook& l);
bool parseColor(const char* s, int len, ui::Color& out);

// ГГГГММДД через n дней (n до года), для "на неделю" и "на месяц".
int addDays(int ymd, int days);
int daysInMonth(int y, int m);
}
