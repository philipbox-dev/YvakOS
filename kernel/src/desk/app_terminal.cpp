// ЫвакОС - Терминал: окно над моделью term:: и шеллом. Вкладки, в каждой до
// четырёх панелей (Ctrl+Shift+E и Ctrl+Shift+O делят, Alt+стрелки переходят).
// Поиск по выводу Ctrl+Shift+F, вкладки по номеру Alt+1..9, ссылки Ctrl+щелчок.
#include "ownfonts.hpp"
#include "applist.hpp"
#include "../drivers/keyboard.hpp"
#include "../apps/shell.hpp"
#include "../apps/term.hpp"
#include "../lang/script.hpp"
#include "../lx/lx.hpp"
#include "../lang/python.hpp"
#include "../syscall.hpp"
#include "../lib/string.h"
#include "files_tabbar.hpp"
#include "term_split.hpp"
#include "term_find.hpp"
#include "term_look.hpp"
#include "../ui/locale.hpp"
#include "../ui/dialogs.hpp"

namespace yvak::desk {
namespace {
int g_scriptSink = 0;
char g_scriptLine[256];
int g_scriptLen = 0;

}

// Клавиша для шелла и того, что он сейчас запустил: программа Linux, python с input(),
// скрипт YScript. Общая для окна Терминала и текстового режима.
void terminalKey(const KeyEvent& e) {
    using namespace keyboard;
    bool ctrl = e.mods & M_CTRL;
    if (shell::jobActive()) {
        if (e.key == K_ESC || (ctrl && e.key == 'c')) { shell::cancelJob(); return; }
        if (shell::remoteNotice()) return;
        // Программа Linux: строка набирается тут же, Enter отдаёт её в stdin, Ctrl+D - конец.
        if (int lp = lx::foreground()) {
            if (ctrl && e.key == 'd') { lx::closeInput(lp); return; }
            if (e.key == K_ENTER) {
                g_scriptLine[g_scriptLen++] = '\n';
                shell::feed("\n", 1);
                lx::writeInput(lp, g_scriptLine, g_scriptLen);
                g_scriptLen = 0;
            } else if (e.key == K_BACKSPACE) {
                if (g_scriptLen > 0) {
                    while (g_scriptLen > 0 && ((u8)g_scriptLine[g_scriptLen - 1] & 0xC0) == 0x80) --g_scriptLen;
                    if (g_scriptLen > 0) --g_scriptLen;
                    shell::feed("\b", 1);
                }
            } else if (e.cp >= ' ') {
                char b[4]; int n = utf8Encode(e.cp, b);
                if (g_scriptLen + n < (int)sizeof(g_scriptLine) - 2) {
                    for (int k = 0; k < n; ++k) g_scriptLine[g_scriptLen++] = b[k];
                    shell::feed(b, (u64)n);
                }
            }
            return;
        }
        // python в терминале ждёт input(): строка набирается тут же.
        if (python::waitingInput()) {
            if (e.key == K_ENTER) {
                g_scriptLine[g_scriptLen] = 0;
                shell::feed("\n", 1);
                python::provideInput(g_scriptLine);
                g_scriptLen = 0;
            } else if (e.key == K_BACKSPACE) {
                if (g_scriptLen > 0) {
                    while (g_scriptLen > 0 && ((u8)g_scriptLine[g_scriptLen - 1] & 0xC0) == 0x80) --g_scriptLen;
                    if (g_scriptLen > 0) --g_scriptLen;
                    shell::feed("\b", 1);
                }
            } else if (e.cp >= ' ') {
                char b[4]; int n = utf8Encode(e.cp, b);
                if (g_scriptLen + n < (int)sizeof(g_scriptLine) - 1) {
                    for (int k = 0; k < n; ++k) g_scriptLine[g_scriptLen++] = b[k];
                    shell::feed(b, (u64)n);
                }
            }
        }
        return;
    }

    if (lang::active() && g_scriptSink == 1) {
        if (e.key == K_ESC || (ctrl && e.key == 'c')) {
            lang::stop();
            shell::feed("\n^C - программа остановлена\n", 33);
            g_scriptSink = 0;
            shell::scriptFinished();
            return;
        }
        if (lang::waitingInput()) {
            if (e.key == K_ENTER) {
                g_scriptLine[g_scriptLen] = 0;
                shell::feed("\n", 1);
                lang::provideInput(g_scriptLine);
                g_scriptLen = 0;
            } else if (e.key == K_BACKSPACE) {
                if (g_scriptLen > 0) {
                    while (g_scriptLen > 0 && ((u8)g_scriptLine[g_scriptLen - 1] & 0xC0) == 0x80) --g_scriptLen;
                    if (g_scriptLen > 0) --g_scriptLen;
                    shell::feed("\b", 1);
                }
            } else if (e.cp >= ' ') {
                char b[4]; int n = utf8Encode(e.cp, b);
                if (g_scriptLen + n < (int)sizeof(g_scriptLine) - 1) {
                    for (int k = 0; k < n; ++k) g_scriptLine[g_scriptLen++] = b[k];
                    shell::feed(b, (u64)n);
                }
            }
        } else {
            lang::postEvent(1, (int)keyboard::legacyCode({ e.cp, e.key, e.mods, 1 }), 0);
        }
        return;
    }
    shell::onKey(e.cp, e.key, e.mods);
}

namespace {
// Снимок экрана неактивной панели: её сессия не загружена в оболочку, а пока
// панель неактивна, вывод в неё не идёт (переключаться во время команды нельзя).
struct Snap {
    term::Cell* cells = nullptr;
    int rows = 0, cols = 0;
    Snap() = default;
    Snap(const Snap&) = delete;
    Snap& operator=(const Snap&) = delete;
    ~Snap() { delete[] cells; }
    void reset(int r, int c) {
        if (r != rows || c != cols) { delete[] cells; cells = new term::Cell[(u64)r * c]; rows = r; cols = c; }
        for (int i = 0; i < r * c; ++i) cells[i] = { 0, 0 };
    }
};

// Вкладка Терминала: до четырёх панелей, у каждой своя сессия оболочки.
struct TabPanes {
    SplitTree tree;
    void* sess[SplitTree::MAX_PANES] = {};
    Snap snap[SplitTree::MAX_PANES];
    int focus = 0;
};

class Terminal : public Window {
public:
    const Face* f;
    int cw, ch;
    int scroll = 0;
    u64 seenVer = 0;
    bool blink = true;

    int selL0 = -1, selC0 = 0, selL1 = -1, selC1 = 0;
    bool selecting = false;
    int cols = 80;

    int fontSize = 14;
    u32 fontSeen = 0;
    const Face* fb = nullptr;

