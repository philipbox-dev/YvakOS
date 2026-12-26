// ЫвакОС - Конструктор виджетов: свой виджет собирается мышью из текста, часов, картинок,
// полосок и кнопок, как форма в Qt Designer. Слева палитра и список элементов, посередине
// полотно в настоящем размере, справа свойства. Файл .ywidget ложится в ~/Виджеты, оттуда
// виджет встаёт на рабочий стол через галерею или кнопкой "На рабочий стол".
#include "../ui/locale.hpp"
#include "applist.hpp"
#include "fileutil.hpp"
#include "custom_widget.hpp"
#include "desk_widgets.hpp"
#include "../drivers/keyboard.hpp"
#include "../lib/string.h"

namespace yvak::desk {
namespace {
using namespace yw;

constexpr int WIN_W = 1240, WIN_H = 780;
constexpr int TOOL_H = 56, LEFT_W = 190, RIGHT_W = 330, PAD = 12, FOOT_H = 34;
constexpr int PAL_BTN_H = 34, PAL_GAP = 6, LIST_ROW = 26;
constexpr int GRID = 4, HANDLE = 10, NUDGE_BIG = 10;
constexpr int UNDO_N = 24;
constexpr int SAVE_CAP = 16384;
const char* const DIR_NAME = "Виджеты";
const char* const PAL_ICON[T_COUNT] = { "type", "square", "circle", "image", "gauge", "clock", "star", "mouse-pointer" };

void scopy(char* d, const char* s, int cap) { int i = 0; if (s) for (; s[i] && i < cap - 1; ++i) d[i] = s[i]; d[i] = 0; }
void scat(char* d, const char* s, int cap) { s = ui::locale::part(s); int n = (int)strlen(d); scopy(d + n, s, cap - n); }

int parseNum(const char* s, int def) {
    int sign = 1, v = 0;
    bool any = false;
    while (*s == ' ') ++s;
    if (*s == '-') { sign = -1; ++s; }
    for (; *s >= '0' && *s <= '9'; ++s) { v = v * 10 + (*s - '0'); any = true; if (v > 100000) break; }
    return any ? v * sign : def;
}
void numText(int v, char* out) {
    char b[12]; int k = 0, o = 0;
    bool neg = v < 0;
    unsigned u = neg ? (unsigned)-v : (unsigned)v;
    do { b[k++] = (char)('0' + u % 10); u /= 10; } while (u);
    if (neg) out[o++] = '-';
    while (k) out[o++] = b[--k];
    out[o] = 0;
}
void colorText(u32 c, char* out) {
    if (!c) { out[0] = 0; return; }
    const char* hx = "0123456789ABCDEF";
    out[0] = '#';
    u32 rgb = c & 0xFFFFFF, a = c >> 24;
    for (int i = 0; i < 6; ++i) out[1 + i] = hx[(rgb >> (20 - 4 * i)) & 15];
    int n = 7;
    if (a != 255) { out[7] = hx[a >> 4]; out[8] = hx[a & 15]; n = 9; }
    out[n] = 0;
}
int snap(int v) { return (v + (v >= 0 ? GRID / 2 : -GRID / 2)) / GRID * GRID; }

// Готовые заготовки: с пустого листа начинать скучно.
void templateClock(Doc& d) {
    d = Doc();
    scopy(d.name, "Часы с датой", NAME_CAP);
    d.w = 320; d.h = 170;
    Elem t = fresh(T_TEXT, 16, 14); t.w = 288; t.h = 80; t.size = 64; t.bold = true; t.align = A_CENTER;
    d.e[d.n++] = t;
    Elem dt = fresh(T_TEXT, 16, 96); dt.w = 288; dt.h = 30; dt.size = 18; dt.align = A_CENTER;
    scopy(dt.text, "{день_недели}, {день} {месяц}", TEXT_CAP);
    d.e[d.n++] = dt;
    Elem b = fresh(T_BAR, 40, 138); b.w = 240; b.h = 8; b.radius = 4; b.source = S_DAY;
    d.e[d.n++] = b;
}
void templateMonitor(Doc& d) {
    d = Doc();
    scopy(d.name, "Монитор", NAME_CAP);
    d.w = 340; d.h = 170;
    const int src[3] = { S_CPU, S_MEM, S_DISK };
    const char* lbl[3] = { "{цп}%", "{память}%", "{диск}%" };
    const char* cap[3] = { "Процессор", "Память", "Диск" };
    for (int i = 0; i < 3; ++i) {
        Elem r = fresh(T_RING, 18 + i * 106, 18); r.w = r.h = 92; r.source = src[i];
        scopy(r.text, lbl[i], TEXT_CAP);
        d.e[d.n++] = r;
        Elem c = fresh(T_TEXT, 12 + i * 106, 118); c.w = 104; c.h = 28; c.size = 14; c.align = A_CENTER;
        scopy(c.text, cap[i], TEXT_CAP);
        d.e[d.n++] = c;
    }
}
void templateLaunch(Doc& d) {
    d = Doc();
    scopy(d.name, "Быстрые кнопки", NAME_CAP);
    d.w = 300; d.h = 150;
    const char* app[4] = { "files", "browser", "terminal", "settings" };
    const char* txt[4] = { "Файлы", "Ындекс", "Терминал", "Настройки" };
    for (int i = 0; i < 4; ++i) {
        Elem b = fresh(T_BUTTON, 14 + (i % 2) * 140, 18 + (i / 2) * 60);
        b.w = 132; b.h = 50;
        scopy(b.text, txt[i], TEXT_CAP);
        scopy(b.arg, app[i], ARG_CAP);
        d.e[d.n++] = b;
    }
}

class WidgetMaker : public Form {
public:
    Doc* doc = nullptr;
    Doc* undo[UNDO_N] = {};
    int undoTop = 0, undoAt = 0;
    YwImages imgs;
    char path[160] = {};
    bool modified = false;
    int sel = -1, hoverEl = -1;

