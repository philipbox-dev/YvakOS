// ЫвакОС - построитель текста с оформлением. Все чужие форматы (docx, doc, rtf, epub...)
// сводятся к нему, а готовое отдаётся окну в формате YKTX (ui/richtext).
// Памятью владеет сам, про окна не знает: собирается и в тесте.
#pragma once
#include "../types.h"
#include "../lib/new.hpp"
#include "../lib/string.h"
#include "../mem/heap.hpp"

namespace yvak::doc {

template <typename T>
class Vec {
public:
    Vec() = default;
    ~Vec() { if (d_) heap::kfree(d_); }
    Vec(const Vec&) = delete;
    Vec& operator=(const Vec&) = delete;
    bool reserve(u64 n) {
        if (n <= cap_) return true;
        u64 c = cap_ ? cap_ * 2 : 32;
        while (c < n) c *= 2;
        T* d = static_cast<T*>(heap::kmalloc(c * sizeof(T)));
        if (!d) return false;
        if (n_) memcpy(d, d_, n_ * sizeof(T));
        if (d_) heap::kfree(d_);
        d_ = d; cap_ = c;
        return true;
    }
    bool push(const T& v) { T copy = v; if (!reserve(n_ + 1)) return false; d_[n_++] = copy; return true; }
    bool append(const T* s, u64 n) { if (!reserve(n_ + n)) return false; if (n) memcpy(d_ + n_, s, n * sizeof(T)); n_ += n; return true; }
    bool resize(u64 n) { if (!reserve(n)) return false; if (n > n_) memset(d_ + n_, 0, (n - n_) * sizeof(T)); n_ = n; return true; }
    void clear() { n_ = 0; }
    void cut(u64 n) { if (n < n_) n_ = n; }
    u64 size() const { return n_; }
    T* data() { return d_; }
    const T* data() const { return d_; }
    T& operator[](u64 i) { return d_[i]; }
    const T& operator[](u64 i) const { return d_[i]; }
    T* take() { T* d = d_; d_ = nullptr; n_ = cap_ = 0; return d; }
private:
    static_assert(__is_trivially_copyable(T));
    T* d_ = nullptr; u64 n_ = 0, cap_ = 0;
};

inline int utf8Put(u32 c, char* o) {
    if (c < 0x80) { o[0] = (char)c; return 1; }
    if (c < 0x800) { o[0] = (char)(0xC0 | c >> 6); o[1] = (char)(0x80 | (c & 63)); return 2; }
    if (c < 0x10000) { o[0] = (char)(0xE0 | c >> 12); o[1] = (char)(0x80 | (c >> 6 & 63)); o[2] = (char)(0x80 | (c & 63)); return 3; }
    if (c > 0x10FFFF) c = 0xFFFD;
    if (c < 0x10000) return utf8Put(c, o);
    o[0] = (char)(0xF0 | c >> 18); o[1] = (char)(0x80 | (c >> 12 & 63)); o[2] = (char)(0x80 | (c >> 6 & 63)); o[3] = (char)(0x80 | (c & 63));
    return 4;
}

struct Text : Vec<char> {
    void add(const char* s) { append(s, strlen(s)); }
    void add(const char* s, u64 n) { append(s, n); }
    void cp(u32 c) { char b[4]; append(b, (u64)utf8Put(c, b)); }
    void num(i64 v) { char t[24]; int k = 24; bool neg = v < 0; u64 u = neg ? 0 - (u64)v : (u64)v; do t[--k] = (char)('0' + u % 10); while (u /= 10); if (neg) t[--k] = '-'; append(t + k, (u64)(24 - k)); }
    const char* c() { if (!reserve(size() + 1)) return ""; data()[size()] = 0; return data(); }
};

// Те же четыре байта на символ, что ui::Attr.
struct Fmt { u8 flags = 0, size = 16, color = 0, para = 0; };
enum : u8 { F_BOLD = 1, F_UNDER = 2, F_STRIKE = 4, F_MONO = 8 };
enum : u8 { P_CENTER = 1, P_RIGHT = 2, P_HEAD = 4, P_BULLET = 16, P_NUM = 32 };       // заголовок: P_HEAD * 1..3
enum : u8 { C_RED = 1, C_YELLOW, C_GREEN, C_BLUE, C_VIOLET, C_PINK, C_DIM };

// Шрифт - старшие пять бит байта цвета (ui/richtext.hpp). Порядок как в tools/genfonts.py.
constexpr int C_FONT_SHIFT = 3, C_FONTS = 14;
inline const char* fontName(int i) {
    static const char* const N[C_FONTS] = { "Hack", "Liberation Sans", "Liberation Serif", "Liberation Mono", "Adwaita Mono", "Roboto", "Roboto Condensed",
        "Source Sans 3", "Noto Serif", "Cormorant", "Unbounded", "Tektur", "Ruslan Display", "Marck Script" };
    return i > 0 && i <= C_FONTS ? N[i - 1] : "";
}
// Чужие имена заменяются шрифтами с теми же ширинами букв. 0 - обычный шрифт системы.
inline u8 fontBits(const char* name) {
    int f = 0;
    if (!strcmp(name, "Arial") || !strcmp(name, "Helvetica")) f = 2;
    else if (!strncmp(name, "Times", 5)) f = 3;
    else if (!strcmp(name, "Courier New")) f = 4;
    else for (int i = 1; i <= C_FONTS; ++i) if (!strcmp(name, fontName(i))) f = i;
    return (u8)(f << C_FONT_SHIFT);
}

inline u8 headPara(int level) { return (u8)(P_HEAD * (level < 1 ? 1 : level > 3 ? 3 : level)); }

// Ближайший цвет из палитры редактора. Чёрный, белый и серый идут цветом темы: в тёмной
// теме чёрный текст из документа был бы не виден.
inline u8 nearColor(u32 rgb) {
    int r = (int)(rgb >> 16 & 255), g = (int)(rgb >> 8 & 255), b = (int)(rgb & 255);
    int hi = r > g ? r : g, lo = r < g ? r : g; if (b > hi) hi = b; if (b < lo) lo = b;
    if (hi - lo < 48) return hi > 90 && hi < 200 ? C_DIM : 0;
    int h; int d = hi - lo;                                        // оттенок 0..359
    if (hi == r) h = 60 * (g - b) / d; else if (hi == g) h = 120 + 60 * (b - r) / d; else h = 240 + 60 * (r - g) / d;
    if (h < 0) h += 360;
    return h < 28 || h >= 345 ? C_RED : h < 70 ? C_YELLOW : h < 170 ? C_GREEN : h < 255 ? C_BLUE : h < 290 ? C_VIOLET : C_PINK;
}

constexpr u64 MAX_TEXT = 12u << 20;

class Rich {
public:
    Fmt f;              // чем пишется следующий текст
    bool full = false;  // документ не поместился целиком

