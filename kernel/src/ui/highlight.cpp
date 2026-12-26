// ЫвакОС - подсветка языков для редактора. Классы те же, что у highlightGeneric:
// 1 слово языка, 2 строка, 3 комментарий, 4 число, 5 функция, 6 оператор, 7 тип.
// Разбор построчный, как и весь редактор: многострочный комментарий подсвечу
// только в строке, где он открыт, зато правка строки не стоит прохода по файлу.
#include "editor.hpp"

namespace yvak::ui {
namespace {
const char* const CPP_KW[] = { "if", "else", "while", "for", "do", "return", "break", "continue", "switch", "case",
                               "default", "struct", "class", "namespace", "template", "typename", "public", "private",
                               "protected", "virtual", "override", "new", "delete", "this", "using", "typedef", "sizeof",
                               "static", "const", "constexpr", "extern", "enum", "union", "goto", "volatile", "inline",
                               "nullptr", "true", "false", "#include", "#define", "#pragma", nullptr };
const char* const CPP_TY[] = { "int", "char", "void", "long", "short", "unsigned", "signed", "float", "double", "auto",
                               "u8", "u16", "u32", "u64", "i8", "i16", "i32", "i64", "bool", "size_t", nullptr };
const char* const JS_KW[] = { "function", "return", "if", "else", "for", "while", "do", "switch", "case", "default",
                              "break", "continue", "new", "delete", "typeof", "instanceof", "in", "of", "class",
                              "extends", "super", "this", "const", "let", "var", "async", "await", "yield", "try",
                              "catch", "finally", "throw", "import", "export", "from", "true", "false", "null",
                              "undefined", nullptr };
const char* const JS_BI[] = { "console", "Math", "JSON", "Object", "Array", "String", "Number", "Promise", "ui", "fs",
                              "desk", "setTimeout", "setInterval", nullptr };
const char* const PY_KW[] = { "def", "class", "return", "if", "elif", "else", "while", "for", "in", "is", "and", "or",
                              "not", "break", "continue", "pass", "import", "from", "as", "with", "try", "except",
                              "finally", "raise", "lambda", "yield", "global", "nonlocal", "del", "assert", "True",
                              "False", "None", "self", nullptr };
const char* const PY_BI[] = { "print", "input", "len", "range", "str", "int", "float", "list", "dict", "set", "tuple",
                              "open", "enumerate", "zip", "map", "filter", "sorted", "super", nullptr };
const char* const SH_KW[] = { "if", "then", "else", "elif", "fi", "for", "while", "until", "do", "done", "case", "esac",
                              "in", "function", "return", "exit", "local", "export", "source", nullptr };
const char* const SH_BI[] = { "echo", "cd", "ls", "cat", "grep", "sed", "awk", "rm", "cp", "mv", "mkdir", "test",
                              "printf", "read", nullptr };

void paintRange(u8* cls, int a, int b, u8 k) { for (int i = a; i < b; ++i) cls[i] = k; }
bool isDigitCh(char c) { return c >= '0' && c <= '9'; }
int skipSpace(const char* s, int n, int i) { while (i < n && (s[i] == ' ' || s[i] == '\t')) ++i; return i; }
}

void highlightCpp(const char* s, int n, u8* cls) { highlightGeneric(s, n, cls, CPP_KW, CPP_TY, nullptr, 0, true); }
void highlightJs(const char* s, int n, u8* cls) { highlightGeneric(s, n, cls, JS_KW, nullptr, JS_BI, 0, true); }
void highlightPython(const char* s, int n, u8* cls) { highlightGeneric(s, n, cls, PY_KW, nullptr, PY_BI, '#', false); }
void highlightShell(const char* s, int n, u8* cls) { highlightGeneric(s, n, cls, SH_KW, nullptr, SH_BI, '#', false); }

void highlightJson(const char* s, int n, u8* cls) {
    paintRange(cls, 0, n, 0);
    for (int i = 0; i < n;) {
        if (s[i] == '"') {
            int j = i + 1;
            while (j < n && s[j] != '"') { if (s[j] == '\\') ++j; ++j; }
            j = j + 1 < n ? j + 1 : n;
            // Ключ отличаю по двоеточию после строки.
            int q = skipSpace(s, n, j);
            paintRange(cls, i, j, q < n && s[q] == ':' ? 5 : 2);
            i = j;
        } else if (isDigitCh(s[i]) || s[i] == '-') {
            int j = i + 1;
            while (j < n && (isDigitCh(s[j]) || s[j] == '.' || s[j] == 'e' || s[j] == 'E')) ++j;
            paintRange(cls, i, j, 4);
            i = j;
        } else if (s[i] == 't' || s[i] == 'f' || (s[i] == 'n' && i + 3 < n)) {
            int j = i;
            while (j < n && s[j] >= 'a' && s[j] <= 'z') ++j;
            paintRange(cls, i, j, 1);
            i = j;
        } else ++i;
    }
}

void highlightIni(const char* s, int n, u8* cls) {
    paintRange(cls, 0, n, 0);
    int i = skipSpace(s, n, 0);
    if (i >= n) return;
    if (s[i] == '#' || s[i] == ';') { paintRange(cls, i, n, 3); return; }
    if (s[i] == '[') { paintRange(cls, i, n, 1); return; }
    int eq = i;
    while (eq < n && s[eq] != '=' && s[eq] != ':') ++eq;
    if (eq >= n) return;
    paintRange(cls, i, eq, 5);
    cls[eq] = 6;
    paintRange(cls, eq + 1, n, 2);
}

void highlightMarkdown(const char* s, int n, u8* cls) {
    paintRange(cls, 0, n, 0);
    int i = skipSpace(s, n, 0);
    if (i >= n) return;
    if (s[i] == '#') { paintRange(cls, i, n, 1); return; }
    if (s[i] == '>') { paintRange(cls, i, n, 3); return; }
    if ((s[i] == '-' || s[i] == '*' || s[i] == '+') && i + 1 < n && s[i + 1] == ' ') cls[i] = 6;
    for (int k = i; k < n; ++k) {
        if (s[k] != '`' && s[k] != '*') continue;
        int j = k + 1;
        while (j < n && s[j] != s[k]) ++j;
        if (j >= n) continue;
        paintRange(cls, k, j + 1, s[k] == '`' ? 2 : 7);
        k = j;
    }
}

void highlightHtml(const char* s, int n, u8* cls) {
    paintRange(cls, 0, n, 0);
    for (int i = 0; i < n; ++i) {
        if (s[i] != '<') continue;
        if (i + 3 < n && s[i + 1] == '!' && s[i + 2] == '-') {
            int j = i + 4;
            while (j + 2 < n && !(s[j] == '-' && s[j + 1] == '-' && s[j + 2] == '>')) ++j;
            j = j + 3 < n ? j + 3 : n;
            paintRange(cls, i, j, 3);
            i = j - 1;
            continue;
        }
        int j = i + 1;
        while (j < n && s[j] != ' ' && s[j] != '>') ++j;
        paintRange(cls, i, j, 1);
        while (j < n && s[j] != '>') {
            if (s[j] == '"' || s[j] == '\'') {
                int q = j + 1;
                while (q < n && s[q] != s[j]) ++q;
                q = q + 1 < n ? q + 1 : n;
                paintRange(cls, j, q, 2);
                j = q;
                continue;
            }
            cls[j] = s[j] == '=' ? 6 : 5;
            ++j;
        }
        if (j < n) cls[j] = 1;
        i = j;
    }
}
}
