// ЫвакОС - ЫвакIDE: редактор кода с подсветкой, проводником проекта и

#include "../ui/locale.hpp"
#include "applist.hpp"
#include "ide_templates.hpp"
#include "ide_parts.hpp"
#include "ide_popup.hpp"
#include "ide_look.hpp"
#include "notepad_parts.hpp"
#include "fileutil.hpp"
#include "../drivers/keyboard.hpp"
#include "../ui/editor.hpp"
#include "../ui/dialogs.hpp"
#include "../lang/script.hpp"
#include "../lang/cc.hpp"
#include "../lang/python.hpp"
#include "../apps/process.hpp"
#include "../lib/string.h"
#include "../js/app.hpp"

namespace yvak::desk {
namespace {
void scopy(char* d, const char* s, int cap) { int i = 0; if (s) for (; s[i] && i < cap - 1; ++i) d[i] = s[i]; d[i] = 0; }

enum Lang { L_YS, L_C, L_JS, L_PY };

void scat(char* d, const char* s, int cap) { s = ui::locale::part(s); int i = (int)strlen(d); for (int k = 0; s[k] && i < cap - 1; ++k) d[i++] = s[k]; d[i] = 0; }


const char* EX_HELLO =
    "# F5: запуск, F7: проверка\n"
    "name = input(\"Как тебя зовут? \")\n"
    "print(\"Привет,\", name)\n"
    "\n"
    "def fact(n):\n"
    "    if n <= 1:\n"
    "        return 1\n"
    "    return n * fact(n - 1)\n"
    "\n"
    "for i in range(1, 8):\n"
    "    print(i, \"! =\", fact(i))\n";

const char* EX_FIZZ =
    "# FizzBuzz\n"
    "for i in range(1, 31):\n"
    "    if i % 15 == 0:\n"
    "        print(\"FizzBuzz\")\n"
    "    elif i % 3 == 0:\n"
    "        print(\"Fizz\")\n"
    "    elif i % 5 == 0:\n"
    "        print(\"Buzz\")\n"
    "    else:\n"
    "        print(i)\n";

const char* EX_ANIM =
    "# Анимация в окне: квадрат бегает по экрану. Esc - стоп.\n"
    "window(\"Бегунок\", 480, 300)\n"
    "x = 0\n"
    "dx = 4\n"
    "while True:\n"
    "    gfx_clear(0xEFE6D3)\n"
    "    gfx_rect(x, 120, 64, 64, 0xE04A33)\n"
    "    gfx_text(16, 16, \"YScript\", 0x161B26)\n"
    "    gfx_flush()\n"
    "    x = x + dx\n"
    "    if x >= 416 or x <= 0:\n"
    "        dx = 0 - dx\n"
    "    sleep(16)\n";

const char* EX_C =
    "func fib(int n) {\n"
    "    if (n < 2) { return n; }\n"
    "    return fib(n - 1) + fib(n - 2);\n"
    "}\n"
    "\n"
    "func main() {\n"
    "    print(\"Считаю числа Фибоначчи...\\n\");\n"
    "    clear(0xEFE6D3);\n"
    "    text(20, 20, \"fib(0..11)\", 0x161B26);\n"
    "    int i = 0;\n"
    "    int v = 0;\n"
    "    while (i < 12) {\n"
    "        v = fib(i) * 3;\n"
    "        rect(26 + i * 48, 376 - v, 40, v + 4, 0x161B26);\n"
    "        rect(20 + i * 48, 370 - v, 40, v + 4, 0xE04A33);\n"
    "        i = i + 1;\n"
    "    }\n"
    "    flush();\n"
    "    print(\"Готово.\\n\");\n"
    "    int t = 0;\n"
    "    while (t < 300) { wait(); t = t + 1; }\n"
    "    exit();\n"
    "}\n";

const char* PY_HELLO =
    "# Python (MicroPython 1.29). F5: запуск, F7: проверка\n"
    "name = input(\"Как тебя зовут? \")\n"
    "print(f\"Привет, {name}!\")\n"
    "\n"
    "def fact(n):\n"
    "    return 1 if n <= 1 else n * fact(n - 1)\n"
    "\n"
    "for i in range(1, 8):\n"
    "    print(f\"{i}! = {fact(i)}\")\n"
    "\n"
    "words = sorted({\"ыва\", \"кос\", \"брусок\"}, key=len)\n"
    "print(\"Слова по длине:\", words)\n"
    "print(\"2 ** 100 =\", 2 ** 100)\n";

const char* PY_GAME =
    "# Окно и холст: модуль yvak. Стрелки двигают квадрат, Esc - стоп.\n"
    "import yvak, random\n"
    "\n"
    "W, H = 480, 320\n"
    "yvak.window(W, H, \"Ловец\")\n"
    "x, y = W // 2, H // 2\n"
    "star = (random.randrange(20, W - 20), random.randrange(40, H - 20))\n"
    "score = 0\n"
    "KEYS = {yvak.UP: (0, -12), yvak.DOWN: (0, 12), yvak.LEFT: (-12, 0), yvak.RIGHT: (12, 0)}\n"
    "\n"
    "while True:\n"
    "    ev = yvak.event()\n"
    "    while ev:\n"
    "        kind, a, b = ev\n"
    "        if kind == \"key\" and a in KEYS:\n"
    "            dx, dy = KEYS[a]\n"
    "            x = max(0, min(W - 24, x + dx))\n"
    "            y = max(30, min(H - 24, y + dy))\n"
    "        elif kind == \"click\":\n"
    "            x, y = a - 12, b - 12\n"
    "        ev = yvak.event()\n"
    "    if abs(x + 12 - star[0]) < 18 and abs(y + 12 - star[1]) < 18:\n"
    "        score += 1\n"
    "        star = (random.randrange(20, W - 20), random.randrange(40, H - 20))\n"
    "    yvak.clear(0xEFE6D3)\n"
    "    yvak.circle(star[0], star[1], 8, 0xD9A520)\n"
    "    yvak.rect(x + 4, y + 4, 24, 24, 0x161B26)\n"
    "    yvak.rect(x, y, 24, 24, 0xE04A33)\n"
    "    yvak.text(12, 8, f\"Очки: {score}\", 0x161B26, 16)\n"
    "    yvak.show()\n";

const char* PY_FAST =
    "# Скорость: одна и та же функция в байт-коде и в машинном коде x86-64.\n"
    "# Палитра (Ctrl+Shift+P): \"Собрать Python в машинный код\" кладёт рядом .mpy.\n"
    "import time\n"
    "\n"
    "def primes(n):\n"
    "    count = 0\n"
    "    for k in range(2, n):\n"
    "        d = 2\n"
    "        while d * d <= k:\n"
    "            if k % d == 0:\n"
    "                break\n"
    "            d += 1\n"
    "        else:\n"
    "            count += 1\n"
    "    return count\n"
    "\n"
    "@micropython.native\n"
    "def primes_native(n):\n"
    "    count = 0\n"
    "    for k in range(2, n):\n"
    "        d = 2\n"
    "        while d * d <= k:\n"
    "            if k % d == 0:\n"
    "                break\n"
    "            d += 1\n"
    "        else:\n"
    "            count += 1\n"
    "    return count\n"
    "\n"
    "for f in (primes, primes_native):\n"
    "    t = time.ticks_ms()\n"
    "    r = f(30000)\n"
    "    print(f.__name__, r, \"простых,\", time.ticks_diff(time.ticks_ms(), t), \"мс\")\n";

// Примеры Python кладём и в старую папку Проектов, если их там ещё нет.
void ensurePythonExamples(fs::Node* d) {
    if (fs::find(d, "Python")) return;
    fs::Node* py = fs::mkdir(d, "Python");
    if (!py) return;
    writeAll(py, "привет.py", PY_HELLO, (int)strlen(PY_HELLO));
    writeAll(py, "ловец.py", PY_GAME, (int)strlen(PY_GAME));
    writeAll(py, "скорость.py", PY_FAST, (int)strlen(PY_FAST));
}

fs::Node* projectsDir() {
    fs::Node* h = homeDir();
    if (!h) return nullptr;
    fs::Node* d = fs::find(h, "Проекты");
    if (d) { ensurePythonExamples(d); return d; }
    d = fs::mkdir(h, "Проекты");
    if (!d) return nullptr;
    writeAll(d, "привет.ys", EX_HELLO, (int)strlen(EX_HELLO));
    writeAll(d, "fizzbuzz.ys", EX_FIZZ, (int)strlen(EX_FIZZ));
    writeAll(d, "анимация.ys", EX_ANIM, (int)strlen(EX_ANIM));
    writeAll(d, "фибоначчи.c", EX_C, (int)strlen(EX_C));
    ensurePythonExamples(d);
    return d;
}

class Ide;
Ide* g_ide = nullptr;
void ideOut(const char* s);
void ideProgOut(const char* s, int n);

class Ide : public Form {
public:
    TextEditor* ed;
    TextEditor* con;
    TextField* input;
    ListView* files;
    // Свои цвета: на время рисования подменяют тему, поэтому их видят и списки, и поля.
    Theme look;
    int lookMode = ide_look::DARK;
    u32 lookGen = 0;
    int lookDark = -1;
    // Боковая панель: проект, поиск, структура файла.
    enum { SIDE_FILES, SIDE_SEARCH, SIDE_OUTLINE, NSIDES };
    int side = SIDE_FILES;
    bool sideOpen = true, botOpen = true, miniOn = true;
    TextField* fProj;
    ListView* outline;
    Minimap* mini;
    static constexpr int MAX_SYMS = 256;
    NpSymbol* syms = nullptr;
    int nsyms = 0;
    u64 symsAt = 0;             // когда пересчитать структуру (0 - не надо)
    // Нажимаемые места, которые рисует само окно: меню, полоса слева, запуск, строка состояния.
    enum { HOT_MENU, HOT_SIDE = 10, HOT_PALETTE = 20, HOT_THEME, HOT_CMD, HOT_CHECK, HOT_RUN, HOT_STOP,
           HOT_NEW, HOT_OPEN, HOT_REFRESH, HOT_CLEAR, HOT_HIDE, HOT_POS, HOT_PROBS, HOT_LANG };
    struct Hot { Rect r; int id; const char* hint; };
    static constexpr int MAX_HOTS = 32;
    Hot hots[MAX_HOTS];
    int nhots = 0, hotOver = -1;
    int dragging = 0;           // 1 край боковой панели, 2 верх нижней
    char path[256];
    int lang = L_YS;
    fs::Node* dir = nullptr;        // папка открытого файла (по ней узнаётся .yapp)
    fs::Node* root = nullptr;       // корень дерева проекта слева

    // Дерево: видимые строки с отступом. Раскрытые папки помнятся по узлу.
    struct TreeRow { fs::Node* node; int depth; };
    static constexpr int MAX_ROWS = 400, MAX_OPEN = 64;
    TreeRow rows[MAX_ROWS];
    int nfiles = 0;
    fs::Node* opened[MAX_OPEN];
    int nopened = 0;

    // Вкладки: текст неактивных хранится здесь, активный живёт в редакторе.
    bool pyRun = false;
    struct Doc { char path[256]; char* text; int len; bool modified; int caret; int lang;
                 int nbps = 0; int bps[TextEditor::MAX_BREAKS] = {}; };   // точки останова вкладки
    static constexpr int MAX_DOCS = 12, TABS_H = 34, CRUMB_H = 24;
    Doc docs[MAX_DOCS];
    int ndocs = 1, cur = 0;
    Rect tabR[MAX_DOCS], tabX[MAX_DOCS];

    // Нижняя панель: вывод программы или список проблем.
    int bottomTab = 0;
    static constexpr int NBTABS = 4;   // Вывод, Проблемы, Поиск, Отладка
    Rect bTabR[NBTABS];
    // Отладка Python: на какой строке стоит программа (0 - идёт или не под отладкой).
    bool pyDebug = false;
    char renameFrom[64] = "";   // что переименовываем (в лямбду inputBox не влезает)
    int pausedAt = 0, pauseSeq = 0;
    TextEditor* dbgView = nullptr;
    ide::Problem probs[64];
    int nprobs = 0;
    ListView* probList;

    // Поиск в файле (Ctrl+F, Ctrl+H) и по проекту (Ctrl+Shift+F, вкладка "Поиск").
    static constexpr int FIND_H = 48;
    bool findOpen = false;
    TextField* fFind;
    TextField* fRepl;
    Button* bFindNext;
    Button* bReplAll;
    Button* bFindClose;
    struct Hit { char path[256]; int line; char text[120]; };
    static constexpr int MAX_HITS = 300;
    Hit* hits = nullptr;
    int nhits = 0;
    char searchQ[96] = "";
    ListView* searchList;
    // Подсказки под курсором.
    CompletePopup* pop;
    bool typed = false;

    // Палитра команд (Ctrl+Shift+P, F1) и быстрое открытие файла (Ctrl+P).
    bool palOpen = false;
    int palMode = 0;                // 0 команды, 1 файлы
    char palQ[96];
    int palSel = 0;
    int palMatch[MAX_ROWS], nPalMatch = 0;
    fs::Node* palFiles[MAX_ROWS];
    int nPalFiles = 0;
    Rect palCard;
    int cSlot = -1;
    bool cStarted = false;
    u64 cLaunchMs = 0;
    bool running = false;
    bool closing = false;
    char status[96];
    int statusKind = 0;
    Fn<void()> after;
    static constexpr int TOOL_H = 38, ACT_W = 48, STATUS_H = 26, SIDE_HEAD = 34, BOT_HEAD = 34, INPUT_H = 34, MINI_W = 92;
    static constexpr int SIDE_MIN = 170, SIDE_MAX = 520, BOT_MIN = 110;
    int sideW = 240;
    int conH = 0;               // 0 - треть окна

