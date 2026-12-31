// ЫвакОС - текстовые утилиты шелла: grep, sed, cut, tr, xargs, test, printf...

int runLine(const char* line);
int runArgv(int argc, const char* const* argv);
bool denyPath(const char* a, const char* cmd);

struct Var { char name[32]; char* val; bool exported; };
constexpr int MAX_VARS = 256;
Var g_vars[MAX_VARS];
int g_nvars = 0;

bool validVarName(const char* s, int n) {
    if (n <= 0 || n >= 32) return false;
    for (int i = 0; i < n; ++i) {
        char c = s[i];
        bool ok = c == '_' || (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (i && c >= '0' && c <= '9');
        if (!ok) return false;
    }
    return true;
}
Var* findVar(const char* name, int n = -1) {
    if (n < 0) n = (int)strlen(name);
    for (int i = 0; i < g_nvars; ++i) if ((int)strlen(g_vars[i].name) == n && !strncmp(g_vars[i].name, name, (u64)n)) return &g_vars[i];
    return nullptr;
}
void setVar(const char* name, int n, const char* val, bool exported = false) {
    u64 len = strlen(val);
    char* copy = static_cast<char*>(heap::kmalloc(len + 1));     // раньше старого: val может указывать на него
    if (!copy) { prc(term::C_ERROR, "мало памяти\n"); return; }
    memcpy(copy, val, len + 1);
    Var* v = findVar(name, n);
    if (!v) {
        if (g_nvars >= MAX_VARS) { prc(term::C_ERROR, "слишком много переменных\n"); heap::kfree(copy); return; }
        v = &g_vars[g_nvars++];
        memcpy(v->name, name, (u64)n); v->name[n] = 0;
        v->exported = false; v->val = nullptr;
    }
    if (v->val) heap::kfree(v->val);
    v->val = copy;
    if (exported) v->exported = true;
}
void unsetVar(const char* name) {
    Var* v = findVar(name);
    if (!v) return;
    if (v->val) heap::kfree(v->val);
    *v = g_vars[--g_nvars];
}

// Доводы без ключей. Мест ровно столько, сколько всего доводов в команде.
struct Operands {
    const char** v = nullptr; int n = 0;
    Operands() = default;
    Operands(const Operands&) = delete;
    Operands& operator=(const Operands&) = delete;
    ~Operands() { if (v) heap::kfree(v); }
    void add(const char* s) {
        if (!v && !(v = static_cast<const char**>(heap::kmalloc(sizeof(char*) * (u64)(g_argc + 2))))) return;
        if (n < g_argc + 2) v[n++] = s;
    }
};

template <typename F>
bool getopts(const char* cmd, const char* withArg, const char* const* longArg, int nLong, Operands& ops, F&& onOpt) {
    bool end = false;
    for (int i = 1; i < g_argc; ++i) {
        const char* a = g_argv[i];
        if (end || a[0] != '-' || !a[1]) { ops.add(a); continue; }
        if (a[1] == '-' && !a[2]) { end = true; continue; }
        if (a[1] == '-') {
            const char* name = a + 2;
            const char* eq = name; while (*eq && *eq != '=') ++eq;
            char nm[32]; int nl = (int)(eq - name); if (nl > 31) nl = 31;
            memcpy(nm, name, (u64)nl); nm[nl] = 0;
            const char* val = *eq ? eq + 1 : nullptr;
            bool needs = false;
            for (int k = 0; k < nLong; ++k) if (streq(longArg[k], nm)) needs = true;
            if (needs && !val) {
                if (i + 1 >= g_argc) { prc(term::C_ERROR, cmd); pr(": ключу --"); pr(nm); pr(" нужно значение\n"); return false; }
                val = g_argv[++i];
            }
            if (!onOpt(0, nm, val)) { prc(term::C_ERROR, cmd); pr(": неизвестный ключ --"); pr(nm); pr("\n"); return false; }
            continue;
        }
        if (a[1] >= '0' && a[1] <= '9') {
            if (!onOpt('0', nullptr, a + 1)) { prc(term::C_ERROR, cmd); pr(": неизвестный ключ "); pr(a); pr("\n"); return false; }
            continue;
        }
        for (int j = 1; a[j]; ++j) {
            char c = a[j];
            bool needs = false;
            for (const char* w = withArg; *w; ++w) if (*w == c) needs = true;
            if (needs) {
                const char* val = a[j + 1] ? a + j + 1 : nullptr;
                if (!val) {
                    if (i + 1 >= g_argc) { prc(term::C_ERROR, cmd); pr(": ключу -"); char b[2] = { c, 0 }; pr(b); pr(" нужно значение\n"); return false; }
                    val = g_argv[++i];
                }
                if (!onOpt(c, nullptr, val)) { prc(term::C_ERROR, cmd); pr(": неверное значение ключа\n"); return false; }
                break;
            }
            if (!onOpt(c, nullptr, nullptr)) { prc(term::C_ERROR, cmd); pr(": неизвестный ключ -"); char b[2] = { c, 0 }; pr(b); pr(" (--help - справка)\n"); return false; }
        }
    }
    return true;
}

bool parseNum(const char* s, int& out) {
    if (!s || !*s) return false;
    bool neg = *s == '-'; if (neg || *s == '+') ++s;
    if (!(*s >= '0' && *s <= '9')) return false;
    long v = 0;
    while (*s >= '0' && *s <= '9') { v = v * 10 + (*s++ - '0'); if (v > 100000000) v = 100000000; }
    if (*s) return false;
    out = (int)(neg ? -v : v);
    return true;
}

struct FileText {
    const char* d = ""; u64 n = 0; char* owned = nullptr;
    bool load(fs::Node* f) {
        if (!fs::permits(f, curUid(), fs::M_R)) return false;
        if (f->data || !f->ext) { d = f->data ? f->data : ""; n = f->size; return true; }
        u64 sz = fs::sizeOf(f);
        if (sz > (64ull << 20)) return false;
        owned = static_cast<char*>(heap::kmalloc(sz + 1));
        if (!owned) return false;
        if (fs::readAt(f, 0, owned, sz) != (i64)sz) return false;
        owned[sz] = 0; d = owned; n = sz;
        return true;
    }
    ~FileText() { if (owned) heap::kfree(owned); }
};

void errMsg(const char* cmd, const char* what, const char* arg = nullptr) {
    prc(term::C_ERROR, cmd); prc(term::C_ERROR, ": ");
    if (arg) { prc(term::C_ERROR, arg); prc(term::C_ERROR, ": "); }
    prc(term::C_ERROR, what); prc(term::C_ERROR, "\n");
}

struct Str {
    char* d = nullptr; int n = 0, cap = 0;
    bool reserve(int need) {
        if (need + 1 <= cap) return true;
        int nc = cap ? cap * 2 : 256; while (nc < need + 1) nc *= 2;
        char* nd = static_cast<char*>(heap::kmalloc((u64)nc));
        if (!nd) return false;
        if (d) { memcpy(nd, d, (u64)n); heap::kfree(d); }
        d = nd; cap = nc; d[n] = 0;
        return true;
    }
    void add(const char* s, int k) { if (k <= 0 || !reserve(n + k)) return; memcpy(d + n, s, (u64)k); n += k; d[n] = 0; }
    void addc(char c) { add(&c, 1); }
    void adds(const char* s) { add(s, (int)strlen(s)); }
    void clear() { n = 0; if (d) d[0] = 0; }
    const char* c() const { return d ? d : ""; }
    ~Str() { if (d) heap::kfree(d); }
};

const char GREP_HELP[] =
    "grep [КЛЮЧИ] ШАБЛОН [ФАЙЛ...]    искать строки по регулярному выражению\n"
    "  -E  расширенные выражения (+ ? | ( ) { } без \\)     -F  строка как есть\n"
    "  -G  базовые выражения (по умолчанию)                -e ШАБЛОН  ещё шаблон\n"
    "  -f ФАЙЛ  шаблоны из файла       -i  без учёта регистра (и для кириллицы)\n"
    "  -w  целое слово     -x  вся строка     -v  строки БЕЗ совпадения\n"
    "  -n  номера строк    -b  смещение в байтах    -H/-h  с именем файла / без\n"
    "  -c  только число    -l  только имена файлов  -L  файлы без совпадений\n"
    "  -o  только совпавшие куски       -m N  не больше N строк на файл\n"
    "  -A N / -B N / -C N (-N)  строки после / до / вокруг совпадения\n"
    "  -r / -R  по папкам рекурсивно   --include=*.txt  --exclude=Ш  --exclude-dir=Ш\n"
    "  -q  молча (только код возврата)  -s  без сообщений о файлах\n"
    "  --color=never|always|auto        --  дальше только шаблон и файлы\n"
    "Код возврата: 0 - нашлось, 1 - нет, 2 - ошибка.\n"
    "Примеры: grep -rn TODO /home   ls -l | grep -E '\\.(txt|md)$'   grep -c ^$ файл\n";

struct Grep {
    bool ere = false, fixed = false, icase = false, invert = false, lineNum = false, count = false;
    bool filesWith = false, filesWithout = false, recursive = false, word = false, whole = false;
    bool onlyMatch = false, quiet = false, silent = false, byteOff = false, color = true;
    int withName = -1;
    int after = 0, before = 0, maxCount = -1;
    const char* pats[32]; int npats = 0;
    int patOff[32];
    Str patBuf;
    const char* incl[8]; int nincl = 0;
    const char* excl[8]; int nexcl = 0;
    const char* exclDir[8]; int nexclDir = 0;
    rx::Regex* re[64]; int nre = 0;
    bool anyMatch = false, error = false, stop = false;
    bool showNames = false;
    bool contextUsed = false;
    i64 lastOut = -1;

    ~Grep() { for (int i = 0; i < nre; ++i) rx::destroy(re[i]); }

    bool compileAll() {
        u32 fl = (ere ? rx::RX_EXTENDED : 0) | (icase ? rx::RX_ICASE : 0) | (fixed ? rx::RX_LITERAL : 0) | (whole ? rx::RX_WHOLE : 0);
        for (int p = 0; p < npats; ++p) {
            const char* s = pats[p];
            for (;;) {
                const char* e = s; while (*e && *e != '\n') ++e;
                char one[512]; int l = (int)(e - s); if (l > 511) l = 511;
                memcpy(one, s, (u64)l); one[l] = 0;
                if (nre >= 64) break;
                char err[96];
                rx::Regex* r = rx::compile(one, fl, err, sizeof(err));
                if (!r) { errMsg("grep", err, one); return false; }
                re[nre++] = r;
                if (!*e) break;
                s = e + 1;
            }
        }
        return true;
    }

    static bool wordCh(const char* s, int l, int at, bool before) {
        if (before) {
            if (at <= 0) return false;
            int k = at - 1; while (k > 0 && ((u8)s[k] & 0xC0) == 0x80) --k;
            u32 cp; dec8(s + k, cp);
            return cpWord(cp);
        }
        if (at >= l) return false;
        u32 cp; dec8(s + at, cp);
        return cpWord(cp);
    }
    static bool cpWord(u32 c) {
        return c == '_' || (c >= '0' && c <= '9') || ((c | 32) >= 'a' && (c | 32) <= 'z') || (c >= 0xC0 && c <= 0x24F && c != 0xD7 && c != 0xF7) || (c >= 0x370 && c <= 0x52F);
    }

    bool find(const char* s, int l, int from, int& ms, int& me) {
        bool got = false;
        for (int k = 0; k < nre; ++k) {
            int pos = from, caps[20];
            while (pos <= l && rx::search(re[k], s, l, pos, caps)) {
                if (word && (wordCh(s, l, caps[0], true) || wordCh(s, l, caps[1], false) || caps[1] == caps[0])) {
                    pos = caps[0] + 1;
                    while (pos < l && ((u8)s[pos] & 0xC0) == 0x80) ++pos;
                    continue;
                }
                if (!got || caps[0] < ms || (caps[0] == ms && caps[1] > me)) { ms = caps[0]; me = caps[1]; got = true; }
                break;
            }
        }
        return got;
    }

    void prefix(const char* name, i64 ln, u64 off, char sep) {
        char sp[2] = { sep, 0 };
        if (showNames) { prc(term::C_INFO, name); prc(term::C_DIM, sp); }
        if (lineNum) { char b[24]; int k = 0; u64 v = (u64)ln; char t[24]; int q = 0; do { t[q++] = (char)('0' + v % 10); v /= 10; } while (v); while (q) b[k++] = t[--q]; b[k] = 0; prc(term::C_OK, b); prc(term::C_DIM, sp); }
        if (byteOff) { char b[24]; int k = 0; u64 v = off; char t[24]; int q = 0; do { t[q++] = (char)('0' + v % 10); v /= 10; } while (v); while (q) b[k++] = t[--q]; b[k] = 0; pr(b); prc(term::C_DIM, sp); }
    }

    void printLine(const char* name, const char* s, int l, i64 ln, u64 off, bool selected) {
        if (contextUsed && lastOut >= 0 && ln > lastOut + 1) prc(term::C_DIM, "--\n");
        lastOut = ln;
        prefix(name, ln, off, selected ? ':' : '-');
        if (color && selected && !invert) {
            int pos = 0, ms, me;
            while (pos <= l && find(s, l, pos, ms, me)) {
                if (me == ms) { if (ms >= l) break; int nx = ms + 1; while (nx < l && ((u8)s[nx] & 0xC0) == 0x80) ++nx; prN(s + pos, (u64)(nx - pos)); pos = nx; continue; }
                prN(s + pos, (u64)(ms - pos));
                char m[512]; int k = 0; for (int i = ms; i < me && k < 511; ++i) m[k++] = s[i]; m[k] = 0;
                prc(term::C_ACCENT, m);
                pos = me;
            }
            if (pos < l) prN(s + pos, (u64)(l - pos));
        } else prN(s, (u64)l);
        pr("\n");
    }

    int run(const char* name, const char* d, u64 n) {
        int selectedCnt = 0;
        bool binary = false;
        for (u64 i = 0; i < n && i < 4096; ++i) if (!d[i]) { binary = true; break; }
        struct Prev { const char* s; int l; i64 ln; u64 off; };
        Prev* ring = before > 0 ? static_cast<Prev*>(heap::kmalloc(sizeof(Prev) * (u64)before)) : nullptr;
        int ringN = 0, ringHead = 0;
        int afterLeft = 0;
        lastOut = -1;
        bool quietOut = quiet || count || filesWith || filesWithout || binary;
        u64 i = 0; i64 ln = 0;
        while (i < n && !stop) {
            u64 e = i; while (e < n && d[e] != '\n') ++e;
            const char* s = d + i; int l = (int)(e - i);
            if (l && s[l - 1] == '\r') --l;
            ++ln;
            int ms, me;
            bool hit = find(s, l, 0, ms, me);
            bool sel = hit != invert;
            if (sel && !(maxCount >= 0 && selectedCnt >= maxCount)) {
                ++selectedCnt;
                anyMatch = true;
                if (quiet) { stop = true; break; }
                if (filesWith) break;
                if (!quietOut) {
                    for (int k = 0; k < ringN; ++k) { Prev& p = ring[(ringHead + k) % before]; printLine(name, p.s, p.l, p.ln, p.off, false); }
                    ringN = 0;
                    if (onlyMatch) {
                        if (!invert) {
                            int pos = 0;
                            while (pos <= l && find(s, l, pos, ms, me)) {
                                if (me > ms) {
                                    prefix(name, ln, (u64)(i + ms), ':');
                                    char m[1024]; int k = 0; for (int q = ms; q < me && k < 1023; ++q) m[k++] = s[q]; m[k] = 0;
                                    if (color) prc(term::C_ACCENT, m); else pr(m);
                                    pr("\n");
                                    pos = me;
                                } else { pos = ms + 1; while (pos < l && ((u8)s[pos] & 0xC0) == 0x80) ++pos; }
                                if (pos >= l) break;
                            }
                        }
                    } else printLine(name, s, l, ln, i, true);
                    afterLeft = after;
                }
                if (maxCount >= 0 && selectedCnt >= maxCount && afterLeft == 0) break;
            } else if (!quietOut) {
                if (afterLeft > 0) { printLine(name, s, l, ln, i, false); --afterLeft; }
                else if (before > 0 && ring) {
                    Prev p{ s, l, ln, i };
                    if (ringN < before) ring[(ringHead + ringN++) % before] = p;
                    else { ring[ringHead] = p; ringHead = (ringHead + 1) % before; }
                }
                if (maxCount >= 0 && selectedCnt >= maxCount && afterLeft == 0) break;
            }
            i = e + 1;
        }
        if (ring) heap::kfree(ring);
        if (binary && selectedCnt && !quiet && !count && !filesWith && !filesWithout) { pr("Двоичный файл "); pr(name); pr(" совпадает\n"); }
        if (count) { if (showNames) { prc(term::C_INFO, name); prc(term::C_DIM, ":"); } prU64((u64)selectedCnt); pr("\n"); }
        if (filesWith && selectedCnt) { prc(term::C_INFO, name); pr("\n"); }
        if (filesWithout && !selectedCnt) { prc(term::C_INFO, name); pr("\n"); }
        return selectedCnt;
    }

    bool globList(const char* const* g, int n, const char* name) { for (int i = 0; i < n; ++i) if (globMatch(g[i], name)) return true; return false; }

    void file(fs::Node* f, const char* shown) {
        if (stop) return;
        if (f->isDir) {
            if (!recursive) { if (!silent) errMsg("grep", "это папка", shown); return; }
            fs::list(f);
            for (fs::Node* c = f->firstChild; c && !stop; c = c->nextSibling) {
                if (c->isDir && globList(exclDir, nexclDir, c->name)) continue;
                if (!c->isDir && nincl && !globList(incl, nincl, c->name)) continue;
                if (!c->isDir && globList(excl, nexcl, c->name)) continue;
                char path[300]; int k = 0;
                for (const char* p = shown; *p && k < 250; ++p) path[k++] = *p;
                if (k && path[k - 1] != '/') path[k++] = '/';
                for (const char* p = c->name; *p && k < 298; ++p) path[k++] = *p;
                path[k] = 0;
                file(c, path);
            }
            return;
        }
        FileText t;
        if (!t.load(f)) { if (!silent) errMsg("grep", "не читается", shown); error = true; return; }
        run(shown, t.d, t.n);
    }
};

void xGrep() {
    Grep g;
    static const char* const LONGARG[] = { "color", "colour", "include", "exclude", "exclude-dir", "max-count", "regexp", "file", "context", "after-context", "before-context" };
    Operands ops;
    bool help = false;
    bool ok = getopts("grep", "efABCmd", LONGARG, 11, ops, [&](char c, const char* lng, const char* val) -> bool {
        if (lng) {
            if (streq(lng, "help")) { help = true; return true; }
            if (streq(lng, "color") || streq(lng, "colour")) { g.color = !val || !streq(val, "never"); return true; }
            if (streq(lng, "include")) { if (g.nincl < 8) g.incl[g.nincl++] = val; return true; }
            if (streq(lng, "exclude")) { if (g.nexcl < 8) g.excl[g.nexcl++] = val; return true; }
            if (streq(lng, "exclude-dir")) { if (g.nexclDir < 8) g.exclDir[g.nexclDir++] = val; return true; }
            if (streq(lng, "max-count")) return parseNum(val, g.maxCount);
            if (streq(lng, "regexp")) { if (g.npats < 32) { g.patOff[g.npats] = -1; g.pats[g.npats++] = val; } return true; }
            if (streq(lng, "context")) { int v; if (!parseNum(val, v)) return false; g.after = g.before = v; return true; }
            if (streq(lng, "after-context")) return parseNum(val, g.after);
            if (streq(lng, "before-context")) return parseNum(val, g.before);
            if (streq(lng, "ignore-case")) { g.icase = true; return true; }
            if (streq(lng, "invert-match")) { g.invert = true; return true; }
            if (streq(lng, "line-number")) { g.lineNum = true; return true; }
            if (streq(lng, "count")) { g.count = true; return true; }
            if (streq(lng, "recursive")) { g.recursive = true; return true; }
            if (streq(lng, "word-regexp")) { g.word = true; return true; }
            if (streq(lng, "line-regexp")) { g.whole = true; return true; }
            if (streq(lng, "only-matching")) { g.onlyMatch = true; return true; }
            if (streq(lng, "quiet") || streq(lng, "silent")) { g.quiet = true; return true; }
            if (streq(lng, "files-with-matches")) { g.filesWith = true; return true; }
            if (streq(lng, "files-without-match")) { g.filesWithout = true; return true; }
            if (streq(lng, "extended-regexp")) { g.ere = true; return true; }
            if (streq(lng, "fixed-strings")) { g.fixed = true; return true; }
            if (streq(lng, "no-filename")) { g.withName = 0; return true; }
            if (streq(lng, "with-filename")) { g.withName = 1; return true; }
            return false;
        }
        switch (c) {
            case 'E': g.ere = true; g.fixed = false; return true;
            case 'P': g.ere = true; g.fixed = false; return true;
            case 'F': g.fixed = true; return true;
            case 'G': g.ere = false; g.fixed = false; return true;
            case 'i': case 'y': g.icase = true; return true;
            case 'v': g.invert = true; return true;
            case 'n': g.lineNum = true; return true;
            case 'c': g.count = true; return true;
            case 'l': g.filesWith = true; return true;
            case 'L': g.filesWithout = true; return true;
            case 'r': case 'R': g.recursive = true; return true;
            case 'w': g.word = true; return true;
            case 'x': g.whole = true; return true;
            case 'o': g.onlyMatch = true; return true;
            case 'q': g.quiet = true; return true;
            case 's': g.silent = true; return true;
            case 'b': g.byteOff = true; return true;
            case 'h': g.withName = 0; return true;
            case 'H': g.withName = 1; return true;
            case 'I': return true;
            case 'a': return true;
            case 'e': if (g.npats < 32) { g.patOff[g.npats] = -1; g.pats[g.npats++] = val; } return true;
            case 'f': {
                fs::Node* f = fs::resolve(val, g_cwd);
                if (!f || f->isDir) { errMsg("grep", "нет такого файла", val); return false; }
                FileText t; if (!t.load(f)) return false;
                int start = g.patBuf.n;
                g.patBuf.add(t.d, (int)t.n);
                while (g.patBuf.n > start && g.patBuf.d[g.patBuf.n - 1] == '\n') g.patBuf.d[--g.patBuf.n] = 0;
                g.patBuf.addc(0);

                if (g.npats < 32) { g.patOff[g.npats] = start; g.pats[g.npats++] = nullptr; }
                return true;
            }
            case 'A': return parseNum(val, g.after);
            case 'B': return parseNum(val, g.before);
            case 'C': { int v; if (!parseNum(val, v)) return false; g.after = g.before = v; return true; }
            case '0': { int v; if (!parseNum(val, v)) return false; g.after = g.before = v; return true; }
            case 'm': return parseNum(val, g.maxCount);
            case 'd': return true;
            default: return false;
        }
    });
    if (help) { pr(GREP_HELP); return; }
    if (!ok) { g_status = 2; return; }
    for (int i = 0; i < g.npats; ++i) if (g.patOff[i] >= 0) g.pats[i] = g.patBuf.c() + g.patOff[i];
    int first = 0;
    if (!g.npats) {
        if (!ops.n) { pr("grep [КЛЮЧИ] ШАБЛОН [ФАЙЛ...]   (grep --help - все ключи)\n"); g_status = 2; return; }
        g.patOff[0] = -1;
        g.pats[g.npats++] = ops.v[0];
        first = 1;
    }
    if (!g.compileAll()) { g_status = 2; return; }
    g.contextUsed = g.after > 0 || g.before > 0;
    g.color = g.color && !g_out;
    int nfiles = ops.n - first;
    bool any = false;
    if (nfiles <= 0 && g.recursive) {
        g.showNames = g.withName != 0;
        g.file(g_cwd, ".");
        any = true;
    } else {
        g.showNames = g.withName == 1 || (g.withName != 0 && (nfiles > 1 || g.recursive));
        for (int k = first; k < ops.n && !g.stop; ++k) {
            const char* a = ops.v[k];
            if (streq(a, "-")) { g.run("(стандартный ввод)", g_stdin ? g_stdin : "", g_stdin ? g_stdinLen : 0); any = true; continue; }
            fs::Node* f = fs::lookup(a, g_cwd);
            if (!f) { if (!g.silent) errMsg("grep", "нет такого файла или папки", a); g.error = true; continue; }
            g.file(f, a);
            any = true;
        }
    }
    if (!any && nfiles <= 0) {
        if (!g_stdin) { pr("grep: нужен файл или конвейер (команда | grep шаблон)\n"); g_status = 2; return; }
        g.run("(стандартный ввод)", g_stdin, g_stdinLen);
    }
    g_status = g.anyMatch ? 0 : (g.error ? 2 : 1);
}

const char SED_HELP[] =
    "sed [-n] [-E] [-i] [-e СКРИПТ]... [СКРИПТ] [ФАЙЛ...]   потоковый редактор\n"
    "  Команды (через ; или с новой строки), перед каждой - адрес:\n"
    "    s/ВЫР/ЗАМЕНА/[g][i][p][N]  заменить (& - найденное, \\1..\\9 - группы)\n"
    "    d  удалить строку    p  напечатать    q  выйти    =  номер строки\n"
    "    y/абв/где/  заменить символы    a ТЕКСТ / i ТЕКСТ / c ТЕКСТ  после/до/вместо\n"
    "  Адреса: N (строка), $ (последняя), /ВЫР/, А1,А2 (диапазон), А! (кроме)\n"
    "  -n  не печатать строки сами   -E/-r  расширенные выражения   -i  править файл\n"
    "Примеры: sed 's/кот/пёс/g' ф.txt   sed -n '2,5p' ф   sed '/^#/d' конфиг   sed -i 's/a/b/' ф\n";

struct SedCmd {
    u8 a1t = 0, a2t = 0;
    int a1n = 0, a2n = 0;
    rx::Regex* a1r = nullptr; rx::Regex* a2r = nullptr;
    bool neg = false, inRange = false;
    char cmd = 0;
    rx::Regex* re = nullptr;
    Str rep;
    bool g = false, p = false;
    int nth = 1;
    u32 yFrom[128], yTo[128]; int ny = 0;
    Str text;
};

struct Sed {
    SedCmd* cmds[64]; int n = 0;
    bool quietFlag = false, ere = false, inPlace = false;
    bool quit = false;
    const char* err = nullptr;
    char errBuf[96];
    ~Sed() {
        for (int i = 0; i < n; ++i) {
            SedCmd* c = cmds[i];
            rx::destroy(c->a1r); rx::destroy(c->a2r); rx::destroy(c->re);
            c->~SedCmd(); heap::kfree(c);
        }
    }

    bool delim(const char* s, int& i, char d, Str& out) {
        while (s[i] && s[i] != d) {
            if (s[i] == '\\' && s[i + 1]) {
                if (s[i + 1] == d) { out.addc(d); i += 2; continue; }
                if (s[i + 1] == 'n') { out.addc('\n'); i += 2; continue; }
                out.addc(s[i]); out.addc(s[i + 1]); i += 2; continue;
            }
            out.addc(s[i++]);
        }
        if (s[i] != d) return false;
        ++i;
        return true;
    }
    rx::Regex* mkre(const char* pat, bool icase) {
        rx::Regex* r = rx::compile(pat, (ere ? rx::RX_EXTENDED : 0) | (icase ? rx::RX_ICASE : 0), errBuf, sizeof(errBuf));
        if (!r) err = errBuf;
        return r;
    }
    bool addr(const char* s, int& i, u8& t, int& num, rx::Regex*& re) {
        if (s[i] >= '0' && s[i] <= '9') { t = 1; num = 0; while (s[i] >= '0' && s[i] <= '9') num = num * 10 + (s[i++] - '0'); return true; }
        if (s[i] == '$') { t = 2; ++i; return true; }
        if (s[i] == '/' || s[i] == '\\') {
            char d = '/';
            if (s[i] == '\\') { d = s[i + 1]; i += 2; } else ++i;
            Str pat;
            if (!delim(s, i, d, pat)) { err = "незакрытое выражение адреса"; return false; }
            bool ic = false;
            if (s[i] == 'I') { ic = true; ++i; }
            re = mkre(pat.c(), ic);
            if (!re) return false;
            t = 3;
            return true;
        }
        t = 0;
        return true;
    }

    bool parse(const char* s) {
        int i = 0;
        for (;;) {
            while (s[i] == ' ' || s[i] == '\t' || s[i] == '\n' || s[i] == ';') ++i;
            if (!s[i]) return true;
            if (n >= 64) { err = "слишком много команд"; return false; }
            SedCmd* c = static_cast<SedCmd*>(heap::kmalloc(sizeof(SedCmd)));
            if (!c) { err = "мало памяти"; return false; }
            new (c) SedCmd();
            cmds[n++] = c;
            if (!addr(s, i, c->a1t, c->a1n, c->a1r)) return false;
            if (c->a1t && s[i] == ',') { ++i; if (!addr(s, i, c->a2t, c->a2n, c->a2r) || !c->a2t) { if (!err) err = "нет второго адреса"; return false; } }
            while (s[i] == ' ') ++i;
            if (s[i] == '!') { c->neg = true; ++i; while (s[i] == ' ') ++i; }
            c->cmd = s[i];
            if (!s[i]) { err = "нет команды"; return false; }
            ++i;
            switch (c->cmd) {
                case 'd': case 'p': case 'q': case '=': break;
                case 's': {
                    char d = s[i++];
                    if (!d || d == '\n' || d == '\\') { err = "неверный разделитель в s"; return false; }
                    Str pat;
                    if (!delim(s, i, d, pat)) { err = "незакрытая команда s"; return false; }
                    if (!delim(s, i, d, c->rep)) { err = "незакрытая команда s"; return false; }
                    bool ic = false;
                    for (;;) {
                        char f = s[i];
                        if (f == 'g') { c->g = true; ++i; }
                        else if (f == 'p') { c->p = true; ++i; }
                        else if (f == 'i' || f == 'I') { ic = true; ++i; }
                        else if (f >= '1' && f <= '9') { c->nth = 0; while (s[i] >= '0' && s[i] <= '9') c->nth = c->nth * 10 + (s[i++] - '0'); }
                        else break;
                    }
                    c->re = mkre(pat.c(), ic);
                    if (!c->re) return false;
                    break;
                }
                case 'y': {
                    char d = s[i++];
                    Str a, b;
                    if (!d || !delim(s, i, d, a) || !delim(s, i, d, b)) { err = "незакрытая команда y"; return false; }
                    int ia = 0, ib = 0;
                    while (ia < a.n && c->ny < 128) {
                        u32 x, y;
                        ia += dec8(a.d + ia, x);
                        if (ib >= b.n) { err = "в y строки разной длины"; return false; }
                        ib += dec8(b.d + ib, y);
                        c->yFrom[c->ny] = x; c->yTo[c->ny] = y; ++c->ny;
                    }
                    if (ib < b.n) { err = "в y строки разной длины"; return false; }
                    break;
                }
                case 'a': case 'i': case 'c': {
                    while (s[i] == ' ') ++i;
                    if (s[i] == '\\') { ++i; if (s[i] == '\n') ++i; }
                    while (s[i] && s[i] != '\n' && s[i] != ';') {
                        if (s[i] == '\\' && s[i + 1]) { c->text.addc(s[i + 1] == 'n' ? '\n' : s[i + 1]); i += 2; continue; }
                        c->text.addc(s[i++]);
                    }
                    break;
                }
                default: err = "неизвестная команда (есть s d p q = y a i c)"; return false;
            }
        }
    }

    bool hit(u8 t, int num, rx::Regex* r, int ln, bool last, const Str& ps) {
        if (t == 1) return ln == num;
        if (t == 2) return last;
        int caps[20];
        return rx::search(r, ps.c(), ps.n, 0, caps);
    }
    bool selected(SedCmd* c, int ln, bool last, const Str& ps) {
        bool sel;
        if (!c->a1t) sel = true;
        else if (!c->a2t) sel = hit(c->a1t, c->a1n, c->a1r, ln, last, ps);
        else if (!c->inRange) {
            sel = hit(c->a1t, c->a1n, c->a1r, ln, last, ps);
            if (sel) c->inRange = !(c->a2t == 1 && c->a2n <= ln);
        } else {
            sel = true;
            if (c->a2t == 1 ? ln >= c->a2n : hit(c->a2t, c->a2n, c->a2r, ln, last, ps)) c->inRange = false;
        }
        return sel != c->neg;
    }

    void replacement(Str& out, const Str& rep, const int* caps, const char* src) {
        for (int i = 0; i < rep.n; ++i) {
            char ch = rep.d[i];
            if (ch == '&') { out.add(src + caps[0], caps[1] - caps[0]); continue; }
            if (ch == '\\' && i + 1 < rep.n) {
                char e = rep.d[++i];
                if (e >= '0' && e <= '9') { int g = e - '0'; if (caps[2 * g] >= 0) out.add(src + caps[2 * g], caps[2 * g + 1] - caps[2 * g]); continue; }
                if (e == 'n') { out.addc('\n'); continue; }
                if (e == 't') { out.addc('\t'); continue; }
                out.addc(e);
                continue;
            }
            out.addc(ch);
        }
    }

    bool subst(SedCmd* c, Str& ps) {
        Str out;
        int pos = 0, count = 0;
        bool done = false;
        int caps[20];
        while (pos <= ps.n && rx::search(c->re, ps.c(), ps.n, pos, caps)) {
            int ms = caps[0], me = caps[1];
            ++count;
            bool doIt = c->g ? count >= c->nth : count == c->nth;
            out.add(ps.d + pos, ms - pos);
            if (doIt) { replacement(out, c->rep, caps, ps.d); done = true; }
            else out.add(ps.d + ms, me - ms);
            if (me == ms) {
                if (ms >= ps.n) { pos = ps.n + 1; break; }
                int k = u8Len((u8)ps.d[ms]);
                out.add(ps.d + ms, k);
                pos = ms + k;
            } else pos = me;
            if (done && !c->g) break;
        }
        if (pos < ps.n) out.add(ps.d + pos, ps.n - pos);
        if (done) { ps.clear(); ps.add(out.c(), out.n); }
        return done;
    }

    void run(const char* d, u64 len, bool lastInput, Str* out) {
        auto emit = [&](const char* s, int k) { if (out) out->add(s, k); else prN(s, (u64)k); };
        u64 i = 0;
        Str ps;
        while (i < len && !quit) {
            u64 e = i; while (e < len && d[e] != '\n') ++e;
            ps.clear(); ps.add(d + i, (int)(e - i));
            ++lineNo;
            bool last = lastInput && e + 1 >= len;
            bool del = false;
            Str appendText;
            for (int k = 0; k < n && !del; ++k) {
                SedCmd* c = cmds[k];
                if (!selected(c, lineNo, last, ps)) continue;
                switch (c->cmd) {
                    case 's': if (subst(c, ps) && c->p) { emit(ps.c(), ps.n); emit("\n", 1); } break;
                    case 'd': del = true; break;
                    case 'p': emit(ps.c(), ps.n); emit("\n", 1); break;
                    case 'q': quit = true; break;
                    case '=': { char b[16]; int q = 0, v = lineNo; char t[16]; int z = 0; do { t[z++] = (char)('0' + v % 10); v /= 10; } while (v); while (z) b[q++] = t[--z]; b[q++] = '\n'; emit(b, q); break; }
                    case 'y': {
                        Str o;
                        for (int j = 0; j < ps.n;) {
                            u32 cp; int l = dec8(ps.d + j, cp);
                            int m = -1; for (int q = 0; q < c->ny; ++q) if (c->yFrom[q] == cp) { m = q; break; }
                            if (m >= 0) { char b[4]; int bl = utf8enc(c->yTo[m], b); o.add(b, bl); } else o.add(ps.d + j, l);
                            j += l;
                        }
                        ps.clear(); ps.add(o.c(), o.n);
                        break;
                    }
                    case 'a': appendText.add(c->text.c(), c->text.n); appendText.addc('\n'); break;
                    case 'i': emit(c->text.c(), c->text.n); emit("\n", 1); break;
                    case 'c': if (!c->a2t || !c->inRange) { emit(c->text.c(), c->text.n); emit("\n", 1); } del = true; break;
                }
                if (quit) break;
            }
            if (!del && !quietFlag) { emit(ps.c(), ps.n); emit("\n", 1); }
            if (appendText.n) emit(appendText.c(), appendText.n);
            i = e + 1;
        }
    }
    int lineNo = 0;
};

void xSed() {
    Sed s;
    Str script;
    bool help = false, haveE = false;
    Operands ops;
    static const char* const LONGARG[] = { "expression" };
    bool ok = getopts("sed", "e", LONGARG, 1, ops, [&](char c, const char* lng, const char* val) -> bool {
        if (lng) {
            if (streq(lng, "help")) { help = true; return true; }
            if (streq(lng, "expression")) { if (script.n) script.addc('\n'); script.adds(val); haveE = true; return true; }
            if (streq(lng, "quiet") || streq(lng, "silent")) { s.quietFlag = true; return true; }
            if (streq(lng, "regexp-extended")) { s.ere = true; return true; }
            if (streq(lng, "in-place")) { s.inPlace = true; return true; }
            return false;
        }
        switch (c) {
            case 'n': s.quietFlag = true; return true;
            case 'E': case 'r': s.ere = true; return true;
            case 'i': s.inPlace = true; return true;
            case 's': case 'u': return true;
            case 'e': if (script.n) script.addc('\n'); script.adds(val); haveE = true; return true;
            default: return false;
        }
    });
    if (help) { pr(SED_HELP); return; }
    if (!ok) { g_status = 1; return; }
    int first = 0;
    if (!haveE) {
        if (!ops.n) { pr("sed СКРИПТ [ФАЙЛ...]   (sed --help - подробно)\n"); g_status = 1; return; }
        script.adds(ops.v[0]); first = 1;
    }
    if (!s.parse(script.c())) { errMsg("sed", s.err ? s.err : "ошибка в скрипте"); g_status = 1; return; }
    if (first >= ops.n) {
        if (s.inPlace) { errMsg("sed", "для -i нужен файл"); g_status = 1; return; }
        if (!g_stdin) { pr("sed: нужен файл или конвейер\n"); g_status = 1; return; }
        s.run(g_stdin, g_stdinLen, true, nullptr);
        return;
    }
    for (int k = first; k < ops.n && !s.quit; ++k) {
        fs::Node* f = fs::resolve(ops.v[k], g_cwd);
        if (!f || f->isDir) { errMsg("sed", "нет такого файла", ops.v[k]); continue; }
        FileText t;
        if (!t.load(f)) { errMsg("sed", "не читается", ops.v[k]); continue; }
        if (s.inPlace) {
            if (!g_root && !g_rootShell && denyPath(ops.v[k], "sed -i")) continue;
            if (fs::readOnly(f)) { errMsg("sed", "файл только для чтения", ops.v[k]); continue; }
            Str out;
            s.lineNo = 0;
            for (int q = 0; q < s.n; ++q) s.cmds[q]->inRange = false;
            s.run(t.d, t.n, true, &out);
            fs::write(f, out.c(), (u64)out.n, false);
        } else s.run(t.d, t.n, k == ops.n - 1, nullptr);
    }
}

struct RangeList {
    int lo[32], hi[32]; int n = 0;
    bool parse(const char* s) {
        while (*s) {
            if (n >= 32) return false;
            int a = 0, b = 0; bool ha = false, hb = false, dash = false;
            while (*s >= '0' && *s <= '9') { a = a * 10 + (*s++ - '0'); ha = true; }
            if (*s == '-') { dash = true; ++s; while (*s >= '0' && *s <= '9') { b = b * 10 + (*s++ - '0'); hb = true; } }
            if (!ha && !hb) return false;
            lo[n] = ha ? a : 1; hi[n] = dash ? (hb ? b : 1 << 30) : a;
            if (lo[n] < 1 || hi[n] < lo[n]) return false;
            ++n;
            if (*s == ',') ++s; else if (*s) return false;
        }
        return n > 0;
    }
    bool has(int k) const { for (int i = 0; i < n; ++i) if (k >= lo[i] && k <= hi[i]) return true; return false; }
};

void xCut() {
    RangeList rl; char mode = 0;
    const char* delim = "\t"; const char* outDelim = nullptr;
    bool onlyDelim = false, complement = false, help = false;
    Operands ops;
    static const char* const LONGARG[] = { "output-delimiter", "delimiter", "fields", "characters", "bytes" };
    bool ok = getopts("cut", "dfcb", LONGARG, 5, ops, [&](char c, const char* lng, const char* val) -> bool {
        if (lng) {
            if (streq(lng, "help")) { help = true; return true; }
            if (streq(lng, "output-delimiter")) { outDelim = val; return true; }
            if (streq(lng, "complement")) { complement = true; return true; }
            if (streq(lng, "only-delimited")) { onlyDelim = true; return true; }
            if (streq(lng, "delimiter")) { delim = val; return true; }
            if (streq(lng, "fields")) { mode = 'f'; return rl.parse(val); }
            if (streq(lng, "characters")) { mode = 'c'; return rl.parse(val); }
            if (streq(lng, "bytes")) { mode = 'b'; return rl.parse(val); }
            return false;
        }
        switch (c) {
            case 'd': delim = val; return true;
            case 'f': case 'c': case 'b': mode = c; return rl.parse(val);
            case 's': onlyDelim = true; return true;
            case 'n': return true;
            default: return false;
        }
    });
    if (help || (ok && !mode)) {
        pr("cut -f СПИСОК [-d РАЗДЕЛИТЕЛЬ] [-s] | -c СПИСОК | -b СПИСОК  [ФАЙЛ...]\n"
           "  СПИСОК: 1,3  2-4  3-  -2   --complement - всё, кроме   --output-delimiter=С\n"
           "Пример: cut -d: -f1,3 /etc/passwd    ls -l | cut -c1-10\n");
        if (!help) g_status = 1;
        return;
    }
    if (!ok) { g_status = 1; return; }
    if (!delim[0]) delim = "\t";
    int dl = u8Len((u8)delim[0]);
    const char* od = outDelim ? outDelim : delim;
    int odl = outDelim ? (int)strlen(outDelim) : dl;
    auto doLine = [&](const char* s, int l) {
        Str o;
        if (mode == 'f') {
            bool hasD = false;
            for (int i = 0; i + dl <= l; ++i) if (!strncmp(s + i, delim, (u64)dl)) { hasD = true; break; }
            if (!hasD) { if (!onlyDelim) { prN(s, (u64)l); pr("\n"); } return; }
            int field = 1, start = 0; bool firstOut = true;
            for (int i = 0; i <= l; ++i) {
                bool end = i == l || (i + dl <= l && !strncmp(s + i, delim, (u64)dl));
                if (!end) continue;
                if (rl.has(field) != complement) { if (!firstOut) o.add(od, odl); o.add(s + start, i - start); firstOut = false; }
                ++field;
                start = i + dl;
                i += dl - 1;
            }
        } else {
            int k = 1;
            for (int i = 0; i < l;) {
                int cl = mode == 'b' ? 1 : u8Len((u8)s[i]);
                if (rl.has(k) != complement) o.add(s + i, cl);
                i += cl; ++k;
            }
        }
        prN(o.c(), (u64)o.n); pr("\n");
    };
    bool any = false;
    for (int k = 0; k < ops.n; ++k) {
        fs::Node* f = fs::resolve(ops.v[k], g_cwd);
        if (!f || f->isDir) { errMsg("cut", "нет такого файла", ops.v[k]); continue; }
        FileText t; if (!t.load(f)) continue;
        forLines(t.d, t.n, doLine); any = true;
    }
    if (!ops.n && g_stdin) { forLines(g_stdin, g_stdinLen, doLine); any = true; }
    if (!any && !ops.n) { pr("cut: нужен файл или конвейер\n"); g_status = 1; }
}

int trSet(const char* s, u32* out, int cap) {
    int n = 0;
    auto put = [&](u32 c) { if (n < cap) out[n++] = c; };
    while (*s) {
        if (s[0] == '[' && s[1] == ':') {
            const char* e = s + 2; while (*e && !(e[0] == ':' && e[1] == ']')) ++e;
            int l = (int)(e - s - 2);
            auto is = [&](const char* w) { return (int)strlen(w) == l && !strncmp(s + 2, w, (u64)l); };
            if (is("lower")) { for (u32 c = 'a'; c <= 'z'; ++c) put(c); for (u32 c = 0x430; c <= 0x44F; ++c) put(c); put(0x451); }
            else if (is("upper")) { for (u32 c = 'A'; c <= 'Z'; ++c) put(c); for (u32 c = 0x410; c <= 0x42F; ++c) put(c); put(0x401); }
            else if (is("digit")) { for (u32 c = '0'; c <= '9'; ++c) put(c); }
            else if (is("alpha")) { for (u32 c = 'A'; c <= 'Z'; ++c) put(c); for (u32 c = 'a'; c <= 'z'; ++c) put(c); for (u32 c = 0x410; c <= 0x44F; ++c) put(c); put(0x401); put(0x451); }
            else if (is("alnum")) { for (u32 c = '0'; c <= '9'; ++c) put(c); for (u32 c = 'A'; c <= 'Z'; ++c) put(c); for (u32 c = 'a'; c <= 'z'; ++c) put(c); for (u32 c = 0x410; c <= 0x44F; ++c) put(c); }
            else if (is("space")) { put(' '); put('\t'); put('\n'); put('\r'); put('\v'); put('\f'); }
            else if (is("blank")) { put(' '); put('\t'); }
            else if (is("punct")) { for (u32 c = 33; c < 127; ++c) if (!((c | 32) >= 'a' && (c | 32) <= 'z') && !(c >= '0' && c <= '9')) put(c); }
            else return -1;
            s = *e ? e + 2 : e;
            continue;
        }
        u32 c;
        if (*s == '\\' && s[1]) {
            ++s;
            c = *s == 'n' ? '\n' : *s == 't' ? '\t' : *s == 'r' ? '\r' : (u32)(u8)*s;
            ++s;
        } else s += dec8(s, c);
        if (*s == '-' && s[1]) {
            u32 d; ++s;
            if (*s == '\\' && s[1]) { ++s; d = *s == 'n' ? '\n' : *s == 't' ? '\t' : (u32)(u8)*s; ++s; }
            else s += dec8(s, d);
            if (d < c) return -1;
            for (u32 x = c; x <= d && n < cap; ++x) put(x);
            continue;
        }
        put(c);
    }
    return n;
}

void xTr() {
    bool del = false, squeeze = false, comp = false;
    Operands ops;
    bool help = false;
    bool ok = getopts("tr", "", nullptr, 0, ops, [&](char c, const char* lng, const char*) -> bool {
        if (lng) { if (streq(lng, "help")) { help = true; return true; } if (streq(lng, "delete")) { del = true; return true; } if (streq(lng, "squeeze-repeats")) { squeeze = true; return true; } if (streq(lng, "complement")) { comp = true; return true; } return false; }
        if (c == 'd') { del = true; return true; }
        if (c == 's') { squeeze = true; return true; }
        if (c == 'c' || c == 'C') { comp = true; return true; }
        return false;
    });
    if (help || (ok && (ops.n < 1 || (!del && !squeeze && ops.n < 2)))) {
        pr("tr [-d] [-s] [-c] НАБОР1 [НАБОР2]   заменить/удалить символы (только из конвейера)\n"
           "  Наборы: a-z, а-я, [:lower:] [:upper:] [:digit:] [:space:] [:alpha:] [:punct:], \\n \\t\n"
           "Примеры: echo Привет | tr '[:lower:]' '[:upper:]'   tr -d '\\r'   tr -s ' '\n");
        if (!help) g_status = 1;
        return;
    }
    if (!ok) { g_status = 1; return; }
    u32* s1 = static_cast<u32*>(heap::kmalloc(sizeof(u32) * 2048 * 2));
    if (!s1) return;
    u32* s2 = s1 + 2048;
    int n1 = trSet(ops.v[0], s1, 2048);
    int n2 = ops.n > 1 ? trSet(ops.v[1], s2, 2048) : 0;
    if (n1 < 0 || n2 < 0) { errMsg("tr", "неверный набор символов"); heap::kfree(s1); g_status = 1; return; }
    if (!g_stdin) { pr("tr работает с конвейером: команда | tr ...\n"); heap::kfree(s1); g_status = 1; return; }
    auto in1 = [&](u32 c) { bool f = false; for (int i = 0; i < n1; ++i) if (s1[i] == c) { f = true; break; } return f != comp; };
    auto in2 = [&](u32 c) { for (int i = 0; i < n2; ++i) if (s2[i] == c) return true; return false; };
    Str o;
    u32 prev = 0xFFFFFFFF;
    for (u64 i = 0; i < g_stdinLen;) {
        u32 c; i += (u64)dec8(g_stdin + i, c);
        u32 outc = c; bool keep = true;
        if (del) { if (in1(c)) keep = false; }
        else if (n2 && !comp) {
            for (int k = 0; k < n1; ++k) if (s1[k] == c) { outc = s2[k < n2 ? k : n2 - 1]; break; }
        } else if (n2 && comp && in1(c)) outc = s2[n2 - 1];
        if (keep && squeeze) {
            bool sq = (del || !n2) ? in1(outc) : in2(outc);
            if (del && n2) sq = in2(outc);
            if (sq && outc == prev) keep = false;
        }
        if (keep) { char b[4]; int bl = utf8enc(outc, b); o.add(b, bl); prev = outc; }
    }
    prN(o.c(), (u64)o.n);
    heap::kfree(s1);
}

void xXargs() {
    int maxArgs = 0, maxLines = 0; const char* repl = nullptr; bool trace = false, noEmpty = false;
    char delimC = 0; bool useDelim = false;
    Operands ops;
    bool ok = true, help = false;

    int i = 1;
    for (; i < g_argc && ok; ++i) {
        const char* a = g_argv[i];
        if (a[0] != '-' || !a[1]) break;
        if (streq(a, "--")) { ++i; break; }
        if (streq(a, "--help")) { help = true; continue; }
        char c = a[1];
        const char* val = a[2] ? a + 2 : nullptr;
        auto need = [&]() { if (!val && i + 1 < g_argc) val = g_argv[++i]; return val != nullptr; };
        switch (c) {
            case 'n': ok = need() && parseNum(val, maxArgs) && maxArgs > 0; break;
            case 'L': ok = need() && parseNum(val, maxLines) && maxLines > 0; break;
            case 'I': ok = need(); repl = val; maxLines = 1; break;
            case 'i': repl = val ? val : "{}"; maxLines = 1; break;
            case 'd': ok = need(); if (ok) { useDelim = true; delimC = (val[0] == '\\' && val[1] == 'n') ? '\n' : (val[0] == '\\' && val[1] == 't') ? '\t' : val[0]; } break;
            case '0': useDelim = true; delimC = 0; break;
            case 't': trace = true; break;
            case 'r': noEmpty = true; break;
            case 'P': need(); break;
            default: errMsg("xargs", "неизвестный ключ", a); ok = false;
        }
    }
    if (help) { pr("xargs [-n N] [-L N] [-I ЗАМЕНА] [-d С] [-0] [-t] [-r] [КОМАНДА [АРГ...]]\n  собрать вход в аргументы команды\nПример: find . -name '*.tmp' | xargs rm    ls | xargs -I {} echo файл: {}\n"); return; }
    if (!ok) { g_status = 1; return; }

    Str base;
    int nb = 0; int boff[32];
    if (i >= g_argc) { boff[nb++] = 0; base.adds("echo"); base.addc(0); }
    for (; i < g_argc && nb < 32; ++i) { boff[nb++] = base.n; base.adds(g_argv[i]); base.addc(0); }

    Str items; int ioff[1024]; int ni = 0; int lineOf[1024];
    const char* in = g_stdin ? g_stdin : "";
    u64 len = g_stdin ? g_stdinLen : 0;
    int line = 0;
    for (u64 p = 0; p < len && ni < 1024;) {
        if (useDelim) {
            u64 e = p; while (e < len && in[e] != delimC) ++e;
            if (e > p || delimC != '\n') { ioff[ni] = items.n; lineOf[ni] = line++; items.add(in + p, (int)(e - p)); items.addc(0); ++ni; }
            p = e + 1;
            continue;
        }
        if (in[p] == '\n') { ++line; ++p; continue; }
        if (in[p] == ' ' || in[p] == '\t' || in[p] == '\r') { ++p; continue; }
        if (repl) {
            u64 e = p; while (e < len && in[e] != '\n') ++e;
            ioff[ni] = items.n; lineOf[ni] = line; items.add(in + p, (int)(e - p)); items.addc(0); ++ni;
            p = e;
            continue;
        }
        ioff[ni] = items.n; lineOf[ni] = line;
        char q = 0;
        while (p < len && (q || (in[p] != ' ' && in[p] != '\t' && in[p] != '\n' && in[p] != '\r'))) {
            char ch = in[p++];
            if (q) { if (ch == q) q = 0; else items.addc(ch); continue; }
            if (ch == '\'' || ch == '"') { q = ch; continue; }
            if (ch == '\\' && p < len) { items.addc(in[p++]); continue; }
            items.addc(ch);
        }
        items.addc(0); ++ni;
    }
    if (!ni && noEmpty) return;
    int status = 0, runs = 0;
    int at = 0;
    do {
        const char* argv[96]; int argc = 0;
        Str tmp[32];
        int take;
        if (maxLines) { take = 0; int l0 = at < ni ? lineOf[at] : 0; while (at + take < ni && lineOf[at + take] < l0 + maxLines) ++take; }
        else take = maxArgs ? (ni - at < maxArgs ? ni - at : maxArgs) : ni - at;
        if (repl) {
            for (int k = 0; k < nb; ++k) {
                const char* b = base.c() + boff[k];
                int rl = (int)strlen(repl);
                for (int j = 0; b[j];) {
                    if (rl && !strncmp(b + j, repl, (u64)rl)) { for (int t = 0; t < take; ++t) { if (t) tmp[k].addc(' '); tmp[k].adds(items.c() + ioff[at + t]); } j += rl; }
                    else tmp[k].addc(b[j++]);
                }
                argv[argc++] = tmp[k].c();
            }
        } else {
            for (int k = 0; k < nb; ++k) argv[argc++] = base.c() + boff[k];
            for (int t = 0; t < take && argc < 96; ++t) argv[argc++] = items.c() + ioff[at + t];
        }
        if (trace) { for (int k = 0; k < argc; ++k) { if (k) prc(term::C_DIM, " "); prc(term::C_DIM, argv[k]); } prc(term::C_DIM, "\n"); }
        int st = runArgv(argc, argv);
        if (st) status = st > 125 ? st : 123;
        at += take;
        if (++runs > 1000) break;
        if (!take) break;
    } while (at < ni);
    g_status = status;
}

struct TestEval {
    const char** a; int n; int i = 0; bool bad = false;
    const char* cur() const { return i < n ? a[i] : nullptr; }
    bool primary() {
        const char* t = cur();
        if (!t) { bad = true; return false; }
        if (streq(t, "!")) { ++i; return !primary(); }
        if (streq(t, "(")) { ++i; bool v = orExpr(); if (!cur() || !streq(cur(), ")")) bad = true; else ++i; return v; }
        if (t[0] == '-' && t[1] && !t[2] && i + 1 < n && !isBinOp(a[i + 1])) {
            char op = t[1]; const char* x = a[i + 1];
            auto node = [&]() { return fs::lookup(x, g_cwd); };
            switch (op) {
                case 'z': i += 2; return !x[0];
                case 'n': i += 2; return x[0] != 0;
                case 'e': case 'r': case 'w': i += 2; return node() != nullptr;
                case 'f': { i += 2; fs::Node* f = node(); return f && !f->isDir; }
                case 'd': { i += 2; fs::Node* f = node(); return f && f->isDir; }
                case 's': { i += 2; fs::Node* f = node(); return f && !f->isDir && fs::sizeOf(f) > 0; }
                case 'x': { i += 2; fs::Node* f = node(); return f && !f->isDir; }
                default: break;
            }
        }
        if (i + 2 < n + 1 && i + 1 < n && isBinOp(a[i + 1]) && i + 2 < n) {
            const char* x = a[i]; const char* op = a[i + 1]; const char* y = a[i + 2];
            i += 3;
            if (streq(op, "=") || streq(op, "==")) return streq(x, y);
            if (streq(op, "!=")) return !streq(x, y);
            int p, q;
            if (!parseNum(x, p) || !parseNum(y, q)) { bad = true; return false; }
            if (streq(op, "-eq")) return p == q;
            if (streq(op, "-ne")) return p != q;
            if (streq(op, "-lt")) return p < q;
            if (streq(op, "-le")) return p <= q;
            if (streq(op, "-gt")) return p > q;
            if (streq(op, "-ge")) return p >= q;
            bad = true; return false;
        }
        ++i;
        return t[0] != 0;
    }
    static bool isBinOp(const char* s) {
        static const char* const B[] = { "=", "==", "!=", "-eq", "-ne", "-lt", "-le", "-gt", "-ge" };
        for (const char* b : B) if (streq(s, b)) return true;
        return false;
    }
    bool andExpr() { bool v = primary(); while (!bad && cur() && streq(cur(), "-a")) { ++i; bool w = primary(); v = v && w; } return v; }
    bool orExpr() { bool v = andExpr(); while (!bad && cur() && streq(cur(), "-o")) { ++i; bool w = andExpr(); v = v || w; } return v; }
};

void xTest() {
    const char* args[32]; int n = 0;
    bool two = streq(g_argv[0], "[["), bracket = two || streq(g_argv[0], "[");
    for (int i = 1; i < g_argc && n < 32; ++i) args[n++] = g_argv[i];
    if (bracket) {
        if (!n || !streq(args[n - 1], two ? "]]" : "]")) { errMsg("[", "нет закрывающей ]"); g_status = 2; return; }
        --n;
    }
    if (!n) { g_status = 1; return; }
    TestEval t{ args, n };
    bool v = t.orExpr();
    if (t.bad || t.i < n) { errMsg("test", "неверное выражение"); g_status = 2; return; }
    g_status = v ? 0 : 1;
}
void xTrue() { g_status = 0; }
void xFalse() { g_status = 1; }

void unescape(const char* s, Str& o, bool* stop = nullptr) {
    for (; *s; ++s) {
        if (*s != '\\' || !s[1]) { o.addc(*s); continue; }
        ++s;
        switch (*s) {
            case 'n': o.addc('\n'); break;
            case 't': o.addc('\t'); break;
            case 'r': o.addc('\r'); break;
            case 'a': o.addc('\a'); break;
            case 'e': o.addc(27); break;
            case '\\': o.addc('\\'); break;
            case '0': { int v = 0, k = 0; while (k < 3 && s[1] >= '0' && s[1] <= '7') { v = v * 8 + (*++s - '0'); ++k; } o.addc((char)v); break; }
            case 'c': if (stop) *stop = true; return;
            default: o.addc('\\'); o.addc(*s); break;
        }
    }
}

void xEcho() {
    bool noNl = false, esc = false;
    int from = 1;
    for (; from < g_argc; ++from) {
        const char* a = g_argv[from];
        if (a[0] != '-' || !a[1]) break;
        bool okFlag = true;
        for (int j = 1; a[j]; ++j) if (a[j] != 'n' && a[j] != 'e' && a[j] != 'E') okFlag = false;
        if (!okFlag) break;
        for (int j = 1; a[j]; ++j) { if (a[j] == 'n') noNl = true; else if (a[j] == 'e') esc = true; else esc = false; }
    }
    Str o;
    bool stop = false;
    for (int i = from; i < g_argc && !stop; ++i) {
        if (i > from) o.addc(' ');
        if (esc) unescape(g_argv[i], o, &stop); else o.adds(g_argv[i]);
    }
    if (!noNl && !stop) o.addc('\n');
    prN(o.c(), (u64)o.n);
}

void xPrintf() {
    if (g_argc < 2) { pr("printf ФОРМАТ [АРГУМЕНТ...]   %s %d %x %c %5.2s %% \\n\n"); g_status = 1; return; }
    Str fmt; unescape(g_argv[1], fmt);
    int ai = 2;
    Str o;
    do {
        bool used = false;
        for (int i = 0; i < fmt.n; ++i) {
            char c = fmt.d[i];
            if (c != '%') { o.addc(c); continue; }
            if (i + 1 < fmt.n && fmt.d[i + 1] == '%') { o.addc('%'); ++i; continue; }
            bool left = false, zero = false, plus = false;
            int j = i + 1;
            for (; j < fmt.n; ++j) { char f = fmt.d[j]; if (f == '-') left = true; else if (f == '0') zero = true; else if (f == '+') plus = true; else if (f == ' ') {} else break; }
            int width = 0, prec = -1;
            while (j < fmt.n && fmt.d[j] >= '0' && fmt.d[j] <= '9') width = width * 10 + (fmt.d[j++] - '0');
            if (j < fmt.n && fmt.d[j] == '.') { prec = 0; ++j; while (j < fmt.n && fmt.d[j] >= '0' && fmt.d[j] <= '9') prec = prec * 10 + (fmt.d[j++] - '0'); }
            if (j >= fmt.n) break;
            char conv = fmt.d[j];
            i = j;
            const char* arg = ai < g_argc ? g_argv[ai] : nullptr;
            if (arg) { ++ai; used = true; }
            Str field;
            if (conv == 's' || conv == 'b') {
                const char* v = arg ? arg : "";
                if (conv == 'b') unescape(v, field); else field.adds(v);
                if (prec >= 0) { int k = 0, cp = 0; while (k < field.n && cp < prec) { k += u8Len((u8)field.d[k]); ++cp; } field.n = k; field.d[k] = 0; }
            } else if (conv == 'c') { if (arg && arg[0]) field.add(arg, u8Len((u8)arg[0])); }
            else if (conv == 'd' || conv == 'i' || conv == 'u' || conv == 'x' || conv == 'X' || conv == 'o') {
                i64 v = 0; bool neg = false; const char* p = arg ? arg : "0";
                if (*p == '-') { neg = true; ++p; } else if (*p == '+') ++p;
                if (p[0] == '0' && (p[1] == 'x' || p[1] == 'X')) { p += 2; while (*p) { char h = *p++; int d = h >= '0' && h <= '9' ? h - '0' : (h | 32) >= 'a' && (h | 32) <= 'f' ? (h | 32) - 'a' + 10 : -1; if (d < 0) break; v = v * 16 + d; } }
                else while (*p >= '0' && *p <= '9') v = v * 10 + (*p++ - '0');
                if (arg && *p) { errMsg("printf", "не число", arg); }
                u64 uv = (u64)v; int base = conv == 'x' || conv == 'X' ? 16 : conv == 'o' ? 8 : 10;
                char t[32]; int q = 0;
                do { int dg = (int)(uv % (u64)base); t[q++] = (char)(dg < 10 ? '0' + dg : (conv == 'X' ? 'A' : 'a') + dg - 10); uv /= (u64)base; } while (uv);
                if (neg && v) field.addc('-'); else if (plus) field.addc('+');
                while (q) field.addc(t[--q]);
            } else { o.addc('%'); o.addc(conv); continue; }
            int cols = 0; for (int k = 0; k < field.n; ++k) if (((u8)field.d[k] & 0xC0) != 0x80) ++cols;
            int pad = width > cols ? width - cols : 0;
            if (!left) { bool num = conv != 's' && conv != 'c' && conv != 'b'; for (int k = 0; k < pad; ++k) o.addc(zero && num ? '0' : ' '); }
            o.add(field.c(), field.n);
            if (left) for (int k = 0; k < pad; ++k) o.addc(' ');
        }
        if (!used) break;
    } while (ai < g_argc);
    prN(o.c(), (u64)o.n);
}

void xBasename() {
    if (g_argc < 2) { pr("basename ПУТЬ [СУФФИКС]\n"); g_status = 1; return; }
    const char* p = g_argv[1];
    int l = (int)strlen(p);
    while (l > 1 && p[l - 1] == '/') --l;
    int s = l; while (s > 0 && p[s - 1] != '/') --s;
    int e = l;
    if (g_argc > 2) { int sl = (int)strlen(g_argv[2]); if (sl < e - s && !strncmp(p + e - sl, g_argv[2], (u64)sl)) e -= sl; }
    prN(p + s, (u64)(e - s)); pr("\n");
}
void xDirname() {
    if (g_argc < 2) { pr("dirname ПУТЬ\n"); g_status = 1; return; }
    const char* p = g_argv[1];
    int l = (int)strlen(p);
    while (l > 1 && p[l - 1] == '/') --l;
    while (l > 0 && p[l - 1] != '/') --l;
    while (l > 1 && p[l - 1] == '/') --l;
    if (!l) pr(p[0] == '/' ? "/" : "."); else prN(p, (u64)l);
    pr("\n");
}

void xRev() {
    bool ok = forInputs(0, [&](const char* d, u64 n) {
        forLines(d, n, [&](const char* s, int l) {
            Str o; o.reserve(l);
            int i = l;
            while (i > 0) { int k = i - 1; while (k > 0 && ((u8)s[k] & 0xC0) == 0x80) --k; o.add(s + k, i - k); i = k; }
            prN(o.c(), (u64)o.n); pr("\n");
        });
    });
    if (!ok) pr("rev ФАЙЛ  (или: команда | rev)\n");
}
void xTac() {
    bool ok = forInputs(0, [&](const char* d, u64 n) {
        u64 e = n;
        if (e && d[e - 1] == '\n') --e;
        while (true) {
            u64 s = e; while (s > 0 && d[s - 1] != '\n') --s;
            prN(d + s, e - s); pr("\n");
            if (!s) break;
            e = s - 1;
        }
    });
    if (!ok) pr("tac ФАЙЛ  (или: команда | tac)\n");
}

void xExport() {
    if (g_argc < 2) { for (int i = 0; i < g_nvars; ++i) if (g_vars[i].exported) { pr("export "); pr(g_vars[i].name); pr("=\""); pr(g_vars[i].val); pr("\"\n"); } return; }
    for (int i = 1; i < g_argc; ++i) {
        const char* a = g_argv[i];
        if (a[0] == '-' || a[0] == '+') continue;
        const char* eq = a; while (*eq && *eq != '=') ++eq;
        int nl = (int)(eq - a);
        if (!validVarName(a, nl)) { errMsg("export", "неверное имя", a); continue; }
        if (*eq) setVar(a, nl, eq + 1, true);
        else { Var* v = findVar(a, nl); if (v) v->exported = true; else setVar(a, nl, "", true); }
    }
}
void xUnset() { for (int i = 1; i < g_argc; ++i) unsetVar(g_argv[i]); }
void xEnv() {
    if (g_argc > 1 && (g_argv[1][0] == '-' || g_argv[1][0] == '+')) return;      // set -e, set -x: принимаю, но не слежу
    pr("HOME="); pr(g_home); pr("\nUSER="); pr(g_login); pr("\n");
    char p[256]; fs::pathOf(g_cwd, p, sizeof(p)); pr("PWD="); pr(p); pr("\nSHELL=/bin/ysh\n");
    bool all = streq(g_argv[0], "set");
    for (int i = 0; i < g_nvars; ++i) if (all || g_vars[i].exported) { pr(g_vars[i].name); pr("="); pr(g_vars[i].val); pr("\n"); }
}

const char* g_pos[10];
int g_npos = 0;
int g_scriptDepth = 0;

void xExit() {
    int code = g_lastStatus;
    if (g_argc > 1 && !parseNum(g_argv[1], code)) { errMsg("exit", "нужно число", g_argv[1]); code = 2; }
    if (g_scriptDepth > 0 || g_remote) g_exitReq = true;
    else pr("exit: закрыть терминал можно крестиком; в скрипте exit завершает скрипт\n");
    g_status = code;
}

void xSource() {
    if (g_argc < 2) { pr("sh ФАЙЛ [АРГУМЕНТЫ]  - выполнить команды из файла (# - комментарий)\n"); g_status = 1; return; }
    fs::Node* f = fs::resolve(g_argv[1], g_cwd);
    if (!f || f->isDir) { errMsg(g_argv[0], "нет такого файла", g_argv[1]); g_status = 127; return; }
    if (g_scriptDepth >= 16 || g_depth >= 16) { errMsg(g_argv[0], "слишком глубокая вложенность"); g_status = 1; return; }
    FileText t; if (!t.load(f)) { g_status = 1; return; }
    Str text; text.add(t.d, (int)t.n);

    Str argbuf; int aoff[10]; int na = 0;
    for (int i = 1; i < g_argc && na < 10; ++i) { aoff[na++] = argbuf.n; argbuf.adds(g_argv[i]); argbuf.addc(0); }
    const char* savePos[10]; int saveN = g_npos;
    for (int i = 0; i < 10; ++i) savePos[i] = g_pos[i];
    for (int i = 0; i < 10; ++i) g_pos[i] = i < na ? argbuf.c() + aoff[i] : nullptr;
    g_npos = na;
    ++g_scriptDepth;
    int st = 0;
    char at[256]; fs::pathOf(g_cwd, at, sizeof(at));
    bool own = streq(g_argv[0], "sh");                 // sh - отдельный запуск, source - в этом же терминале
    text.addc('\n');
    st = runLine(text.c());
    if (own) if (fs::Node* back = fs::resolve(at, nullptr)) g_cwd = back;
    --g_scriptDepth;
    g_exitReq = false;
    for (int i = 0; i < 10; ++i) g_pos[i] = savePos[i];
    g_npos = saveN;
    g_status = st;
}

template <typename F>
bool eachInput(const char* cmd, Operands& ops, F&& fn) {
    if (!ops.n) {
        if (!g_stdin) return false;
        fn(nullptr, g_stdin, g_stdinLen);
        return true;
    }
    for (int k = 0; k < ops.n; ++k) {
        if (streq(ops.v[k], "-")) { fn("-", g_stdin ? g_stdin : "", g_stdin ? g_stdinLen : 0); continue; }
        fs::Node* f = fs::resolve(ops.v[k], g_cwd);
        if (!f) { errMsg(cmd, "нет такого файла", ops.v[k]); continue; }
        if (f->isDir) { errMsg(cmd, "это папка", ops.v[k]); continue; }
        FileText t;
        if (!t.load(f)) { errMsg(cmd, "не читается", ops.v[k]); continue; }
        fn(ops.v[k], t.d, t.n);
    }
    return true;
}

void headTail(bool tail) {
    const char* cmd = tail ? "tail" : "head";
    int lines = 10, bytes = -1;
    bool fromStart = false, allBut = false, quiet = false, verbose = false;
    Operands ops;
    static const char* const LONGARG[] = { "lines", "bytes" };
    auto num = [&](const char* v, int& out) {
        if (*v == '+') { fromStart = true; ++v; }
        else if (*v == '-') { allBut = true; ++v; }
        return parseNum(v, out) && out >= 0;
    };
    bool ok = getopts(cmd, "nc", LONGARG, 2, ops, [&](char c, const char* lng, const char* val) -> bool {
        if (lng) {
            if (streq(lng, "lines")) return num(val, lines);
            if (streq(lng, "bytes")) return num(val, bytes);
            if (streq(lng, "quiet") || streq(lng, "silent")) { quiet = true; return true; }
            if (streq(lng, "verbose")) { verbose = true; return true; }
            return false;
        }
        switch (c) {
            case 'n': return num(val, lines);
            case 'c': return num(val, bytes);
            case '0': return parseNum(val, lines);
            case 'q': quiet = true; return true;
            case 'v': verbose = true; return true;
            default: return false;
        }
    });
    if (!ok) { g_status = 1; return; }
    bool headers = !quiet && (verbose || ops.n > 1);
    bool firstFile = true;
    bool any = eachInput(cmd, ops, [&](const char* name, const char* d, u64 n) {
        if (headers) { if (!firstFile) pr("\n"); prc(term::C_DIM, "==> "); prc(term::C_INFO, name ? name : "стандартный ввод"); prc(term::C_DIM, " <==\n"); }
        firstFile = false;
        if (bytes >= 0) {
            u64 b = (u64)bytes, from = 0, to = n;
            if (!tail) { if (allBut) to = n > b ? n - b : 0; else to = b < n ? b : n; }
            else { if (fromStart) from = b ? (b - 1 < n ? b - 1 : n) : 0; else from = n > b ? n - b : 0; }
            prN(d + from, to - from);
            return;
        }
        u64 total = 0;
        for (u64 i = 0; i < n; ++i) if (d[i] == '\n') ++total;
        if (n && d[n - 1] != '\n') ++total;
        u64 L = (u64)lines, from = 0, to = total;
        if (!tail) { if (allBut) to = total > L ? total - L : 0; else to = L < total ? L : total; }
        else { if (fromStart) from = L ? L - 1 : 0; else from = total > L ? total - L : 0; }
        u64 idx = 0;
        forLines(d, n, [&](const char* s, int l) { if (idx >= from && idx < to) { prN(s, (u64)l); pr("\n"); } ++idx; });
    });
    if (!any) { pr(tail ? "tail [-n N|+N] [-c N] ФАЙЛ...  (или: команда | tail)\n" : "head [-n N|-N] [-c N] ФАЙЛ...  (или: команда | head)\n"); g_status = 1; }
}
void xHeadCmd() { headTail(false); }
void xTail() { headTail(true); }

void xWc() {
    bool fl = false, fw = false, fc = false, fm = false, fL = false;
    Operands ops;
    bool ok = getopts("wc", "", nullptr, 0, ops, [&](char c, const char* lng, const char*) -> bool {
        if (lng) {
            if (streq(lng, "lines")) { fl = true; return true; }
            if (streq(lng, "words")) { fw = true; return true; }
            if (streq(lng, "bytes")) { fc = true; return true; }
            if (streq(lng, "chars")) { fm = true; return true; }
            if (streq(lng, "max-line-length")) { fL = true; return true; }
            return false;
        }
        switch (c) { case 'l': fl = true; return true; case 'w': fw = true; return true; case 'c': fc = true; return true; case 'm': fm = true; return true; case 'L': fL = true; return true; default: return false; }
    });
    if (!ok) { g_status = 1; return; }
    bool plain = fl || fw || fc || fm || fL;
    u64 tl = 0, tw = 0, tc = 0, tb = 0, tL = 0; int files = 0;
    auto line = [&](u64 L, u64 W, u64 C, u64 B, u64 ML, const char* name) {
        if (!plain) {
            prc(term::C_BOLD, "строк: "); prU64(L); prc(term::C_BOLD, "  слов: "); prU64(W);
            prc(term::C_BOLD, "  символов: "); prU64(C); prc(term::C_BOLD, "  байт: "); prU64(B);
            if (name) { pr("  "); prc(term::C_INFO, name); }
            pr("\n");
            return;
        }
        bool sp = false;
        auto out = [&](u64 v) { if (sp) pr(" "); prU64(v); sp = true; };
        if (fl) out(L);
        if (fw) out(W);
        if (fm) out(C);
        if (fc) out(B);
        if (fL) out(ML);
        if (name) { pr(" "); pr(name); }
        pr("\n");
    };
    bool any = eachInput("wc", ops, [&](const char* name, const char* d, u64 n) {
        u64 L = 0, W = 0, C = 0, ML = 0, cur = 0; bool inWord = false;
        for (u64 i = 0; i < n; ++i) {
            u8 c = (u8)d[i];
            if (c == '\n') { ++L; if (cur > ML) ML = cur; cur = 0; }
            if ((c & 0xC0) != 0x80) { ++C; if (c != '\n') ++cur; }
            bool space = c == ' ' || c == '\n' || c == '\t' || c == '\r';
            if (!space && !inWord) { ++W; inWord = true; } else if (space) inWord = false;
        }
        if (cur > ML) ML = cur;
        if (!plain && n && d[n - 1] != '\n') ++L;
        line(L, W, C, n, ML, name);
        tl += L; tw += W; tc += C; tb += n; if (ML > tL) tL = ML;
        ++files;
    });
    if (!any) { pr("wc [-l] [-w] [-c] [-m] [-L] ФАЙЛ...  (или: команда | wc -l)\n"); g_status = 1; return; }
    if (files > 1) line(tl, tw, tc, tb, tL, plain ? "итого" : "(итого)");
}

struct SortKey { int f1 = 0, f2 = 0; };
struct Sorter {
    bool rev = false, num = false, human = false, uniq = false, fold = false, blanks = false, check = false;
    char delim = 0;
    SortKey keys[8]; int nk = 0;
    struct Line { const char* s; int l; };

    void field(const char* s, int l, int f, int& a, int& b) const {
        int i = 0, k = 1;
        if (delim) {
            while (k < f && i < l) { if (s[i] == delim) ++k; ++i; }
            if (k < f) { a = b = l; return; }
            a = i; while (i < l && s[i] != delim) ++i; b = i;
            return;
        }
        for (;;) {
            int st = i;
            while (i < l && (s[i] == ' ' || s[i] == '\t')) ++i;
            if (k == f) { a = blanks ? i : st; while (i < l && s[i] != ' ' && s[i] != '\t') ++i; b = i; return; }
            while (i < l && s[i] != ' ' && s[i] != '\t') ++i;
            if (i >= l) { a = b = l; return; }
            ++k;
        }
    }
    void keyRange(const Line& x, const SortKey& k, int& a, int& b) const {
        if (!k.f1) { a = 0; b = x.l; return; }
        int a1, b1; field(x.s, x.l, k.f1, a1, b1);
        a = a1;
        if (k.f2) { int a2, b2; field(x.s, x.l, k.f2, a2, b2); b = b2 > a ? b2 : a; } else b = x.l;
    }
    static i64 numOf(const char* s, int l, bool human) {
        int i = 0; while (i < l && (s[i] == ' ' || s[i] == '\t')) ++i;
        bool neg = false; if (i < l && (s[i] == '-' || s[i] == '+')) neg = s[i++] == '-';
        i64 ip = 0, fp = 0; int fd = 0;
        while (i < l && s[i] >= '0' && s[i] <= '9') { if (ip < (1ll << 40)) ip = ip * 10 + (s[i] - '0'); ++i; }
        if (i < l && (s[i] == '.' || s[i] == ',')) { ++i; while (i < l && s[i] >= '0' && s[i] <= '9') { if (fd < 6) { fp = fp * 10 + (s[i] - '0'); ++fd; } ++i; } }
        while (fd < 6) { fp *= 10; ++fd; }
        i64 v = ip * 1000000 + fp;
        if (human && i < l) {
            char u = s[i];
            int sh = (u == 'K' || u == 'k') ? 1 : u == 'M' ? 2 : u == 'G' ? 3 : u == 'T' ? 4 : 0;
            if (u == (char)0xD0 && i + 1 < l) { u8 c2 = (u8)s[i + 1]; sh = c2 == 0x9A ? 1 : c2 == 0x9C ? 2 : c2 == 0x93 ? 3 : 0; }
            for (int k = 0; k < sh; ++k) v = v > (1ll << 52) ? v : v * 1024;
        }
        return neg ? -v : v;
    }
    static u32 ordCp(u32 c, bool fold) {
        if (fold) c = lowerCp(c);
        if (c == 0x451) return 0x435 * 2 + 1;
        if (c == 0x401) return 0x415 * 2 + 1;
        return c * 2;
    }
    int cmpStr(const char* a, int al, const char* b, int bl) const {
        int i = 0, j = 0;
        while (i < al && j < bl) {
            u32 x, y; int lx = dec8(a + i, x), ly = dec8(b + j, y);
            u32 ox = ordCp(x, fold), oy = ordCp(y, fold);
            if (ox != oy) return ox < oy ? -1 : 1;
            i += lx; j += ly;
        }
        return (al - i) > 0 ? 1 : (bl - j) > 0 ? -1 : 0;
    }
    int cmp(const Line& x, const Line& y) const {
        SortKey whole;
        int n = nk ? nk : 1;
        for (int k = 0; k < n; ++k) {
            const SortKey& key = nk ? keys[k] : whole;
            int xa, xb, ya, yb;
            keyRange(x, key, xa, xb); keyRange(y, key, ya, yb);
            int c;
            if (num || human) { i64 p = numOf(x.s + xa, xb - xa, human), q = numOf(y.s + ya, yb - ya, human); c = p < q ? -1 : p > q; }
            else c = cmpStr(x.s + xa, xb - xa, y.s + ya, yb - ya);
            if (c) return rev ? -c : c;
        }
        if (uniq) return 0;

        int c = cmpStr(x.s, x.l, y.s, y.l);
        return rev ? -c : c;
    }
};

void xSort() {
    Sorter so;
    const char* outFile = nullptr;
    Operands ops;
    static const char* const LONGARG[] = { "key", "field-separator", "output" };
    bool ok = getopts("sort", "kto", LONGARG, 3, ops, [&](char c, const char* lng, const char* val) -> bool {
        if (lng) {
            if (streq(lng, "reverse")) c = 'r'; else if (streq(lng, "numeric-sort")) c = 'n'; else if (streq(lng, "unique")) c = 'u';
            else if (streq(lng, "ignore-case")) c = 'f'; else if (streq(lng, "human-numeric-sort")) c = 'h'; else if (streq(lng, "key")) c = 'k';
            else if (streq(lng, "field-separator")) c = 't'; else if (streq(lng, "output")) c = 'o'; else if (streq(lng, "ignore-leading-blanks")) c = 'b';
            else return false;
        }
        switch (c) {
            case 'r': so.rev = true; return true;
            case 'n': so.num = true; return true;
            case 'g': so.num = true; return true;
            case 'h': so.human = true; return true;
            case 'u': so.uniq = true; return true;
            case 'f': so.fold = true; return true;
            case 'b': so.blanks = true; return true;
            case 's': case 'V': case 'd': return true;
            case 'c': so.check = true; return true;
            case 't': so.delim = val[0] == '\\' && val[1] == 't' ? '\t' : val[0]; return true;
            case 'o': outFile = val; return true;
            case 'k': {
                if (so.nk >= 8) return false;
                SortKey& k = so.keys[so.nk++];
                const char* p = val;
                while (*p >= '0' && *p <= '9') k.f1 = k.f1 * 10 + (*p++ - '0');
                while (*p && *p != ',') { if (*p == 'n') so.num = true; else if (*p == 'r') so.rev = true; else if (*p == 'f') so.fold = true; else if (*p == 'h') so.human = true; ++p; }
                if (*p == ',') { ++p; while (*p >= '0' && *p <= '9') k.f2 = k.f2 * 10 + (*p++ - '0'); while (*p) { if (*p == 'n') so.num = true; else if (*p == 'r') so.rev = true; ++p; } }
                return k.f1 > 0;
            }
            default: return false;
        }
    });
    if (!ok) { g_status = 2; return; }

    Str all;
    bool any = eachInput("sort", ops, [&](const char*, const char* d, u64 n) { all.add(d, (int)n); if (n && d[n - 1] != '\n') all.addc('\n'); });
    if (!any) { pr("sort [-r -n -h -u -f -b] [-k N[,M]] [-t С] [-o ФАЙЛ] ФАЙЛ...  (или: команда | sort)\n"); g_status = 2; return; }
    int cnt = 0;
    for (int i = 0; i < all.n; ++i) if (all.d[i] == '\n') ++cnt;
    Sorter::Line* a = static_cast<Sorter::Line*>(heap::kmalloc(sizeof(Sorter::Line) * (u64)(cnt + 1) * 2));
    if (!a) { errMsg("sort", "мало памяти"); g_status = 2; return; }
    Sorter::Line* tmp = a + cnt + 1;
    int n = 0;
    for (int i = 0; i < all.n;) { int e = i; while (e < all.n && all.d[e] != '\n') ++e; a[n++] = { all.d + i, e - i }; i = e + 1; }
    if (so.check) {
        for (int i = 1; i < n; ++i) if (so.cmp(a[i - 1], a[i]) > 0) { pr("sort: не по порядку: "); prN(a[i].s, (u64)a[i].l); pr("\n"); heap::kfree(a); g_status = 1; return; }
        heap::kfree(a); return;
    }

    for (int w = 1; w < n; w *= 2) {
        for (int lo = 0; lo < n; lo += 2 * w) {
            int mid = lo + w < n ? lo + w : n, hi = lo + 2 * w < n ? lo + 2 * w : n;
            int i = lo, j = mid, k = lo;
            while (i < mid && j < hi) tmp[k++] = so.cmp(a[j], a[i]) < 0 ? a[j++] : a[i++];
            while (i < mid) tmp[k++] = a[i++];
            while (j < hi) tmp[k++] = a[j++];
        }
        for (int i = 0; i < n; ++i) a[i] = tmp[i];
    }
    Str out;
    for (int i = 0; i < n; ++i) {
        if (so.uniq && i && so.cmp(a[i - 1], a[i]) == 0) continue;
        out.add(a[i].s, a[i].l); out.addc('\n');
    }
    heap::kfree(a);
    if (outFile) {
        if (!g_root && !g_rootShell && denyPath(outFile, "sort -o")) return;
        fs::Node* f = fs::resolve(outFile, g_cwd);
        if (!f) { fs::Node* parent; const char* name; if (splitPath(outFile, parent, name)) f = fs::createFile(parent, name); }
        if (!f || f->isDir) { errMsg("sort", "не могу записать", outFile); g_status = 2; return; }
        fs::write(f, out.c(), (u64)out.n, false);
    } else prN(out.c(), (u64)out.n);
}

void xUniq() {
    bool cnt = false, dupOnly = false, uniqOnly = false, icase = false;
    int skipF = 0, skipC = 0;
    Operands ops;
    bool ok = getopts("uniq", "fs", nullptr, 0, ops, [&](char c, const char* lng, const char* val) -> bool {
        if (lng) { if (streq(lng, "count")) c = 'c'; else if (streq(lng, "repeated")) c = 'd'; else if (streq(lng, "unique")) c = 'u'; else if (streq(lng, "ignore-case")) c = 'i'; else return false; }
        switch (c) {
            case 'c': cnt = true; return true;
            case 'd': dupOnly = true; return true;
            case 'u': uniqOnly = true; return true;
            case 'i': icase = true; return true;
            case 'f': return parseNum(val, skipF);
            case 's': return parseNum(val, skipC);
            default: return false;
        }
    });
    if (!ok) { g_status = 1; return; }
    auto keyOf = [&](const char* s, int l, int& a) {
        int i = 0;
        for (int f = 0; f < skipF; ++f) { while (i < l && (s[i] == ' ' || s[i] == '\t')) ++i; while (i < l && s[i] != ' ' && s[i] != '\t') ++i; }
        for (int c = 0; c < skipC && i < l; ++c) i += u8Len((u8)s[i]);
        a = i < l ? i : l;
    };
    auto same = [&](const char* x, int xl, const char* y, int yl) {
        int xa, ya; keyOf(x, xl, xa); keyOf(y, yl, ya);
        x += xa; xl -= xa; y += ya; yl -= ya;
        if (!icase) return xl == yl && !strncmp(x, y, (u64)xl);
        int i = 0, j = 0;
        while (i < xl && j < yl) { u32 a, b; i += dec8(x + i, a); j += dec8(y + j, b); if (lowerCp(a) != lowerCp(b)) return false; }
        return i == xl && j == yl;
    };
    const char* prev = nullptr; int pl = 0, rep = 0;
    auto flush = [&]() {
        if (!prev) return;
        if ((dupOnly && rep < 2) || (uniqOnly && rep > 1)) return;
        if (cnt) { char b[12]; int v = rep, k = 0; char t[12]; int q = 0; do { t[q++] = (char)('0' + v % 10); v /= 10; } while (v); for (int i = q; i < 7; ++i) b[k++] = ' '; while (q) b[k++] = t[--q]; b[k] = 0; pr(b); pr(" "); }
        prN(prev, (u64)pl); pr("\n");
    };
    Str keep;
    bool any = eachInput("uniq", ops, [&](const char*, const char* d, u64 n) {
        forLines(d, n, [&](const char* s, int l) {
            if (prev && same(prev, pl, s, l)) { ++rep; return; }
            flush();
            prev = s; pl = l; rep = 1;
        });
        flush(); prev = nullptr;
    });
    if (!any) { pr("uniq [-c] [-d] [-u] [-i] [-f N] [-s N] ФАЙЛ  (или: команда | sort | uniq -c)\n"); g_status = 1; }
}