    // Вкладки как в Konsole. В FileTab.dir лежат панели вкладки (TabPanes).
    FileTabs tabs;
    TabBar bar;
    const TermLook* look = &termLook(termLookCurrent());
    enum Tool { TOOL_FIND = 1, TOOL_SPLIT, TOOL_LOOK };

    // Поиск по выводу: полоска в углу активной панели.
    struct Hit { int line, col; };
    static constexpr int MAX_HITS = 2000;
    bool finding = false;
    u32 query[64] = {};
    int qn = 0, nhits = 0, hit = 0;
    Hit hits[MAX_HITS];
    int findHot = 0;

    int firstVisLast = 0;                    // верхняя видимая строка на последнем кадре
    int linkL = -1, linkA = 0, linkB = 0;    // ссылка под курсором с зажатым Ctrl

    void* live = nullptr;                    // сессия, загруженная сейчас в оболочку
    SplitRect prect[SplitTree::MAX_PANES];   // где панели текущей вкладки
    bool snapsDirty = false;                 // окно поменяло размер: снимки пересобрать

    static constexpr int GAP = 6;

    void applyFont() {
        int fam = fontChosen("term.family", MONO);
        fontSeen = fontsChanged();
        f = font(fontSize, REGULAR, fam);
        fb = font(fontSize, BOLD, fam);
        cw = (advance64(f, 'M') + 32) >> 6;
        ch = lineHeight(f) + 2;
    }

    void zoom(int dir, bool resize = true) {
        if (resize) { fontSize = zoomFont(fontSize, dir, 14); setCfgInt("term.font", fontSize); }
        applyFont();
        snapsDirty = true;
        onResize();
        invalidate();
    }

    Terminal() : Window("Терминал", 1120, 660) {
        solidBg = true;
        Terminal* self = this;
        bar.custom = true;
        bar.label = [self](int i, char* b, int cap) { self->tabLabel(i, b, cap); };
        bar.icon = [self](int i) { return self->tabIcon(i); };
        fontSize = cfgInt("term.font", 14);
        applyFont();
        minW = 360; minH = 200;
        setTimer(500);
        // Первая вкладка забирает то, что уже есть в оболочке: историю и папку.
        TabPanes* tp = new TabPanes();
        tp->sess[0] = shell::newSession();
        shell::saveSession(tp->sess[0]);
        live = tp->sess[0];
        tabs.open(tp);
        onResize();
    }

    ~Terminal() override {
        // Окно закрылось: в оболочке остаётся то, что было загружено, сессии отпускаем.
        for (int i = 0; i < tabs.n; ++i) freeTab(tab(i));
    }

    TabPanes* tab(int i) const { return static_cast<TabPanes*>(tabs.tab[i].dir); }
    TabPanes* T() const { return tab(tabs.cur); }

    void freeTab(TabPanes* tp) {
        for (int k = 0; k < SplitTree::MAX_PANES; ++k)
            if (tp->sess[k]) { if (tp->sess[k] == live) live = nullptr; shell::freeSession(tp->sess[k]); }
        delete tp;
    }

    int tabsH() const { return FILE_TAB_H; }
    bool busy() const { return shell::jobActive() || (lang::active() && g_scriptSink == 1); }

    bool refuseBusy() {
        if (!busy()) return false;
        notify("Терминал", "Дождитесь конца команды или остановите её (Ctrl+C), потом переключайтесь.", "terminal", N_INFO);
        return true;
    }

    // --- панели ---

    void layoutPanes() {
        int t = tabsH();
        T()->tree.layout({ 4, 4 + t, clientW() - 8, clientH() - 8 - t }, GAP, prect);
    }
    Rect paneRect(int i) const { const SplitRect& r = prect[i]; return Rect(r.x, r.y, r.w, r.h); }
    Rect innerOf(Rect r) const { return Rect(r.x + 10, r.y + 6, r.w - 28, r.h - 12); }
    int colsFor(int i) const { return iclamp(innerOf(paneRect(i)).w / imax(1, cw), 20, term::MAX_COLS); }
    int rowsFor(int i) const { return imax(1, innerOf(paneRect(i)).h / imax(1, ch)); }
    bool split() const { return T()->tree.count() > 1; }

    void loadLive(void* s) {
        if (live == s) return;
        if (live) shell::saveSession(live);
        shell::loadSession(s);
        live = s;
    }

    // Последние rows экранных строк загруженной сессии шириной c, с приглашением и вводом.
    void buildRows(Snap& s, int rows, int c) {
        s.reset(rows, c);
        term::Cell inp[1400]; int caretIdx;
        int ni = inputCells(inp, 1400, caretIdx);
        int last = term::lineCount() - 1;
        int lastLen; const term::Cell* lc = term::line(last, lastLen);
        int tailCols = lastLen + ni;
        int tailRows = imax(1, (tailCols + c - 1) / c);
        int total = last + tailRows;
        int first = imax(0, total - rows);
        for (int vr = first; vr < total; ++vr) {
            term::Cell* out = s.cells + (u64)(vr - first) * c;
            if (vr < last) {
                int len; const term::Cell* cells = term::line(vr, len);
                for (int k = 0; k < len && k < c; ++k) out[k] = cells[k];
                continue;
            }
            int start = (vr - last) * c;
            for (int k = 0; k < c && start + k < tailCols; ++k) {
                int idx = start + k;
                out[k] = idx < lastLen ? lc[idx] : inp[idx - lastLen];
            }
        }
    }

    // Снимки неактивных панелей: по очереди загружаем их сессии в оболочку при их
    // ширине, снимаем экран и возвращаем активную. Во время команды нельзя.
    void refreshSnaps() {
        if (busy()) { snapsDirty = true; return; }
        snapsDirty = false;
        TabPanes* tp = T();
        if (tp->tree.count() > 1) {
            for (int i = 0; i < SplitTree::MAX_PANES; ++i) {
                if (!tp->tree.has(i) || i == tp->focus) continue;
                loadLive(tp->sess[i]);
                term::resize(colsFor(i));
                shell::render();
                buildRows(tp->snap[i], rowsFor(i), colsFor(i));
            }
        }
        loadLive(tp->sess[tp->focus]);
        cols = colsFor(tp->focus);
        term::resize(cols);
        shell::render();
    }

    // Показать текущую вкладку и её активную панель.
    void activate() {
        layoutPanes();
        scroll = 0; selL0 = -1; linkL = -1;
        refreshSnaps();
        if (finding) search(true);
        invalidate();
    }

    void focusPane(int i) {
        TabPanes* tp = T();
        if (i == tp->focus || !tp->tree.has(i) || refuseBusy()) return;
        tp->focus = i;
        activate();
    }