    Ide() : Form("ЫвакIDE", 1240, 800) {
        minW = 760; minH = 480;
        g_ide = this;
        path[0] = 0;
        scopy(status, "Готово", sizeof(status));
        Ide* self = this;
        sideW = iclamp(cfgInt("ide.side", 240), SIDE_MIN, SIDE_MAX);
        conH = imax(0, cfgInt("ide.bottom", 0));
        lookMode = iclamp(cfgInt("ide.look", ide_look::DARK), 0, 2);
        miniOn = cfgInt("ide.minimap", 1) != 0;

        files = add(new ListView());
        files->rowH = 26;
        scopy(files->emptyText, "Пусто", 96);
        files->count = [self]() { return self->nfiles; };
        files->paintRow = [self](Painter& p, int i, Rect r, bool sel, bool hov) { self->paintFile(p, i, r, sel, hov); };
        files->onSelect = [self](int i) { self->treeClick(i); };

        ed = add(new TextEditor());
        fontSize = cfgInt("ide.font", 14);
        ed->font = font(fontSize, REGULAR, MONO);
        ed->onZoom = [self](int d) { self->zoom(d); };
        ed->lineNumbers = true;
        ed->highlightLine = true;
        ed->wrap = false;
        ed->padding = 10;
        ed->indentGuides = true;
        ed->matchBrackets = true;
        ed->scheme = &look;
        ed->onChange = [self]() {
            bool was = self->docs[self->cur].modified; self->updateTitle();
            self->symsAt = wm::nowMs() + 300;   // структуру пересчитать, когда набор стихнет
            if (was != self->ed->modified) { self->docs[self->cur].modified = self->ed->modified; self->invalidate(); }
            if (self->typed) { self->typed = false; self->updateCompletion(false); } else self->pop->hide();
        };
        ed->onCaretMove = [self]() { self->caretMoved(); };
        con = add(new TextEditor());
        con->font = fonts().mono;
        con->readOnly = true;
        con->padding = 16;
        con->scheme = &look;
        con->wrap = true;
        scopy(con->placeholder, "Вывод программы. F5: запустить, F7: проверить.", 96);
        input = add(new TextField("Программа ждёт ввода"));
        input->font = fonts().mono;
        scopy(input->icon, "text-cursor-input", 32);
        input->onEnter = [self]() { self->sendInput(); };
        input->enabled = false;
        probList = add(new ListView());
        probList->rowH = 26;
        probList->visible = false;
        scopy(probList->emptyText, "Проблем нет. F7 проверяет код", 96);
        probList->count = [self]() { return self->nprobs; };
        probList->paintRow = [self](Painter& p, int i, Rect r, bool sel, bool hov) { self->paintProblem(p, i, r, sel, hov); };
        probList->onSelect = [self](int i) { if (i >= 0 && i < self->nprobs) { self->ed->gotoLine(self->probs[i].line); self->setFocus(self->ed); } };
        fFind = add(new TextField("Найти"));
        scopy(fFind->icon, "search", 32);
        fFind->onEnter = [self]() { self->findNext(false); };
        fFind->onKeyHook = [self](const KeyEvent& e) {
            if (e.down && e.key == keyboard::K_ESC) { self->closeFind(); return true; }
            if (e.down && e.key == keyboard::K_ENTER && (e.mods & keyboard::M_SHIFT)) { self->findNext(true); return true; }
            return false;
        };
        fRepl = add(new TextField("Заменить на"));
        scopy(fRepl->icon, "pencil", 32);
        fRepl->onEnter = [self]() { self->replaceAll(); };
        fRepl->onKeyHook = [self](const KeyEvent& e) { if (e.down && e.key == keyboard::K_ESC) { self->closeFind(); return true; } return false; };
        bFindNext = add(new Button("Дальше", BTN_SECONDARY, "chevron-down"));
        bFindNext->onClick = [self]() { self->findNext(false); };
        bReplAll = add(new Button("Заменить все", BTN_SECONDARY, "repeat"));
        bReplAll->onClick = [self]() { self->replaceAll(); };
        bFindClose = add(new Button("", BTN_ICON, "x"));
        bFindClose->onClick = [self]() { self->closeFind(); };
        fFind->visible = fRepl->visible = bFindNext->visible = bReplAll->visible = bFindClose->visible = false;
        hits = static_cast<Hit*>(allocBytes(sizeof(Hit) * MAX_HITS));
        dbgView = add(new TextEditor());
        dbgView->font = fonts().mono;
        dbgView->readOnly = true;
        dbgView->padding = 16;
        dbgView->scheme = &look;
        dbgView->visible = false;
        scopy(dbgView->placeholder, "Щелчок по номеру строки - точка останова, F5 - отладка", sizeof(dbgView->placeholder));
        ed->onGutterClick = [self](int ln) { self->toggleBreak(ln); };
        searchList = add(new ListView());
        searchList->rowH = 44;
        searchList->visible = false;
        scopy(searchList->emptyText, "Введите текст и нажмите Enter", 96);
        searchList->count = [self]() { return self->nhits; };
        searchList->paintRow = [self](Painter& p, int i, Rect r, bool sel, bool hov) { self->paintHit(p, i, r, sel, hov); };
        searchList->onSelect = [self](int i) { self->openHit(i); };
        fProj = add(new TextField("Искать во всех файлах"));
        scopy(fProj->icon, "search", 32);
        fProj->onEnter = [self]() { self->searchProject(); };
        syms = static_cast<NpSymbol*>(allocBytes(sizeof(NpSymbol) * MAX_SYMS));
        outline = add(new ListView());
        outline->rowH = 26;
        scopy(outline->emptyText, "Функций и классов в файле нет", 96);
        outline->count = [self]() { return self->nsyms; };
        outline->paintRow = [self](Painter& p, int i, Rect r, bool sel, bool hov) { self->paintSymbol(p, i, r, sel, hov); };
        outline->onSelect = [self](int i) { if (i >= 0 && i < self->nsyms) { self->ed->gotoLine(self->syms[i].line); self->setFocus(self->ed); } };
        mini = add(new Minimap());
        mini->ed = ed;
        // Подсказки последними: рисуются поверх всего.
        pop = add(new CompletePopup());
        pop->onPick = [self](int i) { self->acceptCompletion(i); };
        ed->onKeyHook = [self](const KeyEvent& e) { return self->editorKey(e); };
        for (int i = 0; i < MAX_DOCS; ++i) docs[i] = Doc{ {}, nullptr, 0, false, 0, L_YS };
        palQ[0] = 0;
        setTimer(100);
        applyLang();
        dir = projectsDir();
        root = dir;
        rescan();
        layout();
    }

    ~Ide() override {
        if (g_ide == this) g_ide = nullptr;
        if (hits) freeBytes(hits);
        if (syms) freeBytes(syms);
        setProgramOutput(nullptr);
        if (lang::active() && scriptSink() == 2) { lang::stop(); if (Window* w = scriptWindow()) w->close(); }
        if (python::active()) python::stop();
    }

    char pendingOpen[256];

    const char* dirPath() { static char b[256]; if (!dir) return nullptr; fs::pathOf(dir, b, sizeof(b)); return b; }

    bool isOpened(fs::Node* d) { for (int i = 0; i < nopened; ++i) if (opened[i] == d) return true; return false; }
    void setOpened(fs::Node* d, bool on) {
        for (int i = 0; i < nopened; ++i) if (opened[i] == d) { if (!on) opened[i] = opened[--nopened]; return; }
        if (on && nopened < MAX_OPEN) opened[nopened++] = d;
    }
    static bool codeFile(const char* n) {
        return hasExt(n, ".ys") || hasExt(n, ".py") || hasExt(n, ".c") || hasExt(n, ".txt") || hasExt(n, ".h") || hasExt(n, ".js") ||
               hasExt(n, ".ini") || hasExt(n, ".json") || hasExt(n, ".md") || hasExt(n, ".css") || hasExt(n, ".html");
    }

    // Папки сначала, внутри по имени.
    int sortedKids(fs::Node* d, fs::Node** out, int cap) {
        fs::list(d);
        int n = 0;
        for (fs::Node* c = d->firstChild; c && n < cap; c = c->nextSibling) {
            if (c->name[0] == '.' || (c->flags & fs::NF_HIDDEN)) continue;
            if (c->isDir || codeFile(c->name)) out[n++] = c;
        }
        for (int i = 1; i < n; ++i) {
            fs::Node* x = out[i]; int j = i - 1;
            auto less = [](fs::Node* a, fs::Node* b) { return a->isDir != b->isDir ? a->isDir : strcmp(a->name, b->name) < 0; };
            while (j >= 0 && less(x, out[j])) { out[j + 1] = out[j]; --j; }
            out[j + 1] = x;
        }
        return n;
    }

    void addRows(fs::Node* d, int depth) {
        fs::Node* kids[128];
        int n = sortedKids(d, kids, 128);
        for (int i = 0; i < n && nfiles < MAX_ROWS; ++i) {
            rows[nfiles++] = TreeRow{ kids[i], depth };
            if (kids[i]->isDir && isOpened(kids[i]) && depth < 8) addRows(kids[i], depth + 1);
        }
    }

    void rescan() {
        nfiles = 0;
        if (!root) root = dir;
        if (root) addRows(root, 0);
        files->selected = -1;
        for (int i = 0; i < nfiles; ++i) { char fp[256]; fs::pathOf(rows[i].node, fp, sizeof(fp)); if (path[0] && strcmp(fp, path) == 0) files->selected = i; }
        files->invalidate();
    }

    // Открыть все папки над файлом, чтобы он был виден в дереве.
    void revealInTree(fs::Node* f) {
        if (!root) return;
        bool under = false;
        for (fs::Node* p = f ? f->parent : nullptr; p; p = p->parent) if (p == root) under = true;
        if (!under) { root = f && f->parent ? f->parent : root; nopened = 0; }
        for (fs::Node* p = f ? f->parent : nullptr; p && p != root; p = p->parent) setOpened(p, true);
    }

    void treeClick(int i) {
        if (i < 0 || i >= nfiles) return;
        fs::Node* f = rows[i].node;
        if (f->isDir) { setOpened(f, !isOpened(f)); rescan(); files->selected = i; return; }
        char fp[256]; fs::pathOf(f, fp, sizeof(fp));
        if (strcmp(fp, path) == 0) return;
        load(fp);
    }

    void paintFile(Painter& p, int i, Rect r, bool sel, bool hov) {
        const Theme& t = theme();
        const Fonts& F = fonts();
        fs::Node* f = rows[i].node;
        if (sel) p.fill(r, t.selected);
        else if (hov) p.fill(r, t.hover);
        for (int d = 1; d <= rows[i].depth; ++d) p.vline(r.x + 4 + d * 14, r.y, r.h, withAlpha(t.text, 24));
        int ind = 8 + rows[i].depth * 14;
        r = Rect(r.x + ind, r.y, r.w - ind, r.h);
        if (f->isDir) {
            p.iconCentered(isOpened(f) ? "chevron-down" : "chevron-right", 12, Rect(r.x, r.y, 16, r.h), t.textDim);
            p.iconCentered(isOpened(f) ? "folder-open" : "folder", 16, Rect(r.x + 18, r.y, 18, r.h), t.textDim);
        } else fileBadge(p, f->name, Rect(r.x + 14, r.y, 24, r.h));
        p.textIn(Rect(r.x + 42, r.y, r.w - 46, r.h), f->name, sel ? F.bodyMed : F.body, t.text, AL_LEFT | AL_VCENTER | AL_ELLIPSIS);
    }

    // Метка языка цветными буквами, без плашки: строк в дереве много, плашки рябят.
    void fileBadge(Painter& p, const char* name, Rect r) {
        bool d = look.dark;
        const char* tag = nullptr; u32 c = 0;
        if (hasExt(name, ".c")) { tag = "C"; c = d ? 0x6FA8F5 : 0x1F5FBF; }
        else if (hasExt(name, ".h")) { tag = "H"; c = d ? 0xC6A0EE : 0x7440B5; }
        else if (hasExt(name, ".js")) { tag = "JS"; c = d ? 0xE6C34F : 0x8A6500; }
        else if (hasExt(name, ".ys")) { tag = "Ы"; c = d ? 0xF0745F : 0xC23B28; }
        else if (hasExt(name, ".py") || hasExt(name, ".mpy")) { tag = "PY"; c = d ? 0x5FB8D8 : 0x1C6A8A; }
        if (tag) p.textIn(r, tag, font(11, 800), rgb(c), AL_CENTER | AL_VCENTER);
        else p.iconCentered("file-text", 14, r, look.textDim);
    }

    void paintSymbol(Painter& p, int i, Rect r, bool sel, bool hov) {
        const Theme& t = theme();
        if (sel) p.fill(r, t.selected);
        else if (hov) p.fill(r, t.hover);
        // Отступ объявления в тексте - его вложенность: метод стоит под классом.
        int o = syms[i].offset, sp = 0;
        const char* s = ed->text();
        while (o + sp < ed->length() && s[o + sp] == ' ') ++sp;
        int x = r.x + 12 + imin(sp / 4, 6) * 14;
        p.iconCentered("braces", 14, Rect(x, r.y, 16, r.h), t.info);
        char ln[12]; numTo(syms[i].line, ln);
        p.textIn(Rect(x + 22, r.y, r.right() - x - 66, r.h), syms[i].name, fonts().body, t.text, AL_LEFT | AL_VCENTER | AL_ELLIPSIS);
        p.textIn(Rect(r.right() - 44, r.y, 34, r.h), ln, fonts().small, t.textFaint, AL_RIGHT | AL_VCENTER);
    }

    static void numTo(int v, char* out) {
        char tt[12]; int q = 0, k = 0;
        do { tt[q++] = (char)('0' + v % 10); v /= 10; } while (v);
        while (q) out[k++] = tt[--q];
        out[k] = 0;
    }

    void updateSymbols() {
        symsAt = 0;
        nsyms = syms ? npOutline(ed->text(), ed->length(), lang == L_YS || lang == L_PY ? OUT_PY : OUT_CODE, syms, MAX_SYMS) : 0;
        caretMoved();
        outline->invalidate();
    }

