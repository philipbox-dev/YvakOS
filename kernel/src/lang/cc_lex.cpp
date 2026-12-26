// ЫвакОС - ЫвакCC: лексемы, #define, арена (см. cc_impl.hpp).
#include "cc_impl.hpp"
#include "../mem/heap.hpp"
#include "../lib/string.h"

namespace yvak::cc {
constexpr u64 CHUNK = 64 * 1024;

void* Arena::alloc(u64 n) {
    n = (n + 15) & ~15ull;
    if (!head || head->used + n > head->cap) {
        u64 cap = n > CHUNK ? n : CHUNK;
        Chunk* c = static_cast<Chunk*>(heap::kmalloc(sizeof(Chunk) + cap));
        if (!c) { failed = true; return nullptr; }
        c->next = head; c->used = 0; c->cap = cap;
        head = c;
    }
    u8* p = reinterpret_cast<u8*>(head + 1) + head->used;
    head->used += n;
    memset(p, 0, n);
    return p;
}

char* Arena::dup(const char* s, int n) {
    char* d = static_cast<char*>(alloc((u64)n + 1));
    if (d) { memcpy(d, s, (u64)n); d[n] = 0; }
    return d;
}

void Arena::release() {
    while (head) { Chunk* n = head->next; heap::kfree(head); head = n; }
}

void Bytes::push(u8 x) {
    if (len >= cap) {
        u32 nc = cap ? cap * 2 : 1024;
        u8* nd = static_cast<u8*>(heap::kmalloc(nc));
        if (!nd) { failed = true; return; }
        if (d) { memcpy(nd, d, len); heap::kfree(d); }
        d = nd; cap = nc;
    }
    d[len++] = x;
}

void Bytes::release() { if (d) heap::kfree(d); d = nullptr; len = cap = 0; }

namespace {
constexpr int MAX_MACROS = 512, MAX_DEPTH = 16;

bool isDigit(char c) { return c >= '0' && c <= '9'; }
bool isAlpha(char c) { return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '_' || (u8)c >= 0x80; }
bool isAlnum(char c) { return isAlpha(c) || isDigit(c); }
int hexVal(char c) { return isDigit(c) ? c - '0' : (c >= 'a' && c <= 'f') ? c - 'a' + 10 : (c >= 'A' && c <= 'F') ? c - 'A' + 10 : -1; }

struct Macro { const char* name; int len; const char* body; const char* end; bool busy; };

// Живёт в арене (там уже нули), поэтому без конструктора: 20 КБ на стеке потока IDE
// не хочется.
struct Lexer {
    Arena* a;
    Token* out; int n, cap;
    Macro mac[MAX_MACROS]; int nmac;
    char* err; int errCap;
    bool failed;

    void fail(int line, bool lib, const char* msg) {
        if (failed) return;
        failed = true;
        if (!err || errCap <= 0) return;
        int k = 0;
        auto put = [&](const char* s) { while (*s && k < errCap - 1) err[k++] = *s++; };
        char num[12]; int q = 0, v = line; do { num[q++] = (char)('0' + v % 10); v /= 10; } while (v);
        put(lib ? "библиотека, строка " : "строка ");
        while (q && k < errCap - 1) err[k++] = num[--q];
        put(": "); put(msg);
        err[k] = 0;
    }

    Token* add(int k, const char* s, int len, int line, bool lib) {
        if (n + 1 >= cap) {
            int nc = cap ? cap * 2 : 4096;
            Token* nt = static_cast<Token*>(a->alloc(sizeof(Token) * (u64)nc));
            if (!nt) { failed = true; return nullptr; }
            if (out) memcpy(nt, out, sizeof(Token) * (u64)n);
            out = nt; cap = nc;
        }
        Token& t = out[n++];
        t = Token();
        t.k = k; t.s = s; t.len = len; t.line = line; t.lib = lib;
        return &t;
    }

    Macro* findMacro(const char* s, int len) {
        for (int i = nmac - 1; i >= 0; --i)
            if (mac[i].len == len && !memcmp(mac[i].name, s, (u64)len)) return &mac[i];
        return nullptr;
    }

