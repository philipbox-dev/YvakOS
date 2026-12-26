// ЫвакОС - выполнение командной строки: как в sh/bash, только проще.

// Вход для команд, у которых нет своего: текст из <<КОНЕЦ или выход блока.
const char* g_hereIn = nullptr; u64 g_hereInLen = 0;
extern bool g_returnReq; extern int g_loopCtl;

enum TokK : u8 { TK_WORD, TK_PIPE, TK_OR, TK_AND, TK_SEMI, TK_IN, TK_OUT, TK_APP, TK_ERR, TK_ERRAPP, TK_ERR2OUT, TK_BOTH, TK_BOTHAPP };
struct Tok { u8 k; int w; };

struct Lexed {
    Tok t[192]; int n = 0;
    Str words;
    const char* err = nullptr;
    const char* word(int i) const { return words.c() + t[i].w; }
};

bool copySub(const char* s, int& i, Str& w) {
    w.addc('$'); w.addc('('); i += 2;
    int depth = 1;
    while (s[i] && depth) {
        char c = s[i];
        if (c == '\\' && s[i + 1]) { w.addc(c); w.addc(s[i + 1]); i += 2; continue; }
        if (c == '\'' || c == '"') {
            char q = c; w.addc(c); ++i;
            while (s[i] && s[i] != q) { if (q == '"' && s[i] == '\\' && s[i + 1]) { w.addc(s[i]); ++i; } w.addc(s[i++]); }
            if (!s[i]) return false;
            w.addc(s[i++]);
            continue;
        }
        if (c == '(') ++depth; else if (c == ')') --depth;
        w.addc(c); ++i;
    }
    return depth == 0;
}

bool isOpChar(char c) { return c == '|' || c == '&' || c == ';' || c == '<' || c == '>'; }

bool lex(const char* s, Lexed& L) {
    int i = 0;
    auto push = [&](u8 k, int w = -1) { if (L.n >= 192) { L.err = "слишком длинная строка"; return false; } L.t[L.n++] = { k, w }; return true; };
    while (s[i]) {
        char c = s[i];
        if (c == ' ' || c == '\t' || c == '\r' || c == '\n') { ++i; continue; }
        if (c == '#') break;

        if (c == '2' && s[i + 1] == '>') {
            if (s[i + 2] == '&' && s[i + 3] == '1') { if (!push(TK_ERR2OUT)) return false; i += 4; continue; }
            if (s[i + 2] == '>') { if (!push(TK_ERRAPP)) return false; i += 3; continue; }
            if (!push(TK_ERR)) return false; i += 2; continue;
        }
        if (c == '&' && s[i + 1] == '>') { bool app = s[i + 2] == '>'; if (!push(app ? TK_BOTHAPP : TK_BOTH)) return false; i += app ? 3 : 2; continue; }
        if (c == '|') { bool d = s[i + 1] == '|'; if (!push(d ? TK_OR : TK_PIPE)) return false; i += d ? 2 : 1; continue; }
        if (c == '&' && s[i + 1] == '&') { if (!push(TK_AND)) return false; i += 2; continue; }
        if (c == '&') { L.err = "фоновый запуск (&) не поддерживается"; return false; }
        if (c == ';') { if (!push(TK_SEMI)) return false; ++i; continue; }
        if (c == '<') { if (!push(TK_IN)) return false; ++i; continue; }
        if (c == '>') { bool d = s[i + 1] == '>'; if (!push(d ? TK_APP : TK_OUT)) return false; i += d ? 2 : 1; continue; }

        int w = L.words.n;
        while (s[i]) {
            char ch = s[i];
            if (ch == ' ' || ch == '\t' || ch == '\r' || ch == '\n' || isOpChar(ch)) break;
            if (ch == '\\' && s[i + 1]) { L.words.addc(ch); L.words.addc(s[i + 1]); i += 2; continue; }
            if (ch == '\'') {
                L.words.addc(ch); ++i;
                while (s[i] && s[i] != '\'') L.words.addc(s[i++]);
                if (!s[i]) { L.err = "незакрытая кавычка '"; return false; }
                L.words.addc(s[i++]);
                continue;
            }
            if (ch == '$' && s[i + 1] == '(') { if (!copySub(s, i, L.words)) { L.err = "незакрытая $("; return false; } continue; }
            if (ch == '"') {
                L.words.addc(ch); ++i;
                while (s[i] && s[i] != '"') {
                    if (s[i] == '\\' && s[i + 1]) { L.words.addc(s[i]); L.words.addc(s[i + 1]); i += 2; continue; }
                    if (s[i] == '$' && s[i + 1] == '(') { if (!copySub(s, i, L.words)) { L.err = "незакрытая $("; return false; } continue; }
                    L.words.addc(s[i++]);
                }
                if (!s[i]) { L.err = "незакрытая кавычка \""; return false; }
                L.words.addc(s[i++]);
                continue;
            }
            L.words.addc(ch); ++i;
        }
        L.words.addc(0);
        if (!push(TK_WORD, w)) return false;
    }
    return true;
}

