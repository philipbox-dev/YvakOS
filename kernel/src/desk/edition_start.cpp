// ЫвакОС - Пуск у Aurora и Zen. Aurora: белый список слева, стекло со ссылками справа.
// Zen: приветствие по времени суток, поиск и галька с программами по центру экрана.
#include "../ui/locale.hpp"
#include "../lib/string.h"
#include "../drivers/keyboard.hpp"
#include "../drivers/rtc.hpp"
#include "applist.hpp"
#include "edition.hpp"
#include "search.hpp"

namespace yvak::desk {
namespace {
constexpr float TAU = 6.2831853f;
constexpr int WALK_TICK_MS = 15, WALK_BUDGET_MS = 6;
constexpr Color white(u32 a) { return rgba(0xFFFFFF, a); }

enum ItemKind { IT_APP, IT_PROGRAM, IT_HIT, IT_LINK, IT_FOLDER, IT_ALL, IT_POWER, IT_HEAD };
struct Item { ItemKind kind; int idx; Rect r; bool scrolls; };

struct Link { const char* name; const char* icon; const char* app; const char* arg; };
struct PowerItem { const char* name; const char* icon; };
constexpr PowerItem POWER[] = { { "Блокировка", "lock" }, { "Выход", "log-out" }, { "Перезагрузка", "rotate-ccw" }, { "Выключение", "power" } };
constexpr const char* CATS[] = { "Работа", "Система", "Творчество", "Разработка", "Игры", "Другое" };

void runPower(int i) {
    if (i == 0) lock();
    else if (i == 1) logoutUser();
    else if (cfgInt("power.ask", 1)) logoutScreen(i == 2 ? 1 : 2);
    else if (i == 2) reboot();
    else shutdown();
}

// Общее для обоих: поиск, список, прокрутка, мышь и клавиши. Раскладку и вид задаёт наследник.
class EditionStart : public Form {
public:
    TextField* search;

    EditionStart(int w, int h) : Form("Пуск", w, h, WF_POPUP | WF_TOPMOST | WF_TRANSIENT | WF_NOTASKBAR) {
        search = add(new TextField("Найти что угодно"));
        const char* ic = "search";
        for (int i = 0; ic[i]; ++i) { search->icon[i] = ic[i]; search->icon[i + 1] = 0; }
        EditionStart* self = this;
        search->onChange = [self]() {
            self->sel_ = 0; self->scroll_ = 0;
            self->eng_.setQuery(self->searching() ? self->search->value() : "");
            self->rebuild();
        };
        search->onKeyHook = [self](const KeyEvent& e) { return self->navKey(e); };
        setFocus(search);
    }

    void onTimer() override {
        Form::onTimer();
        if (eng_.busy() && eng_.step(WALK_BUDGET_MS)) rebuild();
        else if (!eng_.busy()) setTimer(idleTick());
        tick();
    }

    void onMouseContent(const MouseEvent& e) override {
        if (e.type == MOUSE_MOVE || e.type == MOUSE_LEAVE) {
            int h = e.type == MOUSE_LEAVE ? -1 : hit(e.x, e.y);
            if (h == hover_) return;
            hover_ = h;
            if (h >= 0 && items_[h].kind == IT_HIT) sel_ = items_[h].idx;
            invalidate();
        } else if (e.type == MOUSE_WHEEL) {
            scroll_ = iclamp(scroll_ - e.wheel * 60, 0, imax(0, contentH_ - listR_.h));
            rebuild();
        } else if (e.type == MOUSE_UP && e.button == BTN_LEFT) {
            int i = hit(e.x, e.y);
            if (i >= 0) activate(items_[i]);
        } else if (e.type == MOUSE_DOWN && e.button == BTN_RIGHT) {
            int i = hit(e.x, e.y);
            if (i >= 0 && items_[i].kind == IT_APP) appMenu(items_[i].idx, toScreen(e.x, e.y));
        }
    }