    // Строка #-директивы. Понимаю #define без параметров и #undef, остальное пропускаю:
    // заголовки уже вшиты в библиотеку, #include ей не нужен.
    const char* directive(const char* p, const char* end, int line, bool lib) {
        while (p < end && (*p == ' ' || *p == '\t')) ++p;
        const char* w = p; while (p < end && isAlnum(*p)) ++p;
        int wl = (int)(p - w);
        const char* eol = p;
        while (eol < end && *eol != '\n') { if (*eol == '\\' && eol + 1 < end && eol[1] == '\n') ++eol; ++eol; }
        if ((wl == 6 && !memcmp(w, "define", 6)) || (wl == 5 && !memcmp(w, "undef", 5))) {
            while (p < eol && (*p == ' ' || *p == '\t')) ++p;
            const char* nm = p; while (p < eol && isAlnum(*p)) ++p;
            int nl = (int)(p - nm);
            if (!nl) { fail(line, lib, "после #define нужно имя"); return eol; }
            if (p < eol && *p == '(') { fail(line, lib, "макросы с параметрами пока не поддерживаются, напишите функцию"); return eol; }
            if (wl == 5) { Macro* m = findMacro(nm, nl); if (m) m->len = 0; return eol; }
            if (nmac >= MAX_MACROS) { fail(line, lib, "слишком много #define"); return eol; }
            mac[nmac++] = { nm, nl, p, eol, false };
        }
        return eol;
    }

    i64 escape(const char*& p, const char* end) {
        char c = *p++;
        switch (c) {
            case 'n': return '\n'; case 't': return '\t'; case 'r': return '\r'; case '0': {
                i64 v = 0; int k = 0;
                --p;
                while (k < 3 && p < end && *p >= '0' && *p <= '7') { v = v * 8 + (*p++ - '0'); ++k; }
                return v;
            }
            case 'e': return 27; case 'a': return 7; case 'b': return 8; case 'f': return 12; case 'v': return 11;
            case 'x': { i64 v = 0; int h; while (p < end && (h = hexVal(*p)) >= 0) { v = v * 16 + h; ++p; } return v; }
            default: return (u8)c;
        }
    }

    // Символ UTF-8 в литерале 'ы' даёт код Юникода: им же приходят клавиши.
    i64 utf8(const char*& p, const char* end) {
        u8 c = (u8)*p++;
        if (c < 0x80) return c;
        int extra = c >= 0xF0 ? 3 : c >= 0xE0 ? 2 : 1;
        i64 v = c & (0x3F >> extra);
        while (extra-- && p < end) v = v << 6 | ((u8)*p++ & 0x3F);
        return v;
    }

    // Десятичная дробь в биты double без плавающей точки: ядро собрано без SSE. Мантисса
    // копится в 128 битах, степень десяти переводится умножением и делением на 10.
    const char* floating(const char* p, const char* end, Token* t) {
        unsigned __int128 m = 0;
        int e10 = 0, digits = 0;
        auto digit = [&](int d) {
            if (digits < 19) { m = m * 10 + (unsigned)d; if (m) ++digits; }
            else ++e10;
        };
        while (p < end && isDigit(*p)) digit(*p++ - '0');
        if (p < end && *p == '.') {
            ++p;
            while (p < end && isDigit(*p)) { if (digits < 19) { digit(*p - '0'); --e10; } ++p; }
        }
        if (p < end && (*p == 'e' || *p == 'E')) {
            ++p;
            bool neg = false;
            if (p < end && (*p == '+' || *p == '-')) neg = *p++ == '-';
            int x = 0;
            while (p < end && isDigit(*p)) { if (x < 10000) x = x * 10 + (*p - '0'); ++p; }
            e10 += neg ? -x : x;
        }
        while (p < end && (*p == 'f' || *p == 'F' || *p == 'l' || *p == 'L')) ++p;
        t->flt = true;
        t->val = (i64)doubleBits(m, e10);
        return p;
    }