struct Args {
    Str buf; int* off = nullptr; int n = 0, cap = 0;
    bool add(const char* s, int l) {
        if (n >= 65535) return false;
        if (n == cap) {
            int nc = cap ? cap * 2 : 16;
            int* no = static_cast<int*>(heap::kmalloc(sizeof(int) * (u64)nc));
            if (!no) return false;
            for (int k = 0; k < n; ++k) no[k] = off[k];
            if (off) heap::kfree(off);
            off = no; cap = nc;
        }
        off[n++] = buf.n; buf.add(s, l); buf.addc(0);
        return true;
    }
    const char* at(int i) const { return buf.c() + off[i]; }

    char** argv() const {
        char** v = static_cast<char**>(heap::kmalloc(sizeof(char*) * (u64)(n + 1)));
        if (!v) return nullptr;
        for (int k = 0; k < n; ++k) v[k] = const_cast<char*>(at(k));
        v[n] = nullptr;
        return v;
    }
    ~Args() { if (off) heap::kfree(off); }
};

void captureLine(const char* line, Str& out);

void varValue(const char* name, int nl, Str& out) {
    auto is = [&](const char* w) { return (int)strlen(w) == nl && !strncmp(name, w, (u64)nl); };
    if (nl == 1 && name[0] == '?') { char b[12]; int v = g_lastStatus, k = 0; char t[12]; int q = 0; do { t[q++] = (char)('0' + v % 10); v /= 10; } while (v); while (q) b[k++] = t[--q]; b[k] = 0; out.adds(b); return; }
    if (nl == 1 && name[0] == '$') { out.adds("1"); return; }
    if (nl == 1 && name[0] == '#') { char b[4] = { (char)('0' + (g_npos > 1 ? g_npos - 1 : 0)), 0 }; out.adds(b); return; }
    if (nl == 1 && (name[0] == '@' || name[0] == '*')) { for (int i = 1; i < g_npos; ++i) { if (i > 1) out.addc(' '); out.adds(g_pos[i]); } return; }
    if (nl == 1 && name[0] >= '0' && name[0] <= '9') { int k = name[0] - '0'; if (k < g_npos && g_pos[k]) out.adds(g_pos[k]); return; }
    if (Var* v = findVar(name, nl)) { out.adds(v->val); return; }
    if (is("HOME")) { out.adds(g_home); return; }
    if (is("USER") || is("LOGNAME")) { out.adds(g_login); return; }
    if (is("PWD")) { char p[256]; fs::pathOf(g_cwd, p, sizeof(p)); out.adds(p); return; }
    if (is("SHELL")) { out.adds("/bin/ysh"); return; }
    if (is("RANDOM")) { static u32 seed = 12345; seed = seed * 1103515245u + 12345u + (u32)pit::ticks(); char b[12]; int v = (int)((seed >> 8) % 32768), k = 0; char t[12]; int q = 0; do { t[q++] = (char)('0' + v % 10); v /= 10; } while (v); while (q) b[k++] = t[--q]; b[k] = 0; out.adds(b); return; }
}

bool hasGlobChars(const char* s) { for (; *s; ++s) if (*s == '*' || *s == '?' || *s == '[') return true; return false; }