    enum Drag { D_NONE, D_MOVE, D_SIZE };
    int drag = D_NONE;
    int grabX = 0, grabY = 0;
    bool dragPushed = false;

    Button* bNew; Button* bOpen; Button* bSave; Button* bDesk;
    Dropdown* dTemplate;
    Button* pal[T_COUNT];
    // Свойства элемента
    TextField* fX; TextField* fY; TextField* fW; TextField* fH;
    TextField* fText; TextField* fArg; TextField* fSize; TextField* fRadius;
    TextField* fColor; TextField* fBg;
    Button* bPick;
    Dropdown* dSource; Dropdown* dAlign;
    Switch* swBold;
    Button* bUp; Button* bDown; Button* bDup; Button* bDel;
    // Свойства виджета
    TextField* fName; TextField* fDocW; TextField* fDocH; TextField* fDocBg;
    Switch* swCard;
    bool loading = false;

    WidgetMaker() : Form("Конструктор виджетов", WIN_W, WIN_H) {
        doc = new Doc;
        templateClock(*doc);
        WidgetMaker* self = this;
        auto button = [&](const char* t, ButtonKind k, const char* icon, Fn<void()> fn) {
            Button* b = add(new Button(t, k, icon));
            b->onClick = fn;
            return b;
        };
        bNew = button("Новый", BTN_SECONDARY, "plus", [self]() { self->newDoc(); });
        bOpen = button("Открыть", BTN_SECONDARY, "folder", [self]() { self->openDialog(); });
        bSave = button("Сохранить", BTN_SECONDARY, "save", [self]() { self->save(); });
        bDesk = button("На рабочий стол", BTN_PRIMARY, "blocks", [self]() { self->toDesktop(); });
        dTemplate = add(new Dropdown());
        dTemplate->add("Заготовка...");
        dTemplate->add("Часы с датой");
        dTemplate->add("Монитор системы");
        dTemplate->add("Быстрые кнопки");
        dTemplate->onChange = [self](int i) { self->applyTemplate(i); };
        for (int t = 0; t < T_COUNT; ++t) {
            pal[t] = button(typeName(t), BTN_GHOST, PAL_ICON[t], [self, t]() { self->addElem(t); });
            pal[t]->align = AL_LEFT;
        }
        auto field = [&](const char* ph) {
            TextField* f = add(new TextField(ph));
            f->onChange = [self]() { self->fromFields(); };
            return f;
        };
        fX = field("X"); fY = field("Y"); fW = field("Ширина"); fH = field("Высота");
        fText = field("Текст: {время} {дата} {цп}...");
        fArg = field("Картинка, значок или приложение");
        fSize = field("Кегль"); fRadius = field("Скругление");
        fColor = field("Цвет #RRGGBB"); fBg = field("Фон или рамка");
        bPick = button("Картинка...", BTN_SECONDARY, "image", [self]() { self->pickImage(); });
        dSource = add(new Dropdown());
        for (int s = 0; s < S_COUNT; ++s) dSource->add(sourceName(s));
        dSource->onChange = [self](int) { self->fromFields(); };
        dAlign = add(new Dropdown());
        dAlign->add("Слева"); dAlign->add("По центру"); dAlign->add("Справа");
        dAlign->onChange = [self](int) { self->fromFields(); };
        swBold = add(new Switch(false));
        swBold->onChange = [self]() { self->fromFields(); };
        bUp = button("Выше", BTN_SECONDARY, "arrow-up", [self]() { self->reorder(1); });
        bDown = button("Ниже", BTN_SECONDARY, "chevron-down", [self]() { self->reorder(-1); });
        bDup = button("Копия", BTN_SECONDARY, "copy", [self]() { self->duplicate(); });
        bDel = button("Удалить", BTN_DANGER, "trash-2", [self]() { self->removeSel(); });
        fName = field("Название виджета");
        fDocW = field("Ширина"); fDocH = field("Высота");
        fDocBg = field("Свой фон #RRGGBBAA");
        swCard = add(new Switch(true));
        swCard->onChange = [self]() { self->fromFields(); };
        setTimer(1000);
        layout();
        toFields();
        pushUndo();
    }

