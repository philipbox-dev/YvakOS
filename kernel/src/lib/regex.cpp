// ЫвакОС - регулярные выражения. См. regex.hpp.

#include "regex.hpp"
#include "../mem/heap.hpp"
#include "string.h"

namespace yvak::rx {
using namespace yvak;

namespace {
int decode(const char* s, int len, int i, u32& cp) {
    u8 c = (u8)s[i];
    if (c < 0x80) { cp = c; return 1; }
    int n = (c >> 5) == 6 ? 2 : (c >> 4) == 14 ? 3 : (c >> 3) == 30 ? 4 : 1;
    if (n == 1 || i + n > len) { cp = c; return 1; }
    cp = c & (0x7Fu >> n);
    for (int k = 1; k < n; ++k) {
        u8 cc = (u8)s[i + k];
        if ((cc & 0xC0) != 0x80) { cp = c; return 1; }
        cp = (cp << 6) | (cc & 0x3F);
    }
    return n;
}

u32 lower(u32 c) {
    if (c >= 'A' && c <= 'Z') return c + 32;
    if (c < 0x80) return c;
    if (c >= 0x410 && c <= 0x42F) return c + 0x20;
    if (c >= 0x400 && c <= 0x40F) return c + 0x50;
    if (c >= 0xC0 && c <= 0xDE && c != 0xD7) return c + 32;
    if (c >= 0x391 && c <= 0x3AB && c != 0x3A2) return c + 32;
    return c;
}
u32 upper(u32 c) {
    if (c >= 'a' && c <= 'z') return c - 32;
    if (c < 0x80) return c;
    if (c >= 0x430 && c <= 0x44F) return c - 0x20;
    if (c >= 0x450 && c <= 0x45F) return c - 0x50;
    if (c >= 0xE0 && c <= 0xFE && c != 0xF7) return c - 32;
    if (c >= 0x3B1 && c <= 0x3CB && c != 0x3C2) return c - 32;
    return c;
}
bool isAlpha(u32 c) {
    if (c < 0x80) return (c | 32) >= 'a' && (c | 32) <= 'z';
    if (c >= 0xC0 && c <= 0x24F) return c != 0xD7 && c != 0xF7;
    return (c >= 0x370 && c <= 0x3FF) || (c >= 0x400 && c <= 0x52F);
}
bool isDigit(u32 c) { return c >= '0' && c <= '9'; }
bool isSpace(u32 c) { return c == ' ' || (c >= 9 && c <= 13) || c == 0xA0; }
bool isWord(u32 c) { return isAlpha(c) || isDigit(c) || c == '_'; }
bool isPunct(u32 c) { return c < 0x80 ? (c > 32 && c < 127 && !isAlpha(c) && !isDigit(c)) : (c == 0xAB || c == 0xBB || (c >= 0x2010 && c <= 0x2027)); }

enum Named : u32 {
    K_ALPHA = 1, K_DIGIT = 2, K_ALNUM = 4, K_UPPER = 8, K_LOWER = 16, K_SPACE = 32, K_PUNCT = 64,
    K_XDIGIT = 128, K_BLANK = 256, K_CNTRL = 512, K_PRINT = 1024, K_GRAPH = 2048, K_WORD = 4096,
};

bool named(u32 mask, u32 c) {
    if ((mask & K_ALPHA) && isAlpha(c)) return true;
    if ((mask & K_DIGIT) && isDigit(c)) return true;
    if ((mask & K_ALNUM) && (isAlpha(c) || isDigit(c))) return true;
    if ((mask & K_UPPER) && isAlpha(c) && lower(c) != c) return true;
    if ((mask & K_LOWER) && isAlpha(c) && upper(c) != c) return true;
    if ((mask & K_SPACE) && isSpace(c)) return true;
    if ((mask & K_PUNCT) && isPunct(c)) return true;
    if ((mask & K_XDIGIT) && (isDigit(c) || ((c | 32) >= 'a' && (c | 32) <= 'f'))) return true;
    if ((mask & K_BLANK) && (c == ' ' || c == '\t')) return true;
    if ((mask & K_CNTRL) && (c < 32 || c == 127)) return true;
    if ((mask & K_PRINT) && c >= 32 && c != 127) return true;
    if ((mask & K_GRAPH) && c > 32 && c != 127 && !isSpace(c)) return true;
    if ((mask & K_WORD) && isWord(c)) return true;
    return false;
}

enum NodeT : u8 { N_EMPTY, N_CHAR, N_ANY, N_SET, N_BOL, N_EOL, N_WB, N_NWB, N_WS, N_WE, N_GROUP, N_CAT, N_ALT, N_REP, N_BREF };
struct Node { u8 t; int a, b; int min, max; u32 c; };

struct Range { u32 lo, hi; };
struct Set { u32 named; int r0, nr; bool neg; };

template <typename T>
struct Vec {
    T* d = nullptr; int n = 0, cap = 0;
    bool push(const T& v) {
        if (n == cap) {
            int nc = cap ? cap * 2 : 16;
            T* nd = static_cast<T*>(heap::kmalloc(sizeof(T) * (u64)nc));
            if (!nd) return false;
            for (int i = 0; i < n; ++i) nd[i] = d[i];
            if (d) heap::kfree(d);
            d = nd; cap = nc;
        }
        d[n++] = v;
        return true;
    }
    void release() { if (d) heap::kfree(d); d = nullptr; n = cap = 0; }
};

enum Op : u8 { I_CHAR, I_ANY, I_SET, I_SPLIT, I_JMP, I_SAVE, I_BOL, I_EOL, I_WB, I_NWB, I_WS, I_WE, I_BREF, I_MATCH };
struct Ins { u8 op; i32 x, y; u32 c; };

constexpr int MAX_CODE = 40000;
}

struct Regex {
    Vec<Ins> code;
    Vec<Set> sets;
    Vec<Range> ranges;
    bool icase = false, hasBref = false, anchored = false;
    int ngroups = 0;

