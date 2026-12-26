// ЫвакОС - меню Пуск, раскладка как у Kickoff: профиль и поиск сверху, разделы
// слева, сетка справа, питание снизу. Разделы можно переставить вправо, избранное
// показать строками, а открывать сразу "Все программы" (start.right, start.favlist, start.all).
#include "../lib/klog.hpp"
#include "../profile.hpp"
#include "applist.hpp"
#include "../apps/shell.hpp"
#include "../drivers/keyboard.hpp"
#include "../lib/string.h"
#include "../js/app.hpp"
#include "search.hpp"
#include "edition.hpp"

namespace yvak::desk {
namespace {
constexpr int W = 800, H = 620;
constexpr int HEAD = 76, SIDE_W = 216, FOOT = 60, SIDE_ROW = 40;
constexpr int COLS = 4, TILE_H = 112;
constexpr int VIEW_FAV = 0, VIEW_ALL = 1, VIEW_CAT = 2, VIEW_MINE = 8, VIEW_COUNT = 9;
constexpr int POWER_BTNS = 4;
struct ViewDef { const char* name; const char* icon; };
const ViewDef VIEWS[VIEW_COUNT] = {
    { "Избранное", "star" }, { "Все программы", "layout-grid" }, { "Работа", "notebook-pen" }, { "Система", "settings" },
    { "Творчество", "palette" }, { "Разработка", "code-xml" }, { "Игры", "gamepad-2" }, { "Другое", "ellipsis" },
    { "Мои приложения", "app-window" },
};
const ViewDef POWER[POWER_BTNS] = { { "Блокировка", "lock" }, { "Выход", "log-out" }, { "Перезагрузка", "rotate-ccw" }, { "Выключение", "power" } };

bool eq(const char* a, const char* b) { while (*a && *a == *b) { ++a; ++b; } return *a == *b; }

class StartMenu : public Form {
public:
    TextField* search;
    int view = VIEW_FAV, hoverView = -1;
    bool switchOnHover = false;
    bool favList = false;    // избранное строками, как "Все программы"
    bool sideRight = false;  // разделы справа, список слева
    search::Engine eng;
    static constexpr int WALK_TICK_MS = 15, WALK_BUDGET_MS = 6;
    static constexpr int MAX_ROWS = 160;
    js::InstalledApp mine[48];
    int nmine = 0;
    int hover = -1, sel = 0;
    int scroll = 0;
    Rect powerR[POWER_BTNS], userR;
    int hoverBtn = -1;

    StartMenu() : Form("Пуск", W, H, WF_POPUP | WF_TOPMOST | WF_TRANSIENT | WF_NOTASKBAR) {
        frame = panelPopup(W, H, false);
        radius = RADIUS_L;
        nmine = js::installedApps(mine, 48);
        switchOnHover = cfgInt("start.hover", 0);
        favList = cfgInt("start.favlist", 0);
        sideRight = cfgInt("start.right", 0);
        if (cfgInt("start.all", 0)) view = VIEW_ALL;
        search = add(new TextField("Поиск программ, файлов и настроек"));
        scopy(search->icon, "search");
        search->r = Rect(bodyX(), 16, W - SIDE_W - 32, 44);
        StartMenu* self = this;
        search->onChange = [self]() { self->sel = 0; self->scroll = 0; self->refilter(); };
        search->onKeyHook = [self](const KeyEvent& e) { return self->navKey(e); };
        setFocus(search);
        refilter();
    }

    static void scopy(char* d, const char* s) { int i = 0; for (; s[i] && i < 31; ++i) d[i] = s[i]; d[i] = 0; }

    bool searching() const { return search->length() > 0; }

    // Быстрое (программы, настройки, команды) находится сразу; файлы ищутся
    // по кускам на таймере, ввод при этом не ждёт.
    void refilter() {
        eng.setQuery(searching() ? search->value() : "");
        setTimer(eng.busy() ? WALK_TICK_MS : 0);
        invalidate();
    }

    void onTimer() override {
        Form::onTimer();
        if (!eng.busy()) { setTimer(0); invalidate(); return; }
        if (eng.step(WALK_BUDGET_MS) || !eng.busy()) invalidate();
    }

    int nres() const { return eng.count(); }

    void openResult(int i) {
        if (i < 0 || i >= nres()) return;
        search::Hit h = eng.at(i);
        klog::f("пуск: открываю результат %d, вид %d\n", i, (int)h.kind);
        destroy();
        search::Engine::open(h);
    }

