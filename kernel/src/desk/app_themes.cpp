// ЫвакОС - редактор тем. Правки сразу видны на всей системе: окно само и есть
// превью. Сохраняется обычным файлом .ytheme, его можно отдать другому человеку.
#include "../ui/locale.hpp"
#include "applist.hpp"
#include "themes.hpp"
#include "../ui/dialogs.hpp"
#include "../lib/string.h"

namespace yvak::desk {
namespace {
constexpr int PAD = 24, ROW_H = 50, LABEL_W = 200, TAB_Y = 16, BODY_Y = 76;
constexpr int MAX_ROWS = 32, PREVIEW_MS = 120;
constexpr int SWATCH_COLS = 4, SWATCH_W = 168, SWATCH_H = 36, SWATCH_Y = 62;
constexpr int COLOR_SLOTS = THEME_COLORS + 1;   // нулевой слот под акцент
enum Page { PG_MAIN, PG_SHAPE, PG_SURFACE, PG_COLORS, PG_COUNT };

void scopy(char* d, const char* s, int cap) { int i = 0; if (s) for (; s[i] && i < cap - 1; ++i) d[i] = s[i]; d[i] = 0; }
void scat(char* d, const char* s, int cap) { s = ui::locale::part(s); int i = (int)strlen(d); scopy(d + i, s, cap - i); }
void hex2(char* d, u32 v) { const char* H = "0123456789ABCDEF"; d[0] = H[(v >> 4) & 15]; d[1] = H[v & 15]; }

struct Row { int page, y; const char* label; Widget* w; };

class ThemeEditor;
ThemeEditor* g_open = nullptr;

class ThemeEditor : public Form {
public:
    ThemeSpec spec;
    Segmented* tabs;
    Button* bSave;
    Button* bCancel;
    TextField* fName;
    TextField* fAuthor;
    TextField* fImage;
    TextField* fHex;
    Dropdown* dBase;
    Dropdown* dMat;
    Segmented* sCap;
    Switch* swDark;
    Switch* swLayout;
    int withLayout = 0;     // сохранить в тему и панель с Пуском
    Switch* swIcons;
    Switch* swLeft;
    Switch* swCenter;
    Slider* slBorder;
    Slider* slShadow;
    Slider* slShadowBtn;
    Slider* slRad;
    Slider* slRadS;
    Slider* slRadL;
    Slider* slTitle;
    Slider* slAlpha;
    Slider* slBlur;
    Slider* slCh[4];
    Button* bReset;
    Row rows[MAX_ROWS];
    int nrows = 0;
    int page = PG_MAIN, slot = 0;
    bool dirty = false, dirtySurface = false, saved = false;
    char ownPath[200] = "";     // правится своя тема: при новом имени старый файл уходит

    ThemeEditor() : Form("Редактор тем", 780, 716) {
        minW = 760; minH = 716;
        startFrom(themeCurrentId());
        makeWidgets();
        syncWidgets();
        setPage(PG_MAIN);
        setTimer(PREVIEW_MS);
    }

    ~ThemeEditor() override { g_open = nullptr; }

    void startFrom(const char* id) {
        if (!themeLoad(id, spec)) themeSpecClear(spec);
        // Встроенную тему не перезаписываем: копия получает своё имя.
        bool builtin = id[0] != '/';
        if (builtin) themeOwnName(spec.name, sizeof(spec.name));
        else scopy(ownPath, id, sizeof(ownPath));
        if (builtin || !spec.author[0]) scopy(spec.author, userName(), sizeof(spec.author));
    }

    template <typename W> W* place(int pg, int y, const char* label, W* w) {
        add(w);
        rows[nrows++] = { pg, y, label, w };
        return w;
    }

    Slider* slider(int pg, int y, const char* label, int lo, int hi, int* field) {
        Slider* s = place(pg, y, label, new Slider(lo, hi, lo));
        ThemeEditor* self = this;
        s->onChange = [self, s, field]() { *field = s->value; self->touch(false); };
        return s;
    }

    Switch* toggle(int pg, int y, const char* label, int* field) {
        Switch* s = place(pg, y, label, new Switch(false));
        ThemeEditor* self = this;
        s->onChange = [self, s, field]() { *field = s->on; self->touch(false); };
        return s;
    }