// Шаблон по частям пути: */src/[a-c]*.txt. done - уже разобранное начало с "/" на конце.
void globPart(const char* done, const char* rest, Args& out, int& hits, int depth) {
    while (*rest == '/') ++rest;
    const char* e = rest; while (*e && *e != '/') ++e;
    Str part; part.add(rest, (int)(e - rest));
    bool last = !*e;
    if (!hasGlobChars(part.c())) {
        Str full; full.adds(done); full.add(part.c(), part.n);
        if (last) { if (fs::lookup(full.c(), g_cwd)) { out.add(full.c(), full.n); ++hits; } return; }
        full.addc('/'); globPart(full.c(), e, out, hits, depth + 1);
        return;
    }
    fs::Node* dir = *done ? fs::lookup(done, g_cwd) : g_cwd;
    if (!dir || !dir->isDir || depth > 16) return;
    fs::list(dir);
    NodeList found;
    for (fs::Node* c = dir->firstChild; c; c = c->nextSibling) {
        if (c->name[0] == '.' && part.d[0] != '.') continue;
        if ((last || c->isDir) && globMatch(part.c(), c->name)) found.add(c);
    }
    found.sort([](fs::Node* a, fs::Node* b) { return strcmp(a->name, b->name) < 0; });
    for (int i = 0; i < found.n; ++i) {
        Str full; full.adds(done); full.adds(found.v[i]->name);
        if (last) { out.add(full.c(), full.n); ++hits; } else { full.addc('/'); if (e[1]) globPart(full.c(), e, out, hits, depth + 1); else { out.add(full.c(), full.n); ++hits; } }
    }
}

void globExpand(const char* pat, Args& out) {
    int hits = 0;
    globPart(pat[0] == '/' ? "/" : "", pat, out, hits, 0);
    if (!hits) out.add(pat, (int)strlen(pat));
}

struct Arith {
    const char* s; bool bad = false;
    void ws() { while (*s == ' ' || *s == '\t') ++s; }
    i64 prim() {
        ws();
        if (*s == '(') { ++s; i64 v = lor(); ws(); if (*s == ')') ++s; else bad = true; return v; }
        if (*s == '-') { ++s; return -prim(); }
        if (*s == '+') { ++s; return prim(); }
        if (*s == '!') { ++s; return !prim(); }
        if (*s >= '0' && *s <= '9') { i64 v = 0; while (*s >= '0' && *s <= '9') v = v * 10 + (*s++ - '0'); return v; }
        if (*s == '$') ++s;
        const char* n = s;
        while (*s == '_' || (*s >= 'a' && *s <= 'z') || (*s >= 'A' && *s <= 'Z') || (s > n && *s >= '0' && *s <= '9')) ++s;
        if (s == n) { bad = true; return 0; }
        Str v; varValue(n, (int)(s - n), v);
        int x = 0; parseNum(v.c(), x);
        return x;
    }
    i64 mul() { i64 v = prim(); for (;;) { ws(); char c = *s; if (c != '*' && c != '/' && c != '%') return v; ++s; i64 r = prim(); if ((c == '/' || c == '%') && !r) { bad = true; return 0; } v = c == '*' ? v * r : c == '/' ? v / r : v % r; } }
    i64 add() { i64 v = mul(); for (;;) { ws(); char c = *s; if (c != '+' && c != '-') return v; ++s; i64 r = mul(); v = c == '+' ? v + r : v - r; } }
    i64 cmp() {
        i64 v = add();
        for (;;) {
            ws();
            if (s[0] == '<' && s[1] == '=') { s += 2; v = v <= add(); }
            else if (s[0] == '>' && s[1] == '=') { s += 2; v = v >= add(); }
            else if (s[0] == '=' && s[1] == '=') { s += 2; v = v == add(); }
            else if (s[0] == '!' && s[1] == '=') { s += 2; v = v != add(); }
            else if (s[0] == '<') { ++s; v = v < add(); }
            else if (s[0] == '>') { ++s; v = v > add(); }
            else return v;
        }
    }
    i64 land() { i64 v = cmp(); for (;;) { ws(); if (s[0] == '&' && s[1] == '&') { s += 2; i64 r = cmp(); v = v && r; } else return v; } }
    i64 lor() { i64 v = land(); for (;;) { ws(); if (s[0] == '|' && s[1] == '|') { s += 2; i64 r = land(); v = v || r; } else return v; } }
};
bool arith(const char* e, i64& out) {
    Arith a{ e };
    out = a.lor();
    a.ws();
    return !a.bad && !*a.s;
}

