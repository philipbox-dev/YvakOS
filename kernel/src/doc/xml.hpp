// ЫвакОС - чтение XML и HTML подряд, без дерева: тег, текст, тег. Приставка пространства
// имён отбрасывается (w:p и p - одно и то же). Испорченный документ читает сколько может.
#pragma once
#include "rich.hpp"

namespace yvak::doc {
class Xml {
public:
    enum Tok { END, OPEN, CLOSE, TEXT };
    Xml(const char* s, u64 n, bool html = false) : p_(s), e_(s + n), html_(html) {}

    Tok next() {
        if (closing_) { closing_ = false; return CLOSE; }
        while (p_ < e_) {
            if (*p_ != '<') {
                ts_ = p_;
                while (p_ < e_ && *p_ != '<') ++p_;
                te_ = p_; raw_ = false;
                return TEXT;
            }
            if (has("<!--")) { skipPast("-->"); continue; }
            if (has("<![CDATA[")) { ts_ = p_ + 9; skipPast("]]>"); te_ = p_ - ts_ >= 3 ? p_ - 3 : p_; raw_ = true; return TEXT; }
            if (p_ + 1 < e_ && (p_[1] == '?' || p_[1] == '!')) { skipPast(">"); continue; }
            bool close = p_ + 1 < e_ && p_[1] == '/';
            p_ += close ? 2 : 1;
            const char* b = p_;
            while (p_ < e_ && *p_ != '>' && *p_ != '/' && *p_ != ' ' && *p_ != '\t' && *p_ != '\n' && *p_ != '\r') ++p_;
            const char* n = b; for (const char* q = b; q < p_; ++q) if (*q == ':') n = q + 1;
            int k = 0; for (; n < p_ && k < 47; ++n) name[k++] = html_ && *n >= 'A' && *n <= 'Z' ? (char)(*n + 32) : *n;
            name[k] = 0;
            as_ = p_;
            for (char q = 0; p_ < e_ && (q || *p_ != '>'); ++p_) if (q) { if (*p_ == q) q = 0; } else if (*p_ == '"' || *p_ == '\'') q = *p_;
            ae_ = p_;
            if (p_ < e_) ++p_;
            if (close) return CLOSE;
            closing_ = (ae_ > as_ && ae_[-1] == '/') || (html_ && isVoid());
            return OPEN;
        }
        return END;
    }
    char name[48] = {};
    bool is(const char* s) const { return !strcmp(name, s); }

    // Значение атрибута с раскрытыми &amp;. false - такого нет. Имя без приставки.
    bool attr(const char* want, char* out, int cap) const {
        out[0] = 0;
        int wl = (int)strlen(want);
        for (const char* q = as_; q < ae_;) {
            while (q < ae_ && (*q <= ' ' || *q == '/')) ++q;
            const char* b = q; while (q < ae_ && *q != '=' && *q > ' ') { if (*q == ':') b = q + 1; ++q; }
            int l = (int)(q - b);
            while (q < ae_ && *q <= ' ') ++q;
            if (q >= ae_ || *q != '=') { if (q == b) ++q; continue; }
            ++q; while (q < ae_ && *q <= ' ') ++q;
            const char* v = q; const char* ve;
            if (q < ae_ && (*q == '"' || *q == '\'')) { char c = *q++; v = q; while (q < ae_ && *q != c) ++q; ve = q; if (q < ae_) ++q; }
            else { while (q < ae_ && *q > ' ') ++q; ve = q; }
            if (l != wl || strncmp(b, want, (u64)l)) continue;
            int k = 0;
            while (v < ve && k < cap - 4) { u32 c; if (*v == '&') { v += entity(v, ve, c); k += utf8Put(c, out + k); } else out[k++] = *v++; }
            out[k] = 0;
            return true;
        }
        return false;
    }
    // Есть ли среди атрибутов такое значение (в кавычках).
    bool hasValue(const char* v) const {
        u64 l = strlen(v);
        for (const char* q = as_; q + l + 2 <= ae_; ++q) if ((*q == '"' || *q == '\'') && !memcmp(q + 1, v, l) && q[l + 1] == *q) return true;
        return false;
    }
    int attrInt(const char* want, int def) const {
        char v[24]; if (!attr(want, v, sizeof(v))) return def;
        const char* s = v; bool neg = *s == '-'; if (neg) ++s;
        if (*s < '0' || *s > '9') return def;
        int n = 0; while (*s >= '0' && *s <= '9' && n < 100000000) n = n * 10 + (*s++ - '0');
        return neg ? -n : n;
    }
    // Переключатель вида <w:b/> или <w:b w:val="0"/>.
    bool on() const { char v[8]; return !attr("val", v, sizeof(v)) || (strcmp(v, "0") && strcmp(v, "false") && strcmp(v, "none") && strcmp(v, "off")); }

