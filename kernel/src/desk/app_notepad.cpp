// ЫвакОС - Редактор: вкладки документов, панели слева и снизу, миникарта. Раскладка
// повторяет Kate, а рисует всё тема, так что выглядит он как остальная система.
// Файл чуть за 800 строк сознательно: окно, его меню и раскладка держат одно
// состояние, и резать их на части ради счётчика значит раздать поля наружу.
#include "ownfonts.hpp"
#include "printing.hpp"
#include "../ui/spell.hpp"
#include "../ui/locale.hpp"
#include "applist.hpp"
#include "fileutil.hpp"
#include "notepad_parts.hpp"
#include "pdfexport.hpp"
#include "../drivers/keyboard.hpp"
#include "../ui/dialogs.hpp"
#include "../lib/string.h"
#include "../lib/codepage.hpp"

namespace yvak::desk {
namespace {
constexpr int MAX_DOCS = 16, MAX_FILES = 200, MAX_HITS = 200, MAX_SYMBOLS = 200;
constexpr int FILE_NAME = 96, PREVIEW = 72;
constexpr int MENU_H = 30, TOOL_H = 44, STRIP_W = 42, TAB_H = 34, CRUMB_H = 26, STATUS_H = 30, TOOLTABS_H = 30;
constexpr int FIND_H = 52, MINI_W = 96, SIDE_HEAD = 38, SIDE_MIN = 160, SIDE_MAX = 480, BOTTOM_MIN = 120;
constexpr int TAB_W = 180, TAB_CLOSE = 22, SPLIT_GRAB = 4;

void scopy(char* d, const char* s, int cap) { int i = 0; if (s) for (; s[i] && i < cap - 1; ++i) d[i] = s[i]; d[i] = 0; }
void scat(char* d, const char* s, int cap) { s = ui::locale::part(s); int i = (int)strlen(d); scopy(d + i, s, cap - i); }
void catNum(char* d, int v, int cap) {
    char t[12]; int q = 0;
    do { t[q++] = (char)('0' + v % 10); v /= 10; } while (v);
    int i = (int)strlen(d);
    while (q && i < cap - 1) d[i++] = t[--q];
    d[i] = 0;
}
const char* baseName(const char* path) {
    const char* s = path;
    for (const char* p = path; *p; ++p) if (*p == '/') s = p + 1;
    return s;
}
void parentOf(char* dir, const char* path, int cap) {
    scopy(dir, path, cap);
    int e = (int)strlen(dir);
    while (e > 0 && dir[e - 1] != '/') --e;
    dir[e > 1 ? e - 1 : e] = 0;
}

enum Action {
    A_NEW = 1, A_OPEN, A_SAVE, A_SAVEAS, A_PDF, A_PRINT, A_SAVEALL, A_CLOSE, A_QUIT,
    A_UNDO, A_REDO, A_CUT, A_COPY, A_PASTE, A_SELALL, A_GOTO,
    A_WRAP, A_LINES, A_MINI, A_CURLINE, A_MONO, A_SPELL, A_INDENT, A_ZOOMIN, A_ZOOMOUT, A_ZOOM0, A_LEFT, A_BOTTOM,
    A_FIND, A_REPLACE, A_NEXT, A_PREV, A_FINDDOCS, A_TERMINAL,
    A_TAB2, A_TAB4, A_TAB8, A_RECENT, A_ENCODING, A_SCHEMES, A_FONTS,
    A_LANG0 = 100, A_RECENT0 = 200, A_ENC0 = 230, A_SCHEME0 = 240
};
constexpr int MAX_RECENT_MENU = 10;
enum SideMode { SIDE_DOCS, SIDE_FILES, SIDE_SYMBOLS, SIDE_COUNT };
const char* const SIDE_TITLE[SIDE_COUNT] = { "Документы", "Файлы", "Символы" };
const char* const SIDE_ICON[SIDE_COUNT] = { "file-text", "folder", "list" };

struct Doc { TextEditor* ed; char path[256]; int lang; int enc; };
struct FileRow { char name[FILE_NAME]; bool dir; };
struct Hit { int doc, offset, line; char text[PREVIEW]; };
struct MenuDef { const char* title; int x, w; };

class Editor : public Form {
public:
    Doc docs[MAX_DOCS];
    int nd = 0, cur = 0;
    Minimap* mini;
    ListView* side;
    ListView* hits;
    TextField* fDocs;
    Button *tool[8], *strip[SIDE_COUNT];
    Button *bTerm;

    bool findOpen = false;
    TextField* fFind;
    TextField* fRepl;
    Button *bNext, *bPrev, *bRepl, *bReplAll, *bCase, *bCloseFind;
    Label* findInfo;

    int fontSize = 15, tabSize = 4;
    bool mono = true, wrap = false, lines = true, showMini = true, curLine = true, autoIndent = true;
    int sideMode = SIDE_DOCS, sideW = 240, bottomH = 220;
    bool sideOpen = true, bottomOpen = false;
    int dragSplit = 0;
    bool closing = false;
    Fn<void()> after;

    char filesDir[256];
    FileRow* files;
    int nfiles = 0;
    NpSymbol* syms;
    int nsyms = 0;
    Hit* hitv;
    int nhits = 0;

    MenuDef menus[5] = { { "Файл", 0, 0 }, { "Правка", 0, 0 }, { "Вид", 0, 0 }, { "Поиск", 0, 0 }, { "Настройки", 0, 0 } };
    int hoverMenu = -1, hoverTab = -1;
    int mouseX = -1, mouseY = -1;
    Rect statusLang, statusIndent, statusEnc;
    int scheme = 0;          // цветовая схема редактора, см. npScheme
    int menuX = 0, menuY = 0; // где открылось последнее меню: подменю встают туда же
    Theme schemeTheme;

    explicit Editor(const char* file) : Form("Редактор", 1180, 760) {
        minW = 680; minH = 420;
        files = new FileRow[MAX_FILES];
        syms = new NpSymbol[MAX_SYMBOLS];
        hitv = new Hit[MAX_HITS];
        filesDir[0] = 0;
        loadPrefs();
        makeTools();
        makeFindBar();
        makePanels();
        if (file && file[0]) open(file);
        if (!nd) newDoc();
        showFind(false);
        layout();
    }

    ~Editor() override {
        delete[] files;
        delete[] syms;
        delete[] hitv;
    }

    void loadPrefs() {
        fontSize = cfgInt("editor.font", 15);
        scheme = iclamp(cfgInt("editor.scheme", 0), 0, npSchemeCount() - 1);
        tabSize = cfgInt("editor.tab", 4);
        mono = cfgInt("editor.mono", 1);
        wrap = cfgInt("editor.wrap", 0);
        lines = cfgInt("editor.lines", 1);
        showMini = cfgInt("editor.mini", 1);
        curLine = cfgInt("editor.curline", 1);
        autoIndent = cfgInt("editor.indent", 1);
        sideOpen = cfgInt("editor.side", 1);
        sideW = iclamp(cfgInt("editor.sideW", 240), SIDE_MIN, SIDE_MAX);
    }

