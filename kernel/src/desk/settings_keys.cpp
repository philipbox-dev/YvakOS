// ЫвакОС - клавиатура в Настройках (см. settings_keys.hpp).
#include "settings_keys.hpp"
#include "applist.hpp"
#include "hotkeys.hpp"
#include "../drivers/keyboard.hpp"
#include "../drivers/layouts.hpp"
#include "../lib/string.h"
#include "../ui/locale.hpp"
#include "../ui/wm.hpp"

namespace yvak::desk {
namespace {
using namespace ui;
namespace lay = keyboard::layouts;
using keyboard::MAX_LAYOUTS;

constexpr const char* KEY_LIST = "kb.layouts";
constexpr int ROW_H = 52, ADD_H = 56, CAPTION_H = 34;
constexpr int KEY_H = 40, KEY_GAP = 4, KEY_ROWS = 4;
constexpr int PREVIEW_H = CAPTION_H + KEY_ROWS * (KEY_H + KEY_GAP) + 16;
constexpr int ICON_W = 36;

int readList(int* out) {
    // До 2.1 раскладок было две, а "layout" говорил, с какой начинать.
    const int n = lay::parseList(cfg(KEY_LIST, cfgInt("layout", 0) ? "ru,us" : "us,ru"), out, MAX_LAYOUTS);
    if (n) return n;
    out[0] = 0;
    return 1;
}

void utf8(u32 cp, char* out) {
    int k = 0;
    if (cp < 0x80) out[k++] = (char)cp;
    else if (cp < 0x800) { out[k++] = (char)(0xC0 | (cp >> 6)); out[k++] = (char)(0x80 | (cp & 0x3F)); }
    else { out[k++] = (char)(0xE0 | (cp >> 12)); out[k++] = (char)(0x80 | ((cp >> 6) & 0x3F)); out[k++] = (char)(0x80 | (cp & 0x3F)); }
    out[k] = 0;
}

// Рисунок клавиатуры: внизу слева знак, вверху с Shift, справа с правым Alt.
void paintKeys(Painter& p, Rect r, const lay::Layout& l) {
    static const u8 ROWS[KEY_ROWS][15] = {
        { 13, 0x29, 0x02, 0x03, 0x04, 0x05, 0x06, 0x07, 0x08, 0x09, 0x0A, 0x0B, 0x0C, 0x0D },
        { 13, 0x10, 0x11, 0x12, 0x13, 0x14, 0x15, 0x16, 0x17, 0x18, 0x19, 0x1A, 0x1B, 0x2B },
        { 11, 0x1E, 0x1F, 0x20, 0x21, 0x22, 0x23, 0x24, 0x25, 0x26, 0x27, 0x28 },
        { 11, 0x56, 0x2C, 0x2D, 0x2E, 0x2F, 0x30, 0x31, 0x32, 0x33, 0x34, 0x35 },
    };
    static const int SHIFT_X[KEY_ROWS] = { 0, 50, 70, 25 };        // сдвиг ряда в сотых клавиши
    const Theme& t = theme();
    const Fonts& F = fonts();
    const int step = r.w * 100 / 1350;
    for (int row = 0; row < KEY_ROWS; ++row)
        for (int i = 0; i < ROWS[row][0]; ++i) {
            const u8 code = ROWS[row][i + 1];
            Rect k(r.x + SHIFT_X[row] * step / 100 + i * step, r.y + row * (KEY_H + KEY_GAP), step - KEY_GAP, KEY_H);
            p.fillRound(k, 6, t.window);
            p.strokeRound(k, 6, 1, t.ink);
            const u32 plain = lay::symbol(l, code, lay::PLAIN, false), up = lay::symbol(l, code, lay::SHIFTED, false);
            const u32 third = lay::symbol(l, code, lay::ALTGR, false);
            char s[8];
            const bool letter = lay::symbol(l, code, lay::PLAIN, true) == up && up != plain;
            if (letter) { utf8(up, s); p.textIn(Rect(k.x + 7, k.y, k.w - 10, k.h), s, F.bodyMed, t.text, AL_LEFT | AL_VCENTER); }
            else {
                utf8(lay::accent(plain), s); p.textIn(Rect(k.x + 7, k.y + 19, k.w - 10, 18), s, F.small, lay::dead(plain) ? t.accent : t.text, AL_LEFT | AL_VCENTER);
                utf8(lay::accent(up), s); p.textIn(Rect(k.x + 7, k.y + 2, k.w - 10, 18), s, F.small, lay::dead(up) ? t.accent : t.textDim, AL_LEFT | AL_VCENTER);
            }
            if (l.altGr && third && third != plain) {
                utf8(lay::accent(third), s);
                p.textIn(Rect(k.x, k.y + 19, k.w - 6, 18), s, F.caption, t.accent, AL_RIGHT | AL_VCENTER);
            }
        }
}

void paintCode(Painter& p, Rect r, const lay::Layout& l, bool on) {
    const Theme& t = theme();
    p.fillRound(r, RADIUS_S, on ? t.accent : t.window);
    p.strokeRound(r, RADIUS_S, 2, t.ink);
    p.textIn(r, l.code, fonts().bold, on ? t.onAccent : t.text, AL_CENTER | AL_VCENTER);
}

u32 nextLower(const char*& s) {
    u32 c = (u8)*s++;
    if (c >= 0xC0 && c < 0xE0 && *s) c = (c & 0x1F) << 6 | ((u8)*s++ & 0x3F);
    if ((c >= 'A' && c <= 'Z') || (c >= 0x410 && c <= 0x42F)) return c + 32;
    return c == 0x401 || c == 0x451 ? 0x435 : c;
}
bool contains(const char* text, const char* what) {
    for (const char* from = text;;) {
        const char* a = from; const char* b = what;
        while (*b) {
            const char* a0 = a;
            if (!*a || nextLower(a) != nextLower(b)) { a = a0; b = nullptr; break; }
        }
        if (b) return true;
        if (!*from) return false;
        nextLower(from);
    }
}

class LayoutList;
class LayoutPicker;
LayoutPicker* g_picker = nullptr;
void openPicker(LayoutList* owner);

class LayoutList : public Widget {
public:
    int hoverRow = -1, hoverBtn = -1, shown = 0;       // shown: чья клавиатура нарисована