    void splitPane(bool vert) {
        if (refuseBusy()) return;
        TabPanes* tp = T();
        void* s = shell::newSession(true);
        if (!s) return;
        int np = tp->tree.split(tp->focus, vert);
        if (np < 0) {
            shell::freeSession(s);
            notify("Терминал", "Больше четырёх панелей во вкладке не помещается.", "terminal", N_INFO);
            return;
        }
        tp->sess[np] = s;
        tp->focus = np;
        activate();
    }

    void closePane() {
        TabPanes* tp = T();
        if (tp->tree.count() == 1) { closeTab(tabs.cur); return; }
        if (refuseBusy()) return;
        int gone = tp->focus;
        void* gs = tp->sess[gone];
        if (live == gs) live = nullptr;
        tp->focus = tp->tree.close(gone);
        tp->sess[gone] = nullptr;
        tp->snap[gone].reset(0, 0);
        shell::freeSession(gs);
        activate();
    }

    void focusDir(int dx, int dy) {
        layoutPanes();
        int n = T()->tree.neighbour(T()->focus, dx, dy, prect);
        if (n >= 0) focusPane(n);
    }

    // --- вкладки ---

    void switchTab(int i) {
        if (i < 0 || i >= tabs.n || i == tabs.cur || refuseBusy()) return;
        tabs.cur = i;
        activate();
    }
    void newTab() {
        if (refuseBusy()) return;
        if (tabs.n >= FileTabs::MAX) { notify("Терминал", "Больше двенадцати вкладок не помещается.", "terminal", N_INFO); return; }
        TabPanes* tp = new TabPanes();
        tp->sess[0] = shell::newSession(true);
        if (!tp->sess[0]) { delete tp; return; }
        tabs.open(tp);
        activate();
    }
    void closeTab(int i) {
        if (i < 0 || i >= tabs.n) return;
        if (tabs.n == 1) { destroy(); return; }
        if (i == tabs.cur && refuseBusy()) return;
        TabPanes* tp = tab(i);
        tabs.close(i);
        freeTab(tp);
        activate();
    }
    void tabLabel(int i, char* out, int cap) {
        const FileTab& t = tabs.tab[i];
        TabPanes* tp = tab(i);
        void* s = tp->sess[tp->focus];
        const char* nm = t.name[0] ? t.name : shell::sessionDirName(s == live ? nullptr : s);
        int k = 0;
        for (; nm[k] && k < cap - 1; ++k) out[k] = nm[k];
        out[k] = 0;
    }
    const char* tabIcon(int i) const {
        TabPanes* tp = tab(i);
        if (tp->tree.count() > 1) return "columns-2";
        void* s = tp->sess[tp->focus];
        char p[256]; shell::sessionPath(s == live ? nullptr : s, p, sizeof p);
        if (!strcmp(p, shell::userHome())) return "house";
        return !strcmp(p, "/") ? "hard-drive" : "terminal";
    }
    void closeOthers(int keep) {
        if (refuseBusy()) return;
        for (int k = tabs.n - 1; k >= 0; --k) {
            if (k == keep || tabs.tab[k].pinned) continue;
            TabPanes* tp = tab(k);
            tabs.close(k);
            freeTab(tp);
            if (k < keep) --keep;
        }
        tabs.cur = iclamp(keep, 0, tabs.n - 1);
        activate();
    }
    void openHere() {
        char p[256]; shell::sessionPath(nullptr, p, sizeof p);
        launchFiles(p);
    }
    void tabMenu(int i, int x, int y) {
        const FileTab& t = tabs.tab[i];
        MenuItem mi[] = {
            { "Новая вкладка", "plus", "Ctrl+Shift+T", 1, false, false },
            { "Переименовать вкладку", "pencil", nullptr, 2, false, false },
            { t.pinned ? "Открепить вкладку" : "Закрепить вкладку", t.pinned ? "pin-off" : "pin", nullptr, 4, false, false },
            { "Цветная метка", "palette", nullptr, 5, false, false },
            { nullptr, nullptr, nullptr, 0, false, false },
            { "Закрыть другие вкладки", "x", nullptr, 6, tabs.n <= 1, false },
            { "Закрыть вкладку", "x", "Ctrl+Shift+W", 3, false, false },
        };
        Terminal* self = this;
        Point sp = toScreen(x, y);
        showMenu(this, sp.x, sp.y, mi, 7, [self, i](int id) {
            if (i >= self->tabs.n) return;
            if (id == 1) self->newTab();
            else if (id == 3) self->closeTab(i);
            else if (id == 4) { self->tabs.pin(i, !self->tabs.tab[i].pinned); self->invalidate(); }
            else if (id == 5) { int& c = self->tabs.tab[i].tint; c = (c + 1) % TAB_TINTS; self->invalidate(); }
            else if (id == 6) self->closeOthers(i);
            else if (id == 2) {
                char cur[48]; self->tabLabel(i, cur, sizeof cur);
                inputBox(self, "Вкладка", "Имя вкладки (пустое - имя папки)", cur, [self, i](const char* v) {
                    if (i >= self->tabs.n) return;
                    int k = 0;
                    for (; v[k] && k < (int)sizeof(self->tabs.tab[i].name) - 1; ++k) self->tabs.tab[i].name[k] = v[k];
                    self->tabs.tab[i].name[k] = 0;
                    self->invalidate();
                });
            }
        });
    }

    Rect strip() const { return Rect(0, 0, clientW(), FILE_TAB_H); }

    bool tabMouse(const MouseEvent& e) {
        TabEvent ev = bar.mouse(e, strip(), tabs);
        if (ev.act == TAB_NONE) return false;
        invalidate(strip());
        if (ev.act == TAB_SWITCH) switchTab(ev.tab);
        else if (ev.act == TAB_CLOSE) closeTab(ev.tab);
        else if (ev.act == TAB_NEW) newTab();
        else if (ev.act == TAB_MENU) tabMenu(ev.tab, e.x, e.y);
        else if (ev.act == TAB_TOOL) tool(ev.tab, e.x);
        if (bar.moving() && !dead) setTimer(FRAME_MS);
        return true;
    }
    static constexpr int FRAME_MS = 16, BLINK_MS = 500, SPIN_MS = 60;

    void tool(int id, int x) {
        if (id == TOOL_FIND) { if (finding) closeFind(); else openFind(); }
        else if (id == TOOL_SPLIT) splitPane(true);
        else if (id == TOOL_LOOK) lookMenu(x, FILE_TAB_H);
    }