bool expandWord(const char* raw, Args& out, bool splitAndGlob);

// ${имя}, ${#имя}, ${имя:-если пусто}, ${имя:=}, ${имя:+}, ${имя%шаблон}, ${имя#шаблон}
// (удвоенный знак - самое длинное), ${имя/что/чем}, ${имя:откуда:сколько}.
void braceValue(const char* s, int n, Str& out) {
    bool size = n > 1 && s[0] == '#';
    if (size) { ++s; --n; }
    int l = 0;
    if (n && (s[0] == '?' || s[0] == '#' || s[0] == '@' || s[0] == '*' || s[0] == '$')) l = 1;
    else while (l < n && (s[l] == '_' || (s[l] >= 'a' && s[l] <= 'z') || (s[l] >= 'A' && s[l] <= 'Z') || (s[l] >= '0' && s[l] <= '9'))) ++l;
    Str v; varValue(s, l, v);
    if (size) { int k = 0; for (int i = 0; i < v.n; ++i) if (((u8)v.d[i] & 0xC0) != 0x80) ++k; char b[12]; sf(b, sizeof(b), "%d", k); out.adds(b); return; }
    if (l >= n) { out.add(v.c(), v.n); return; }
    auto word = [&](int from, int to, Str& o) { Str w; w.add(s + from, to - from); Args a; expandWord(w.c(), a, false); if (a.n) o.adds(a.at(0)); };
    char op = s[l]; int i = l + 1;
    if (op == ':' && i < n && s[i] != '-' && s[i] != '=' && s[i] != '+' && s[i] != '?') {
        Str a, b; int m = i; while (m < n && s[m] != ':') ++m;
        a.add(s + i, m - i); if (m < n) b.add(s + m + 1, n - m - 1);
        i64 from = 0, cnt = 1 << 30; int cols = 0; for (int k = 0; k < v.n; ++k) if (((u8)v.d[k] & 0xC0) != 0x80) ++cols;
        arith(a.c(), from); if (b.n) arith(b.c(), cnt);
        if (from < 0) from += cols;
        i64 end = cnt < 0 ? cols + cnt : from + cnt; int c = -1;
        for (int k = 0; k < v.n; ++k) { if (((u8)v.d[k] & 0xC0) != 0x80) ++c; if (c >= from && c < end) out.addc(v.d[k]); }
        return;
    }
    if (op == ':') op = s[i++];
    if (op == '-' || op == '=' || op == '?') { if (v.n) { out.add(v.c(), v.n); return; } Str w; word(i, n, w); if (op == '=') setVar(s, l, w.c()); if (op == '?') { prc(term::C_ERROR, w.c()); prc(term::C_ERROR, "\n"); return; } out.add(w.c(), w.n); return; }
    if (op == '+') { if (v.n) word(i, n, out); return; }
    if (op == '%' || op == '#') {
        bool longest = i < n && s[i] == op; if (longest) ++i;
        Str p; word(i, n, p); int cut = -1;
        for (int k = 0; k <= v.n; ++k) {
            int at = (op == '%') == longest ? k : v.n - k;              // %% и #: слева направо, % и ##: справа налево
            bool ok; if (op == '%') ok = globMatch(p.c(), v.c() + at); else { Str h; h.add(v.c(), at); ok = globMatch(p.c(), h.c()); }
            if (ok) { cut = at; break; }
        }
        if (cut < 0) out.add(v.c(), v.n); else if (op == '%') out.add(v.c(), cut); else out.adds(v.c() + cut);
        return;
    }
    if (op == '/') {
        bool all = i < n && s[i] == '/'; if (all) ++i;
        int m = i; while (m < n && s[m] != '/') m += s[m] == '\\' ? 2 : 1;
        if (m > n) m = n;
        Str p, r; word(i, m, p); if (m < n) word(m + 1, n, r);
        bool done = false;
        for (int k = 0; k < v.n;) {
            int len = 0;
            if (p.n && !done) for (int e = v.n; e > k; --e) { Str h; h.add(v.c() + k, e - k); if (globMatch(p.c(), h.c())) { len = e - k; break; } }
            if (len) { out.add(r.c(), r.n); k += len; if (!all) done = true; } else out.addc(v.d[k++]);
        }
        return;
    }
    out.add(v.c(), v.n);
}