    bool navKey(const KeyEvent& e) {
        if (!e.down) return false;
        if (e.key == keyboard::K_ESC) { destroy(); return true; }
        if (!searching()) {
            if (e.key == keyboard::K_ENTER) return true;
            return false;
        }
        if (e.key == keyboard::K_DOWN) { sel = imin(nres() - 1, sel + 1); invalidate(); return true; }
        if (e.key == keyboard::K_UP) { sel = imax(0, sel - 1); invalidate(); return true; }
        if (e.key == keyboard::K_ENTER) { openResult(sel); return true; }
        return false;
    }

    int sideX() const { return sideRight ? W - SIDE_W : 0; }
    int bodyX() const { return sideRight ? 16 : SIDE_W + 16; }
    Rect bodyR() const { return Rect(bodyX(), HEAD + 8, W - SIDE_W - 32, H - HEAD - FOOT - 16); }
    Rect viewRect(int i) const { return Rect(sideX() + 10, HEAD + 8 + i * SIDE_ROW, SIDE_W - 20, SIDE_ROW - 4); }
    // Избранное плитками только если так выбрано; иначе оно рисуется строками.
    bool tiles() const { return view == VIEW_FAV && !favList; }
    bool viewVisible(int i) const {
        if (i == VIEW_MINE) return nmine > 0;
        if (i < VIEW_CAT) return true;
        for (int k = 0; k < appCount(); ++k) if (appAt(k)->category == i - VIEW_CAT) return true;
        return i - VIEW_CAT == CAT_GAMES && programCount();
    }
    void setView(int v) { view = v; scroll = 0; hover = -1; search->setText(""); refilter(); }
    Rect tileRect(int i) const {
        Rect b = bodyR();
        int cw = b.w / COLS;
        return Rect(b.x + (i % COLS) * cw, b.y + (i / COLS) * TILE_H - scroll, cw, TILE_H - 8);
    }

    int pinnedList(int* out, int cap) const {
        int n = 0;
        for (int i = 0; i < appCount() && n < cap; ++i) if (appAt(i)->pinned || isPinned(appAt(i)->id)) out[n++] = i;
        return n;
    }

    struct Row { int kind; int idx; const char* text; };
    int allRows(Row* out, int cap) const {
        static const char* CATS[] = { "Работа", "Система", "Творчество", "Разработка", "Игры", "Другое" };
        int n = 0;
        if (view == VIEW_MINE) {
            for (int i = 0; i < nmine && n < cap; ++i) out[n++] = { 3, i, mine[i].name };
            return n;
        }
        if (view == VIEW_FAV) {
            int list[32]; int k = pinnedList(list, 32);
            for (int i = 0; i < k && n < cap; ++i) out[n++] = { 1, list[i], appAt(list[i])->name };
            return n;
        }
        if (view >= VIEW_CAT) {
            int c = view - VIEW_CAT;
            for (int i = 0; i < appCount() && n < cap; ++i) if (appAt(i)->category == c) out[n++] = { 1, i, appAt(i)->name };
            if (c == CAT_GAMES) for (int i = 0; i < programCount() && n < cap; ++i) out[n++] = { 2, i, programTitle(programName(i)) };
            return n;
        }
        for (int c = 0; c < 6; ++c) {
            bool any = false;
            for (int i = 0; i < appCount(); ++i) if (appAt(i)->category == c) any = true;
            if (c == CAT_GAMES && programCount()) any = true;
            if (!any) continue;
            if (n < cap) out[n++] = { 0, c, CATS[c] };
            for (int i = 0; i < appCount() && n < cap; ++i) if (appAt(i)->category == c) out[n++] = { 1, i, appAt(i)->name };
            if (c == CAT_GAMES) for (int i = 0; i < programCount() && n < cap; ++i) out[n++] = { 2, i, programTitle(programName(i)) };
        }
        if (nmine && n < cap) out[n++] = { 0, 0, "Мои приложения" };
        for (int i = 0; i < nmine && n < cap; ++i) out[n++] = { 3, i, mine[i].name };
        return n;
    }

