// ЫвакОС - окно "Шрифты": что есть в системе, образец, свои файлы TTF и OTF, выбор шрифта
// для Терминала, "Редактора" и надписей системы.
#include "applist.hpp"
#include "fileutil.hpp"
#include "ownfonts.hpp"
#include "../lib/string.h"
#include "../ui/dialogs.hpp"
#include "../ui/locale.hpp"

namespace yvak::desk {
namespace {
constexpr int LIST_W = 300, PAD = 16, ROW_H = 54, BTN_H = 36;
constexpr int SIZES[] = { 14, 18, 24, 36, 56 };

void scopy(char* d, const char* s, int cap) { int i = 0; for (; s && s[i] && i < cap - 1; ++i) d[i] = s[i]; d[i] = 0; }

class FontsWin : public Form {
public:
    int fam[MAX_VEC_FAMILIES];
    int n = 0;
    u32 seen = 0;
    ListView* list;
    Button *bAdd, *bDrop, *bTerm, *bEdit, *bUi, *bUiBack;

    FontsWin() : Form("Шрифты", 980, 640) {
        minW = 820; minH = 480;
        FontsWin* self = this;
        list = add(new ListView());
        list->rowH = ROW_H;
        list->count = [self]() { return self->n; };
        list->paintRow = [self](Painter& p, int i, Rect r, bool sel, bool) { self->paintOne(p, i, r, sel); };
        list->onSelect = [self](int) { self->buttons(); self->invalidate(); };
        bAdd = add(new Button("Добавить шрифт…", BTN_SECONDARY, "plus"));
        bAdd->onClick = [self]() {
            fileDialog(self, FD_OPEN, "Файл шрифта: TTF или OTF", nullptr, nullptr, [self](const char* p) { self->install(p); });
        };
        bDrop = add(new Button("", BTN_ICON, "trash-2"));
        bDrop->onClick = [self]() { if (fontForget(self->current())) self->reload(-1); };
        bTerm = add(new Button("В Терминал", BTN_SECONDARY, "terminal"));
        bTerm->onClick = [self]() { self->toggle("term.family"); };
        bEdit = add(new Button("В Редактор", BTN_SECONDARY, "file-text"));
        bEdit->onClick = [self]() { self->toggle("editor.family"); };
        bUi = add(new Button("Для всей системы", BTN_PRIMARY, "type"));
        bUi->onClick = [self]() { self->toggle("ui.font"); };
        bUiBack = add(new Button("Вернуть обычный", BTN_GHOST, "rotate-ccw"));
        bUiBack->onClick = [self]() { fontChoose("ui.font", 0); self->buttons(); };
        reload(-1);
        layout();
        setTimer(500);
        setFocus(list);
    }

    int current() const { return list->selected >= 0 && list->selected < n ? fam[list->selected] : 0; }

    void reload(int pick) {
        int was = pick >= 0 ? pick : current();
        n = 0;
        for (int i = 0, k = vecFamilies(); i < k; ++i) {
            int f = VEC_FAMILY + i;
            if (vecFamilyName(f)[0] && !fontHidden(f)) fam[n++] = f;
        }
        list->selected = n ? 0 : -1;
        for (int i = 0; i < n; ++i) if (fam[i] == was) list->selected = i;
        if (list->selected >= 0) list->ensureVisible(list->selected);
        seen = fontsChanged();
        buttons();
        invalidate();
    }
    void onTimer() override { Form::onTimer(); if (seen != fontsChanged()) reload(-1); }

    // Повторное нажатие возвращает обычный шрифт.
    void toggle(const char* key) {
        int f = current();
        fontChoose(key, fontChosen(key, 0) == f ? 0 : f);
        buttons();
        wm::damageAll();
    }
    void buttons() {
        int f = current();
        bDrop->enabled = f && vecFamilyOwn(f);
        bTerm->enabled = f && vecFamilyMono(f);
        bEdit->enabled = bUi->enabled = f != 0;
        bTerm->checked = f && fontChosen("term.family", 0) == f;
        bEdit->checked = f && fontChosen("editor.family", 0) == f;
        bUi->checked = f && fontChosen("ui.font", 0) == f;
        bUiBack->enabled = fontChosen("ui.font", 0) != 0;
        invalidate();
    }