    ~WidgetMaker() override {
        imgs.release();
        delete doc;
        for (Doc* d : undo) delete d;
    }

    // ---- раскладка ----
    Rect canvasArea() const { return Rect(LEFT_W + PAD, TOOL_H + PAD, clientW() - LEFT_W - RIGHT_W - 3 * PAD, clientH() - TOOL_H - FOOT_H - 2 * PAD); }
    int listTop() const { return TOOL_H + PAD + 22 + T_COUNT * (PAL_BTN_H + PAL_GAP) + 34; }
    Rect widgetRect() const {
        Rect a = canvasArea().inset(30);
        int w = doc->w, h = doc->h;
        if (w > a.w || h > a.h) {
            int k = imin(a.w * 1000 / w, a.h * 1000 / h);
            w = w * k / 1000; h = h * k / 1000;
        }
        return Rect(a.x + (a.w - w) / 2, a.y + (a.h - h) / 2, w, h);
    }

    void layout() override {
        int x = PAD;
        bNew->r = Rect(x, 10, 110, 36); x += 116;
        bOpen->r = Rect(x, 10, 120, 36); x += 126;
        bSave->r = Rect(x, 10, 130, 36); x += 136;
        dTemplate->r = Rect(x, 10, 210, 36);
        bDesk->r = Rect(clientW() - PAD - 200, 10, 200, 36);
        for (int t = 0; t < T_COUNT; ++t) pal[t]->r = Rect(PAD, TOOL_H + PAD + 22 + t * (PAL_BTN_H + PAL_GAP), LEFT_W - 2 * PAD, PAL_BTN_H);
        int rx = clientW() - RIGHT_W, rw = RIGHT_W - PAD, y = TOOL_H + PAD + 30;
        int half = (rw - 8) / 2;
        fX->r = Rect(rx, y, half, 36); fY->r = Rect(rx + half + 8, y, half, 36); y += 44;
        fW->r = Rect(rx, y, half, 36); fH->r = Rect(rx + half + 8, y, half, 36); y += 52;
        fText->r = Rect(rx, y, rw, 36); y += 44;
        fArg->r = Rect(rx, y, rw - 130, 36); bPick->r = Rect(rx + rw - 122, y, 122, 36); y += 44;
        fSize->r = Rect(rx, y, half, 36); fRadius->r = Rect(rx + half + 8, y, half, 36); y += 44;
        fColor->r = Rect(rx, y, half, 36); fBg->r = Rect(rx + half + 8, y, half, 36); y += 52;
        dSource->r = Rect(rx, y, rw, 36); y += 44;
        dAlign->r = Rect(rx, y, half, 36); swBold->r = Rect(rx + rw - 60, y, 60, 36); y += 56;
        bUp->r = Rect(rx, y, half, 36); bDown->r = Rect(rx + half + 8, y, half, 36); y += 44;
        bDup->r = Rect(rx, y, half, 36); bDel->r = Rect(rx + half + 8, y, half, 36);
        y = TOOL_H + PAD + 30;
        fName->r = Rect(rx, y, rw, 36); y += 52;
        fDocW->r = Rect(rx, y, half, 36); fDocH->r = Rect(rx + half + 8, y, half, 36); y += 52;
        fDocBg->r = Rect(rx, y, rw, 36); y += 52;
        swCard->r = Rect(rx + rw - 60, y, 60, 36);
        showFields();
    }