    void makeWidgets() {
        ThemeEditor* self = this;
        tabs = add(new Segmented());
        tabs->add("Основное"); tabs->add("Форма"); tabs->add("Подложка"); tabs->add("Цвета");
        tabs->onChange = [self](int i) { self->setPage(i); };

        bSave = add(new Button("Сохранить и применить", BTN_PRIMARY, "save"));
        bSave->onClick = [self]() { self->save(); };
        bCancel = add(new Button("Отмена", BTN_SECONDARY));
        bCancel->onClick = [self]() { self->close(); };

        int y = BODY_Y;
        fName = place(PG_MAIN, y, "Название", new TextField("Моя тема")); y += ROW_H + 8;
        fName->onChange = [self]() { scopy(self->spec.name, self->fName->value(), sizeof(self->spec.name)); };
        fAuthor = place(PG_MAIN, y, "Автор", new TextField("Имя")); y += ROW_H + 8;
        fAuthor->onChange = [self]() { scopy(self->spec.author, self->fAuthor->value(), sizeof(self->spec.author)); };
        dBase = place(PG_MAIN, y, "Взять за основу", new Dropdown()); y += ROW_H + 8;
        for (int i = 0; i < imin(themeCount(), 24); ++i) dBase->add(themeAt(i)->name);
        dBase->selected = -1;
        dBase->onChange = [self](int i) { self->startFrom(themeAt(i)->id); self->syncWidgets(); self->touch(true); };
        swDark = toggle(PG_MAIN, y, "Тёмная тема", &spec.dark); y += ROW_H;
        swIcons = toggle(PG_MAIN, y, "Значки Breeze", &spec.iconSet); y += ROW_H;
        swLayout = toggle(PG_MAIN, y, "С раскладкой панели и Пуска", &withLayout);

        y = BODY_Y;
        slBorder = slider(PG_SHAPE, y, "Толщина рамок", 0, 4, &spec.border); y += ROW_H;
        slShadow = slider(PG_SHAPE, y, "Тень окна", 0, 8, &spec.shadowWin); y += ROW_H;
        slShadowBtn = slider(PG_SHAPE, y, "Тень кнопок", 0, 6, &spec.shadowBtn); y += ROW_H;
        slRad = slider(PG_SHAPE, y, "Скругление окон", 0, 16, &spec.radius); y += ROW_H;
        slRadS = slider(PG_SHAPE, y, "Скругление кнопок", 0, 16, &spec.radiusS); y += ROW_H;
        slRadL = slider(PG_SHAPE, y, "Скругление карточек", 0, 16, &spec.radiusL); y += ROW_H;
        slTitle = slider(PG_SHAPE, y, "Высота заголовка", 28, 56, &spec.titleH); y += ROW_H;
        sCap = place(PG_SHAPE, y, "Кнопки окна", new Segmented()); y += ROW_H;
        for (int i = 0; i < CAP_STYLE_COUNT; ++i) sCap->add(capStyleName(i));
        sCap->onChange = [self](int i) { self->spec.capStyle = i; self->touch(false); };
        swLeft = toggle(PG_SHAPE, y, "Кнопки слева", &spec.capLeft); y += ROW_H - 6;
        swCenter = toggle(PG_SHAPE, y, "Заголовок по центру", &spec.titleCenter);

        y = BODY_Y;
        dMat = place(PG_SURFACE, y, "Материал", new Dropdown()); y += ROW_H + 8;
        for (int i = 0; i < MAT_COUNT; ++i) dMat->add(materialName(i));
        dMat->onChange = [self](int i) { self->spec.material = i; self->touch(true); };
        slAlpha = slider(PG_SURFACE, y, "Плотность цвета", 0, 255, &spec.matAlpha); y += ROW_H;
        slBlur = slider(PG_SURFACE, y, "Размытие стекла", 2, 40, &spec.blur); y += ROW_H;
        slBlur->onChange = [self]() { self->spec.blur = self->slBlur->value; self->touch(true); };
        fImage = place(PG_SURFACE, y, "Своя картинка", new TextField("Путь к файлу"));
        fImage->onEnter = [self]() { scopy(self->spec.image, self->fImage->value(), sizeof(self->spec.image)); self->touch(true); };

        y = BODY_Y + SWATCH_Y + 7 * (SWATCH_H + 6) + 8;
        const char* const NAMES[4] = { "Красный", "Зелёный", "Синий", "Плотность" };
        for (int i = 0; i < 4; ++i) {
            slCh[i] = place(PG_COLORS, y, NAMES[i], new Slider(0, 255, 0));
            slCh[i]->onChange = [self]() { self->colorFromSliders(); };
            y += 38;
        }
        fHex = place(PG_COLORS, y, "Код", new TextField("#RRGGBB"));
        fHex->onEnter = [self]() { self->colorFromHex(); };
        bReset = add(new Button("Как в основе", BTN_SECONDARY));
        bReset->onClick = [self]() { self->resetColor(); };
        layout();
    }