    static u64 doubleBits(unsigned __int128 m, int e10) {
        if (!m) return 0;
        const unsigned __int128 TOP = (unsigned __int128)1 << 120;
        int e2 = 0;
        for (; e10 > 0; --e10) { m *= 10; while (m >= TOP) { m >>= 1; ++e2; } }
        for (; e10 < 0; ++e10) { while (m < TOP) { m <<= 1; --e2; } m /= 10; }
        int msb = 127;
        while (!((m >> msb) & 1)) --msb;
        // 53 значащих бита с округлением к ближайшему.
        u64 mant;
        if (msb > 52) {
            int sh = msb - 52;
            unsigned __int128 half = (unsigned __int128)1 << (sh - 1);
            mant = (u64)((m + half) >> sh);
            if (mant >> 53) { mant >>= 1; ++msb; }
        } else mant = (u64)(m << (52 - msb));
        int exp = e2 + msb + 1023;
        if (exp >= 2047) return 0x7FF0000000000000ull;
        if (exp <= 0) return 0;
        return ((u64)exp << 52) | (mant & ((1ull << 52) - 1));
    }

    const char* number(const char* p, const char* end, Token* t) {
        u64 v = 0;
        if (!(p[0] == '0' && p + 1 < end && (p[1] == 'x' || p[1] == 'X' || p[1] == 'b' || p[1] == 'B'))) {
            const char* q = p;
            while (q < end && isDigit(*q)) ++q;
            if (q < end && (*q == '.' || *q == 'e' || *q == 'E')) return floating(p, end, t);
        }
        if (p[0] == '0' && p + 1 < end && (p[1] == 'x' || p[1] == 'X')) {
            p += 2; int h; while (p < end && (h = hexVal(*p)) >= 0) { v = v * 16 + (u64)h; ++p; }
        } else if (p[0] == '0' && p + 1 < end && (p[1] == 'b' || p[1] == 'B')) {
            p += 2; while (p < end && (*p == '0' || *p == '1')) v = v * 2 + (u64)(*p++ - '0');
        } else if (p[0] == '0') {
            while (p < end && *p >= '0' && *p <= '7') v = v * 8 + (u64)(*p++ - '0');
        } else {
            while (p < end && isDigit(*p)) v = v * 10 + (u64)(*p++ - '0');
        }
        for (;;) {
            if (p < end && (*p == 'u' || *p == 'U')) { t->uns = true; ++p; }
            else if (p < end && (*p == 'l' || *p == 'L')) { t->lng = true; ++p; }
            else break;
        }
        if (v > 0x7FFFFFFF) t->lng = true;
        t->val = (i64)v;
        return p;
    }

    const char* string(const char* p, const char* end, Token* t, int line, bool lib) {
        char* buf = static_cast<char*>(a->alloc((u64)(end - p) + 1));
        if (!buf) return end;
        int k = 0;
        while (p < end && *p != '"') {
            if (*p == '\n') { fail(line, lib, "строка не закрыта кавычкой"); return p; }
            if (*p == '\\' && p + 1 < end) { ++p; buf[k++] = (char)escape(p, end); }
            else buf[k++] = *p++;
        }
        if (p >= end) { fail(line, lib, "строка не закрыта кавычкой"); return p; }
        buf[k] = 0;
        t->str = buf; t->slen = k;
        return p + 1;
    }

    int punct(const char* p, const char* end) {
        static const struct { const char* s; int k; } P[] = {
            { "...", TK_ELLIPSIS }, { "<<=", TK_SHLA }, { ">>=", TK_SHRA },
            { "==", TK_EQ }, { "!=", TK_NE }, { "<=", TK_LE }, { ">=", TK_GE }, { "&&", TK_ANDAND }, { "||", TK_OROR },
            { "<<", TK_SHL }, { ">>", TK_SHR }, { "++", TK_INC }, { "--", TK_DEC }, { "->", TK_ARROW },
            { "+=", TK_ADDA }, { "-=", TK_SUBA }, { "*=", TK_MULA }, { "/=", TK_DIVA }, { "%=", TK_MODA },
            { "&=", TK_ANDA }, { "|=", TK_ORA }, { "^=", TK_XORA },
        };
        for (auto& q : P) {
            int l = (int)strlen(q.s);
            if (end - p >= l && !memcmp(p, q.s, (u64)l)) return q.k;
        }
        return 0;
    }