    // Схема цветов, курсор и кегль в одном меню: настройка видна сразу на окне.
    void lookMenu(int x, int y) {
        MenuItem mi[20]; int k = 0;
        int cur = termLookCurrent(), tc = cfgInt("term.cursor", TCUR_BLOCK);
        for (int i = 0; i < termLookCount(); ++i) mi[k++] = { termLook(i).name, "palette", nullptr, 100 + i, false, i == cur };
        mi[k++] = { nullptr, nullptr, nullptr, 0, false, false };
        mi[k++] = { "Курсор прямоугольником", nullptr, nullptr, 200, false, tc == TCUR_BLOCK };
        mi[k++] = { "Курсор чертой", nullptr, nullptr, 201, false, tc == TCUR_BAR };
        mi[k++] = { "Курсор подчёркиванием", nullptr, nullptr, 202, false, tc == TCUR_LINE };
        mi[k++] = { nullptr, nullptr, nullptr, 0, false, false };
        mi[k++] = { "Крупнее", "plus", "Ctrl +", 300, false, false };
        mi[k++] = { "Мельче", "minus", "Ctrl -", 301, false, false };
        mi[k++] = { "Шрифт…", "type", nullptr, 302, false, false };
        Terminal* self = this;
        Point sp = toScreen(x, y);
        showMenu(this, sp.x, sp.y, mi, k, [self, x, y](int id) {
            if (id == 302) { self->fontMenu(x, y); return; }
            if (id >= 300) { self->zoom(id == 300 ? 1 : -1); return; }
            if (id >= 200) setCfgInt("term.cursor", id - 200);
            else { setCfgInt("term.look", id - 100); self->look = &termLook(id - 100); }
            self->invalidate();
        });
    }

    void fontMenu(int x, int y) {
        MenuItem mi[MAX_FONT_MENU];
        int k = fontMenuItems(mi, MAX_FONT_MENU, 100, fontChosen("term.family", MONO), true);
        Terminal* self = this;
        Point sp = toScreen(x, y);
        showMenu(this, sp.x, sp.y, mi, k, [self](int id) { fontChoose("term.family", fontFromMenu(id, 100)); self->zoom(0, false); });
    }

    // --- поиск ---

    static u32 cellCp(const term::Cell* c, int i) { return c[i].cp ? c[i].cp : ' '; }

    // toLast: встать на самое свежее совпадение, иначе остаться рядом с текущим.
    void search(bool toLast) {
        nhits = 0;
        for (int l = 0; qn && l < term::lineCount() && nhits < MAX_HITS; ++l) {
            int len = 0; const term::Cell* c = term::line(l, len);
            auto at = [&](int i) { return cellCp(c, i); };
            for (int k = termfind::match(at, len, query, qn, 0); k >= 0 && nhits < MAX_HITS; k = termfind::match(at, len, query, qn, k + qn))
                hits[nhits++] = { l, k };
        }
        hit = toLast ? nhits - 1 : iclamp(hit, 0, imax(0, nhits - 1));
        if (toLast) showHit();
        invalidate();
    }
    void showHit() {
        if (hit < 0 || hit >= nhits) return;
        int rows = imax(1, textArea().h / ch), total = term::lineCount();
        int top = imax(0, total - rows - scroll);
        if (hits[hit].line < top + 2 || hits[hit].line >= top + rows - 1)
            scroll = iclamp(total - rows - (hits[hit].line - rows / 2), 0, imax(0, total - rows));
    }
    void step(int d) { if (nhits) { hit = (hit + d + nhits) % nhits; showHit(); } invalidate(); }
    void openFind() {
        finding = true;
        // Выделено слово - ищем его.
        if (selL0 >= 0 && selL0 == selL1 && selC0 != selC1) {
            int len = 0; const term::Cell* c = term::line(selL0, len);
            int a = imin(selC0, selC1), b = imin(imax(selC0, selC1), len);
            qn = 0;
            for (int i = a; i < b && qn < 63; ++i) query[qn++] = cellCp(c, i);
        }
        search(true);
    }
    void closeFind() { finding = false; nhits = 0; findHot = 0; scroll = 0; invalidate(); }

    Rect findR() const {
        Rect pr = paneRect(T()->focus);
        int w = imin(380, pr.w - 24);
        return Rect(pr.right() - w - 16, pr.y + 8, w, 40);
    }
    // 1 выше, 2 ниже, 3 закрыть
    Rect findBtn(int k) const { Rect r = findR(); return Rect(r.right() - 6 - (4 - k) * 32, r.y + 5, 30, 30); }

    bool findMouse(const MouseEvent& e) {
        if (!finding) return false;
        bool in = findR().contains(e.x, e.y);
        int hot = 0;
        if (in) for (int k = 1; k <= 3; ++k) if (findBtn(k).contains(e.x, e.y)) hot = k;
        if (hot != findHot) { findHot = hot; invalidate(findR()); }
        if (!in || selecting) return false;
        if (e.type == MOUSE_DOWN && e.button == BTN_LEFT) { if (hot == 3) closeFind(); else if (hot) step(hot == 1 ? -1 : 1); }
        return e.type != MOUSE_WHEEL;
    }
    bool findKey(const KeyEvent& e) {
        using namespace keyboard;
        if (e.key == K_ESC) { closeFind(); return true; }
        if (e.key == K_ENTER || e.key == K_UP || e.key == K_DOWN) { step(e.key == K_DOWN || (e.key == K_ENTER && (e.mods & M_SHIFT)) ? 1 : -1); return true; }
        if (e.mods & (M_CTRL | M_ALT)) return false;
        if (e.key == K_BACKSPACE) { if (qn) --qn; search(true); return true; }
        if (e.cp >= ' ' && e.cp != 0x7F && qn < 63) { query[qn++] = e.cp; search(true); return true; }
        return false;
    }
    void paintFind(Painter& p) {
        if (!finding) return;
        Rect r = findR();
        Color bg = rgb(look->bg), fg = rgb(look->fg);
        p.shadow(r, 10, 14, rgba(0x000000, 110), 4);
        p.fillRound(r, 10, mix(bg, fg, 30));
        p.strokeRound(r, 10, 1, withAlpha(accent(), 170));
        p.icon("search", 16, r.x + 12, r.y + 12, withAlpha(fg, 170));
        char q[260]; int k = 0;
        for (int i = 0; i < qn; ++i) k += utf8Encode(query[i], q + k);
        q[k] = 0;
        char num[40]; int m = 0;
        auto put = [&](const char* s) { while (*s && m < 38) num[m++] = *s++; num[m] = 0; };
        auto putN = [&](int v) { char t[12]; int c = 0; do { t[c++] = (char)('0' + v % 10); v /= 10; } while (v); while (c && m < 38) num[m++] = t[--c]; num[m] = 0; };
        num[0] = 0;
        if (nhits) { putN(hit + 1); put(ui::locale::english ? " of " : " из "); putN(nhits); if (nhits == MAX_HITS) put("+"); }
        else if (qn) put(ui::locale::tr("не найдено"));
        const Fonts& F = fonts();
        int nw = num[0] ? textWidth(F.small, num) + 10 : 0;
        Rect tx(r.x + 38, r.y, findBtn(1).x - r.x - 44 - nw, r.h);
        if (qn) {
            Painter::State st = p.save();
            p.clipRect(tx);
            int w = textWidth(F.body, q), x = tx.x - imax(0, w - tx.w + 6);
            p.text(x, r.y + (r.h - lineHeight(F.body)) / 2, q, F.body, fg);
            if (blink) p.fill(Rect(x + w + 1, r.y + 11, 2, 18), accent());
            p.restore(st);
        } else p.textIn(tx, "Найти в выводе", F.body, withAlpha(fg, 130));
        p.textIn(Rect(tx.right(), r.y, nw, r.h), num, F.small, nhits || !qn ? withAlpha(fg, 170) : rgb(look->error), AL_RIGHT | AL_VCENTER);
        static const char* IC[] = { "chevron-up", "chevron-down", "x" };
        for (int b = 1; b <= 3; ++b) {
            if (findHot == b) p.fillRound(findBtn(b), 7, withAlpha(fg, 34));
            p.iconCentered(IC[b - 1], 16, findBtn(b), withAlpha(fg, findHot == b ? 255 : 180));
        }
    }