    void showFields() {
        bool e = sel >= 0 && sel < doc->n;
        int ty = e ? doc->e[sel].type : -1;
        bool textual = ty == T_TEXT || ty == T_BUTTON || ty == T_RING;
        fX->visible = fY->visible = fW->visible = fH->visible = e;
        fText->visible = e && textual;
        fArg->visible = e && (ty == T_IMAGE || ty == T_ICON || ty == T_BUTTON);
        bPick->visible = e && ty == T_IMAGE;
        fSize->visible = e && (ty == T_TEXT || ty == T_BUTTON || ty == T_ICON);
        fRadius->visible = e && (ty == T_RECT || ty == T_IMAGE || ty == T_BAR || ty == T_BUTTON);
        fColor->visible = fBg->visible = e && ty != T_IMAGE;
        dSource->visible = e && (ty == T_BAR || ty == T_RING);
        dAlign->visible = swBold->visible = e && ty == T_TEXT;
        bUp->visible = bDown->visible = bDup->visible = bDel->visible = e;
        fName->visible = fDocW->visible = fDocH->visible = fDocBg->visible = swCard->visible = !e;
        if (e) {
            const char* ph = ty == T_IMAGE ? "Путь к картинке" : ty == T_ICON ? "Имя значка: star, music, cpu..." : "Приложение: files, browser...";
            scopy(fArg->placeholder, ph, sizeof(fArg->placeholder));
        }
    }

    // ---- поля <-> документ ----
    void setNum(TextField* f, int v) { char b[12]; numText(v, b); f->setText(b); }
    void setCol(TextField* f, u32 c) { char b[12]; colorText(c, b); f->setText(b); }

    void toFields() {
        loading = true;
        if (sel >= 0 && sel < doc->n) {
            const Elem& e = doc->e[sel];
            setNum(fX, e.x); setNum(fY, e.y); setNum(fW, e.w); setNum(fH, e.h);
            fText->setText(e.text); fArg->setText(e.arg);
            setNum(fSize, e.size); setNum(fRadius, e.radius);
            setCol(fColor, e.color); setCol(fBg, e.bg);
            dSource->selected = e.source;
            dAlign->selected = e.align;
            swBold->on = e.bold;
        } else {
            fName->setText(doc->name);
            setNum(fDocW, doc->w); setNum(fDocH, doc->h);
            setCol(fDocBg, doc->bg);
            swCard->on = doc->card;
        }
        loading = false;
        showFields();
        invalidate();
    }

    void fromFields() {
        if (loading) return;
        if (sel >= 0 && sel < doc->n) {
            Elem& e = doc->e[sel];
            e.x = parseNum(fX->value(), e.x); e.y = parseNum(fY->value(), e.y);
            e.w = iclamp(parseNum(fW->value(), e.w), 1, MAX_SIDE); e.h = iclamp(parseNum(fH->value(), e.h), 1, MAX_SIDE);
            scopy(e.text, fText->value(), TEXT_CAP);
            scopy(e.arg, fArg->value(), ARG_CAP);
            e.size = iclamp(parseNum(fSize->value(), e.size), 8, 160);
            e.radius = iclamp(parseNum(fRadius->value(), e.radius), 0, 400);
            e.color = detail::color(fColor->value());
            e.bg = detail::color(fBg->value());
            e.source = dSource->selected;
            e.align = dAlign->selected;
            e.bold = swBold->on;
        } else {
            scopy(doc->name, fName->value(), NAME_CAP);
            doc->w = iclamp(parseNum(fDocW->value(), doc->w), MIN_SIDE, MAX_SIDE);
            doc->h = iclamp(parseNum(fDocH->value(), doc->h), MIN_SIDE, MAX_SIDE);
            doc->bg = detail::color(fDocBg->value());
            doc->card = swCard->on;
        }
        changed(true);
    }

