// ЫвакОС - рабочий стол: значки из ~/Desktop и виджеты поверх обоев. Как рисуются сами
// виджеты, лежит в desk_widgets.cpp: здесь раскладка, режим правки и значки.

#include "../ui/locale.hpp"
#include "../ui/bevel.hpp"
#include "../profile.hpp"
#include "../ui/locale.hpp"
#include "applist.hpp"
#include "winter_desk.hpp"
#include "archive.hpp"
#include "../framebuffer.hpp"
#include "fileutil.hpp"
#include "fileundo.hpp"
#include "quicklook.hpp"
#include "fileclip.hpp"
#include "copyjob.hpp"
#include "now_playing.hpp"
#include "player.hpp"
#include "widgets_ext.hpp"
#include "desk_widgets.hpp"
#include "edition.hpp"
#include "custom_widget.hpp"
#include "../ui/dialogs.hpp"
#include "../ui/editor.hpp"
#include "../drivers/keyboard.hpp"
#include "../drivers/rtc.hpp"
#include "../fs/mount.hpp"
#include "../mem/heap.hpp"
#include "../cpu/pit.hpp"
#include "../net/net.hpp"
#include "../net/wifi.hpp"
#include "../lib/string.h"
#include "../apps/shell.hpp"

#include "../ui/tile_glyphs.inc"
#include "../ui/icons.hpp"

namespace yvak::desk {
namespace {
void scopy(char* d, const char* s, int cap) { int i = 0; if (s) for (; s[i] && i < cap - 1; ++i) d[i] = s[i]; d[i] = 0; }
void scat(char* d, const char* s, int cap) { s = ui::locale::part(s); int n = (int)strlen(d); scopy(d + n, s, cap - n); }
bool eq(const char* a, const char* b) { return a && b && !strcmp(a, b); }
void numStr(u64 v, char* out) { char b[24]; int i = 0; do { b[i++] = (char)('0' + v % 10); v /= 10; } while (v); int k = 0; while (i) out[k++] = b[--i]; out[k] = 0; }
int parseInt(const char*& s) { int v = 0; bool neg = false; if (*s == '-') { neg = true; ++s; } while (*s >= '0' && *s <= '9') v = v * 10 + (*s++ - '0'); return neg ? -v : v; }

const char* SHORTCUT_EXT = ".ярлык";
constexpr int MAX_ICONS = 128;
constexpr int MAX_WIDGETS = 32;
constexpr int CELL_W = 104, CELL_H = 112, GRID_X = 14, GRID_Y = 14;
constexpr int TILE = 48;

bool isShortcut(const fs::Node* n) { return n && !n->isDir && hasExt(n->name, SHORTCUT_EXT); }

bool shortcutValue(const fs::Node* f, const char* key, char* out, int cap) {
    out[0] = 0;
    if (!f) return false;
    // Ярлык может лежать на флешке: подтягиваем содержимое.
    if (!f->data && f->ext && fs::sizeOf(const_cast<fs::Node*>(f)) < 4096) fs::load(const_cast<fs::Node*>(f));
    if (!f->data) return false;
    int kl = (int)strlen(key);
    const char* s = f->data;
    const char* end = f->data + f->size;
    while (s < end) {
        const char* e = s; while (e < end && *e != '\n') ++e;
        if (e - s > kl && !strncmp(s, key, (u64)kl) && s[kl] == '=') {
            int n = imin((int)(e - s - kl - 1), cap - 1);
            memcpy(out, s + kl + 1, (u64)n);
            while (n > 0 && (out[n - 1] == '\r' || out[n - 1] == ' ')) --n;
            out[n] = 0;
            return true;
        }
        s = e + 1;
    }
    return false;
}

bool g_trashFull = false;                // сверяется в такте стола, не при рисовании

const char* nodeArt(fs::Node* f) {
    if (!isShortcut(f)) return fileArt(f);
    char v[8];
    if (!shortcutValue(f, "trash", v, sizeof(v))) return "art-link";
    return g_trashFull ? "art-trash-full" : "art-trash";
}

// Корзину наполнили или очистили: значок на столе надо перерисовать.
bool trashChanged() {
    bool full = !strcmp(trashArt(), "art-trash-full");
    if (full == g_trashFull) return false;
    g_trashFull = full;
    return true;
}

struct Icon {
    fs::Node* node;
    char name[fs::NAME_MAX + 1];
    char label[96];
    char tile[32];
    int col = -1, row = -1;
    bool sel = false;
};

constexpr int EDIT_EXIT_RIGHT = 340;   // справа место счётчику кадров
constexpr int HANDLE = 14, EDIT_BAR_H = 48, EDIT_BTN_H = 34, DELETE_SIDE = 32, DRAG_GAP = 10;
bool g_editMode = false;
// Края, за которые тянет ручка: лево 1, право 2, верх 4, низ 8. Восемь ручек по кругу.
constexpr int HANDLE_EDGES[8] = { 1 | 4, 4, 2 | 4, 2, 2 | 8, 8, 1 | 8, 1 };


struct Seed { const char* name; const char* body; };
const Seed SEEDS[] = {
    { "Файлы",    "app=files\n" },
    { "Ындекс-WK", "app=browser\n" },
    { "Терминал", "app=terminal\n" },
    { "ЫвакIDE",  "app=ide\n" },
    { "Корзина",  "trash=1\n" },
};

class Desktop;
Desktop* g_desk = nullptr;
Desktop* g_desk2 = nullptr;
Desktop* deskUnder(Point at);

class Desktop : public Form {
public:
    Icon icons[MAX_ICONS];
    int n = 0;
    DeskWidget wid[MAX_WIDGETS + 1];    // последний слот для превью в галерее
    int nw = 0;
    fs::Node* dir = nullptr;
    char homePath[200] = {};
    u64 seenSeq = ~0ull;
    bool loaded = false;

    int pressIcon = -1, pressX = 0, pressY = 0;
    bool band = false; Rect bandR;
    int dragW = -1, dragDX = 0, dragDY = 0;
    int sizeW = -1, sizeEdges = 0, sizeMX = 0, sizeMY = 0;
    Rect sizeStart;
    int hoverW = -1, selW = -1;
    int lastSecond = -1;
    int dropIcon = -1;

    char pendName[8][fs::NAME_MAX + 1]; int pendCol[8], pendRow[8]; int npend = 0;
    int lastMinute = -1;
    u64 lastSlow = 0;
    int playerGen = -1;

    bool second;
    bool graphicsChecked = false;

    explicit Desktop(bool second_) : Form("Рабочий стол", wm::screenW(), wm::screenH(), WF_POPUP | WF_DESKTOP | WF_TRANSPARENT | WF_NOTASKBAR | WF_NOSHADOW | WF_NOMIN), second(second_) {
        frame = wantedFrame();
        radius = 0;
        setTimer(250);
    }

    // Основной стол лежит под всем холстом, второй только на своём экране и сверху.
    Rect wantedFrame() const {
        int other = fb::secondaryOutput();
        if (other < 0) return Rect(0, 0, wm::screenW(), wm::screenH());
        const auto* o = fb::output(second ? other : fb::primaryOutput());
        return Rect(o->config.x, o->config.y, o->config.width, o->config.height);
    }
    // Значки считаются в координатах окна, а у второго стола оно не с нуля.
    Rect work() const {
        Rect a = second ? wm::outputWorkArea(fb::secondaryOutput()) : wm::workArea();
        return Rect(a.x - frame.x, a.y - frame.y, a.w, a.h);
    }
    int topY() const { return work().y + GRID_Y; }
    int rowsPerCol() const { return imax(1, (work().h - GRID_Y) / CELL_H); }
    int colsMax() const { return imax(1, (work().w - GRID_X) / CELL_W); }
    Rect cellRect(int c, int r) const { return Rect(work().x + GRID_X + c * CELL_W, topY() + r * CELL_H, CELL_W, CELL_H); }
    void cellAt(int x, int y, int& c, int& r) const {
        c = iclamp((x - work().x - GRID_X) / CELL_W, 0, colsMax() - 1);
        r = iclamp((y - topY()) / CELL_H, 0, rowsPerCol() - 1);
    }
    int iconAtCell(int c, int r, int except = -1) const {
        for (int i = 0; i < n; ++i) if (i != except && icons[i].col == c && icons[i].row == r) return i;
        return -1;
    }