    void makeTools() {
        Editor* self = this;
        struct T { const char* icon; int act; };
        const T defs[8] = { { "file-plus", A_NEW }, { "folder-open", A_OPEN }, { "save", A_SAVE }, { "x", A_CLOSE },
                            { "undo-2", A_UNDO }, { "redo-2", A_REDO }, { "search", A_FIND }, { "menu", A_LEFT } };
        for (int i = 0; i < 8; ++i) {
            int act = defs[i].act;
            tool[i] = add(new Button("", BTN_ICON, defs[i].icon));
            tool[i]->onClick = [self, act]() { self->run(act); };
        }
        for (int i = 0; i < SIDE_COUNT; ++i) {
            strip[i] = add(new Button("", BTN_ICON, SIDE_ICON[i]));
            strip[i]->onClick = [self, i]() { self->pickSide(i); };
        }
        bTerm = add(new Button("Терминал", BTN_GHOST, "terminal"));
        bTerm->onClick = [self]() { self->run(A_TERMINAL); };
    }

    void makeFindBar() {
        Editor* self = this;
        fFind = add(new TextField("Найти"));
        scopy(fFind->icon, "search", 32);
        fRepl = add(new TextField("Заменить на"));
        bPrev = add(new Button("", BTN_ICON, "chevron-up"));
        bNext = add(new Button("", BTN_ICON, "chevron-down"));
        bCase = add(new Button("Аа", BTN_GHOST));
        bRepl = add(new Button("Заменить", BTN_SECONDARY));
        bReplAll = add(new Button("Все", BTN_SECONDARY));
        bCloseFind = add(new Button("", BTN_ICON, "x"));
        findInfo = add(new Label("", fonts().small));
        findInfo->role = 1;
        fFind->onEnter = [self]() { self->findNext(true); };
        fFind->onChange = [self]() { self->findInfo->setText(""); };
        fRepl->onEnter = [self]() { self->replaceOne(); };
        bPrev->onClick = [self]() { self->findNext(false); };
        bNext->onClick = [self]() { self->findNext(true); };
        bCase->onClick = [self]() { self->bCase->checked = !self->bCase->checked; self->invalidate(); };
        bRepl->onClick = [self]() { self->replaceOne(); };
        bReplAll->onClick = [self]() { self->replaceAll(); };
        bCloseFind->onClick = [self]() { self->showFind(false); };
    }

    void makePanels() {
        Editor* self = this;
        mini = add(new Minimap());
        side = add(new ListView());
        side->rowH = 32;
        scopy(side->emptyText, "Пусто", sizeof(side->emptyText));
        side->count = [self]() { return self->sideCount(); };
        side->paintRow = [self](Painter& p, int i, Rect r, bool sel, bool hov) { self->paintSide(p, i, r, sel, hov); };
        side->onActivate = [self](int i) { self->activateSide(i); };
        side->onSelect = [self](int i) { if (self->sideMode != SIDE_FILES) self->activateSide(i); };

        fDocs = add(new TextField("Найти во всех открытых документах"));
        scopy(fDocs->icon, "search", 32);
        fDocs->onEnter = [self]() { self->searchDocs(); };
        hits = add(new ListView());
        hits->rowH = 28;
        scopy(hits->emptyText, "Введите текст и нажмите Enter", sizeof(hits->emptyText));
        hits->count = [self]() { return self->nhits; };
        hits->paintRow = [self](Painter& p, int i, Rect r, bool sel, bool hov) { self->paintHit(p, i, r, sel, hov); };
        hits->onSelect = [self](int i) { self->jumpToHit(i); };
    }

    // Документы

    TextEditor* ed() { return docs[cur].ed; }

    int addDoc() {
        if (nd >= MAX_DOCS) { messageBox(this, "Редактор", "Открыто слишком много документов.", "ОК", DLG_WARN, nullptr); return -1; }
        Editor* self = this;
        Doc& d = docs[nd];
        d.path[0] = 0;
        d.lang = 0;
        d.enc = codepage::UTF8;
        d.ed = add(new TextEditor());
        d.ed->padding = 8;
        d.ed->border = false;
        scopy(d.ed->placeholder, "Начните печатать…", 96);
        d.ed->onChange = [self]() { self->docChanged(); };
        d.ed->onCaretMove = [self]() { self->invalidate(); };
        d.ed->onZoom = [self](int z) { self->zoom(z); };
        applyPrefs(d);
        return nd++;
    }

    void applyPrefs(Doc& d) {
        TextEditor* e = d.ed;
        e->font = font(fontSize, REGULAR, fontChosen("editor.family", mono ? MONO : SANS));
        e->wrap = wrap;
        e->lineNumbers = lines;
        e->highlightLine = curLine;
        e->autoIndent = autoIndent;
        e->tabSize = tabSize;
        // Голый нулевой указатель внутри Fn выглядит как настоящая функция.
        HighlightFn hl = npLangAt(d.lang)->highlight;
        if (hl) e->highlighter = hl;
        else e->highlighter = nullptr;
        e->spell = !hl || npLangAt(d.lang)->outline == OUT_MD;
        setupCodePalette(e);
        e->scheme = npScheme(scheme, schemeTheme, e) ? &schemeTheme : nullptr;
        e->setRect(e->r);
    }

    void applyAll() {
        for (int i = 0; i < nd; ++i) applyPrefs(docs[i]);
        mini->highlight = npLangAt(docs[cur].lang)->highlight;
        invalidate();
    }

    void switchTo(int i) {
        if (i < 0 || i >= nd) return;
        cur = i;
        for (int k = 0; k < nd; ++k) docs[k].ed->visible = k == cur;
        mini->ed = docs[cur].ed;
        mini->highlight = npLangAt(docs[cur].lang)->highlight;
        side->selected = sideMode == SIDE_DOCS ? cur : -1;
        refreshSymbols();
        updateTitle();
        layout();
        setFocus(docs[cur].ed);
    }

    void newDoc() {
        int i = addDoc();
        if (i >= 0) switchTo(i);
    }

    // Пустую вкладку "Без названия" файл занимает собой, иначе после первого
    // открытия остаётся лишняя вкладка, которую все закрывают руками.
    bool scratchDoc(int i) const { return !docs[i].path[0] && !docs[i].ed->length() && !docs[i].ed->modified; }

    // Текст файла в редактор. enc < 0 - угадать: UTF-8 как есть, иначе 1251, KOI8-R
    // или 866 перекодируются. Сохраняется потом всегда в UTF-8.
    void loadText(Doc& d, fs::Node* f, int enc) {
        const u8* raw = (const u8*)(f->data ? f->data : "");
        int n = f->data ? (int)f->size : 0;
        codepage::Encoding e = enc < 0 ? codepage::guess(raw, n) : (codepage::Encoding)enc;
        d.enc = e;
        if (e == codepage::UTF8) { d.ed->setText((const char*)raw, n); return; }
        int m = codepage::utf8Size(raw, n, e);
        char* b = (char*)allocBytes((u64)m + 1);
        if (!b) { d.ed->setText((const char*)raw, n); d.enc = codepage::UTF8; return; }
        int k = codepage::toUtf8(raw, n, e, b, m);
        d.ed->setText(b, k);
        freeBytes(b);
    }