    bool onKeyContent(const KeyEvent& e) override {
        if (e.down && e.key == keyboard::K_ESC) { destroy(); return true; }
        if (e.down && e.cp >= ' ' && focusWidget() != search) { setFocus(search); return search->onKey(e); }
        return false;
    }
    void onEscape() override { destroy(); }

protected:
    static constexpr int MAX_ITEMS = 160;
    search::Engine eng_;
    Item items_[MAX_ITEMS];
    int n_ = 0, hover_ = -1, sel_ = 0, scroll_ = 0, contentH_ = 0;
    bool all_ = false;
    Rect listR_;

    virtual void place() = 0;                 // разложить items_ и listR_
    virtual void tick() {}
    virtual int idleTick() const { return 0; }

    bool searching() const { return search->length() > 0; }
    void rebuild() { n_ = 0; hover_ = -1; place(); setTimer(eng_.busy() ? WALK_TICK_MS : idleTick()); invalidate(); }
    void put(ItemKind k, int idx, Rect r, bool scrolls = false) { if (n_ < MAX_ITEMS) items_[n_++] = { k, idx, r, scrolls }; }

    int pinned(int* out, int cap) const {
        int n = 0;
        // Сначала то, что закреплено на панели и в том же порядке, дальше избранное системы.
        for (int i = 0; i < pinnedCount() && n < cap; ++i)
            for (int a = 0; a < appCount(); ++a) if (!strcmp(appAt(a)->id, pinnedAt(i))) out[n++] = a;
        for (int a = 0; a < appCount() && n < cap; ++a) if (appAt(a)->pinned && !isPinned(appAt(a)->id)) out[n++] = a;
        return n;
    }

    // Результаты поиска или все программы по разделам, строками в listR_.
    void placeRows(int rowH, int headH) {
        int y = listR_.y - scroll_, top = y;
        if (searching()) {
            for (int i = 0; i < eng_.count(); ++i, y += rowH) put(IT_HIT, i, Rect(listR_.x, y, listR_.w, rowH - 2), true);
        } else for (int c = 0; c < 6; ++c) {
            bool head = false;
            auto header = [&] { if (!head) { put(IT_HEAD, c, Rect(listR_.x, y, listR_.w, headH), true); y += headH; head = true; } };
            for (int a = 0; a < appCount(); ++a) {
                if (appAt(a)->category != c) continue;
                header();
                put(IT_APP, a, Rect(listR_.x, y, listR_.w, rowH - 2), true); y += rowH;
            }
            if (c == CAT_GAMES) for (int g = 0; g < programCount(); ++g) {
                header();
                put(IT_PROGRAM, g, Rect(listR_.x, y, listR_.w, rowH - 2), true); y += rowH;
            }
        }
        contentH_ = y - top;
    }

    bool lit(int i) const { return i == hover_ || (searching() && items_[i].kind == IT_HIT && items_[i].idx == sel_); }

    void paintRow(Painter& p, int i, int icon) {
        const Item& it = items_[i];
        const Theme& t = theme();
        const Fonts& F = fonts();
        if (it.kind == IT_HEAD) { p.textIn(Rect(it.r.x + 8, it.r.y, it.r.w, it.r.h), CATS[it.idx], F.bold, t.accent, AL_LEFT | AL_VCENTER); return; }
        skin::row(p, it.r, { lit(i), false, false, lit(i) && it.kind == IT_HIT, true });
        int x = it.r.x + 10, y = it.r.y + (it.r.h - icon) / 2;
        Rect tr(x + icon + 12, it.r.y, it.r.right() - x - icon - 18, it.r.h);
        if (it.kind == IT_HIT) {
            const search::Hit& h = eng_.at(it.idx);
            bool tile = h.icon[0] == 'a' && h.icon[1] == 'p';
            if (tile) p.icon(h.icon, icon, x, y); else p.iconCentered(h.icon, 18, Rect(x, y, icon, icon), t.textDim);
            p.textIn(Rect(tr.x, tr.y + 2, tr.w, tr.h / 2), h.title, F.bodyMed, t.text, AL_LEFT | AL_VCENTER | AL_ELLIPSIS);
            p.textIn(Rect(tr.x, tr.y + tr.h / 2, tr.w, tr.h / 2 - 2), h.sub, F.caption, t.textDim, AL_LEFT | AL_VCENTER | AL_ELLIPSIS);
            return;
        }
        const char* name = it.kind == IT_APP ? appAt(it.idx)->name : programTitle(programName(it.idx));
        p.icon(it.kind == IT_APP ? appAt(it.idx)->icon : programIcon(programName(it.idx)), icon, x, y);
        p.textIn(tr, name, F.bodyMed, t.text, AL_LEFT | AL_VCENTER | AL_ELLIPSIS);
    }

