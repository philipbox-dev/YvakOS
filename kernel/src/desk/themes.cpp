// ЫвакОС - менеджер тем: встроенные плюс файлы *.ytheme из ~/Темы. Тема может
// быть файлом или папкой с theme.ini, тогда рядом лежат её картинки.
#include "../ui/locale.hpp"
#include "../profile.hpp"
#include "applist.hpp"
#include "fileutil.hpp"
#include "themes.hpp"
#include "start_button.hpp"
#include "settings_pages.hpp"
#include "../ui/icons.hpp"
#include "../lib/string.h"

namespace yvak::desk {
namespace {
constexpr int MAX_THEMES = 128;
constexpr int MAX_TEXT = 8192;
const char* const USER_DIR = "Темы";

ThemeEntry g_list[MAX_THEMES];
int g_n = 0;

bool eq(const char* a, const char* b) { while (*a && *a == *b) { ++a; ++b; } return *a == *b; }
void scopy(char* d, const char* s, int cap) { int i = 0; if (s) for (; s[i] && i < cap - 1; ++i) d[i] = s[i]; d[i] = 0; }
void scat(char* d, const char* s, int cap) { int i = 0; while (d[i] && i < cap - 1) ++i; scopy(d + i, s, cap - i); }

bool readSpecFile(fs::Node* f, ThemeSpec& out) {
    int len = 0;
    char* d = readAll(f, &len);
    if (!d) return false;
    bool ok = len < MAX_TEXT && themeSpecParse(d, len, out);
    freeBytes(d);
    return ok;
}

// Картинки темы пишутся относительно самой темы, иначе пакет не переносится.
void fixOnePath(char* path, int cap, const char* dir) {
    if (!path[0] || path[0] == '/') return;
    char full[160];
    scopy(full, dir, sizeof(full));
    scat(full, "/", sizeof(full));
    scat(full, path, sizeof(full));
    scopy(path, full, cap);
}
void fixImagePath(ThemeSpec& s, const char* dir) {
    fixOnePath(s.image, sizeof(s.image), dir);
    fixOnePath(s.lockImage, sizeof(s.lockImage), dir);
}

void addEntry(const char* id, const ThemeSpec& s, const char* path, bool builtin) {
    if (g_n >= MAX_THEMES) return;
    ThemeEntry& e = g_list[g_n++];
    scopy(e.id, id, sizeof(e.id));
    // Имена своих тем переводим, чужую тему называем так, как назвал автор.
    scopy(e.name, builtin && ui::locale::english ? ui::locale::lookup(s.name) : s.name, sizeof(e.name));
    scopy(e.author, s.author, sizeof(e.author));
    scopy(e.path, path, sizeof(e.path));
    e.builtin = builtin;
}

fs::Node* themeFile(fs::Node* c) {
    if (!hasExt(c->name, ".ytheme")) return nullptr;
    if (!c->isDir) return c;
    fs::list(c);
    return fs::find(c, "theme.ini");
}

// Тема может нести раскладку: панель, кнопку Пуск и вид меню (как глобальная тема
// Plasma). Трогаю только заданные ключи; настройкой theme.layout = 0 это выключается.
void applyLayout(const ThemeSpec& s) {
    if (!themeSpecHasPanel(s) || !cfgInt("theme.layout", 1)) return;
    BarLook l = taskbarLook();
    if (s.barPos >= 0) l.pos = s.barPos;
    if (s.barSize >= 0) l.size = s.barSize;
    if (s.barLength >= 0) l.length = s.barLength;
    if (s.barFloat >= 0) l.floating = s.barFloat != 0;
    if (s.barHide >= 0) l.hide = s.barHide != 0;
    if (s.barCenter >= 0) l.center = s.barCenter != 0;
    if (s.barAlign >= 0 && s.barCenter < 0) l.center = s.barAlign == 0;
    if (s.barStyle >= 0) l.style = s.barStyle;
    setTaskbarLook(l);
    if (s.startIcon[0]) setStartIconByName(s.startIcon);
    if (s.startLabel[0]) setStartLabel(s.startLabel);
    if (s.menuList >= 0) setCfgInt("start.favlist", s.menuList);
    if (s.menuSideRight >= 0) setCfgInt("start.right", s.menuSideRight);
}

void applySpec(const ThemeSpec* s) {
    setThemeSpec(s);
    themeSyncIcons();
    if (s && s->wallpaper[0]) {
        for (int i = 0; i < wallpaperCount(); ++i)
            if (eq(wallpaperName(i), s->wallpaper)) { setWallpaper(i); break; }
    }
    themeMaterialChanged();
    wm::damageAll();
}
}

void themesRefresh() {
    g_n = 0;
    for (int i = 0; i < themePresetCount(); ++i) {
        ThemeSpec s;
        // Темы других сборок в галерее не показываем: это их лицо, а не выбор (profile.cpp).
        if (!profile::themeAllowed(themePresetId(i))) continue;
        const char* txt = themePresetText(i);
        if (themeSpecParse(txt, (int)strlen(txt), s)) addEntry(themePresetId(i), s, "", true);
    }
    fs::Node* d = userDir(USER_DIR);
    if (!d) return;
    fs::list(d);
    for (fs::Node* c = d->firstChild; c; c = c->nextSibling) {
        fs::Node* f = themeFile(c);
        ThemeSpec s;
        if (!f || !readSpecFile(f, s)) continue;
        char path[200];
        fs::pathOf(c, path, sizeof(path));
        addEntry(path, s, path, false);
    }
}

int themeCount() { if (!g_n) themesRefresh(); return g_n; }
const ThemeEntry* themeAt(int i) { return i >= 0 && i < themeCount() ? &g_list[i] : nullptr; }

bool themeLoad(const char* id, ThemeSpec& out) {
    for (int i = 0; i < themePresetCount(); ++i)
        if (eq(themePresetId(i), id)) {
            const char* txt = themePresetText(i);
            return themeSpecParse(txt, (int)strlen(txt), out);
        }
    fs::Node* c = id[0] ? fs::resolve(id, nullptr) : nullptr;
    fs::Node* f = c ? themeFile(c) : nullptr;
    if (!f || !readSpecFile(f, out)) return false;
    if (c->isDir) fixImagePath(out, id);
    return true;
}

// Поведение из темы: эффект закрытия, след курсора, вид виджетов, экран входа. Пишется
// в обычные настройки, так что человек может поменять любое из этого после темы.
void applyBehavior(const ThemeSpec& s) {
    bool any = false;
    auto put = [&](const char* key, int v) { if (v >= 0) { setCfgInt(key, v); any = true; } };
    put("anim.closeFx", s.closeFx);
    put("cursor.trail", s.cursorTrail);
    put("widget.style", s.widgetStyle);
    put("lock.layout", s.lockLayout);
    put("lock.bg", s.lockBg);
    put("lock.blur", s.lockBlur);
    put("lock.dim", s.lockDim < 0 ? -1 : iclamp((s.lockDim + 10) / 20, 0, 3));   // в теме проценты, в настройке ступени по 20
    if (s.lockImage[0]) { setCfg("lock.image", s.lockImage); any = true; }
    if (!any) return;
    applyLookSettings();
    desktopRepaint();
}

// Прежняя тема могла включить то, о чём новая молчит (Барокко -> Плазма: виджеты
// оставались барочными, за курсором тянулись искры). Такое возвращаем к виду по
// умолчанию, но только если человек не менял настройку после той темы.
namespace {
struct Leftover { const char* key; int ThemeSpec::*field; int def; };
const Leftover LEFTOVERS[] = {
    { "anim.closeFx", &ThemeSpec::closeFx, 0 },     { "cursor.trail", &ThemeSpec::cursorTrail, 0 },
    { "widget.style", &ThemeSpec::widgetStyle, WS_CARD }, { "lock.layout", &ThemeSpec::lockLayout, LOCK_CARDS },
    { "lock.bg", &ThemeSpec::lockBg, 0 },          { "lock.blur", &ThemeSpec::lockBlur, 0 },
};

bool resetLeftovers(const ThemeSpec& prev, const ThemeSpec& next) {
    bool any = false;
    for (const Leftover& l : LEFTOVERS) {
        if (next.*l.field >= 0 || prev.*l.field < 0 || cfgInt(l.key, l.def) != prev.*l.field) continue;
        setCfgInt(l.key, l.def);
        any = true;
    }
    if (prev.barStyle >= 0 && next.barStyle < 0 && cfgInt("theme.layout", 1)) {
        BarLook b = taskbarLook();
        if (b.style == prev.barStyle) { b.style = BAR_STRIP; setTaskbarLook(b); }
    }
    return any;
}
}  // namespace

bool themeApply(const char* id) {
    ThemeSpec s;
    if (!themeLoad(id, s)) return false;
    ThemeSpec prev;
    const char* was = cfg("theme", "");
    bool hadPrev = was[0] && themeLoad(was, prev);
    bool reset = hadPrev && resetLeftovers(prev, s);
    setCfg("theme", id);
    setCfgInt("theme.userAccent", 0);
    applySpec(&s);
    applyLayout(s);
    applyBehavior(s);
    if (reset) { applyLookSettings(); desktopRepaint(); }
    return true;
}

void themePreviewSpec(const ThemeSpec* s) { applySpec(s); }

void themeInit() {
    const char* id = cfg("theme", "");
    if (!id[0]) {
        // Были три стиля, теперь это обычные темы.
        int st = cfgInt("style", 0);
        id = st == 1 ? "myagkiy" : st == 2 ? "ploskiy" : "neobrut";
    }
    ThemeSpec s;
    if (!themeLoad(id, s) && !themeLoad("neobrut", s)) return;
    if (cfgInt("theme.userAccent", 0)) s.hasAccent = false;
    setThemeSpec(&s);
    themeSyncIcons();
}

void themeSyncIcons() {
    const ThemeSpec* s = themeSpec();
    icons::setBreeze(s && s->iconSet == 1);
    // 2 монохром в цвет темы, 3 серые, 4 круглые (iconfilter::Kind на единицу меньше).
    int set = s ? s->iconSet : 0;
    const Theme& t = theme();
    icons::setFilter(set >= 2 ? set - 1 : 0, t.dark ? mix(t.window, rgb(0x000000), 128) : t.ink, t.accent);
}

bool themeHasOwnAccent() { const ThemeSpec* s = themeSpec(); return s && s->hasAccent; }

// Человек ткнул в цвет: тема дальше живёт с ним, пока не выберут другую тему.
void themeUseUserAccent() {
    const ThemeSpec* cur = themeSpec();
    if (!cur || !cur->hasAccent) return;
    ThemeSpec s = *cur;
    s.hasAccent = false;
    setThemeSpec(&s);
    setCfgInt("theme.userAccent", 1);
}

const char* themeCurrentId() {
    const char* id = cfg("theme", "");
    return id[0] ? id : "neobrut";
}

void themePreviewCard(Painter& p, Rect r, const ThemeEntry* e) {
    if (!e) return;
    ThemeSpec s;
    if (!themeLoad(e->id, s)) return;
    Theme v;
    themeBuild(v, themeDark(), themeAccent(), &s);
    const Theme& t = theme();
    const Fonts& F = fonts();
    bool sel = eq(e->id, themeCurrentId());
    int rad = s.radius >= 0 ? imin(s.radius, 10) : 8;
    // Подложку в карточке не считаем, полупрозрачные цвета кладём на окно темы.
    Color base = rgb(v.window);
    auto solid = [&](Color c) { return mix(base, rgb(c), c >> 24); };
    Rect w(r.x + 12, r.y + 8, r.w - 24, 72);
    int sh = imin(v.shadowWin, 6);
    if (sh) p.fillRound(w.offset(sh, sh), (float)rad, solid(v.hardShadow));
    p.fillRound(w, (float)rad, base);
    p.fillRound4(Rect(w.x, w.y, w.w, 18), (float)rad, (float)rad, 0, 0, solid(v.titleActive));
    Rect dot(v.capLeft ? w.x + 6 : w.right() - 16, w.y + 5, 8, 8);
    p.fillRound(dot, 4, v.danger);
    p.fillRound(Rect(w.x + 10, w.y + 26, 56, 14), (float)imin(rad, 5), v.accent);
    p.fillRound(Rect(w.x + 10, w.y + 46, 90, 6), 3, solid(v.text));
    p.fillRound(Rect(w.x + 10, w.y + 57, 66, 6), 3, solid(v.textDim));
    if (v.borderPx) p.strokeRound(w, (float)rad, 2, solid(v.ink));
    p.textIn(Rect(r.x, r.y + 86, r.w, 22), e->name, sel ? F.bold : F.body, t.text, AL_CENTER | AL_VCENTER | AL_ELLIPSIS);
    if (sel) p.strokeRound(r, RADIUS_S, 3, t.accent);
}

void themeCaptureLayout(ThemeSpec& s) {
    const BarLook& l = taskbarLook();
    s.barPos = l.pos; s.barSize = l.size; s.barLength = l.length;
    s.barFloat = l.floating; s.barHide = l.hide; s.barCenter = l.center;
    s.menuList = cfgInt("start.favlist", 0);
    s.menuSideRight = cfgInt("start.right", 0);
    const char* ic = cfg("start.icon", "logo");
    scopy(s.startIcon, strcmp(ic, "image") ? ic : cfg("start.image", ""), sizeof(s.startIcon));
    scopy(s.startLabel, startLabel(), sizeof(s.startLabel));
}

bool themeSaveUser(const ThemeSpec& s, char* idOut, int cap) {
    fs::Node* d = userDir(USER_DIR);
    if (!d || !s.name[0]) return false;
    // Имя файла берём из имени темы, слэш внутри превратил бы его в путь.
    char file[80];
    int k = 0;
    for (int i = 0; s.name[i] && k < 60; ++i) file[k++] = s.name[i] == '/' ? '-' : s.name[i];
    file[k] = 0;
    scat(file, ".ytheme", sizeof(file));
    char* buf = (char*)allocBytes(MAX_TEXT);
    if (!buf) return false;
    int n = themeSpecWrite(s, buf, MAX_TEXT);
    bool ok = writeAll(d, file, buf, n);
    freeBytes(buf);
    if (ok && idOut) {
        char dir[160];
        fs::pathOf(d, dir, sizeof(dir));
        scopy(idOut, dir, cap);
        scat(idOut, "/", cap);
        scat(idOut, file, cap);
    }
    themesRefresh();
    return ok;
}

bool themeDeleteUser(const char* id) {
    if (!id || id[0] != '/') return false;
    fs::Node* n = fs::resolve(id, nullptr);
    if (!n) return false;
    bool current = eq(id, themeCurrentId());
    if (!moveToTrash(n)) return false;
    if (current) themeApply("neobrut");
    themesRefresh();
    return true;
}

void themeOwnName(char* name, int cap) {
    char base[64];
    scopy(base, name, sizeof(base));
    scat(name, " (своя)", cap);
    for (int n = 2; n < 100; ++n) {
        bool taken = false;
        for (int i = 0; i < themeCount(); ++i) if (eq(themeAt(i)->name, name)) taken = true;
        if (!taken) return;
        scopy(name, base, cap);
        char tail[16] = " (своя ";
        int k = (int)strlen(tail);
        if (n >= 10) tail[k++] = (char)('0' + n / 10);
        tail[k++] = (char)('0' + n % 10);
        tail[k++] = ')'; tail[k] = 0;
        scat(name, tail, cap);
    }
}
}
