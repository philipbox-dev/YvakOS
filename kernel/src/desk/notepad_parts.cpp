// ЫвакОС - языки, символы и миникарта редактора.
#include "notepad_parts.hpp"
#include "fileutil.hpp"
#include "../lib/string.h"

namespace yvak::desk {
namespace {
const NpLang LANGS[] = {
    { "Обычный текст", ".txt",                         nullptr,          OUT_NONE },
    { "C++",           ".cpp .hpp .cc .hh .cxx",       highlightCpp,     OUT_CODE },
    { "C",             ".c .h",                        highlightC,       OUT_CODE },
    { "JavaScript",    ".js .mjs .ts",                 highlightJs,      OUT_CODE },
    { "Python",        ".py",                          highlightPython,  OUT_PY },
    { "YScript",       ".ys",                          highlightYScript, OUT_PY },
    { "Оболочка",      ".sh .bash",                    highlightShell,   OUT_NONE },
    { "JSON",          ".json",                        highlightJson,    OUT_NONE },
    { "INI",           ".ini .conf .ytheme .cfg .toml", highlightIni,    OUT_INI },
    { "Markdown",      ".md .markdown",                highlightMarkdown, OUT_MD },
    { "HTML",          ".html .htm .xml .svg",         highlightHtml,    OUT_NONE },
};
constexpr int LANG_COUNT = sizeof(LANGS) / sizeof(LANGS[0]);

bool startsWith(const char* s, int n, const char* w) {
    int k = 0;
    for (; w[k]; ++k) if (k >= n || s[k] != w[k]) return false;
    return true;
}
bool idChar(char c) {
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_' || c == ':' || c == '~' || (u8)c >= 0x80;
}
void copyName(char* d, const char* s, int n) {
    int k = 0;
    for (; k < n && k < NP_NAME - 1; ++k) d[k] = s[k];
    // Обрезка могла пройти посреди русской буквы.
    while (k > 0 && ((u8)d[k - 1] & 0xC0) == 0xC0) --k;
    d[k] = 0;
}
int skipBlank(const char* s, int n, int i) { while (i < n && (s[i] == ' ' || s[i] == '\t')) ++i; return i; }

// Имя после ключевого слова: "def foo(" даёт foo.
bool afterWord(const char* s, int n, const char* word, char* name) {
    int i = skipBlank(s, n, 0);
    if (!startsWith(s + i, n - i, word)) return false;
    i = skipBlank(s, n, i + (int)strlen(word));
    int a = i;
    while (i < n && idChar(s[i])) ++i;
    if (i == a) return false;
    copyName(name, s + a, i - a);
    return true;
}

// Строка без отступа со скобкой и без точки с запятой: для C и C++ этого хватает,
// парсер ради списка функций заводить незачем.
bool cFunction(const char* s, int n, char* name) {
    if (!n || s[0] == ' ' || s[0] == '\t' || s[0] == '#' || s[0] == '/' || s[0] == '}' || s[0] == '*') return false;
    int par = -1;
    for (int i = 0; i < n; ++i) {
        if (s[i] == ';') return false;
        if (s[i] == '(' && par < 0) par = i;
    }
    if (par <= 0) return false;
    int e = par;
    while (e > 0 && s[e - 1] == ' ') --e;
    int a = e;
    while (a > 0 && idChar(s[a - 1])) --a;
    if (a == e) return false;
    copyName(name, s + a, e - a);
    return true;
}

bool lineSymbol(const char* s, int n, int kind, char* name) {
    switch (kind) {
    case OUT_PY:
        return afterWord(s, n, "def ", name) || afterWord(s, n, "class ", name);
    case OUT_CODE:
        return afterWord(s, n, "function ", name) || afterWord(s, n, "class ", name) ||
               afterWord(s, n, "struct ", name) || cFunction(s, n, name);
    case OUT_MD: {
        int i = 0;
        while (i < n && s[i] == '#') ++i;
        if (!i) return false;
        i = skipBlank(s, n, i);
        copyName(name, s + i, n - i);
        return name[0] != 0;
    }
    case OUT_INI: {
        if (n < 3 || s[0] != '[') return false;
        int e = 1;
        while (e < n && s[e] != ']') ++e;
        copyName(name, s + 1, e - 1);
        return true;
    }
    default: return false;
    }
}
}

int npLangCount() { return LANG_COUNT; }
const NpLang* npLangAt(int i) { return &LANGS[iclamp(i, 0, LANG_COUNT - 1)]; }

int npLangFor(const char* path) {
    for (int i = 1; i < LANG_COUNT; ++i) {
        const char* e = LANGS[i].exts;
        while (*e) {
            char one[12]; int k = 0;
            while (*e && *e != ' ' && k < 11) one[k++] = *e++;
            one[k] = 0;
            while (*e == ' ') ++e;
            if (hasExt(path, one)) return i;
        }
    }
    return 0;
}

int npOutline(const char* text, int len, int kind, NpSymbol* out, int cap) {
    if (kind == OUT_NONE) return 0;
    int n = 0, line = 1;
    for (int i = 0; i < len && n < cap;) {
        int e = i;
        while (e < len && text[e] != '\n') ++e;
        if (lineSymbol(text + i, e - i, kind, out[n].name)) {
            out[n].offset = i;
            out[n].line = line;
            ++n;
        }
        i = e + 1;
        ++line;
    }
    return n;
}

namespace {
constexpr int MINI_LH = 3, MINI_STROKE = 2, MINI_PAD = 6, MINI_MAX_COL = 400;
}

// Файл длиннее карты едет под ней вместе с текстом, с той же долей прокрутки.
int Minimap::firstLine(int total, int perView) const {
    int lh = ed->linePx();
    int view = imax(1, ed->viewHeight() / lh);
    int top = ed->scrollPos() / lh;
    int span = total - perView, range = total - view;
    if (span <= 0 || range <= 0) return 0;
    return iclamp((int)((i64)top * span / range), 0, span);
}

void Minimap::paint(Painter& p) {
    if (!ed) return;
    // У редактора своя цветовая схема: миникарта в тех же цветах, чуть темнее фона.
    const Theme& t = ed->scheme ? *ed->scheme : theme();
    p.fill(r, ed->scheme ? mix(t.card, t.dark ? rgb(0) : rgb(0x808080), 20) : t.sidebar);
    p.fill(Rect(r.x, r.y, 1, r.h), withAlpha(t.ink, 70));
    int total = ed->visualCount();
    int perView = r.h / MINI_LH;
    int first = firstLine(total, perView);
    int lh = ed->linePx();

    Painter::State st = p.save();
    p.clipRect(r);
    static u8 cls[MINI_MAX_COL];
    for (int i = 0; i < perView && first + i < total; ++i) {
        int a = ed->visualStart(first + i);
        int n = imin(ed->visualEnd(first + i) - a, MINI_MAX_COL);
        if (n <= 0) continue;
        const char* s = ed->text() + a;
        if (highlight) highlight(s, n, cls);
        else for (int k = 0; k < n; ++k) cls[k] = 0;
        int x = r.x + MINI_PAD, y = r.y + i * MINI_LH;
        // Рядом идущие символы одного цвета сливаю в один штрих: на карте важна
        // форма текста, а не буквы.
        for (int k = 0; k < n && x < r.right();) {
            if (s[k] == ' ' || s[k] == '\t') { x += s[k] == '\t' ? 4 : 1; ++k; continue; }
            int b = k, w = 0;
            while (b < n && s[b] != ' ' && s[b] != '\t' && cls[b] == cls[k]) { if (((u8)s[b] & 0xC0) != 0x80) ++w; ++b; }
            Color c = cls[k] ? ed->palette[cls[k] & 7] : t.textDim;
            p.fill(Rect(x, y, w, MINI_STROKE), withAlpha(c, 170));
            x += w; k = b;
        }
    }
    p.restore(st);

    int top = ed->scrollPos() / lh - first;
    int vis = ed->viewHeight() / lh;
    Rect v(r.x + 1, r.y + top * MINI_LH, r.w - 1, imin(vis, total) * MINI_LH);
    p.fill(v, t.flat ? withAlpha(t.text, 24) : withAlpha(t.accent, 44));
}

void Minimap::onMouse(const MouseEvent& e) {
    if (!ed) return;
    bool drag = e.type == MOUSE_DOWN || (e.type == MOUSE_MOVE && (e.buttons & BTN_LEFT));
    if (e.type == MOUSE_WHEEL) { ed->scrollTo(ed->scrollPos() - e.wheel * ed->linePx() * 3); invalidate(); return; }
    if (!drag) return;
    int total = ed->visualCount();
    int line = firstLine(total, r.h / MINI_LH) + (e.y - r.y) / MINI_LH;
    int lh = ed->linePx();
    ed->scrollTo((line - ed->viewHeight() / lh / 2) * lh);
    invalidate();
}

namespace {
// Фон, текст, приглушённый, выделение, курсор и семь цветов подсветки (ключевое
// слово, строка, комментарий, число, тип, знаки, встроенное).
struct Scheme { const char* name; bool dark; u32 bg, fg, dim, sel, caret; u32 pal[7]; };
constexpr Scheme SCHEMES[] = {
    { "Как в системе", false, 0, 0, 0, 0, 0, {} },
    { "Ывак, бумага", false, 0xFBF7EE, 0x161B26, 0x8A8F9C, 0xF2D8C9, 0xE04A33,
      { 0xB03A2E, 0x3D7A2A, 0x8A8F9C, 0xA86A00, 0x2D63B5, 0x4A5265, 0x6D45B8 } },
    { "Breeze Light", false, 0xFFFFFF, 0x1F1C1B, 0x898887, 0x94CAEF, 0x3DAEE9,
      { 0x1F1C1B, 0xBF0303, 0x898887, 0xB08000, 0x0057AE, 0x1F1C1B, 0x644A9B } },
    { "Breeze Dark", true, 0x232629, 0xCFCFC2, 0x7A7C7D, 0x2D5C76, 0x3DAEE9,
      { 0xFDBC4B, 0xF44F4F, 0x7A7C7D, 0xF67400, 0x2980B9, 0xCFCFC2, 0x8E44AD } },
    { "Monokai", true, 0x272822, 0xF8F8F2, 0x75715E, 0x49483E, 0xF8F8F0,
      { 0xF92672, 0xE6DB74, 0x75715E, 0xAE81FF, 0x66D9EF, 0xF8F8F2, 0xA6E22E } },
    { "Solarized Light", false, 0xFDF6E3, 0x657B83, 0x93A1A1, 0xEEE8D5, 0x268BD2,
      { 0x859900, 0x2AA198, 0x93A1A1, 0xD33682, 0xB58900, 0x586E75, 0x6C71C4 } },
    { "Solarized Dark", true, 0x002B36, 0x839496, 0x586E75, 0x073642, 0x268BD2,
      { 0x859900, 0x2AA198, 0x586E75, 0xD33682, 0xB58900, 0x93A1A1, 0x6C71C4 } },
    { "Dracula", true, 0x282A36, 0xF8F8F2, 0x6272A4, 0x44475A, 0xBD93F9,
      { 0xFF79C6, 0xF1FA8C, 0x6272A4, 0xBD93F9, 0x8BE9FD, 0xF8F8F2, 0x50FA7B } },
};
constexpr int NSCHEMES = sizeof(SCHEMES) / sizeof(SCHEMES[0]);
}

int npSchemeCount() { return NSCHEMES; }
const char* npSchemeName(int i) { return i >= 0 && i < NSCHEMES ? SCHEMES[i].name : ""; }

bool npScheme(int i, Theme& out, TextEditor* ed) {
    if (i <= 0 || i >= NSCHEMES) return false;
    const Scheme& c = SCHEMES[i];
    out = theme();
    out.dark = c.dark;
    out.card = rgb(c.bg);
    out.text = rgb(c.fg);
    out.textDim = rgb(c.dim);
    out.textFaint = mix(rgb(c.bg), rgb(c.dim), 160);
    out.selText = rgb(c.sel);
    out.accent = rgb(c.caret);
    out.divider = mix(rgb(c.bg), rgb(c.dim), 90);
    if (ed) for (int k = 0; k < 7; ++k) ed->palette[k + 1] = rgb(c.pal[k]);
    return true;
}
}