    Color accent() const { return look->accent ? rgb(look->accent) : accentColor(themeAccent()); }

    Color background() const override { return rgb(look->bg); }

    Rect textArea() const { return innerOf(paneRect(T()->focus)); }

    void onResize() override {
        layoutPanes();
        int c = colsFor(T()->focus);
        if (c != cols) {
            cols = c;
            term::resize(c);
        }
        if (split()) snapsDirty = true;
        invalidate();
    }

    Color attrColor(u8 a) const {
        switch (a) {
            case term::C_ACCENT: return accent();
            case term::C_DIM: return rgb(look->dim);
            case term::C_ERROR: return rgb(look->error);
            case term::C_OK: return rgb(look->ok);
            case term::C_WARN: return rgb(look->warn);
            case term::C_INFO: return rgb(look->info);
            case term::C_BOLD: return rgb(look->bold);
            case term::C_RED: return rgb(look->red);      // цвета знака, под фон схемы
            case term::C_BLUE: return rgb(look->blue);
            default: return rgb(look->fg);
        }
    }

    int inputCells(term::Cell* out, int cap, int& caretIdx) {
        caretIdx = -1;
        if (!shell::inputActive() && !(lang::active() && lang::waitingInput())) return 0;
        int n = 0;
        if (shell::inputActive()) {
            const char* pr = shell::prompt();
            for (int i = 0; pr[i] && n < cap;) { u32 cp; i += utf8Decode(pr + i, -1, cp); out[n++] = { cp, term::C_ACCENT }; }
            char in[1100]; shell::input(in, sizeof(in));
            int caret = shell::inputCaret(), k = 0;
            for (int i = 0; in[i] && n < cap; ++k) {
                if (k == caret) caretIdx = n;
                u32 cp; i += utf8Decode(in + i, -1, cp); out[n++] = { cp, 0 };
            }
            if (caretIdx < 0) caretIdx = n;
        } else caretIdx = 0;
        return n;
    }

    // Строка клеток: пробелы и метки картинок пропускаем.
    void drawRow(Painter& p, int x, int y, const term::Cell* cells, int len) {
        char buf[8];
        for (int c = 0; c < len; ++c) {
            u32 cp = cells[c].cp;
            if (!cp || cp == ' ' || cp == term::IMAGE_BRAND) continue;
            int n = utf8Encode(cp, buf);
            u8 a = cells[c].attr;
            p.text(x + c * cw, y + 1, buf, (a == term::C_ACCENT || a == term::C_BOLD) ? fb : f, attrColor(a), n);
        }
    }

    void onThemeChanged() override { look = &termLook(termLookCurrent()); }

    void paint(Painter& p) override {
        layoutPanes();
        look = &termLook(termLookCurrent());
        TabPanes* tp = T();
        bool many = split();
        for (int i = 0; i < SplitTree::MAX_PANES; ++i) {
            if (!tp->tree.has(i)) continue;
            Rect pr = paneRect(i);
            if (i == tp->focus) paintActive(p, pr);
            else paintSnap(p, pr, tp->snap[i]);
            // Рамка видна только когда панелей несколько: у активной цветом акцента.
            if (many) p.strokeRound(pr, 6, i == tp->focus ? 2 : 1, i == tp->focus ? accent() : withAlpha(rgb(look->fg), 40));
        }
        paintFind(p);
        paintTabs(p);
    }

    void paintSnap(Painter& p, Rect pr, const Snap& s) {
        Rect ta = innerOf(pr);
        Painter::State st = p.save();
        p.clipRect(pr);
        p.setAlpha(170);   // неактивная панель чуть тусклее
        int rows = imin(s.rows, imax(1, ta.h / ch));
        for (int r = 0; r < rows; ++r) {
            int sr = s.rows - rows + r;
            drawRow(p, ta.x, ta.y + r * ch, s.cells + (u64)sr * s.cols, s.cols);
        }
        p.restore(st);
    }