    // "Открыть заново в кодировке": тот же файл, другая таблица.
    void reopenAs(int enc) {
        Doc& d = docs[cur];
        if (!d.path[0]) return;
        fs::Node* f = fs::resolve(d.path, nullptr);
        if (!f || f->isDir) return;
        if (f->ext && !f->data) fs::load(f);
        loadText(d, f, enc);
        d.ed->modified = false;
        docChanged();
    }

    bool sessionItem(int i, char* out, int cap) override { if (i >= nd) return false; scopy(out, docs[i].path, cap); return true; }
    int sessionCurrent() override { return cur; }
    void sessionOpen(const char* item) override { open(item); }
    void sessionSelect(int i) override { if (i >= 0 && i < nd) switchTo(i); }
    void open(const char* p, int enc = -1) {
        fs::Node* f = fs::resolve(p, nullptr);
        if (!f || f->isDir) { messageBox(this, "Не открылось", "Файл не найден.", "ОК", DLG_ERROR, nullptr); return; }
        char full[256];
        fs::pathOf(f, full, sizeof(full));
        for (int i = 0; i < nd; ++i) if (!strcmp(docs[i].path, full)) { switchTo(i); return; }
        if (!isTextFile(f)) messageBox(this, "Это не текст", "Похоже на двоичный файл, может показаться криво.", "ОК", DLG_WARN, nullptr);
        int i = nd && scratchDoc(cur) ? cur : addDoc();
        if (i < 0) return;
        Doc& d = docs[i];
        scopy(d.path, full, sizeof(d.path));
        loadText(d, f, enc);
        d.lang = npLangFor(full);
        applyPrefs(d);
        addRecent(full);
        if (!filesDir[0]) parentOf(filesDir, full, sizeof(filesDir));
        switchTo(i);
    }

    void closeDocNow(int i) {
        removeWidget(docs[i].ed);
        for (int k = i + 1; k < nd; ++k) docs[k - 1] = docs[k];
        --nd;
        // Поиск хранит номера документов, после сдвига они уже не те.
        nhits = 0;
        mini->ed = nullptr;
        if (!nd) { cur = 0; newDoc(); return; }
        switchTo(imin(i, nd - 1));
    }

    void closeDoc(int i) {
        Editor* self = this;
        switchTo(i);
        askSave([self]() { self->closeDocNow(self->cur); });
    }

    void docChanged() {
        updateTitle();
        refreshSymbols();
        invalidate();
    }

    const char* docName(int i) const { return docs[i].path[0] ? baseName(docs[i].path) : "Без названия"; }

    void updateTitle() {
        char t[96];
        t[0] = 0;
        if (ed()->modified) scat(t, "*", sizeof(t));
        scat(t, docName(cur), sizeof(t));
        scat(t, " - Редактор", sizeof(t));
        setTitle(t);
    }

    int onDragOver(int, int, const DragData& d) override {
        if (d.count < 1) return DROP_NONE;
        fs::Node* f = fs::lookup(d.paths[0], nullptr);
        return f && !f->isDir ? DROP_OPEN : DROP_NONE;
    }
    void onDrop(int, int, const DragData& d, int) override {
        for (int i = 0; i < d.count; ++i) open(d.paths[i]);
        requestFocus();
    }

    void openDlg() {
        Editor* self = this;
        fileDialog(this, FD_OPEN, "Открыть", docs[cur].path[0] ? docs[cur].path : nullptr, nullptr, [self](const char* p) { self->open(p); });
    }

    void save(bool as, Fn<void()> then) {
        Doc& d = docs[cur];
        if (!d.path[0] || as) {
            Editor* self = this;
            char def[64];
            scopy(def, d.path[0] ? baseName(d.path) : "Документ.txt", sizeof(def));
            after = then;
            fileDialog(this, FD_SAVE, "Сохранить как", d.path[0] ? d.path : nullptr, def, [self](const char* p) {
                Doc& cd = self->docs[self->cur];
                scopy(cd.path, p, sizeof(cd.path));
                cd.lang = npLangFor(cd.path);
                self->applyPrefs(cd);
                self->mini->highlight = npLangAt(cd.lang)->highlight;
                self->save(false, self->after);
            });
            return;
        }
        fs::Node* f = fs::resolve(d.path, nullptr);
        if (!f) f = fs::writePath(d.path, "", 0);
        if (!f || f->isDir || !fs::write(f, d.ed->text(), (u64)d.ed->length(), false)) {
            messageBox(this, "Не сохранилось", "Не записался: нет памяти или неверный путь.", "ОК", DLG_ERROR, nullptr);
            return;
        }
        d.ed->modified = false;
        d.enc = codepage::UTF8;   // пишется всегда UTF-8
        updateTitle();
        invalidate();
        addRecent(d.path);
        if (then) then();
    }

    void saveAll() {
        int keep = cur;
        for (int i = 0; i < nd; ++i) {
            if (!docs[i].ed->modified || !docs[i].path[0]) continue;
            cur = i;
            save(false, nullptr);
        }
        cur = keep;
        updateTitle();
    }

    void askSave(Fn<void()> then) {
        if (!ed()->modified) { if (then) then(); return; }
        Editor* self = this;
        char msg[160];
        scopy(msg, "Сохранить изменения в \"", sizeof(msg));
        scat(msg, docName(cur), sizeof(msg));
        scat(msg, "\"?", sizeof(msg));
        after = then;
        messageBox(this, "Редактор", msg, "Сохранить|Не сохранять|Отмена", DLG_QUESTION, [self](int r) {
            if (r == 0) self->save(false, self->after);
            else if (r == 1) { self->ed()->modified = false; if (self->after) self->after(); }
        });
    }

    bool onCloseRequest() override {
        if (closing) return true;
        for (int i = 0; i < nd; ++i) {
            if (!docs[i].ed->modified) continue;
            Editor* self = this;
            switchTo(i);
            // После ответа проверяем заново: изменённых вкладок могло быть несколько.
            askSave([self]() { self->close(); });
            return false;
        }
        return true;
    }

    // Действия: их зовут и меню, и панель инструментов, и клавиши.

    void toggleCfg(bool& v, const char* key) { v = !v; setCfgInt(key, v); applyAll(); }

    void zoom(int d) {
        fontSize = zoomFont(fontSize, d, 15);
        setCfgInt("editor.font", fontSize);
        applyAll();
    }

    void setTab(int n) { tabSize = n; setCfgInt("editor.tab", n); applyAll(); }

    void setLang(int i) {
        docs[cur].lang = i;
        applyPrefs(docs[cur]);
        mini->highlight = npLangAt(i)->highlight;
        refreshSymbols();
        invalidate();
    }