bool expandWord(const char* raw, Args& out, bool splitAndGlob = true) {
    Str cur;
    bool haveField = false;
    bool glob = false, noArgs = false;
    auto pushField = [&]() {
        if (glob && splitAndGlob) globExpand(cur.c(), out);
        else out.add(cur.c(), cur.n);
        cur.clear(); haveField = false; glob = false;
    };

    auto unquotedText = [&](const char* t, int l) {
        if (!splitAndGlob) { cur.add(t, l); return; }
        for (int i = 0; i < l; ++i) {
            char c = t[i];
            if (c == ' ' || c == '\t' || c == '\n') { if (cur.n || haveField) pushField(); continue; }
            cur.addc(c);
        }
    };
    int i = 0;
    if (raw[0] == '~' && (raw[1] == '/' || !raw[1])) { cur.adds(g_home); i = 1; haveField = true; }

    auto dollar = [&](int i, bool quoted) -> int {
        const char* s = raw + i + 1;
        Str val;
        int adv = 1;
        if (s[0] == '(' && s[1] == '(') {
            int j = 2, depth = 0;
            while (s[j] && !(depth == 0 && s[j] == ')' && s[j + 1] == ')')) { if (s[j] == '(') ++depth; else if (s[j] == ')') --depth; ++j; }
            Str ex; ex.add(s + 2, j - 2);
            i64 v = 0;
            bool nested = false; for (int k = 0; k < ex.n; ++k) if (ex.d[k] == '$') nested = true;
            if (nested) { Str q; q.addc('"'); q.adds(ex.c()); q.addc('"'); Args a; expandWord(q.c(), a, false); ex.clear(); if (a.n) ex.adds(a.at(0)); }
            if (!arith(ex.c(), v)) { prc(term::C_ERROR, "$(( )): неверное выражение: "); prc(term::C_ERROR, ex.c()); prc(term::C_ERROR, "\n"); }
            char b[24]; int k = 0; u64 u = (u64)(v < 0 ? -v : v); char t[24]; int q = 0; do { t[q++] = (char)('0' + u % 10); u /= 10; } while (u);
            if (v < 0) b[k++] = '-';
            while (q) b[k++] = t[--q];
            b[k] = 0;
            val.adds(b);
            adv = 1 + j + (s[j] ? 2 : 0);
        } else if (*s == '(') {
            int depth = 1, j = 1; char q = 0;
            while (s[j] && depth) {
                if (s[j] == '\\' && s[j + 1]) { j += 2; continue; }
                if (q) { if (s[j] == q) q = 0; ++j; continue; }
                if (s[j] == '\'' || s[j] == '"') { q = s[j++]; continue; }
                if (s[j] == '(') ++depth; else if (s[j] == ')') --depth;
                ++j;
            }
            Str inner; inner.add(s + 1, j - 2);
            captureLine(inner.c(), val);
            while (val.n && val.d[val.n - 1] == '\n') val.d[--val.n] = 0;
            adv = 1 + j;
        } else if (*s == '{') {
            int j = 1, d = 1; while (s[j] && (d += s[j] == '{' ? 1 : s[j] == '}' ? -1 : 0)) ++j;
            braceValue(s + 1, j - 1, val);
            adv = 1 + j + (s[j] ? 1 : 0);
        } else if (*s == '@' && quoted) {
            for (int k = 1; k < g_npos; ++k) { if (k > 1) { out.add(cur.c(), cur.n); cur.clear(); } if (g_pos[k]) cur.adds(g_pos[k]); }
            if (g_npos <= 1 && !cur.n) noArgs = true;
            return i + 2;
        } else if (*s == '?' || *s == '$' || *s == '#' || *s == '@' || *s == '*' || (*s >= '0' && *s <= '9')) {
            varValue(s, 1, val); adv = 2;
        } else {
            int j = 0; while (s[j] == '_' || (s[j] >= 'a' && s[j] <= 'z') || (s[j] >= 'A' && s[j] <= 'Z') || (j && s[j] >= '0' && s[j] <= '9')) ++j;
            if (!j) { cur.addc('$'); return i + 1; }
            varValue(s, j, val); adv = 1 + j;
        }
        if (quoted) cur.add(val.c(), val.n); else unquotedText(val.c(), val.n);
        return i + adv;
    };
    while (raw[i]) {
        char c = raw[i];
        if (c == '\\' && raw[i + 1]) { cur.addc(raw[i + 1]); i += 2; haveField = true; continue; }
        if (c == '\'') {
            ++i; haveField = true;
            while (raw[i] && raw[i] != '\'') cur.addc(raw[i++]);
            if (raw[i]) ++i;
            continue;
        }
        if (c == '"') {
            ++i; haveField = true;
            while (raw[i] && raw[i] != '"') {
                if (raw[i] == '\\' && (raw[i + 1] == '"' || raw[i + 1] == '\\' || raw[i + 1] == '$' || raw[i + 1] == '`')) { cur.addc(raw[i + 1]); i += 2; continue; }
                if (raw[i] == '$') { i = dollar(i, true); continue; }
                cur.addc(raw[i++]);
            }
            if (raw[i]) ++i;
            continue;
        }
        if (c == '$') { i = dollar(i, false); continue; }
        if (c == '*' || c == '?' || c == '[') glob = true;
        cur.addc(c); ++i;
    }
    if (cur.n || (haveField && !noArgs)) pushField();
    return true;
}