    void put(const char* s, u64 n) {
        if (size() + n > MAX_TEXT) { full = true; return; }
        for (u64 i = 0; i < n; ++i) {
            char c = s[i];
            if (c == '\r' || (c >= 0 && c < 32 && c != '\n' && c != '\t')) continue;
            t_.push(c); a_.push(f);
        }
    }
    void put(const char* s) { put(s, strlen(s)); }
    void cp(u32 c) { char b[4]; put(b, (u64)utf8Put(c, b)); }
    void nl() { put("\n", 1); }
    // Новый абзац, но без лишних пустых строк.
    void para() { if (size() && t_[size() - 1] != '\n') nl(); }
    void gap() { para(); if (size() > 1 && t_[size() - 2] != '\n') nl(); }
    u64 size() const { return t_.size(); }
    char last() const { return size() ? t_[size() - 1] : '\n'; }
    // Свойства абзаца узнаются и после его текста: проставить их задним числом.
    void setPara(u64 from, u8 para) { for (u64 i = from; i < size(); ++i) a_[i].para = para; }
    const char* text() const { return t_.data(); }
    const Fmt* fmt() const { return a_.data(); }
    void cut(u64 n) { t_.cut(n); a_.cut(n); }
    void append(const Rich& o, u8 flags = 0) {
        Fmt was = f;
        for (u64 i = 0; i < o.size(); ++i) { f = o.a_[i]; f.flags |= flags; put(o.t_.data() + i, 1); }
        f = was;
    }