    void gotoDlg() {
        Editor* self = this;
        inputBox(this, "Перейти к строке", "Номер строки", "", [self](const char* s) {
            int v = 0;
            for (; *s >= '0' && *s <= '9'; ++s) v = v * 10 + (*s - '0');
            if (v > 0) { self->ed()->gotoLine(v); self->setFocus(self->ed()); }
        }, "Перейти");
    }

    void openTerminal() {
        if (!docs[cur].path[0]) { launch("terminal"); return; }
        char dir[256], cmd[280];
        parentOf(dir, docs[cur].path, sizeof(dir));
        scopy(cmd, "cd \"", sizeof(cmd));
        scat(cmd, dir, sizeof(cmd));
        scat(cmd, "\"", sizeof(cmd));
        launch("terminal", cmd);
    }

    void run(int a) {
        if (a >= A_SCHEME0) { setScheme(a - A_SCHEME0); return; }
        if (a >= A_ENC0) { reopenAs(a - A_ENC0); return; }
        if (a >= A_RECENT0) { open(recentText(a - A_RECENT0)); return; }
        if (a >= A_LANG0) { setLang(a - A_LANG0); return; }
        switch (a) {
        case A_NEW: newDoc(); break;
        case A_OPEN: openDlg(); break;
        case A_SAVE: save(false, nullptr); break;
        case A_SAVEAS: save(true, nullptr); break;
        case A_PRINT: { Doc& d = docs[cur]; printPlain(this, d.ed->text(), d.ed->length(), baseName(d.path)); break; }
        case A_PDF: { Doc& d = docs[cur]; savePlainPdfDialog(this, d.ed->text(), d.ed->length(), d.path, baseName(d.path)); break; }
        case A_SAVEALL: saveAll(); break;
        case A_CLOSE: closeDoc(cur); break;
        case A_QUIT: close(); break;
        case A_UNDO: ed()->undo(); break;
        case A_REDO: ed()->redo(); break;
        case A_CUT: ed()->cut(); break;
        case A_COPY: ed()->copy(); break;
        case A_PASTE: ed()->paste(); break;
        case A_SELALL: ed()->selectAll(); break;
        case A_GOTO: gotoDlg(); break;
        case A_WRAP: toggleCfg(wrap, "editor.wrap"); break;
        case A_SPELL: spelling::enabled = !spelling::enabled; setCfgInt("spell.on", spelling::enabled); applyAll(); break;
        case A_LINES: toggleCfg(lines, "editor.lines"); break;
        case A_MINI: toggleCfg(showMini, "editor.mini"); layout(); break;
        case A_CURLINE: toggleCfg(curLine, "editor.curline"); break;
        case A_MONO: toggleCfg(mono, "editor.mono"); break;
        case A_INDENT: toggleCfg(autoIndent, "editor.indent"); break;
        case A_ZOOMIN: zoom(1); break;
        case A_ZOOMOUT: zoom(-1); break;
        case A_ZOOM0: zoom(0); break;
        case A_LEFT: sideOpen = !sideOpen; setCfgInt("editor.side", sideOpen); layout(); break;
        case A_BOTTOM: bottomOpen = !bottomOpen; layout(); if (bottomOpen) setFocus(fDocs); break;
        case A_FIND: showFind(true); break;
        case A_REPLACE: showFind(true); setFocus(fRepl); break;
        case A_NEXT: findNext(true); break;
        case A_PREV: findNext(false); break;
        case A_FINDDOCS: bottomOpen = true; layout(); setFocus(fDocs); break;
        case A_TERMINAL: openTerminal(); break;
        case A_TAB2: setTab(2); break;
        case A_TAB4: setTab(4); break;
        case A_TAB8: setTab(8); break;
        case A_RECENT: recentMenu(); break;
        case A_ENCODING: encodingMenu(menuX, menuY); break;
        case A_SCHEMES: schemeMenu(); break;
        case A_FONTS: fontMenu(); break;
        default: break;
        }
        invalidate();
    }

    void openMenu(int i, int x, int y) {
        menuX = x; menuY = y;
        static MenuItem mi[20];
        int k = 0;
        auto item = [&](const char* text, const char* icon, const char* key, int id, bool checked = false) {
            mi[k++] = { text, icon, key, id, false, checked };
        };
        auto sep = [&]() { mi[k++] = { nullptr, nullptr, nullptr, 0, false, false }; };
        if (i == 0) {
            item("Создать", "file-plus", "Ctrl+N", A_NEW);
            item("Открыть…", "folder-open", "Ctrl+O", A_OPEN);
            item("Недавние файлы", "history", nullptr, A_RECENT);
            item("Открыть заново в кодировке", nullptr, nullptr, A_ENCODING);
            sep();
            item("Сохранить", "save", "Ctrl+S", A_SAVE);
            item("Сохранить как…", "save", "Ctrl+Shift+S", A_SAVEAS);
            item("Сохранить в PDF…", "file-text", "", A_PDF);
            item("Печать…", "printer", "Ctrl+P", A_PRINT);
            item("Сохранить все", "save", "Ctrl+L", A_SAVEALL);
            sep();
            item("Закрыть документ", "x", "Ctrl+W", A_CLOSE);
            item("Выйти", "log-out", "Ctrl+Q", A_QUIT);
        } else if (i == 1) {
            item("Отменить", "undo-2", "Ctrl+Z", A_UNDO);
            item("Повторить", "redo-2", "Ctrl+Y", A_REDO);
            sep();
            item("Вырезать", "scissors", "Ctrl+X", A_CUT);
            item("Копировать", "copy", "Ctrl+C", A_COPY);
            item("Вставить", "clipboard-paste", "Ctrl+V", A_PASTE);
            item("Выделить все", nullptr, "Ctrl+A", A_SELALL);
            sep();
            item("Перейти к строке…", nullptr, "Ctrl+G", A_GOTO);
        } else if (i == 2) {
            item("Перенос строк", nullptr, "F10", A_WRAP, wrap);
            item("Номера строк", nullptr, "F11", A_LINES, lines);
            item("Миникарта", nullptr, nullptr, A_MINI, showMini);
            item("Подсветка текущей строки", nullptr, nullptr, A_CURLINE, curLine);
            item("Моноширинный шрифт", nullptr, nullptr, A_MONO, mono);
            item("Проверка орфографии", nullptr, nullptr, A_SPELL, spelling::enabled);
            sep();
            item("Боковая панель", nullptr, "F9", A_LEFT, sideOpen);
            item("Нижняя панель", nullptr, "F8", A_BOTTOM, bottomOpen);
            sep();
            item("Крупнее", "plus", "Ctrl++", A_ZOOMIN);
            item("Мельче", "minus", "Ctrl+-", A_ZOOMOUT);
            item("Обычный размер", nullptr, "Ctrl+0", A_ZOOM0);
        } else if (i == 3) {
            item("Найти…", "search", "Ctrl+F", A_FIND);
            item("Заменить…", nullptr, "Ctrl+H", A_REPLACE);
            item("Найти далее", "chevron-down", "F3", A_NEXT);
            item("Найти назад", "chevron-up", "Shift+F3", A_PREV);
            sep();
            item("Во всех документах…", nullptr, "Ctrl+Shift+F", A_FINDDOCS);
        } else {
            item("Отступ 2", nullptr, nullptr, A_TAB2, tabSize == 2);
            item("Отступ 4", nullptr, nullptr, A_TAB4, tabSize == 4);
            item("Отступ 8", nullptr, nullptr, A_TAB8, tabSize == 8);
            item("Автоотступ", nullptr, nullptr, A_INDENT, autoIndent);
            item("Цветовая схема", "palette", nullptr, A_SCHEMES);
            item("Шрифт…", "type", nullptr, A_FONTS);
            sep();
            item("Открыть терминал", "terminal", nullptr, A_TERMINAL);
        }
        Editor* self = this;
        Point sp = toScreen(x, y);
        showMenu(this, sp.x, sp.y, mi, k, [self](int id) { self->run(id); }, 260);
    }