    void freeCell(int& c, int& r, int except = -1) const {
        if (c >= 0 && r >= 0 && iconAtCell(c, r, except) < 0) return;
        int rows = rowsPerCol(), cols = colsMax();
        int sc = c < 0 ? 0 : c, sr = r < 0 ? 0 : r;
        for (int k = 0; k < rows * cols; ++k) {
            int idx = sc * rows + sr + k;
            int cc = (idx / rows) % cols, rr = idx % rows;
            if (iconAtCell(cc, rr, except) < 0) { c = cc; r = rr; return; }
        }
        c = 0; r = 0;
    }
    Rect iconHit(int i) const { return cellRect(icons[i].col, icons[i].row).inset(6, 4); }
    bool showIcons() const { return cfgInt("desk.icons", 1); }
    bool showWidgets() const { return cfgInt("desk.widgets", 1); }
    int iconAt(int x, int y) const {
        if (!showIcons()) return -1;
        for (int i = n - 1; i >= 0; --i) if (iconHit(i).contains(x, y)) return i;
        return -1;
    }
    int widgetAt(int x, int y) const {
        if (!showWidgets()) return -1;
        for (int i = nw - 1; i >= 0; --i) if (wid[i].r.contains(x, y)) return i;
        return -1;
    }
    static Rect handleRect(Rect r, int i) {
        int edges = HANDLE_EDGES[i];
        int x = edges & 1 ? r.x : edges & 2 ? r.right() : r.x + r.w / 2;
        int y = edges & 4 ? r.y : edges & 8 ? r.bottom() : r.y + r.h / 2;
        return Rect(x - HANDLE / 2, y - HANDLE / 2, HANDLE, HANDLE);
    }
    int handleAt(int w, int x, int y) const {
        for (int i = 0; i < 8; ++i) if (handleRect(wid[w].r, i).inset(-4, -4).contains(x, y)) return i;
        return -1;
    }
    // Красный крестик сбоку от виджета, как в Плазме. У края экрана уходит на другую сторону.
    Rect deleteRect(int i) const { return deleteRectFor(wid[i].r); }
    Rect deleteRectFor(Rect r) const {
        Rect wa = work();
        int x = r.right() + DRAG_GAP + DELETE_SIDE <= wa.right() ? r.right() + DRAG_GAP : r.x - DRAG_GAP - DELETE_SIDE;
        // Виджет у верхнего края: кнопки не прячутся под планкой режима правки.
        int y = imax(r.y, editBar().bottom() + 8);
        return Rect(x, y, DELETE_SIDE, DELETE_SIDE);
    }
    // Шестерёнка "Настроить" под крестиком, как на боковой планке у Plasma.
    Rect configRect(int i) const { return configRectFor(wid[i].r); }
    Rect configRectFor(Rect r) const { Rect d = deleteRectFor(r); return Rect(d.x, d.bottom() + 8, d.w, d.h); }
    // Всё, что режим правки рисует вокруг виджета: рамка, ручки, крестик и шестерёнка сбоку.
    // Перерисовывать при сдвиге надо всё это, иначе от кнопок остаётся след.
    Rect editHalo(Rect r) const {
        return r.inset(-HANDLE, -HANDLE).unite(deleteRectFor(r).inset(-3, -3)).unite(configRectFor(r).inset(-3, -3));
    }
    Rect editBar() const { Rect wa = work(); return Rect(wa.x + 8, wa.y + 8, wa.w - 16, EDIT_BAR_H); }
    Rect editAdd() const { Rect b = editBar(); return Rect(b.x + 10, b.y + 7, 190, EDIT_BTN_H); }
    Rect editLook() const { Rect b = editBar(); return Rect(b.x + 208, b.y + 7, 150, EDIT_BTN_H); }
    Rect editExit() const { Rect b = editBar(); return Rect(b.right() - EDIT_EXIT_RIGHT, b.y + 7, 240, EDIT_BTN_H); }

    void setEditing(bool on) {
        for (int i = 0; i < nw; ++i) if (wid[i].ed) wid[i].ed->enabled = !on;
        if (on) setFocus(nullptr);
        selW = -1;
        invalidate();
    }

    void paintEditButton(Painter& p, Rect r, const char* icon, const char* text) {
        const Theme& t = theme();
        p.fillRound(r, RADIUS_S, t.hover);
        p.icon(icon, 18, r.x + 10, r.y + (r.h - 18) / 2, t.text);
        p.textIn(Rect(r.x + 36, r.y, r.w - 42, r.h), text, fonts().body, t.text, AL_LEFT | AL_VCENTER | AL_ELLIPSIS);
    }

    void paintEdit(Painter& p) {
        const Theme& t = theme();
        for (int i = 0; i < nw; ++i) p.strokeRound(wid[i].r.inset(-3, -3), RADIUS_L, i == selW ? 2.0f : 1.0f, withAlpha(t.accent, i == selW ? 255 : 130));
        if (selW >= 0 && selW < nw) {
            for (int i = 0; i < 8; ++i) {
                Rect h = handleRect(wid[selW].r, i);
                p.fillRound(h, HANDLE / 2.0f, t.card);
                p.strokeRound(h, HANDLE / 2.0f, 2, t.accent);
            }
            Rect d = deleteRect(selW);
            p.fillRound(d, RADIUS_S, t.card);
            p.strokeRound(d, RADIUS_S, 1.5f, t.danger);
            p.iconCentered("x", 18, d, t.danger);
            Rect c = configRect(selW);
            p.fillRound(c, RADIUS_S, t.card);
            p.strokeRound(c, RADIUS_S, 1.5f, t.accent);
            p.iconCentered("settings", 18, c, t.text);
        }
        Rect bar = editBar();
        p.fillRound(bar, RADIUS_L, withAlpha(t.window, 245));
        p.strokeRound(bar, RADIUS_L, 1.5f, t.divider);
        paintEditButton(p, editAdd(), "plus", "Добавить виджеты");
        paintEditButton(p, editLook(), "sliders-horizontal", "Оформление");
        paintEditButton(p, editExit(), "check", "Выйти из режима правки");
    }

    void resizeWidget(const MouseEvent& e) {
        DeskWidget& w = wid[sizeW];
        const WidgetInfo* wi = winfo(w.kind);
        int minW = imax(120, wi->w / 2), minH = imax(90, wi->h / 2), maxW = wi->w * 3, maxH = wi->h * 3;
        Rect s = sizeStart;
        int dx = e.x - sizeMX, dy = e.y - sizeMY;
        int x0 = s.x, y0 = s.y, x1 = s.right(), y1 = s.bottom();
        if (sizeEdges & 1) x0 = iclamp(x0 + dx, x1 - maxW, x1 - minW);
        if (sizeEdges & 2) x1 = iclamp(x1 + dx, x0 + minW, x0 + maxW);
        if (sizeEdges & 4) y0 = iclamp(y0 + dy, y1 - maxH, y1 - minH);
        if (sizeEdges & 8) y1 = iclamp(y1 + dy, y0 + minH, y0 + maxH);
        Rect old = w.r;
        w.r = Rect(x0, y0, x1 - x0, y1 - y0);
        placeEditor(w);
        invalidate(editHalo(old));
        invalidate(editHalo(w.r));
    }

    bool editToolbarClick(const MouseEvent& e) {
        if (!editBar().contains(e.x, e.y)) return false;
        if (editExit().contains(e.x, e.y)) desktopEditMode(false);
        else if (editAdd().contains(e.x, e.y)) widgetGalleryOpen();
        else if (editLook().contains(e.x, e.y)) launch("settings");
        return true;
    }

    // Двигать, тянуть и удалять можно только здесь: в обычном режиме виджет живёт своей жизнью.
    bool editMouse(const MouseEvent& e) {
        if (e.type == MOUSE_MOVE) {
            if (sizeW >= 0 && (e.buttons & BTN_LEFT)) { resizeWidget(e); return true; }
            return false;
        }
        if (e.type == MOUSE_UP) {
            if (dragW >= 0) finishWidgetDrag(toScreen(e.x, e.y));
            return false;
        }
        if (e.type != MOUSE_DOWN) return false;
        if (e.button == BTN_RIGHT) {
            static const MenuItem mi[] = { { "Выйти из режима правки", "check", nullptr, 1, false, false } };
            Point sp = toScreen(e.x, e.y);
            showMenu(this, sp.x, sp.y, mi, 1, [](int) { desktopEditMode(false); });
            return true;
        }
        if (e.button != BTN_LEFT) return false;
        if (editToolbarClick(e)) return true;
        if (selW >= 0 && selW < nw) {
            if (deleteRect(selW).contains(e.x, e.y)) { removeWidgetAt(selW); selW = -1; return true; }
            if (configRect(selW).contains(e.x, e.y)) {
                int id = wid[selW].id;
                Desktop* self = this;
                openWidgetConfig(id, wid[selW].kind, [self, id]() { self->invalidateWidget(id); });
                return true;
            }
            int h = handleAt(selW, e.x, e.y);
            if (h >= 0) {
                sizeW = selW; sizeEdges = HANDLE_EDGES[h];
                sizeMX = e.x; sizeMY = e.y; sizeStart = wid[selW].r;
                return true;
            }
        }
        int wi = widgetAt(e.x, e.y);
        if (wi < 0) { if (selW >= 0) { selW = -1; invalidate(); } return false; }
        if (wi != nw - 1) {
            DeskWidget t = wid[wi];
            for (int k = wi; k < nw - 1; ++k) wid[k] = wid[k + 1];
            wid[nw - 1] = t;
        }
        selW = nw - 1;
        dragW = selW;
        dragDX = e.x - wid[selW].r.x;
        dragDY = e.y - wid[selW].r.y;
        invalidate();
        return true;
    }

    int freeId() const {
        int id = 1;
        for (bool clash = true; clash; ) { clash = false; for (int i = 0; i < nw; ++i) if (wid[i].id == id) { ++id; clash = true; } }
        return id;
    }

    void placeWidget(int kind, int id, Rect r) {
        if (nw >= MAX_WIDGETS) { notify("Рабочий стол", "Виджетов уже слишком много.", "layout-grid", N_WARN); return; }
        DeskWidget& w = wid[nw++];
        w = DeskWidget();
        w.kind = kind; w.id = id;
        w.r = clampW(r);
        bindExt(w);
        if (kind == WK_NOTE) { attachEditor(w); if (g_editMode) w.ed->enabled = false; else setFocus(w.ed); }
        saveWidgets();
        invalidate();
    }

    void addWidgetAt(int kind, int x, int y) {
        const WidgetInfo* wi = winfo(kind);
        if (!wi) return;
        placeWidget(kind, freeId(), Rect(x - wi->w / 2, y - wi->h / 2, wi->w, wi->h));
        if (kind == WK_ROUND && nw > 0) snapRound(wid[nw - 1]);
    }

