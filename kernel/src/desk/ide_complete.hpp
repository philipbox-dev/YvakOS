// ЫвакОС - ЫвакIDE без окон: автодополнение, комментирование строк, поиск без учёта
// регистра. Только текст, проверяет test_ide_parts на хосте.
#pragma once
#include "../types.h"
#include "ide_parts.hpp"

namespace yvak::ide {

// Языки в том же порядке, что переключатель в ЫвакIDE.
enum { LANG_YS = 0, LANG_C = 1, LANG_JS = 2, LANG_PY = 3 };

struct Word { const char* name; const char* hint; };

// Слово целиком: латиница, цифры, _ и любые байты UTF-8 (в Python имена бывают русскими).
inline bool identByte(char c) {
    u8 b = (u8)c;
    return (b >= 'a' && b <= 'z') || (b >= 'A' && b <= 'Z') || (b >= '0' && b <= '9') || b == '_' || b >= 0x80;
}

constexpr Word PY_WORDS[] = {
    { "def", "" }, { "class", "" }, { "return", "" }, { "if", "" }, { "elif", "" }, { "else", "" },
    { "while", "" }, { "for", "" }, { "in", "" }, { "import", "" }, { "from", "" }, { "as", "" },
    { "try", "" }, { "except", "" }, { "finally", "" }, { "raise", "" }, { "with", "" }, { "lambda", "" },
    { "global", "" }, { "nonlocal", "" }, { "pass", "" }, { "break", "" }, { "continue", "" },
    { "yield", "" }, { "async", "" }, { "await", "" }, { "True", "" }, { "False", "" }, { "None", "" },
    { "print", "(*значения, sep=' ', end='\\n')" }, { "input", "(подсказка='')" }, { "len", "(x)" },
    { "range", "(начало, конец, шаг)" }, { "int", "(x)" }, { "str", "(x)" }, { "float", "(x)" },
    { "list", "(итерируемое)" }, { "dict", "()" }, { "set", "()" }, { "tuple", "()" }, { "bool", "(x)" },
    { "sorted", "(x, key=None, reverse=False)" }, { "sum", "(x)" }, { "min", "(...)" }, { "max", "(...)" },
    { "abs", "(x)" }, { "round", "(x, знаков)" }, { "enumerate", "(x)" }, { "zip", "(a, b)" },
    { "map", "(f, x)" }, { "filter", "(f, x)" }, { "open", "(путь, 'r'|'w'|'a')" },
    { "isinstance", "(x, тип)" }, { "chr", "(код)" }, { "ord", "(символ)" }, { "hex", "(x)" },
    { "any", "(x)" }, { "all", "(x)" }, { "reversed", "(x)" }, { "iter", "(x)" }, { "next", "(it)" },
    { "getattr", "(obj, имя)" }, { "hasattr", "(obj, имя)" }, { "super", "()" }, { "type", "(x)" },
    { "Exception", "" }, { "ValueError", "" }, { "TypeError", "" }, { "KeyError", "" }, { "IndexError", "" },
    { "yvak", "окно, холст, события" }, { "math", "" }, { "time", "" }, { "random", "" }, { "json", "" },
    { "re", "" }, { "sys", "" }, { "collections", "" }, { "struct", "" },
};

struct Module { const char* name; const Word* words; int n; };

constexpr Word PY_YVAK[] = {
    { "window", "(w=640, h=480, title='Python')" }, { "clear", "(цвет)" }, { "rect", "(x, y, w, h, цвет)" },
    { "pixel", "(x, y, цвет)" }, { "line", "(x0, y0, x1, y1, цвет)" }, { "circle", "(x, y, r, цвет, fill=True)" },
    { "text", "(x, y, строка, цвет, размер)" }, { "show", "()  кадр на экран" },
    { "event", "() -> (вид, a, b) или None" }, { "size", "() -> (w, h)" }, { "mouse", "() -> (x, y, нажата)" },
    { "rgb", "(r, g, b)" }, { "notify", "(заголовок, текст)" }, { "LEFT", "" }, { "RIGHT", "" }, { "UP", "" },
    { "DOWN", "" }, { "HOME", "" }, { "END", "" }, { "DELETE", "" }, { "PGUP", "" }, { "PGDN", "" },
};
constexpr Word PY_MATH[] = {
    { "sqrt", "(x)" }, { "sin", "(x)" }, { "cos", "(x)" }, { "tan", "(x)" }, { "atan2", "(y, x)" },
    { "asin", "(x)" }, { "acos", "(x)" }, { "atan", "(x)" }, { "pi", "" }, { "e", "" }, { "floor", "(x)" },
    { "ceil", "(x)" }, { "log", "(x, основание)" }, { "exp", "(x)" }, { "pow", "(x, y)" }, { "fabs", "(x)" },
    { "radians", "(x)" }, { "degrees", "(x)" }, { "isnan", "(x)" }, { "inf", "" },
};
constexpr Word PY_TIME[] = {
    { "sleep", "(секунды)" }, { "sleep_ms", "(мс)" }, { "ticks_ms", "()" }, { "ticks_us", "()" },
    { "ticks_diff", "(новое, старое)" }, { "time", "()" }, { "localtime", "(секунды)" }, { "time_ns", "()" },
};
constexpr Word PY_RANDOM[] = {
    { "randint", "(a, b)" }, { "randrange", "(начало, конец)" }, { "random", "()" }, { "choice", "(список)" },
    { "uniform", "(a, b)" }, { "seed", "(n)" }, { "getrandbits", "(бит)" },
};
constexpr Word PY_JSON[] = { { "dumps", "(объект)" }, { "loads", "(строка)" } };
constexpr Word PY_RE[] = { { "match", "(образец, строка)" }, { "search", "(образец, строка)" },
                           { "sub", "(образец, замена, строка)" }, { "compile", "(образец)" }, { "split", "(образец, строка)" } };
constexpr Word PY_SYS[] = { { "exit", "(код)" }, { "argv", "" }, { "path", "" }, { "platform", "" }, { "version", "" } };

constexpr Module PY_MODULES[] = {
    { "yvak", PY_YVAK, sizeof(PY_YVAK) / sizeof(Word) }, { "math", PY_MATH, sizeof(PY_MATH) / sizeof(Word) },
    { "time", PY_TIME, sizeof(PY_TIME) / sizeof(Word) }, { "random", PY_RANDOM, sizeof(PY_RANDOM) / sizeof(Word) },
    { "json", PY_JSON, sizeof(PY_JSON) / sizeof(Word) }, { "re", PY_RE, sizeof(PY_RE) / sizeof(Word) },
    { "sys", PY_SYS, sizeof(PY_SYS) / sizeof(Word) },
};

constexpr Word YS_WORDS[] = {
    { "def", "" }, { "return", "" }, { "if", "" }, { "elif", "" }, { "else", "" }, { "while", "" }, { "for", "" },
    { "in", "" }, { "and", "" }, { "or", "" }, { "not", "" }, { "import", "" }, { "True", "" }, { "False", "" },
    { "print", "(...)" }, { "input", "(подсказка)" }, { "len", "(x)" }, { "range", "(a, b)" }, { "str", "(x)" },
    { "int", "(x)" }, { "window", "(заголовок, w, h)" }, { "gfx_clear", "(цвет)" }, { "gfx_rect", "(x, y, w, h, цвет)" },
    { "gfx_text", "(x, y, строка, цвет)" }, { "gfx_flush", "()" }, { "sleep", "(мс)" }, { "rgb", "(r, g, b)" },
    { "thread_spawn", "(f)" },
};
constexpr Word C_WORDS[] = {
    { "int", "" }, { "char", "" }, { "double", "" }, { "float", "" }, { "void", "" }, { "struct", "" },
    { "return", "" }, { "while", "" }, { "for", "" }, { "if", "" }, { "else", "" }, { "break", "" },
    { "continue", "" }, { "sizeof", "" }, { "func", "" }, { "print", "(строка)" }, { "clear", "(цвет)" },
    { "rect", "(x, y, w, h, цвет)" }, { "text", "(x, y, строка, цвет)" }, { "flush", "()" }, { "wait", "()" },
    { "exit", "()" }, { "http_get", "(адрес)" },
};
constexpr Word JS_WORDS[] = {
    { "function", "" }, { "return", "" }, { "const", "" }, { "let", "" }, { "async", "" }, { "await", "" },
    { "if", "" }, { "else", "" }, { "for", "" }, { "while", "" }, { "class", "" }, { "new", "" },
    { "console", "" }, { "document", "" }, { "window", "" }, { "fetch", "(адрес)" }, { "setTimeout", "(f, мс)" },
    { "JSON", "" }, { "Math", "" }, { "app", "API приложения" }, { "fs", "" }, { "desk", "" },
};

struct Cand { char name[48]; const char* hint; int score; };

// Слово перед курсором и, если перед ним точка, имя перед точкой ("yvak." -> модуль).
inline void wordAt(const char* text, int caret, int& start, char* module, int modCap) {
    start = caret;
    while (start > 0 && identByte(text[start - 1])) --start;
    module[0] = 0;
    if (start > 0 && text[start - 1] == '.') {
        int me = start - 1, ms = me;
        while (ms > 0 && identByte(text[ms - 1])) --ms;
        int n = me - ms;
        if (n > 0 && n < modCap) { for (int i = 0; i < n; ++i) module[i] = text[ms + i]; module[n] = 0; }
    }
}

inline bool startsWithN(const char* s, const char* pre, int n) {
    for (int i = 0; i < n; ++i) if (!s[i] || s[i] != pre[i]) return false;
    return true;
}
// Совпадение начала без учёта регистра латиницы: "Pri" находит "print".
inline bool startsWithCI(const char* s, const char* pre, int n) {
    for (int i = 0; i < n; ++i) {
        char a = s[i], b = pre[i];
        if (!a) return false;
        if (a >= 'A' && a <= 'Z') a = (char)(a + 32);
        if (b >= 'A' && b <= 'Z') b = (char)(b + 32);
        if (a != b) return false;
    }
    return true;
}

inline int addCand(Cand* out, int n, int cap, const char* s, int len, const char* hint, int score) {
    if (len <= 0 || len >= 48) return n;
    for (int i = 0; i < n; ++i) {
        if ((int)__builtin_strlen(out[i].name) == len && startsWithN(out[i].name, s, len)) {
            if (score > out[i].score) out[i].score = score;
            if (hint && hint[0] && !(out[i].hint && out[i].hint[0])) out[i].hint = hint;
            return n;
        }
    }
    if (n >= cap) {
        // Полный список: вытесняем самого слабого, если новый сильнее.
        int worst = 0;
        for (int i = 1; i < n; ++i) if (out[i].score < out[worst].score) worst = i;
        if (out[worst].score >= score) return n;
        n = worst;
        for (int i = 0; i < len; ++i) out[n].name[i] = s[i];
        out[n].name[len] = 0; out[n].hint = hint; out[n].score = score;
        return cap;
    }
    for (int i = 0; i < len; ++i) out[n].name[i] = s[i];
    out[n].name[len] = 0; out[n].hint = hint; out[n].score = score;
    return n + 1;
}

// Подсказки для слова prefix (длина plen) в тексте text. module - имя перед точкой.
// Порядок: члены модуля, слова языка, слова из самого текста; внутри - точное начало по
// регистру выше, короче выше. Слово, набранное целиком, не предлагается.
inline int complete(int lang, const char* prefix, int plen, const char* module,
                    const char* text, int len, int caretWordStart, Cand* out, int cap) {
    int n = 0;
    auto scoreOf = [&](const char* w, int base) {
        int s = base;
        if (startsWithN(w, prefix, plen)) s += 50;
        int wl = (int)__builtin_strlen(w);
        return s - (wl > 40 ? 40 : wl);
    };
    auto consider = [&](const Word* ws, int count, int base) {
        for (int i = 0; i < count; ++i) {
            const char* w = ws[i].name;
            int wl = (int)__builtin_strlen(w);
            if (wl == plen && startsWithN(w, prefix, plen)) continue;
            if (startsWithCI(w, prefix, plen)) n = addCand(out, n, cap, w, wl, ws[i].hint, scoreOf(w, base));
        }
    };
    if (module && module[0]) {
        if (lang != LANG_PY) return 0;
        for (const Module& m : PY_MODULES) {
            if (__builtin_strcmp(m.name, module) == 0) consider(m.words, m.n, 300);
        }
        // Неизвестный модуль или переменная: только слова из текста после точек.
        if (n) goto sort;
    } else {
        switch (lang) {
            case LANG_PY: consider(PY_WORDS, sizeof(PY_WORDS) / sizeof(Word), 200); break;
            case LANG_YS: consider(YS_WORDS, sizeof(YS_WORDS) / sizeof(Word), 200); break;
            case LANG_C:  consider(C_WORDS, sizeof(C_WORDS) / sizeof(Word), 200); break;
            case LANG_JS: consider(JS_WORDS, sizeof(JS_WORDS) / sizeof(Word), 200); break;
        }
    }
    if (plen > 0) {
        // Слова из текста. Своё недописанное слово под курсором не считается.
        for (int i = 0; i < len;) {
            if (!identByte(text[i]) || (text[i] >= '0' && text[i] <= '9')) { ++i; continue; }
            int s = i;
            while (i < len && identByte(text[i])) ++i;
            int wl = i - s;
            if (s == caretWordStart) continue;
            if (wl <= plen || wl >= 48) continue;
            if (!startsWithCI(text + s, prefix, plen)) continue;
            char tmp[48];
            for (int k = 0; k < wl; ++k) tmp[k] = text[s + k];
            tmp[wl] = 0;
            n = addCand(out, n, cap, tmp, wl, "", scoreOf(tmp, 100));
        }
    }
sort:
    for (int i = 1; i < n; ++i) {
        Cand c = out[i];
        int j = i - 1;
        while (j >= 0 && out[j].score < c.score) { out[j + 1] = out[j]; --j; }
        out[j + 1] = c;
    }
    return n;
}

// Комментирование строк блока: если все непустые строки уже с prefix (после отступа),
// он снимается, иначе добавляется после общего отступа. Пустые строки не трогаются.
inline int toggleComment(const char* in, int n, const char* prefix, char* out, int cap) {
    int pl = (int)__builtin_strlen(prefix);
    bool all = true, any = false;
    int minIndent = 1 << 30;
    for (int i = 0; i < n;) {
        int s = i, e = i;
        while (e < n && in[e] != '\n') ++e;
        int k = s;
        while (k < e && (in[k] == ' ' || in[k] == '\t')) ++k;
        if (k < e) {
            any = true;
            if (k - s < minIndent) minIndent = k - s;
            if (!(e - k >= pl && startsWithN(in + k, prefix, pl))) all = false;
        }
        i = e + 1;
    }
    if (!any) all = false;
    int o = 0;
    auto put = [&](char c) { if (o < cap - 1) out[o++] = c; };
    for (int i = 0; i < n;) {
        int s = i, e = i;
        while (e < n && in[e] != '\n') ++e;
        int k = s;
        while (k < e && (in[k] == ' ' || in[k] == '\t')) ++k;
        if (k == e) { for (int j = s; j < e; ++j) put(in[j]); }
        else if (all) {
            for (int j = s; j < k; ++j) put(in[j]);
            int j = k + pl;
            if (j < e && in[j] == ' ') ++j;
            for (; j < e; ++j) put(in[j]);
        } else {
            int cut = s + (minIndent < (k - s) ? minIndent : (k - s));
            for (int j = s; j < cut; ++j) put(in[j]);
            for (int j = 0; j < pl; ++j) put(prefix[j]);
            put(' ');
            for (int j = cut; j < e; ++j) put(in[j]);
        }
        if (e < n) put('\n');
        i = e + 1;
    }
    out[o] = 0;
    return o;
}

// Годится ли строка как имя: буквы (и русские), цифры, _, не с цифры.
inline bool validIdent(const char* s) {
    if (!s || !s[0] || (s[0] >= '0' && s[0] <= '9')) return false;
    for (const char* c = s; *c; ++c) if (!identByte(*c)) return false;
    return true;
}

// Переименование: from меняется на to только целым словом и только в коде, строки и
// комментарии не трогаем (иначе print("count") тоже поменялся бы). lang - LANG_*.
// Возвращает число замен; -1, если результат не влез в cap.
inline int renameWord(const char* src, int len, const char* from, const char* to, int lang, char* out, int cap) {
    int fn = (int)__builtin_strlen(from), tn = (int)__builtin_strlen(to);
    bool hashComment = lang == LANG_PY || lang == LANG_YS;
    bool slashComment = lang == LANG_C || lang == LANG_JS;
    int o = 0, n = 0;
    auto put = [&](const char* p, int k) -> bool {
        if (o + k >= cap) return false;
        for (int i = 0; i < k; ++i) out[o++] = p[i];
        return true;
    };
    for (int i = 0; i < len;) {
        char c = src[i];
        // Комментарий до конца строки.
        if ((hashComment && c == '#') || (slashComment && c == '/' && i + 1 < len && src[i + 1] == '/')) {
            int e = i; while (e < len && src[e] != '\n') ++e;
            if (!put(src + i, e - i)) return -1;
            i = e; continue;
        }
        if (slashComment && c == '/' && i + 1 < len && src[i + 1] == '*') {
            int e = i + 2; while (e + 1 < len && !(src[e] == '*' && src[e + 1] == '/')) ++e;
            e = e + 2 <= len ? e + 2 : len;
            if (!put(src + i, e - i)) return -1;
            i = e; continue;
        }
        // Строка: обычная или тройная (Python), с экранированием.
        if (c == '"' || c == '\'' || (c == '`' && lang == LANG_JS)) {
            bool triple = lang == LANG_PY && i + 2 < len && src[i + 1] == c && src[i + 2] == c;
            int e = i + (triple ? 3 : 1);
            while (e < len) {
                if (src[e] == '\\') { e += 2; continue; }
                if (triple ? (e + 2 < len && src[e] == c && src[e + 1] == c && src[e + 2] == c) : src[e] == c) { e += triple ? 3 : 1; break; }
                if (!triple && src[e] == '\n' && c != '`') break;
                ++e;
            }
            if (e > len) e = len;
            if (!put(src + i, e - i)) return -1;
            i = e; continue;
        }
        if (identByte(c)) {
            int e = i; while (e < len && identByte(src[e])) ++e;
            // После точки - поле чужого объекта (obj.count), его не трогаем, только своё имя.
            bool attr = i > 0 && src[i - 1] == '.';
            if (!attr && e - i == fn && startsWithN(src + i, from, fn)) { if (!put(to, tn)) return -1; ++n; }
            else if (!put(src + i, e - i)) return -1;
            i = e; continue;
        }
        if (!put(src + i, 1)) return -1;
        ++i;
    }
    if (o >= cap) return -1;
    out[o] = 0;
    return n;
}

// Поиск подстроки без учёта регистра (латиница и кириллица). -1, если нет.
inline int findCI(const char* hay, int hn, const char* needle) {
    int nn = (int)__builtin_strlen(needle);
    if (!nn) return -1;
    for (int i = 0; i + nn <= hn; ++i) {
        int a = i, b = 0;
        bool ok = true;
        while (b < nn) {
            u32 ca, cb;
            int la = decode(hay + a, ca), lb = decode(needle + b, cb);
            if (!la || !lb || a + la > hn || lowerCp(ca) != lowerCp(cb)) { ok = false; break; }
            a += la; b += lb;
        }
        if (ok) return i;
        while (i + 1 < hn && ((u8)hay[i + 1] & 0xC0) == 0x80) ++i;
    }
    return -1;
}
}