    void paintList(Painter& p, int icon) {
        Painter::State st = p.save();
        p.clipRect(listR_);
        for (int i = 0; i < n_; ++i) if (items_[i].scrolls && items_[i].r.intersects(listR_)) paintRow(p, i, icon);
        if (searching() && !eng_.count())
            p.textIn(Rect(listR_.x, listR_.y + 20, listR_.w, 30), eng_.busy() ? "Ищу..." : "Ничего не нашлось", fonts().body, theme().textDim, AL_CENTER | AL_VCENTER);
        if (contentH_ > listR_.h) {
            int h = imax(30, listR_.h * listR_.h / contentH_);
            skin::scrollThumb(p, Rect(listR_.right() - 12, listR_.y + (listR_.h - h) * scroll_ / imax(1, contentH_ - listR_.h), 12, h), false);
        }
        p.restore(st);
    }

    virtual const Link* links() const { return nullptr; }

    void activate(Item it) {
        if (it.kind == IT_ALL) { all_ = !all_; scroll_ = 0; if (searching()) search->setText(""); rebuild(); return; }
        if (it.kind == IT_HIT) { search::Hit h = eng_.at(it.idx); destroy(); search::Engine::open(h); return; }
        Link l = links() && (it.kind == IT_LINK || it.kind == IT_FOLDER) ? links()[it.idx] : Link{};
        destroy();
        if (it.kind == IT_APP) launch(appAt(it.idx)->id);
        else if (it.kind == IT_PROGRAM) launchProgram(programName(it.idx));
        else if (it.kind == IT_LINK) launch(l.app, l.arg);
        else if (it.kind == IT_POWER) runPower(it.idx);
        else if (it.kind == IT_FOLDER) {
            char path[200] = "";
            fs::Node* d = l.arg ? userDir(l.arg) : homeDir();
            if (d) fs::pathOf(d, path, sizeof(path));
            launch("files", path);
        }
    }

private:
    int hit(int x, int y) const {
        for (int i = 0; i < n_; ++i) {
            const Item& it = items_[i];
            if (it.kind == IT_HEAD || !it.r.contains(x, y)) continue;
            if (!it.scrolls || listR_.contains(x, y)) return i;
        }
        return -1;
    }

    bool navKey(const KeyEvent& e) {
        if (!e.down) return false;
        if (e.key == keyboard::K_ESC) { if (searching()) search->setText(""); else destroy(); if (!dead) rebuild(); return true; }
        if (!searching()) return e.key == keyboard::K_ENTER;
        int was = sel_;
        if (e.key == keyboard::K_DOWN) sel_ = imin(eng_.count() - 1, sel_ + 1);
        else if (e.key == keyboard::K_UP) sel_ = imax(0, sel_ - 1);
        else if (e.key == keyboard::K_ENTER) { if (sel_ >= 0 && sel_ < eng_.count()) activate({ IT_HIT, sel_, Rect(), true }); return true; }
        else return false;
        if (was != sel_) keepVisible();
        return true;
    }
    void keepVisible() {
        for (int i = 0; i < n_; ++i) {
            if (items_[i].kind != IT_HIT || items_[i].idx != sel_) continue;
            if (items_[i].r.y < listR_.y) scroll_ -= listR_.y - items_[i].r.y;
            if (items_[i].r.bottom() > listR_.bottom()) scroll_ += items_[i].r.bottom() - listR_.bottom();
            break;
        }
        rebuild();
    }