    // Объявление, внутри которого стоит курсор: для полосы пути и списка структуры.
    int symbolAtCaret() const {
        int at = -1;
        for (int i = 0; i < nsyms && syms[i].offset <= ed->caret(); ++i) at = i;
        return at;
    }

    void caretMoved() {
        int at = symbolAtCaret();
        if (outline->selected != at) { outline->selected = at; outline->invalidate(); }
        invalidate(Rect(0, clientH() - STATUS_H, clientW(), STATUS_H));
        invalidate(Rect(ed->r.x, TOOL_H + TABS_H, clientW() - ed->r.x, CRUMB_H));
        mini->invalidate();
    }

    const char* fileName() {
        if (!path[0]) return lang == L_C ? "без имени.c" : lang == L_JS ? "без имени.js" : lang == L_PY ? "без имени.py" : "без имени.ys";
        const char* s = path; for (const char* c = path; *c; ++c) if (*c == '/') s = c + 1;
        return s;
    }

    void updateTitle() {
        symsAt = wm::nowMs();
        char t[200]; int k = 0;
        if (ed->modified) { t[k++] = (char)0xE2; t[k++] = (char)0x97; t[k++] = (char)0x8F; t[k++] = ' '; }
        for (const char* c = fileName(); *c && k < 150; ++c) t[k++] = *c;
        for (const char* c = " - ЫвакIDE"; *c; ++c) t[k++] = *c;
        t[k] = 0;
        setTitle(t);
    }

    void setStatus(const char* s, int kind) { scopy(status, s, sizeof(status)); statusKind = kind; invalidate(Rect(0, clientH() - STATUS_H, clientW(), STATUS_H)); }

    void applyLang() {
        paintedLook();
        ide_look::paintCode(ed, look.dark);
        if (lang == L_PY) ed->highlighter = [](const char* s, int n, u8* cls) { highlightPython(s, n, cls); };
        else if (lang == L_JS) ed->highlighter = [](const char* s, int n, u8* cls) { highlightJs(s, n, cls); };
        else if (lang == L_C) ed->highlighter = [](const char* s, int n, u8* cls) { highlightC(s, n, cls); };
        else ed->highlighter = [](const char* s, int n, u8* cls) { highlightYScript(s, n, cls); };
        mini->highlight = lang == L_PY ? highlightPython : lang == L_JS ? highlightJs : lang == L_C ? highlightC : highlightYScript;
        updateSymbols();
        layout();
        ed->invalidate();
        invalidate();
    }

    void setLang(int l) { lang = l; applyLang(); }

    static int langOf(const char* p) {
        return hasExt(p, ".c") || hasExt(p, ".h") ? L_C : hasExt(p, ".js") ? L_JS : hasExt(p, ".py") ? L_PY : L_YS;
    }

    // --- Вкладки ---
    void stashCur() {
        Doc& d = docs[cur];
        scopy(d.path, path, sizeof(d.path));
        if (d.text) freeBytes(d.text);
        d.len = ed->length();
        d.text = static_cast<char*>(allocBytes((u64)d.len + 1));
        if (d.text) { memcpy(d.text, ed->text(), (u64)d.len); d.text[d.len] = 0; } else d.len = 0;
        d.modified = ed->modified;
        d.caret = ed->caret();
        d.lang = lang;
        d.nbps = ed->nbreaks;
        memcpy(d.bps, ed->breaks, sizeof(int) * (u64)ed->nbreaks);
    }

    void showDoc(int i) {
        cur = i;
        Doc& d = docs[i];
        scopy(path, d.path, sizeof(path));
        ed->setText(d.text ? d.text : "", d.len);
        ed->clearUndo();
        ed->modified = d.modified;
        ed->setCaret(d.caret < d.len ? d.caret : 0);
        ed->scrollToCaret();
        lang = d.lang;
        ed->nmarks = 0;
        ed->nbreaks = d.nbps;
        memcpy(ed->breaks, d.bps, sizeof(int) * (u64)d.nbps);
        ed->execLine = 0;
        if (path[0]) { fs::Node* f = fs::resolve(path, nullptr); if (f && f->parent) dir = f->parent; }
        applyLang();
        rescan();
        updateTitle();
        setFocus(ed);
        invalidate();
    }

    void switchTab(int i) {
        if (i < 0 || i >= ndocs || i == cur) return;
        stashCur();
        showDoc(i);
    }

    // Новая вкладка под файл: пустая безымянная переиспользуется.
    bool openSlot() {
        if (!path[0] && !ed->modified && ed->length() == 0) return true;
        if (ndocs >= MAX_DOCS) { setStatus("Открыто 12 вкладок: закройте лишние (Ctrl+W)", 2); return false; }
        stashCur();
        cur = ndocs++;
        docs[cur] = Doc{ {}, nullptr, 0, false, 0, lang };
        return true;
    }

    void dropDoc(int i) {
        if (docs[i].text) freeBytes(docs[i].text);
        for (int k = i; k + 1 < ndocs; ++k) docs[k] = docs[k + 1];
        --ndocs;
        docs[ndocs] = Doc{ {}, nullptr, 0, false, 0, L_YS };
        if (!ndocs) { ndocs = 1; docs[0] = Doc{ {}, nullptr, 0, false, 0, lang }; }
        showDoc(i < ndocs ? i : ndocs - 1);
    }

    void closeTab(int i) {
        if (i < 0 || i >= ndocs) return;
        if (i != cur) switchTab(i);
        Ide* self = this;
        askSave([self]() { self->dropDoc(self->cur); });
    }

    void newFile() {
        if (!openSlot()) return;
        path[0] = 0;
        ed->setText("", 0);
        ed->clearUndo();
        ed->modified = false;
        rescan();
        updateTitle();
        setFocus(ed);
    }

    int onDragOver(int, int, const DragData& d) override {
        if (d.count != 1) return DROP_NONE;
        fs::Node* f = fs::lookup(d.paths[0], nullptr);
        return f && !f->isDir ? DROP_OPEN : DROP_NONE;
    }
    void onDrop(int, int, const DragData& d, int) override { load(d.paths[0]); requestFocus(); }

    void load(const char* p) {
        fs::Node* f = fs::resolve(p, nullptr);
        if (f && f->isDir && js::isAppPath(f->name)) { fs::list(f); f = fs::find(f, "main.js"); }
        if (!f || f->isDir) { setStatus("Файл не найден", 2); return; }
        char want[256]; fs::pathOf(f, want, sizeof(want));
        for (int i = 0; i < ndocs; ++i) {
            const char* dp = i == cur ? path : docs[i].path;
            if (dp[0] && !strcmp(dp, want)) { switchTab(i); return; }
        }
        if (!openSlot()) return;
        fs::load(f);
        ed->setText(f->data ? f->data : "", (int)f->size);
        ed->clearUndo();
        ed->modified = false;
        ed->nbreaks = 0; ed->execLine = 0;
        fs::pathOf(f, path, sizeof(path));
        if (f->parent && f->parent != dir) dir = f->parent;
        lang = langOf(path);
        applyLang();
        nprobs = 0; applyMarks();
        revealInTree(f);
        rescan();
        invalidate();
        updateTitle();
        addRecent(path);
        setStatus("Открыт файл", 0);
        setFocus(ed);
    }

    void save(bool as, Fn<void()> then) {
        if (!path[0] || as) {
            Ide* self = this;
            after = then;
            char def[64]; scopy(def, fileName(), 64);
            fileDialog(this, FD_SAVE, "Сохранить как", dirPath(), def, [self](const char* p) {
                scopy(self->path, p, sizeof(self->path));
                self->save(false, self->after);
            });
            return;
        }
        fs::Node* f = fs::resolve(path, nullptr);
        if (!f) f = fs::writePath(path, "", 0);
        if (!f || f->isDir || !fs::write(f, ed->text(), (u64)ed->length(), false)) { setStatus("Не удалось сохранить", 2); return; }
        ed->modified = false;
        docs[cur].modified = false;
        if (f->parent) dir = f->parent;
        revealInTree(f);
        invalidate();
        if (hasExt(path, ".c") || hasExt(path, ".ys") || hasExt(path, ".js") || hasExt(path, ".py")) { lang = langOf(path); applyLang(); }
        rescan();
        updateTitle();
        addRecent(path);
        setStatus("Сохранено", 1);
        autoCheckPython();
        if (then) then();
    }

    void askSave(Fn<void()> then) {
        if (!ed->modified) { if (then) then(); return; }
        Ide* self = this;
        after = then;
        char msg[160]; scopy(msg, "Сохранить изменения в \"", 160); int l = (int)strlen(msg); scopy(msg + l, fileName(), 160 - l); l = (int)strlen(msg); scopy(msg + l, "\"?", 160 - l);
        messageBox(this, "ЫвакIDE", msg, "Сохранить|Не сохранять|Отмена", DLG_QUESTION, [self](int r) {
            if (r == 0) self->save(false, self->after);
            else if (r == 1) { self->ed->modified = false; if (self->after) self->after(); }
        });
    }

    // Закрытие окна спрашивает про каждую изменённую вкладку по очереди.
    bool onCloseRequest() override {
        if (closing) return true;
        for (int i = 0; i < ndocs; ++i) {
            bool mod = i == cur ? ed->modified : docs[i].modified;
            if (!mod) continue;
            switchTab(i);
            Ide* self = this;
            askSave([self]() { self->docs[self->cur].modified = false; self->close(); });
            return false;
        }
        return true;
    }

    void out(const char* s, int n) {
        if (n < 0) n = (int)strlen(s);

        if (con->length() > 60000) { con->setText(con->text() + 30000, con->length() - 30000); }
        con->setCaret(con->length());
        bool ro = con->readOnly; con->readOnly = false;
        con->insertText(s, n);
        con->readOnly = ro;
        con->clearUndo();
        con->scrollToCaret();
    }
    void outLine(const char* s) { out(s, -1); out("\n", 1); }

    char* source() {
        int n = ed->length();
        char* b = (char*)allocBytes((u64)n + 1);
        if (!b) return nullptr;
        memcpy(b, ed->text(), (u64)n); b[n] = 0;
        return b;
    }

    void check() {
        con->setText("", 0);
        char* src = source();
        if (!src) return;
        bool ok = lang == L_C ? cc::check(src, ideOut) : lang == L_JS ? js::checkSource(src, ideOut)
                : lang == L_PY ? python::check(src, strlen(src), fileName(), ideOut) : lang::check(src, ideOut);
        freeBytes(src);
        collectProblems();
        if (ok) { outLine("Ошибок нет."); setStatus("Проверка пройдена", 1); }
        else { setStatus(nprobs ? "Есть ошибки, см. Проблемы" : "Есть ошибки, см. вывод", 2); if (nprobs) setBottom(1); }
    }

    void run() {
        if (running) { setStatus("Программа уже работает", 2); return; }
        setBottom(0);
        con->setText("", 0);
        char* src = source();
        if (!src) return;
        if (lang == L_JS) {
            char name[96]; appName(name, sizeof(name));
            Window* w = js::runFromEditor(src, name, dirPath(), appIcon(), ideOut);
            setStatus(w ? "Приложение запущено" : "Программа закончила работу", w ? 1 : 0);
            freeBytes(src);
            return;
        }
        if (lang == L_PY) {
            runPython(src, ed->nbreaks ? python::RUN_DEBUG : python::RUN);
            freeBytes(src);
            invalidate();
            return;
        }
        if (lang == L_C) {
            u8* bin = nullptr; u64 size = 0;
            if (!cc::compile(src, &bin, &size, ideOut)) { collectProblems(); if (nprobs) setBottom(1); setStatus("Ошибка компиляции", 2); freeBytes(src); return; }
            nprobs = 0;

            setProgramOutput(ideProgOut);
            cSlot = process::launch(path[0] ? fileName() : "program", bin, size);
            if (cSlot < 0) { setProgramOutput(nullptr); setStatus("Нет свободного слота для программы", 2); }
            else { running = true; cStarted = false; cLaunchMs = wm::nowMs(); setStatus("Выполняется (кольцо 3)", 0); outLine("[собрано ЫвакCC, запущено в кольце 3]"); }
        } else {
            // import ищет модули рядом с открытым файлом.
            char dir[256] = "/";
            if (path[0]) { int cut = 0; for (int i = 0; path[i]; ++i) if (path[i] == '/') cut = i; for (int i = 0; i < cut && i < 255; ++i) dir[i] = path[i]; dir[cut > 0 ? cut : 1] = 0; }
            lang::setBaseDir(dir);
            startScript(src, 2, ideOut);
            if (lang::active()) { running = true; setStatus("Выполняется", 0); }
            else { collectProblems(); if (nprobs) setBottom(1); setStatus("Ошибка - см. Проблемы", 2); }
        }
        freeBytes(src);
        invalidate();
    }

    // Папка файла: import и open() в Python берут файлы рядом с программой.
    void fileDir(char* dir, int cap) {
        scopy(dir, "/", cap);
        if (!path[0]) { if (const char* d = dirPath()) scopy(dir, d, cap); return; }
        int cut = 0; for (int i = 0; path[i]; ++i) if (path[i] == '/') cut = i;
        for (int i = 0; i < cut && i < cap - 1; ++i) dir[i] = path[i];
        dir[cut > 0 ? (cut < cap - 1 ? cut : cap - 1) : 1] = 0;
    }

    void runPython(const char* src, int mode) {
        char d[256]; fileDir(d, sizeof(d));
        if (mode == python::RUN_DEBUG) python::setBreakpoints(ed->breaks, ed->nbreaks);
        if (!python::start(src, strlen(src), fileName(), d, mode)) { setStatus("Python уже занят другой программой", 2); return; }
        nprobs = 0;
        running = true;
        pyRun = true;
        pyDebug = mode == python::RUN_DEBUG;
        pausedAt = 0;
        if (pyDebug) { dbgView->setText("", 0); setStatus("Отладка: программа идёт до точки останова", 0); return; }
        setStatus(mode == python::RUN_NATIVE ? "Python выполняется (машинный код)" : "Python выполняется", 0);
    }