    void langMenu(int x, int y) {
        static MenuItem mi[16];
        int n = imin(npLangCount(), 16);
        for (int i = 0; i < n; ++i) mi[i] = { npLangAt(i)->name, nullptr, nullptr, A_LANG0 + i, false, i == docs[cur].lang };
        Editor* self = this;
        Point sp = toScreen(x, y - n * 34 - 16);
        showMenu(this, sp.x, sp.y, mi, n, [self](int id) { self->run(id); });
    }

    // Недавние: только текстовые файлы, которые ещё есть.
    int recentTexts(const char** out, int cap) const {
        int n = 0;
        for (int i = 0; i < recentCount() && n < cap; ++i) {
            fs::Node* f = fs::resolve(recentAt(i), nullptr);
            if (f && !f->isDir && isTextFile(f)) out[n++] = recentAt(i);
        }
        return n;
    }
    const char* recentText(int i) const {
        const char* r[MAX_RECENT_MENU];
        int n = recentTexts(r, MAX_RECENT_MENU);
        return i >= 0 && i < n ? r[i] : "";
    }
    void recentMenu() {
        static MenuItem mi[MAX_RECENT_MENU];
        const char* r[MAX_RECENT_MENU];
        int n = recentTexts(r, MAX_RECENT_MENU);
        if (!n) { notify("Редактор", "Недавних файлов пока нет.", "history", N_INFO); return; }
        for (int i = 0; i < n; ++i) mi[i] = { r[i], "file-text", nullptr, A_RECENT0 + i, false, false };
        Editor* self = this;
        Point sp = toScreen(menuX, menuY);
        showMenu(this, sp.x, sp.y, mi, n, [self](int id) { self->run(id); }, 420);
    }
    void encodingMenu(int x, int y) {
        static MenuItem mi[codepage::ENCODING_COUNT];
        for (int i = 0; i < codepage::ENCODING_COUNT; ++i)
            mi[i] = { codepage::name((codepage::Encoding)i), nullptr, nullptr, A_ENC0 + i, !docs[cur].path[0], docs[cur].enc == i };
        Editor* self = this;
        Point sp = toScreen(x, y);
        showMenu(this, sp.x, sp.y, mi, codepage::ENCODING_COUNT, [self](int id) { self->run(id); });
    }
    void fontMenu() {
        MenuItem mi[MAX_FONT_MENU];
        int k = fontMenuItems(mi, MAX_FONT_MENU, 1, fontChosen("editor.family", 0), false);
        Editor* self = this;
        Point sp = toScreen(menuX, menuY);
        showMenu(this, sp.x, sp.y, mi, k, [self](int id) { fontChoose("editor.family", fontFromMenu(id, 1)); self->applyAll(); });
    }
    void schemeMenu() {
        static MenuItem mi[16];
        int n = imin(npSchemeCount(), 16);
        for (int i = 0; i < n; ++i) mi[i] = { npSchemeName(i), nullptr, nullptr, A_SCHEME0 + i, false, scheme == i };
        Editor* self = this;
        Point sp = toScreen(menuX, menuY);
        showMenu(this, sp.x, sp.y, mi, n, [self](int id) { self->run(id); });
    }
    void setScheme(int i) {
        scheme = iclamp(i, 0, npSchemeCount() - 1);
        setCfgInt("editor.scheme", scheme);
        for (int k = 0; k < nd; ++k) applyPrefs(docs[k]);
        invalidate();
    }

    void indentMenu(int x, int y) {
        static MenuItem mi[3];
        mi[0] = { "2 пробела", nullptr, nullptr, A_TAB2, false, tabSize == 2 };
        mi[1] = { "4 пробела", nullptr, nullptr, A_TAB4, false, tabSize == 4 };
        mi[2] = { "8 пробелов", nullptr, nullptr, A_TAB8, false, tabSize == 8 };
        Editor* self = this;
        Point sp = toScreen(x, y - 120);
        showMenu(this, sp.x, sp.y, mi, 3, [self](int id) { self->run(id); });
    }

    // Поиск

    void showFind(bool on) {
        findOpen = on;
        Widget* ws[] = { fFind, fRepl, bNext, bPrev, bCase, bRepl, bReplAll, bCloseFind, findInfo };
        for (Widget* w : ws) w->visible = on;
        layout();
        if (on) { setFocus(fFind); fFind->selectAll(); }
        else if (nd) setFocus(ed());
    }

    void findNext(bool fwd) {
        if (!fFind->length()) return;
        bool ok = ed()->find(fFind->value(), fwd, !bCase->checked);
        findInfo->setText(ok ? "" : "Не найдено");
    }

    void replaceOne() {
        if (!fFind->length()) return;
        if (ed()->hasSelection()) ed()->insertText(fRepl->value(), fRepl->length());
        findNext(true);
    }

    void replaceAll() {
        int n = ed()->replaceAll(fFind->value(), fRepl->value(), !bCase->checked);
        char b[48];
        scopy(b, "Заменено: ", sizeof(b));
        catNum(b, n, sizeof(b));
        findInfo->setText(b);
    }

    void addHit(int doc, const char* text, int lineStart, int lineEnd, int at, int line) {
        Hit& h = hitv[nhits++];
        h.doc = doc; h.offset = at; h.line = line;
        int k = 0;
        for (int i = lineStart; i < lineEnd && k < PREVIEW - 5; ++i) h.text[k++] = text[i] == '\t' ? ' ' : text[i];
        while (k > 0 && ((u8)h.text[k - 1] & 0xC0) == 0xC0) --k;
        h.text[k] = 0;
    }

    void searchDocs() {
        nhits = 0;
        const char* q = fDocs->value();
        int ql = (int)strlen(q);
        if (!ql) { hits->reset(); invalidate(); return; }
        for (int d = 0; d < nd && nhits < MAX_HITS; ++d) {
            const char* s = docs[d].ed->text();
            int n = docs[d].ed->length(), line = 1, ls = 0;
            for (int i = 0; i + ql <= n && nhits < MAX_HITS; ++i) {
                if (s[i] == '\n') { ++line; ls = i + 1; continue; }
                if (memcmp(s + i, q, (u64)ql)) continue;
                int le = i;
                while (le < n && s[le] != '\n') ++le;
                addHit(d, s, ls, le, i, line);
                // На строку одна запись, дальше продолжаем со следующей.
                i = le - 1;
            }
        }
        scopy(hits->emptyText, "Ничего не нашлось", sizeof(hits->emptyText));
        hits->reset();
        invalidate();
    }

