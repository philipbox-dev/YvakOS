// ЫвакОС - сочетания клавиш (см. hotkeys.hpp).
#include "../ui/locale.hpp"
#include "hotkeys.hpp"

namespace yvak::desk::hotkeys {
using namespace yvak::keyboard;
namespace {
// Действия и их сочетания по умолчанию. Окна (Alt+Tab, Win+стрелки, Win+1..9) сюда не
// входят: это работа оконного менеджера, их не переназначают.
constexpr Action ACTIONS[] = {
    { "terminal",      "Открыть Терминал",          "Ctrl+Alt+T; Win+T" },
    { "run",           "Выполнить команду",         "Win+R" },
    { "files",         "Открыть Файлы",             "Win+E" },
    { "settings",      "Открыть Настройки",         "Win+I" },
    { "search",        "Поиск в Пуске",             "Win+S" },
    { "notifications", "Уведомления",               "Win+A" },
    { "desktop",       "Показать рабочий стол",     "Win+D" },
    { "overview",      "Обзор рабочих столов",      "Win+W" },
    { "zoomin",        "Лупа: включить, крупнее",   "Win+=" },
    { "zoomout",       "Лупа: мельче, выключить",   "Win+-" },
    { "dnd",           "Не беспокоить",             "Win+N" },
    { "cliphist",      "История буфера обмена",     "Win+V" },
    { "lock",          "Заблокировать",             "Win+L; Ctrl+Alt+L" },
    { "layout",        "Сменить раскладку",         "Win+Пробел" },
    { "taskmgr",       "Диспетчер задач",           "Ctrl+Shift+Esc" },
    { "wm.policy",     "Следующая раскладка окон",  "Win+Shift+Пробел" },
    { "wm.float",      "Окно из плитки и обратно",  "Win+F" },
    { "wm.master",     "Сделать окно главным",      "Win+Enter" },
    { "osk",           "Экранная клавиатура",       "Ctrl+Win+O" },
    { "power",         "Выход и выключение",        "Ctrl+Alt+Del" },
    { "shot.region",   "Снимок области",            "PrtSc" },
    { "shot.full",     "Снимок всего экрана",       "Shift+PrtSc" },
    { "shot.window",   "Снимок окна",               "Win+PrtSc" },
    { "rec",           "Записать экран, остановить", "Win+Alt+R" },
    { "browser",       "Открыть Ындекс",            "" },
    { "notepad",       "Открыть Редактор",          "" },
    { "audias",        "Открыть Audias",            "" },
    { "calc",          "Открыть Калькулятор",       "" },
};
constexpr int NACTIONS = sizeof(ACTIONS) / sizeof(ACTIONS[0]);

struct Name { const char* text; u16 key; };
// Первое имя у клавиши то, которым она пишется; остальные только понимаются.
constexpr Name NAMES[] = {
    { "Esc", K_ESC }, { "Enter", K_ENTER }, { "Tab", K_TAB }, { "Backspace", K_BACKSPACE },
    { "Del", K_DELETE }, { "Ins", K_INSERT }, { "Left", K_LEFT }, { "Right", K_RIGHT },
    { "Up", K_UP }, { "Down", K_DOWN }, { "Home", K_HOME }, { "End", K_END },
    { "PgUp", K_PGUP }, { "PgDn", K_PGDN }, { "PrtSc", K_PRINT }, { "Пробел", K_SPACE },
    { "Menu", K_MENU },
    { "Escape", K_ESC }, { "Return", K_ENTER }, { "Delete", K_DELETE }, { "Insert", K_INSERT },
    { "Print", K_PRINT }, { "Space", K_SPACE }, { "PageUp", K_PGUP }, { "PageDown", K_PGDN },
};

char lower(char c) { return c >= 'A' && c <= 'Z' ? (char)(c + 32) : c; }

bool eqCi(const char* a, int n, const char* b) {
    int i = 0;
    for (; i < n && b[i]; ++i) if (lower(a[i]) != lower(b[i])) return false;
    return i == n && !b[i];
}

void put(char* out, int cap, int& k, const char* s) { s = ui::locale::part(s); while (*s && k < cap - 1) out[k++] = *s++; out[k] = 0; }

bool keyByName(const char* s, int n, u16& key) {
    if (n == 1) {
        char c = lower(s[0]);
        if ((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '-' || c == '=' || c == ',' || c == '.' || c == '/' || c == '`') { key = (u16)c; return true; }
        return false;
    }
    if ((s[0] == 'F' || s[0] == 'f') && n <= 3) {
        int v = 0;
        for (int i = 1; i < n; ++i) { if (s[i] < '0' || s[i] > '9') return false; v = v * 10 + (s[i] - '0'); }
        if (v >= 1 && v <= 12) { key = (u16)(K_F1 + v - 1); return true; }
        return false;
    }
    for (const Name& nm : NAMES) if (eqCi(s, n, nm.text)) { key = nm.key; return true; }
    return false;
}

bool modByName(const char* s, int n, u8& mod) {
    if (eqCi(s, n, "Ctrl") || eqCi(s, n, "Control")) { mod = M_CTRL; return true; }
    if (eqCi(s, n, "Alt")) { mod = M_ALT; return true; }
    if (eqCi(s, n, "Shift")) { mod = M_SHIFT; return true; }
    if (eqCi(s, n, "Win") || eqCi(s, n, "Meta") || eqCi(s, n, "Super")) { mod = M_SUPER; return true; }
    return false;
}
}

bool parse(const char* s, Combo& out) {
    out = Combo();
    if (!s) return false;
    while (*s == ' ') ++s;
    bool haveKey = false;
    while (*s) {
        const char* e = s;
        while (*e && *e != '+') ++e;
        int n = (int)(e - s);
        while (n && s[n - 1] == ' ') --n;
        if (!n || haveKey) return false;
        u8 m;
        if (modByName(s, n, m)) out.mods |= m;
        else if (keyByName(s, n, out.key)) haveKey = true;
        else return false;
        if (!*e) break;
        s = e + 1;
        while (*s == ' ') ++s;
        if (!*s) return false;
    }
    return haveKey;
}

void format(const Combo& c, char* out, int cap) {
    int k = 0; out[0] = 0;
    if (c.mods & M_CTRL) put(out, cap, k, "Ctrl+");
    if (c.mods & M_ALT) put(out, cap, k, "Alt+");
    if (c.mods & M_SHIFT) put(out, cap, k, "Shift+");
    if (c.mods & M_SUPER) put(out, cap, k, "Win+");
    if (c.key >= K_F1 && c.key <= K_F12) {
        int v = c.key - K_F1 + 1;
        char b[4] = { 'F', (char)(v >= 10 ? '1' : '0' + v), (char)(v >= 10 ? '0' + v - 10 : 0), 0 };
        put(out, cap, k, b);
        return;
    }
    for (const Name& nm : NAMES) if (nm.key == c.key) { put(out, cap, k, nm.text); return; }
    char b[2] = { c.key >= 'a' && c.key <= 'z' ? (char)(c.key - 32) : (char)c.key, 0 };
    put(out, cap, k, b);
}

bool matches(const Combo& c, u16 key, u8 mods) {
    if (!c.key) return false;
    if (key >= 'A' && key <= 'Z') key = (u16)(key + 32);
    return c.key == key && c.mods == (mods & (M_CTRL | M_ALT | M_SHIFT | M_SUPER));
}

int parseList(const char* s, Combo* out) {
    if (!s) return 0;
    while (*s == ' ') ++s;
    if (!*s || (s[0] == '-' && !s[1])) return 0;
    int n = 0;
    char one[48];
    while (*s) {
        int k = 0;
        while (*s && *s != ';') { if (k < 47) one[k++] = *s; ++s; }
        one[k] = 0;
        if (*s == ';') ++s;
        while (*s == ' ') ++s;
        if (n >= MAX_PER_ACTION) break;
        if (!parse(one, out[n])) return -1;
        ++n;
    }
    return n;
}

void formatList(const Combo* c, int n, char* out, int cap) {
    int k = 0; out[0] = 0;
    for (int i = 0; i < n; ++i) {
        if (i) put(out, cap, k, "; ");
        char b[48]; format(c[i], b, sizeof b);
        put(out, cap, k, b);
    }
}

int actionCount() { return NACTIONS; }
const Action& actionAt(int i) { return ACTIONS[i < 0 ? 0 : i >= NACTIONS ? NACTIONS - 1 : i]; }
int findAction(const char* id) {
    for (int i = 0; i < NACTIONS; ++i) {
        const char* a = ACTIONS[i].id; const char* b = id;
        while (*a && *a == *b) { ++a; ++b; }
        if (!*a && !*b) return i;
    }
    return -1;
}
}