    void paintContent(Painter& p) override {
        const Theme& t = theme();
        const Fonts& F = fonts();
        Rect b = bodyR();
        Painter::State st = p.save();
        p.clipRect(Rect(0, b.y, W, b.h));
        if (searching()) {
            const char* head = nres() ? "Найдено" : eng.busy() ? "Ищу..." : "Ничего не нашлось";
            p.text(b.x, b.y, head, F.sub, t.text);
            if (eng.busy()) p.textIn(Rect(b.x, b.y, b.w, 26), "ищу файлы", F.small, t.textDim, AL_RIGHT | AL_VCENTER);
            for (int i = 0; i < nres(); ++i) {
                Rect r(b.x, b.y + 36 + i * 48 - scroll, b.w, 44);
                if (r.bottom() < b.y || r.y > b.bottom()) continue;
                bool hl = i == sel || i == hover;
                if (i == sel) { p.fillRound(r.offset(3, 3), RADIUS_S, t.hardShadow); p.fillRound(r, RADIUS_S, mix(t.menu, t.accent, 60)); p.strokeRound(r, RADIUS_S, 2, t.ink); }
                else if (hl) { p.fillRound(r, RADIUS_S, t.hover); p.strokeRound(r, RADIUS_S, 2, withAlpha(t.ink, 80)); }
                const search::Hit& h = eng.at(i);
                // Цветные плитки программ ("app-...") рисуются как есть, значки строк - цветом текста.
                if (h.icon[0] == 'a' && h.icon[1] == 'p') p.icon(h.icon, 28, r.x + 10, r.y + 8);
                else p.icon(h.icon, 20, r.x + 14, r.y + 12, t.text);
                const char* kind = search::Engine::kindName(h.kind);
                int kw = textWidth(F.caption, kind) + 12;
                p.textIn(Rect(r.x + 50, r.y + 4, r.w - 60 - kw, 20), h.title, F.bold, t.text, AL_LEFT | AL_VCENTER | AL_ELLIPSIS);
                p.textIn(Rect(r.x + 50, r.y + 23, r.w - 60 - kw, 18), h.sub, F.caption, t.textDim, AL_LEFT | AL_VCENTER | AL_ELLIPSIS);
                p.textIn(Rect(r.right() - kw - 8, r.y, kw, r.h), kind, F.caption, t.textDim, AL_RIGHT | AL_VCENTER);
            }
        } else if (tiles()) {
            int list[32];
            int n = pinnedList(list, 32);
            for (int i = 0; i < n; ++i) {
                Rect r = tileRect(i);
                if (r.bottom() < b.y || r.y > b.bottom()) continue;
                if (i == hover) { p.fillRound(r.inset(4), RADIUS_S, t.hover); p.strokeRound(r.inset(4), RADIUS_S, 2, t.ink); }
                p.icon(appAt(list[i])->icon, 48, r.x + (r.w - 48) / 2, r.y + 12);
                p.textIn(Rect(r.x + 4, r.y + 68, r.w - 8, 22), appAt(list[i])->name, F.small, t.text, AL_CENTER | AL_VCENTER | AL_ELLIPSIS);
            }
        } else {
            Row rows[MAX_ROWS];
            int n = allRows(rows, MAX_ROWS);
            int y = b.y - scroll;
            for (int i = 0; i < n; ++i) {
                int h = rows[i].kind == 0 ? 34 : 42;
                Rect r(b.x, y, b.w, h);
                y += h;
                if (r.bottom() < b.y || r.y > b.bottom()) continue;
                if (rows[i].kind == 0) {
                    p.text(r.x + 4, r.y + 8, rows[i].text, F.bold, t.accent);
                    continue;
                }
                if (i == hover) { p.fillRound(r, RADIUS_S, t.hover); p.strokeRound(r, RADIUS_S, 2, withAlpha(t.ink, 80)); }
                const char* ic = rows[i].kind == 1 ? appAt(rows[i].idx)->icon : rows[i].kind == 3 ? mine[rows[i].idx].icon : programIcon(programName(rows[i].idx));
                p.icon(ic, 28, r.x + 10, r.y + 7);
                p.textIn(Rect(r.x + 50, r.y, r.w - 60, r.h), rows[i].text, F.bodyMed, t.text, AL_LEFT | AL_VCENTER | AL_ELLIPSIS);
            }
        }
        p.restore(st);

        paintChrome(p);
    }