    // Круглые часы, отпущенные над кругом обоев, встают в него ровно: центр в центр,
    // циферблат чуть меньше круга. Нет круга рядом, значит остаются, где бросили.
    void snapRound(DeskWidget& w) {
        constexpr int FACE_INSET = 3, FACE_MARGIN = 10, MIN_SIDE = 120;
        Rect circle;
        if (!wallCircleAt(toScreen(w.r.x + w.r.w / 2, w.r.y + w.r.h / 2), circle)) return;
        int side = circle.w - 2 * FACE_INSET + 2 * FACE_MARGIN;
        if (side < MIN_SIDE) return;
        Point c = toScreen(0, 0);
        Rect old = w.r;
        w.r = Rect(circle.x + circle.w / 2 - c.x - side / 2, circle.y + circle.h / 2 - c.y - side / 2, side, side);
        saveWidgets();
        invalidate(editHalo(old));
        invalidate(editHalo(w.r));
    }

    // Виджет отпустили над другим экраном: он переезжает на его стол вместе с текстом заметки.
    void moveWidgetTo(Desktop* other, int i, Point at) {
        DeskWidget& w = wid[i];
        if (w.dirty) saveNote(w);
        int id = other->freeId();
        if (w.ed) {
            char from[24], to[24];
            noteName(w.id, from);
            noteName(id, to);
            fs::Node* f = fs::find(dataDir(), from);
            int len = 0;
            char* text = f ? readAll(f, &len) : nullptr;
            if (text) { writeAll(other->dataDir(), to, text, len); freeBytes(text); }
        }
        Rect r(at.x - other->frame.x - w.r.w / 2, at.y - other->frame.y - w.r.h / 2, w.r.w, w.r.h);
        other->placeWidget(w.kind, id, r);
        removeWidgetAt(i);
    }

    void finishWidgetDrag(Point at) {
        int i = dragW;
        dragW = -1;
        Desktop* other = deskUnder(at);
        if (other && other != this) { selW = -1; moveWidgetTo(other, i, at); return; }
        if (i >= 0 && i < nw && wid[i].kind == WK_ROUND) snapRound(wid[i]);
    }


    fs::Node* dataDir() { return appDataDir(second ? "desktop2" : "desktop"); }

    void ensureDir() {
        fs::Node* h = homeDir();
        const char* name = second ? "Desktop2" : "Desktop";
        bool fresh = !second && !fs::find(h, name);
        dir = userDir(name);
        if (fresh && dir && dir != h) {
            for (const Seed& s : SEEDS) {
                // Ярлык на программу, которой в этой сборке нет, на стол не кладём.
                if (s.body[0] == 'a' && s.body[1] == 'p' && s.body[2] == 'p' && s.body[3] == '=') {
                    char id[32]; int k = 0;
                    for (const char* q = s.body + 4; *q && *q != '\n' && k < 31; ++q) id[k++] = *q;
                    id[k] = 0;
                    if (!profile::appAllowed(id)) continue;
                }
                char nm[128]; scopy(nm, s.name, sizeof(nm)); scat(nm, SHORTCUT_EXT, sizeof(nm));
                writeAll(dir, nm, s.body, (int)strlen(s.body));
            }
        }
        if (!second && dir && dir != h && installOffered() && !cfgInt("install.icon", 0)) {
            setCfgInt("install.icon", 1);
            char nm[128]; scopy(nm, "Установить ЫвакОС", sizeof(nm)); scat(nm, SHORTCUT_EXT, sizeof(nm));
            if (!fs::find(dir, nm)) writeAll(dir, nm, "app=install\n", 12);
        }
    }

    void describe(Icon& ic) {
        fs::Node* f = ic.node;
        scopy(ic.label, f->name, sizeof(ic.label));
        ic.tile[0] = 0;
        if (!isShortcut(f)) return;
        int L = (int)strlen(ic.label) - (int)strlen(SHORTCUT_EXT);
        if (L > 0) ic.label[L] = 0;
        for (const Seed& seed : SEEDS)
            if (!strcmp(ic.label, seed.name)) {
                scopy(ic.label,ui::locale::tr(seed.name),sizeof(ic.label));
                break;
            }
        char v[200];
        if (shortcutValue(f, "app", v, sizeof(v))) { const AppInfo* a = findApp(v); if (a) scopy(ic.tile, a->icon, sizeof(ic.tile)); }
        else if (shortcutValue(f, "prog", v, sizeof(v))) scopy(ic.tile, programIcon(v), sizeof(ic.tile));
    }

    void loadLayout(char (*names)[fs::NAME_MAX + 1], int* cols, int* rows, int& cnt, int max) {
        cnt = 0;
        fs::Node* f = fs::find(dataDir(), "layout");
        if (f && !f->data && f->ext) fs::load(f);
        if (!f || !f->data) return;
        const char* s = f->data; const char* end = f->data + f->size;
        while (s < end && cnt < max) {
            const char* e = s; while (e < end && *e != '\n') ++e;
            const char* t1 = s; while (t1 < e && *t1 != '\t') ++t1;
            if (t1 < e) {
                int L = imin((int)(t1 - s), fs::NAME_MAX);
                memcpy(names[cnt], s, (u64)L); names[cnt][L] = 0;
                const char* p = t1 + 1;
                cols[cnt] = parseInt(p);
                if (*p == '\t') ++p;
                rows[cnt] = parseInt(p);
                ++cnt;
            }
            s = e + 1;
        }
    }

    void saveLayout() {
        int cap = n * (fs::NAME_MAX + 16) + 16;
        char* b = (char*)allocBytes((u64)cap);
        if (!b) return;
        int k = 0;
        for (int i = 0; i < n; ++i) {
            char c[12], r[12]; numStr((u64)icons[i].col, c); numStr((u64)icons[i].row, r);
            for (const char* s = icons[i].name; *s; ++s) b[k++] = *s;
            b[k++] = '\t'; for (const char* s = c; *s; ++s) b[k++] = *s;
            b[k++] = '\t'; for (const char* s = r; *s; ++s) b[k++] = *s;
            b[k++] = '\n';
        }
        writeAll(dataDir(), "layout", b, k);
        freeBytes(b);
        seenSeq = fs::changeSeq();
    }

    void reload() {
        trashChanged();
        if (!dir || fs::gone(dir) || !dir->isDir) ensureDir();
        static char names[MAX_ICONS][fs::NAME_MAX + 1];
        static int cols[MAX_ICONS], rows[MAX_ICONS];
        int cnt = 0;
        loadLayout(names, cols, rows, cnt, MAX_ICONS);
        static char selNames[MAX_ICONS][fs::NAME_MAX + 1];
        int nsel = 0;
        for (int i = 0; i < n; ++i) if (icons[i].sel && nsel < MAX_ICONS) scopy(selNames[nsel++], icons[i].name, fs::NAME_MAX + 1);
        n = 0;
        bool placedNew = false;
        fs::list(dir);
        for (fs::Node* c = dir ? dir->firstChild : nullptr; c && n < MAX_ICONS; c = c->nextSibling) {
            if (c->flags & fs::NF_HIDDEN || c->name[0] == '.') continue;
            // Флешка общая для сборок: ярлык программы, которой тут нет, просто не показываем.
            if (isShortcut(c)) { char v[64]; if (shortcutValue(c, "app", v, sizeof(v)) && !findApp(v)) continue; }
            Icon& ic = icons[n++];
            ic = Icon();
            ic.node = c;
            scopy(ic.name, c->name, sizeof(ic.name));
            describe(ic);
            for (int k = 0; k < cnt; ++k) if (eq(names[k], c->name)) { ic.col = cols[k]; ic.row = rows[k]; break; }
            for (int k = 0; k < npend; ++k) if (eq(pendName[k], c->name)) { ic.col = pendCol[k]; ic.row = pendRow[k]; pendName[k][0] = 0; placedNew = true; }
            for (int k = 0; k < nsel; ++k) if (eq(selNames[k], c->name)) ic.sel = true;
        }
        npend = 0;

        for (int i = 0; i < n; ++i) {
            Icon& ic = icons[i];
            if (ic.col >= colsMax() || ic.row >= rowsPerCol()) { ic.col = -1; ic.row = -1; }
            if (ic.col >= 0 && iconAtCell(ic.col, ic.row, i) >= 0 && iconAtCell(ic.col, ic.row, i) < i) { ic.col = -1; ic.row = -1; }
        }
        for (int i = 0; i < n; ++i) if (icons[i].col < 0) {
            int c = -1, r = -1;
            freeCell(c, r, i);
            icons[i].col = c; icons[i].row = r;
            placedNew = true;
        }
        if (placedNew) saveLayout();
        seenSeq = fs::changeSeq();
        invalidate();
    }

    void saveWidgets() {
        char b[MAX_WIDGETS * 72]; int k = 0;
        for (int i = 0; i < nw; ++i) {
            char v[6][12];
            numStr((u64)wid[i].kind, v[0]); numStr((u64)wid[i].id, v[1]);
            numStr((u64)imax(0, wid[i].r.x), v[2]); numStr((u64)imax(0, wid[i].r.y), v[3]);
            numStr((u64)wid[i].r.w, v[4]); numStr((u64)wid[i].r.h, v[5]);
            for (int j = 0; j < 6; ++j) { for (const char* s = v[j]; *s; ++s) b[k++] = *s; b[k++] = j < 5 ? '\t' : '\n'; }
        }
        writeAll(dataDir(), widgetFile(), b, k);
    }

    void noteName(int id, char* out) { char d[12]; numStr((u64)id, d); scopy(out, "note-", 24); scat(out, d, 24); }

