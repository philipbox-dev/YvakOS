// ЫвакОС - окно "Настроить виджет" и хранение оформления каждого виджета.
// Оформление лежит в конфиге ключом wlook.<id> строкой из widget_look.cpp.
#include "desk_widgets.hpp"
#include "../ui/dialogs.hpp"
#include "../drivers/rtc.hpp"
#include "../sched/sched.hpp"
#include "../lib/string.h"

namespace yvak::desk {
namespace {
constexpr int CACHE = 64;
constexpr int LOOK_TEXT = 512;
struct Cached { int id; bool used; WidgetLook look; };
Cached g_cache[CACHE];
int g_next = 0;

int whoAmI() { return sched::current(); }

void keyFor(int id, char* out) {
    char d[12]; int k = 0, v = id < 0 ? 0 : id;
    do { d[k++] = (char)('0' + v % 10); v /= 10; } while (v);
    const char* pre = "wlook.";
    int n = 0;
    while (pre[n]) { out[n] = pre[n]; ++n; }
    while (k) out[n++] = d[--k];
    out[n] = 0;
}

// Готовые цвета для выпадающих списков: первый "как в теме", последний "свой".
struct Swatch { const char* name; Color c; };
const Swatch SWATCHES[] = {
    { "Как в теме", 0 }, { "Белый", 0xFFFFFFFF }, { "Чёрный", 0xFF000000 }, { "Графит", 0xFF2B2F38 },
    { "Красный", 0xFFE04A33 }, { "Оранжевый", 0xFFF08A24 }, { "Жёлтый", 0xFFF2B229 }, { "Зелёный", 0xFF2FA84F },
    { "Ёлочный", 0xFF0E4D2F }, { "Бирюзовый", 0xFF22AFC4 }, { "Синий", 0xFF3D6FE0 }, { "Тёмно-синий", 0xFF24334D },
    { "Фиолетовый", 0xFF8E5BD8 }, { "Розовый", 0xFFE0619B }, { "Бумага", 0xFFFBF7EE }, { "Свой...", 0 },
};
constexpr int NSW = sizeof(SWATCHES) / sizeof(SWATCHES[0]);
constexpr int SW_CUSTOM = NSW - 1;

int swatchIndex(Color c) {
    if (!c) return 0;
    for (int i = 1; i < SW_CUSTOM; ++i) if (SWATCHES[i].c == c) return i;
    return SW_CUSTOM;
}

enum Span { SPAN_ALWAYS, SPAN_NEWYEAR, SPAN_WEEK, SPAN_MONTH, SPAN_COUNT };
const char* const SPAN_NAMES[SPAN_COUNT] = { "Всегда", "До Нового года", "Неделю", "Месяц" };

int spanUntil(int span, int today) {
    switch (span) {
        case SPAN_NEWYEAR: return (today / 10000) * 10000 + 1231 + (today % 10000 > 1231 ? 10000 : 0);
        case SPAN_WEEK: return addDays(today, 7);
        case SPAN_MONTH: return addDays(today, 30);
        default: return 0;
    }
}

int triIndex(int v) { return v < 0 ? 0 : v ? 1 : 2; }
int triValue(int i) { return i == 0 ? -1 : i == 1 ? 1 : 0; }

class WidgetConfig : public Form {
public:
    WidgetConfig(int id, int kind, Fn<void()> onChange)
        : Form("Настроить виджет", 560, 600, WF_NORMAL), id_(id), kind_(kind), onChange_(onChange) {
        setIcon("settings");
        orig_ = widgetLook(id);
        look_ = orig_;
        today_ = todayYmd();
        span_ = look_.until && look_.until >= today_ ? guessSpan() : SPAN_ALWAYS;
        build();
    }

    void paintContent(Painter& p) override {
        const Theme& t = theme();
        const WidgetInfo* wi = winfo(kind_);
        p.fill(Rect(0, 0, clientW(), clientH()), t.window);
        p.text(24, 18, wi ? wi->name : "Виджет", fonts().title, t.text);
        for (int i = 0; i < ROWS; ++i) {
            if (!rowLabel_[i]) continue;
            p.textIn(Rect(24, rowY(i), 190, 40), rowLabel_[i], fonts().body, t.text, AL_LEFT | AL_VCENTER);
        }
        const LookPart& e = editing();
        Color cs[3] = { e.text, e.bg, e.accent };
        for (int i = 0; i < 3; ++i) {
            Rect sw(clientW() - 64, rowY(ROW_TEXT + i) + 6, 28, 28);
            if (cs[i]) p.fillRound(sw, 6, cs[i]);
            p.strokeRound(sw, 6, 1.5f, t.border);
        }
    }

private:
    enum Row { ROW_SPAN, ROW_PRESET, ROW_TEXT, ROW_BG, ROW_ACCENT, ROW_OPACITY, ROW_FRAME, ROW_SHADOW, ROW_SEC, ROW_DATE, ROWS };
    static constexpr int TOP = 64, STEP = 46;
    int rowY(int i) const { return TOP + i * STEP; }
    Rect field(int i, int right = 80) const { return Rect(220, rowY(i) + 2, clientW() - 220 - right, 36); }