    void changed(bool undoable) {
        modified = true;
        if (undoable) pushUndo();
        invalidate();
    }

    // ---- отмена ----
    void pushUndo() {
        if (undoAt < undoTop) undoTop = undoAt;          // после отмены новая правка обрезает "вперёд"
        if (undoTop == UNDO_N) {
            Doc* first = undo[0];
            for (int i = 1; i < UNDO_N; ++i) undo[i - 1] = undo[i];
            undo[UNDO_N - 1] = first;
            --undoTop;
        }
        if (!undo[undoTop]) undo[undoTop] = new Doc;
        if (!undo[undoTop]) return;
        *undo[undoTop] = *doc;
        undoAt = ++undoTop;
    }
    void stepUndo(int dir) {
        int to = undoAt - 1 + dir;
        if (to < 0 || to >= undoTop || !undo[to]) return;
        *doc = *undo[to];
        undoAt = to + 1;
        if (sel >= doc->n) sel = -1;
        modified = true;
        toFields();
    }

    // ---- правки ----
    void addElem(int type) {
        if (doc->n >= MAX_ELEMS) { notify("Конструктор виджетов", "Больше 40 элементов в один виджет не влезает.", "blocks", N_WARN); return; }
        Elem e = fresh(type, 0, 0);
        e.x = snap(imax(0, (doc->w - e.w) / 2));
        e.y = snap(imax(0, (doc->h - e.h) / 2));
        doc->e[doc->n] = e;
        sel = doc->n++;
        toFields();
        changed(true);
    }
    void removeSel() {
        if (sel < 0 || sel >= doc->n) return;
        for (int i = sel; i + 1 < doc->n; ++i) doc->e[i] = doc->e[i + 1];
        --doc->n;
        sel = -1;
        toFields();
        changed(true);
    }
    void duplicate() {
        if (sel < 0 || sel >= doc->n || doc->n >= MAX_ELEMS) return;
        Elem e = doc->e[sel];
        e.x += 12; e.y += 12;
        doc->e[doc->n] = e;
        sel = doc->n++;
        toFields();
        changed(true);
    }
    // dir > 0 - на слой выше (рисуется позже).
    void reorder(int dir) {
        int to = sel + dir;
        if (sel < 0 || to < 0 || to >= doc->n) return;
        Elem t = doc->e[sel]; doc->e[sel] = doc->e[to]; doc->e[to] = t;
        sel = to;
        changed(true);
    }
    void nudge(int dx, int dy) {
        if (sel < 0) return;
        doc->e[sel].x += dx; doc->e[sel].y += dy;
        toFields();
        changed(true);
    }

    void newDoc() {
        *doc = Doc();
        scopy(doc->name, "Новый виджет", NAME_CAP);
        path[0] = 0;
        sel = -1;
        imgs.release();
        toFields();
        changed(true);
    }
    void applyTemplate(int i) {
        if (i <= 0) return;
        if (i == 1) templateClock(*doc);
        else if (i == 2) templateMonitor(*doc);
        else templateLaunch(*doc);
        dTemplate->selected = 0;
        path[0] = 0;
        sel = -1;
        toFields();
        changed(true);
    }

    // ---- файлы ----
    void fileName(char* out, int cap) {
        int k = 0;
        for (const char* s = doc->name[0] ? doc->name : "Виджет"; *s && k < cap - 10; ++s) {
            char c = *s;
            out[k++] = c == '/' || c == '\\' || c == ':' || c == '*' || c == '?' ? '_' : c;
        }
        out[k] = 0;
        scat(out, ".ywidget", cap);
    }