    void paintActive(Painter& p, Rect pr) {
        Rect ta = innerOf(pr);
        int rows = imax(1, ta.h / ch);

        term::Cell inp[1400]; int caretIdx;
        int ni = inputCells(inp, 1400, caretIdx);
        int last = term::lineCount() - 1;
        int lastLen; term::line(last, lastLen);
        int tailCols = lastLen + ni;
        int tailRows = imax(1, (tailCols + cols - 1) / cols);
        if (tailCols > 0 && tailCols % cols == 0 && caretIdx == ni) ++tailRows;
        int total = last + tailRows;
        int maxScroll = imax(0, total - rows);
        scroll = iclamp(scroll, 0, maxScroll);
        int firstVis = imax(0, total - rows - scroll);
        firstVisLast = firstVis;
        Painter::State st = p.save();
        p.clipRect(pr);
        int scLen = 0;
        for (int vr = firstVis; vr < firstVis + rows && vr < total; ++vr) {
            int y = ta.y + (vr - firstVis) * ch;
            const term::Cell* cells = nullptr; int len = 0;
            term::Cell tmp[term::MAX_COLS];
            if (vr < last) cells = term::line(vr, len);
            else {
                int part = vr - last;
                int start = part * cols;
                const term::Cell* lcs = term::line(last, scLen);
                for (int c = start; c < start + cols && c < tailCols; ++c) tmp[len++] = c < scLen ? lcs[c] : inp[c - scLen];
                cells = tmp;

                int cpos = scLen + (caretIdx < 0 ? ni : caretIdx);
                if (cpos >= start && cpos < start + cols + (part == tailRows - 1 ? 1 : 0))
                    paintCaret(p, ta.x + (cpos - start) * cw, y);
            }

            if (selL0 >= 0) {
                int a0 = selL0, c0 = selC0, a1 = selL1, c1 = selC1;
                if (a1 < a0 || (a1 == a0 && c1 < c0)) { int t = a0; a0 = a1; a1 = t; t = c0; c0 = c1; c1 = t; }
                if (vr >= a0 && vr <= a1) {
                    int x0 = vr == a0 ? c0 : 0, x1 = vr == a1 ? c1 : cols;
                    if (x1 > x0) p.fill(Rect(ta.x + x0 * cw, y, (x1 - x0) * cw, ch), withAlpha(rgb(look->fg), 60));
                }
            }
            if (finding) paintHits(p, vr, ta.x, y);
            drawRow(p, ta.x, y, cells, len);
            if (vr == linkL) p.fill(Rect(ta.x + linkA * cw, y + ch - 2, (linkB - linkA) * cw, 1), rgb(look->info));
        }
        // Картинки в выводе: метка в левом верхнем углу, картинка на IMAGE_ROWS строк.
        // Метку ищем и чуть выше экрана, чтобы прокрученная наполовину картинка не пропадала.
        for (int vr = imax(0, firstVis - term::IMAGE_ROWS); vr < firstVis + rows && vr < last; ++vr) {
            int len = 0; const term::Cell* cells = term::line(vr, len);
            for (int c = 0; c < len; ++c) {
                if (cells[c].cp != term::IMAGE_BRAND) continue;
                int y = ta.y + (vr - firstVis) * ch;
                // Плашка цвета фирменной бумаги: тёмно-синий знака на чёрном фоне терминала не виден.
                Rect plate(ta.x + c * cw, y + ch / 4, term::IMAGE_COLS * cw - cw, term::IMAGE_ROWS * ch - ch / 2);
                p.fillRound(plate, 12, rgb(0xF3EDE0));
                drawBrand(p, Rect(plate.x + cw, plate.y + ch / 2, plate.w - 2 * cw, plate.h - ch), BRAND_INC);
            }
        }

        if (maxScroll > 0) {
            int trackH = pr.h - 16;
            int th = imax(30, trackH * rows / imax(1, total));
            int ty = pr.y + 8 + (trackH - th) * (maxScroll - scroll) / imax(1, maxScroll);
            p.fillRound(Rect(pr.right() - 10, ty, 5, th), 2.5f, withAlpha(rgb(look->fg), 110));
        }
        p.restore(st);
    }

    void paintCaret(Painter& p, int x, int y) {
        Color c = accent();
        // Окно не в фокусе: курсор остаётся рамкой, чтобы место ввода не терялось.
        if (!focused() || finding) { p.strokeRound(Rect(x, y + 1, cw, ch - 2), 1, 1, withAlpha(c, 170)); return; }
        if (!blink) return;
        int kind = cfgInt("term.cursor", TCUR_BLOCK);
        if (kind == TCUR_BAR) p.fill(Rect(x, y + 1, 2, ch - 2), c);
        else if (kind == TCUR_LINE) p.fill(Rect(x, y + ch - 3, cw, 2), c);
        else p.fill(Rect(x, y + 1, cw, ch - 2), withAlpha(c, 200));
    }

    void paintHits(Painter& p, int line, int x, int y) {
        int a = 0, b = nhits;
        while (a < b) { int m = (a + b) / 2; if (hits[m].line < line) a = m + 1; else b = m; }
        for (; a < nhits && hits[a].line == line; ++a) {
            Rect r(x + hits[a].col * cw - 1, y, qn * cw + 2, ch);
            p.fillRound(r, 3, withAlpha(rgb(look->warn), a == hit ? 150 : 60));
            if (a == hit) p.strokeRound(r, 3, 1, rgb(look->warn));
        }
    }

    void paintTabs(Painter& p) {
        bar.back = rgb(look->bg); bar.front = rgb(look->fg); bar.mark = accent();
        bar.busy = busy();
        bar.ntools = clientW() >= 480 ? 3 : 0;
        bar.tools[0] = { "search", TOOL_FIND, finding };
        bar.tools[1] = { "columns-2", TOOL_SPLIT, false };
        bar.tools[2] = { "palette", TOOL_LOOK, false };
        bar.paint(p, strip(), tabs);
    }

    void cellAt(int x, int y, int& line, int& col) {
        Rect ta = textArea();
        int rows = imax(1, ta.h / ch);
        line = firstVisLast + iclamp((y - ta.y) / ch, 0, rows - 1);
        col = iclamp((x - ta.x + cw / 2) / cw, 0, cols);
    }

    void copySelection() {
        if (selL0 < 0) return;
        int a0 = selL0, c0 = selC0, a1 = selL1, c1 = selC1;
        if (a1 < a0 || (a1 == a0 && c1 < c0)) { int t = a0; a0 = a1; a1 = t; t = c0; c0 = c1; c1 = t; }
        char* out = (char*)allocBytes(64 * 1024);
        if (!out) return;
        int k = 0;
        for (int l = a0; l <= a1 && k < 60000; ++l) {
            int len; const term::Cell* c = term::line(l, len);
            int x0 = l == a0 ? c0 : 0, x1 = l == a1 ? imin(c1, len) : len;
            for (int i = x0; i < x1 && i < len; ++i) k += utf8Encode(c[i].cp, out + k);
            if (l != a1) out[k++] = '\n';
        }
        clipboard::set(out, k);
        freeBytes(out);
    }

    void pasteText(const char* s, int n) {
        for (int i = 0; i < n;) {
            u32 cp; i += utf8Decode(s + i, n - i, cp);
            if (cp == '\r') continue;
            if (cp == '\n') { if (i < n) shell::onKey(' ', 0, 0); continue; }
            KeyEvent e{ cp, 0, 0, true };
            onKey(e);
        }
    }

    void onPaste() override { pasteText(clipboard::get(), clipboard::length()); invalidate(); }

    int paneAt(int x, int y) const {
        for (int i = 0; i < SplitTree::MAX_PANES; ++i)
            if (T()->tree.has(i) && paneRect(i).contains(x, y)) return i;
        return -1;
    }