    void save(const int* list, int n) {
        char b[160];
        lay::formatList(list, n, b, sizeof b);
        setCfg(KEY_LIST, b);
        applyKeyboard();
        taskbarChanged();
        shown = iclamp(shown, 0, n - 1);
        if (form) { form->layout(); form->invalidate(); }
    }
    void append(int which) {
        int l[MAX_LAYOUTS], n = readList(l);
        for (int i = 0; i < n; ++i) if (l[i] == which) return;
        if (n >= MAX_LAYOUTS) { notify("Клавиатура", "Больше восьми раскладок сразу не включить. Уберите лишнюю.", "keyboard", N_WARN); return; }
        l[n++] = which;
        shown = n - 1;
        save(l, n);
    }

    Rect rowR(int i) const { return Rect(r.x, r.y + i * ROW_H, r.w, ROW_H - 6); }
    Rect btnR(int i, int b) const { Rect q = rowR(i); return Rect(q.right() - (3 - b) * (ICON_W + 4) - 4, q.y + 5, ICON_W, ICON_W); }
    Rect addR(int n) const { return Rect(r.x, r.y + n * ROW_H + 4, 240, 40); }
    // Кнопки строки: выше, ниже, убрать. Лишние не рисуются.
    bool passWheel() const override { return true; }
    static bool btnOn(int i, int b, int n) { return b == 0 ? i > 0 : b == 1 ? i < n - 1 : n > 1; }