    void appMenu(int a, Point at) {
        MenuItem mi[] = {
            { "Открыть", "app-window", nullptr, 1, false, false },
            { isPinned(appAt(a)->id) ? "Открепить от панели задач" : "Закрепить на панели задач", "star", nullptr, 2, false, false },
            { "Ярлык на рабочий стол", "monitor", nullptr, 3, false, false },
        };
        showMenu(this, at.x, at.y, mi, 3, [a](int id) {
            const char* app = appAt(a)->id;
            if (id == 1) { wm::closeTransients(); launch(app); return; }
            if (id == 2) { setPinned(app, !isPinned(app)); return; }
            char body[64] = "app=";
            int k = 4; for (const char* c = app; *c && k < 60; ++c) body[k++] = *c;
            body[k++] = '\n'; body[k] = 0;
            if (desktopAddShortcut(appAt(a)->name, body)) notify("Рабочий стол", "Ярлык добавлен.", appAt(a)->icon, N_OK);
        });
    }
};

// --- Aurora ----------------------------------------------------------------------
constexpr Link AERO_LINKS[] = {
    { nullptr, nullptr, nullptr, nullptr },                // домашняя папка, подпись - имя
    { "Документы", nullptr, nullptr, "Документы" },
    { "Картинки", nullptr, nullptr, "Картинки" },
    { "Музыка", nullptr, nullptr, "Музыка" },
    { "Настройки", nullptr, "settings", nullptr },
    { "Оформление", nullptr, "settings", "personal" },
    { "Диспетчер задач", nullptr, "taskmgr", nullptr },
    { "Что нового", nullptr, "whatsnew", nullptr },
};
constexpr int AERO_NLINKS = sizeof(AERO_LINKS) / sizeof(AERO_LINKS[0]), AERO_FOLDERS = 4;

class AeroStart : public EditionStart {
public:
    static constexpr int W = 468, H = 584, LIST_W = 270, FOOT = 58, ROW = 42, LINK_H = 36;
    AeroStart() : EditionStart(W, H) {
        Rect a = panelPopup(W, H, false);
        // Вплотную к панели, как продолжение кнопки.
        frame = Rect(a.x - 10, a.y + 12, W, H);
        radius = RADIUS_L;
        search->setRect(Rect(9, H - FOOT + 10, LIST_W, 36));
        rebuild();
    }
    Color background() const override { return rgba(0x07192A, 150); }

protected:
    const Link* links() const override { return AERO_LINKS; }

    void place() override {
        listR_ = Rect(14, 14, LIST_W - 10, H - FOOT - 14 - 44);
        contentH_ = 0;
        if (searching() || all_) placeRows(ROW, 30);
        else {
            int list[9], n = pinned(list, 9);
            for (int i = 0; i < n; ++i) put(IT_APP, list[i], Rect(listR_.x, listR_.y + i * 50, listR_.w, 48), true);
        }
        put(IT_ALL, 0, Rect(14, H - FOOT - 40, LIST_W - 10, 34));
        int y = 84;
        for (int i = 0; i < AERO_NLINKS; ++i) {
            if (i == AERO_FOLDERS) y += 14;
            put(i < AERO_FOLDERS ? IT_FOLDER : IT_LINK, i, Rect(LIST_W + 18, y, W - LIST_W - 28, LINK_H - 2));
            y += LINK_H;
        }
        int bx = LIST_W + 18;
        static constexpr int ORDER[] = { 3, 0, 2, 1 };          // выключение первым и самым широким
        for (int i : ORDER) { int w = i == 3 ? 52 : 36; put(IT_POWER, i, Rect(bx, H - FOOT + 11, w, 34)); bx += w + 5; }
    }