    void attachEditor(DeskWidget& w) {
        TextEditor* ed = add(new TextEditor());
        ed->wrap = true;
        ed->padding = 10;
        ed->font = fonts().body;
        scopy(ed->placeholder, "Напишите что-нибудь…", sizeof(ed->placeholder));
        char nm[24]; noteName(w.id, nm);
        fs::Node* f = fs::find(dataDir(), nm);
        if (f && !f->data && f->ext) fs::load(f);
        if (f && f->data) ed->setText(f->data, (int)f->size);
        ed->clearUndo();
        w.ed = ed;
        int id = w.id;
        Desktop* self = this;
        ed->onChange = [self, id]() {
            for (int i = 0; i < self->nw; ++i) if (self->wid[i].id == id) { self->wid[i].dirty = true; self->wid[i].editedMs = wm::nowMs(); }
        };
        placeEditor(w);
    }
    void placeEditor(DeskWidget& w) { if (w.ed) w.ed->setRect(Rect(w.r.x + 4, w.r.y + 42, w.r.w - 10, w.r.h - 48)); }
    void saveNote(DeskWidget& w) {
        if (!w.ed) return;
        char nm[24]; noteName(w.id, nm);
        writeAll(dataDir(), nm, w.ed->text(), w.ed->length());
        w.dirty = false;
    }

    void bindExt(DeskWidget& w) {
        w.ext = extWidgetByKind(w.kind);
        if (w.ext) w.st = extWidgetState(w.ext);
    }

    void dropExt(DeskWidget& w) {
        if (w.st && w.kind >= WK_CUSTOM_FIRST) customStateRelease(w.st);
        if (w.st) freeBytes(w.st);
        w.st = nullptr;
    }

    const char* widgetFile() const {
        return profile::is(profile::ZEN) ? "widgets.zen" :
               profile::is(profile::AURORA) ? "widgets.aurora" : "widgets";
    }

    void loadWidgets() {
        nw = 0;
        fs::Node* f = fs::find(dataDir(), widgetFile());
        if (!f && (profile::is(profile::ZEN) || profile::is(profile::AURORA))) {
            // Столбик справа. На низком экране нижние гаджеты не ставлю, а не кладу внахлёст.
            static constexpr int AERO[] = { GD_GLASS_CLOCK, GD_GAUGES, GD_SLIDES }, ZEN[] = { GD_GARDEN, GD_TEA };
            const int* set = profile::is(profile::ZEN) ? ZEN : AERO;
            int count = profile::is(profile::ZEN) ? 2 : 3;
            Rect a = work();
            int y = a.y + 20;
            for (int i = 0; i < count; ++i) {
                const WidgetInfo* wi = winfo(set[i]);
                if (!wi || y + wi->h > a.bottom() - 20) break;
                placeWidget(set[i], freeId(), Rect(a.right() - 170 - wi->w / 2, y, wi->w, wi->h));
                y += wi->h + 16;
            }
            return;
        }
        if (f && !f->data && f->ext) fs::load(f);
        if (!f || !f->data) return;
        const char* s = f->data; const char* end = f->data + f->size;
        while (s < end && nw < MAX_WIDGETS) {
            const char* e = s; while (e < end && *e != '\n') ++e;
            const char* p = s;
            int v[6] = {}; int k = 0;
            while (p < e && k < 6) { v[k++] = parseInt(p); if (p < e && *p == '\t') ++p; else break; }
            const WidgetInfo* wi = winfo(v[0]);
            if (k >= 4 && wi) {
                DeskWidget& w = wid[nw++];
                w = DeskWidget();
                w.kind = v[0]; w.id = v[1];
                bool sized = k == 6;
                w.r = clampW(Rect(v[2], v[3], sized ? imax(v[4], wi->w / 2) : wi->w, sized ? imax(v[5], wi->h / 2) : wi->h));
                bindExt(w);
                if (w.kind == WK_NOTE) attachEditor(w);
            }
            s = e + 1;
        }
    }

    Rect clampW(Rect r) const {
        Rect wa = work();
        r.x = iclamp(r.x, wa.x, imax(wa.x, wa.right() - r.w));
        r.y = iclamp(r.y, wa.y, imax(wa.y, wa.bottom() - r.h));
        return r;
    }

    void addWidget(int kind) {
        const WidgetInfo* wi = winfo(kind);
        if (!wi) return;
        Rect wa = work();
        int x = wa.w - wi->w - 24, y = 24;
        for (int i = 0; i < nw; ++i) if (wid[i].r.x + wid[i].r.w > x - 8) y = imax(y, wid[i].r.bottom() + 20);
        if (y + wi->h > wa.h) y = 24, x -= wi->w + 24;
        placeWidget(kind, freeId(), Rect(x, y, wi->w, wi->h));
    }

    // Альтернативы: виды с тем же значком (трое часов, например) взаимозаменяемы.
    int widgetAlternatives(int kind, int* out, int cap) const {
        const WidgetInfo* me = winfo(kind);
        if (!me) return 0;
        int n = 0;
        for (const WidgetInfo& w : WINFO) if (w.kind != kind && !strcmp(w.icon, me->icon) && n < cap) out[n++] = w.kind;
        for (int i = 0; i < extWidgetCount() && n < cap; ++i) {
            const ExtWidget* e = extWidgetAt(i);
            if (e && e->info.kind != kind && !strcmp(e->info.icon, me->icon)) out[n++] = e->info.kind;
        }
        return n;
    }

    // Меню виджета как в Плазме: настроить, копировать, альтернативы, режим правки, удалить.
    void widgetMenu(int wi, int x, int y) {
        int alts[16];
        int nalt = widgetAlternatives(wid[wi].kind, alts, 16);
        const MenuItem mi[] = {
            { "Настроить виджет...", "settings", nullptr, 1, false, false },
            { "Копировать", "copy", nullptr, 4, false, false },
            { "Альтернативы...", "layers", nullptr, 5, nalt == 0, false },
            { nullptr, nullptr, nullptr, 0, false, false },
            { "Режим правки", "pencil", nullptr, 2, false, false },
            { "Удалить виджет", "trash-2", nullptr, 3, false, false },
        };
        Point sp = toScreen(x, y);
        int id = wid[wi].id, kind = wid[wi].kind;
        Desktop* self = this;
        showMenu(this, sp.x, sp.y, mi, sizeof(mi) / sizeof(mi[0]), [self, id, kind, sp](int pick) {
            int at = self->widgetIndex(id);
            if (at < 0) return;
            if (pick == 1) openWidgetConfig(id, kind, [self, id]() { self->invalidateWidget(id); });
            else if (pick == 2) desktopEditMode(true);
            else if (pick == 3) self->removeWidgetAt(at);
            else if (pick == 4) self->copyWidget(at);
            else if (pick == 5) self->alternativesMenu(id, sp);
        });
    }

    int widgetIndex(int id) const { for (int i = 0; i < nw; ++i) if (wid[i].id == id) return i; return -1; }

    void alternativesMenu(int id, Point sp) {
        int at = widgetIndex(id);
        if (at < 0) return;
        int alts[16];
        int n = widgetAlternatives(wid[at].kind, alts, 16);
        MenuItem mi[16];
        for (int i = 0; i < n; ++i) { const WidgetInfo* w = winfo(alts[i]); mi[i] = { w->name, w->icon, nullptr, alts[i], false, false }; }
        Desktop* self = this;
        showMenu(this, sp.x, sp.y, mi, n, [self, id](int kind) { self->switchWidgetKind(id, kind); });
    }

    // Замена вида на месте: id и оформление остаются, размер берётся новый.
    void switchWidgetKind(int id, int kind) {
        int at = widgetIndex(id);
        const WidgetInfo* wi = winfo(kind);
        if (at < 0 || !wi || wid[at].kind == WK_NOTE || kind == WK_NOTE) return;
        DeskWidget& w = wid[at];
        invalidate(w.r.inset(-12));
        dropExt(w);
        w.kind = kind;
        w.r = clampW(Rect(w.r.x, w.r.y, wi->w, wi->h));
        bindExt(w);
        saveWidgets();
        invalidate(w.r.inset(-12));
    }

    // Копия рядом: тот же вид и оформление, у заметки ещё и текст.
    void copyWidget(int at) {
        if (at < 0 || at >= nw || nw >= MAX_WIDGETS) return;
        DeskWidget src = wid[at];
        int nid = freeId();
        if (src.kind == WK_NOTE) {
            char from[24], to[24]; noteName(src.id, from); noteName(nid, to);
            if (wid[at].ed) saveNote(wid[at]);
            if (fs::Node* f = fs::find(dataDir(), from)) fs::copy(f, dataDir(), to);
        }
        saveWidgetLook(nid, widgetLook(src.id));
        // Рядом справа, если влезает, иначе слева, иначе просто со сдвигом.
        Rect wa = work();
        int nx = src.r.right() + 20;
        if (nx + src.r.w > wa.w) nx = src.r.x - src.r.w - 20;
        int ny = src.r.y;
        if (nx < 0) { nx = src.r.x + 28; ny = src.r.y + 28; }
        placeWidget(src.kind, nid, Rect(nx, ny, src.r.w, src.r.h));
    }

    void invalidateWidget(int id) {
        for (int i = 0; i < nw; ++i) if (wid[i].id == id) invalidate(wid[i].r.inset(-12));
    }

    void removeWidgetAt(int i) {
        if (i < 0 || i >= nw) return;
        saveWidgetLook(wid[i].id, WidgetLook());
        if (wid[i].ed) {
            char nm[24]; noteName(wid[i].id, nm);
            fs::Node* f = fs::find(dataDir(), nm);
            if (f) fs::remove(f);
            removeWidget(wid[i].ed);
        }
        dropExt(wid[i]);
        for (int k = i + 1; k < nw; ++k) wid[k - 1] = wid[k];
        --nw;
        hoverW = -1;
        saveWidgets();
        invalidate();
    }

    static const TileGlyph* tileGlyph(const char* tile) {
        for (const TileGlyph& g : TILE_GLYPHS)
            if (!strcmp(g.tile, tile)) return icons::has(g.glyph) ? &g : nullptr;
        return nullptr;
    }