    // Что под курсором: слово или адрес в строке вывода.
    bool wordAt(int x, int y, int& line, int& a, int& b, bool url) {
        Rect ta = textArea();
        if (!ta.contains(x, y)) return false;
        line = firstVisLast + (y - ta.y) / ch;
        if (line >= term::lineCount()) return false;
        int len = 0; const term::Cell* c = term::line(line, len);
        auto at = [&](int i) { return cellCp(c, i); };
        int col = (x - ta.x) / cw;
        return url ? termfind::link(at, len, col, a, b) : termfind::word(at, len, col, a, b);
    }
    bool openLinkAt(int x, int y) {
        int l, a, b;
        if (!wordAt(x, y, l, a, b, true)) return false;
        int len = 0; const term::Cell* c = term::line(l, len);
        char url[600]; int k = 0;
        for (int i = a; i < b && k < 590; ++i) k += utf8Encode(c[i].cp, url + k);
        url[k] = 0;
        if (launchBrowser) launchBrowser(url);
        return true;
    }
    void hoverLink(const MouseEvent& e) {
        int l = -1, a = 0, b = 0;
        if (e.type != MOUSE_MOVE || !(keyboard::mods() & keyboard::M_CTRL) || !wordAt(e.x, e.y, l, a, b, true)) l = -1;
        if (l == linkL && a == linkA) return;
        linkL = l; linkA = a; linkB = b;
        invalidate();
    }

    void onMouse(const MouseEvent& e) override {
        if (tabMouse(e) || dead) return;
        if (findMouse(e)) return;
        if (e.type == MOUSE_MOVE || e.type == MOUSE_LEAVE) hoverLink(e);
        // Щелчок в другую панель только переводит туда фокус.
        if (e.type == MOUSE_DOWN && split()) {
            int pi = paneAt(e.x, e.y);
            if (pi >= 0 && pi != T()->focus) { focusPane(pi); return; }
        }
        if (e.type == MOUSE_WHEEL && (keyboard::mods() & keyboard::M_CTRL)) { zoom(e.wheel > 0 ? 1 : -1); return; }
        if (e.type == MOUSE_WHEEL) { scroll += e.wheel * 3; if (scroll < 0) scroll = 0; invalidate(); return; }
        if (e.type == MOUSE_DOWN && e.button == BTN_MIDDLE) { pasteText(clipboard::get(), clipboard::length()); invalidate(); return; }
        if (e.type == MOUSE_DOWN && e.button == BTN_LEFT && (keyboard::mods() & keyboard::M_CTRL) && openLinkAt(e.x, e.y)) return;
        if (e.type == MOUSE_DOWN && e.button == BTN_LEFT && e.clicks >= 2) {
            // Два щелчка берут слово или путь, три - всю строку.
            int l, a, b;
            if (wordAt(e.x, e.y, l, a, b, false)) {
                if (e.clicks >= 3) { a = 0; term::line(l, b); }
                selL0 = selL1 = l; selC0 = a; selC1 = b;
                copySelection();
                invalidate();
            }
            return;
        }
        if (e.type == MOUSE_DOWN && e.button == BTN_LEFT) {
            cellAt(e.x, e.y, selL0, selC0); selL1 = selL0; selC1 = selC0; selecting = true; invalidate();
        } else if (e.type == MOUSE_MOVE && selecting) {
            cellAt(e.x, e.y, selL1, selC1); invalidate();
        } else if (e.type == MOUSE_UP && e.button == BTN_LEFT && selecting) {
            selecting = false;
            if (selL0 == selL1 && selC0 == selC1) { selL0 = -1; invalidate(); }
            else copySelection();
        } else if (e.type == MOUSE_DOWN && e.button == BTN_RIGHT) {
            Point sp = toScreen(e.x, e.y);
            int ll, la, lb;
            bool link = wordAt(e.x, e.y, ll, la, lb, true);
            MenuItem mi[] = {
                { "Копировать", "copy", "Ctrl+Shift+C", 1, selL0 < 0, false },
                { "Вставить", "clipboard-paste", "Ctrl+Shift+V", 2, clipboard::empty(), false },
                { "Выделить всё", nullptr, "Ctrl+Shift+A", 8, false, false },
                { "Найти", "search", "Ctrl+Shift+F", 9, false, false },
                { "Открыть ссылку", "external-link", nullptr, 10, !link, false },
                { nullptr, nullptr, nullptr, 0, false, false },
                { "Разделить вертикально", "columns-2", "Ctrl+Shift+E", 5, false, false },
                { "Разделить горизонтально", "layout-grid", "Ctrl+Shift+O", 6, false, false },
                { "Закрыть панель", "x", "Ctrl+Shift+W", 7, !split(), false },
                { nullptr, nullptr, nullptr, 0, false, false },
                { "Очистить экран", "trash-2", "Ctrl+L", 3, false, false },
                { "Новая вкладка", "plus", "Ctrl+Shift+T", 4, false, false },
                { "Эта папка в Файлах", "folder-open", nullptr, 11, false, false },
            };
            Terminal* self = this;
            int mx = e.x, my = e.y;
            showMenu(this, sp.x, sp.y, mi, sizeof(mi) / sizeof(mi[0]), [self, mx, my](int id) {
                if (id == 8) { self->selectAll(); return; }
                if (id == 9) { self->openFind(); return; }
                if (id == 10) { self->openLinkAt(mx, my); return; }
                if (id == 11) { self->openHere(); return; }
                if (id == 4) { self->newTab(); return; }
                if (id == 5) { self->splitPane(true); return; }
                if (id == 6) { self->splitPane(false); return; }
                if (id == 7) { self->closePane(); return; }
                if (id == 1) self->copySelection();
                else if (id == 2) self->pasteText(clipboard::get(), clipboard::length());
                else if (id == 3) { shell::onKey(0, 'l', 2); self->invalidate(); }
            });
        }
    }

    void selectAll() {
        selL0 = 0; selC0 = 0; selL1 = term::lineCount() - 1;
        term::line(selL1, selC1);
        copySelection();
        invalidate();
    }

    int cursorAt(int x, int y) override {
        if (y < tabsH() || (finding && findR().contains(x, y))) return CUR_ARROW;
        return linkL >= 0 ? CUR_HAND : CUR_TEXT;
    }

    int onDragOver(int, int, const DragData& d) override { return d.count && shell::inputActive() ? DROP_OPEN : DROP_NONE; }
    void onDrop(int, int, const DragData& d, int) override {
        for (int k = 0; k < d.count; ++k) {
            const char* p = d.paths[k];
            bool q = false; for (const char* c = p; *c; ++c) if (*c == ' ' || *c == '\'' || *c == '(' || *c == ')') q = true;
            if (q) shell::onKey('\'', 0, 0);
            for (const char* c = p; *c;) { u32 cp; c += utf8Decode(c, -1, cp); shell::onKey(cp, 0, 0); }
            if (q) shell::onKey('\'', 0, 0);
            shell::onKey(' ', 0, 0);
        }
        requestFocus();
        invalidate();
    }