    // Сборка .py в .mpy рядом с файлом: байт-код или машинный код x86-64.
    void buildMpy(bool native) {
        if (lang != L_PY) { setStatus("Собрать в .mpy можно только программу на Ыпитоне", 2); return; }
        if (!path[0]) { setStatus("Сначала сохраните файл", 2); return; }
        char out[256]; scopy(out, path, sizeof(out));
        int l = (int)strlen(out);
        if (l > 3 && hasExt(out, ".py")) out[l - 3] = 0;
        scat(out, ".mpy", sizeof(out));
        con->setText("", 0);
        char* src = source();
        if (!src) return;
        bool ok = python::compile(src, strlen(src), fileName(), out, native, ideOut);
        freeBytes(src);
        collectProblems();
        if (ok) {
            fs::Node* f = fs::resolve(out, nullptr);
            char line[320]; scopy(line, native ? "Собрано в машинный код x86-64: " : "Собрано в байт-код: ", sizeof(line));
            scat(line, out, sizeof(line));
            if (f) { scat(line, " (", sizeof(line)); char n[24]; { u64 v = fs::sizeOf(f); int q = 0; char t[24]; do { t[q++] = (char)('0' + v % 10); v /= 10; } while (v); for (int k = 0; k < q; ++k) n[k] = t[q - 1 - k]; n[q] = 0; } scat(line, n, sizeof(line)); scat(line, " байт)", sizeof(line)); }
            outLine(line);
            outLine("Запуск: двойной щелчок по файлу в Файлах или python <файл>.mpy в терминале.");
            setStatus("Собрано", 1);
            rescan();
        } else { if (nprobs) setBottom(1); setStatus("Ошибка сборки, см. Проблемы", 2); }
    }

    bool inApp() { return dir && js::isAppPath(dir->name); }

    void appName(char* out, int cap) {
        if (inApp()) {
            scopy(out, dir->name, cap);
            int l = (int)strlen(out);
            if (l > 5) out[l - 5] = 0;
            return;
        }
        scopy(out, fileName(), cap);
        int l = (int)strlen(out);
        if (l > 3 && hasExt(out, ".js")) out[l - 3] = 0;
    }

    const char* appIcon() {
        static char ic[32];
        ic[0] = 0;
        if (!inApp()) return "app-hello";
        fs::Node* ini = fs::find(dir, "app.ini");
        if (ini && fs::load(ini) && ini->data) {
            const char* s = ini->data;
            for (u64 i = 0; i + 5 < ini->size; ++i) if (!strncmp(s + i, "icon=", 5) && (i == 0 || s[i - 1] == '\n')) {
                int k = 0; i += 5;
                while (i < ini->size && s[i] != '\n' && s[i] != '\r' && k < 31) ic[k++] = s[i++];
                ic[k] = 0;
                break;
            }
        }
        return ic[0] ? ic : "app-hello";
    }

    void newAppMenu() {
        Ide* self = this;
        MenuItem mi[IDE_TEMPLATE_COUNT];
        for (int i = 0; i < IDE_TEMPLATE_COUNT; ++i)
            mi[i] = MenuItem{ IDE_TEMPLATES[i].menu, IDE_TEMPLATES[i].menuIcon, nullptr, i, false, false };
        Point sp = toScreen(8, TOOL_H);
        showMenu(this, sp.x, sp.y, mi, IDE_TEMPLATE_COUNT, [self](int id) { self->newApp(id); }, 200, &look);
    }

    void newApp(int t) {
        fs::Node* pd = projectsDir();
        if (!pd || t < 0 || t >= IDE_TEMPLATE_COUNT) return;
        char nm[96];
        const IdeTemplate& tp = IDE_TEMPLATES[t];
        fs::uniqueName(pd, tp.name, ".yapp", nm, sizeof(nm));
        fs::Node* d = fs::mkdir(pd, nm);
        if (!d) { setStatus("Не удалось создать папку", 2); return; }
        char ini[320], title[96];
        scopy(title, nm, sizeof(title)); title[strlen(title) - 5] = 0;
        scopy(ini, "name=", sizeof(ini)); scat(ini, title, sizeof(ini));
        scat(ini, "\nicon=", sizeof(ini)); scat(ini, tp.appIcon, sizeof(ini));
        scat(ini, "\nmain=main.js\nversion=1.0\n", sizeof(ini));
        scat(ini, tp.ini, sizeof(ini));
        writeAll(d, "app.ini", ini, (int)strlen(ini));
        writeAll(d, "main.js", tp.src, (int)strlen(tp.src));
        char p[256]; fs::pathOf(d, p, sizeof(p)); scat(p, "/main.js", sizeof(p));
        load(p);
        setStatus("Создано в Проектах. F5 запускает", 1);
    }

    void install() {
        if (!inApp()) { setStatus("Установить можно только приложение (.yapp)", 2); return; }
        Ide* self = this;
        save(false, [self]() {
            char p[256], nm[96]; fs::pathOf(self->dir, p, sizeof(p));
            if (js::installApp(p, nm, sizeof(nm))) { self->setStatus("Установлено", 1); notify("Приложение установлено", "Оно в Пуске, в \"Моих приложениях\".", "download", N_OK); }
            else self->setStatus("Не удалось установить", 2);
        });
    }

    void stop() {
        if (lang::active() && scriptSink() == 2) lang::stop();
        if (cSlot >= 0 && process::slotRunning(cSlot)) process::kill(cSlot);
        if (python::active()) { python::stop(); setStatus("Останавливаю...", 0); return; }
        finish("Остановлено");
    }

    void finish(const char* why) {
        if (!running) return;
        running = false;
        if (pyDebug) { pyDebug = false; pausedAt = 0; ed->execLine = 0; ed->invalidate(); }
        cSlot = -1;
        setProgramOutput(nullptr);
        out("\n", 1);
        outLine(why);
        setStatus(why, 0);
        input->setText("");
        invalidate();
    }

    void sendInput() {
        bool py = pyRun && python::waitingInput();
        if (!py && (!lang::active() || !lang::waitingInput())) return;
        const char* v = input->value();
        out(v, -1); out("\n", 1);
        if (py) python::provideInput(v); else lang::provideInput(v);
        input->setText("");
    }

    void onTimer() override {
        Form::onTimer();
        if (pyRun) python::drain(ideProgOut);
        if (pyRun && pyDebug) debugTick();
        if (running) {
            bool alive;
            if (pyRun) {
                alive = python::active();
                if (!alive) {
                    pyRun = false;
                    int r = python::lastResult();
                    if (r == 1) { collectProblems(); if (nprobs) setBottom(1); }
                    finish(r == 1 ? "[программа упала с ошибкой]" : r == 2 ? "[остановлено]" : "[программа завершилась]");
                    if (r == 1) setStatus(nprobs ? "Ошибка, см. Проблемы" : "Ошибка, см. вывод", 2);
                    return;
                }
            } else if (lang == L_C) {
                bool r = cSlot >= 0 && process::slotRunning(cSlot);
                if (r) cStarted = true;

                alive = r || (!cStarted && wm::nowMs() - cLaunchMs < 5000);
            } else alive = lang::active() && scriptSink() == 2;
            if (!alive) {
                bool fell = lang == L_C && process::slotCrashed(cSlot);
                finish(fell ? "[программа упала с ошибкой]" : "[программа завершилась]");
                if (fell) setStatus("Программа упала, подробности в dmesg", 2);
            }
        }
        bool wantInput = running && ((lang == L_YS && lang::waitingInput()) || (pyRun && python::waitingInput()));
        if (symsAt && wm::nowMs() >= symsAt) updateSymbols();
        if (input->enabled != wantInput) {
            input->enabled = wantInput;
            if (wantInput) setBottom(0); else layout();     // поле ввода живёт на вкладке "Вывод"
            if (wantInput) setFocus(input);
            input->invalidate();
        }
        if (shownRunning != running) { shownRunning = running; invalidate(); }
    }
    bool shownRunning = false;

    // Палитра пересобирается, только если сменили схему IDE или тему стола.
    void paintedLook() {
        bool dark = lookMode == ide_look::SYSTEM ? theme().dark : lookMode == ide_look::DARK;
        if (lookDark == (int)dark && lookGen == themeGeneration()) return;
        lookDark = dark;
        lookGen = themeGeneration();
        look = ide_look::make(theme(), dark);
        ide_look::paintCode(ed, dark);
    }
    void setLook(int mode) {
        lookMode = mode;
        setCfgInt("ide.look", mode);
        paintedLook();
        layout();
        invalidate();
    }

    void addHot(Rect r, int id, const char* hint) { if (nhots < MAX_HOTS) hots[nhots++] = Hot{ r, id, hint }; }
    const Hot* hot(int id) const { for (int i = 0; i < nhots; ++i) if (hots[i].id == id) return &hots[i]; return nullptr; }
    static const Face* uiFont() { return fonts().bodyMed; }

    const char* langName() const { return lang == L_C ? "Си" : lang == L_JS ? "JavaScript" : lang == L_PY ? "Ыпитон" : "Ыскрипт"; }

    void placeHots() {
        nhots = 0; hotOver = -1;
        int W = clientW(), H = clientH(), x = 6;
        for (int i = 0; i < ide_look::NMENUS; ++i) {
            int w = textWidth(uiFont(), ide_look::MENUS[i].name) + 18;
            addHot(Rect(x, 5, w, TOOL_H - 10), HOT_MENU + i, "");
            x += w;
        }
        int rx = W - 8;
        rx -= 32; addHot(Rect(rx, 4, 32, TOOL_H - 8), HOT_STOP, "Остановить программу: Shift+F5");
        int rw = textWidth(uiFont(), "Запустить") + 42;
        rx -= rw + 4; addHot(Rect(rx, 5, rw, TOOL_H - 10), HOT_RUN, "Запустить: F5. С точками останова - отладка");
        rx -= 36; addHot(Rect(rx, 4, 32, TOOL_H - 8), HOT_CHECK, "Проверить код: F7");
        int room = rx - x - 32, pw = imin(420, room);
        if (pw >= 150) addHot(Rect(x + 16 + (room - pw) / 2, 6, pw, TOOL_H - 12), HOT_PALETTE, "Файл проекта: Ctrl+P. Команда: Ctrl+Shift+P");

        static const char* const SIDE_HINT[NSIDES] = { "Файлы проекта: Ctrl+Shift+E", "Поиск по проекту: Ctrl+Shift+F", "Структура файла: Ctrl+Shift+O" };
        for (int i = 0; i < NSIDES; ++i) addHot(Rect(0, TOOL_H + 4 + i * 46, ACT_W, 46), HOT_SIDE + i, SIDE_HINT[i]);
        addHot(Rect(0, H - STATUS_H - 46, ACT_W, 46), HOT_THEME, "Тёмная или светлая схема");
        addHot(Rect(0, H - STATUS_H - 92, ACT_W, 46), HOT_CMD, "Терминал в папке проекта");
        if (sideOpen && side == SIDE_FILES) {
            int sx = ACT_W + sideW - 32;
            addHot(Rect(sx, TOOL_H + 4, 26, 26), HOT_REFRESH, "Перечитать папку");
            addHot(Rect(sx - 28, TOOL_H + 4, 26, 26), HOT_OPEN, "Открыть файл: Ctrl+O");
            addHot(Rect(sx - 56, TOOL_H + 4, 26, 26), HOT_NEW, "Новый файл: Ctrl+N");
        }
        if (botOpen) {
            int by = H - STATUS_H - botH() + 4;
            addHot(Rect(W - 34, by, 26, 26), HOT_HIDE, "Убрать панель: Ctrl+J");
            if (bottomTab == 0) addHot(Rect(W - 64, by, 26, 26), HOT_CLEAR, "Очистить вывод");
        }
        int sy = H - STATUS_H + 1, sh = STATUS_H - 1, r = W - 8;
        int w = textWidth(fonts().small, langName()) + 20;
        r -= w; addHot(Rect(r, sy, w, sh), HOT_LANG, "Язык файла");
        r -= 190 + textWidth(fonts().small, "UTF-8"); addHot(Rect(r, sy, 130, sh), HOT_POS, "Перейти к строке: Ctrl+G");
        addHot(Rect(6, sy, 56, sh), HOT_PROBS, "Проблемы в коде");
    }

    int botH() const {
        int body = clientH() - TOOL_H - STATUS_H;
        return iclamp(conH ? conH : body * 30 / 100, BOT_MIN, imax(BOT_MIN, body - 200));
    }

    void layout() override {
        int W = clientW(), H = clientH(), yb = H - STATUS_H;
        int ex = ACT_W + (sideOpen ? sideW : 0) + 1, ew = W - ex;
        Rect sr(ACT_W + 1, TOOL_H + SIDE_HEAD, sideW - 2, yb - TOOL_H - SIDE_HEAD - 4);
        files->setRect(sr);
        outline->setRect(sr);
        fProj->setRect(Rect(sr.x + 8, sr.y + 2, sr.w - 16, 32));
        searchList->setRect(Rect(sr.x, sr.y + 42, sr.w, sr.h - 42));
        files->visible = sideOpen && side == SIDE_FILES;
        fProj->visible = searchList->visible = sideOpen && side == SIDE_SEARCH;
        outline->visible = sideOpen && side == SIDE_OUTLINE;

        int bh = botOpen ? botH() : 0, by = yb - bh;
        int fy = TOOL_H + TABS_H + CRUMB_H;
        if (findOpen) {
            int fw = imax(80, (ew - 330) / 2);
            fFind->setRect(Rect(ex + 10, fy + 7, fw, 32));
            fRepl->setRect(Rect(ex + fw + 16, fy + 7, fw, 32));
            bFindNext->setRect(Rect(ex + 2 * fw + 24, fy + 7, 108, 32));
            bReplAll->setRect(Rect(ex + 2 * fw + 138, fy + 7, 140, 32));
            bFindClose->setRect(Rect(ex + ew - 40, fy + 7, 32, 32));
            fy += FIND_H;
        }
        fFind->visible = fRepl->visible = bFindNext->visible = bReplAll->visible = bFindClose->visible = findOpen;
        mini->visible = miniOn && ew > 640;
        int mw = mini->visible ? MINI_W : 0;
        ed->setRect(Rect(ex, fy, ew - mw, by - fy));
        mini->setRect(Rect(W - MINI_W, fy, MINI_W, by - fy));

        Rect br(ex, by + BOT_HEAD, ew, imax(0, bh - BOT_HEAD));
        bool ask = input->enabled;
        con->setRect(Rect(br.x, br.y, br.w, br.h - (ask ? INPUT_H + 10 : 0)));
        input->setRect(Rect(br.x + 10, br.bottom() - INPUT_H - 6, br.w - 20, INPUT_H));
        probList->setRect(br);
        dbgView->setRect(br);
        con->visible = botOpen && bottomTab == 0;
        input->visible = con->visible && ask;
        probList->visible = botOpen && bottomTab == 1;
        dbgView->visible = botOpen && bottomTab == 3;
        placeHots();
        pop->hide();
    }