    void paint(Painter& p) override {
        const Theme& t = theme();
        const Fonts& F = fonts();
        int l[MAX_LAYOUTS]; const int n = readList(l);
        const int now = lay::find(keyboard::layout().id);
        for (int i = 0; i < n; ++i) {
            const lay::Layout& one = lay::get(l[i]);
            const Rect q = rowR(i);
            if (i == shown) p.fillRound(q, RADIUS_S, t.selected);
            else if (i == hoverRow) p.fillRound(q, RADIUS_S, t.hover);
            paintCode(p, Rect(q.x + 8, q.y + 7, 46, 32), one, l[i] == now);
            const char* name = locale::tr(one.name);
            p.textIn(Rect(q.x + 68, q.y, q.w - 210, q.h), name, F.bodyMed, t.text, AL_LEFT | AL_VCENTER | AL_ELLIPSIS);
            if (i == 0 && n > 1) p.textIn(Rect(q.x + 84 + textWidth(F.bodyMed, name), q.y, 200, q.h), "при входе", F.small, t.textDim, AL_LEFT | AL_VCENTER);
            static const char* const ICONS[] = { "chevron-up", "chevron-down", "x" };
            for (int b = 0; b < 3; ++b) {
                if (!btnOn(i, b, n)) continue;
                const Rect k = btnR(i, b);
                if (i == hoverRow && b == hoverBtn) { p.fillRound(k, RADIUS_S, t.card); p.strokeRound(k, RADIUS_S, 2, t.ink); }
                p.iconCentered(ICONS[b], 18, k, t.text);
            }
        }
        const Rect a = addR(n);
        p.fillRound(a.offset(3, 3), RADIUS_S, t.hardShadow);
        p.fillRound(a, RADIUS_S, hoverRow == n ? t.accentHover : t.accent);
        p.strokeRound(a, RADIUS_S, 2, t.ink);
        p.icon("plus", 18, a.x + 14, a.y + 11, t.onAccent);
        p.textIn(Rect(a.x + 40, a.y, a.w - 44, a.h), "Добавить раскладку", F.bold, t.onAccent, AL_LEFT | AL_VCENTER);

        const lay::Layout& s = lay::get(l[iclamp(shown, 0, n - 1)]);
        const int y = r.y + n * ROW_H + ADD_H;
        p.textIn(Rect(r.x, y, r.w, CAPTION_H - 6), s.altGr ? "Красным: знаки с правым Alt и клавиши, которые ждут следующую букву" : locale::tr(s.name), F.small, t.textDim, AL_LEFT | AL_VCENTER | AL_ELLIPSIS);
        paintKeys(p, Rect(r.x, y + CAPTION_H, r.w, KEY_ROWS * (KEY_H + KEY_GAP)), s);
    }

    void onMouse(const MouseEvent& e) override {
        int l[MAX_LAYOUTS]; const int n = readList(l);
        int row = -1, btn = -1;
        if (e.type != MOUSE_LEAVE) {
            for (int i = 0; i < n; ++i) if (rowR(i).contains(e.x, e.y)) {
                row = i;
                for (int b = 0; b < 3; ++b) if (btnOn(i, b, n) && btnR(i, b).contains(e.x, e.y)) btn = b;
            }
            if (addR(n).contains(e.x, e.y)) row = n;
        }
        if (row != hoverRow || btn != hoverBtn) { hoverRow = row; hoverBtn = btn; invalidate(); }
        if (e.type != MOUSE_DOWN || e.button != BTN_LEFT || row < 0) return;
        if (row == n) { openPicker(this); return; }
        if (btn < 0) { shown = row; invalidate(); return; }
        if (btn == 2) {
            for (int i = row; i < n - 1; ++i) l[i] = l[i + 1];
            if (shown > row) --shown;
            save(l, n - 1);
            return;
        }
        const int to = btn ? row + 1 : row - 1, was = l[row];
        l[row] = l[to]; l[to] = was;
        shown = to;
        save(l, n);
    }
};
LayoutList* g_listWidget = nullptr;

class LayoutPicker : public Form {
public:
    LayoutList* owner;
    TextField* find;
    ListView* list;
    Button* ok;
    int match[128], n = 0;