    // YKTX: заголовок, текст, оформление. Буфер из кучи отдаётся вызвавшему.
    u8* finish(u64& len) {
        while (size() && (last() == '\n' || last() == ' ')) cut(size() - 1);
        u64 n = size();
        len = 12 + n * 5;
        u8* d = static_cast<u8*>(heap::kmalloc(len));
        if (!d) { len = 0; return nullptr; }
        memcpy(d, "YKTX\1\0\0\0", 8);
        for (int i = 0; i < 4; ++i) d[8 + i] = (u8)(n >> (8 * i));
        if (n) { memcpy(d + 12, t_.data(), n); memcpy(d + 12 + n, a_.data(), n * 4); }
        return d;
    }
private:
    Vec<char> t_; Vec<Fmt> a_;
};

inline int charLen(const char* s) { u8 c = (u8)*s; return c < 0xC0 ? 1 : c < 0xE0 ? 2 : c < 0xF0 ? 3 : 4; }
inline int colsIn(const char* s, u64 n) { int k = 0; for (u64 i = 0; i < n; ++i) if (((u8)s[i] & 0xC0) != 0x80) ++k; return k; }

// Таблица: ячейки собираются по порядку, потом рисуются ровными колонками моноширинным
// шрифтом. Длинный текст переносится внутри своей колонки.
class Table {
public:
    bool grid = true;            // линии между строками
    int  maxWidth = 80;          // букв в строке листа

    void cell(const char* s, u64 n, bool bold = false, bool right = false, int span = 1) {
        while (n && (s[n - 1] == '\n' || s[n - 1] == ' ')) --n;
        while (n && (*s == '\n' || *s == ' ')) { ++s; --n; }
        if (col_ >= MAX_COL || cells_.size() >= MAX_CELLS) return;
        cells_.push({ (u32)txt_.size(), (u32)n, (u32)row_, (u16)col_, bold, right });
        txt_.append(s, n);
        col_ += span > 1 ? span : 1;
        if (n && col_ > cols_) cols_ = col_ < MAX_COL ? col_ : MAX_COL;
    }
    void skipTo(int c) { if (c > col_) col_ = c; }
    void rowTo(int r) { if (r > row_) { row_ = r; col_ = 0; } }
    void endRow() { ++row_; col_ = 0; }
    int  col() const { return col_; }
    int  row() const { return row_; }
    bool empty() const { return cells_.size() == 0 || !cols_; }

    // Возвращает ширину в буквах, чтобы окно могло расширить лист.
    int render(Rich& o) {
        if (empty()) return 0;
        int want[MAX_COL] = {}, least[MAX_COL] = {};
        for (u64 i = 0; i < cells_.size(); ++i) {
            const Cell& c = cells_[i]; const char* s = txt_.data() + c.at;
            for (u32 a = 0; a < c.n;) {
                u32 e = a, w = a; int word = 0;
                for (; e < c.n && s[e] != '\n'; ++e) if (s[e] == ' ') { int k = colsIn(s + w, e - w); if (k > word) word = k; w = e + 1; }
                int k = colsIn(s + w, e - w); if (k > word) word = k;
                int line = colsIn(s + a, e - a);
                if (line > want[c.col]) want[c.col] = line;
                if (word > least[c.col]) least[c.col] = word;
                a = e + 1;
            }
        }
        Fmt was = o.f; o.f = Fmt{}; o.f.flags = F_MONO; o.f.size = 13;
        o.para();
        int widest = 0;
        // Очень широкую таблицу режем на полосы колонок.
        for (int from = 0; from < cols_;) {
            int to = from, sum = 1, room = maxWidth;
            while (to < cols_) { int m = least[to] < 6 ? least[to] : least[to] > 18 ? 18 : least[to]; if (m < 1) m = 1; if (to > from && sum + m + 3 > room) break; sum += m + 3; ++to; }
            int w[MAX_COL]; int left = room - 1 - (to - from) * 3;
            shareWidth(want, from, to, left, w);
            int total = 1; for (int c = from; c < to; ++c) total += w[c] + 3;
            if (total > widest) widest = total;
            band(o, from, to, w);
            from = to;
            if (from < cols_) o.nl();
        }
        o.f = was;
        o.nl();
        return widest;
    }

private:
    static constexpr int MAX_COL = 256;
    static constexpr u64 MAX_CELLS = 400000;
    struct Cell { u32 at, n, row; u16 col; bool bold, right; };
    Vec<Cell> cells_; Vec<char> txt_;
    int row_ = 0, col_ = 0, cols_ = 0;

