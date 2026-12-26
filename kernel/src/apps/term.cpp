// ЫвакОС - модель терминала.
#include "../profile.hpp"
#include "term.hpp"
#include "../mem/heap.hpp"

namespace yvak::term {
namespace {
struct Line { Cell c[MAX_COLS]; yvak::u16 len; bool cont; };

Line* g_lines = nullptr;
int g_first = 0;
int g_count = 0;
int g_cols = 80;
int g_col = 0;
yvak::u8 g_attr = 0;
yvak::u64 g_ver = 1;

// Ёмкость истории: в Лёгкой втрое меньше, это 4 МБ памяти.
int g_cap = MAX_LINES;
Line& cur() { return g_lines[(g_first + g_count - 1) % g_cap]; }

void newLine() {
    if (g_count < g_cap) ++g_count;
    else g_first = (g_first + 1) % g_cap;
    cur().len = 0;
    cur().cont = false;
    g_col = 0;
}

int decode(const char* s, yvak::u32& cp) {
    const yvak::u8* p = (const yvak::u8*)s;
    if (p[0] < 0x80) { cp = p[0]; return 1; }
    if ((p[0] >> 5) == 6 && (p[1] & 0xC0) == 0x80) { cp = ((p[0] & 0x1F) << 6) | (p[1] & 0x3F); return 2; }
    if ((p[0] >> 4) == 14 && (p[1] & 0xC0) == 0x80 && (p[2] & 0xC0) == 0x80) {
        cp = ((p[0] & 0x0F) << 12) | ((p[1] & 0x3F) << 6) | (p[2] & 0x3F); return 3;
    }
    if ((p[0] >> 3) == 30 && (p[1] & 0xC0) == 0x80 && (p[2] & 0xC0) == 0x80 && (p[3] & 0xC0) == 0x80) {
        cp = ((p[0] & 7) << 18) | ((p[1] & 0x3F) << 12) | ((p[2] & 0x3F) << 6) | (p[3] & 0x3F); return 4;
    }
    cp = 0xFFFD; return 1;
}
}

void init() {
    if (!g_lines) {
        g_cap = profile::is(profile::LEGKAYA) ? 1000 : MAX_LINES;
        g_lines = (Line*)heap::kmalloc(sizeof(Line) * g_cap);
    }
    clear();
}

void resize(int c) {
    if (c < 20) c = 20;
    if (c > MAX_COLS) c = MAX_COLS;
    if (c == g_cols) return;
    g_cols = c;
    if (!g_lines) { ++g_ver; return; }

    Line* nl = (Line*)heap::kmalloc(sizeof(Line) * g_cap);
    if (!nl) { ++g_ver; return; }
    int nCount = 0, nFirst = 0;
    auto push = [&]() -> Line& {
        if (nCount < g_cap) ++nCount; else nFirst = (nFirst + 1) % g_cap;
        Line& l = nl[(nFirst + nCount - 1) % g_cap];
        l.len = 0; l.cont = false;
        return l;
    };
    Line* out = &push();
    for (int i = 0; i < g_count; ++i) {
        const Line& src = g_lines[(g_first + i) % g_cap];
        if (i > 0 && !src.cont) out = &push();
        for (int k = 0; k < src.len; ++k) {
            if (out->len >= g_cols) { out = &push(); out->cont = true; }
            out->c[out->len++] = src.c[k];
        }
    }
    heap::kfree(g_lines);
    g_lines = nl; g_first = nFirst; g_count = nCount;
    g_col = cur().len;
    ++g_ver;
}

int cols() { return g_cols; }

void clear() {
    if (!g_lines) return;
    g_first = 0; g_count = 1; g_col = 0;
    g_lines[0].len = 0;
    g_lines[0].cont = false;
    ++g_ver;
}

void putChar(yvak::u32 cp) {
    if (!g_lines) return;
    if (cp == '\n') { newLine(); ++g_ver; return; }
    if (cp == '\r') { g_col = 0; return; }
    if (cp == 8) {
        Line& l = cur();
        if (g_col > 0) { --g_col; if (l.len > g_col) l.len = (yvak::u16)g_col; }
        else if (g_count > 1) {
            --g_count;
            Line& p = cur();
            if (p.len > 0) { --p.len; g_col = p.len; }
        }
        ++g_ver;
        return;
    }
    if (cp == '\t') { int n = 4 - g_col % 4; for (int i = 0; i < n; ++i) putChar(' '); return; }
    if (g_col >= g_cols) { newLine(); cur().cont = true; }
    Line& l = cur();
    l.c[g_col] = { cp, g_attr };
    ++g_col;
    if (l.len < g_col) l.len = (yvak::u16)g_col;
    ++g_ver;
}

void print(const char* s) {
    while (*s) { yvak::u32 cp; s += decode(s, cp); putChar(cp); }
}

void printN(const char* s, int n) {
    int i = 0;
    while (i < n && s[i]) {
        if (s[i] == COLOR_MARK) {
            if (i + 1 < n && s[i + 1] >= '0' && s[i + 1] <= '9') g_attr = (yvak::u8)(s[i + 1] - '0');
            i += 2;
            continue;
        }
        yvak::u32 cp; i += decode(s + i, cp); putChar(cp);
    }
}

void setColor(yvak::u8 c) { g_attr = c; }
yvak::u8 color() { return g_attr; }

int lineCount() { return g_count; }

const Cell* line(int i, int& len) {
    if (!g_lines || i < 0 || i >= g_count) { len = 0; return nullptr; }
    Line& l = g_lines[(g_first + i) % g_cap];
    len = l.len;
    return l.c;
}

int cursorCol() { return g_col; }
yvak::u64 version() { return g_ver; }
}