    // Значок-кнопка окна: подложка появляется под курсором.
    void iconHot(Painter& p, int id, const char* icon, int size, Color c, bool on = false) {
        const Hot* h = hot(id);
        if (!h) return;
        if (on || (hotOver >= 0 && &hots[hotOver] == h)) p.fillRound(h->r.inset(1), 4, look.hover);
        p.iconCentered(icon, size, h->r, c);
    }
    bool over(int id) const { return hotOver >= 0 && hots[hotOver].id == id; }

    void paintTop(Painter& p) {
        const Theme& t = look;
        p.fill(Rect(0, 0, clientW(), TOOL_H), t.window);
        for (int i = 0; i < ide_look::NMENUS; ++i) {
            const Hot* h = hot(HOT_MENU + i);
            if (over(HOT_MENU + i)) p.fillRound(h->r, 4, t.hover);
            p.textIn(h->r, ide_look::MENUS[i].name, uiFont(), t.text, AL_CENTER | AL_VCENTER);
        }
        if (const Hot* h = hot(HOT_PALETTE)) {
            p.fillRound(h->r, 5, over(HOT_PALETTE) ? t.hover : t.card);
            p.strokeRound(h->r, 5, 1, t.border);
            p.icon("search", 14, h->r.x + 10, h->r.y + (h->r.h - 14) / 2, t.textDim);
            p.textIn(Rect(h->r.x + 32, h->r.y, h->r.w - 90, h->r.h), "Файл или команда", fonts().small, t.textDim, AL_LEFT | AL_VCENTER | AL_ELLIPSIS);
            p.textIn(Rect(h->r.right() - 60, h->r.y, 50, h->r.h), "Ctrl+P", fonts().small, t.textFaint, AL_RIGHT | AL_VCENTER);
        }
        iconHot(p, HOT_CHECK, "check", 18, t.text);
        iconHot(p, HOT_STOP, "square", 16, running ? t.danger : t.textFaint);
        const Hot* r = hot(HOT_RUN);
        bool canRun = !running || pausedAt;
        p.fillRound(r->r, 5, !canRun ? t.selected : over(HOT_RUN) ? t.accentHover : t.accent);
        Color fg = canRun ? t.onAccent : t.textDim;
        p.icon("play", 14, r->r.x + 12, r->r.y + (r->r.h - 14) / 2, fg);
        p.textIn(Rect(r->r.x + 32, r->r.y, r->r.w - 38, r->r.h), pausedAt ? "Дальше" : "Запустить", uiFont(), fg, AL_LEFT | AL_VCENTER);
        p.fill(Rect(0, TOOL_H - 1, clientW(), 1), t.border);
    }

    void paintSide(Painter& p) {
        const Theme& t = look;
        int yb = clientH() - STATUS_H;
        p.fill(Rect(0, TOOL_H, ACT_W, yb - TOOL_H), t.window);
        static const char* const ICON[NSIDES] = { "folder", "search", "braces" };
        for (int i = 0; i < NSIDES; ++i) {
            bool on = sideOpen && side == i;
            const Hot* h = hot(HOT_SIDE + i);
            if (on) p.fill(Rect(0, h->r.y + 6, 2, h->r.h - 12), t.accent);
            p.iconCentered(ICON[i], 22, h->r, on || over(HOT_SIDE + i) ? t.text : t.textDim);
        }
        p.iconCentered("terminal", 20, hot(HOT_CMD)->r, over(HOT_CMD) ? t.text : t.textDim);
        p.iconCentered(look.dark ? "sun" : "moon", 20, hot(HOT_THEME)->r, over(HOT_THEME) ? t.text : t.textDim);
        p.fill(Rect(ACT_W, TOOL_H, 1, yb - TOOL_H), t.border);
        if (!sideOpen) return;
        p.fill(Rect(ACT_W + 1, TOOL_H, sideW - 1, yb - TOOL_H), t.sidebar);
        p.fill(Rect(ACT_W + sideW, TOOL_H, 1, yb - TOOL_H), dragging == 1 ? t.accent : t.border);
        const char* title = side == SIDE_FILES ? (root ? root->name : "Проект") : side == SIDE_SEARCH ? "Поиск по проекту" : "Структура файла";
        p.textIn(Rect(ACT_W + 14, TOOL_H, sideW - (side == SIDE_FILES ? 108 : 24), SIDE_HEAD), title, fonts().bodySemi, t.text, AL_LEFT | AL_VCENTER | AL_ELLIPSIS);
        iconHot(p, HOT_NEW, "file-plus", 16, t.textDim);
        iconHot(p, HOT_OPEN, "folder-open", 16, t.textDim);
        iconHot(p, HOT_REFRESH, "rotate-ccw", 15, t.textDim);
    }

    // Путь к файлу от корня проекта и функция, в которой стоит курсор.
    void paintCrumbs(Painter& p) {
        const Theme& t = look;
        Rect r(ed->r.x, TOOL_H + TABS_H, clientW() - ed->r.x, CRUMB_H);
        p.fill(r, t.card);
        const Face* f = fonts().small;
        int x = r.x + 14;
        auto part = [&](const char* s, int n, Color c) {
            char b[128]; int k = 0;
            for (; k < n && s[k] && k < (int)sizeof(b) - 1; ++k) b[k] = s[k];
            b[k] = 0;
            if (x > r.x + 14) { p.iconCentered("chevron-right", 11, Rect(x, r.y, 16, r.h), t.textFaint); x += 18; }
            p.textIn(Rect(x, r.y, imax(0, r.right() - x - 8), r.h), b, f, c, AL_LEFT | AL_VCENTER | AL_ELLIPSIS);
            x += textWidth(f, b) + 2;
        };
        if (!path[0]) part(fileName(), 127, t.textDim);
        char base[256] = "";
        if (root) fs::pathOf(root, base, sizeof(base));
        int bl = (int)strlen(base);
        const char* s = path;
        if (bl > 1 && !strncmp(path, base, (usize)bl) && path[bl] == '/') { part(root->name, 127, t.textDim); s = path + bl; }
        while (*s) {
            while (*s == '/') ++s;
            int n = 0; while (s[n] && s[n] != '/') ++n;
            if (n) part(s, n, t.textDim);
            s += n;
        }
        int at = symbolAtCaret();
        if (at >= 0) part(syms[at].name, NP_NAME, t.text);
    }

    void paintBottom(Painter& p) {
        const Theme& t = look;
        for (Rect& r : bTabR) r = Rect();
        if (!botOpen) return;
        int x = ed->r.x, by = clientH() - STATUS_H - botH();
        p.fill(Rect(x, by, clientW() - x, botH()), t.card);
        p.fill(Rect(x, by, clientW() - x, 1), dragging == 2 ? t.accent : t.border);
        static const char* const NAMES[NBTABS] = { "Вывод", "Проблемы", "", "Отладка" };
        x += 6;
        for (int k = 0; k < NBTABS; ++k) {
            if (k == 2) continue;               // поиск переехал в боковую панель
            bool on = bottomTab == k;
            int tw = textWidth(uiFont(), NAMES[k]), w = tw + 20;
            char n[12] = "";
            if (k == 1 && nprobs) { numTo(nprobs, n); w += textWidth(fonts().small, n) + 18; }
            bTabR[k] = Rect(x, by + 1, w, BOT_HEAD - 1);
            p.textIn(Rect(x + 10, by, tw + 4, BOT_HEAD), NAMES[k], uiFont(), on ? t.text : t.textDim, AL_LEFT | AL_VCENTER);
            if (n[0]) {
                Rect b(x + 16 + tw, by + (BOT_HEAD - 18) / 2, textWidth(fonts().small, n) + 12, 18);
                p.fillRound(b, 9, withAlpha(t.danger, 50));
                p.textIn(b, n, fonts().small, t.danger, AL_CENTER | AL_VCENTER);
            }
            if (on) p.fill(Rect(x + 8, by + BOT_HEAD - 3, w - 16, 2), t.accent);
            x += w;
        }
        if (running) {
            bool waits = pyRun ? python::waitingInput() : lang::waitingInput();
            Color c = pausedAt || waits ? t.warning : t.success;
            p.fillRound(Rect(x + 14, by + BOT_HEAD / 2 - 4, 8, 8), 4, c);
            p.textIn(Rect(x + 28, by, 200, BOT_HEAD), pausedAt ? "на паузе" : waits ? "ждёт ввода" : "выполняется", fonts().small, c, AL_LEFT | AL_VCENTER);
        }
        iconHot(p, HOT_CLEAR, "delete", 15, t.textDim);
        iconHot(p, HOT_HIDE, "chevron-down", 16, t.textDim);
    }

    void paintStatus(Painter& p) {
        const Theme& t = look;
        const Face* f = fonts().small;
        int W = clientW(), y = clientH() - STATUS_H;
        p.fill(Rect(0, y, W, STATUS_H), t.window);
        p.fill(Rect(0, y, W, 1), t.border);
        static constexpr int BAR[] = { HOT_PROBS, HOT_POS, HOT_LANG };
        for (int id : BAR) if (over(id)) p.fill(hot(id)->r, t.hover);
        char n[12]; numTo(nprobs, n);
        const Rect& pr = hot(HOT_PROBS)->r;
        p.iconCentered(nprobs ? "x" : "circle-check", 14, Rect(pr.x + 6, pr.y, 16, pr.h), nprobs ? t.danger : t.textDim);
        p.textIn(Rect(pr.x + 28, pr.y, 30, pr.h), n, f, t.textDim, AL_LEFT | AL_VCENTER);
        const Rect& ps = hot(HOT_POS)->r;
        // Под курсором кнопка: вместо состояния пишем, что она делает.
        const char* hint = hotOver >= 0 ? hots[hotOver].hint : "";
        Color sc = hint[0] ? t.textDim : statusKind == 2 ? t.danger : statusKind == 1 ? t.success : t.textDim;
        p.textIn(Rect(pr.right() + 10, y + 1, imax(0, ps.x - pr.right() - 20), STATUS_H - 1), hint[0] ? hint : status, f, sc, AL_LEFT | AL_VCENTER | AL_ELLIPSIS);
        int ln, col; ed->caretLineCol(ln, col);
        char pos[64] = "Стр ", v[12];
        scopy(pos, ui::locale::part("Стр "), sizeof(pos));
        numTo(ln, v); scat(pos, v, sizeof(pos)); scat(pos, ", кол ", sizeof(pos)); numTo(col, v); scat(pos, v, sizeof(pos));
        p.textIn(ps, pos, f, t.textDim, AL_CENTER | AL_VCENTER);
        const Rect& lr = hot(HOT_LANG)->r;
        p.textIn(Rect(ps.right() + 6, ps.y, lr.x - ps.right() - 12, ps.h), "UTF-8", f, t.textDim, AL_CENTER | AL_VCENTER);
        p.textIn(lr, langName(), f, t.text, AL_CENTER | AL_VCENTER);
    }

    void paintContent(Painter& p) override {
        paintTop(p);
        paintSide(p);
        paintTabs(p);
        paintCrumbs(p);
        if (findOpen) {
            Rect fr(ed->r.x, ed->r.y - FIND_H, clientW() - ed->r.x, FIND_H);
            p.fill(fr, look.sidebar);
            p.fill(Rect(fr.x, fr.bottom() - 1, fr.w, 1), look.border);
        }
        paintBottom(p);
        paintStatus(p);
    }

    void openDialog() {
        Ide* self = this;
        askSave([self]() { fileDialog(self, FD_OPEN, "Открыть", self->dirPath(), nullptr, [self](const char* p) { self->load(p); }); });
    }

    void showSide(int k) {
        side = k;
        sideOpen = true;
        layout();
        invalidate();
    }

    void openMenu(int i) {
        MenuItem mi[20]; int n = 0;
        for (const signed char* id = ide_look::MENUS[i].ids; *id != -2; ++id) {
            if (*id == -1) { mi[n++] = MenuItem{ nullptr, nullptr, nullptr, 0, false, false }; continue; }
            const Cmd& c = CMDS[(int)*id];
            bool on = (*id == 33 && sideOpen) || (*id == 34 && botOpen) || (*id == 35 && miniOn) || (*id >= 36 && *id <= 38 && lookMode == *id - 36);
            mi[n++] = MenuItem{ c.name, nullptr, c.keys[0] ? c.keys : nullptr, *id, false, on };
        }
        const Rect& r = hot(HOT_MENU + i)->r;
        Point sp = toScreen(r.x, r.bottom() + 2);
        Ide* self = this;
        showMenu(this, sp.x, sp.y, mi, n, [self](int id) { self->runCommand(id); }, 280, &look);
    }