    void layout() override {
        int w = clientW(), h = clientH();
        tabs->r = Rect(PAD, TAB_Y, w - PAD * 2, 44);
        for (int i = 0; i < nrows; ++i) {
            Row& r = rows[i];
            bool sw = r.w == swDark || r.w == swIcons || r.w == swLeft || r.w == swCenter || r.w == swLayout;
            bool compact = r.page == PG_COLORS;
            int rw = compact ? w - PAD * 2 - 130 - 150 : w - PAD * 2 - LABEL_W;
            int rh = compact ? 30 : 42;
            r.w->r = sw ? Rect(w - PAD - 56, r.y + 8, 52, 28) : Rect(PAD + (compact ? 130 : LABEL_W), r.y, rw, rh);
        }
        bReset->r = Rect(w - PAD - 136, BODY_Y + SWATCH_Y + 7 * (SWATCH_H + 6) + 8, 136, 40);
        bSave->r = Rect(w - PAD - 262, h - 56, 262, 42);
        bCancel->r = Rect(w - PAD - 262 - 12 - 110, h - 56, 110, 42);
        invalidate();
    }

    void setPage(int p) {
        page = p;
        tabs->selected = p;
        for (int i = 0; i < nrows; ++i) rows[i].w->visible = rows[i].page == p;
        bReset->visible = p == PG_COLORS;
        if (p == PG_COLORS) syncColor();
        invalidate();
    }

    // Что в файле не задано, показываем как есть у темы, а значение пишем только
    // после того, как его потрогали.
    void syncWidgets() {
        Theme v;
        themeBuild(v, themeDark(), themeAccent(), &spec);
        auto pick = [](int own, int base) { return own >= 0 ? own : base; };
        fName->setText(spec.name);
        withLayout = themeSpecHasPanel(spec) ? 1 : 0;
        swLayout->on = withLayout;
        fAuthor->setText(spec.author);
        fImage->setText(spec.image);
        swDark->on = pick(spec.dark, v.dark);
        swIcons->on = spec.iconSet == 1;
        swLeft->on = pick(spec.capLeft, v.capLeft);
        swCenter->on = pick(spec.titleCenter, v.titleCenter);
        slBorder->value = v.borderPx;
        slShadow->value = v.shadowWin;
        slShadowBtn->value = v.shadowBtn;
        slRad->value = pick(spec.radius, RADIUS);
        slRadS->value = pick(spec.radiusS, RADIUS_S);
        slRadL->value = pick(spec.radiusL, RADIUS_L);
        slTitle->value = pick(spec.titleH, TITLE_H);
        sCap->selected = v.capStyle;
        dMat->selected = v.material;
        slAlpha->value = (int)v.matAlpha;
        slBlur->value = iclamp(v.blur, 2, 40);
        syncColor();
        invalidate();
    }

    void touch(bool surface) {
        dirty = true;
        dirtySurface = dirtySurface || surface;
    }

    // Подложка дерева на весь экран считается заметное время, поэтому двигать
    // ползунок цвета с пересчётом нельзя: подложку трогаем, только если она
    // действительно поменялась.
    void onTimer() override {
        Form::onTimer();
        if (!dirty) return;
        dirty = false;
        if (dirtySurface) themePreviewSpec(&spec);
        else { setThemeSpec(&spec); themeSyncIcons(); wm::damageAll(); }
        dirtySurface = false;
    }

    Color slotColor(int i) const {
        Theme v;
        themeBuild(v, themeDark(), themeAccent(), &spec);
        return i == 0 ? v.accent : themeColorGet(v, i - 1);
    }

    void syncColor() {
        Color c = slotColor(slot);
        slCh[0]->value = (int)((c >> 16) & 255);
        slCh[1]->value = (int)((c >> 8) & 255);
        slCh[2]->value = (int)(c & 255);
        slCh[3]->value = (int)(c >> 24);
        slCh[3]->visible = page == PG_COLORS && slot != 0;
        char h[12] = "#";
        hex2(h + 1, c >> 16); hex2(h + 3, c >> 8); hex2(h + 5, c); hex2(h + 7, c >> 24);
        h[slot == 0 || (c >> 24) == 255 ? 7 : 9] = 0;
        fHex->setText(h);
    }

    void setColor(Color c) {
        if (slot == 0) { spec.hasAccent = true; spec.accent = c | 0xFF000000u; }
        else { spec.colorMask |= 1u << (slot - 1); spec.colors[slot - 1] = c; }
        touch(false);
    }

    void colorFromSliders() {
        Color c = (u32)slCh[3]->value << 24 | (u32)slCh[0]->value << 16 | (u32)slCh[1]->value << 8 | (u32)slCh[2]->value;
        setColor(c);
        char h[12] = "#";
        hex2(h + 1, c >> 16); hex2(h + 3, c >> 8); hex2(h + 5, c);
        fHex->setText(h);
        invalidate();
    }

    // Разбор цвета живёт в формате темы, им и пользуюсь: одна строка "text=#fff".
    void colorFromHex() {
        char line[32];
        scopy(line, "accent=", sizeof(line));
        scat(line, fHex->value(), sizeof(line));
        ThemeSpec tmp;
        if (!themeSpecParse(line, (int)strlen(line), tmp) || !tmp.hasAccent) {
            messageBox(this, "Редактор тем", "Цвет пишется так: #RGB, #RRGGBB или #RRGGBBAA.", "ОК", DLG_WARN, nullptr);
            return;
        }
        setColor(tmp.accent);
        syncColor();
        invalidate();
    }