    u32* cps = nullptr; int* offs = nullptr; int bufCap = 0;
    u64* memo = nullptr; u64 memoWords = 0;
    i32* stack = nullptr; int stackCap = 0;
};

namespace {
struct Parser {
    const char* s; int len; int i = 0;
    bool ere, icase;
    Vec<Node> nodes;
    Regex* re;
    const char* err = nullptr;
    int depth = 0;

    int node(u8 t, int a = -1, int b = -1, int mn = 0, int mx = 0, u32 c = 0) {
        Node n{ t, a, b, mn, mx, c };
        if (!nodes.push(n)) { err = "мало памяти"; return -1; }
        return nodes.n - 1;
    }
    bool at(char c) const { return i < len && s[i] == c; }
    bool at2(char a, char b) const { return i + 1 < len && s[i] == a && s[i + 1] == b; }
    bool altHere() const { return ere ? at('|') : at2('\\', '|'); }
    bool closeHere() const { return ere ? at(')') : at2('\\', ')'); }
    bool openHere() const { return ere ? at('(') : at2('\\', '('); }

    int setNode(u32 namedMask, bool neg) {
        Set st{ namedMask, re->ranges.n, 0, neg };
        if (!re->sets.push(st)) { err = "мало памяти"; return -1; }
        return node(N_SET, -1, -1, 0, 0, (u32)(re->sets.n - 1));
    }

    int parseAlt() {
        int l = parseCat();
        while (!err && altHere()) {
            i += ere ? 1 : 2;
            int r = parseCat();
            l = node(N_ALT, l, r);
        }
        return l;
    }

    int parseCat() {
        int cur = -1;
        bool first = true;
        while (!err && i < len && !altHere() && !(depth > 0 && closeHere())) {
            if (!ere && closeHere()) { err = "лишняя \\)"; return -1; }
            int a = parseRepeat(first);
            if (err) return -1;
            cur = first ? a : node(N_CAT, cur, a);
            first = false;
        }
        return first ? node(N_EMPTY) : cur;
    }

    bool interval(int& mn, int& mx) {
        int j = i + (ere ? 1 : 2);
        auto num = [&](int& v) { bool any = false; v = 0; while (j < len && s[j] >= '0' && s[j] <= '9') { v = v * 10 + (s[j++] - '0'); if (v > 1000) v = 1001; any = true; } return any; };
        int a = 0, b = 0;
        bool ha = num(a);
        bool comma = j < len && s[j] == ',';
        if (comma) ++j;
        bool hb = comma && num(b);
        bool closeOk = ere ? (j < len && s[j] == '}') : (j + 1 < len && s[j] == '\\' && s[j + 1] == '}');
        if (!closeOk || (!ha && !hb && !comma) || (!ha && !comma)) {
            if (!ere) err = "неверный интервал \\{ \\}";
            return false;
        }
        mn = ha ? a : 0;
        mx = comma ? (hb ? b : -1) : mn;
        if (mn > 1000 || mx > 1000 || (mx >= 0 && mx < mn)) { err = "неверный интервал"; return false; }
        i = j + (ere ? 1 : 2);
        return true;
    }

