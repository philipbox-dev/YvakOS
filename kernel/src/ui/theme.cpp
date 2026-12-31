// ЫвакОС - палитры тем.
#include "theme.hpp"
#include "gfx.hpp"
#include "wallcolor.hpp"

namespace yvak::ui {
int RADIUS = 10;
int RADIUS_S = 7;
int RADIUS_L = 14;
int TITLE_H = 44;
int FRAME_B = 0;

namespace {
Theme g_theme;
Fonts g_fonts;
bool g_dark = true;
int g_accent = 0;
ThemeSpec g_spec;
bool g_hasSpec = false;
u32 g_gen = 1;

struct Accent { const char* name; u32 dark, light; };

const Accent ACCENTS[ACCENT_COUNT] = {
    { "Ывак красный", 0xE8513B, 0xE04A33 },
    { "Синий",        0x4F86F0, 0x3D6FE0 },
    { "Золото",       0xF4BC3A, 0xF2B229 },
    { "Изумруд",      0x3DBE7E, 0x2CA96B },
    { "Бирюза",       0x35BFD2, 0x22AFC4 },
    { "Сирень",       0xA07CF0, 0x8E67E8 },
    { "Розовый",      0xF57FB0, 0xF06AA3 },
};

constexpr u32 SLOT_TITLE_TEXT = 1u << 25, SLOT_BAR_TEXT = 1u << 26;
bool g_fontsReady = false;
int g_uiFont = 0;
int g_fontFamily = 0, g_fontSize = FONT_SIZE_BASE;

Color lighten(Color c, int amt) {
    return amt >= 0 ? mix(c, rgb(0xFFFFFF), (u32)amt) : mix(c, rgb(0x000000), (u32)-amt);
}
}

const char* accentName(int i) { return ACCENTS[iclamp(i, 0, ACCENT_COUNT - 1)].name; }
Color accentColor(int i) { return rgb(g_dark ? ACCENTS[iclamp(i, 0, ACCENT_COUNT - 1)].dark : ACCENTS[iclamp(i, 0, ACCENT_COUNT - 1)].light); }

namespace {
struct ColorSlot { ThemeColorKey k; Color Theme::*m; };
const ColorSlot SLOTS[THEME_COLORS] = {
    { { "window",     "Окно" },              &Theme::window },
    { { "sidebar",    "Боковая панель" },    &Theme::sidebar },
    { { "card",       "Карточка" },          &Theme::card },
    { { "hover",      "Наведение" },         &Theme::hover },
    { { "pressed",    "Нажатие" },           &Theme::pressed },
    { { "selected",   "Выделение" },         &Theme::selected },
    { { "divider",    "Разделитель" },       &Theme::divider },
    { { "titlebar",   "Заголовок" },         &Theme::titlebar },
    { { "titleActive","Заголовок активный" },&Theme::titleActive },
    { { "taskbar",    "Панель задач" },      &Theme::taskbar },
    { { "menu",       "Меню" },              &Theme::menu },
    { { "tooltip",    "Подсказка" },         &Theme::tooltip },
    { { "text",       "Текст" },             &Theme::text },
    { { "textDim",    "Текст тише" },        &Theme::textDim },
    { { "textFaint",  "Текст совсем тихий" },&Theme::textFaint },
    { { "danger",     "Опасно" },            &Theme::danger },
    { { "success",    "Успех" },             &Theme::success },
    { { "warning",    "Внимание" },          &Theme::warning },
    { { "info",       "Сведения" },          &Theme::info },
    { { "scroll",     "Полоса прокрутки" },  &Theme::scroll },
    { { "ink",        "Рамки" },             &Theme::ink },
    { { "inkSoft",    "Рамки неактивные" },  &Theme::inkSoft },
    { { "hardShadow", "Тень" },              &Theme::hardShadow },
    { { "onAccent",   "Текст на акценте" },  &Theme::onAccent },
    { { "highlight",  "Подсветка" },         &Theme::highlight },
    { { "titleText",  "Текст заголовка" },   &Theme::titleText },
    { { "barText",    "Текст панели" },      &Theme::barText },
};

bool same(const char* a, const char* b) { while (*a && *a == *b) { ++a; ++b; } return *a == *b; }

// Обрезали строку посреди буквы: хвост из половины символа рисуется мусором,
// поэтому неполную букву выбрасываю целиком.
int trimUtf8(const char* d, int n) {
    int i = n, tail = 0;
    while (i > 0 && ((u8)d[i - 1] & 0xC0) == 0x80) { --i; ++tail; }
    if (i == 0) return n;
    u8 lead = (u8)d[i - 1];
    int need = lead >= 0xF0 ? 3 : lead >= 0xE0 ? 2 : lead >= 0xC0 ? 1 : 0;
    return tail < need ? i - 1 : n;
}

// Копирует не больше n байт и не дальше конца строки: за нулём в буфере лежит
// мусор со стека, и две одинаковые темы из-за него переставали совпадать.
void copyTo(char* d, int cap, const char* s, int n) {
    int i = 0;
    for (; i < n && i < cap - 1 && s[i]; ++i) d[i] = s[i];
    if (i < n && s[i]) i = trimUtf8(d, i);
    for (int k = i; k < cap; ++k) d[k] = 0;
}

int hexVal(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

// #rgb, #rrggbb и #rrggbbaa. Альфа нужна цветам поверх подложки.
bool parseColor(const char* s, Color& out) {
    if (*s != '#') return false;
    ++s;
    int n = 0;
    u32 v = 0;
    for (; s[n]; ++n) { int h = hexVal(s[n]); if (h < 0) return false; if (n < 8) v = v << 4 | (u32)h; }
    if (n == 3) { u32 r = v >> 8, g = v >> 4 & 15, b = v & 15; out = rgb(r * 17 << 16 | g * 17 << 8 | b * 17); return true; }
    if (n == 6) { out = rgb(v); return true; }
    if (n == 8) { out = rgba(v >> 8, v & 255); return true; }
    return false;
}

bool parseInt(const char* s, int& out) {
    int sign = 1, v = 0;
    if (*s == '-') { sign = -1; ++s; }
    if (!*s) return false;
    for (; *s; ++s) { if (*s < '0' || *s > '9') return false; v = v * 10 + (*s - '0'); if (v > 100000) return false; }
    out = v * sign;
    return true;
}

const char* const SKIN_KEYS[SKIN_COUNT] = { "none", "aero", "zen" };
const char* const MAT_KEYS[MAT_COUNT] = { "none", "glass", "wood", "paper", "linen", "carbon", "metal", "image" };
const char* const MAT_NAMES[MAT_COUNT] = { "Без подложки", "Стекло", "Дерево", "Бумага", "Холст", "Карбон", "Металл", "Своя картинка" };
const char* const CAP_KEYS[CAP_STYLE_COUNT] = { "box", "round", "plain", "dots" };
const char* const CAP_NAMES[CAP_STYLE_COUNT] = { "Коробки", "Круглые", "Простые", "Светофор" };
const char* const ICON_KEYS[] = { "native", "breeze", "mono", "gray", "round" };
const char* const FONT_KEYS[] = { "sans", "mono" };
const char* const POS_KEYS[] = { "bottom", "top", "left", "right" };
const char* const ALIGN_KEYS[BAR_ALIGN_COUNT] = { "center", "start", "end" };
const char* const FAV_KEYS[] = { "grid", "list" };
const char* const SIDE_KEYS[] = { "left", "right" };
const char* const BAR_STYLE_KEYS[] = { "bar", "pill", "liquid" };
const char* const CLOSE_FX_KEYS[] = { "none", "glass", "water", "paper", "boom", "random" };
const char* const TRAIL_KEYS[] = { "none", "dots", "comet", "sparks", "rainbow" };
const char* const WIDGET_STYLE_KEYS[WS_COUNT] = { "card", "glass", "outline", "brutal", "baroque", "leaf" };
const char* const LOCK_LAYOUT_KEYS[LOCK_LAYOUT_COUNT] = { "cards", "minimal", "big", "side" };
const char* const LOCK_BG_KEYS[] = { "scene", "wallpaper", "image" };

int keyIndex(const char* const* keys, int n, const char* v) {
    for (int i = 0; i < n; ++i) if (same(keys[i], v)) return i;
    return -1;
}

// Весь формат в трёх таблицах: по ним и читаю, и пишу, так ключ нельзя добавить
// в разбор и забыть в записи.
struct IntKey { const char* key; int ThemeSpec::*m; int lo, hi; };
const IntKey INT_KEYS[] = {
    { "dark",         &ThemeSpec::dark,        0, 1 },
    { "border",       &ThemeSpec::border,      0, 6 },
    { "shadow",       &ThemeSpec::shadowWin,   0, 8 },
    { "shadowButton", &ThemeSpec::shadowBtn,   0, 6 },
    { "radius",       &ThemeSpec::radius,      0, 16 },
    { "radiusSmall",  &ThemeSpec::radiusS,     0, 16 },
    { "radiusLarge",  &ThemeSpec::radiusL,     0, 16 },
    { "titleHeight",  &ThemeSpec::titleH,      28, 64 },
    { "captionLeft",  &ThemeSpec::capLeft,     0, 1 },
    { "titleCenter",  &ThemeSpec::titleCenter, 0, 1 },
    { "bevel",        &ThemeSpec::bevel,       0, 1 },
    { "shadowSoft",   &ThemeSpec::shadowSoft,  0, 48 },
    { "frame",        &ThemeSpec::frame,       0, 12 },
    { "opacity",      &ThemeSpec::matAlpha,    0, 255 },
    { "blur",         &ThemeSpec::blur,        1, 40 },
    { "fontSize",     &ThemeSpec::fontSize,    FONT_SIZE_MIN, FONT_SIZE_MAX },
    { "startSize",    &ThemeSpec::startSize,   START_SIZE_MIN, START_SIZE_MAX },
    { "panelSize",    &ThemeSpec::barSize,     BAR_SIZE_MIN, BAR_SIZE_MAX },
    { "panelLength",  &ThemeSpec::barLength,   BAR_LENGTH_MIN, BAR_LENGTH_MAX },
    { "panelFloat",   &ThemeSpec::barFloat,    0, 1 },
    { "panelGap",     &ThemeSpec::barGap,      0, BAR_GAP_MAX },
    { "panelRadius",  &ThemeSpec::barRadius,   0, BAR_RADIUS_MAX },
    { "panelOpacity", &ThemeSpec::barOpacity,  BAR_OPACITY_MIN, BAR_OPACITY_MAX },
    { "panelHide",    &ThemeSpec::barHide,     0, 1 },
    { "panelCenter",  &ThemeSpec::barCenter,   0, 1 },
    { "menuSort",     &ThemeSpec::menuSort,    0, 1 },
    { "lockBlur",     &ThemeSpec::lockBlur,    0, 1 },
    { "lockDim",      &ThemeSpec::lockDim,     0, 80 },
};

struct EnumKey { const char* key; int ThemeSpec::*m; const char* const* names; int n; };
const EnumKey ENUM_KEYS[] = {
    { "caption",       &ThemeSpec::capStyle,      CAP_KEYS,   CAP_STYLE_COUNT },
    { "material",      &ThemeSpec::material,      MAT_KEYS,   MAT_COUNT },
    { "skin",          &ThemeSpec::skin,          SKIN_KEYS,  SKIN_COUNT },
    { "icons",         &ThemeSpec::iconSet,       ICON_KEYS,  5 },
    { "font",          &ThemeSpec::fontFamily,    FONT_KEYS,  2 },
    { "panel",         &ThemeSpec::barPos,        POS_KEYS,   4 },
    { "panelAlign",    &ThemeSpec::barAlign,      ALIGN_KEYS, BAR_ALIGN_COUNT },
    { "menuFavorites", &ThemeSpec::menuList,      FAV_KEYS,   2 },
    { "menuSide",      &ThemeSpec::menuSideRight, SIDE_KEYS,  2 },
    { "panelStyle",    &ThemeSpec::barStyle,      BAR_STYLE_KEYS, 3 },
    { "closeEffect",   &ThemeSpec::closeFx,       CLOSE_FX_KEYS, 6 },
    { "cursorTrail",   &ThemeSpec::cursorTrail,   TRAIL_KEYS, 5 },
    { "widgetStyle",   &ThemeSpec::widgetStyle,   WIDGET_STYLE_KEYS, WS_COUNT },
    { "lockLayout",    &ThemeSpec::lockLayout,    LOCK_LAYOUT_KEYS, LOCK_LAYOUT_COUNT },
    { "lockBackground", &ThemeSpec::lockBg,       LOCK_BG_KEYS, 3 },
};

struct StrKey { const char* key; u64 off; int cap; };
#define YVAK_STR_KEY(k, f) { k, __builtin_offsetof(ThemeSpec, f), (int)sizeof(ThemeSpec::f) }
const StrKey STR_KEYS[] = {
    YVAK_STR_KEY("name", name), YVAK_STR_KEY("author", author), YVAK_STR_KEY("description", desc),
    YVAK_STR_KEY("wallpaper", wallpaper), YVAK_STR_KEY("image", image),
    YVAK_STR_KEY("startIcon", startIcon), YVAK_STR_KEY("startLabel", startLabel),
    YVAK_STR_KEY("lockImage", lockImage),
};
#undef YVAK_STR_KEY

// Кнопки окна в чужих темах называют по-разному, принимаю привычные слова.
int captionAlias(const char* v) {
    if (same(v, "classic") || same(v, "square")) return CAP_BOX;
    if (same(v, "flat")) return CAP_PLAIN;
    if (same(v, "circle")) return CAP_ROUND;
    return -1;
}

bool specString(ThemeSpec& s, const char* k, const char* v) {
    for (const StrKey& sk : STR_KEYS) {
        if (!same(k, sk.key)) continue;
        copyTo((char*)&s + sk.off, sk.cap, v, sk.cap);
        return true;
    }
    return false;
}

bool specColor(ThemeSpec& s, const char* k, const char* v) {
    if (same(k, "accent")) { if (parseColor(v, s.accent)) s.hasAccent = true; return true; }
    for (int c = 0; c < THEME_COLORS; ++c) {
        if (!same(k, SLOTS[c].k.key)) continue;
        if (parseColor(v, s.colors[c])) s.colorMask |= 1u << c;
        return true;
    }
    return false;
}

void specNumber(ThemeSpec& s, const char* k, const char* v) {
    for (const EnumKey& e : ENUM_KEYS) {
        if (!same(k, e.key)) continue;
        int idx = keyIndex(e.names, e.n, v);
        if (idx < 0 && e.names == CAP_KEYS) idx = captionAlias(v);
        s.*(e.m) = idx;
        return;
    }
    int n = 0;
    if (!parseInt(v, n)) return;
    for (const IntKey& ik : INT_KEYS)
        if (same(k, ik.key)) { s.*(ik.m) = iclamp(n, ik.lo, ik.hi); return; }
}

void specLine(ThemeSpec& s, const char* text, int i, int eq, int e) {
    char k[32], v[160];
    int ks = i, kn = eq - i, vs = eq + 1, ve = e;
    while (kn > 0 && (text[ks] == ' ' || text[ks] == '\t')) { ++ks; --kn; }
    while (kn > 0 && (text[ks + kn - 1] == ' ' || text[ks + kn - 1] == '\t')) --kn;
    while (vs < ve && (text[vs] == ' ' || text[vs] == '\t')) ++vs;
    while (ve > vs && (text[ve - 1] == ' ' || text[ve - 1] == '\t' || text[ve - 1] == '\r')) --ve;
    copyTo(k, sizeof(k), text + ks, kn);
    copyTo(v, sizeof(v), text + vs, ve - vs);
    if (!specString(s, k, v) && !specColor(s, k, v)) specNumber(s, k, v);
}
}

const char* materialName(int i) { return MAT_NAMES[iclamp(i, 0, MAT_COUNT - 1)]; }
const char* materialKey(int i) { return MAT_KEYS[iclamp(i, 0, MAT_COUNT - 1)]; }
const char* capStyleName(int i) { return CAP_NAMES[iclamp(i, 0, CAP_STYLE_COUNT - 1)]; }
const ThemeColorKey& themeColorKey(int i) { return SLOTS[iclamp(i, 0, THEME_COLORS - 1)].k; }
Color themeColorGet(const Theme& t, int i) { return t.*(SLOTS[iclamp(i, 0, THEME_COLORS - 1)].m); }

void themeSpecClear(ThemeSpec& s) {
    u8* b = (u8*)&s;
    for (u64 i = 0; i < sizeof(s); ++i) b[i] = 0;
    for (const IntKey& ik : INT_KEYS) s.*(ik.m) = -1;
    for (const EnumKey& e : ENUM_KEYS) s.*(e.m) = -1;
}

namespace {
int ThemeSpec::* const PANEL_FIELDS[] = {
    &ThemeSpec::barPos, &ThemeSpec::barSize, &ThemeSpec::barLength, &ThemeSpec::barAlign, &ThemeSpec::barFloat,
    &ThemeSpec::barGap, &ThemeSpec::barRadius, &ThemeSpec::barOpacity, &ThemeSpec::barHide, &ThemeSpec::barCenter,
    &ThemeSpec::menuList, &ThemeSpec::menuSideRight, &ThemeSpec::menuSort, &ThemeSpec::startSize,
    &ThemeSpec::barStyle,
};
}

bool themeSpecHasPanel(const ThemeSpec& s) {
    for (auto m : PANEL_FIELDS) if (s.*m >= 0) return true;
    return s.startIcon[0] || s.startLabel[0];
}

void themeSpecClearPanel(ThemeSpec& s) {
    for (auto m : PANEL_FIELDS) s.*m = -1;
    s.startIcon[0] = 0;
    s.startLabel[0] = 0;
}

// Строка без "=" темой не считается: так спокойно проходят и комментарии с "#"
// или ";", и заголовки разделов "[panel]", если кто-то пишет файл как ini.
bool themeSpecParse(const char* text, int len, ThemeSpec& s) {
    themeSpecClear(s);
    if (!text || len <= 0) return false;
    int i = 0;
    while (i < len) {
        int e = i;
        while (e < len && text[e] != '\n') ++e;
        int eq = i;
        while (eq < e && text[eq] != '=') ++eq;
        int first = i;
        while (first < eq && (text[first] == ' ' || text[first] == '\t')) ++first;
        bool comment = text[first] == '#' || text[first] == ';' || text[first] == '[';
        if (eq < e && !comment) specLine(s, text, i, eq, e);
        i = e + 1;
    }
    return s.name[0] != 0;
}

namespace {
struct Out {
    char* p; int cap; int n;
    void ch(char c) { if (n < cap - 1) p[n++] = c; }
    void str(const char* s) { for (; *s; ++s) ch(*s == '\n' || *s == '\r' ? ' ' : *s); }
    void num(int v) {
        char t[12]; int k = 0;
        if (v < 0) { ch('-'); v = -v; }
        do { t[k++] = (char)('0' + v % 10); v /= 10; } while (v);
        while (k) ch(t[--k]);
    }
    void kv(const char* k, const char* v) { str(k); ch('='); str(v); ch('\n'); }
    void ki(const char* k, int v) { if (v < 0) return; str(k); ch('='); num(v); ch('\n'); }
    void col(const char* k, Color c) {
        static const char H[] = "0123456789abcdef";
        str(k); str("=#");
        u32 a = c >> 24;
        u32 v = a == 255 ? (c & 0xFFFFFF) : ((c & 0xFFFFFF) << 8 | a);
        int digits = a == 255 ? 6 : 8;
        for (int i = digits - 1; i >= 0; --i) ch(H[(v >> (i * 4)) & 15]);
        ch('\n');
    }
};
}

int themeSpecWrite(const ThemeSpec& s, char* out, int cap) {
    if (!out || cap <= 0) return 0;
    Out o{ out, cap, 0 };
    for (const StrKey& sk : STR_KEYS) {
        const char* v = (const char*)&s + sk.off;
        if (v[0] || same(sk.key, "name")) o.kv(sk.key, v);
    }
    if (s.hasAccent) o.col("accent", s.accent);
    for (const IntKey& ik : INT_KEYS) o.ki(ik.key, s.*(ik.m));
    for (const EnumKey& e : ENUM_KEYS) {
        int v = s.*(e.m);
        if (v >= 0 && v < e.n) o.kv(e.key, e.names[v]);
    }
    for (int i = 0; i < THEME_COLORS; ++i) if (s.colorMask & (1u << i)) o.col(SLOTS[i].k.key, s.colors[i]);
    out[o.n] = 0;
    return o.n;
}

void themeBuild(Theme& t, bool dark, int accent, const ThemeSpec* sp) {
    if (sp && sp->dark >= 0) dark = sp->dark != 0;
    t.dark = dark;
    Color a = rgb(dark ? ACCENTS[iclamp(accent, 0, ACCENT_COUNT - 1)].dark : ACCENTS[iclamp(accent, 0, ACCENT_COUNT - 1)].light);
    if (sp && sp->hasAccent) a = sp->accent;
    t.accent = a;
    t.accentHover = lighten(a, dark ? 28 : -22);
    t.accentPressed = lighten(a, dark ? -30 : -45);

    u32 lum = ((a >> 16) & 255) * 3 + ((a >> 8) & 255) * 6 + (a & 255);
    t.onAccent = lum > 1350 ? rgb(0x161B26) : rgb(0xFFFFFF);
    t.accentSoft = withAlpha(a, dark ? 46 : 38);
    if (dark) {
        t.window    = rgb(0x1D2433);
        t.sidebar   = rgb(0x182030);
        t.card      = rgb(0x253046);
        t.hover     = rgb(0x2C3850);
        t.pressed   = rgb(0x222C40);
        t.selected  = rgb(0x2F3B55);
        t.border    = rgb(0xE9DFC9);
        t.divider   = rgba(0xE9DFC9, 60);
        t.titlebar  = rgb(0x1D2433);
        t.titleActive = rgb(0x253046);
        t.taskbar   = rgb(0x1A2130);
        t.menu      = rgb(0x1F2738);
        t.tooltip   = rgb(0xE9DFC9);
        t.text      = rgb(0xF3EBDA);
        t.textDim   = rgb(0xB9B3A6);
        t.textFaint = rgb(0x7D8494);
        t.textOnDark = rgb(0xF3EBDA);
        t.danger    = rgb(0xF0604B);
        t.success   = rgb(0x4CC88A);
        t.warning   = rgb(0xF4BC3A);
        t.info      = rgb(0x5C9CF0);
        t.selText   = withAlpha(a, 110);
        t.scroll    = rgb(0xE9DFC9);
        t.shadow    = rgba(0x000000, 120);
        t.ink       = rgb(0xE9DFC9);
        t.inkSoft   = rgb(0x8A8C92);
        t.hardShadow = rgb(0x07090E);
        t.highlight = withAlpha(a, 70);
    } else {
        t.window    = rgb(0xFBF7EE);
        t.sidebar   = rgb(0xF3EBDA);
        t.card      = rgb(0xFFFFFF);
        t.hover     = rgb(0xF0E6D2);
        t.pressed   = rgb(0xE6D9C0);
        t.selected  = rgb(0xF6DFC9);
        t.border    = rgb(0x161B26);
        t.divider   = rgba(0x161B26, 40);
        t.titlebar  = rgb(0xFBF7EE);
        t.titleActive = rgb(0xF3EBDA);
        t.taskbar   = rgb(0xFBF7EE);
        t.menu      = rgb(0xFFFDF8);
        t.tooltip   = rgb(0x161B26);
        t.text      = rgb(0x161B26);
        t.textDim   = rgb(0x4F5766);
        t.textFaint = rgb(0x8C8F98);
        t.textOnDark = rgb(0xF3EBDA);
        t.danger    = rgb(0xD8432F);
        t.success   = rgb(0x1F8A57);
        t.warning   = rgb(0xB8800F);
        t.info      = rgb(0x2F62C8);
        t.selText   = withAlpha(a, 90);
        t.scroll    = rgb(0x161B26);
        t.shadow    = rgba(0x161B26, 80);
        t.ink       = rgb(0x161B26);
        t.inkSoft   = rgb(0x6B6F78);
        t.hardShadow = rgb(0x161B26);
        t.highlight = withAlpha(a, 60);
    }
    t.borderPx = 2;
    t.shadowWin = 6;
    t.shadowBtn = 3;
    t.capStyle = CAP_BOX;
    t.capLeft = false;
    t.bevel = false;
    t.skin = SKIN_NONE;
    t.shadowSoft = 0;
    t.shadowTint = t.shadow;
    t.titleCenter = false;
    t.material = MAT_NONE;
    t.matAlpha = 255;
    t.blur = 12;
    t.titleText = t.barText = t.text;
    if (!sp) { t.border = t.ink; return; }

    // Сначала цвета, потом всё, что из них выводится: иначе полупрозрачные
    // версии разъезжаются с основными.
    for (int i = 0; i < THEME_COLORS; ++i) if (sp->colorMask & (1u << i)) t.*(SLOTS[i].m) = sp->colors[i];
    t.textOnDark = t.text;
    // Не задано темой - идут за основным текстом, каким бы он ни вышел.
    if (!(sp->colorMask & SLOT_TITLE_TEXT)) t.titleText = t.text;
    if (!(sp->colorMask & SLOT_BAR_TEXT)) t.barText = t.text;
    if (sp->border >= 0) t.borderPx = sp->border;
    if (sp->shadowWin >= 0) t.shadowWin = sp->shadowWin;
    if (sp->shadowBtn >= 0) t.shadowBtn = sp->shadowBtn;
    if (sp->capStyle >= 0) t.capStyle = sp->capStyle;
    if (sp->capLeft >= 0) t.capLeft = sp->capLeft != 0;
    if (sp->bevel >= 0) t.bevel = sp->bevel != 0;
    if (sp->skin >= 0) t.skin = sp->skin;
    if (sp->shadowSoft >= 0) t.shadowSoft = sp->shadowSoft;
    t.shadowTint = t.skin == SKIN_ZEN ? rgba(0x2B4A3E, 92) : rgba(0x000814, 150);
    if (sp->titleCenter >= 0) t.titleCenter = sp->titleCenter != 0;
    if (sp->material >= 0) t.material = sp->material;
    if (sp->matAlpha >= 0) t.matAlpha = (u32)sp->matAlpha;
    if (sp->blur >= 0) t.blur = sp->blur;
    t.border = t.ink;
}

namespace {
bool g_wallAccent = false, g_wallDark = false, g_wallOk = false, g_wallHasAcc = false;
u32 g_wallBase = 0, g_wallAcc = 0;
int g_wallLum = 128;

void setAccentDerived(Theme& t, Color a) {
    bool dark = t.dark;
    t.accent = a;
    t.accentHover = lighten(a, dark ? 28 : -22);
    t.accentPressed = lighten(a, dark ? -30 : -45);
    u32 lum = ((a >> 16) & 255) * 3 + ((a >> 8) & 255) * 6 + (a & 255);
    t.onAccent = lum > 1350 ? rgb(0x161B26) : rgb(0xFFFFFF);
    t.accentSoft = withAlpha(a, dark ? 46 : 38);
    t.selText = withAlpha(a, dark ? 110 : 90);
    t.highlight = withAlpha(a, dark ? 70 : 60);
}

// Поверхности в оттенке обоев, светлота от темы. Насыщенность по месту: панель и
// заголовки заметнее, само окно и карточки чуть-чуть, иначе текст спорит с фоном.
void applyWall(Theme& t) {
    if (!g_wallAccent || !g_wallOk) return;
    if (g_wallHasAcc) setAccentDerived(t, rgb(wallcolor::uiAccent(g_wallAcc, t.dark)));
    auto tn = [&](Color& c, int sat) { c = (c & 0xFF000000u) | wallcolor::tint(c, g_wallBase, sat); };
    bool d = t.dark;
    tn(t.window, d ? 45 : 70);
    tn(t.sidebar, d ? 55 : 90);
    if (d) tn(t.card, 50);
    tn(t.hover, d ? 60 : 90);
    tn(t.pressed, d ? 55 : 90);
    tn(t.titlebar, d ? 60 : 90);
    tn(t.titleActive, d ? 70 : 110);
    tn(t.taskbar, d ? 75 : 100);
    tn(t.menu, d ? 50 : 60);
}
}

void setWallColors(bool wallAccent, bool wallDark) { g_wallAccent = wallAccent; g_wallDark = wallDark; setTheme(g_dark, g_accent); }
bool wallAccentOn() { return g_wallAccent; }
bool wallDarkOn() { return g_wallDark; }
bool wallPaletteReady() { return g_wallOk; }
void setWallPalette(u32 base, u32 accent, bool hasAccent, int lum) {
    g_wallOk = true; g_wallBase = base; g_wallAcc = accent; g_wallHasAcc = hasAccent; g_wallLum = lum;
    if (g_wallAccent || g_wallDark) setTheme(g_dark, g_accent);
}
Color wallAccentPreview() {
    if (!g_wallOk || !g_wallHasAcc) return rgb(0x8C8F98);
    return rgb(wallcolor::uiAccent(g_wallAcc, g_theme.dark));
}

namespace {
bool g_contrast = false;
void applyHighContrast(Theme& t) {
    const Color black = rgb(0x000000), white = rgb(0xFFFFFF), yellow = rgb(0xFFE600), cyan = rgb(0x3FF2FF);
    t.dark = true;
    t.window = t.sidebar = t.card = t.titlebar = t.titleActive = t.taskbar = t.menu = t.tooltip = black;
    t.text = t.textDim = t.textFaint = t.textOnDark = t.titleText = t.barText = white;
    t.ink = t.inkSoft = t.border = t.divider = white;
    t.accent = t.accentHover = t.accentPressed = yellow;
    t.onAccent = black;
    t.accentSoft = t.selected = t.selText = rgb(0x5A4F00);
    t.hover = t.pressed = rgb(0x333333);
    t.hardShadow = black;
    t.danger = rgb(0xFF7A7A); t.success = rgb(0x5CFF7A); t.warning = yellow; t.info = cyan;
    t.scroll = white;
    t.material = 0; t.matAlpha = 255; t.bevel = false; t.skin = 0;
    t.borderPx = imax(t.borderPx, 3);
}
}
bool highContrast() { return g_contrast; }
void setHighContrast(bool on) {
    if (on == g_contrast) return;
    g_contrast = on;
    if (g_fontsReady) setTheme(g_dark, g_accent);
}

void setTheme(bool dark, int accent) {
    const ThemeSpec* sp = g_hasSpec ? &g_spec : nullptr;
    g_dark = sp && sp->dark >= 0 ? sp->dark != 0 : dark;
    g_accent = iclamp(accent, 0, ACCENT_COUNT - 1);
    // "По обоям" решает только при показе: выбор человека (g_dark) не затирается,
    // и после выключения подстройки тема возвращается как была.
    bool shownDark = g_wallDark && g_wallOk && !(sp && sp->dark >= 0) ? g_wallLum < 118 : g_dark;
    themeBuild(g_theme, shownDark, g_accent, sp);
    applyWall(g_theme);
    if (g_contrast) applyHighContrast(g_theme);
    RADIUS = sp && sp->radius >= 0 ? sp->radius : 10;
    RADIUS_S = sp && sp->radiusS >= 0 ? sp->radiusS : (RADIUS * 7 + 5) / 10;
    RADIUS_L = sp && sp->radiusL >= 0 ? sp->radiusL : imin(16, (RADIUS * 14 + 5) / 10);
    TITLE_H = sp && sp->titleH >= 0 ? sp->titleH : 44;
    FRAME_B = sp && sp->frame >= 0 ? sp->frame : 0;
    Painter::setStrokeScale(g_theme.borderPx);
    // Шрифты пересобираю, только если тема их действительно меняет: до запуска
    // рабочего стола таблица начертаний ещё не готова.
    int family = sp && sp->fontFamily >= 0 ? sp->fontFamily : 0;
    int size = sp && sp->fontSize >= 0 ? sp->fontSize : FONT_SIZE_BASE;
    if (g_fontsReady && (family != g_fontFamily || size != g_fontSize)) fontsSetup();
    ++g_gen;
}

void setThemeSpec(const ThemeSpec* spec) {
    g_hasSpec = spec != nullptr;
    if (spec) g_spec = *spec;
    setTheme(g_dark, g_accent);
}
const ThemeSpec* themeSpec() { return g_hasSpec ? &g_spec : nullptr; }

namespace {
const Theme* g_over = nullptr;
int g_overOwner = -1;
int (*g_whoAmI)() = nullptr;
}
void setThreadQuery(int (*whoAmI)()) { g_whoAmI = whoAmI; }
void pushThemeOverride(const Theme* t) {
    if (!g_whoAmI) return;
    g_overOwner = g_whoAmI();
    g_over = t;
}
void popThemeOverride() { g_over = nullptr; g_overOwner = -1; }

const Theme& theme() {
    if (g_over && g_whoAmI && g_whoAmI() == g_overOwner) return *g_over;
    return g_theme;
}
bool themeDark() { return g_dark; }
int themeAccent() { return g_accent; }
u32 themeGeneration() { return g_gen; }

// Тема двигает только текст интерфейса (до заголовков окон). Крупные надписи
// и моноширинный шрифт редакторов остаются своими: они подобраны под вёрстку.
void setUiFont(int family) {
    if (family == g_uiFont) return;
    g_uiFont = family;
    if (g_fontsReady) fontsSetup();
    ++g_gen;
}

void fontsSetup() {
    Fonts& f = g_fonts;
    g_fontFamily = g_hasSpec && g_spec.fontFamily >= 0 ? g_spec.fontFamily : 0;
    g_fontSize = g_hasSpec && g_spec.fontSize >= 0 ? g_spec.fontSize : FONT_SIZE_BASE;
    g_fontsReady = true;
    int fam = g_uiFont ? g_uiFont : g_fontFamily ? MONO : SANS;
    int d = g_fontSize - FONT_SIZE_BASE;
    f.caption  = font(12 + d, REGULAR, fam);
    f.small    = font(13 + d, REGULAR, fam);
    f.body     = font(14 + d, REGULAR, fam);
    f.bodyMed  = font(14 + d, MEDIUM, fam);
    f.bodySemi = font(14 + d, SEMIBOLD, fam);
    f.display  = font(48, LIGHT);
    f.huge     = font(120, THIN);
    f.mono     = font(14, REGULAR, MONO);
    f.monoBold = font(14, BOLD, MONO);
    f.windowTitle = font(14 + d, BOLD, fam);
    f.bold     = font(14 + d, BOLD, fam);
    f.headerBold = font(32, BOLD);
    f.giant    = font(56, 800);
    f.title    = font(20, BOLD, fam);
    f.header   = font(28, BOLD, fam);
    f.sub      = font(16 + d, BOLD, fam);
}

const Fonts& fonts() { return g_fonts; }
}