    void paintChrome(Painter& p) {
        const Theme& t = theme();
        const Fonts& F = fonts();
        p.fill(Rect(sideRight ? W - SIDE_W : SIDE_W, HEAD, 1, H - HEAD - FOOT), withAlpha(t.ink, 70));
        p.fill(Rect(0, HEAD, W, 1), withAlpha(t.ink, 70));
        for (int i = 0; i < VIEW_COUNT; ++i) {
            if (!viewVisible(i)) continue;
            Rect r = viewRect(i);
            bool on = !searching() && view == i;
            if (on) p.fillRound(r, RADIUS_S, t.selected);
            else if (hoverView == i) p.fillRound(r, RADIUS_S, t.hover);
            p.icon(VIEWS[i].icon, 18, r.x + 12, r.y + (r.h - 18) / 2, t.text);
            p.textIn(Rect(r.x + 42, r.y, r.w - 50, r.h), VIEWS[i].name, on ? F.bodySemi : F.body, t.text, AL_LEFT | AL_VCENTER | AL_ELLIPSIS);
        }

        userR = Rect(sideX() + 10, 12, SIDE_W - 20, 52);
        if (hoverBtn == 1) p.fillRound(userR, RADIUS_S, t.hover);
        drawUserAvatar(p, userR.x + 28, userR.y + 26, 20);
        p.textIn(Rect(userR.x + 58, userR.y, userR.w - 64, userR.h), userName(), F.bold, t.text, AL_LEFT | AL_VCENTER | AL_ELLIPSIS);

        int fy = H - FOOT;
        p.fill(Rect(0, fy, W, 1), withAlpha(t.ink, 70));
        int x = W - 12;
        for (int i = POWER_BTNS - 1; i >= 0; --i) {
            int w = textWidth(F.small, POWER[i].name) + 46;
            x -= w;
            powerR[i] = Rect(x, fy + 12, w, 36);
            x -= 6;
            if (hoverBtn == 10 + i) p.fillRound(powerR[i], RADIUS_S, i == POWER_BTNS - 1 ? t.danger : t.hover);
            Color c = hoverBtn == 10 + i && i == POWER_BTNS - 1 ? rgb(0xFFFFFF) : t.text;
            p.icon(POWER[i].icon, 16, powerR[i].x + 12, powerR[i].y + 10, c);
            p.textIn(Rect(powerR[i].x + 36, powerR[i].y, w - 40, 36), POWER[i].name, F.small, c, AL_LEFT | AL_VCENTER);
        }
    }

    int hitItem(int x, int y) {
        Rect b = bodyR();
        if (!b.contains(x, y)) return -1;
        if (searching()) {
            int i = (y - b.y - 36 + scroll) / 48;
            return (y - b.y - 36 + scroll) >= 0 && i < nres() ? i : -1;
        }
        if (tiles()) {
            int list[32]; int n = pinnedList(list, 32);
            for (int i = 0; i < n; ++i) if (tileRect(i).inset(4).contains(x, y)) return i;
            return -1;
        }
        Row rows[MAX_ROWS]; int n = allRows(rows, MAX_ROWS);
        int yy = b.y - scroll;
        for (int i = 0; i < n; ++i) {
            int h = rows[i].kind == 0 ? 34 : 42;
            if (y >= yy && y < yy + h) return rows[i].kind ? i : -1;
            yy += h;
        }
        return -1;
    }