    int parseRepeat(bool atStart) {
        int a = parseAtom(atStart);
        if (err) return -1;
        for (;;) {
            int mn, mx;
            if (at('*')) { ++i; mn = 0; mx = -1; }
            else if (ere && at('+')) { ++i; mn = 1; mx = -1; }
            else if (ere && at('?')) { ++i; mn = 0; mx = 1; }
            else if (!ere && at2('\\', '+')) { i += 2; mn = 1; mx = -1; }
            else if (!ere && at2('\\', '?')) { i += 2; mn = 0; mx = 1; }
            else if ((ere && at('{')) || (!ere && at2('\\', '{'))) {
                if (!interval(mn, mx)) { if (err) return -1; break; }
            } else break;
            a = node(N_REP, a, -1, mn, mx);
        }
        return a;
    }

    int parseBracket() {
        ++i;
        bool neg = false;
        if (at('^')) { neg = true; ++i; }
        int sn = setNode(0, neg);
        if (sn < 0) return -1;
        Set& st = re->sets.d[re->sets.n - 1];
        bool first = true;
        while (i < len && (first || s[i] != ']')) {
            first = false;
            if (at2('[', ':')) {
                static const struct { const char* n; u32 m; } K[] = {
                    { "alpha", K_ALPHA }, { "digit", K_DIGIT }, { "alnum", K_ALNUM }, { "upper", K_UPPER }, { "lower", K_LOWER },
                    { "space", K_SPACE }, { "punct", K_PUNCT }, { "xdigit", K_XDIGIT }, { "blank", K_BLANK }, { "cntrl", K_CNTRL },
                    { "print", K_PRINT }, { "graph", K_GRAPH }, { "word", K_WORD },
                };
                int j = i + 2, k = j;
                while (k + 1 < len && !(s[k] == ':' && s[k + 1] == ']')) ++k;
                if (k + 1 >= len) { err = "незакрытый [: :]"; return -1; }
                bool found = false;
                for (auto& e : K) {
                    int l = (int)strlen(e.n);
                    if (l == k - j && !strncmp(s + j, e.n, (u64)l)) { re->sets.d[re->sets.n - 1].named |= e.m; found = true; }
                }
                if (!found) { err = "неизвестный класс [: :]"; return -1; }
                i = k + 2;
                continue;
            }
            u32 lo;
            if (at2('[', '.') || at2('[', '=')) {
                char kind = s[i + 1];
                i += 2;
                i += decode(s, len, i, lo);
                if (!(i + 1 < len && s[i] == kind && s[i + 1] == ']')) { err = "неверный [. .]"; return -1; }
                i += 2;
            } else i += decode(s, len, i, lo);
            u32 hi = lo;
            if (i + 1 < len && s[i] == '-' && s[i + 1] != ']') {
                ++i;
                i += decode(s, len, i, hi);
                if (hi < lo) { err = "неверный диапазон"; return -1; }
            }
            Range r{ lo, hi };
            if (!re->ranges.push(r)) { err = "мало памяти"; return -1; }
            re->sets.d[re->sets.n - 1].nr++;
        }
        (void)st;
        if (i >= len) { err = "незакрытая ["; return -1; }
        ++i;
        return sn;
    }