    void install(const char* path) {
        const char* why = "";
        int f = fontInstall(path, &why);
        if (f < 0) { messageBox(this, "Шрифт не добавлен", why, "ОК", DLG_ERROR, nullptr); return; }
        reload(f);
        notify("Шрифты", why[0] ? why : "Шрифт добавлен", "type", why[0] ? N_WARN : N_INFO);
    }

    void layout() override {
        int h = clientH(), y = h - BTN_H - 12;
        list->setRect(Rect(0, 0, LIST_W, y - 8));
        bAdd->r = Rect(12, y, LIST_W - 12 - 46, BTN_H);
        bDrop->r = Rect(LIST_W - 42, y, 36, BTN_H);
        int x = LIST_W + PAD;
        bTerm->r = Rect(x, y, 134, BTN_H); x += 140;
        bEdit->r = Rect(x, y, 134, BTN_H); x += 140;
        bUi->r = Rect(x, y, 186, BTN_H); x += 192;
        bUiBack->r = Rect(x, y, 176, BTN_H);
        invalidate();
    }

    void paintOne(Painter& p, int i, Rect r, bool sel) {
        const Theme& t = theme();
        int f = fam[i];
        p.textIn(Rect(r.x + 14, r.y + 4, r.w - 28, 28), vecFamilyName(f), font(18, REGULAR, f), sel ? t.accent : t.text);
        p.textIn(Rect(r.x + 14, r.y + 32, r.w - 28, 16), locale::tr(vecFamilyOwn(f) ? "Добавлен вами" : vecFamilyMono(f) ? "Моноширинный" : "Обычный"), fonts().caption, t.textDim);
    }

    void paintContent(Painter& p) override {
        Form::paintContent(p);
        int f = current();
        const Theme& t = theme();
        Rect r(LIST_W, 0, clientW() - LIST_W, clientH() - BTN_H - 20);
        p.vline(LIST_W, 0, clientH(), t.border);
        if (!f) return;
        Painter::State was = p.save();
        p.clipRect(r);
        int y = 14, x = r.x + PAD, w = r.w - PAD * 2;
        for (int size : SIZES) {
            const Face* a = font(size, REGULAR, f);
            p.textIn(Rect(x, y, w, lineHeight(a)), size < 30 ? "Съешь же ещё этих мягких французских булок, 0123456789" : "ЫвакОС Ёж Жук Щи", a, t.text);
            y += lineHeight(a) + 8;
        }
        const Face* b = font(24, BOLD, f);
        p.textIn(Rect(x, y, w, lineHeight(b)), "Жирный: Привет, мир!", b, t.text); y += lineHeight(b) + 8;
        const Face* c = font(18, REGULAR, f);
        static const char* const LINES[] = { "АБВГДЕЁЖЗИЙКЛМНОПРСТУФХЦЧШЩЪЫЬЭЮЯ", "абвгдеёжзийклмнопрстуфхцчшщъыьэюя", "ABCDEFGHIJKLMNOPQRSTUVWXYZ", "The quick brown fox jumps", "0O 1lI {}[]() <=> != && @#$%" };
        for (const char* s : LINES) { p.textIn(Rect(x, y, w, lineHeight(c)), s, c, t.textDim); y += lineHeight(c) + 4; }
        p.restore(was);
    }
};
}

Window* launchFonts(const char* arg) {
    FontsWin* w = new FontsWin();
    w->setIcon("app-charmap");
    w->centerOn(nullptr);
    wm::add(w, true);
    if (arg && arg[0]) w->install(arg);
    return w;
}
}