Sink g_devNull;
void expandBraces(const char* w, Args& out);
struct Func;
Func* findFunc(const char* name);
int callFunc(const Func& f);

bool writeRedirect(const char* path, const Sink& s, bool append) {
    if (streq(path, "/dev/null")) return true;
    if (!g_root && !g_rootShell && denyPath(path, ">")) return false;
    fs::Node* f = fs::resolve(path, g_cwd);
    if (!f) { fs::Node* parent; const char* name; if (splitPath(path, parent, name)) f = fs::createFile(parent, name); }
    if (!f || f->isDir) { prc(term::C_ERROR, "не могу записать в "); prc(term::C_ERROR, path); prc(term::C_ERROR, "\n"); return false; }
    if (fs::readOnly(f)) { prc(term::C_ERROR, path); prc(term::C_ERROR, ": только для чтения\n"); return false; }
    return fs::write(f, s.d ? s.d : "", s.n, append);
}

int runPrepared() {
    g_status = 0;
    g_errLine = false;
    if (Func* f = g_argc ? findFunc(g_argv[0]) : nullptr) return g_status = callFunc(*f);
    // Сценарии идут в потоке задания, а узлы ФС обходит и рабочий стол: на время быстрой
    // команды дерево запираем. Долгие и те, что запускают другие, запираются внутри себя.
    static const char* const FREE[] = { "xargs", "sh", "source", ".", "sudo", "open", "xdg-open", "start", "edit", "nano" };
    bool lock = g_argc && sched::current() == g_jobTid && !isSlowLine(g_argv[0]);
    if (lock) for (const char* w : FREE) if (streq(w, g_argv[0])) lock = false;
    if (lock) { MutexGuard fsLock_(fs::treeLock()); runCommand(); } else runCommand();
    g_errLine = false;
    return g_status;
}

