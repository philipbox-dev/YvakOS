// ЫвакОС - скриптовая настройка системы. Эти функции вообще не попадают в обычное
// приложение: их получают только разрешение permissions=desk и папка ~/Автозапуск.
#include "app.hpp"
#include "deskapi.hpp"
#include "../desk/applist.hpp"
#include "../desk/desk.hpp"
#include "../desk/themes.hpp"
#include "../desk/widgets_ext.hpp"
#include "../drivers/keyboard.hpp"
#include "../mem/heap.hpp"
#include "../lib/string.h"

namespace yvak::js {
using namespace yvak::ui;
using namespace yvak::desk;
namespace {
constexpr int MAX_HOTKEYS = 32, MAX_THEME_TEXT = 8192;
struct Hotkey { void* app; u8 mods; u16 key; int id; };
Hotkey g_keys[MAX_HOTKEYS];
int g_nkeys = 0;

#define NATIVE(n) JSValue n(JSContext* ctx, JSValueConst, int argc, JSValueConst* argv)
#define ARG(i) (argc > (i) ? argv[i] : JS_UNDEFINED)

// Конфиг принимает короткие строки, поэтому буфер на стеке, а не на куче.
void strArg(JSContext* ctx, JSValueConst v, char* out, int cap) {
    const char* s = JS_ToCString(ctx, v);
    int k = 0;
    if (s) for (; s[k] && k < cap - 1; ++k) out[k] = s[k];
    out[k] = 0;
    if (s) JS_FreeCString(ctx, s);
}

int intProp(JSContext* ctx, JSValueConst o, const char* key, int def) {
    JSValue v = JS_GetPropertyStr(ctx, o, key);
    int r = def;
    if (JS_IsNumber(v)) JS_ToInt32(ctx, &r, v);
    else if (JS_IsBool(v)) r = JS_ToBool(ctx, v);
    JS_FreeValue(ctx, v);
    return r;
}

NATIVE(dThemes) {
    (void)argc; (void)argv;
    themesRefresh();
    JSValue arr = JS_NewArray(ctx);
    for (int i = 0; i < themeCount(); ++i) {
        const ThemeEntry* e = themeAt(i);
        JSValue o = JS_NewObject(ctx);
        JS_SetPropertyStr(ctx, o, "id", JS_NewString(ctx, e->id));
        JS_SetPropertyStr(ctx, o, "name", JS_NewString(ctx, e->name));
        JS_SetPropertyStr(ctx, o, "author", JS_NewString(ctx, e->author));
        JS_SetPropertyUint32(ctx, arr, (u32)i, o);
    }
    return arr;
}
NATIVE(dThemeCur) { (void)argc; (void)argv; return JS_NewString(ctx, themeCurrentId()); }
NATIVE(dThemeApply) {
    char id[200];
    strArg(ctx, ARG(0), id, sizeof(id));
    return JS_NewBool(ctx, themeApply(id));
}

// Правка поверх текущей темы: дописываю новые строки к её тексту, разбор идёт
// сверху вниз, и последнее значение побеждает.
NATIVE(dThemeSet) {
    const ThemeSpec* cur = themeSpec();
    if (!cur) return JS_FALSE;
    char* buf = (char*)heap::kmalloc(MAX_THEME_TEXT);
    if (!buf) return JS_FALSE;
    int n = themeSpecWrite(*cur, buf, MAX_THEME_TEXT - 2048);
    strArg(ctx, ARG(0), buf + n, 2048);
    ThemeSpec s;
    bool ok = themeSpecParse(buf, (int)strlen(buf), s);
    heap::kfree(buf);
    if (ok) themePreviewSpec(&s);
    return JS_NewBool(ctx, ok);
}
NATIVE(dThemeSave) {
    const ThemeSpec* cur = themeSpec();
    if (!cur) return JS_FALSE;
    ThemeSpec s = *cur;
    strArg(ctx, ARG(0), s.name, sizeof(s.name));
    char id[200];
    return JS_NewBool(ctx, themeSaveUser(s, id, sizeof(id)) && themeApply(id));
}

NATIVE(dPanelGet) {
    (void)argc; (void)argv;
    const BarLook& l = taskbarLook();
    static const char* const POS[4] = { "bottom", "top", "left", "right" };
    JSValue o = JS_NewObject(ctx);
    JS_SetPropertyStr(ctx, o, "pos", JS_NewString(ctx, POS[iclamp(l.pos, 0, 3)]));
    JS_SetPropertyStr(ctx, o, "size", JS_NewInt32(ctx, l.size));
    JS_SetPropertyStr(ctx, o, "length", JS_NewInt32(ctx, l.length));
    JS_SetPropertyStr(ctx, o, "hide", JS_NewBool(ctx, l.hide));
    JS_SetPropertyStr(ctx, o, "floating", JS_NewBool(ctx, l.floating));
    JS_SetPropertyStr(ctx, o, "center", JS_NewBool(ctx, l.center));
    JS_SetPropertyStr(ctx, o, "seconds", JS_NewBool(ctx, l.seconds));
    JS_SetPropertyStr(ctx, o, "date", JS_NewBool(ctx, l.date));
    return o;
}
NATIVE(dPanelSet) {
    BarLook l = taskbarLook();
    JSValueConst o = ARG(0);
    JSValue pos = JS_GetPropertyStr(ctx, o, "pos");
    if (JS_IsString(pos)) {
        char p[12];
        strArg(ctx, pos, p, sizeof(p));
        l.pos = !strcmp(p, "top") ? 1 : !strcmp(p, "left") ? 2 : !strcmp(p, "right") ? 3 : 0;
    }
    JS_FreeValue(ctx, pos);
    l.size = iclamp(intProp(ctx, o, "size", l.size), 36, 96);
    l.length = iclamp(intProp(ctx, o, "length", l.length), 30, 100);
    l.hide = intProp(ctx, o, "hide", l.hide);
    l.floating = intProp(ctx, o, "floating", l.floating);
    l.center = intProp(ctx, o, "center", l.center);
    l.seconds = intProp(ctx, o, "seconds", l.seconds);
    l.date = intProp(ctx, o, "date", l.date);
    setTaskbarLook(l);
    return JS_TRUE;
}

NATIVE(dWalls) {
    (void)argc; (void)argv;
    JSValue arr = JS_NewArray(ctx);
    for (int i = 0; i < wallpaperCount(); ++i) JS_SetPropertyUint32(ctx, arr, (u32)i, JS_NewString(ctx, wallpaperName(i)));
    return arr;
}
NATIVE(dWallSet) {
    char n[64];
    strArg(ctx, ARG(0), n, sizeof(n));
    for (int i = 0; i < wallpaperCount(); ++i)
        if (!strcmp(wallpaperName(i), n)) { setWallpaper(i); return JS_TRUE; }
    return JS_FALSE;
}

NATIVE(dWidgetKinds) {
    (void)argc; (void)argv;
    JSValue arr = JS_NewArray(ctx);
    for (int i = 0; i < widgetKindCount(); ++i) {
        const WidgetInfo* w = widgetKindAt(i);
        JSValue o = JS_NewObject(ctx);
        JS_SetPropertyStr(ctx, o, "kind", JS_NewInt32(ctx, w->kind));
        JS_SetPropertyStr(ctx, o, "name", JS_NewString(ctx, w->name));
        JS_SetPropertyUint32(ctx, arr, (u32)i, o);
    }
    return arr;
}
NATIVE(dWidgetAdd) {
    int kind = -1;
    if (JS_IsNumber(ARG(0))) JS_ToInt32(ctx, &kind, ARG(0));
    else {
        char n[64];
        strArg(ctx, ARG(0), n, sizeof(n));
        for (int i = 0; i < widgetKindCount(); ++i) if (!strcmp(widgetKindAt(i)->name, n)) kind = widgetKindAt(i)->kind;
    }
    if (kind < 0) return JS_FALSE;
    desktopAddWidget(kind, wm::cursorPos());
    return JS_TRUE;
}

NATIVE(dLaunch) {
    char id[32], arg[200];
    strArg(ctx, ARG(0), id, sizeof(id));
    strArg(ctx, ARG(1), arg, sizeof(arg));
    return JS_NewBool(ctx, desk::launch(id, arg[0] ? arg : nullptr) != nullptr);
}
NATIVE(dCfgGet) {
    char k[48], d[160];
    strArg(ctx, ARG(0), k, sizeof(k));
    strArg(ctx, ARG(1), d, sizeof(d));
    // Хэши паролей скрипту тоже не нужны: по ним пароль подбирается дома.
    if (!strncmp(k, "pass", 4)) return JS_NewString(ctx, d);
    return JS_NewString(ctx, cfg(k, d));
}
NATIVE(dCfgSet) {
    char k[48], v[160];
    strArg(ctx, ARG(0), k, sizeof(k));
    strArg(ctx, ARG(1), v, sizeof(v));
    // Пароль пользователя скрипту не отдаём: стереть его значит войти без него.
    // pass, pass@логин и pass.owner - всё про пароли.
    if (!strncmp(k, "pass", 4)) return JS_FALSE;
    setCfg(k, v);
    desktopRepaint();
    return JS_TRUE;
}

// "Ctrl+Alt+K", "Win+F5": части через плюс, последняя сама клавиша.
bool parseCombo(const char* s, u8& mods, u16& key) {
    using namespace keyboard;
    mods = 0; key = 0;
    while (*s) {
        char part[12]; int k = 0;
        while (*s && *s != '+' && k < 11) part[k++] = *s++;
        part[k] = 0;
        if (*s == '+') ++s;
        if (!strcmp(part, "Ctrl")) mods |= M_CTRL;
        else if (!strcmp(part, "Alt")) mods |= M_ALT;
        else if (!strcmp(part, "Shift")) mods |= M_SHIFT;
        else if (!strcmp(part, "Win")) mods |= M_SUPER;
        else if (part[0] == 'F' && part[1] >= '1' && part[1] <= '9') {
            int n = part[2] ? 10 + (part[2] - '0') : part[1] - '0';
            key = (u16)(K_F1 + n - 1);
        }
        else if (k == 1) key = (u16)(part[0] >= 'A' && part[0] <= 'Z' ? part[0] + 32 : part[0]);
        else return false;
    }
    return key != 0;
}

NATIVE(dHotkey) {
    if (g_nkeys >= MAX_HOTKEYS) return JS_FALSE;
    char c[40];
    strArg(ctx, ARG(0), c, sizeof(c));
    Hotkey h{};
    h.app = JS_GetContextOpaque(ctx);
    JS_ToInt32(ctx, &h.id, ARG(1));
    if (!parseCombo(c, h.mods, h.key)) return JS_ThrowTypeError(ctx, "не понял сочетание клавиш");
    g_keys[g_nkeys++] = h;
    return JS_TRUE;
}

const JSCFunctionListEntry DESK_API[] = {
    JS_CFUNC_DEF("dThemes", 0, dThemes), JS_CFUNC_DEF("dThemeCur", 0, dThemeCur), JS_CFUNC_DEF("dThemeApply", 1, dThemeApply),
    JS_CFUNC_DEF("dThemeSet", 1, dThemeSet), JS_CFUNC_DEF("dThemeSave", 1, dThemeSave),
    JS_CFUNC_DEF("dPanelGet", 0, dPanelGet), JS_CFUNC_DEF("dPanelSet", 1, dPanelSet),
    JS_CFUNC_DEF("dWalls", 0, dWalls), JS_CFUNC_DEF("dWallSet", 1, dWallSet),
    JS_CFUNC_DEF("dWidgetKinds", 0, dWidgetKinds), JS_CFUNC_DEF("dWidgetAdd", 1, dWidgetAdd),
    JS_CFUNC_DEF("dLaunch", 2, dLaunch), JS_CFUNC_DEF("dCfgGet", 2, dCfgGet), JS_CFUNC_DEF("dCfgSet", 2, dCfgSet),
    JS_CFUNC_DEF("dHotkey", 2, dHotkey),
};
}

void installDeskApi(JSContext* ctx, JSValue api, void*) {
    JS_SetPropertyFunctionList(ctx, api, DESK_API, sizeof(DESK_API) / sizeof(DESK_API[0]));
}

void deskApiForget(void* app) {
    int k = 0;
    for (int i = 0; i < g_nkeys; ++i) if (g_keys[i].app != app) g_keys[k++] = g_keys[i];
    g_nkeys = k;
}

bool deskApiHolds(void* app) {
    for (int i = 0; i < g_nkeys; ++i) if (g_keys[i].app == app) return true;
    return false;
}

bool deskHotkey(const KeyEvent& e) {
    u8 mods = e.mods & (keyboard::M_CTRL | keyboard::M_ALT | keyboard::M_SHIFT | keyboard::M_SUPER);
    u16 key = e.key >= 'A' && e.key <= 'Z' ? (u16)(e.key + 32) : e.key;
    for (int i = 0; i < g_nkeys; ++i) {
        if (g_keys[i].mods != mods || g_keys[i].key != key) continue;
        appHotkey(g_keys[i].app, g_keys[i].id);
        return true;
    }
    return false;
}
}