    bool save() {
        fs::Node* dir = userDir(DIR_NAME);
        if (!dir) return false;
        char* buf = static_cast<char*>(allocBytes(SAVE_CAP));
        if (!buf) return false;
        int len = write(*doc, buf, SAVE_CAP);
        char name[96];
        fileName(name, sizeof(name));
        bool ok = writeAll(dir, name, buf, len);
        freeBytes(buf);
        if (!ok) { notify("Конструктор виджетов", "Не удалось сохранить файл.", "blocks", N_ERROR); return false; }
        fs::Node* f = fs::find(dir, name);
        if (f) fs::pathOf(f, path, sizeof(path));
        modified = false;
        customWidgetsChanged();
        notify("Конструктор виджетов", "Сохранено в папку Виджеты. Виджет есть в галерее.", "blocks", N_OK);
        invalidate();
        return true;
    }

    void loadPath(const char* p) {
        fs::Node* f = fs::resolve(p, nullptr);
        int len = 0;
        char* data = f && !f->isDir ? readAll(f, &len) : nullptr;
        if (!data) { notify("Конструктор виджетов", "Файл не читается.", "blocks", N_ERROR); return; }
        bool ok = parse(data, len, *doc);
        freeBytes(data);
        if (!ok) { notify("Конструктор виджетов", "Это не файл виджета.", "blocks", N_WARN); return; }
        scopy(path, p, sizeof(path));
        sel = -1;
        imgs.release();
        modified = false;
        toFields();
        pushUndo();
    }

    void openDialog() {
        WidgetMaker* self = this;
        fileDialog(this, FD_OPEN, "Открыть виджет", "~/Виджеты", nullptr, [self](const char* p) { if (p && p[0]) self->loadPath(p); });
    }

    void pickImage() {
        WidgetMaker* self = this;
        fileDialog(this, FD_OPEN, "Картинка для виджета", "~/Картинки", nullptr, [self](const char* p) {
            if (!p || !p[0] || self->sel < 0) return;
            self->fArg->setText(p);
            self->fromFields();
        });
    }

    void toDesktop() {
        if ((modified || !path[0]) && !save()) return;
        int kind = customKindForPath(path);
        if (kind < 0) { notify("Конструктор виджетов", "Своих виджетов уже 32, место кончилось.", "blocks", N_WARN); return; }
        desktopAddWidget(kind, wm::cursorPos());
    }

    // ---- мышь и клавиши ----
    int hitElem(int x, int y) const {
        Rect R = widgetRect();
        for (int i = doc->n - 1; i >= 0; --i) if (ywElemRect(R, *doc, i).contains(x, y)) return i;
        return -1;
    }
    // Точка полотна в координатах виджета.
    void toDoc(int x, int y, int& dx, int& dy) const {
        Rect R = widgetRect();
        dx = (x - R.x) * doc->w / imax(1, R.w);
        dy = (y - R.y) * doc->h / imax(1, R.h);
    }
    Rect handleOf(int i) const {
        Rect er = ywElemRect(widgetRect(), *doc, i);
        return Rect(er.right() - HANDLE / 2, er.bottom() - HANDLE / 2, HANDLE, HANDLE);
    }

    void onMouseContent(const MouseEvent& e) override {
        Rect area = canvasArea();
        if (e.type == MOUSE_MOVE && drag == D_NONE) {
            int h = area.contains(e.x, e.y) ? hitElem(e.x, e.y) : -1;
            if (h != hoverEl) { hoverEl = h; invalidate(); }
        }
        if (e.type == MOUSE_DOWN && e.button == BTN_LEFT) {
            // Список элементов под палитрой.
            int ly = listTop();
            if (e.x < LEFT_W && e.y >= ly) {
                int i = (e.y - ly) / LIST_ROW;
                if (i >= 0 && i < doc->n) { sel = doc->n - 1 - i; setFocus(nullptr); toFields(); }
                return;
            }
            if (!area.contains(e.x, e.y)) return;
            setFocus(nullptr);
            if (sel >= 0 && handleOf(sel).inset(-3).contains(e.x, e.y)) {
                drag = D_SIZE;
            } else {
                sel = hitElem(e.x, e.y);
                if (sel >= 0) {
                    int dx, dy;
                    toDoc(e.x, e.y, dx, dy);
                    grabX = dx - doc->e[sel].x; grabY = dy - doc->e[sel].y;
                    drag = D_MOVE;
                }
                toFields();
            }
            dragPushed = false;
            return;
        }
        if (e.type == MOUSE_MOVE && drag != D_NONE && sel >= 0 && (e.buttons & BTN_LEFT)) {
            int dx, dy;
            toDoc(e.x, e.y, dx, dy);
            Elem& el = doc->e[sel];
            bool free = (e.mods & keyboard::M_ALT) != 0;     // Alt - без сетки
            if (drag == D_MOVE) {
                el.x = free ? dx - grabX : snap(dx - grabX);
                el.y = free ? dy - grabY : snap(dy - grabY);
            } else {
                el.w = imax(4, (free ? dx : snap(dx)) - el.x);
                el.h = imax(4, (free ? dy : snap(dy)) - el.y);
                if (el.type == T_CIRCLE || el.type == T_RING) { if (e.mods & keyboard::M_SHIFT) el.h = el.w; }
            }
            modified = true;
            dragPushed = true;
            toFields();
            return;
        }
        if (e.type == MOUSE_UP && drag != D_NONE) {
            drag = D_NONE;
            if (dragPushed) pushUndo();
        }
    }