    // Ывак-95 (тема с bevel=1): значок - квадратная выпуклая кнопка, подпись без
    // скруглений, выделение синей плашкой с пунктиром, как на столе 95-го.
    void paintIcon95(Painter& p, int i) {
        const Theme& t = theme();
        const Fonts& F = fonts();
        Icon& ic = icons[i];
        Rect c = cellRect(ic.col, ic.row);
        Rect tr(c.x + (c.w - TILE) / 2, c.y + 6, TILE, TILE);
        bool drop = i == dropIcon;
        Rect face = bevel::button(p, tr, drop ? t.accentSoft : t.window, ic.sel, t);
        const TileGlyph* tg = ic.tile[0] ? tileGlyph(ic.tile) : nullptr;
        if (tg) {
            // Плитка программы по-девяностому: квадрат её цвета в утопленной рамке
            // и контурный значок, светлый на тёмном и тёмный на светлом.
            Rect in = face.inset(9);
            p.fill(in, rgb(tg->color));
            bevel::thin(p, in, t, true);
            u32 c = tg->color;
            int lum = (int)(((c >> 16) & 255) * 299 + ((c >> 8) & 255) * 587 + (c & 255) * 114) / 1000;
            p.iconCentered(tg->glyph, 28, in, lum < 140 ? rgb(0xFFFFFF) : rgb(0x161B26));
        } else if (ic.tile[0]) p.icon(ic.tile, TILE - 14, face.x + 7, face.y + 7);
        else {
            fs::Node* f = ic.node;
            p.iconCentered(nodeArt(f), 32, face);
        }
        int lw = CELL_W - 10, lh = 17;
        int h = imin(measureWrap(lw - 10, ic.label, F.small, lh), (ic.sel ? 4 : 2) * lh);
        int tw = imin(textWidth(F.small, ic.label) + 10, lw);
        Rect lr(c.x + (c.w - tw) / 2, tr.bottom() + 6, tw, h + 4);
        if (ic.sel) {
            p.fill(lr, rgb(0x0A246A));
            for (int x = lr.x; x < lr.right(); x += 2) { p.fill(Rect(x, lr.y, 1, 1), rgb(0xFFFFFF)); p.fill(Rect(x, lr.bottom() - 1, 1, 1), rgb(0xFFFFFF)); }
        } else {
            p.fill(lr, withAlpha(t.window, 230));
        }
        Color tc = ic.sel ? rgb(0xFFFFFF) : t.text;
        Painter::State st = p.save();
        p.clipRect(lr.inset(1, 1));
        if (textWidth(F.small, ic.label) <= lw - 12) p.textIn(lr, ic.label, F.small, tc, AL_CENTER | AL_VCENTER);
        else p.textWrap(Rect(lr.x + 4, lr.y + 2, lr.w - 8, h), ic.label, F.small, tc, lh);
        p.restore(st);
    }

    Ripples ripples;
    u64 lastBeat = 0;
    static constexpr int RIPPLE_MS = 16, IDLE_MS = 250;

    void paintIcon(Painter& p, int i) {
        if (theme().bevel) { paintIcon95(p, i); return; }
        const Theme& t = theme();
        const Fonts& F = fonts();
        Icon& ic = icons[i];
        Rect c = cellRect(ic.col, ic.row);
        Rect tr(c.x + (c.w - TILE) / 2, c.y + 6, TILE, TILE);
        bool drop = i == dropIcon;
        if (t.skin && (ic.sel || drop)) skin::row(p, c.inset(2, 0), { true, false, false, false, true });
        else if (ic.sel || drop) {
            Rect hr = tr.inset(-6, -6);
            p.fillRound(hr.offset(3, 3), RADIUS, t.hardShadow);
            p.fillRound(hr, RADIUS, drop ? t.accentSoft : t.card);
            p.strokeRound(hr, RADIUS, 2, drop ? t.accent : t.ink);
        }
        if (ic.tile[0]) p.icon(ic.tile, TILE, tr.x, tr.y);
        else {
            fs::Node* f = ic.node;
            if (t.skin == SKIN_ZEN) {
                Color tint = fileTint(f);
                const char* ico = fileIcon(f);
                if (isShortcut(f)) { char v[8]; tint = rgb(0x8A94A6); ico = "trash-2"; if (!shortcutValue(f, "trash", v, sizeof(v))) ico = "link"; }
                // У Дзена всё на столе лежит галькой: корзина, папки и файлы тоже.
                Color stone = mix(tint, rgb(0x8AA597), 90);
                p.fillCircle(tr.x + TILE / 2.0f + 0.5f, tr.y + TILE * 0.545f, TILE / 2.0f - 1, rgba(0x1E3328, 46));
                p.fillRoundGradientV(tr.inset(1), TILE / 2.0f - 1, mix(stone, rgb(0xFFFFFF), 52), mix(stone, rgb(0x1E3A30), 30));
                p.iconCentered(ico, 24, tr, rgb(0xFFFDF4));
            } else p.iconCentered(nodeArt(f), TILE + 8, tr);   // фигура без плитки: крупнее, чтобы не терялась рядом с ними
        }

        int lw = CELL_W - 10;
        int lines = ic.sel ? 4 : 2;
        int lh = 17;
        int h = imin(measureWrap(lw - 10, ic.label, F.small, lh), lines * lh);
        int tw = imin(textWidth(F.small, ic.label) + 12, lw);
        Rect lr(c.x + (c.w - tw) / 2, tr.bottom() + 8, tw, h + 6);
        if (t.skin) {
            bool fits = textWidth(F.small, ic.label) <= lw - 12;
            if (fits) skin::haloText(p, lr.offset(0, -3), ic.label, F.small, AL_CENTER | AL_VCENTER, false, 0, wallpaperLum(lr));
            else skin::haloText(p, Rect(lr.x + 5, lr.y, lr.w - 10, h), ic.label, F.small, 0, true, lh, wallpaperLum(lr));
            return;
        }
        p.fillRound(lr, RADIUS_S, ic.sel ? t.accent : t.card);
        p.strokeRound(lr, RADIUS_S, 1.5f, t.ink);
        Painter::State st = p.save();
        p.clipRect(lr.inset(2, 2));
        int one = textWidth(F.small, ic.label) <= lw - 12;
        if (one) p.textIn(lr, ic.label, F.small, ic.sel ? t.onAccent : t.text, AL_CENTER | AL_VCENTER);
        else p.textWrap(Rect(lr.x + 5, lr.y + 3, lr.w - 10, h), ic.label, F.small, ic.sel ? t.onAccent : t.text, lh);
        p.restore(st);
    }

    void paintContent(Painter& p) override {
        if (!loaded) return;
        if (ripples.active()) ripples.paint(p, *this);
        if (showIcons()) for (int i = 0; i < n; ++i) paintIcon(p, i);
        if (band) {
            const Theme& t = theme();
            p.fill(bandR, withAlpha(t.accent, 50));
            p.strokeRound(bandR, 2, 2, t.accent);
        }
        for (int i = 0; i < nw && showWidgets(); ++i) {
            paintDeskWidget(p, wid[i]);
        }
        if (g_editMode) paintEdit(p);
    }

    int selCount() const { int c = 0; for (int i = 0; i < n; ++i) c += icons[i].sel; return c; }
    void selectOnly(int k) { for (int i = 0; i < n; ++i) icons[i].sel = i == k; invalidate(); }

    void openIcon(int i) {
        if (i < 0 || i >= n) return;
        fs::Node* f = icons[i].node;
        if (fs::gone(f)) { reload(); return; }
        if (isShortcut(f)) { openShortcut(f); return; }
        openFile(f);
    }

    void openSelected() { for (int i = 0; i < n; ++i) if (icons[i].sel) openIcon(i); }

    static void copyName(char* d, const char* s, int cap) { int i = 0; for (; s[i] && i < cap - 1; ++i) d[i] = s[i]; d[i] = 0; }
    void trashSelected() {
        int done = 0, bad = 0;
        char last[256] = "";
        {
            UndoGroup g("Удаление");
            for (int i = 0; i < n; ++i) {
                if (!icons[i].sel) continue;
                if (moveToTrash(icons[i].node)) { ++done; copyName(last, icons[i].name, sizeof(last)); }
                else ++bad;
            }
        }
        if (bad) notify("В Корзину ушло не всё", "Часть файлов диск не отдал, они на месте.", "shield-alert", N_WARN);
        if (done == 1) trashedNote(last);
        if (done) reload();
    }

    void renameIcon(int i) {
        if (i < 0 || i >= n) return;
        Desktop* self = this;
        bool sc = isShortcut(icons[i].node);
        inputBox(nullptr, "Переименовать", sc ? "Новое имя ярлыка:" : "Новое имя:", icons[i].label, [self, sc](const char* nm) {
            int k = -1;
            for (int j = 0; j < self->n; ++j) if (self->icons[j].sel) { k = j; break; }
            if (k < 0 || !nm || !nm[0]) return;
            char full[fs::NAME_MAX + 1]; scopy(full, nm, sizeof(full));
            if (sc) scat(full, SHORTCUT_EXT, sizeof(full));
            if (eq(full, self->icons[k].name)) return;
            // Значок остаётся на своей клетке: раскладка помнит его по имени.
            renameAsk(nullptr, self->icons[k].node, full, [self](fs::Node* f) {
                for (int j = 0; j < self->n; ++j)
                    if (self->icons[j].node == f) { scopy(self->icons[j].name, f->name, sizeof(self->icons[j].name)); break; }
                self->saveLayout();
                self->reload();
            });
        }, "Переименовать");
    }