    void jumpToHit(int i) {
        if (i < 0 || i >= nhits) return;
        Hit h = hitv[i];
        if (h.doc != cur) switchTo(h.doc);
        ed()->selectRange(h.offset, h.offset + (int)strlen(fDocs->value()));
        ed()->scrollToCaret();
        setFocus(ed());
    }

    // Боковая панель

    void pickSide(int m) {
        if (sideOpen && sideMode == m) { run(A_LEFT); return; }
        sideMode = m;
        sideOpen = true;
        setCfgInt("editor.side", 1);
        if (m == SIDE_FILES) {
            if (!filesDir[0]) {
                parentOf(filesDir, docs[cur].path, sizeof(filesDir));
                if (!filesDir[0]) scopy(filesDir, "/", sizeof(filesDir));
            }
            readFiles();
        }
        if (m == SIDE_SYMBOLS) refreshSymbols();
        side->reset();
        if (m == SIDE_DOCS) side->selected = cur;
        layout();
    }

    void readFiles() {
        nfiles = 0;
        fs::Node* d = fs::resolve(filesDir, nullptr);
        if (!d || !d->isDir) return;
        fs::list(d);
        // Сначала папки, потом файлы: два прохода проще сортировки и дают то же.
        for (int pass = 0; pass < 2; ++pass)
            for (fs::Node* c = d->firstChild; c && nfiles < MAX_FILES; c = c->nextSibling) {
                if (c->isDir != (pass == 0)) continue;
                scopy(files[nfiles].name, c->name, FILE_NAME);
                files[nfiles++].dir = c->isDir;
            }
    }

    void enterDir(const char* dir) {
        scopy(filesDir, dir[0] ? dir : "/", sizeof(filesDir));
        readFiles();
        side->reset();
        invalidate();
    }

    void refreshSymbols() {
        nsyms = npOutline(ed()->text(), ed()->length(), npLangAt(docs[cur].lang)->outline, syms, MAX_SYMBOLS);
    }

    int sideCount() const {
        return sideMode == SIDE_DOCS ? nd : sideMode == SIDE_SYMBOLS ? nsyms : nfiles + 1;
    }

    void activateSide(int i) {
        if (sideMode == SIDE_DOCS) { if (i != cur) switchTo(i); return; }
        if (sideMode == SIDE_SYMBOLS) {
            if (i < 0 || i >= nsyms) return;
            ed()->setCaret(syms[i].offset);
            ed()->scrollToCaret();
            setFocus(ed());
            return;
        }
        char full[256];
        if (i == 0) { parentOf(full, filesDir, sizeof(full)); enterDir(full); return; }
        if (i > nfiles) return;
        FileRow row = files[i - 1];
        scopy(full, filesDir, sizeof(full));
        if (strcmp(full, "/")) scat(full, "/", sizeof(full));
        scat(full, row.name, sizeof(full));
        if (row.dir) enterDir(full);
        else open(full);
    }

    void paintSide(Painter& p, int i, Rect r, bool sel, bool hov) {
        const Theme& t = theme();
        const Fonts& F = fonts();
        if (sel || hov) p.fill(r, sel ? t.selected : t.hover);
        const char* icon = "file";
        char text[FILE_NAME];
        Color col = t.text;
        if (sideMode == SIDE_DOCS) {
            scopy(text, docName(i), sizeof(text));
            icon = "file-text";
            if (docs[i].ed->modified) col = t.warning;
        } else if (sideMode == SIDE_SYMBOLS) {
            scopy(text, syms[i].name, sizeof(text));
            icon = "hash";
        } else if (i == 0) {
            scopy(text, "..", sizeof(text));
            icon = "arrow-up";
        } else {
            scopy(text, files[i - 1].name, sizeof(text));
            icon = files[i - 1].dir ? "folder" : "file";
        }
        p.icon(icon, 16, r.x + 10, r.y + (r.h - 16) / 2, col);
        p.textIn(Rect(r.x + 34, r.y, r.w - 42, r.h), text, F.small, col, AL_LEFT | AL_VCENTER | AL_ELLIPSIS);
    }

    void paintHit(Painter& p, int i, Rect r, bool sel, bool hov) {
        const Theme& t = theme();
        const Fonts& F = fonts();
        if (sel || hov) p.fill(r, sel ? t.selected : t.hover);
        const Hit& h = hitv[i];
        char at[96];
        scopy(at, docName(h.doc), sizeof(at));
        scat(at, ":", sizeof(at));
        catNum(at, h.line, sizeof(at));
        p.textIn(Rect(r.x + 12, r.y, 220, r.h), at, F.small, t.textDim, AL_LEFT | AL_VCENTER | AL_ELLIPSIS);
        p.textIn(Rect(r.x + 240, r.y, r.w - 252, r.h), h.text, F.small, t.text, AL_LEFT | AL_VCENTER | AL_ELLIPSIS);
    }

    // Раскладка

    int bodyX() const { return STRIP_W + (sideOpen ? sideW : 0); }
    int bodyTop() const { return MENU_H + TOOL_H; }
    int bottomY() const { return clientH() - STATUS_H - TOOLTABS_H - (bottomOpen ? bottomH : 0); }
    Rect tabBar() const { return Rect(bodyX(), bodyTop(), clientW() - bodyX(), TAB_H); }
    Rect tabRect(int i) const {
        Rect b = tabBar();
        int w = imin(TAB_W, nd ? b.w / nd : TAB_W);
        return Rect(b.x + i * w, b.y, w, TAB_H);
    }
    Rect tabClose(int i) const { Rect t = tabRect(i); return Rect(t.right() - TAB_CLOSE - 6, t.y + (TAB_H - TAB_CLOSE) / 2, TAB_CLOSE, TAB_CLOSE); }

    void layoutTools() {
        int x = 10;
        for (int i = 0; i < 8; ++i) {
            if (i == 4 || i == 6) x += 12;
            tool[i]->r = Rect(x, MENU_H + 4, 36, 36);
            x += 40;
        }
        int y = bodyTop() + 8;
        for (int i = 0; i < SIDE_COUNT; ++i) {
            strip[i]->r = Rect(3, y, 36, 36);
            strip[i]->checked = sideOpen && sideMode == i;
            y += 40;
        }
    }

    void layoutFind(int y) {
        Widget* row[] = { fFind, bPrev, bNext, bCase, fRepl, bRepl, bReplAll };
        const int widths[] = { 240, 36, 36, 44, 200, 104, 60 };
        int x = bodyX() + 8;
        for (int i = 0; i < 7; ++i) {
            bool field = i == 0 || i == 4;
            row[i]->r = Rect(x, y + (field ? 6 : 8), widths[i], field ? 40 : 36);
            x += widths[i] + 6;
        }
        bCloseFind->r = Rect(clientW() - 44, y + 8, 36, 36);
        findInfo->r = Rect(x + 6, y + 6, imax(10, clientW() - x - 56), 40);
    }

