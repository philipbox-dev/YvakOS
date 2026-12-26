// ЫвакОС - части ЫвакIDE без окон: разбор ошибок для панели "Проблемы" и поиск в палитре
// команд. Здесь только текст, поэтому это проверяет тест на хосте (test_ide_parts).
#pragma once
#include "../types.h"

namespace yvak::ide {
struct Problem {
    int line;           // с 1
    char msg[120];
};

inline bool isDigitC(char c) { return c >= '0' && c <= '9'; }

inline bool startsAt(const char* s, const char* w) {
    for (int i = 0; w[i]; ++i) if (s[i] != w[i]) return false;
    return true;
}

// Номер строки в одной строке вывода. Понимает ЫвакСС ("строка 12: ..."), YScript
// ("line 12: error: ..."), Python ("строка 12: TypeError: ...") и QuickJS ("... <input>:12"). Сообщение - остаток после номера.
inline bool parseLine(const char* s, int len, Problem& out) {
    // Трассировка Python ("  File \"x.py\", line 3, in f") - не ошибка, а путь к ней;
    // саму ошибку порт печатает отдельной строкой "строка 3: Тип: сообщение".
    for (int i = 0; i + 6 <= len; ++i) if (startsAt(s + i, "File \"")) return false;
    for (int i = 0; i < len; ++i) {
        int skip = 0;
        if (startsAt(s + i, "строка ")) skip = 13;          // "строка " - 7 букв по 2 байта и пробел
        else if (startsAt(s + i, "line ")) skip = 5;
        else if (startsAt(s + i, "<input>:")) skip = 8;
        else if (startsAt(s + i, ".js:")) skip = 4;
        if (!skip || i + skip >= len || !isDigitC(s[i + skip])) continue;
        int k = i + skip, n = 0;
        while (k < len && isDigitC(s[k]) && n < 1000000) n = n * 10 + (s[k++] - '0');
        if (n <= 0) continue;
        out.line = n;
        // Сообщение: что после номера, без двоеточий и "error:"; пусто - вся строка.
        while (k < len && (s[k] == ':' || s[k] == ' ')) ++k;
        if (startsAt(s + k, "error: ")) k += 7;
        const char* m = k < len ? s + k : s;
        int ml = k < len ? len - k : len;
        int o = 0;
        for (; o < ml && o < (int)sizeof(out.msg) - 1; ++o) out.msg[o] = m[o];
        // Не резать букву UTF-8 пополам.
        while (o > 0 && o == (int)sizeof(out.msg) - 1 && ((u8)out.msg[o - 1] & 0xC0) == 0x80) --o;
        if (o > 0 && o == (int)sizeof(out.msg) - 1 && ((u8)out.msg[o - 1] & 0xC0) == 0xC0) --o;
        out.msg[o] = 0;
        return true;
    }
    return false;
}

// Все ошибки из вывода проверки. Одинаковые строки не повторяются.
inline int parseAll(const char* text, int len, Problem* out, int cap) {
    int n = 0;
    for (int i = 0; i < len && n < cap;) {
        int e = i;
        while (e < len && text[e] != '\n') ++e;
        Problem p;
        if (parseLine(text + i, e - i, p)) {
            bool dup = false;
            for (int k = 0; k < n; ++k) if (out[k].line == p.line) dup = true;
            if (!dup) out[n++] = p;
        }
        i = e + 1;
    }
    return n;
}

// Подходит ли строка к запросу: все буквы запроса по порядку (как в VS Code), без учёта
// регистра для латиницы и кириллицы.
inline u32 lowerCp(u32 c) {
    if (c >= 'A' && c <= 'Z') return c + 32;
    if (c >= 0x410 && c <= 0x42F) return c + 32;
    if (c == 0x401) return 0x451;
    return c;
}
inline int decode(const char* s, u32& cp) {
    u8 b = (u8)s[0];
    if (b < 0x80) { cp = b; return b ? 1 : 0; }
    if ((b & 0xE0) == 0xC0 && s[1]) { cp = ((b & 0x1F) << 6) | ((u8)s[1] & 0x3F); return 2; }
    if ((b & 0xF0) == 0xE0 && s[1] && s[2]) { cp = ((b & 0x0F) << 12) | (((u8)s[1] & 0x3F) << 6) | ((u8)s[2] & 0x3F); return 3; }
    cp = b; return 1;
}
inline bool fuzzy(const char* text, const char* query) {
    const char* t = text;
    for (const char* q = query; *q;) {
        u32 qc; int ql = decode(q, qc);
        if (!ql) break;
        q += ql;
        if (qc == ' ') continue;
        qc = lowerCp(qc);
        bool found = false;
        while (*t) {
            u32 tc; int tl = decode(t, tc);
            t += tl;
            if (lowerCp(tc) == qc) { found = true; break; }
        }
        if (!found) return false;
    }
    return true;
}
}