    void newFolder(int c, int r) {
        char nm[64]; fs::uniqueName(dir, "Новая папка", nullptr, nm, sizeof(nm));
        if (fs::Node* made = fs::mkdir(dir, nm)) { undoCreated("Создание", made); placeNext(nm, c, r); reload(); for (int i = 0; i < n; ++i) icons[i].sel = eq(icons[i].name, nm); renameIcon(findIcon(nm)); }
    }
    void newTextFile(int c, int r) {
        char nm[64]; fs::uniqueName(dir, "Новый текст", ".txt", nm, sizeof(nm));
        if (writeAll(dir, nm, "", 0)) { placeNext(nm, c, r); reload(); for (int i = 0; i < n; ++i) icons[i].sel = eq(icons[i].name, nm); invalidate(); }
    }
    int findIcon(const char* nm) const { for (int i = 0; i < n; ++i) if (eq(icons[i].name, nm)) return i; return -1; }
    void placeNext(const char* nm, int c, int r) {
        if (npend >= 8) return;
        freeCell(c, r);
        scopy(pendName[npend], nm, fs::NAME_MAX + 1); pendCol[npend] = c; pendRow[npend] = r; ++npend;
    }

    void arrange() {
        int order[MAX_ICONS]; for (int i = 0; i < n; ++i) order[i] = i;
        auto rank = [this](int i) { fs::Node* f = icons[i].node; return f->isDir ? 0 : isShortcut(f) ? 1 : 2; };
        for (int i = 1; i < n; ++i) {
            int v = order[i], j = i - 1;
            while (j >= 0 && (rank(order[j]) > rank(v) || (rank(order[j]) == rank(v) && strcmp(icons[order[j]].label, icons[v].label) > 0))) { order[j + 1] = order[j]; --j; }
            order[j + 1] = v;
        }
        int rows = rowsPerCol();
        for (int k = 0; k < n; ++k) { icons[order[k]].col = k / rows; icons[order[k]].row = k % rows; }
        saveLayout();
        invalidate();
    }

    // Меню значка как в Dolphin: открыть, буфер, путь, имя, корзина, свойства.
    void iconMenu(int i, int sx, int sy) {
        if (!icons[i].sel) selectOnly(i);
        fs::Node* f = icons[i].node;
        bool sc = isShortcut(f);
        bool multi = selCount() > 1;
        bool ro = !fs::canChange(f, fs::UID_USER);
        MenuItem mi[] = {
            { "Открыть", "external-link", "Enter", 1, false, false },
            { "Открыть в Редакторе", "notebook-pen", nullptr, 5, multi || f->isDir || sc, false },
            { "Показать в Файлах", "folder-open", nullptr, 2, sc || multi, false },
            { nullptr, nullptr, nullptr, 0, false, false },
            { "Вырезать", "scissors", "Ctrl+X", 6, multi || ro, false },
            { "Копировать", "copy", "Ctrl+C", 7, multi, false },
            { "Копировать путь", "link", nullptr, 8, multi, false },
            { "Сжать в zip", "archive", nullptr, 10, multi || sc, false },
            { nullptr, nullptr, nullptr, 0, false, false },
            { "Переименовать", "pencil", "F2", 3, multi, false },
            { sc ? "Удалить ярлык" : "В корзину", "trash-2", "Del", 4, false, false },
            { nullptr, nullptr, nullptr, 0, false, false },
            { "Свойства", "info", nullptr, 9, multi, false },
        };
        Desktop* self = this;
        showMenu(this, sx, sy, mi, sizeof(mi) / sizeof(mi[0]), [self, i](int id) {
            if (i >= self->n) return;
            fs::Node* it = self->icons[i].node;
            switch (id) {
                case 1: self->openSelected(); break;
                case 2: { char p[256]; fs::pathOf(self->dir, p, sizeof(p)); launch("files", p); break; }
                case 3: self->renameIcon(i); break;
                case 4: self->trashSelected(); break;
                case 5: { char p[256]; fs::pathOf(it, p, sizeof(p)); launch("notepad", p); break; }
                case 6: clipFiles(it, true); self->invalidate(); break;
                case 7: clipFiles(it, false); break;
                case 8: copyPathOf(it); break;
                case 9: showProperties(nullptr, it); break;
                case 10: {
                    char nm[128], err[96];
                    if (compressToZip(it, nm, sizeof(nm), err, sizeof(err))) { notify("Сжато", nm, "archive", N_OK); self->reload(); }
                    else notify("Не сжалось", err, "shield-alert", N_WARN);
                    break;
                }
            }
        });
    }

    // Вставка из буфера: новый значок встаёт в ту клетку, где щёлкнули.
    void pasteAt(int c, int r) {
        fs::Node* got = clipPaste(nullptr, dir);
        if (!got) return;
        placeNext(got->name, c, r);
        reload();
    }

    int firstSelected() const { for (int i = 0; i < n; ++i) if (icons[i].sel) return i; return -1; }

    void appShortcutMenu(int sx, int sy, int c, int r) {
        static MenuItem mi[40];
        int k = 0;
        for (int i = 0; i < appCount() && k < 40; ++i) {
            const AppInfo* a = appAt(i);
            if (eq(a->id, "welcome")) continue;
            mi[k++] = { a->name, a->icon, nullptr, 100 + i, false, false };
        }
        Desktop* self = this;
        showMenu(this, sx, sy, mi, k, [self, c, r](int id) {
            const AppInfo* a = appAt(id - 100);
            if (!a) return;
            char body[64]; scopy(body, "app=", sizeof(body)); scat(body, a->id, sizeof(body)); scat(body, "\n", sizeof(body));
            self->makeShortcut(a->name, body, c, r);
        }, 240);
    }

    void widgetMenu(int sx, int sy) {
        (void)sx; (void)sy;
        widgetGalleryOpen();
    }

    void deskMenu(int x, int y) {
        int c, r; cellAt(x, y, c, r);
        Point sp = toScreen(x, y);
        const MenuItem mi[] = {
            { "Создать папку", "folder-plus", nullptr, 1, false, false },
            { "Создать текстовый файл", "file-plus", nullptr, 2, false, false },
            { "Ярлык приложения…", "app-window", nullptr, 3, false, false },
            { "Добавить виджет…", "layout-grid", nullptr, 4, false, false },
            { "Вставить", "clipboard-paste", "Ctrl+V", 12, !clipNode(), false },
            { "Режим правки", "pencil", nullptr, 11, false, false },
            { "Упорядочить значки", "arrow-down-up", nullptr, 5, false, false },
            { nullptr, nullptr, nullptr, 0, false, false },
            { "Открыть терминал", "terminal", "Ctrl+Alt+T", 6, false, false },
            { "Открыть папку рабочего стола", "folder", nullptr, 7, false, false },
            { "Сменить обои", "image", nullptr, 8, false, false },
            { "Настройки", "settings", "Win+I", 9, false, false },
            { "Снимок экрана", "monitor", "PrtSc", 10, false, false },
        };
        Desktop* self = this;
        showMenu(this, sp.x, sp.y, mi, sizeof(mi) / sizeof(mi[0]), [self, c, r, sp](int id) {
            switch (id) {
                case 1: self->newFolder(c, r); break;
                case 2: self->newTextFile(c, r); break;
                case 3: self->appShortcutMenu(sp.x, sp.y, c, r); break;
                case 4: self->widgetMenu(sp.x, sp.y); break;
                case 11: desktopEditMode(!g_editMode); break;
                case 12: self->pasteAt(c, r); break;
                case 5: self->arrange(); break;
                case 6: launch("terminal"); break;
                case 7: { char p[256]; fs::pathOf(self->dir, p, sizeof(p)); launch("files", p); break; }
                case 8: {
                    int out = fb::outputAt(sp.x, sp.y);
                    setWallpaperOn(out, (wallpaperOn(out) + 1) % wallpaperCount());
                    break;
                }
                case 9: launch("settings", "personal"); break;
                case 10: screenshot(); break;
            }
        }, 250);
    }

public:
    bool makeShortcut(const char* name, const char* body, int c = -1, int r = -1) {
        if (!loaded) load();
        if (!dir) return false;
        char base[128]; scopy(base, name, sizeof(base));
        char nm[160];
        char full[160]; scopy(full, base, sizeof(full)); scat(full, SHORTCUT_EXT, sizeof(full));
        if (fs::find(dir, full)) fs::uniqueName(dir, base, SHORTCUT_EXT, nm, sizeof(nm)); else scopy(nm, full, sizeof(nm));
        if (!writeAll(dir, nm, body, (int)strlen(body))) return false;
        placeNext(nm, c, r);
        reload();
        return true;
    }

    void load() {
        ensureDir();
        char hp[200]; scopy(hp, shell::userHome(), sizeof(hp));
        scopy(homePath, hp, sizeof(homePath));
        n = 0;

        for (int i = 0; i < nw; ++i) if (wid[i].ed) removeWidget(wid[i].ed);
        nw = 0;
        loaded = true;
        reload();
        loadWidgets();
        invalidate();
    }