    void layout() override {
        if (!nd) return;
        int w = clientW();
        layoutTools();

        side->visible = sideOpen;
        if (sideOpen) side->r = Rect(STRIP_W, bodyTop() + SIDE_HEAD, sideW, bottomY() - bodyTop() - SIDE_HEAD);

        fDocs->visible = hits->visible = bottomOpen;
        int by = bottomY();
        if (bottomOpen) {
            fDocs->r = Rect(10, by + 8, imin(520, w - 20), 38);
            hits->r = Rect(0, by + 52, w, bottomH - 52);
        }
        bTerm->r = Rect(w - 130, clientH() - STATUS_H - TOOLTABS_H + 1, 124, TOOLTABS_H - 2);

        int top = bodyTop() + TAB_H + CRUMB_H;
        int bot = by;
        if (findOpen) { bot -= FIND_H; layoutFind(bot); }
        int mw = showMini ? MINI_W : 0;
        mini->visible = showMini;
        mini->r = Rect(w - mw, top, mw, bot - top);
        Doc& d = docs[cur];
        Rect er(bodyX(), top, w - bodyX() - mw, bot - top);
        if (d.ed->r.w != er.w || d.ed->r.h != er.h || d.ed->r.x != er.x || d.ed->r.y != er.y) d.ed->setRect(er);
        invalidate();
    }

    // Рисование

    void paintMenuBar(Painter& p) {
        const Theme& t = theme();
        const Fonts& F = fonts();
        p.fill(Rect(0, 0, clientW(), MENU_H), t.sidebar);
        int x = 6;
        for (int i = 0; i < 5; ++i) {
            int w = textWidth(F.small, menus[i].title) + 20;
            menus[i].x = x;
            menus[i].w = w;
            if (hoverMenu == i) p.fillRound(Rect(x, 3, w, MENU_H - 6), RADIUS_S, t.hover);
            p.textIn(Rect(x, 0, w, MENU_H), menus[i].title, F.small, t.text, AL_CENTER | AL_VCENTER);
            x += w;
        }
    }

    void paintTabs(Painter& p) {
        const Theme& t = theme();
        const Fonts& F = fonts();
        p.fill(tabBar(), t.sidebar);
        for (int i = 0; i < nd; ++i) {
            Rect r = tabRect(i);
            bool on = i == cur;
            if (on) p.fill(r, t.window);
            else if (i == hoverTab) p.fill(r, t.hover);
            if (on) p.fill(Rect(r.x, r.y, r.w, 3), t.accent);
            p.fill(Rect(r.right() - 1, r.y + 6, 1, r.h - 12), withAlpha(t.ink, 60));
            Color c = docs[i].ed->modified ? t.warning : on ? t.text : t.textDim;
            p.textIn(Rect(r.x + 12, r.y, r.w - 44, r.h), docName(i), on ? F.bodySemi : F.small, c, AL_LEFT | AL_VCENTER | AL_ELLIPSIS);
            if (i == hoverTab || on) p.iconCentered("x", 14, tabClose(i), t.textDim);
        }
    }

    void paintCrumbs(Painter& p) {
        const Theme& t = theme();
        const Fonts& F = fonts();
        Rect r(bodyX(), bodyTop() + TAB_H, clientW() - bodyX(), CRUMB_H);
        p.fill(r, t.window);
        p.fill(Rect(r.x, r.bottom() - 1, r.w, 1), withAlpha(t.ink, 60));
        const char* path = docs[cur].path;
        int x = r.x + 12;
        if (!path[0]) { p.textIn(Rect(x, r.y, r.w - 20, r.h), "Без названия", F.small, t.textDim, AL_LEFT | AL_VCENTER); return; }
        char part[96];
        const char* s = path[0] == '/' ? path + 1 : path;
        while (*s && x < r.right() - 40) {
            int k = 0;
            while (s[k] && s[k] != '/' && k < 95) { part[k] = s[k]; ++k; }
            part[k] = 0;
            bool last = !s[k];
            int w = textWidth(F.small, part);
            p.textIn(Rect(x, r.y, w + 2, r.h), part, F.small, last ? t.text : t.textDim, AL_LEFT | AL_VCENTER);
            x += w + 6;
            if (!last) { p.icon("chevron-right", 12, x, r.y + (r.h - 12) / 2, t.textFaint); x += 18; ++k; }
            s += k;
        }
    }

    void paintStatus(Painter& p) {
        const Theme& t = theme();
        const Fonts& F = fonts();
        int w = clientW(), y = clientH() - STATUS_H;
        p.fill(Rect(0, y, w, STATUS_H), t.sidebar);
        p.fill(Rect(0, y, w, 1), withAlpha(t.ink, 70));
        int line, col;
        ed()->caretLineCol(line, col);
        char s[96];
        scopy(s, "Строка ", sizeof(s));
        catNum(s, line, sizeof(s));
        scat(s, ", столбец ", sizeof(s));
        catNum(s, col, sizeof(s));
        scat(s, "   Строк: ", sizeof(s));
        catNum(s, ed()->lineCount(), sizeof(s));
        p.textIn(Rect(14, y, w / 2, STATUS_H), s, F.small, t.textDim, AL_LEFT | AL_VCENTER);

        char ind[32], size[16];
        scopy(ind, "Отступ: ", sizeof(ind));
        catNum(ind, tabSize, sizeof(ind));
        size[0] = 0;
        catNum(size, fontSize, sizeof(size));
        scat(size, " px", sizeof(size));
        int x = w - 14;
        auto right = [&](const char* text, Rect* slot) {
            int tw = textWidth(F.small, text);
            x -= tw;
            if (slot) {
                *slot = Rect(x - 8, y, tw + 16, STATUS_H);
                if (slot->contains(mouseX, mouseY)) p.fill(*slot, t.hover);
            }
            p.textIn(Rect(x, y, tw + 2, STATUS_H), text, F.small, t.textDim, AL_LEFT | AL_VCENTER);
            x -= 24;
        };
        right(size, nullptr);
        right(codepage::name((codepage::Encoding)docs[cur].enc), &statusEnc);
        right(ind, &statusIndent);
        right(npLangAt(docs[cur].lang)->name, &statusLang);
    }