    bool onKey(const KeyEvent& e) override {
        if (!e.down) return false;
        using namespace keyboard;
        bool ctrl = e.mods & M_CTRL, shift = e.mods & M_SHIFT, alt = e.mods & M_ALT;
        if (ctrl && shift && e.key == 'c') { copySelection(); return true; }
        if (ctrl && shift && e.key == 'f') { if (finding) closeFind(); else openFind(); return true; }
        if (ctrl && shift && e.key == 'a') { selectAll(); return true; }
        if (finding && findKey(e)) return true;
        if (alt && !ctrl && e.key >= '1' && e.key <= '9') { switchTab(e.key == '9' ? tabs.n - 1 : e.key - '1'); return true; }
        if (ctrl && shift && (e.key == K_PGUP || e.key == K_PGDN)) { tabs.move(tabs.cur, tabs.cur + (e.key == K_PGUP ? -1 : 1)); invalidate(); return true; }
        if (ctrl && shift && e.key == 't') { newTab(); return true; }
        if (ctrl && shift && e.key == 'w') { closePane(); return true; }
        if (ctrl && shift && e.key == 'e') { splitPane(true); return true; }
        if (ctrl && shift && e.key == 'o') { splitPane(false); return true; }
        if (alt && !ctrl && split() && (e.key == K_LEFT || e.key == K_RIGHT || e.key == K_UP || e.key == K_DOWN)) {
            focusDir(e.key == K_LEFT ? -1 : e.key == K_RIGHT ? 1 : 0, e.key == K_UP ? -1 : e.key == K_DOWN ? 1 : 0);
            return true;
        }
        if (ctrl && (e.key == K_PGUP || e.key == K_PGDN)) { if (tabs.n > 1 && !refuseBusy()) { tabs.next(e.key == K_PGUP ? -1 : 1); activate(); } return true; }
        if (ctrl && (e.key == '=' || e.key == '+')) { zoom(1); return true; }
        if (ctrl && e.key == '-') { zoom(-1); return true; }
        if (ctrl && e.key == '0') { zoom(0); return true; }
        if (ctrl && shift && e.key == 'v') { pasteText(clipboard::get(), clipboard::length()); return true; }
        if (shift && (e.key == K_PGUP || e.key == K_PGDN)) {
            int rows = imax(1, textArea().h / ch);
            scroll += e.key == K_PGUP ? rows - 1 : -(rows - 1);
            if (scroll < 0) scroll = 0;
            invalidate();
            return true;
        }
        selL0 = -1;
        scroll = 0;
        blink = true;

        terminalKey(e);
        invalidate();
        return true;
    }

    void onTimer() override {
        if (fontSeen != fontsChanged()) zoom(0, false);
        if (bar.tick(strip(), tabs)) { invalidate(strip()); setTimer(FRAME_MS); return; }
        bool work = busy();
        setTimer(work ? SPIN_MS : BLINK_MS);
        // Пока идёт команда, каждый короткий тик крутит только значок вкладки.
        u64 now = wm::nowMs();
        if (work && now - lastBlink < (u64)BLINK_MS) { invalidate(strip()); return; }
        lastBlink = now;
        blink = !blink;
        if (snapsDirty && !work) refreshSnaps();
        invalidate();
    }

    u64 lastBlink = 0;
    void onFocus(bool) override { blink = true; }

    void check() {
        if (term::version() != seenVer) { seenVer = term::version(); if (finding) search(false); invalidate(); }
    }
};

Terminal* g_term = nullptr;

bool alive(Window* w) {
    if (!w) return false;
    for (int i = 0; i < wm::count(); ++i) if (wm::at(i) == w && !w->dead) return true;
    return false;
}

void feedOut(const char* s) { shell::feed(s, strlen(s)); }
}

Window* launchTerminal(const char* arg) {
    if (alive(g_term)) {
        if (arg) { for (const char* p = arg; *p;) { u32 cp; p += utf8Decode(p, -1, cp); shell::onKey(cp, 0, 0); } shell::onKey('\n', keyboard::K_ENTER, 0); }
        return g_term;
    }
    g_term = new Terminal();
    g_term->centerOn(nullptr);
    wm::add(g_term, true);
    if (arg) { for (const char* p = arg; *p;) { u32 cp; p += utf8Decode(p, -1, cp); shell::onKey(cp, 0, 0); } shell::onKey('\n', keyboard::K_ENTER, 0); }
    return g_term;
}

// Набрать текст в строке Терминала и не запускать: поиск так подсказывает
// команду, а Enter человек нажимает сам (вдруг это reboot).
Window* terminalType(const char* text) {
    Window* w = launchTerminal(nullptr);
    for (const char* p = text; p && *p;) { u32 cp; p += utf8Decode(p, -1, cp); shell::onKey(cp, 0, 0); }
    return w;
}

Window* terminalAt(const char* path) {
    char cmd[300] = "cd \"";
    int k = 4;
    for (const char* c = path ? path : "~"; *c && k < 296; ++c) if (*c != '"') cmd[k++] = *c;
    cmd[k++] = '"'; cmd[k] = 0;
    if (alive(g_term)) {
        if (g_term->busy()) { notify("Терминал занят", "Дождитесь, пока закончится программа.", "terminal", N_INFO); return g_term; }
        g_term->newTab();
        wm::focus(g_term);
    }
    return launchTerminal(cmd);
}

void (*g_progOut)(const char*, int) = nullptr;

void setProgramOutput(void (*fn)(const char*, int)) { g_progOut = fn; }

void terminalPump() {
    char ob[256]; int on = 0; char c;
    auto flush = [&]() { if (g_progOut) g_progOut(ob, on); else shell::feed(ob, (u64)on); on = 0; };
    while (syscall::poll(c)) {
        ob[on++] = c;
        if (on == (int)sizeof(ob)) flush();
    }
    if (on) flush();

    if (lang::active()) {
        int st = lang::runStep();
        if (st == lang::YS_DONE || st == lang::YS_ERROR || !lang::active()) {
            if (g_scriptSink == 1) shell::scriptFinished();
            g_scriptSink = 0;
        }
    }
    if (alive(g_term)) g_term->check();
}

int scriptSink() { return g_scriptSink; }

void startScript(const char* src, int sink, void (*out)(const char*)) {
    if (lang::active()) { (sink == 2 && out ? out : feedOut)("Уже работает другая программа.\n"); if (sink == 1) shell::scriptFinished(); return; }
    g_scriptSink = sink;
    g_scriptLen = 0;
    if (!lang::runStart(src, sink == 2 && out ? out : feedOut)) {
        g_scriptSink = 0;
        if (sink == 1) shell::scriptFinished();
    }
}
}

namespace yvak::gui {
void runScript(const char* src, int sink) { desk::startScript(src, sink, nullptr); }
}