    void onMouseContent(const MouseEvent& e) override {
        if (!loaded) return;
        if (e.type == MOUSE_LEAVE) { hoverW = -1; return; }
        if (g_editMode && editMouse(e)) return;
        if (e.type == MOUSE_MOVE) {
            if (dragW >= 0 && (e.buttons & BTN_LEFT)) {
                Rect old = wid[dragW].r;
                Rect nr = clampW(Rect(e.x - dragDX, e.y - dragDY, old.w, old.h));
                if (nr != old) { wid[dragW].r = nr; placeEditor(wid[dragW]); invalidate(editHalo(old)); invalidate(editHalo(nr)); }
                return;
            }
            if (band && (e.buttons & BTN_LEFT)) {
                Rect old = bandR;
                int x0 = imin(pressX, e.x), y0 = imin(pressY, e.y);
                bandR = Rect(x0, y0, imax(pressX, e.x) - x0, imax(pressY, e.y) - y0);
                bool add = e.mods & keyboard::M_CTRL;
                for (int i = 0; i < n; ++i) {
                    bool in = iconHit(i).intersects(bandR);
                    if (in) icons[i].sel = true; else if (!add) icons[i].sel = false;
                }
                invalidate(old.unite(bandR).inset(-CELL_W, -CELL_H));
                return;
            }
            if (pressIcon >= 0 && (e.buttons & BTN_LEFT)) {
                if (imax(e.x - pressX, pressX - e.x) > 5 || imax(e.y - pressY, pressY - e.y) > 5) { startDrag(); pressIcon = -1; }
                return;
            }
            return;
        }
        if (e.type == MOUSE_UP) {
            if (dragW >= 0 || sizeW >= 0) { dragW = sizeW = -1; saveWidgets(); }
            if (band) { band = false; invalidate(bandR.inset(-4, -4)); }
            pressIcon = -1;
            return;
        }
        if (e.type != MOUSE_DOWN) return;

        int wi = widgetAt(e.x, e.y);
        if (wi >= 0) {
            setFocus(nullptr);
            if (e.button == BTN_RIGHT) { widgetMenu(wi, e.x, e.y); return; }
            if (e.button != BTN_LEFT) return;
            if (wid[wi].ext && wid[wi].ext->click && wid[wi].ext->click(wid[wi].r, e.x, e.y, wid[wi].st)) { invalidate(wid[wi].r); return; }
            if (wid[wi].kind == WK_PLAYER) {
                if (widgetPlayBtn(wid[wi]).contains(e.x, e.y)) { if (player::active()) player::pause(!player::paused()); else launch("audias"); invalidate(wid[wi].r); return; }
                for (int d = -1; d <= 1; d += 2) {
                    if (!widgetSkipBtn(wid[wi], d).contains(e.x, e.y)) continue;
                    player::step(d);
                    invalidate(wid[wi].r);
                    return;
                }
                if (e.clicks == 2) { launch("audias"); return; }
            }
            if (e.clicks == 2 && wid[wi].kind == WK_CALENDAR) { launch("calendar"); return; }
            if (e.clicks == 2 && wid[wi].kind == WK_CLOCK) { launch("clock"); return; }
            if (e.clicks == 2 && wid[wi].kind == WK_SYSTEM) { launch("taskmgr"); return; }

            return;
        }
        setFocus(nullptr);
        int i = iconAt(e.x, e.y);
        bool ctrl = e.mods & keyboard::M_CTRL;
        if (e.button == BTN_RIGHT) {
            Point sp = toScreen(e.x, e.y);
            if (i >= 0) iconMenu(i, sp.x, sp.y);
            else { selectOnly(-1); deskMenu(e.x, e.y); }
            return;
        }
        if (e.button != BTN_LEFT) return;
        if (i >= 0) {
            if (e.clicks == 2) { selectOnly(i); openIcon(i); return; }
            if (ctrl) { icons[i].sel = !icons[i].sel; invalidate(); return; }
            if (!icons[i].sel) selectOnly(i);
            pressIcon = i; pressX = e.x; pressY = e.y;
            return;
        }
        if (!ctrl) selectOnly(-1);
        if (theme().skin == SKIN_ZEN && cfgInt("wall.ripples", 1)) { ripples.drop(e.x, e.y); setTimer(RIPPLE_MS); }
        band = true; pressX = e.x; pressY = e.y; bandR = Rect(e.x, e.y, 0, 0);
    }

    void startDrag() {
        static DragData d;
        d = DragData();
        int first = -1;
        for (int i = 0; i < n && d.count < DragData::MAX; ++i) if (icons[i].sel) {
            fs::pathOf(icons[i].node, d.paths[d.count], sizeof(d.paths[0]));
            if (first < 0 || i == pressIcon) first = i;
            ++d.count;
        }
        if (!d.count) return;
        if (d.count == 1) scopy(d.label, icons[first].label, sizeof(d.label));
        else { char nb[8]; numStr((u64)d.count, nb); scopy(d.label, nb, sizeof(d.label)); scat(d.label, " объекта", sizeof(d.label)); }
        scopy(d.icon, icons[first].tile[0] ? "app-window" : nodeArt(icons[first].node), sizeof(d.icon));
        d.source = this;
        dragFrom = pressIcon >= 0 ? pressIcon : first;
        wm::beginDrag(d);
    }
    int dragFrom = -1;

    fs::Node* dropTarget(int x, int y, const DragData& d, int& folderIcon) {
        folderIcon = -1;
        int i = iconAt(x, y);
        if (i >= 0 && icons[i].node->isDir && !(d.source == this && icons[i].sel)) { folderIcon = i; return icons[i].node; }
        return dir;
    }
    int effectFor(const DragData& d, fs::Node* dest) {
        if (!dest || !dest->isDir || !fs::canCreateIn(dest, fs::UID_USER)) return DROP_NONE;
        if (d.source == this && dest == dir) return DROP_MOVE;
        bool copy = keyboard::mods() & keyboard::M_CTRL;
        int ok = 0;
        for (int k = 0; k < d.count; ++k) {
            fs::Node* f = fs::lookup(d.paths[k], nullptr);
            if (!f || f == dest || f->parent == dest) continue;
            if (f->isDir && fs::isAncestor(f, dest)) continue;
            if (!fs::canChange(f, fs::UID_USER) || mount::find(f) != mount::find(dest)) copy = true;
            ++ok;
        }
        return ok ? (copy ? DROP_COPY : DROP_MOVE) : DROP_NONE;
    }
    static int widgetInDrag(const DragData& d) {
        const char* p = d.paths[0];
        if (d.count != 1 || strncmp(p, "widget:", 7)) return 0;
        const char* n = p + 7;
        return parseInt(n);
    }

    int onDragOver(int x, int y, const DragData& d) override {
        if (!loaded) return DROP_NONE;
        if (widgetInDrag(d)) return DROP_COPY;
        int fi;
        fs::Node* dest = dropTarget(x, y, d, fi);
        int eff = effectFor(d, dest);
        int ndrop = eff != DROP_NONE ? fi : -1;
        if (ndrop != dropIcon) { dropIcon = ndrop; invalidate(); }
        return eff;
    }
    void onDragLeave() override { if (dropIcon >= 0) { dropIcon = -1; invalidate(); } }
    void onDrop(int x, int y, const DragData& d, int effect) override {
        if (int kind = widgetInDrag(d)) { addWidgetAt(kind, x, y); return; }
        int fi;
        fs::Node* dest = dropTarget(x, y, d, fi);
        onDragLeave();
        if (effectFor(d, dest) == DROP_NONE) return;
        int c, r; cellAt(x, y, c, r);
        if (d.source == this && dest == dir) {
            int from = dragFrom >= 0 && dragFrom < n ? dragFrom : -1;
            if (from < 0) return;
            int dc = c - icons[from].col, dr = r - icons[from].row;
            int rows = rowsPerCol(), cols = colsMax();
            for (int i = 0; i < n; ++i) if (icons[i].sel) { icons[i].col = -1 - icons[i].col; }
            for (int pass = 0; pass < 2; ++pass)
                for (int i = 0; i < n; ++i) if (icons[i].sel && icons[i].col < 0) {
                    int oc = -1 - icons[i].col;
                    int nc = iclamp(oc + dc, 0, cols - 1), nr = iclamp(icons[i].row + dr, 0, rows - 1);
                    if (pass == 0 && iconAtCell(nc, nr, i) >= 0) continue;
                    freeCell(nc, nr, i);
                    icons[i].col = nc; icons[i].row = nr;
                }
            saveLayout();
            invalidate();
            return;
        }
        auto* self = this;
        UndoGroup undo(effect != DROP_COPY ? "Перенос" : "Копирование");
        for (int k = 0; k < d.count; ++k) {
            fs::Node* f = fs::lookup(d.paths[k], nullptr);
            if (!f || f == dest || f->parent == dest || (f->isDir && fs::isAncestor(f, dest))) continue;
            fs::Node* got = transfer(nullptr, f, dest, effect != DROP_COPY, [self]() { self->reload(); });
            if (got && dest == dir) { placeNext(got->name, c, r); r = imin(r + 1, rowsPerCol() - 1); }
        }
        reload();
    }

    bool onKeyContent(const KeyEvent& e) override {
        if (!e.down || !loaded) return false;
        using namespace keyboard;
        bool ctrl = e.mods & M_CTRL;
        if (e.key == K_DELETE) { trashSelected(); return true; }
        if (e.key == K_ENTER) { openSelected(); return true; }
        if (e.key == K_SPACE && !ctrl && firstSelected() >= 0) {
            Desktop* self = this;
            quickLook(nullptr, icons[firstSelected()].node, [self](int d) -> fs::Node* {
                int to = self->firstSelected() + d;
                if (to < 0 || to >= self->n) return nullptr;
                self->selectOnly(to);
                return self->icons[to].node;
            });
            return true;
        }
        if (e.key == K_F2) { for (int i = 0; i < n; ++i) if (icons[i].sel) { renameIcon(i); break; } return true; }
        if (e.key == K_ESC) { selectOnly(-1); return true; }
        if (ctrl && (e.key == 'c' || e.key == 'x') && firstSelected() >= 0) {
            clipFiles(icons[firstSelected()].node, e.key == 'x' && fs::canChange(icons[firstSelected()].node, fs::UID_USER));
            invalidate();
            return true;
        }
        if (ctrl && e.key == 'v') { pasteAt(-1, -1); return true; }
        if (ctrl && (e.key == 'z' || e.key == 'y')) {
            if (e.key == 'y' || (e.mods & M_SHIFT)) redoFiles(); else undoFiles();
            reload();
            return true;
        }
        if (ctrl && (e.key == 'a' || e.key == 'A')) { for (int i = 0; i < n; ++i) icons[i].sel = true; invalidate(); return true; }
        if (e.key == K_F5) { reload(); return true; }

        int dc = e.key == K_LEFT ? -1 : e.key == K_RIGHT ? 1 : 0, dr = e.key == K_UP ? -1 : e.key == K_DOWN ? 1 : 0;
        if (dc || dr) {
            int cur = -1; for (int i = 0; i < n; ++i) if (icons[i].sel) { cur = i; break; }
            if (cur < 0) { if (n) selectOnly(0); return true; }
            int best = -1, bd = 1 << 30;
            for (int i = 0; i < n; ++i) {
                if (i == cur) continue;
                int ddc = icons[i].col - icons[cur].col, ddr = icons[i].row - icons[cur].row;
                if ((dc && ddc * dc <= 0) || (dr && ddr * dr <= 0)) continue;
                int dist = (dc ? imax(ddc, -ddc) * 4 + imax(ddr, -ddr) * 8 : imax(ddr, -ddr) * 4 + imax(ddc, -ddc) * 8);
                if (dist < bd) { bd = dist; best = i; }
            }
            if (best >= 0) selectOnly(best);
            return true;
        }
        return false;
    }