int runArgv(int argc, const char* const* argv) {
    Args a;
    for (int i = 0; i < argc; ++i) a.add(argv[i], (int)strlen(argv[i]));
    char** saveV = g_argv; int saveC = g_argc;
    char** vv = a.argv();
    if (!vv) return 1;
    g_argv = vv; g_argc = a.n;
    const char* saveIn = g_stdin; u64 saveInLen = g_stdinLen;
    g_stdin = nullptr; g_stdinLen = 0;
    int st = runPrepared();
    g_stdin = saveIn; g_stdinLen = saveInLen;
    g_argv = saveV; g_argc = saveC;
    heap::kfree(vv);
    return st;
}

int runPipeline(Lexed& L, int a, int b) {
    Sink* outerOut = g_out;
    Sink* outerErr = g_err;
    Sink pipeIn;
    bool havePipeIn = false;
    int status = 0;
    int start = a;
    while (start < b) {
        int end = start; while (end < b && L.t[end].k != TK_PIPE) ++end;
        bool last = end >= b;
        Args args;

        struct Redir { u8 k; int arg; } rd[8]; int nrd = 0;
        Args targets;
        bool bad = false;
        int nAssign = 0, firstCmdWord = -1;
        for (int i = start; i < end && !bad; ++i) {
            u8 k = L.t[i].k;
            if (k == TK_WORD) {
                const char* w = L.word(i);

                if (firstCmdWord < 0) {
                    const char* eq = w; while (*eq && *eq != '=') ++eq;
                    if (*eq && validVarName(w, (int)(eq - w))) {
                        Args v; expandWord(eq + 1, v, false);
                        setVar(w, (int)(eq - w), v.n ? v.at(0) : "");
                        ++nAssign;
                        continue;
                    }
                    firstCmdWord = i;
                }
                expandBraces(w, args);
                continue;
            }
            if (k == TK_ERR2OUT) { if (nrd < 8) rd[nrd++] = { k, -1 }; continue; }
            if (i + 1 >= end || L.t[i + 1].k != TK_WORD) { prc(term::C_ERROR, "куда перенаправлять? после > < нужен файл\n"); bad = true; break; }
            Args t; expandWord(L.word(i + 1), t);
            if (t.n != 1) { prc(term::C_ERROR, "неоднозначное перенаправление: "); prc(term::C_ERROR, L.word(i + 1)); prc(term::C_ERROR, "\n"); bad = true; break; }
            if (nrd < 8) { rd[nrd++] = { k, targets.n }; targets.add(t.at(0), (int)strlen(t.at(0))); }
            ++i;
        }
        if (bad) { status = 2; break; }

        Sink* out = last ? outerOut : nullptr;
        Sink* err = outerErr;
        Sink nextPipe, outFile, errFile;
        if (!last) out = &nextPipe;
        const char* outPath = nullptr; bool outApp = false;
        const char* errPath = nullptr; bool errApp = false;
        Str inBuf; bool haveIn = false;
        for (int r = 0; r < nrd && !bad; ++r) {
            const char* path = rd[r].arg >= 0 ? targets.at(rd[r].arg) : nullptr;
            switch (rd[r].k) {
                case TK_OUT: case TK_APP:
                    outPath = path; outApp = rd[r].k == TK_APP;
                    out = streq(path, "/dev/null") ? &g_devNull : &outFile;
                    break;
                case TK_ERR: case TK_ERRAPP:
                    errPath = path; errApp = rd[r].k == TK_ERRAPP;
                    err = streq(path, "/dev/null") ? &g_devNull : &errFile;
                    break;
                case TK_ERR2OUT:
                    err = out;
                    break;
                case TK_BOTH: case TK_BOTHAPP:
                    outPath = path; outApp = rd[r].k == TK_BOTHAPP;
                    out = streq(path, "/dev/null") ? &g_devNull : &outFile;
                    err = out;
                    break;
                case TK_IN: {
                    fs::Node* f = fs::resolve(path, g_cwd);
                    if (!f || f->isDir) { prc(term::C_ERROR, path); prc(term::C_ERROR, ": нет такого файла\n"); bad = true; break; }
                    FileText t; if (!t.load(f)) { bad = true; break; }
                    inBuf.clear(); inBuf.add(t.d, (int)t.n); haveIn = true;
                    break;
                }
            }
        }
        if (bad) { status = 1; break; }
        g_devNull.n = 0;
        g_devNull.null = true;

        if (haveIn) { g_stdin = inBuf.c(); g_stdinLen = (u64)inBuf.n; }
        else if (havePipeIn) { g_stdin = pipeIn.d ? pipeIn.d : ""; g_stdinLen = pipeIn.n; }
        else { g_stdin = g_hereIn; g_stdinLen = g_hereInLen; }
        g_out = out; g_err = err;
        if (args.n) {
            char** vv = args.argv();
            if (vv) {
                g_argv = vv; g_argc = args.n;
                status = runPrepared();
                g_argv = g_argvStore; g_argc = 0;
                heap::kfree(vv);
            } else status = 1;
        } else status = 0;
        g_out = outerOut; g_err = outerErr;
        g_stdin = nullptr; g_stdinLen = 0;

        if (outPath && out == &outFile) { if (!writeRedirect(outPath, outFile, outApp)) status = 1; }
        if (errPath && err == &errFile && err != out) { if (!writeRedirect(errPath, errFile, errApp)) status = 1; }

        sinkFree(pipeIn);
        pipeIn = nextPipe; nextPipe.d = nullptr; nextPipe.n = nextPipe.cap = 0;
        havePipeIn = !last;
        sinkFree(outFile); sinkFree(errFile);
        start = end + 1;
        (void)nAssign;
    }
    sinkFree(pipeIn);
    g_out = outerOut; g_err = outerErr;
    return status;
}