    // Текст куска. put(буквы, сколько).
    template <typename F> void text(F&& put) const {
        const char* q = ts_;
        while (q < te_) {
            const char* b = q; while (q < te_ && (raw_ || *q != '&')) ++q;
            if (q > b) put(b, (u64)(q - b));
            if (q < te_) { u32 c; q += entity(q, te_, c); char u[4]; int l = utf8Put(c, u); put(u, (u64)l); }
        }
    }
    void text(Text& t) const { text([&](const char* s, u64 n) { t.add(s, n); }); }
    // Пропустить всё до закрытия только что открытого тега.
    void skip() {
        char nm[48]; memcpy(nm, name, 48);
        for (int d = 1; d;) { Tok t = next(); if (t == END) return; if (!strcmp(nm, name)) { if (t == OPEN) ++d; else if (t == CLOSE) --d; } }
    }

private:
    const char* p_; const char* e_;
    const char* ts_ = nullptr; const char* te_ = nullptr; const char* as_ = nullptr; const char* ae_ = nullptr;
    bool html_, raw_ = false, closing_ = false;

    bool has(const char* s) const { u64 l = strlen(s); return (u64)(e_ - p_) >= l && !memcmp(p_, s, l); }
    void skipPast(const char* s) { while (p_ < e_ && !has(s)) ++p_; p_ = (u64)(e_ - p_) >= strlen(s) ? p_ + strlen(s) : e_; }
    bool isVoid() const { static const char* const V[] = { "br", "hr", "img", "meta", "link", "input", "col", "wbr", "area", "base", "source" }; for (const char* v : V) if (is(v)) return true; return false; }

    // s указывает на '&'. Возвращает, сколько байт занято.
    static int entity(const char* s, const char* e, u32& c) {
        int l = 1; while (s + l < e && l < 12 && s[l] != ';' && s[l] != '&' && s[l] > ' ') ++l;
        c = '&';
        if (s + l >= e || s[l] != ';') return 1;
        if (s[1] == '#') {
            u32 v = 0; bool hex = l > 2 && (s[2] | 32) == 'x';
            for (int i = hex ? 3 : 2; i < l; ++i) { int d = s[i] >= '0' && s[i] <= '9' ? s[i] - '0' : hex && (s[i] | 32) >= 'a' && (s[i] | 32) <= 'f' ? (s[i] | 32) - 'a' + 10 : -1; if (d < 0) return 1; v = v * (hex ? 16u : 10u) + (u32)d; if (v > 0x10FFFF) v = 0xFFFD; }
            c = v ? v : 0xFFFD;
            return l + 1;
        }
        struct N { const char* n; u32 c; };
        static constexpr N NAMES[] = { { "amp", '&' }, { "lt", '<' }, { "gt", '>' }, { "quot", '"' }, { "apos", '\'' }, { "nbsp", 0xA0 }, { "mdash", 0x2014 }, { "ndash", 0x2013 }, { "laquo", 0xAB }, { "raquo", 0xBB },
            { "hellip", 0x2026 }, { "copy", 0xA9 }, { "reg", 0xAE }, { "trade", 0x2122 }, { "ldquo", 0x201C }, { "rdquo", 0x201D }, { "bdquo", 0x201E }, { "lsquo", 0x2018 }, { "rsquo", 0x2019 }, { "bull", 0x2022 }, { "middot", 0xB7 }, { "times", 0xD7 },
            { "deg", 0xB0 }, { "sect", 0xA7 }, { "shy", 0xAD }, { "euro", 0x20AC }, { "plusmn", 0xB1 }, { "rarr", 0x2192 }, { "larr", 0x2190 }, { "eacute", 0xE9 }, { "egrave", 0xE8 }, { "agrave", 0xE0 }, { "ouml", 0xF6 }, { "uuml", 0xFC }, { "auml", 0xE4 }, { "szlig", 0xDF } };
        for (const N& n : NAMES) if ((int)strlen(n.n) == l - 1 && !strncmp(n.n, s + 1, (u64)l - 1)) { c = n.c; return l + 1; }
        return 1;
    }
};
}