    // Узким колонкам даём сколько просят, остаток делят широкие.
    static void shareWidth(const int* want, int from, int to, int left, int* w) {
        for (int c = from; c < to; ++c) w[c] = 0;
        int open = to - from;
        for (bool again = true; again && open;) {
            again = false;
            int part = left / open; if (part < 1) part = 1;
            for (int c = from; c < to; ++c) if (!w[c] && want[c] <= part) { w[c] = want[c] > 0 ? want[c] : 1; left -= w[c]; --open; again = true; }
        }
        for (int c = from; c < to; ++c) if (!w[c]) { w[c] = left / open > 1 ? left / open : 1; left -= w[c]; --open; }
    }
    static void rule(Rich& o, int from, int to, const int* w, const char* l, const char* m, const char* r) {
        u8 was = o.f.color; o.f.color = C_DIM;
        o.put(l);
        for (int c = from; c < to; ++c) { for (int k = 0; k < w[c] + 2; ++k) o.put("─"); o.put(c + 1 < to ? m : r); }
        o.nl(); o.f.color = was;
    }
    // Сколько байт взять в строку шириной w. next - откуда продолжать.
    static u32 wrap(const char* s, u32 n, int w, u32& next) {
        u32 i = 0, sp = 0; int k = 0;
        while (i < n && s[i] != '\n' && k < w) { if (s[i] == ' ') sp = i; u32 l = (u32)charLen(s + i); i = i + l > n ? n : i + l; ++k; }
        if (i >= n) { next = n; return n; }
        if (s[i] == '\n' || s[i] == ' ') { next = i + 1; return i; }
        if (sp) { next = sp + 1; return sp; }
        next = i; return i;
    }
    void band(Rich& o, int from, int to, const int* w) {
        rule(o, from, to, w, "┌", "┬", "┐");
        u64 i = 0; int lastRow = cells_.size() ? (int)cells_[cells_.size() - 1].row : 0;
        for (int r = 0; r <= lastRow && !o.full; ++r) {
            u64 b = i; while (i < cells_.size() && (int)cells_[i].row == r) ++i;
            if (b == i) continue;
            u32 pos[MAX_COL] = {}; const Cell* at[MAX_COL] = {};
            for (u64 k = b; k < i; ++k) at[cells_[k].col] = &cells_[k];
            for (bool more = true, first = true; more; first = false) {
                more = false;
                u8 flags = o.f.flags;
                for (int c = from; c < to; ++c) {
                    o.f.color = C_DIM; o.put(c == from ? "│ " : " │ "); o.f.color = 0;
                    const Cell* x = at[c]; int used = 0; u32 len = 0; const char* s = nullptr;
                    if (x && (pos[c] < x->n || (first && !x->n))) {
                        s = txt_.data() + x->at + pos[c]; u32 next = 0;
                        len = wrap(s, x->n - pos[c], w[c], next); pos[c] += next; used = colsIn(s, len);
                        if (pos[c] < x->n) more = true;
                    }
                    bool right = x && x->right;
                    if (right) for (int k = used; k < w[c]; ++k) o.put(" ");
                    if (x && x->bold) o.f.flags |= F_BOLD;
                    for (u32 k = 0; k < len; ++k) o.put(s[k] == '\t' ? " " : s + k, 1);
                    o.f.flags = flags;
                    if (!right) for (int k = used; k < w[c]; ++k) o.put(" ");
                }
                o.f.color = C_DIM; o.put(" │"); o.f.color = 0; o.nl();
            }
            if (grid && r < lastRow) rule(o, from, to, w, "├", "┼", "┤");
        }
        rule(o, from, to, w, "└", "┴", "┘");
    }
};
}