    void langMenu() {
        MenuItem mi[] = { { "Ыскрипт", nullptr, ".ys", L_YS, false, lang == L_YS }, { "Си", nullptr, ".c", L_C, false, lang == L_C },
                          { "JavaScript", nullptr, ".js", L_JS, false, lang == L_JS }, { "Ыпитон", nullptr, ".py", L_PY, false, lang == L_PY } };
        const Rect& r = hot(HOT_LANG)->r;
        Point sp = toScreen(r.x, r.y - 170);
        Ide* self = this;
        showMenu(this, sp.x, sp.y, mi, 4, [self](int id) { self->setLang(id); }, 200, &look);
    }

    void hotClick(int id) {
        if (id >= HOT_MENU && id < HOT_MENU + ide_look::NMENUS) { openMenu(id - HOT_MENU); return; }
        if (id >= HOT_SIDE && id < HOT_SIDE + (int)NSIDES) {
            int k = id - HOT_SIDE;
            if (sideOpen && side == k) { sideOpen = false; layout(); invalidate(); return; }
            if (k == SIDE_SEARCH) projectSearch(); else showSide(k);
            return;
        }
        switch (id) {
            case HOT_PALETTE: openPalette(1); break;
            case HOT_THEME: setLook(look.dark ? ide_look::LIGHT : ide_look::DARK); break;
            case HOT_CMD: runCommand(14); break;
            case HOT_CHECK: check(); break;
            case HOT_RUN: if (pausedAt) python::debugContinue(); else run(); break;
            case HOT_STOP: if (running) stop(); break;
            case HOT_NEW: newFile(); break;
            case HOT_OPEN: openDialog(); break;
            case HOT_REFRESH: rescan(); setStatus("Папка перечитана", 0); break;
            case HOT_CLEAR: con->setText("", 0); break;
            case HOT_HIDE: toggleBottom(); break;
            case HOT_POS: runCommand(10); break;
            case HOT_PROBS: setBottom(1); break;
            case HOT_LANG: langMenu(); break;
        }
    }
    void toggleBottom() { botOpen = !botOpen; layout(); invalidate(); }
    void toggleSide() { sideOpen = !sideOpen; layout(); invalidate(); }

    // Край панели под курсором: 1 - боковая, 2 - нижняя.
    int edgeAt(int x, int y) const {
        constexpr int GRIP = 4;
        if (y > TOOL_H && y < clientH() - STATUS_H && sideOpen && x >= ACT_W + sideW - GRIP && x <= ACT_W + sideW + GRIP) return 1;
        int by = clientH() - STATUS_H - botH();
        if (botOpen && x > ed->r.x && y >= by - GRIP && y <= by + GRIP) return 2;
        return 0;
    }
    int cursorAt(int x, int y) override {
        if (!palOpen) {
            int e = dragging ? dragging : edgeAt(x, y);
            if (e) return e == 1 ? CUR_EW : CUR_NS;
        }
        return Form::cursorAt(x, y);
    }
    // true - событие забрали края панелей или кнопки самого окна.
    bool chromeMouse(const MouseEvent& e) {
        if (dragging) {
            if (e.type == MOUSE_MOVE) {
                if (dragging == 1) sideW = iclamp(e.x - ACT_W, SIDE_MIN, imin(SIDE_MAX, clientW() / 2));
                else conH = iclamp(clientH() - STATUS_H - e.y, BOT_MIN, clientH() - TOOL_H - STATUS_H - 200);
                layout(); invalidate();
            } else if (e.type == MOUSE_UP) {
                setCfgInt(dragging == 1 ? "ide.side" : "ide.bottom", dragging == 1 ? sideW : conH);
                dragging = 0; invalidate();
            }
            return true;
        }
        if (e.type == MOUSE_MOVE || e.type == MOUSE_LEAVE) {
            int at = -1;
            if (e.type == MOUSE_MOVE) for (int i = 0; i < nhots; ++i) if (hots[i].r.contains(e.x, e.y)) at = i;
            if (at != hotOver) {
                if (hotOver >= 0) invalidate(hots[hotOver].r);
                hotOver = at;
                if (at >= 0) invalidate(hots[at].r);
                invalidate(Rect(0, clientH() - STATUS_H, clientW(), STATUS_H));
            }
            return false;
        }
        if (e.type != MOUSE_DOWN || e.button != BTN_LEFT) return false;
        if (int edge = edgeAt(e.x, e.y)) { dragging = edge; invalidate(); return true; }
        for (int i = 0; i < nhots; ++i) if (hots[i].r.contains(e.x, e.y)) { hotClick(hots[i].id); return true; }
        return false;
    }

    // --- Вкладки файлов над редактором ---
    void paintTabs(Painter& p) {
        const Theme& t = look;
        const Fonts& F = fonts();
        Rect strip(ed->r.x, TOOL_H, clientW() - ed->r.x, TABS_H);
        p.fill(strip, t.window);
        p.fill(Rect(strip.x, strip.bottom() - 1, strip.w, 1), t.border);
        int x = strip.x;
        for (int i = 0; i < ndocs; ++i) {
            const char* pth = i == cur ? path : docs[i].path;
            const char* nm = pth;
            for (const char* c = pth; *c; ++c) if (*c == '/') nm = c + 1;
            if (!pth[0]) nm = "без имени";
            int w = imin(230, imax(120, textWidth(F.body, nm) + 72));
            if (x + w > strip.right()) { tabR[i] = Rect(); tabX[i] = Rect(); continue; }
            Rect r(x, strip.y, w, TABS_H);
            tabR[i] = r;
            bool on = i == cur;
            if (on) { p.fill(r, t.card); p.fill(Rect(r.x, r.y, r.w, 2), t.accent); }
            p.fill(Rect(r.right() - 1, r.y, 1, r.h), t.border);
            fileBadge(p, nm, Rect(r.x + 8, r.y, 24, r.h));
            p.textIn(Rect(r.x + 36, r.y, r.w - 64, r.h), nm, F.body, on ? t.text : t.textDim, AL_LEFT | AL_VCENTER | AL_ELLIPSIS);
            bool mod = on ? ed->modified : docs[i].modified;
            tabX[i] = Rect(r.right() - 28, r.y + 7, 20, r.h - 14);
            if (mod) p.fillRound(Rect(tabX[i].x + 6, tabX[i].y + tabX[i].h / 2 - 4, 8, 8), 4, t.text);
            else p.iconCentered("x", 13, tabX[i], on ? t.textDim : t.textFaint);
            x += w;
        }
    }

    // --- Поиск в файле ---
    void openFind(bool replace) {
        if (!findOpen) { findOpen = true; layout(); }
        // Выделенное слово сразу в поле поиска, как в VS Code.
        int a = imin(ed->caret(), ed->anchor()), b = imax(ed->caret(), ed->anchor());
        if (b > a && b - a < 90) {
            char q[96]; int k = 0;
            int i = a;
            while (i < b && (ed->text()[i] == ' ' || ed->text()[i] == '\t')) ++i;
            for (; i < b && ed->text()[i] != '\n'; ++i) q[k++] = ed->text()[i];
            q[k] = 0;
            if (k) fFind->setText(q);
        }
        // Старый запрос выделен целиком: набор сразу его заменяет.
        fFind->selectAll();
        setFocus(replace ? fRepl : fFind);
        invalidate();
    }
    void closeFind() {
        if (!findOpen) return;
        findOpen = false;
        layout();
        setFocus(ed);
        invalidate();
    }
    void findNext(bool back) {
        const char* q = fFind->value();
        if (!q[0]) return;
        if (ed->find(q, !back, true)) { ed->scrollToCaret(); setStatus("Найдено", 0); }
        else setStatus("Не найдено", 2);
    }
    void replaceAll() {
        const char* q = fFind->value();
        if (!q[0]) return;
        int n = ed->replaceAll(q, fRepl->value(), true);
        char m[64]; scopy(m, "Заменено: ", sizeof(m));
        char nb[12]; int v = n, k = 0; char tt[12]; do { tt[k++] = (char)('0' + v % 10); v /= 10; } while (v); int j = 0; while (k) nb[j++] = tt[--k]; nb[j] = 0;
        scat(m, nb, sizeof(m));
        setStatus(m, n ? 1 : 2);
    }

    // --- Переименование во всём проекте (F2) ---
    void renameSymbol() {
        const char* t = ed->text();
        int len = ed->length(), c = ed->caret(), a = c, b = c;
        while (a > 0 && ide::identByte(t[a - 1])) --a;
        while (b < len && ide::identByte(t[b])) ++b;
        if (b <= a || b - a >= (int)sizeof(renameFrom)) { setStatus("Поставьте курсор на имя, которое нужно переименовать", 2); return; }
        memcpy(renameFrom, t + a, (u64)(b - a)); renameFrom[b - a] = 0;
        if (!ide::validIdent(renameFrom)) { setStatus("Под курсором не имя", 2); return; }
        Ide* self = this;
        inputBox(this, "Переименовать во всём проекте", "Новое имя", renameFrom, [self](const char* v) { self->doRename(v); });
    }

    // Новый текст с заменой или nullptr (нечего менять или нет памяти). n - сколько замен.
    char* renamed(const char* src, int len, const char* to, int lg, int& n, int& outLen) {
        int fn = (int)strlen(renameFrom), tn = (int)strlen(to);
        int cap = len + (len / (fn > 0 ? fn : 1) + 1) * (tn > fn ? tn - fn : 0) + 16;
        char* out = static_cast<char*>(allocBytes((u64)cap));
        if (!out) { n = 0; return nullptr; }
        n = ide::renameWord(src, len, renameFrom, to, lg, out, cap);
        if (n <= 0) { freeBytes(out); n = 0; return nullptr; }
        outLen = (int)strlen(out);
        return out;
    }

    void renameInDir(fs::Node* d, int depth, const char* to, int& files, int& total) {
        fs::Node* kids[256];
        int k = sortedKids(d, kids, 256);
        for (int i = 0; i < k; ++i) {
            fs::Node* f = kids[i];
            if (f->isDir) { if (depth < 8) renameInDir(f, depth + 1, to, files, total); continue; }
            if (!codeFile(f->name) || langOf(f->name) != lang) continue;
            char fp[256]; fs::pathOf(f, fp, sizeof(fp));
            bool open = !strcmp(fp, path);
            for (int j = 0; j < ndocs && !open; ++j) if (j != cur && !strcmp(docs[j].path, fp)) open = true;
            if (open || !fs::load(f) || !f->data) continue;   // открытые меняются в памяти
            int n = 0, ol = 0;
            char* out = renamed(f->data, (int)f->size, to, lang, n, ol);
            if (!out) continue;
            if (fs::writePath(fp, out, (u64)ol)) { ++files; total += n; }
            freeBytes(out);
        }
    }

    void doRename(const char* to) {
        if (!ide::validIdent(to)) { setStatus("Такое имя не годится: буквы, цифры и _, не с цифры", 2); return; }
        if (!strcmp(to, renameFrom)) return;
        int files = 0, total = 0, n = 0, ol = 0;
        char* out = renamed(ed->text(), ed->length(), to, lang, n, ol);
        if (out) {
            int c = ed->caret();
            ed->selectAll();
            ed->insertText(out, ol);      // одна правка: Ctrl+Z вернёт всё в этом файле
            ed->setCaret(c < ol ? c : ol);
            freeBytes(out);
            ++files; total += n;
        }
        for (int j = 0; j < ndocs; ++j) {
            if (j == cur || !docs[j].text || docs[j].lang != lang) continue;
            char* o2 = renamed(docs[j].text, docs[j].len, to, lang, n, ol);
            if (!o2) continue;
            freeBytes(docs[j].text);
            docs[j].text = o2; docs[j].len = ol; docs[j].modified = true;
            ++files; total += n;
        }
        if (root) renameInDir(root, 0, to, files, total);
        char m[96]; scopy(m, "Переименовано: замен ", sizeof(m));
        auto num = [&](int v) { char nb[12]; int q = 0; char tt[12]; do { tt[q++] = (char)('0' + v % 10); v /= 10; } while (v); int k = 0; while (q) nb[k++] = tt[--q]; nb[k] = 0; scat(m, nb, sizeof(m)); };
        num(total); scat(m, ", файлов ", sizeof(m)); num(files);
        setStatus(total ? m : "Имя не найдено в коде проекта", total ? 1 : 2);
        if (total) rescan();
        invalidate();
    }