    void onMouseContent(const MouseEvent& e) override {
        if (e.type == MOUSE_MOVE || e.type == MOUSE_LEAVE) {
            int h = e.type == MOUSE_LEAVE ? -1 : hitItem(e.x, e.y);
            int hb = -1, hv = -1;
            if (e.type != MOUSE_LEAVE) {
                if (userR.contains(e.x, e.y)) hb = 1;
                for (int i = 0; i < POWER_BTNS; ++i) if (powerR[i].contains(e.x, e.y)) hb = 10 + i;
                for (int i = 0; i < VIEW_COUNT; ++i) if (viewVisible(i) && viewRect(i).contains(e.x, e.y)) hv = i;
            }
            if (switchOnHover && hv >= 0 && hv != view && !searching()) setView(hv);
            if (h != hover || hb != hoverBtn || hv != hoverView) { hover = h; hoverBtn = hb; hoverView = hv; if (searching() && h >= 0) sel = h; invalidate(); }
        } else if (e.type == MOUSE_WHEEL) {
            scroll = imax(0, scroll - e.wheel * 60);
            int maxS = 0;
            if (searching()) maxS = imax(0, 36 + nres() * 48 - bodyR().h);
            else if (!tiles()) { Row rows[MAX_ROWS]; int n = allRows(rows, MAX_ROWS); int tot = 0; for (int i = 0; i < n; ++i) tot += rows[i].kind == 0 ? 34 : 42; maxS = imax(0, tot - bodyR().h); }
            else { int list[32]; int n = pinnedList(list, 32); maxS = imax(0, ((n + COLS - 1) / COLS) * TILE_H - bodyR().h); }
            scroll = imin(scroll, maxS);
            invalidate();
        } else if (e.type == MOUSE_UP && e.button == BTN_LEFT) {
            for (int i = 0; i < POWER_BTNS; ++i) {
                if (!powerR[i].contains(e.x, e.y)) continue;
                destroy();
                if (i == 0) lock();
                else if (i == 1) logoutUser();
                else if (cfgInt("power.ask", 1)) logoutScreen(i == 2 ? 1 : 2);
                else if (i == 2) reboot();
                else shutdown();
                return;
            }
            for (int i = 0; i < VIEW_COUNT; ++i) if (viewVisible(i) && viewRect(i).contains(e.x, e.y)) { setView(i); return; }
            if (userR.contains(e.x, e.y)) { destroy(); launch("settings", "account"); return; }
            int i = hitItem(e.x, e.y);
            if (i < 0) return;
            if (searching()) { openResult(i); return; }
            if (tiles()) { int list[32]; pinnedList(list, 32); destroy(); launch(appAt(list[i])->id); return; }
            Row rows[MAX_ROWS]; allRows(rows, MAX_ROWS);
            Row r = rows[i];
            destroy();
            if (r.kind == 1) launch(appAt(r.idx)->id);
            else if (r.kind == 3) js::runApp(mine[r.idx].path);
            else launchProgram(programName(r.idx));
        } else if (e.type == MOUSE_DOWN && e.button == BTN_RIGHT && !searching() && view == VIEW_FAV) {
            int i = hitItem(e.x, e.y);
            if (i < 0) return;
            int list[32]; int nl = pinnedList(list, 32);
            if (!tiles()) {
                // В виде списка hitItem дал номер строки; ищу ту же программу в избранном.
                Row rows[MAX_ROWS]; int nr = allRows(rows, MAX_ROWS);
                if (i >= nr) return;
                int app = rows[i].idx;
                i = 0; while (i < nl && list[i] != app) ++i;
                if (i >= nl) return;
            }
            const char* id = appAt(list[i])->id;
            bool pin = isPinned(id);
            MenuItem mi[] = {
                { "Открыть", "app-window", nullptr, 1, false, false },
                { pin ? "Открепить от панели задач" : "Закрепить на панели задач", "star", nullptr, 2, false, false },
                { "Ярлык на рабочий стол", "monitor", nullptr, 3, false, false },
            };
            Point sp = toScreen(e.x, e.y);
            int a = list[i];
            showMenu(this, sp.x, sp.y, mi, 3, [a](int id2) {
                const char* aid = appAt(a)->id;
                if (id2 == 1) { wm::closeTransients(); launch(aid); }
                else if (id2 == 3) {
                    char body[64] = "app=";
                    int k = 4; for (const char* c = aid; *c && k < 60; ++c) body[k++] = *c;
                    body[k++] = '\n'; body[k] = 0;
                    if (desktopAddShortcut(appAt(a)->name, body)) notify("Рабочий стол", "Ярлык добавлен.", appAt(a)->icon, N_OK);
                }
                else setPinned(aid, !isPinned(aid));
            });
        }
    }

    bool onKeyContent(const KeyEvent& e) override {
        if (e.down && e.key == keyboard::K_ESC) { destroy(); return true; }

        if (e.down && e.cp >= ' ' && focusWidget() != search) { setFocus(search); return search->onKey(e); }
        return false;
    }
    void onEscape() override { destroy(); }
};

Form* g_start = nullptr;
TextField* g_search = nullptr;

bool alive(Window* w) {
    for (int i = 0; i < wm::count(); ++i) if (wm::at(i) == w && !w->dead) return true;
    return false;
}
}

bool startOpen() { return g_start && alive(g_start); }

void startMenuToggle(bool searchFocus) {
    // В текстовом режиме своё меню в верхней строке, графический Пуск там чужой.
    // В Разуме панели нет, Пуск открывается по Win: остальные программы тоже нужны.
    if (profile::info().shell == profile::SHELL_TEXT) return;
    if (startOpen()) { g_start->destroy(); g_start = nullptr; taskbarChanged(); return; }
    if (theme().skin) g_start = editionStart(&g_search);
    else { StartMenu* m = new StartMenu(); g_search = m->search; g_start = m; }
    g_start->owner = taskbarWindow();
    wm::add(g_start, true);
    if (searchFocus) g_start->setFocus(g_search);
    taskbarChanged();
}

void showStart(bool on) { if (on != startOpen()) startMenuToggle(); }
}
