// ЫвакОС - менеджер тем.
#pragma once
#include "desk.hpp"

namespace yvak::desk {
struct ThemeEntry {
    char id[200];       // имя встроенной темы или путь к файлу
    char name[64];
    char author[64];
    char path[200];
    bool builtin;
};

void themesRefresh();
int  themeCount();
const ThemeEntry* themeAt(int i);
bool themeLoad(const char* id, ThemeSpec& out);
bool themeApply(const char* id);
// Показать несохранённую тему, пока её правят. nullptr снимает оформление.
void themePreviewSpec(const ThemeSpec* s);
void themeInit();
// Набор значков живёт в теме, а ищутся они в ui/icons.
void themeSyncIcons();
// Свой акцент у темы или выбранный человеком.
bool themeHasOwnAccent();
void themeUseUserAccent();
const char* themeCurrentId();
bool themeSaveUser(const ThemeSpec& s, char* idOut, int cap);
// Записать в тему нынешнюю панель, кнопку Пуск и вид меню.
void themeCaptureLayout(ThemeSpec& s);
// Своя тема уходит в корзину. Если она сейчас включена, система вернётся к стандартной.
bool themeDeleteUser(const char* id);
// Имя для копии встроенной темы, чтобы вторая настройка не затёрла первую.
void themeOwnName(char* name, int cap);

constexpr int MAX_THEME_CARDS = 96;
// Карточка темы: уменьшенное окно в её цветах, тема при этом не применяется.
void themePreviewCard(Painter& p, Rect r, const ThemeEntry* e);

// Пересчитать подложку: тема сменилась или обои другие.
void themeMaterialChanged();
void rebuildMaterial(Surface* wall);
// То же по частям, чтобы считать вне потока интерфейса.
struct MaterialSpec { int kind = 0, blur = 0; char image[256] = ""; };
MaterialSpec materialSpec();
bool buildMaterial(const MaterialSpec& m, const Surface* wall, Surface& out);
void adoptMaterial(Surface& ready);      // забирает поверхность, пустая убирает подложку
int  adoptedMaterial();
}