int runSimple(const char* line) {
    Lexed* L = static_cast<Lexed*>(heap::kmalloc(sizeof(Lexed)));
    if (!L) { prc(term::C_ERROR, "мало памяти\n"); return 1; }
    new (L) Lexed();
    int status = g_lastStatus;
    Str aliased;
    if (!lex(expandAliases(line, aliased) ? aliased.c() : line, *L)) {
        prc(term::C_ERROR, "ошибка разбора: "); prc(term::C_ERROR, L->err); prc(term::C_ERROR, "\n");
        status = 2;
    } else {
        int i = 0;
        u8 prevOp = TK_SEMI;
        while (i < L->n) {
            int j = i; while (j < L->n && L->t[j].k != TK_AND && L->t[j].k != TK_OR && L->t[j].k != TK_SEMI) ++j;
            if (j == i) {
                if (j < L->n && L->t[j].k != TK_SEMI) { prc(term::C_ERROR, "ошибка разбора: команда пропущена перед && или ||\n"); status = 2; break; }
                ++i; continue;
            }
            bool run = prevOp == TK_SEMI || (prevOp == TK_AND && status == 0) || (prevOp == TK_OR && status != 0);
            if (run) {
                status = runPipeline(*L, i, j);
                g_lastStatus = status;
            }
            if (g_exitReq || g_returnReq || g_loopCtl || g_cancel) break;
            prevOp = j < L->n ? L->t[j].k : TK_SEMI;
            i = j + 1;
            if (j < L->n && prevOp != TK_SEMI && i >= L->n) { prc(term::C_ERROR, "ошибка разбора: после && или || нужна команда\n"); status = 2; }
        }
    }
    L->~Lexed();
    heap::kfree(L);
    g_lastStatus = status;
    return status;
}

void captureLine(const char* line, Str& out) {
    if (g_depth >= 16) { prc(term::C_ERROR, "$( ): слишком глубоко\n"); return; }
    Sink cap;
    Sink* saveOut = g_out;
    const char* saveIn = g_stdin; u64 saveInLen = g_stdinLen;
    char** saveV = g_argv; int saveC = g_argc;
    int saveStatus = g_status;
    g_out = &cap;
    g_stdin = nullptr; g_stdinLen = 0;
    ++g_depth;
    runLine(line);
    --g_depth;
    g_out = saveOut;
    g_stdin = saveIn; g_stdinLen = saveInLen;
    g_argv = saveV; g_argc = saveC;
    g_status = saveStatus;
    if (cap.d) out.add(cap.d, (int)cap.n);
    sinkFree(cap);
}

#include "shell_script.inc"

void execute() {
    parse();
    runLine(g_line);
}