    explicit LayoutPicker(LayoutList* o) : Form("Добавить раскладку", 720, 640, WF_DIALOG), owner(o) {
        LayoutPicker* self = this;
        find = add(new TextField("Язык или страна"));
        find->onChange = [self]() { self->filter(); };
        find->onEnter = [self]() { self->onAccept(); };
        list = add(new ListView());
        list->rowH = 44;
        list->count = [self]() { return self->n; };
        list->paintRow = [self](Painter& p, int i, Rect q, bool selected, bool hover) {
            const Theme& t = theme();
            const lay::Layout& l = lay::get(self->match[i]);
            if (selected) p.fillRound(q.inset(4), RADIUS_S, t.selected);
            else if (hover) p.fillRound(q.inset(4), RADIUS_S, t.hover);
            paintCode(p, Rect(q.x + 12, q.y + 8, 44, 28), l, false);
            p.textIn(Rect(q.x + 70, q.y, q.w - 80, q.h), l.name, fonts().bodyMed, t.text, AL_LEFT | AL_VCENTER | AL_ELLIPSIS);
        };
        list->onSelect = [self](int) { self->invalidate(); };
        list->onActivate = [self](int) { self->onAccept(); };
        ok = add(new Button("Добавить", BTN_PRIMARY, "plus"));
        ok->onClick = [self]() { self->onAccept(); };
        filter();
        setFocus(find);
        layout();
    }
    ~LayoutPicker() override { if (g_picker == this) g_picker = nullptr; }