    // --- Поиск по проекту ---
    void scanForHits(fs::Node* d, int depth) {
        fs::Node* kids[256];
        int n = sortedKids(d, kids, 256);
        for (int i = 0; i < n && nhits < MAX_HITS; ++i) {
            fs::Node* f = kids[i];
            if (f->isDir) { if (depth < 8) scanForHits(f, depth + 1); continue; }
            if (!codeFile(f->name) || !fs::load(f) || !f->data) continue;
            const char* t = f->data;
            int len = (int)f->size, line = 1;
            for (int s0 = 0; s0 < len && nhits < MAX_HITS;) {
                int e = s0;
                while (e < len && t[e] != '\n') ++e;
                if (ide::findCI(t + s0, e - s0, searchQ) >= 0) {
                    Hit& h = hits[nhits++];
                    fs::pathOf(f, h.path, sizeof(h.path));
                    h.line = line;
                    int b = s0;
                    while (b < e && (t[b] == ' ' || t[b] == '\t')) ++b;
                    int k = 0;
                    for (; b < e && k < (int)sizeof(h.text) - 4; ++b) h.text[k++] = t[b];
                    while (k > 0 && ((u8)h.text[k - 1] & 0xC0) == 0x80 && b < e) --k;
                    if (k > 0 && ((u8)h.text[k - 1] & 0xC0) == 0xC0) --k;
                    h.text[k] = 0;
                }
                s0 = e + 1; ++line;
            }
        }
    }
    void projectSearch() {
        showSide(SIDE_SEARCH);
        int a = imin(ed->caret(), ed->anchor()), b = imax(ed->caret(), ed->anchor());
        if (b > a && b - a < 90) {
            char q[96]; int k = 0;
            for (int i = a; i < b && ed->text()[i] != '\n'; ++i) q[k++] = ed->text()[i];
            q[k] = 0;
            if (k) fProj->setText(q);
        }
        fProj->selectAll();
        setFocus(fProj);
    }
    void searchProject() {
        scopy(searchQ, fProj->value(), sizeof(searchQ));
        nhits = 0;
        if (searchQ[0] && root && hits) scanForHits(root, 0);
        searchList->reset();
        char m[96], n[12]; numTo(nhits, n);
        scopy(m, ui::locale::part(nhits ? "Найдено строк: " : "Ничего не найдено"), sizeof(m));
        if (nhits) scat(m, n, sizeof(m));
        scopy(searchList->emptyText, searchQ[0] ? "Ничего не найдено" : "Введите текст и нажмите Enter", sizeof(searchList->emptyText));
        setStatus(m, nhits ? 0 : 2);
        invalidate();
    }
    void paintHit(Painter& p, int i, Rect r, bool sel, bool hov) {
        const Theme& t = theme();
        if (sel) p.fill(r, t.selected);
        else if (hov) p.fill(r, t.hover);
        const Hit& h = hits[i];
        const char* nm = h.path; for (const char* c = h.path; *c; ++c) if (*c == '/') nm = c + 1;
        char head[96], n[12]; numTo(h.line, n);
        scopy(head, nm, sizeof(head)); scat(head, ":", sizeof(head)); scat(head, n, sizeof(head));
        p.textIn(Rect(r.x + 12, r.y + 3, r.w - 20, 20), h.text, font(13, REGULAR, MONO), t.text, AL_LEFT | AL_VCENTER | AL_ELLIPSIS);
        p.textIn(Rect(r.x + 12, r.y + 22, r.w - 20, 18), head, fonts().small, t.textDim, AL_LEFT | AL_VCENTER | AL_ELLIPSIS);
    }
    void openHit(int i) {
        if (i < 0 || i >= nhits) return;
        int line = hits[i].line;
        if (!strcmp(hits[i].path, path)) { ed->gotoLine(line); setFocus(ed); return; }
        // Путь в поле окна: в лямбду 256 байт не помещаются (у Fn маленький буфер).
        scopy(pendingOpen, hits[i].path, sizeof(pendingOpen));
        Ide* self = this;
        askSave([self, line]() { self->load(self->pendingOpen); self->ed->gotoLine(line); });
    }

    // --- Подсказки ---
    bool editorKey(const KeyEvent& e) {
        using namespace keyboard;
        if (!e.down) return false;
        bool ctrl = e.mods & M_CTRL;
        if (pop->visible) {
            if (e.key == K_UP) { pop->move(-1); return true; }
            if (e.key == K_DOWN) { pop->move(1); return true; }
            if (e.key == K_ESC) { pop->hide(); return true; }
            if (e.key == K_TAB || e.key == K_ENTER) { acceptCompletion(pop->sel); return true; }
        }
        if (ctrl && e.key == ' ') { updateCompletion(true); return true; }
        // Набор буквы или точки: после правки текста предложим подсказки.
        typed = !ctrl && !(e.mods & M_ALT) && e.cp >= ' ' && (ide::identByte((char)(e.cp < 0x80 ? e.cp : 0x80)) || e.cp == '.');
        return false;
    }
    void updateCompletion(bool force) {
        if (lang == L_C && !force) { pop->hide(); return; }
        if (ed->hasSelection()) { pop->hide(); return; }
        int st; char mod[32];
        const char* text = ed->text();
        int caret = ed->caret();
        ide::wordAt(text, caret, st, mod, sizeof(mod));
        int plen = caret - st;
        if (!force && plen < 2 && !mod[0]) { pop->hide(); return; }
        if (plen > 46) { pop->hide(); return; }
        char pre[48];
        for (int i = 0; i < plen; ++i) pre[i] = text[st + i];
        pre[plen] = 0;
        pop->n = ide::complete(lang, pre, plen, mod, text, ed->length(), st, pop->items, CompletePopup::MAX);
        if (!pop->n) { pop->hide(); return; }
        pop->wordStart = st;
        int x, y, h;
        if (!ed->caretPos(x, y, h)) { pop->hide(); return; }
        pop->show(ed->r.x + x - textWidth(ed->font ? ed->font : fonts().mono, pre), ed->r.y + y + 2, clientW() - 8, clientH() - STATUS_H);
        pop->invalidate();
    }
    void acceptCompletion(int i) {
        if (i < 0 || i >= pop->n) return;
        char name[48]; scopy(name, pop->items[i].name, sizeof(name));
        int st = pop->wordStart, c = ed->caret();
        pop->hide();
        if (st > c) return;
        ed->selectRange(st, c);
        ed->insertText(name, (int)strlen(name));
        setFocus(ed);
    }

    // --- Ctrl+/: закомментировать или раскомментировать строки ---
    void toggleCommentLines() {
        const char* pfx = lang == L_C || lang == L_JS ? "//" : "#";
        const char* t = ed->text();
        int a = imin(ed->caret(), ed->anchor()), b = imax(ed->caret(), ed->anchor());
        if (b > a && b > 0 && t[b - 1] == '\n') --b;
        int ls = a; while (ls > 0 && t[ls - 1] != '\n') --ls;
        int le = b; while (le < ed->length() && t[le] != '\n') ++le;
        int cap = (le - ls) * 2 + 256;
        char* out = static_cast<char*>(allocBytes((u64)cap));
        if (!out) return;
        int n = ide::toggleComment(t + ls, le - ls, pfx, out, cap);
        ed->selectRange(ls, le);
        ed->insertText(out, n);
        ed->selectRange(ls, ls + n);
        freeBytes(out);
    }

    // --- Python проверяется сам при сохранении: ошибки сразу в "Проблемах" и на полях ---
    static char* checkBuf() { static char b[8192]; return b; }
    static void checkOut(const char* s) {
        char* b = checkBuf();
        int l = (int)strlen(b);
        for (int i = 0; s[i] && l < 8190; ++i) b[l++] = s[i];
        b[l] = 0;
    }
    void autoCheckPython() {
        if (lang != L_PY || running || python::active()) return;
        char* src = source();
        if (!src) return;
        checkBuf()[0] = 0;
        bool ok = python::check(src, strlen(src), fileName(), checkOut);
        freeBytes(src);
        nprobs = ok ? 0 : ide::parseAll(checkBuf(), (int)strlen(checkBuf()), probs, 64);
        applyMarks();
        if (!ok && nprobs) setStatus("Сохранено, но есть ошибка, см. Проблемы", 2);
    }

    // --- Проблемы ---
    void collectProblems() {
        nprobs = ide::parseAll(con->text(), con->length(), probs, 64);
        applyMarks();
    }

    // Строки с ошибками видны прямо в редакторе: точка на полях и подкраска.
    void applyMarks() {
        ed->nmarks = 0;
        for (int i = 0; i < nprobs && ed->nmarks < TextEditor::MAX_MARKS; ++i) ed->marks[ed->nmarks++] = probs[i].line;
        ed->invalidate();
        probList->selected = -1;
        probList->invalidate();
        invalidate();
    }

    // Точка останова на строке ln: поставить или убрать. Идущей программе - сразу.
    void toggleBreak(int ln) {
        if (lang != L_PY) { setStatus("Точки останова есть только у Ыпитона", 2); return; }
        int at = -1;
        for (int k = 0; k < ed->nbreaks; ++k) if (ed->breaks[k] == ln) at = k;
        if (at >= 0) { ed->breaks[at] = ed->breaks[--ed->nbreaks]; }
        else if (ed->nbreaks < TextEditor::MAX_BREAKS) ed->breaks[ed->nbreaks++] = ln;
        else { setStatus("Точек останова уже 64", 2); return; }
        if (pyDebug) python::setBreakpoints(ed->breaks, ed->nbreaks);
        ed->invalidate();
        char m[64]; scopy(m, at >= 0 ? "Точка снята, строка " : "Точка останова, строка ", sizeof(m));
        char nb[12]; int v = ln, q = 0; char tt[12]; do { tt[q++] = (char)('0' + v % 10); v /= 10; } while (v); int k = 0; while (q) nb[k++] = tt[--q]; nb[k] = 0;
        scat(m, nb, sizeof(m));
        setStatus(m, 0);
    }

    // Пауза программы под отладкой: строка в редакторе, переменные во вкладке "Отладка".
    void debugTick() {
        int line = 0;
        bool p = python::paused(&line);
        int seq = python::pauseCount();
        if (p && (line != pausedAt || seq != pauseSeq)) {
            pausedAt = line;
            pauseSeq = seq;
            ed->execLine = line;
            ed->gotoLine(line);
            static char vars[3072];
            python::pausedVars(vars, sizeof vars);
            dbgView->setText(vars[0] ? vars : "(глобальных переменных пока нет)", -1);
            if (bottomTab != 3) setBottom(3);
            char m[96]; scopy(m, "Пауза на строке ", sizeof(m));
            char nb[12]; int v = line, q = 0; char tt[12]; do { tt[q++] = (char)('0' + v % 10); v /= 10; } while (v); int k = 0; while (q) nb[k++] = tt[--q]; nb[k] = 0;
            scat(m, nb, sizeof(m)); scat(m, ": F10 шаг, F5 дальше, Shift+F5 стоп", sizeof(m));
            setStatus(m, 0);
            invalidate();
        } else if (!p && pausedAt) {
            pausedAt = 0;
            ed->execLine = 0;
            ed->invalidate();
            setStatus("Отладка: программа идёт", 0);
            invalidate();
        }
    }

    void setBottom(int k) {
        if (k == 2) { showSide(SIDE_SEARCH); return; }
        bottomTab = k;
        botOpen = true;
        layout();
        invalidate();
    }

    void paintProblem(Painter& p, int i, Rect r, bool sel, bool hov) {
        const Theme& t = theme();
        if (sel) p.fill(r, t.selected);
        else if (hov) p.fill(r, t.hover);
        p.iconCentered("x", 13, Rect(r.x + 10, r.y, 16, r.h), t.danger);
        char n[12], where[128]; numTo(probs[i].line, n);
        scopy(where, fileName(), sizeof(where)); scat(where, ":", sizeof(where)); scat(where, n, sizeof(where));
        int w = imin(220, textWidth(fonts().small, where) + 4);
        p.textIn(Rect(r.x + 34, r.y, r.w - 34 - w - 24, r.h), probs[i].msg, fonts().body, t.text, AL_LEFT | AL_VCENTER | AL_ELLIPSIS);
        p.textIn(Rect(r.right() - w - 14, r.y, w, r.h), where, fonts().small, t.textDim, AL_RIGHT | AL_VCENTER | AL_ELLIPSIS);
    }

    // --- Палитра команд ---
    struct Cmd { const char* name; const char* keys; };
    static constexpr Cmd CMDS[] = {
        { "Запустить", "F5" }, { "Проверить", "F7" }, { "Остановить", "Shift+F5" },
        { "Сохранить", "Ctrl+S" }, { "Сохранить как", "Ctrl+Shift+S" }, { "Новый файл", "Ctrl+N" },
        { "Открыть файл", "Ctrl+O" }, { "Быстро открыть файл проекта", "Ctrl+P" }, { "Закрыть вкладку", "Ctrl+W" },
        { "Следующая вкладка", "Ctrl+Tab" }, { "Перейти к строке", "Ctrl+G" }, { "Показать вывод", "" },
        { "Показать проблемы", "" }, { "Очистить вывод", "" }, { "Открыть терминал в папке проекта", "" },
        { "Новое приложение из шаблона", "" }, { "Установить приложение", "" },
        { "Крупнее шрифт", "Ctrl+=" }, { "Мельче шрифт", "Ctrl+-" },
        { "Собрать Python в байт-код (.mpy)", "F9" }, { "Собрать Python в машинный код x86-64 (.mpy)", "Shift+F9" },
        { "Запустить Python как машинный код", "Ctrl+F5" },
        { "Найти в файле", "Ctrl+F" }, { "Заменить в файле", "Ctrl+H" }, { "Найти в проекте", "Ctrl+Shift+F" },
        { "Закомментировать строки", "Ctrl+/" }, { "Подсказки", "Ctrl+Пробел" }, { "Показать результаты поиска", "" },
        { "Точка останова на строке", "" }, { "Убрать все точки останова", "" }, { "Отладка: шаг", "F10" },
        { "Показать отладку", "" }, { "Переименовать во всём проекте", "F2" },
        { "Боковая панель", "Ctrl+B" }, { "Нижняя панель", "Ctrl+J" }, { "Миникарта", "" },
        { "Тёмная схема", "" }, { "Светлая схема", "" }, { "Схема как у стола", "" },
        { "Отменить", "Ctrl+Z" }, { "Повторить", "Ctrl+Y" }, { "Вырезать", "Ctrl+X" }, { "Копировать", "Ctrl+C" },
        { "Вставить", "Ctrl+V" }, { "Выделить всё", "Ctrl+A" }, { "Структура файла", "Ctrl+Shift+O" },
        { "Файлы проекта", "Ctrl+Shift+E" }, { "Все команды", "Ctrl+Shift+P" },
    };
    static constexpr int NCMDS = sizeof(CMDS) / sizeof(CMDS[0]);

    void collectFiles(fs::Node* d, int depth) {
        fs::Node* kids[128];
        int n = sortedKids(d, kids, 128);
        for (int i = 0; i < n && nPalFiles < MAX_ROWS; ++i) {
            if (kids[i]->isDir) { if (depth < 6) collectFiles(kids[i], depth + 1); }
            else palFiles[nPalFiles++] = kids[i];
        }
    }

