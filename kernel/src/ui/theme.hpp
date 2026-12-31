// ЫвакОС - оформление: палитра (тёмная/светлая + акцентный цвет) и шрифты.

#pragma once
#include "core.hpp"
#include "text.hpp"

namespace yvak::ui {
struct Theme {
    bool dark;

    Color accent, accentHover, accentPressed, onAccent, accentSoft;

    Color window;
    Color sidebar;
    Color card;
    Color hover;
    Color pressed;
    Color selected;
    Color border;
    Color divider;
    Color titlebar;
    Color taskbar;
    Color menu;
    Color tooltip;

    Color text, textDim, textFaint, textOnDark;

    Color danger, success, warning, info;
    Color selText;
    Color scroll;
    Color shadow;

    Color ink;
    Color inkSoft;
    Color hardShadow;
    Color highlight;
    Color titleActive;
    // Текст заголовка и панели отдельно от текста окна: у старых систем полоса
    // заголовка тёмная при светлом окне, одним цветом там не обойтись.
    Color titleText;
    Color barText;
    int borderPx;
    int shadowWin;
    int shadowBtn;

    // Заголовок окна: кнопки слева или справа, их вид, текст по центру.
    int  capStyle;
    bool capLeft;
    bool titleCenter;
    // Подложка под окнами и панелями и сколько цвета окна лежит поверх неё.
    int  material;
    u32  matAlpha;
    int  blur;
    // Объёмные рамки как в 95-м: светлый край сверху-слева, тёмный снизу-справа.
    // Кнопки, поля, окна и панель рисуются выпуклыми и вдавленными, а не обводкой.
    bool bevel;
    // Скин меняет не цвета, а способ рисования: рамка окна, кнопки, списки, панель.
    int  skin;
    int  shadowSoft;    // размытая тень окон, в точках; 0 - обычная жёсткая
    Color shadowTint;   // её цвет с альфой
    bool flat;          // тонкие ровные поля и кнопки без теней (палитра ЫвакIDE)
};

// Подложка: окно рисуется полупрозрачным цветом поверх неё. Это не настоящее
// стекло над соседними окнами, а заранее посчитанная картинка на весь экран,
// поэтому на 4K ничего не тормозит.
enum Skin { SKIN_NONE, SKIN_AERO, SKIN_ZEN, SKIN_COUNT };
enum Material { MAT_NONE, MAT_GLASS, MAT_WOOD, MAT_PAPER, MAT_LINEN, MAT_CARBON, MAT_METAL, MAT_IMAGE, MAT_COUNT };
enum CapStyle { CAP_BOX, CAP_ROUND, CAP_PLAIN, CAP_DOTS, CAP_STYLE_COUNT };

constexpr int THEME_COLORS = 27;
struct ThemeColorKey { const char* key; const char* label; };
const ThemeColorKey& themeColorKey(int i);
Color themeColorGet(const Theme& t, int i);

// Всё, что можно задать в файле .ytheme. -1 значит "не задано, бери базовое".
struct ThemeSpec {
    char name[64];
    char author[64];
    char desc[160];
    char wallpaper[160];    // имя встроенных обоев или путь к картинке
    char image[160];
    int  dark;
    bool hasAccent;
    Color accent;
    u32  colorMask;
    Color colors[THEME_COLORS];
    int  border, shadowWin, shadowBtn;
    int  radius, radiusS, radiusL;
    int  titleH;
    int  capStyle, capLeft, titleCenter;
    int  material, matAlpha, blur;
    int  bevel;         // 1 - объёмные рамки (Ывак-95)
    int  skin;          // Skin: Aurora, Zen
    int  shadowSoft;    // размытая тень окон, точек
    int  frame;         // стеклянная рамка вокруг содержимого, точек
    int  iconSet;       // 0 родные, 1 Breeze, 2 монохром в цвет темы, 3 серые, 4 круглые
    int  fontFamily;    // 0 обычный, 1 моноширинный
    int  fontSize;      // кегль основного текста, остальные идут за ним
    // Кнопка Пуск: имя встроенного значка или путь к картинке, подпись, размер.
    char startIcon[160];
    char startLabel[32];
    int  startSize;
    // Панель задач и меню Пуск. Тема их трогает, только если ключи заданы.
    int  barPos, barSize, barLength, barAlign;
    int  barFloat, barGap, barRadius, barOpacity, barHide, barCenter;
    int  menuList, menuSideRight, menuSort;
    int  barStyle;          // BarStyle: полоса, пилюля, жидкое стекло
    // Поведение, а не цвета: тема пишет их в настройки, человек потом может поменять.
    int  closeFx;           // closefx::Kind, 5 - каждый раз другой
    int  cursorTrail;       // trail::Style
    int  widgetStyle;       // WidgetStyle
    int  lockLayout, lockBg, lockBlur, lockDim;
    char lockImage[160];    // картинка экрана входа, путь от папки темы
};
// Вид рамки виджетов рабочего стола, задаётся темой (ключ widgetStyle).
enum WidgetStyle { WS_CARD, WS_GLASS, WS_OUTLINE, WS_BRUTAL, WS_BAROQUE, WS_LEAF, WS_COUNT };
// Раскладка экрана входа и блокировки (ключ lockLayout).
enum LockLayout { LOCK_CARDS, LOCK_MINIMAL, LOCK_BIG, LOCK_SIDE, LOCK_LAYOUT_COUNT };
// Задаёт ли тема хоть что-то про панель или Пуск.
bool themeSpecHasPanel(const ThemeSpec& s);
void themeSpecClearPanel(ThemeSpec& s);
void themeSpecClear(ThemeSpec& s);
// Разбирает текст "ключ=значение". Непонятные строки пропускает: тему могли
// написать под более новую систему, из-за этого она не должна ломаться.
bool themeSpecParse(const char* text, int len, ThemeSpec& out);
// Обратно в текст, возвращает длину. Нужно редактору тем.
int  themeSpecWrite(const ThemeSpec& s, char* out, int cap);
const char* materialName(int i);
const char* materialKey(int i);
const char* capStyleName(int i);

// Пределы настроек панели: одни и те же для файла темы, конфига и окна настроек.
constexpr int BAR_SIZE_MIN = 36, BAR_SIZE_MAX = 96;
constexpr int BAR_LENGTH_MIN = 30, BAR_LENGTH_MAX = 100;
constexpr int BAR_GAP_MAX = 48, BAR_RADIUS_MAX = 28;
constexpr int BAR_OPACITY_MIN = 30, BAR_OPACITY_MAX = 100;
constexpr int START_SIZE_MIN = 20, START_SIZE_MAX = 80;
constexpr int FONT_SIZE_MIN = 12, FONT_SIZE_MAX = 18, FONT_SIZE_BASE = 14;
enum BarAlign { BAR_ALIGN_CENTER, BAR_ALIGN_START, BAR_ALIGN_END, BAR_ALIGN_COUNT };

// Считает палитру, ничего не применяя: так рисуются превью тем в галерее.
void themeBuild(Theme& out, bool dark, int accent, const ThemeSpec* spec);

// Встроенные темы, тот же текстовый формат, что и у файлов.
int themePresetCount();
const char* themePresetId(int i);
const char* themePresetText(int i);
void setThemeSpec(const ThemeSpec* spec);
const ThemeSpec* themeSpec();

const Theme& theme();
// Своя тема на время рисования одного виджета. Действует только в потоке owner, иначе
// окно браузера, рисующееся в своём потоке в ту же миллисекунду, схватит чужие цвета.
// whoAmI задаёт рабочий стол один раз: ui про планировщик ничего не знает.
void setThreadQuery(int (*whoAmI)());
void pushThemeOverride(const Theme* t);
void popThemeOverride();

constexpr int ACCENT_COUNT = 7;
const char* accentName(int i);
Color accentColor(int i);

void setTheme(bool dark, int accent);
// Чёрный с белым вместо цветов темы, толстые рамки. Тема при этом не меняется.
void setHighContrast(bool on);
bool highContrast();
bool themeDark();
int  themeAccent();

// Цвета из обоев: акцент и оттенок поверхностей (wallAccent), светлая или тёмная по
// яркости картинки (wallDark). Палитру считает рабочий стол при смене обоев.
void setWallColors(bool wallAccent, bool wallDark);
bool wallAccentOn();
bool wallDarkOn();
void setWallPalette(u32 base, u32 accent, bool hasAccent, int lum);
bool wallPaletteReady();
Color wallAccentPreview();   // акцент из обоев для образца в Настройках

u32  themeGeneration();

struct Fonts {
    const Face* caption;
    const Face* small;
    const Face* body;
    const Face* bodyMed;
    const Face* bodySemi;
    const Face* sub;
    const Face* title;
    const Face* header;
    const Face* display;
    const Face* huge;
    const Face* mono;
    const Face* monoBold;
    const Face* windowTitle;
    const Face* bold;
    const Face* headerBold;
    const Face* giant;
};
const Fonts& fonts();
void fontsSetup();
// Шрифт надписей системы, выбранный человеком (семейство vecface.hpp), 0 - из темы.
void setUiFont(int family);

// Скругления и заголовок меняются вместе с темой, поэтому это не константы.
extern int RADIUS;
extern int RADIUS_S;
extern int RADIUS_L;
extern int TITLE_H;
extern int FRAME_B;     // рамка слева, справа и снизу от содержимого, обычно 0
constexpr int TASKBAR_H = 56;
}