    void paintContent(Painter& p) override {
        const Theme& t = theme();
        const Fonts& F = fonts();
        p.fillRoundGradientV(Rect(0, 0, W, H / 2), (float)radius, white(56), white(0));
        Rect left(8, 8, LIST_W + 2, H - FOOT - 10);
        p.fillRound(left, 5, rgb(0xFDFEFF));
        p.strokeRound(left, 5, 2, rgba(0x031322, 170));
        p.hline(18, H - FOOT - 44, LIST_W - 18, t.divider);
        paintList(p, searching() || all_ ? 28 : 34);

        // Портрет в стеклянной рамке наполовину висит над краем списка ссылок.
        Rect av(LIST_W + 18 + (W - LIST_W - 28 - 60) / 2, 12, 60, 60);
        p.shadow(av, 8, 12, rgba(0x000A16, 160), 3);
        p.fillRoundGradientV(av, 8, white(210), white(90));
        p.strokeRound(av, 8, 2, white(230));
        drawUserAvatar(p, av.x + 30, av.y + 30, 23, false);

        for (int i = 0; i < n_; ++i) {
            const Item& it = items_[i];
            if (it.scrolls) continue;
            bool hot = i == hover_;
            if (it.kind == IT_ALL) {
                skin::row(p, it.r, { hot, false, false, false, true });
                bool back = all_ || searching();
                p.icon(back ? "chevron-left" : "chevron-right", 16, it.r.x + 10, it.r.y + 9, t.accent);
                p.textIn(Rect(it.r.x + 36, it.r.y, it.r.w - 40, it.r.h), back ? "Назад" : "Все программы", F.bodySemi, t.text, AL_LEFT | AL_VCENTER);
            } else if (it.kind == IT_POWER) {
                skin::button(p, it.r, it.idx == 3 ? skin::BF_DANGER : skin::BF_NORMAL, { hot, false, false, false, true });
                p.iconCentered(POWER[it.idx].icon, 16, it.r, it.idx == 3 ? white(255) : t.text);
            } else {
                if (hot) {
                    p.fillRoundGradientV(it.r, 4, white(90), rgba(0x8FE4FF, 70));
                    p.strokeRound(it.r, 4, 2, white(120));
                }
                const char* name = it.idx ? AERO_LINKS[it.idx].name : userName();
                p.textIn(Rect(it.r.x + 13, it.r.y + 1, it.r.w - 20, it.r.h), name, F.bodySemi, rgba(0x000A16, 200), AL_LEFT | AL_VCENTER | AL_ELLIPSIS);
                p.textIn(Rect(it.r.x + 12, it.r.y, it.r.w - 20, it.r.h), name, F.bodySemi, rgb(0xF7FCFF), AL_LEFT | AL_VCENTER | AL_ELLIPSIS);
            }
        }
        // Подсказка у кнопок питания: значков без подписей люди боятся.
        if (hover_ >= 0 && items_[hover_].kind == IT_POWER)
            p.textIn(Rect(LIST_W + 16, H - FOOT - 22, W - LIST_W - 24, 22), POWER[items_[hover_].idx].name, F.caption, rgb(0xE4F6FF), AL_CENTER | AL_VCENTER);
    }
};

// --- Zen ---------------------------------------------------------------------------
class ZenStart : public EditionStart {
public:
    static constexpr int W = 700, H = 590, COLS = 5, ROWS = 2, CELL_H = 118, FOOT = 72;
    ZenStart() : EditionStart(W, H) {
        Rect a = panelPopup(W, H, false), scr = wm::pointerArea();
        frame = Rect(scr.x + (scr.w - W) / 2, a.y - 2, W, H);
        radius = 30;
        search->setRect(Rect((W - 420) / 2, 150, 420, 42));
        born_ = wm::nowMs();
        rebuild();
    }

protected:
    void tick() override { if (wm::nowMs() - born_ < (u64)DRAW_MS + 100) invalidate(); }
    int idleTick() const override { return wm::nowMs() - born_ < (u64)DRAW_MS + 100 ? 16 : 0; }

    void place() override {
        listR_ = Rect(60, 210, W - 120, H - 210 - FOOT - 6);
        contentH_ = 0;
        if (searching() || all_) placeRows(48, 34);
        else {
            int list[COLS * ROWS], n = pinned(list, COLS * ROWS), cw = listR_.w / COLS;
            for (int i = 0; i < n; ++i) {
                int inRow = imin(COLS, n - i / COLS * COLS), left = listR_.x + (listR_.w - inRow * cw) / 2;
                put(IT_APP, list[i], Rect(left + i % COLS * cw, listR_.y + 16 + i / COLS * (CELL_H + 8), cw, CELL_H));
            }
        }
        int fy = H - FOOT + 14;
        put(IT_ALL, 0, Rect(36, fy, 190, 42));
        for (int i = 0; i < 4; ++i) put(IT_POWER, i, Rect(W - 36 - (4 - i) * 48, fy, 42, 42));
    }