    bool onKeyContent(const KeyEvent& e) override {
        if (!e.down) return false;
        bool ctrl = e.mods & keyboard::M_CTRL, shift = e.mods & keyboard::M_SHIFT;
        int step = shift ? NUDGE_BIG : 1;
        if (ctrl && (e.cp == 'z' || e.cp == 0x44F)) { stepUndo(shift ? 1 : -1); return true; }   // я на русской раскладке
        if (ctrl && (e.cp == 'y' || e.cp == 0x43D)) { stepUndo(1); return true; }
        if (ctrl && (e.cp == 's' || e.cp == 0x44B)) { save(); return true; }
        if (ctrl && (e.cp == 'd' || e.cp == 0x432)) { duplicate(); return true; }
        switch (e.key) {
            case keyboard::K_DELETE: removeSel(); return true;
            case keyboard::K_LEFT: nudge(-step, 0); return true;
            case keyboard::K_RIGHT: nudge(step, 0); return true;
            case keyboard::K_UP: nudge(0, -step); return true;
            case keyboard::K_DOWN: nudge(0, step); return true;
            case keyboard::K_PGUP: reorder(1); return true;
            case keyboard::K_PGDN: reorder(-1); return true;
            case keyboard::K_ESC: if (sel >= 0) { sel = -1; toFields(); return true; } return false;
            default: return false;
        }
    }

    void onTimer() override {
        Form::onTimer();
        invalidate(canvasArea());          // часы и полоски на полотне живые
    }

    bool onCloseRequest() override {
        if (!modified) return true;
        WidgetMaker* self = this;
        notifyAction("Конструктор виджетов", "Виджет не сохранён и закроется без сохранения.", "blocks", N_WARN, "Сохранить", [self]() { self->save(); });
        modified = false;
        return false;
    }

    // ---- рисование ----
    void paintContent(Painter& p) override {
        const Theme& t = theme();
        const Fonts& F = fonts();
        p.fill(Rect(0, TOOL_H - 1, clientW(), 1), t.divider);
        p.fill(Rect(LEFT_W, TOOL_H, 1, clientH() - TOOL_H), t.divider);
        p.fill(Rect(clientW() - RIGHT_W - PAD, TOOL_H, 1, clientH() - TOOL_H), t.divider);
        p.text(PAD, TOOL_H + PAD, "Добавить", F.small, t.textDim);
        paintList(p);
        paintCanvas(p);
        int rx = clientW() - RIGHT_W;
        bool e = sel >= 0 && sel < doc->n;
        char head[96];
        scopy(head, e ? typeName(doc->e[sel].type) : "Виджет", sizeof(head));
        p.text(rx, TOOL_H + PAD + 4, head, F.bold, t.text);
        if (e && dAlign->visible) p.text(swBold->r.x - 80, swBold->r.y + 9, "Жирный", F.small, t.textDim);
        if (!e) {
            p.text(rx, swCard->r.y + 9, "Рамка по теме (вид виджетов)", F.body, t.text);
            p.textWrap(Rect(rx, swCard->r.bottom() + 20, RIGHT_W - PAD, 200),
                       "Подстановки в тексте: {время}, {секунды}, {дата}, {день}, {месяц}, {год}, {день_недели}, {цп}, {память}, {диск}, {громкость}, {пользователь}.",
                       F.small, t.textDim);
        }
        char foot[200];
        scopy(foot, path[0] ? path : "Не сохранён", sizeof(foot));
        if (modified) scat(foot, "  *", sizeof(foot));
        p.textIn(Rect(LEFT_W + PAD, clientH() - FOOT_H, clientW() - LEFT_W - RIGHT_W - 2 * PAD, FOOT_H), foot, F.small, t.textDim, AL_LEFT | AL_VCENTER | AL_ELLIPSIS);
        p.textIn(Rect(LEFT_W + PAD, clientH() - FOOT_H, clientW() - LEFT_W - RIGHT_W - 3 * PAD, FOOT_H),
                 "Тяни мышью, уголок меняет размер, стрелки двигают, Alt - без сетки, Ctrl+Z - отменить", F.small, t.textFaint, AL_RIGHT | AL_VCENTER);
    }