    void filter() {
        int have[MAX_LAYOUTS]; const int k = readList(have);
        n = 0;
        for (int i = 0; i < lay::count() && n < (int)(sizeof(match) / sizeof(match[0])); ++i) {
            bool skip = false;
            for (int j = 0; j < k; ++j) skip |= have[j] == i;
            const lay::Layout& l = lay::get(i);
            const char* q = find->value();
            if (!skip && (contains(l.name, q) || contains(locale::lookup(l.name), q) || contains(l.id, q))) match[n++] = i;
        }
        list->reset();
        if (n) list->select(0, false);
        ok->enabled = n > 0;
        invalidate();
    }
    void layout() override {
        const int w = clientW(), h = clientH();
        find->r = Rect(20, 20, w - 40, 42);
        list->r = Rect(20, 78, w - 40, h - 78 - 76 - KEY_ROWS * (KEY_H + KEY_GAP) - 20);
        ok->r = Rect(w - 200, h - 60, 180, 42);
    }
    void paintContent(Painter& p) override {
        if (list->selected < 0 || list->selected >= n) return;
        paintKeys(p, Rect(20, list->r.bottom() + 16, clientW() - 40, 0), lay::get(match[list->selected]));
    }
    void onAccept() override {
        if (list->selected < 0 || list->selected >= n) return;
        if (g_listWidget == owner) owner->append(match[list->selected]);
        destroy();
    }
    void onEscape() override { destroy(); }
};

void openPicker(LayoutList* owner) {
    if (g_picker) { wm::focus(g_picker); return; }
    g_picker = new LayoutPicker(owner);
    g_picker->centerOn(owner->form);
    wm::add(g_picker, true);
}

// Все сочетания, как они настроены сейчас: сначала закреплённые за окнами, потом действия.
struct Fixed { const char* keys; const char* what; };
const Fixed FIXED[] = {
    { "Win", "Меню Пуск" }, { "Alt+Tab", "Переключение окон" }, { "Alt+F4", "Закрыть окно" },
    { "Win+стрелки", "Окно к краю, развернуть, свернуть" }, { "Win+1..9", "Закреплённые приложения" },
};
constexpr int NFIXED = sizeof(FIXED) / sizeof(FIXED[0]), LINE_H = 36;

class HotkeyTable : public Widget {
public:
    static void line(Painter& p, int x, int y, int w, const char* keys, const char* what) {
        const Theme& t = theme();
        const Fonts& F = fonts();
        const Rect k(x, y, imin(textWidth(F.bold, locale::tr(keys)) + 20, w / 2 - 20), 28);
        p.fillRound(k.offset(2, 2), 5, t.hardShadow);
        p.fillRound(k, 5, t.window);
        p.strokeRound(k, 5, 2, t.ink);
        p.textIn(k, keys, F.bold, t.text, AL_CENTER | AL_VCENTER | AL_ELLIPSIS);
        p.textIn(Rect(x + w / 2, y, w / 2, 28), what, F.body, t.text, AL_LEFT | AL_VCENTER | AL_ELLIPSIS);
    }
    void paint(Painter& p) override {
        int y = r.y;
        for (const Fixed& f : FIXED) { line(p, r.x, y, r.w, f.keys, f.what); y += LINE_H; }
        for (int i = 0; i < hotkeys::actionCount(); ++i, y += LINE_H) {
            char key[48] = "keys.", text[160];
            const hotkeys::Action& a = hotkeys::actionAt(i);
            int k = 5;
            for (const char* c = a.id; *c && k < 46; ++c) key[k++] = *c;
            key[k] = 0;
            hotkeys::Combo c[hotkeys::MAX_PER_ACTION];
            const int n = hotkeys::parseList(cfg(key, a.defaults), c);
            if (n > 0) hotkeys::formatList(c, n, text, sizeof text);
            line(p, r.x, y, r.w, n > 0 ? text : "нет", a.name);
        }
    }
    bool passWheel() const override { return true; }
};

bool is(const char* a, const char* b) { return !strcmp(a, b); }
}

Widget* keysWidget(Form* form, const char* what) {
    if (is(what, "hotkeys")) return form->add(new HotkeyTable());
    return g_listWidget = form->add(new LayoutList());
}

int keysWidgetHeight(const char* what) {
    if (is(what, "hotkeys")) return (NFIXED + hotkeys::actionCount()) * LINE_H + 12;
    int l[MAX_LAYOUTS];
    return readList(l) * ROW_H + ADD_H + PREVIEW_H;
}

void applyKeyboard(bool fresh) {
    static const u32 DELAY_MS[] = { 250, 350, 450, 600, 1000 }, PERIOD_MS[] = { 0, 100, 50, 33, 20, 12 };
    int l[MAX_LAYOUTS];
    const int n = readList(l);
    keyboard::setLayouts(l, n);
    if (fresh) keyboard::selectLayout(0);
    keyboard::Options o;
    o.switchBy = (u8)iclamp(cfgInt("kb.switch", 0), 0, keyboard::SW_HOTKEY);
    o.caps = (u8)iclamp(cfgInt("kb.caps", 0), 0, keyboard::CAPS_NONE);
    o.rightAlt = (u8)iclamp(cfgInt("kb.ralt", 0), 0, keyboard::RALT_ALT);
    o.numLock = cfgInt("kb.num", 1) != 0;
    o.delayMs = DELAY_MS[iclamp(cfgInt("kb.delay", 2), 0, 4)];
    o.periodMs = PERIOD_MS[iclamp(cfgInt("kb.rate", 3), 0, 5)];
    keyboard::setOptions(o);
}

void layoutPerWindowTick() {
    struct Seen { Window* w; int layout; };
    static Seen seen[48];
    static int next = 0;
    static Window* last = nullptr;
    Window* now = wm::focused();
    if (now == last || !cfgInt("kb.perWin", 0)) { last = now; return; }
    auto slot = [](Window* w) -> Seen* { for (Seen& s : seen) if (s.w == w) return &s; return nullptr; };
    if (last) {
        Seen* s = slot(last);
        if (!s) { s = &seen[next]; next = (next + 1) % 48; s->w = last; }
        s->layout = keyboard::layoutIndex();
    }
    last = now;
    if (Seen* s = now ? slot(now) : nullptr) keyboard::selectLayout(s->layout);
}
}