    void paintContent(Painter& p) override {
        if (!nd) return;
        const Theme& t = theme();
        const Fonts& F = fonts();
        int w = clientW(), h = clientH(), top = bodyTop();
        paintMenuBar(p);
        p.fill(Rect(0, top - 1, w, 1), withAlpha(t.ink, 70));

        int by = bottomY();
        p.fill(Rect(0, top, STRIP_W, by - top), t.sidebar);
        p.fill(Rect(STRIP_W - 1, top, 1, by - top), withAlpha(t.ink, 70));
        if (sideOpen) {
            const char* head = sideMode == SIDE_FILES ? baseName(filesDir) : SIDE_TITLE[sideMode];
            p.fill(Rect(STRIP_W, top, sideW, by - top), t.sidebar);
            p.textIn(Rect(STRIP_W + 12, top, sideW - 24, SIDE_HEAD), head[0] ? head : "Файлы", F.bodySemi, t.text, AL_LEFT | AL_VCENTER | AL_ELLIPSIS);
            p.fill(Rect(bodyX() - 1, top, 1, by - top), withAlpha(t.ink, 70));
        }
        paintTabs(p);
        paintCrumbs(p);
        if (findOpen) p.fill(Rect(bodyX(), by - FIND_H, w - bodyX(), FIND_H), t.sidebar);
        if (bottomOpen) p.fill(Rect(0, by, w, 1), withAlpha(t.ink, 70));

        int ty = h - STATUS_H - TOOLTABS_H;
        p.fill(Rect(0, ty, w, TOOLTABS_H), t.sidebar);
        p.fill(Rect(0, ty, w, 1), withAlpha(t.ink, 70));
        Rect bt(6, ty + 3, 92, TOOLTABS_H - 6);
        if (bottomOpen) p.fillRound(bt, RADIUS_S, t.selected);
        p.textIn(bt, "Поиск", F.small, t.text, AL_CENTER | AL_VCENTER);
        paintStatus(p);
    }

    // Мышь

    int splitAt(int x, int y) const {
        int by = bottomY();
        if (sideOpen && y > bodyTop() && y < by && x >= bodyX() - SPLIT_GRAB && x <= bodyX() + SPLIT_GRAB) return 1;
        if (bottomOpen && y >= by - SPLIT_GRAB && y <= by + SPLIT_GRAB) return 2;
        return 0;
    }

    int cursorAt(int x, int y) override {
        int s = splitAt(x, y);
        if (s) return s == 1 ? CUR_EW : CUR_NS;
        return Form::cursorAt(x, y);
    }

    void dragTo(const MouseEvent& e) {
        if (dragSplit == 1) sideW = iclamp(e.x - STRIP_W, SIDE_MIN, SIDE_MAX);
        else bottomH = iclamp(clientH() - STATUS_H - TOOLTABS_H - e.y, BOTTOM_MIN, clientH() / 2);
        layout();
    }

    void hoverAt(const MouseEvent& e) {
        int hm = -1, ht = -1;
        if (e.y < MENU_H) for (int i = 0; i < 5; ++i) if (e.x >= menus[i].x && e.x < menus[i].x + menus[i].w) hm = i;
        for (int i = 0; i < nd; ++i) if (tabRect(i).contains(e.x, e.y)) ht = i;
        bool st = e.y >= clientH() - STATUS_H || mouseY >= clientH() - STATUS_H;
        mouseX = e.x; mouseY = e.y;
        if (hm != hoverMenu || ht != hoverTab || st) { hoverMenu = hm; hoverTab = ht; invalidate(); }
    }

    void clickAt(const MouseEvent& e) {
        for (int i = 0; i < 5; ++i)
            if (e.y < MENU_H && e.x >= menus[i].x && e.x < menus[i].x + menus[i].w) { openMenu(i, menus[i].x, MENU_H); return; }
        for (int i = 0; i < nd; ++i) {
            if (!tabRect(i).contains(e.x, e.y)) continue;
            if (tabClose(i).contains(e.x, e.y)) closeDoc(i);
            else switchTo(i);
            return;
        }
        if (statusLang.contains(e.x, e.y)) { langMenu(statusLang.x, statusLang.y); return; }
        if (statusIndent.contains(e.x, e.y)) { indentMenu(statusIndent.x, statusIndent.y); return; }
        if (statusEnc.contains(e.x, e.y)) { encodingMenu(statusEnc.x, statusEnc.y - 4 * 34 - 16); return; }
        int ty = clientH() - STATUS_H - TOOLTABS_H;
        if (Rect(6, ty, 92, TOOLTABS_H).contains(e.x, e.y)) run(A_BOTTOM);
    }

    void onMouseContent(const MouseEvent& e) override {
        if (e.type == MOUSE_LEAVE) { hoverMenu = hoverTab = -1; mouseX = mouseY = -1; invalidate(); return; }
        if (dragSplit && e.type == MOUSE_MOVE && (e.buttons & BTN_LEFT)) { dragTo(e); return; }
        if (e.type == MOUSE_UP && dragSplit) { dragSplit = 0; setCfgInt("editor.sideW", sideW); return; }
        if (e.type == MOUSE_MOVE) { hoverAt(e); return; }
        if (e.type != MOUSE_DOWN) return;
        if (e.button == BTN_MIDDLE) {
            for (int i = 0; i < nd; ++i) if (tabRect(i).contains(e.x, e.y)) { closeDoc(i); return; }
        }
        if (e.button != BTN_LEFT) return;
        dragSplit = splitAt(e.x, e.y);
        if (!dragSplit) clickAt(e);
    }

    // Клавиатуру разбираем до поля ввода, иначе Ctrl+S съест редактор.
    int shortcut(const KeyEvent& e) const {
        using namespace keyboard;
        bool ctrl = e.mods & M_CTRL, shift = e.mods & M_SHIFT;
        if (e.key == K_F3) return shift ? A_PREV : A_NEXT;
        if (e.key == K_F8) return A_BOTTOM;
        if (e.key == K_F9) return A_LEFT;
        if (e.key == K_F10) return A_WRAP;
        if (e.key == K_F11) return A_LINES;
        if (!ctrl) return 0;
        switch (e.key) {
        case 's': return shift ? A_SAVEAS : A_SAVE;
        case 'o': return A_OPEN;
        case 'n': return A_NEW;
        case 'p': return A_PRINT;
        case 'w': return A_CLOSE;
        case 'q': return A_QUIT;
        case 'l': return A_SAVEALL;
        case 'g': return A_GOTO;
        case 'f': return shift ? A_FINDDOCS : A_FIND;
        case 'h': return A_REPLACE;
        case '=': case '+': return A_ZOOMIN;
        case '-': return A_ZOOMOUT;
        case '0': return A_ZOOM0;
        default: return 0;
        }
    }

    bool onKey(const KeyEvent& e) override {
        if (e.down && (e.mods & keyboard::M_CTRL) && e.key == keyboard::K_TAB && nd > 1) {
            bool back = e.mods & keyboard::M_SHIFT;
            switchTo((cur + (back ? nd - 1 : 1)) % nd);
            return true;
        }
        int a = e.down ? shortcut(e) : 0;
        if (a) { run(a); return true; }
        if (e.down && e.key == keyboard::K_ESC && findOpen) { showFind(false); return true; }
        return Form::onKey(e);
    }

    void onEscape() override { if (findOpen) showFind(false); }
};
}

Window* launchNotepad(const char* arg) {
    Editor* n = new Editor(arg);
    n->centerOn(nullptr);
    static int cascade = 0;
    n->moveTo(n->frame.x + (cascade % 6) * 32, n->frame.y + (cascade % 6) * 28);
    ++cascade;
    wm::add(n, true);
    return n;
}
}