    void resetColor() {
        if (slot == 0) spec.hasAccent = false;
        else spec.colorMask &= ~(1u << (slot - 1));
        touch(false);
        syncColor();
        invalidate();
    }

    void save() {
        if (!spec.name[0]) { messageBox(this, "Редактор тем", "Теме нужно название.", "ОК", DLG_WARN, nullptr); return; }
        scopy(spec.image, fImage->value(), sizeof(spec.image));
        if (withLayout) themeCaptureLayout(spec);
        else themeSpecClearPanel(spec);
        char id[200];
        if (!themeSaveUser(spec, id, sizeof(id))) {
            messageBox(this, "Редактор тем", "Не записалось: нет памяти или папка ~/Темы недоступна.", "ОК", DLG_ERROR, nullptr);
            return;
        }
        themeApply(id);
        if (ownPath[0] && strcmp(ownPath, id)) themeDeleteUser(ownPath);
        saved = true;
        close();
    }

    // Ушли без сохранения: система возвращается к выбранной теме.
    bool onCloseRequest() override {
        if (!saved) { themeInit(); themeMaterialChanged(); wm::damageAll(); }
        return true;
    }

    Rect swatch(int i) const {
        int cw = (clientW() - PAD * 2) / SWATCH_COLS;
        return Rect(PAD + (i % SWATCH_COLS) * cw, BODY_Y + SWATCH_Y + (i / SWATCH_COLS) * (SWATCH_H + 6), cw - 6, SWATCH_H);
    }

    void paintColors(Painter& p) {
        const Theme& t = theme();
        const Fonts& F = fonts();
        p.text(PAD, BODY_Y, "Что задано темой, отмечено точкой. Остальное считается из основы.", F.small, t.textDim);
        p.text(PAD, BODY_Y + 24, slot == 0 ? "Акцент" : themeColorKey(slot - 1).label, F.bold, t.text);
        for (int i = 0; i < COLOR_SLOTS; ++i) {
            Rect r = swatch(i);
            if (i == slot) p.fillRound(r, RADIUS_S, t.selected);
            Rect c(r.x + 6, r.y + 6, 24, 24);
            Color col = slotColor(i);
            p.fillRound(c, 5, t.window);
            p.fillRound(c, 5, col);
            p.strokeRound(c, 5, 1, t.ink);
            const char* name = i == 0 ? "Акцент" : themeColorKey(i - 1).label;
            p.textIn(Rect(r.x + 38, r.y, r.w - 52, r.h), name, F.small, t.text, AL_LEFT | AL_VCENTER | AL_ELLIPSIS);
            bool own = i == 0 ? spec.hasAccent : (spec.colorMask >> (i - 1)) & 1;
            if (own) p.fillRound(Rect(r.right() - 12, r.y + 15, 6, 6), 3, t.accent);
        }
    }

    void paintContent(Painter& p) override {
        const Theme& t = theme();
        const Fonts& F = fonts();
        for (int i = 0; i < nrows; ++i) {
            Row& r = rows[i];
            if (r.page != page || !r.w->visible) continue;
            int lh = r.page == PG_COLORS ? 30 : 42;
            p.textIn(Rect(PAD, r.y, LABEL_W - 12, lh), r.label, F.body, t.text, AL_LEFT | AL_VCENTER);
        }
        if (page == PG_COLORS) paintColors(p);
        if (page == PG_SURFACE) {
            p.textWrap(Rect(PAD, BODY_Y + ROW_H * 4 + 16, clientW() - PAD * 2, 80),
                       "Плотность 255 полностью закрывает материал цветом окна, 0 оставляет один материал. Картинка "
                       "используется, когда выбран материал \"Своя картинка\"; путь подтверждается клавишей Enter.",
                       F.small, t.textDim);
        }
        p.fill(Rect(0, clientH() - 70, clientW(), 1), withAlpha(t.ink, 70));
    }

    void onMouseContent(const MouseEvent& e) override {
        if (e.type != MOUSE_DOWN || e.button != BTN_LEFT || page != PG_COLORS) return;
        for (int i = 0; i < COLOR_SLOTS; ++i) {
            if (!swatch(i).contains(e.x, e.y)) continue;
            slot = i;
            syncColor();
            invalidate();
            return;
        }
    }
};
}

Window* launchThemes(const char*) {
    if (g_open) { g_open->requestFocus(); return g_open; }
    g_open = new ThemeEditor();
    g_open->centerOn(nullptr);
    wm::add(g_open, true);
    return g_open;
}
}
