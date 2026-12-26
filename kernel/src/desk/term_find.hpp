// ЫвакОС - поиск по выводу Терминала и слова под курсором. Без окон: строки
// приходят как массив символов, поэтому это проверяет обычный тест.
#pragma once

namespace yvak::desk::termfind {
using Cp = unsigned int;

inline Cp lower(Cp c) {
    if (c >= 'A' && c <= 'Z') return c + 32;
    if (c >= 0x410 && c <= 0x42F) return c + 32;
    if (c == 0x401) return 0x451;
    return c;
}

// Первое место не раньше from, где строка совпала с запросом (большие буквы не важны).
template <typename At> int match(At at, int len, const Cp* q, int qn, int from) {
    if (qn <= 0) return -1;
    for (int i = from < 0 ? 0 : from; i + qn <= len; ++i) {
        int k = 0;
        while (k < qn && lower(at(i + k)) == lower(q[k])) ++k;
        if (k == qn) return i;
    }
    return -1;
}

// Двойной щелчок берёт путь или имя целиком: точки, дефисы и косые черты внутри слова.
inline bool wordCp(Cp c) {
    if (c > 0x7F) return c != 0xA0 && !(c >= 0x2500 && c < 0x2600);
    return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
           c == '_' || c == '-' || c == '.' || c == '/' || c == '~' || c == '+' || c == '@';
}

template <typename At> bool word(At at, int len, int col, int& a, int& b) {
    if (col < 0 || col >= len || !wordCp(at(col))) return false;
    a = b = col;
    while (a > 0 && wordCp(at(a - 1))) --a;
    while (b < len && wordCp(at(b))) ++b;
    return true;
}

// Адрес http(s) под курсором: [a, b).
template <typename At> bool link(At at, int len, int col, int& a, int& b) {
    if (col < 0 || col >= len) return false;
    auto part = [](Cp c) { return c > ' ' && c != '"' && c != '\'' && c != '<' && c != '>' && c != '`'; };
    if (!part(at(col))) return false;
    int s = col, e = col;
    while (s > 0 && part(at(s - 1))) --s;
    while (e < len && part(at(e))) ++e;
    static const Cp H[] = { 'h', 't', 't', 'p' };
    for (int i = match(at, e, H, 4, s); i >= 0 && i <= col; i = match(at, e, H, 4, i + 1)) {
        int k = i + 4;
        if (k < e && at(k) == 's') ++k;
        if (k + 3 >= e || at(k) != ':' || at(k + 1) != '/' || at(k + 2) != '/') continue;
        a = i; b = e;
        // Точка, запятая и скобка в конце предложения к адресу не относятся.
        while (b > k + 4 && (at(b - 1) == '.' || at(b - 1) == ',' || at(b - 1) == ')' || at(b - 1) == ';' || at(b - 1) == ':')) --b;
        return col < b;
    }
    return false;
}
}