    int id_, kind_;
    Fn<void()> onChange_;
    WidgetLook orig_, look_;
    int today_ = 0, span_ = SPAN_ALWAYS;
    const char* rowLabel_[ROWS] = {};
    Dropdown* colors_[3] = {};
    Dropdown* preset_ = nullptr;
    Slider* opacity_ = nullptr;
    CheckBox* themeOpacity_ = nullptr;
    Segmented* tri_[4] = {};

    bool clock() const { return kind_ == WK_CLOCK || kind_ == WK_BIG || kind_ == WK_ROUND; }
    LookPart& editing() { return span_ == SPAN_ALWAYS ? look_.base : look_.temp; }

    int guessSpan() const {
        if (look_.until == spanUntil(SPAN_NEWYEAR, today_)) return SPAN_NEWYEAR;
        return look_.until <= addDays(today_, 7) ? SPAN_WEEK : SPAN_MONTH;
    }

    Dropdown* dropdown(int row, const char* label) {
        rowLabel_[row] = label;
        Dropdown* d = add(new Dropdown());
        d->r = field(row, row >= ROW_TEXT && row <= ROW_ACCENT ? 84 : 24);
        return d;
    }

    Segmented* tri(int row, const char* label, const char* autoText) {
        rowLabel_[row] = label;
        Segmented* s = add(new Segmented());
        s->add(autoText); s->add("Да"); s->add("Нет");
        s->r = field(row, 24);
        return s;
    }

    void build() {
        WidgetConfig* self = this;
        Dropdown* span = dropdown(ROW_SPAN, "Действует");
        for (int i = 0; i < SPAN_COUNT; ++i) span->add(SPAN_NAMES[i]);
        span->selected = span_;
        span->onChange = [self](int i) { self->setSpan(i); };

        preset_ = dropdown(ROW_PRESET, "Готовый вид");
        for (int i = 0; i < PRESET_COUNT; ++i) preset_->add(presetName(i));
        preset_->add("Свой");
        preset_->onChange = [self](int i) { if (i < PRESET_COUNT) { self->editing() = presetPart(i); self->sync(); self->apply(); } };

        static const char* const CL[3] = { "Цвет текста", "Цвет фона", "Акцент" };
        for (int k = 0; k < 3; ++k) {
            colors_[k] = dropdown(ROW_TEXT + k, CL[k]);
            for (int i = 0; i < NSW; ++i) colors_[k]->add(SWATCHES[i].name);
            colors_[k]->onChange = [self, k](int i) { self->pickColor(k, i); };
        }

        rowLabel_[ROW_OPACITY] = "Непрозрачность фона";
        opacity_ = add(new Slider(0, 100, 100));
        opacity_->r = field(ROW_OPACITY, 170);
        opacity_->onChange = [self]() { self->editing().opacity = self->opacity_->value; self->themeOpacity_->on = false; self->apply(); };
        themeOpacity_ = add(new CheckBox("Как в теме"));
        themeOpacity_->r = Rect(clientW() - 160, rowY(ROW_OPACITY) + 2, 140, 36);
        themeOpacity_->onChange = [self]() { self->editing().opacity = self->themeOpacity_->on ? -1 : self->opacity_->value; self->apply(); };

        tri_[0] = tri(ROW_FRAME, "Рамка", "Как в теме");
        tri_[0]->onChange = [self](int i) { self->editing().frame = triValue(i); self->apply(); };
        tri_[1] = tri(ROW_SHADOW, "Тень", "Как в теме");
        tri_[1]->onChange = [self](int i) { self->editing().shadow = triValue(i); self->apply(); };
        if (clock()) {
            tri_[2] = tri(ROW_SEC, "Секунды", "Как задумано");
            tri_[2]->onChange = [self](int i) { self->look_.seconds = triValue(i); self->apply(); };
            tri_[3] = tri(ROW_DATE, "Дата", "Как задумано");
            tri_[3]->onChange = [self](int i) { self->look_.date = triValue(i); self->apply(); };
        }
        buttons();
        sync();
    }