    void paintContent(Painter& p) override {
        const Theme& t = theme();
        const Fonts& F = fonts();
        rtc::DateTime d = rtc::local();
        // Большой бледный мазок за всем меню рисуется при открытии, как кистью.
        float drawn = fclamp((wm::nowMs() - born_) / (float)DRAW_MS, 0, 1);
        drawn = 1 - (1 - drawn) * (1 - drawn);
        brush(p, W / 2.0f, H / 2.0f - 6, 236, drawn, withAlpha(t.accent, 34));
        const char* hello = d.hour < 5 ? "Доброй ночи" : d.hour < 12 ? "Доброе утро" : d.hour < 18 ? "Добрый день" : "Добрый вечер";
        char line[96]; int k = 0;
        for (const char* c = ui::locale::tr(hello); *c && k < 50; ++c) line[k++] = *c;
        line[k++] = ','; line[k++] = ' ';
        for (const char* c = userName(); *c && k < 94; ++c) line[k++] = *c;
        line[k] = 0;
        p.textIn(Rect(40, 44, W - 80, 48), line, font(32, 500), t.text, AL_CENTER | AL_VCENTER | AL_ELLIPSIS);
        char date[64]; k = 0;
        auto cat = [&](const char* s) { s = ui::locale::part(s); for (; *s && k < 62; ++s) date[k++] = *s; date[k] = 0; };
        char nb[4]; numToText(d.day, nb);
        cat(rtc::weekdayName(d.weekday)); cat(", "); cat(nb); cat(" "); cat(rtc::monthName(d.month));
        p.textIn(Rect(40, 94, W - 80, 26), date, F.body, t.textDim, AL_CENTER | AL_VCENTER);

        if (searching() || all_) paintList(p, 30);
        for (int i = 0; i < n_; ++i) {
            const Item& it = items_[i];
            if (it.scrolls) continue;
            bool hot = i == hover_;
            float cx = it.r.x + it.r.w / 2.0f;
            if (it.kind == IT_APP) {
                float cy = it.r.y + 42.0f, r = hot ? 37 : 34;
                p.fillCircle(cx + 1, cy + 4, r, rgba(0x1E3328, 30));
                p.fillCircle(cx, cy, r, hot ? rgb(0xFFFFFB) : rgba(0xFFFEF8, 220));
                p.strokeCircle(cx, cy, r, 1, rgba(0x47665A, hot ? 110 : 50));
                p.icon(appAt(it.idx)->icon, 36, (int)cx - 18, (int)cy - 18);
                p.textIn(Rect(it.r.x + 4, it.r.y + 84, it.r.w - 8, 22), appAt(it.idx)->name, F.small, t.text, AL_CENTER | AL_VCENTER | AL_ELLIPSIS);
            } else if (it.kind == IT_ALL) {
                skin::button(p, it.r, skin::BF_NORMAL, { hot, false, false, false, true });
                p.textIn(it.r, all_ || searching() ? "К избранному" : "Все программы", F.bodyMed, t.text, AL_CENTER | AL_VCENTER);
            } else if (it.kind == IT_POWER) {
                if (hot) p.fillCircle(cx, it.r.y + 21.0f, 21, it.idx == 3 ? t.danger : t.pressed);
                p.iconCentered(POWER[it.idx].icon, 18, it.r, hot && it.idx == 3 ? rgb(0xFFFDF4) : t.text);
                if (hot) p.textIn(Rect(W - 36 - 4 * 48 - 150, it.r.y, 140, it.r.h), POWER[it.idx].name, F.small, t.textDim, AL_RIGHT | AL_VCENTER);
            }
        }
    }

public:
    // Круг одним мазком. Считается по точкам, а не отрезками: полупрозрачные отрезки на стыках
    // темнели. Толщина плывёт, у хвоста кисть высыхает и распадается на волоски.
    static void brush(Painter& p, float cx, float cy, float r, float part, Color c) {
        constexpr float START = 0.56f, SWEEP = 0.95f, DRY = 0.62f;       // доли оборота и мазка
        Surface& s = p.surface();
        int k = p.pixelScale();
        Rect clip = p.clipLocal(), box = Rect((int)(cx - r * 1.2f), (int)(cy - r * 1.2f), (int)(r * 2.4f) + 1, (int)(r * 2.4f) + 1).intersect(clip);
        u32 full = c >> 24;
        for (int y = box.y * k; y < box.bottom() * k; ++y) for (int x = box.x * k; x < box.right() * k; ++x) {
            int sx = x + p.originX(), sy = y + p.originY();
            if (sx < 0 || sy < 0 || sx >= s.w || sy >= s.h) continue;
            float dx = (x + 0.5f) / k - cx, dy = (y + 0.5f) / k - cy, dist = sqrtf_(dx * dx + dy * dy);
            if (dist < r * 0.76f || dist > r * 1.2f) continue;
            float turn = atan2f_(dx, -dy) / TAU - START;
            turn -= ifloor(turn);
            float u = turn / SWEEP;
            if (u > part) continue;
            float w = r * (0.045f + 0.17f * sinf_(u * 2.75f + 0.25f)), off = dist - r * (1 + 0.025f * sinf_(u * 9));
            float cover = fclamp((w * 0.5f - fabsf_(off)) * k + 0.5f, 0, 1) * fclamp(u * r * 0.5f, 0, 1);
            if (cover <= 0) continue;
            if (u > DRY) {
                float dry = (u - DRY) / (1 - DRY), hair = 0.5f + 0.5f * sinf_(off / w * 21 + sinf_(off / w * 47) * 1.3f);
                cover *= fclamp(1 - (dry * 1.5f - hair) * 2.2f, 0, 1) * (1 - dry * 0.55f);
            }
            u32& d = s.row(sy)[sx];
            d = over(d, premul((c & 0xFFFFFFu) | (u32)(full * cover) << 24));
        }
    }

private:
    static constexpr int DRAW_MS = 900;
    u64 born_ = 0;
};
}

void paintAeroOrb(Painter& p, Rect r, bool hover, bool open) {
    float cx = r.x + r.w / 2.0f, cy = r.y + r.h / 2.0f, R = imin(r.w, r.h) / 2.0f - 2;
    auto ball = [&](float rad, Color a, Color b) {
        int d = (int)(rad * 2);
        p.fillRoundGradientV(Rect((int)(cx - rad + 0.5f), (int)(cy - rad + 0.5f), d, d), d / 2.0f, a, b);
    };
    if (hover || open) p.shadow(Rect((int)(cx - R), (int)(cy - R), (int)(R * 2), (int)(R * 2)), R, 9, rgba(0x59DFFF, open ? 230 : 180), 0);
    ball(R, rgb(0xDDEBF3), rgb(0x1C3444));
    ball(R - 1.5f, rgb(0x0A2233), rgb(0x3D6A84));
    ball(R - 2.5f, hover ? rgb(0x2F7FB0) : rgb(0x1C5B86), hover ? rgb(0x64E6FF) : rgb(0x2CB4DE));
    if (open) p.fillCircle(cx, cy, R - 2.5f, rgba(0x00131F, 70));
    p.textIn(Rect(r.x + 1, r.y + 2, r.w, r.h), "Ы", font((int)(R * 1.12f), 800), rgba(0x00131F, 150), AL_CENTER | AL_VCENTER);
    p.textIn(Rect(r.x, r.y + 1, r.w, r.h), "Ы", font((int)(R * 1.12f), 800), rgb(0xFFFFFF), AL_CENTER | AL_VCENTER);
    // Блик на верхней половине шара.
    Painter::State st = p.save();
    p.clipRect(Rect(r.x, r.y, r.w, r.h / 2));
    ball(R - 4, white(150), white(20));
    p.restore(st);
}

void paintZenEnso(Painter& p, Rect r, bool hover, bool open) {
    const Theme& t = theme();
    float cx = r.x + r.w / 2.0f, cy = r.y + r.h / 2.0f, R = imin(r.w, r.h) / 2.0f - 5;
    if (hover || open) p.fillCircle(cx, cy, R + 4, withAlpha(t.accent, open ? 46 : 26));
    ZenStart::brush(p, cx, cy, R, 1, open ? t.accent : t.text);
    if (open) p.fillCircle(cx, cy, 3.5f, t.accent);
}

Form* editionStart(TextField** search) {
    EditionStart* s = theme().skin == SKIN_AERO ? static_cast<EditionStart*>(new AeroStart()) : new ZenStart();
    *search = s->search;
    return s;
}
}