    void paintList(Painter& p) {
        const Theme& t = theme();
        const Fonts& F = fonts();
        int y = listTop();
        p.text(PAD, y - 22, "Элементы, сверху верхний", F.small, t.textDim);
        for (int k = 0; k < doc->n; ++k) {
            int i = doc->n - 1 - k;
            Rect row(PAD - 4, y + k * LIST_ROW, LEFT_W - 2 * PAD + 8, LIST_ROW - 2);
            if (row.bottom() > clientH() - 8) break;
            if (i == sel) p.fillRound(row, 6, t.selected);
            char lbl[80];
            scopy(lbl, typeName(doc->e[i].type), sizeof(lbl));
            if (doc->e[i].text[0]) { scat(lbl, ": ", sizeof(lbl)); scat(lbl, doc->e[i].text, sizeof(lbl)); }
            p.textIn(row.inset(6, 0), lbl, F.small, i == sel ? t.selText : t.text, AL_LEFT | AL_VCENTER | AL_ELLIPSIS);
        }
    }

    void paintCanvas(Painter& p) {
        const Theme& t = theme();
        Rect a = canvasArea();
        p.fillRound(a, 10, t.sidebar);
        // Точечная сетка: видно, куда встанет элемент.
        for (int y = a.y + 12; y < a.bottom() - 4; y += 24)
            for (int x = a.x + 12; x < a.right() - 4; x += 24) p.fill(Rect(x, y, 2, 2), t.divider);
        Rect R = widgetRect();
        Painter::State st = p.save();
        p.clipRect(a);
        if (doc->card) {
            static ExtWidget frameOnly = {};       // рамка без заголовка: как у виджетов из таблицы
            DeskWidget tmp;
            tmp.r = R;
            tmp.ext = &frameOnly;
            widgetFrame(p, tmp, 0);
        } else {
            p.strokeRound(R, 4, 1, t.divider);
        }
        Painter::State in = p.save();
        p.clipRect(R);
        ywPaint(p, R, *doc, imgs, true);
        p.restore(in);
        if (hoverEl >= 0 && hoverEl < doc->n && hoverEl != sel) p.strokeRound(ywElemRect(R, *doc, hoverEl).inset(-2), 4, 1, withAlpha(t.accent, 120));
        if (sel >= 0 && sel < doc->n) {
            Rect er = ywElemRect(R, *doc, sel).inset(-2);
            p.strokeRound(er, 4, 2, t.accent);
            Rect h = handleOf(sel);
            p.fill(h, t.accent);
            p.strokeRound(h, 2, 1, t.onAccent);
        }
        p.restore(st);
        char sz[40], b[12];
        numText(doc->w, sz); scat(sz, " x ", sizeof(sz)); numText(doc->h, b); scat(sz, b, sizeof(sz));
        p.textIn(Rect(R.x, R.bottom() + 6, R.w, 20), sz, fonts().small, t.textFaint, AL_CENTER | AL_VCENTER);
    }
};
}

Window* launchWidgetMaker(const char* arg) {
    auto* w = new WidgetMaker();
    if (arg && arg[0]) w->loadPath(arg);
    w->centerOn(nullptr);
    wm::add(w, true);
    return w;
}
}