    void palFilter() {
        nPalMatch = 0;
        int total = palMode == 0 ? NCMDS : nPalFiles;
        for (int i = 0; i < total && nPalMatch < MAX_ROWS; ++i) {
            const char* text = palMode == 0 ? CMDS[i].name : palFiles[i]->name;
            if (ide::fuzzy(text, palQ)) palMatch[nPalMatch++] = i;
        }
        if (palSel >= nPalMatch) palSel = nPalMatch ? nPalMatch - 1 : 0;
        invalidate();
    }

    void openPalette(int mode) {
        palOpen = true; palMode = mode; palQ[0] = 0; palSel = 0;
        if (mode == 1) { nPalFiles = 0; if (root) collectFiles(root, 0); }
        palFilter();
    }

    void palPick() {
        if (palSel < 0 || palSel >= nPalMatch) { palOpen = false; invalidate(); return; }
        int id = palMatch[palSel];
        palOpen = false;
        invalidate();
        if (palMode == 1) { char fp[256]; fs::pathOf(palFiles[id], fp, sizeof(fp)); load(fp); return; }
        runCommand(id);
    }

    void runCommand(int id) {
        Ide* self = this;
        switch (id) {
            case 0: run(); break;
            case 1: check(); break;
            case 2: stop(); break;
            case 3: save(false, nullptr); break;
            case 4: save(true, nullptr); break;
            case 5: newFile(); break;
            case 6: openDialog(); break;
            case 7: openPalette(1); break;
            case 8: closeTab(cur); break;
            case 9: switchTab((cur + 1) % ndocs); break;
            case 10: inputBox(this, "Перейти к строке", "Номер строки", "", [self](const char* v) {
                         int n = 0; for (const char* c = v; *c >= '0' && *c <= '9'; ++c) n = n * 10 + (*c - '0');
                         if (n > 0) { self->ed->gotoLine(n); self->setFocus(self->ed); }
                     }); break;
            case 11: setBottom(0); break;
            case 12: setBottom(1); break;
            case 13: con->setText("", 0); break;
            case 14: terminalAt(dirPath()); break;
            case 15: newAppMenu(); break;
            case 16: install(); break;
            case 17: zoom(1); break;
            case 18: zoom(-1); break;
            case 19: buildMpy(false); break;
            case 20: buildMpy(true); break;
            case 22: openFind(false); break;
            case 23: openFind(true); break;
            case 24: projectSearch(); break;
            case 25: toggleCommentLines(); break;
            case 26: updateCompletion(true); break;
            case 27: setBottom(2); break;
            case 28: { int ln, col; ed->caretLineCol(ln, col); toggleBreak(ln); break; }
            case 29: ed->nbreaks = 0; if (pyDebug) python::setBreakpoints(ed->breaks, 0); ed->invalidate(); setStatus("Точки останова убраны", 0); break;
            case 30: if (pausedAt) python::debugStep(); break;
            case 31: setBottom(3); break;
            case 32: renameSymbol(); break;
            case 33: toggleSide(); break;
            case 34: toggleBottom(); break;
            case 35: miniOn = !miniOn; setCfgInt("ide.minimap", miniOn); layout(); invalidate(); break;
            case 36: case 37: case 38: setLook(id - 36); break;
            case 39: ed->undo(); break;
            case 40: ed->redo(); break;
            case 41: ed->cut(); break;
            case 42: ed->copy(); break;
            case 43: ed->paste(); break;
            case 44: ed->selectAll(); break;
            case 45: showSide(SIDE_OUTLINE); break;
            case 46: showSide(SIDE_FILES); break;
            case 47: openPalette(0); break;
            case 21: if (lang == L_PY && !running) { con->setText("", 0); char* s = source(); if (s) { runPython(s, python::RUN_NATIVE); freeBytes(s); } } break;
        }
    }

    bool palKey(const KeyEvent& e) {
        using namespace keyboard;
        if (!e.down) return true;
        if (e.key == K_ESC) { palOpen = false; invalidate(); return true; }
        if (e.key == K_ENTER) { palPick(); return true; }
        if (e.key == K_UP) { if (palSel > 0) --palSel; invalidate(); return true; }
        if (e.key == K_DOWN) { if (palSel + 1 < nPalMatch) ++palSel; invalidate(); return true; }
        if (e.key == K_BACKSPACE) {
            int l = (int)strlen(palQ);
            while (l > 0 && ((u8)palQ[l - 1] & 0xC0) == 0x80) --l;
            if (l > 0) --l;
            palQ[l] = 0; palSel = 0; palFilter(); return true;
        }
        if (e.cp >= 32 && !(e.mods & (M_CTRL | M_ALT))) {
            char u[5]; int n = utf8Encode(e.cp, u);
            int l = (int)strlen(palQ);
            if (l + n < (int)sizeof(palQ)) { memcpy(palQ + l, u, (u64)n); palQ[l + n] = 0; }
            palSel = 0; palFilter();
        }
        return true;
    }

    static constexpr int PAL_ROW = 34, PAL_ROWS = 10;

    void paint(Painter& p) override {
        paintedLook();
        pushThemeOverride(&look);
        Form::paint(p);
        if (palOpen) paintPalette(p);
        popThemeOverride();
    }

    void paintPalette(Painter& p) {
        const Theme& t = look;
        const Fonts& F = fonts();
        int rowsShown = imin(PAL_ROWS, imax(1, nPalMatch));
        int w = imin(640, clientW() - 80);
        palCard = Rect((clientW() - w) / 2, TOOL_H + 8, w, 56 + rowsShown * PAL_ROW + 8);
        for (int k = 3; k > 0; --k) p.fillRound(palCard.inset(-k * 3).offset(0, 4), 8 + k * 3, rgba(0x000000, t.dark ? 34 : 14));
        p.fillRound(palCard, 8, t.sidebar);
        p.strokeRound(palCard, 8, 1, t.border);
        Rect q(palCard.x + 10, palCard.y + 10, palCard.w - 20, 38);
        p.fillRound(q, 5, t.card);
        p.strokeRound(q, 5, 1, t.accent);
        const char* hint = palMode == 0 ? "Команда..." : "Имя файла...";
        p.icon(palMode == 0 ? "terminal" : "search", 16, q.x + 10, q.y + 11, t.textDim);
        if (palQ[0]) p.textIn(Rect(q.x + 34, q.y, q.w - 40, q.h), palQ, F.body, t.text, AL_LEFT | AL_VCENTER | AL_ELLIPSIS);
        else p.textIn(Rect(q.x + 34, q.y, q.w - 40, q.h), hint, F.body, t.textDim, AL_LEFT | AL_VCENTER);
        int first = palSel >= PAL_ROWS ? palSel - PAL_ROWS + 1 : 0;
        if (!nPalMatch) p.textIn(Rect(palCard.x + 20, palCard.y + 56, palCard.w - 40, PAL_ROW), "Ничего не нашлось", F.body, t.textDim, AL_LEFT | AL_VCENTER);
        for (int k = 0; k < rowsShown && first + k < nPalMatch; ++k) {
            int idx = palMatch[first + k];
            Rect r(palCard.x + 8, palCard.y + 56 + k * PAL_ROW, palCard.w - 16, PAL_ROW);
            if (first + k == palSel) p.fillRound(r, 5, t.selected);
            const char* name = palMode == 0 ? CMDS[idx].name : palFiles[idx]->name;
            p.textIn(Rect(r.x + 12, r.y, r.w - 180, r.h), name, F.body, t.text, AL_LEFT | AL_VCENTER | AL_ELLIPSIS);
            char right[160];
            if (palMode == 0) scopy(right, CMDS[idx].keys, sizeof(right));
            else fs::pathOf(palFiles[idx]->parent, right, sizeof(right));
            p.textIn(Rect(r.right() - 170, r.y, 160, r.h), right, F.small, t.textDim, AL_RIGHT | AL_VCENTER | AL_ELLIPSIS);
        }
    }

    void onMouse(const MouseEvent& e) override {
        if (palOpen) {
            if (e.type != MOUSE_DOWN) return;
            if (!palCard.contains(e.x, e.y)) { palOpen = false; invalidate(); return; }
            int k = (e.y - palCard.y - 56) / PAL_ROW;
            int first = palSel >= PAL_ROWS ? palSel - PAL_ROWS + 1 : 0;
            if (e.y >= palCard.y + 56 && first + k < nPalMatch) { palSel = first + k; palPick(); }
            return;
        }
        if (chromeMouse(e)) return;
        if (e.type == MOUSE_DOWN) {
            for (int i = 0; i < ndocs; ++i) {
                if (!tabR[i].contains(e.x, e.y)) continue;
                if (e.button == BTN_MIDDLE || tabX[i].contains(e.x, e.y)) closeTab(i);
                else switchTab(i);
                return;
            }
            for (int k = 0; k < NBTABS; ++k) if (bTabR[k].contains(e.x, e.y)) { setBottom(k); return; }
            if (pop->visible && !pop->r.contains(e.x, e.y)) pop->hide();
        }
        Form::onMouse(e);
    }

    int fontSize = 14;

    void zoom(int d) {
        fontSize = zoomFont(fontSize, d, 14);
        setCfgInt("ide.font", fontSize);
        ed->font = font(fontSize, REGULAR, MONO);
        ed->setRect(ed->r);
        invalidate();
    }

    bool onKeyContent(const KeyEvent& e) override {
        if (!e.down) return false;
        using namespace keyboard;
        bool ctrl = e.mods & M_CTRL, shift = e.mods & M_SHIFT;
        if (ctrl && (e.key == '=' || e.key == '+')) { zoom(1); return true; }
        if (ctrl && e.key == '-') { zoom(-1); return true; }
        if (ctrl && e.key == '0') { zoom(0); return true; }
        if (e.key == K_F5 && shift) { stop(); return true; }
        if (e.key == K_F5 && ctrl) { runCommand(21); return true; }
        if (e.key == K_F5 && pausedAt) { python::debugContinue(); return true; }
        if (e.key == K_F5) { run(); return true; }
        if (e.key == K_F2) { renameSymbol(); return true; }
        if (e.key == K_F10 || e.key == K_F11) { if (pausedAt) python::debugStep(); else setStatus("Шаг - когда программа стоит на точке останова", 0); return true; }
        if (e.key == K_F9) { buildMpy(shift); return true; }
        if (e.key == K_F7) { check(); return true; }
        if (ctrl && e.key == 's') { save(shift, nullptr); return true; }
        if (ctrl && e.key == 'n') { newFile(); return true; }
        if (ctrl && shift && (e.key == 'o' || e.key == 'O')) { showSide(SIDE_OUTLINE); return true; }
        if (ctrl && shift && (e.key == 'e' || e.key == 'E')) { showSide(SIDE_FILES); return true; }
        if (ctrl && e.key == 'o') { openDialog(); return true; }
        if (ctrl && e.key == 'b') { toggleSide(); return true; }
        if (ctrl && e.key == 'j') { toggleBottom(); return true; }
        if ((ctrl && shift && e.key == 'p') || e.key == K_F1) { openPalette(0); return true; }
        if (ctrl && e.key == 'p') { openPalette(1); return true; }
        if (ctrl && e.key == 'w') { closeTab(cur); return true; }
        if (ctrl && e.key == K_TAB) { switchTab((cur + (shift ? ndocs - 1 : 1)) % ndocs); return true; }
        if (ctrl && e.key == 'g') { runCommand(10); return true; }
        if (ctrl && shift && (e.key == 'f' || e.key == 'F')) { projectSearch(); return true; }
        if (ctrl && e.key == 'f') { openFind(false); return true; }
        if (ctrl && e.key == 'h') { openFind(true); return true; }
        if (e.key == K_F3) { findNext(shift); return true; }
        if (ctrl && e.key == '/') { toggleCommentLines(); return true; }
        if (e.key == K_ESC && pop->visible) { pop->hide(); return true; }
        if (e.key == K_ESC && findOpen) { closeFind(); return true; }
        if (e.key == K_ESC && running) { stop(); return true; }
        return false;
    }

    bool onKey(const KeyEvent& e) override {
        if (palOpen) return palKey(e);
        if (e.down && (e.key == keyboard::K_F5 || e.key == keyboard::K_F7 || e.key == keyboard::K_F1 || e.key == keyboard::K_F9 ||
                       e.key == keyboard::K_F10 || e.key == keyboard::K_F11 || e.key == keyboard::K_F2 ||
                       e.key == keyboard::K_F3 ||
                       ((e.mods & keyboard::M_CTRL) && (e.key == 's' || e.key == 'n' || e.key == 'o' || e.key == 'O' || e.key == 'p' ||
                                                         e.key == 'b' || e.key == 'j' || ((e.mods & keyboard::M_SHIFT) && (e.key == 'e' || e.key == 'E')) ||
                                                         e.key == 'f' || e.key == 'F' || e.key == 'h' || e.key == '/' ||
                                                         e.key == 'w' || e.key == 'g' || e.key == keyboard::K_TAB ||
                                                         e.key == '=' || e.key == '+' || e.key == '-' || e.key == '0'))))
            return onKeyContent(e);
        return Form::onKey(e);
    }
};

void ideOut(const char* s) { if (g_ide) g_ide->out(s, -1); }
void ideProgOut(const char* s, int n) { if (g_ide) g_ide->out(s, n); }
}

Window* launchIde(const char* arg) {
    if (g_ide) {
        wm::restore(g_ide); wm::focus(g_ide);
        if (arg && arg[0]) { Ide* i = g_ide; scopy(i->pendingOpen, arg, sizeof(i->pendingOpen)); i->askSave([i]() { i->load(i->pendingOpen); }); }
        return g_ide;
    }
    Ide* ide = new Ide();
    if (arg && arg[0]) ide->load(arg);
    else {
        int first = -1;
        for (int i = 0; i < ide->nfiles && first < 0; ++i) if (!ide->rows[i].node->isDir) first = i;
        if (first >= 0) { char fp[256]; fs::pathOf(ide->rows[first].node, fp, sizeof(fp)); ide->load(fp); }
        else ide->newFile();
    }
    ide->centerOn(nullptr);
    wm::add(ide, true);
    return ide;
}
}