    void lex(const char* p, const char* end, int line, bool lib, int depth) {
        bool bol = true;
        while (p < end && !failed) {
            char c = *p;
            if (c == '\n') { ++line; ++p; bol = true; continue; }
            if (c == ' ' || c == '\t' || c == '\r' || c == '\f') { ++p; continue; }
            if (c == '\\' && p + 1 < end && p[1] == '\n') { p += 2; ++line; continue; }
            if (c == '/' && p + 1 < end && p[1] == '/') { while (p < end && *p != '\n') ++p; continue; }
            if (c == '/' && p + 1 < end && p[1] == '*') {
                p += 2;
                while (p + 1 < end && !(p[0] == '*' && p[1] == '/')) { if (*p == '\n') ++line; ++p; }
                if (p + 1 >= end) { fail(line, lib, "комментарий /* не закрыт"); return; }
                p += 2; continue;
            }
            if (c == '#' && bol && depth == 0) {
                const char* e = directive(p + 1, end, line, lib);
                for (const char* q = p; q < e; ++q) if (*q == '\n') ++line;
                p = e; continue;
            }
            bol = false;
            const char* s = p;
            if (isDigit(c)) { Token* t = add(TK_NUM, s, 0, line, lib); if (!t) return; p = number(p, end, t); t->len = (int)(p - s); continue; }
            if (isAlpha(c)) {
                while (p < end && isAlnum(*p)) ++p;
                int l = (int)(p - s);
                Macro* m = findMacro(s, l);
                if (m && !m->busy && depth < MAX_DEPTH) {
                    m->busy = true;
                    lex(m->body, m->end, line, lib, depth + 1);
                    m->busy = false;
                    continue;
                }
                add(TK_ID, s, l, line, lib);
                continue;
            }
            if (c == '"') { Token* t = add(TK_STR, s, 0, line, lib); if (!t) return; p = string(p + 1, end, t, line, lib); continue; }
            if (c == '\'') {
                ++p;
                Token* t = add(TK_NUM, s, 0, line, lib); if (!t) return;
                t->val = (p < end && *p == '\\') ? (++p, escape(p, end)) : utf8(p, end);
                if (p >= end || *p != '\'') { fail(line, lib, "символ не закрыт кавычкой '"); return; }
                ++p; continue;
            }
            int k = punct(p, end);
            if (k) {
                int l = k == TK_ELLIPSIS || k == TK_SHLA || k == TK_SHRA ? 3 : 2;
                add(k, s, l, line, lib); p += l; continue;
            }
            if (strchrOk(c)) { add((u8)c, s, 1, line, lib); ++p; continue; }
            fail(line, lib, "непонятный символ в программе");
            return;
        }
    }

    static bool strchrOk(char c) {
        const char* ok = "+-*/%=<>!&|^~?:;,.()[]{}";
        for (; *ok; ++ok) if (*ok == c) return true;
        return false;
    }
};
}

bool tokenize(Arena& a, const char* lib, const char* src, Token*& out, int& n, char* err, int errCap) {
    Lexer* lx = static_cast<Lexer*>(a.alloc(sizeof(Lexer)));
    if (!lx) return false;
    lx->a = &a; lx->err = err; lx->errCap = errCap;
    if (lib) lx->lex(lib, lib + strlen(lib), 1, true, 0);
    if (src) lx->lex(src, src + strlen(src), 1, false, 0);
    int last = lx->n ? lx->out[lx->n - 1].line : 1;
    Token* end = lx->add(TK_EOF, "", 0, last, false);
    if (!end || lx->failed) return false;
    out = lx->out; n = lx->n;
    return true;
}
}