    int parseAtom(bool atStart) {
        if (i >= len) return node(N_EMPTY);
        char c = s[i];
        if (openHere()) {
            i += ere ? 1 : 2;
            int idx = ++re->ngroups;
            ++depth;
            int body = parseAlt();
            --depth;
            if (err) return -1;
            if (!closeHere()) { err = ere ? "нет закрывающей )" : "нет закрывающей \\)"; return -1; }
            i += ere ? 1 : 2;
            return node(N_GROUP, body, -1, idx);
        }
        if (c == '.') { ++i; return node(N_ANY); }
        if (c == '[') return parseBracket();
        if (c == '^' && (ere || atStart)) { ++i; return node(N_BOL); }
        if (c == '$') {
            bool endHere = i + 1 >= len || (!ere && (at2Next('\\', ')') || at2Next('\\', '|')));
            if (ere || endHere) { ++i; return node(N_EOL); }
        }

        if (atStart && !ere && c == '*') { ++i; return node(N_CHAR, -1, -1, 0, 0, '*'); }
        if (atStart && ere && (c == '*' || c == '+' || c == '?' || (c == '{' && i + 1 < len && s[i + 1] >= '0' && s[i + 1] <= '9'))) {
            if (c == '{') {
                int mn, mx, save = i;
                if (!interval(mn, mx)) { i = save; ++i; return node(N_CHAR, -1, -1, 0, 0, '{'); }
            } else ++i;
            if (i >= len || altHere() || (depth > 0 && closeHere())) return node(N_EMPTY);
            return parseAtom(true);
        }
        if (c == '\\' && i + 1 < len) {
            char e = s[i + 1];
            if (e >= '1' && e <= '9') {
                int n = e - '0';
                if (n > re->ngroups) { err = "ссылка на несуществующую группу"; return -1; }
                i += 2; re->hasBref = true;
                return node(N_BREF, -1, -1, n);
            }
            i += 2;
            switch (e) {
                case 'w': return setNode(K_WORD, false);
                case 'W': return setNode(K_WORD, true);
                case 's': return setNode(K_SPACE, false);
                case 'S': return setNode(K_SPACE, true);
                case 'd': return setNode(K_DIGIT, false);
                case 'D': return setNode(K_DIGIT, true);
                case 'b': return node(N_WB);
                case 'B': return node(N_NWB);
                case '<': return node(N_WS);
                case '>': return node(N_WE);
                case 'n': return node(N_CHAR, -1, -1, 0, 0, '\n');
                case 't': return node(N_CHAR, -1, -1, 0, 0, '\t');
                default: break;
            }
            u32 cp; i -= 1; i += decode(s, len, i, cp);
            return node(N_CHAR, -1, -1, 0, 0, fold(cp));
        }
        if (c == '\\') { err = "в конце шаблона одинокий \\"; return -1; }
        u32 cp;
        i += decode(s, len, i, cp);
        return node(N_CHAR, -1, -1, 0, 0, fold(cp));
    }
    bool at2Next(char a, char b) const { return i + 2 < len && s[i + 1] == a && s[i + 2] == b; }
    u32 fold(u32 c) const { return icase ? lower(c) : c; }
};

struct Gen {
    Regex* re;
    const Node* nd;
    const char* err = nullptr;
    int emit(u8 op, i32 x = 0, i32 y = 0, u32 c = 0) {
        if (re->code.n >= MAX_CODE) { err = "слишком сложное выражение"; return 0; }
        Ins in{ op, x, y, c };
        if (!re->code.push(in)) { err = "мало памяти"; return 0; }
        return re->code.n - 1;
    }
    int here() const { return re->code.n; }
    void gen(int n) {
        if (err || n < 0) return;
        const Node& x = nd[n];
        switch (x.t) {
            case N_EMPTY: break;
            case N_CHAR: emit(I_CHAR, 0, 0, x.c); break;
            case N_ANY: emit(I_ANY); break;
            case N_SET: emit(I_SET, (i32)x.c); break;
            case N_BOL: emit(I_BOL); break;
            case N_EOL: emit(I_EOL); break;
            case N_WB: emit(I_WB); break;
            case N_NWB: emit(I_NWB); break;
            case N_WS: emit(I_WS); break;
            case N_WE: emit(I_WE); break;
            case N_BREF: emit(I_BREF, x.min); break;
            case N_GROUP:
                if (x.min <= 9) { emit(I_SAVE, 2 * x.min); gen(x.a); emit(I_SAVE, 2 * x.min + 1); }
                else gen(x.a);
                break;
            case N_CAT: {
                int cnt = 0, cur = n;
                while (nd[cur].t == N_CAT) { ++cnt; cur = nd[cur].a; }
                int* right = static_cast<int*>(heap::kmalloc(sizeof(int) * (u64)cnt));
                if (!right) { err = "мало памяти"; return; }
                int k = cnt;
                for (int c = n; nd[c].t == N_CAT; c = nd[c].a) right[--k] = nd[c].b;
                gen(cur);
                for (int j = 0; j < cnt && !err; ++j) gen(right[j]);
                heap::kfree(right);
                break;
            }
            case N_ALT: {
                int sp = emit(I_SPLIT);
                re->code.d[sp].x = here();
                gen(x.a);
                int j = emit(I_JMP);
                if (err) return;
                re->code.d[sp].y = here();
                gen(x.b);
                if (err) return;
                re->code.d[j].x = here();
                break;
            }
            case N_REP: {
                for (int k = 0; k < x.min && !err; ++k) gen(x.a);
                if (x.max < 0) {
                    int l = here();
                    int sp = emit(I_SPLIT);
                    if (err) return;
                    re->code.d[sp].x = here();
                    gen(x.a);
                    emit(I_JMP, l);
                    if (err) return;
                    re->code.d[sp].y = here();
                } else {
                    int opt = x.max - x.min, prev = -1;
                    for (int k = 0; k < opt && !err; ++k) {
                        int sp = emit(I_SPLIT);
                        if (err) return;
                        re->code.d[sp].x = here();
                        re->code.d[sp].y = prev;
                        prev = sp;
                        gen(x.a);
                    }
                    if (err) return;
                    while (prev >= 0) { int nx = re->code.d[prev].y; re->code.d[prev].y = here(); prev = nx; }
                }
                break;
            }
        }
    }
};

void setErr(char* out, int cap, const char* msg) {
    if (!out || cap <= 0) return;
    int k = 0;
    for (; msg[k] && k < cap - 1; ++k) out[k] = msg[k];
    out[k] = 0;
}

bool setHas(const Regex* re, int si, u32 c) {
    const Set& st = re->sets.d[si];
    auto test = [&](u32 ch) {
        if (st.named && named(st.named, ch)) return true;
        for (int k = 0; k < st.nr; ++k) {
            const Range& r = re->ranges.d[st.r0 + k];
            if (ch >= r.lo && ch <= r.hi) return true;

            if (ch == 0x451 && r.lo <= 0x435 && r.hi >= 0x436) return true;
            if (ch == 0x401 && r.lo <= 0x415 && r.hi >= 0x416) return true;
        }
        return false;
    };
    bool hit = test(c);
    if (!hit && re->icase) { u32 l = lower(c), u = upper(c); hit = (l != c && test(l)) || (u != c && test(u)); }
    return hit != st.neg;
}
}

Regex* compile(const char* pattern, u32 flags, char* err, int errCap) {
    Regex* re = static_cast<Regex*>(heap::kmalloc(sizeof(Regex)));
    if (!re) { setErr(err, errCap, "мало памяти"); return nullptr; }
    memset(re, 0, sizeof(Regex));
    re->icase = flags & RX_ICASE;
    Parser p{ pattern, (int)strlen(pattern) };
    p.ere = flags & RX_EXTENDED;
    p.icase = re->icase;
    p.re = re;
    int root;
    if (flags & RX_LITERAL) {
        root = -1;
        for (int i = 0; i < p.len;) {
            u32 cp; i += decode(p.s, p.len, i, cp);
            int c = p.node(N_CHAR, -1, -1, 0, 0, p.fold(cp));
            root = root < 0 ? c : p.node(N_CAT, root, c);
        }
        if (root < 0) root = p.node(N_EMPTY);
    } else {
        root = p.parseAlt();
        if (!p.err && p.i < p.len) p.err = p.ere ? "лишняя )" : "лишняя \\)";
    }
    if (p.err) { setErr(err, errCap, p.err); p.nodes.release(); destroy(re); return nullptr; }
    Gen g{ re, p.nodes.d };
    g.emit(I_SAVE, 0);
    if (flags & RX_WHOLE) g.emit(I_BOL);
    g.gen(root);
    if (flags & RX_WHOLE) g.emit(I_EOL);
    g.emit(I_SAVE, 1);
    g.emit(I_MATCH);
    p.nodes.release();
    if (g.err) { setErr(err, errCap, g.err); destroy(re); return nullptr; }
    re->anchored = re->code.n > 1 && re->code.d[1].op == I_BOL;
    return re;
}

void destroy(Regex* r) {
    if (!r) return;
    r->code.release(); r->sets.release(); r->ranges.release();
    if (r->cps) heap::kfree(r->cps);
    if (r->offs) heap::kfree(r->offs);
    if (r->memo) heap::kfree(r->memo);
    if (r->stack) heap::kfree(r->stack);
    heap::kfree(r);
}

int groups(const Regex* r) { return r ? r->ngroups : 0; }

bool search(Regex* re, const char* s, int len, int from, int* caps) {
    if (!re) return false;

    if (len + 1 > re->bufCap) {
        int nc = len + 1 > 256 ? len + 1 : 256;
        if (re->cps) heap::kfree(re->cps);
        if (re->offs) heap::kfree(re->offs);
        re->cps = static_cast<u32*>(heap::kmalloc(sizeof(u32) * (u64)nc));
        re->offs = static_cast<int*>(heap::kmalloc(sizeof(int) * (u64)(nc + 1)));
        re->bufCap = re->cps && re->offs ? nc : 0;
        if (!re->bufCap) return false;
    }
    int n = 0;
    for (int i = 0; i < len;) { u32 cp; re->offs[n] = i; i += decode(s, len, i, cp); re->cps[n++] = cp; }
    re->offs[n] = len;
    const u32* cps = re->cps;
    int start = 0;
    while (start < n && re->offs[start] < from) ++start;
    if (from > len) return false;

    const int ni = re->code.n;
    const Ins* code = re->code.d;

    bool useMemo = !re->hasBref;
    if (useMemo) {
        u64 bits = (u64)ni * (u64)(n + 1);
        u64 words = (bits + 63) / 64;
        if (words > (64ull << 20) / 8) useMemo = false;
        else {
            if (words > re->memoWords) {
                if (re->memo) heap::kfree(re->memo);
                re->memo = static_cast<u64*>(heap::kmalloc(words * 8));
                re->memoWords = re->memo ? words : 0;
                if (!re->memo) useMemo = false;
            }
            if (useMemo) memset(re->memo, 0, words * 8);
        }
    }
    auto wordAt = [&](int k) { return k >= 0 && k < n && isWord(cps[k]); };
    auto fold = [&](u32 c) { return re->icase ? lower(c) : c; };
    u64 steps = 0;
    const u64 LIMIT = 5000000;

    int cap[20];
    int top = 0;
    auto push = [&](i32 a, i32 b) -> bool {
        if (top + 2 > re->stackCap) {
            int nc = re->stackCap ? re->stackCap * 2 : 1024;
            i32* ns = static_cast<i32*>(heap::kmalloc(sizeof(i32) * (u64)nc));
            if (!ns) return false;
            for (int k = 0; k < top; ++k) ns[k] = re->stack[k];
            if (re->stack) heap::kfree(re->stack);
            re->stack = ns; re->stackCap = nc;
        }
        re->stack[top++] = a; re->stack[top++] = b;
        return true;
    };

    for (int st = start; st <= n; ++st) {
        if (re->anchored && st > 0) break;
        for (int k = 0; k < 20; ++k) cap[k] = -1;
        top = 0;
        if (!push(0, st)) return false;
        while (top) {
            i32 sp = re->stack[--top];
            i32 pc = re->stack[--top];
            if (pc < 0) { cap[-pc - 1] = sp; continue; }
            for (;;) {
                if (useMemo) {
                    u64 bit = (u64)pc * (u64)(n + 1) + (u64)sp;
                    u64& w = re->memo[bit >> 6];
                    u64 m = 1ull << (bit & 63);
                    if (w & m) break;
                    w |= m;
                } else if (++steps > LIMIT) return false;
                const Ins& in = code[pc];
                bool ok = true;
                switch (in.op) {
                    case I_CHAR: ok = sp < n && fold(cps[sp]) == in.c; if (ok) { ++sp; ++pc; } break;
                    case I_ANY: ok = sp < n && cps[sp] != '\n'; if (ok) { ++sp; ++pc; } break;
                    case I_SET: ok = sp < n && setHas(re, in.x, cps[sp]); if (ok) { ++sp; ++pc; } break;
                    case I_SPLIT: if (!push(in.y, sp)) return false; pc = in.x; break;
                    case I_JMP: pc = in.x; break;
                    case I_SAVE: if (!push(-in.x - 1, cap[in.x])) return false; cap[in.x] = sp; ++pc; break;
                    case I_BOL: ok = sp == 0; ++pc; break;
                    case I_EOL: ok = sp == n; ++pc; break;
                    case I_WB: ok = wordAt(sp - 1) != wordAt(sp); ++pc; break;
                    case I_NWB: ok = wordAt(sp - 1) == wordAt(sp); ++pc; break;
                    case I_WS: ok = !wordAt(sp - 1) && wordAt(sp); ++pc; break;
                    case I_WE: ok = wordAt(sp - 1) && !wordAt(sp); ++pc; break;
                    case I_BREF: {
                        int a = cap[2 * in.x], b = cap[2 * in.x + 1];
                        if (a < 0 || b < 0) { ok = false; break; }
                        int l = b - a;
                        ok = sp + l <= n;
                        for (int k = 0; ok && k < l; ++k) ok = fold(cps[a + k]) == fold(cps[sp + k]);
                        if (ok) { sp += l; ++pc; }
                        break;
                    }
                    case I_MATCH:
                        for (int k = 0; k < 20; ++k) caps[k] = cap[k] < 0 ? -1 : re->offs[cap[k]];
                        return true;
                }
                if (!ok) break;
            }
        }
    }
    return false;
}
}