    void buttons() {
        WidgetConfig* self = this;
        int y = clientH() - 24 - 42;
        Button* reset = add(new Button("Сбросить", BTN_GHOST, "rotate-ccw"));
        reset->r = Rect(24, y, 150, 42);
        reset->onClick = [self]() { self->look_ = WidgetLook(); self->span_ = SPAN_ALWAYS; self->sync(); self->apply(); };
        Button* cancel = add(new Button("Отмена", BTN_SECONDARY));
        cancel->r = Rect(clientW() - 24 - 130 - 12 - 130, y, 130, 42);
        cancel->onClick = [self]() { self->look_ = self->orig_; self->apply(); self->destroy(); };
        Button* ok = add(new Button("ОК", BTN_PRIMARY, "check"));
        ok->r = Rect(clientW() - 24 - 130, y, 130, 42);
        ok->onClick = [self]() { self->apply(); self->destroy(); };
    }

    void onEscape() override { look_ = orig_; apply(); destroy(); }

    void setSpan(int i) {
        span_ = i;
        if (i == SPAN_ALWAYS) { look_.until = 0; look_.temp = LookPart(); }
        else {
            if (!look_.temp.any()) look_.temp = i == SPAN_NEWYEAR ? presetPart(PRESET_NEWYEAR) : look_.base;
            look_.until = spanUntil(i, today_);
        }
        sync();
        apply();
    }

    void pickColor(int k, int i) {
        Color* slot = k == 0 ? &editing().text : k == 1 ? &editing().bg : &editing().accent;
        if (i != SW_CUSTOM) { *slot = SWATCHES[i].c; apply(); return; }
        char cur[8] = "#";
        static const char H[] = "0123456789abcdef";
        for (int s = 20, n = 1; s >= 0; s -= 4, ++n) cur[n] = H[(*slot >> s) & 0xF];
        WidgetConfig* self = this;
        inputBox(this, "Свой цвет", "Цвет в виде #RRGGBB", *slot ? cur : "#", [self, k](const char* v) {
            Color c;
            if (!parseColor(v, (int)strlen(v), c)) { messageBox(self, "Цвет", "Нужно шесть шестнадцатеричных цифр, например #1E90FF.", "ОК", DLG_WARN, [](int) {}); return; }
            LookPart& e = self->editing();
            (k == 0 ? e.text : k == 1 ? e.bg : e.accent) = c;
            self->apply();
        });
    }

    // Элементы показывают то, что сейчас в редактируемой части.
    void sync() {
        const LookPart& e = editing();
        Color cs[3] = { e.text, e.bg, e.accent };
        for (int k = 0; k < 3; ++k) colors_[k]->selected = swatchIndex(cs[k]);
        themeOpacity_->on = e.opacity < 0;
        opacity_->value = e.opacity < 0 ? 100 : e.opacity;
        tri_[0]->selected = triIndex(e.frame);
        tri_[1]->selected = triIndex(e.shadow);
        if (tri_[2]) tri_[2]->selected = triIndex(look_.seconds);
        if (tri_[3]) tri_[3]->selected = triIndex(look_.date);
        preset_->selected = PRESET_COUNT;
        for (int i = 0; i < PRESET_COUNT; ++i) {
            LookPart pp = presetPart(i);
            if (pp.text == e.text && pp.bg == e.bg && pp.accent == e.accent && pp.opacity == e.opacity && pp.frame == e.frame && pp.shadow == e.shadow) preset_->selected = i;
        }
        invalidate();
    }

    // Применяем сразу: виджет на столе меняется вместе с окном, как в Плазме.
    void apply() {
        saveWidgetLook(id_, look_);
        if (onChange_) onChange_();
        invalidate();
    }
};
}

int todayYmd() {
    rtc::DateTime d = rtc::local();
    return (int)d.year * 10000 + (int)d.month * 100 + (int)d.day;
}

const WidgetLook& widgetLook(int id) {
    setThreadQuery(whoAmI);
    for (int i = 0; i < CACHE; ++i) if (g_cache[i].used && g_cache[i].id == id) return g_cache[i].look;
    Cached& c = g_cache[g_next];
    g_next = (g_next + 1) % CACHE;
    char key[24]; keyFor(id, key);
    c.used = true; c.id = id;
    parseLook(cfg(key, ""), c.look);
    return c.look;
}

void saveWidgetLook(int id, const WidgetLook& l) {
    char key[24]; keyFor(id, key);
    char buf[LOOK_TEXT];
    formatLook(l, buf, sizeof buf);
    setCfg(key, buf);
    forgetWidgetLook(id);
}

void forgetWidgetLook(int id) {
    for (int i = 0; i < CACHE; ++i) if (g_cache[i].used && g_cache[i].id == id) g_cache[i].used = false;
}

void openWidgetConfig(int id, int kind, Fn<void()> onChange) {
    WidgetConfig* w = new WidgetConfig(id, kind, onChange);
    w->centerOn(nullptr);
    wm::add(w, true);
}
}