    void tickWidgets() {
        u64 now = wm::nowMs();
        for (int i = 0; i < nw; ++i) {
            DeskWidget& w = wid[i];
            if (!w.ext || !w.ext->tickMs || now < w.nextTick) continue;
            w.nextTick = now + (u64)w.ext->tickMs;
            if (w.ext->tick) w.ext->tick(w.st);
            invalidate(w.r);
        }
    }
    int widgetPace() const {
        int ms = IDLE_MS;
        for (int i = 0; i < nw && showWidgets(); ++i) if (wid[i].ext && wid[i].ext->tickMs) ms = imin(ms, wid[i].ext->tickMs);
        return ms;
    }

    void onTimer() override {
        // Круги на воде и стрелки приборов просят кадр чаще, остальному столу хватает
        // прежних четырёх раз в секунду.
        if (ripples.active()) invalidate(ripples.tick());
        if (loaded && !sessionActive()) tickWidgets();
        int pace = ripples.active() ? RIPPLE_MS : widgetPace();
        if (timerMs != pace) setTimer(pace);
        if (wm::nowMs() - lastBeat < (u64)IDLE_MS) return;
        lastBeat = wm::nowMs();
        Form::onTimer();

        if (!second && fb::attachPendingOutput()) { loadDisplayLayout(); displayChanged(); }
        if (second && fb::secondaryOutput() < 0) { visible = false; return; }
        if (frame != wantedFrame()) {
            setFrame(wantedFrame());
            if (loaded) { reload(); for (int i = 0; i < nw; ++i) { wid[i].r = clampW(wid[i].r); placeEditor(wid[i]); } }
        }
        if (sessionActive()) return;
        if (!loaded || !eq(homePath, shell::userHome())) { load(); return; }
        // Файлы прошивки лежат в домашней папке, поэтому только после входа.
        if (!second) secondMonitorPoll();
        if (!second && !graphicsChecked) { graphicsChecked = true; applyGraphicsMode(); }
        {
            // Замок дерева может держать запись программы Linux на флешку: тогда сверим папку
            // на следующем такте, а не будем ждать (журнал 0020: стол стоял по 350-500 мс).
            MutexTry fsTry(fs::treeLock());
            static bool english = ui::locale::english;
            if (fsTry.ok && english != ui::locale::english && dragW < 0 && !band) { english = ui::locale::english; reload(); invalidate(); }
            else if (fsTry.ok && fs::changeSeq() != seenSeq && dragW < 0 && !band) {
                seenSeq = fs::changeSeq();
                bool changed = false;
                int k = 0;
                fs::list(dir);
                for (fs::Node* c = dir ? dir->firstChild : nullptr; c; c = c->nextSibling) {
                    if (c->flags & fs::NF_HIDDEN || c->name[0] == '.') continue;
                    if (k >= n || icons[k].node != c || !eq(icons[k].name, c->name)) { changed = true; break; }
                    ++k;
                }
                if (changed || k != n || !dir || fs::gone(dir)) reload();
                if (trashChanged()) invalidate();
            }
        }
        u64 now = wm::nowMs();
        for (int i = 0; i < nw; ++i) if (wid[i].dirty && now - wid[i].editedMs > 1500) saveNote(wid[i]);
        rtc::DateTime d = rtc::local();
        if (d.minute != lastMinute) {
            lastMinute = d.minute;
            for (int i = 0; i < nw; ++i)
                if (wid[i].kind == WK_CLOCK || wid[i].kind == WK_CALENDAR || wid[i].kind == WK_BIG) invalidate(wid[i].r);
        }
        if (d.second != lastSecond) {
            lastSecond = d.second;
            for (int i = 0; i < nw; ++i) if (wid[i].kind == WK_ROUND || widgetWantsSeconds(wid[i])) invalidate(wid[i].r);
        }
        bool slow = now - lastSlow > 2000;
        if (slow) lastSlow = now;
        for (int i = 0; i < nw; ++i) {
            if (wid[i].kind == WK_SYSTEM && slow) invalidate(wid[i].r);
            if (wid[i].kind == WK_PLAYER && (player::gen() + nowPlayingGen() != playerGen || (player::active() && !player::paused()))) invalidate(wid[i].r);
        }
        playerGen = player::gen() + nowPlayingGen();
    }

    // Рисует виджет во временной ячейке: галерея так получает живые превью.
    void preview(Painter& p, int kind, Rect r) {
        DeskWidget& w = wid[MAX_WIDGETS];
        w = DeskWidget();
        w.kind = kind; w.r = r;
        bindExt(w);
        int hover = hoverW; hoverW = -1;
        if (w.st && w.ext->tick) w.ext->tick(w.st);
        paintDeskWidget(p, w);
        hoverW = hover;
        dropExt(w);
    }

    bool onCloseRequest() override { return false; }
    ~Desktop() override { for (int i = 0; i < nw; ++i) if (wid[i].dirty) saveNote(wid[i]); }
};
}

namespace {
Desktop* deskUnder(Point at) {
    if (g_desk2 && g_desk2->visible && g_desk2->frame.contains(at.x, at.y)) return g_desk2;
    return g_desk;
}
}

int widgetKindCount() { return WINFO_N + extWidgetCount() + customWidgetCount(); }
const WidgetInfo* widgetKindAt(int i) {
    if (i < WINFO_N) return &WINFO[i];
    const ExtWidget* e = i - WINFO_N < extWidgetCount() ? extWidgetAt(i - WINFO_N) : customWidgetAt(i - WINFO_N - extWidgetCount());
    return e ? &e->info : nullptr;
}
const char* widgetKindDesc(int kind) {
    const ExtWidget* e = extWidgetByKind(kind);
    return e ? e->desc : "";
}
void desktopAddWidget(int kind, Point screen) {
    if (Desktop* d = deskUnder(screen)) d->addWidget(kind);
}

void desktopEditMode(bool on) {
    if (on == g_editMode) return;
    g_editMode = on;
    wm::parkWindows(on);
    if (!on) widgetGalleryClose();
    if (g_desk) g_desk->setEditing(on);
    if (g_desk2) g_desk2->setEditing(on);
    applyWinter();
}

bool desktopEditing() { return g_editMode; }

void desktopPreviewWidget(Painter& p, int kind, Rect r) { if (g_desk) g_desk->preview(p, kind, r); }

void desktopCreate() {
    if (g_desk) return;
    g_desk = new Desktop(false);
    wm::add(g_desk, false);
}

void desktopOutputsChanged() {
    bool on = fb::secondaryOutput() >= 0;
    if (on && !g_desk2) {
        g_desk2 = new Desktop(true);
        wm::add(g_desk2, false);
    }
    if (g_desk2) { g_desk2->visible = on; g_desk2->invalidate(); }
    if (g_desk) g_desk->setFrame(g_desk->wantedFrame());
    if (g_desk2 && on) g_desk2->setFrame(g_desk2->wantedFrame());
}

// Живой фон рисует прямо в обои, поэтому значки и виджеты над изменившимся
// куском надо нарисовать заново, иначе фигуры их затирают.
void desktopDamage(Rect r) {
    if (g_desk) g_desk->invalidate(Rect(r.x - g_desk->frame.x, r.y - g_desk->frame.y, r.w, r.h));
    if (g_desk2) g_desk2->invalidate(Rect(r.x - g_desk2->frame.x, r.y - g_desk2->frame.y, r.w, r.h));
}
// damageAll только пересобирает экран из готовых картинок окон. Стол надо именно
// перерисовать, иначе выключенные значки так и висят.
void desktopRepaint() { if (g_desk) g_desk->invalidate(); if (g_desk2) g_desk2->invalidate(); }

bool desktopAddShortcut(const char* name, const char* body) {
    return g_desk && g_desk->makeShortcut(name, body);
}

bool openShortcut(fs::Node* f) {
    char v[200];
    if (shortcutValue(f, "app", v, sizeof(v))) {
        char arg[200];
        bool has = shortcutValue(f, "arg", arg, sizeof(arg));
        if (findApp(v)) return launch(v, has ? arg : nullptr) != nullptr;
        notify("Ярлык", "Такого приложения в системе нет.", "app-window", N_WARN);
        return false;
    }
    if (shortcutValue(f, "prog", v, sizeof(v))) return launchProgram(v) != nullptr;
    if (shortcutValue(f, "url", v, sizeof(v))) return openInBrowser(v);
    if (shortcutValue(f, "trash", v, sizeof(v))) { char p[256]; fs::pathOf(trashDir(), p, sizeof(p)); return launch("files", p) != nullptr; }
    if (shortcutValue(f, "path", v, sizeof(v))) {
        fs::Node* t = fs::resolve(v, nullptr);
        if (!t) { notify("Ярлык", "Файла, на который ведёт ярлык, больше нет.", "link", N_WARN); return false; }
        return openFile(t);
    }
    return launch("notepad", nullptr) != nullptr;
}
}
