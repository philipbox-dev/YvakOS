// ЫвакОС - сценарии: for, while, until, if, case, функции, { }, <<КОНЕЦ, break, continue,
// return, read, shift. Простые команды с конвейерами выполняет runSimple (shell_exec.inc).
//
// Текст читается подряд, дерева нет. Тело цикла выполняется возвратом к его началу, а
// невыбранная ветка проходится тем же разбором с run = false.

enum LoopCtl { LC_NONE, LC_BREAK, LC_CONTINUE };
int  g_loopCtl = LC_NONE, g_loopN = 0;      // break 2: из скольких циклов выйти
int  g_loopDepth = 0, g_funcDepth = 0;
bool g_returnReq = false;
struct ScriptIn { const char* d; u64 n, at; };
ScriptIn* g_scriptIn = nullptr;             // вход цикла "... | while read x" и "done < файл"

struct Func { char name[48]; char* text; };
Func g_funcs[64];
int  g_nfuncs = 0;

Func* findFunc(const char* name) { for (int i = 0; i < g_nfuncs; ++i) if (streq(g_funcs[i].name, name)) return &g_funcs[i]; return nullptr; }

class Script {
public:
    Script(const char* s, int n) : s_(s), n_(n) {}
    int run() {
        int st = list(nullptr, true, g_lastStatus);
        if (!err_ && i_ < n_ && !stopped()) error("лишнее слово", i_);
        if (err_) { prc(term::C_ERROR, "ошибка разбора: "); prc(term::C_ERROR, err_); prc(term::C_ERROR, "\n"); return g_lastStatus = 2; }
        return st;
    }

private:
    const char* s_; int n_, i_ = 0; const char* err_ = nullptr; char errBuf_[96];

    static bool stopped() { return g_cancel || g_exitReq || g_returnReq || g_loopCtl; }
    char at(int i) const { return i < n_ ? s_[i] : 0; }
    static bool wordEnd(char c) { return !c || c == ' ' || c == '\t' || c == '\n' || c == '\r' || c == ';' || c == '|' || c == '&' || c == '<' || c == '>' || c == '(' || c == ')'; }
    bool isWord(int i, const char* w) const { int l = (int)strlen(w); return i + l <= n_ && !strncmp(s_ + i, w, (u64)l) && wordEnd(at(i + l)); }
    void error(const char* what, int i) { if (err_) return; char w[32]; int k = 0; while (k < 30 && !wordEnd(at(i + k))) { w[k] = at(i + k); ++k; } w[k] = 0; if (k) sf(errBuf_, sizeof(errBuf_), "%s: %s", what, w); else sf(errBuf_, sizeof(errBuf_), "%s", what); err_ = errBuf_; }

    void blanks() { while (at(i_) == ' ' || at(i_) == '\t' || at(i_) == '\r' || (at(i_) == '\\' && at(i_ + 1) == '\n')) i_ += at(i_) == '\\' ? 2 : 1; }
    void gaps() {                        // пробелы, строки, ';' и примечания
        for (;;) {
            blanks();
            if (at(i_) == '#') { while (i_ < n_ && s_[i_] != '\n') ++i_; continue; }
            if (at(i_) == '\n' || (at(i_) == ';' && at(i_ + 1) != ';')) { ++i_; continue; }
            return;
        }
    }
    // Пропустить кавычки, $( ) и ${ } начиная с i. Возвращает место после.
    int quoted(int i) const {
        char c = at(i);
        if (c == '\\') return i + 2;
        if (c == '\'') { ++i; while (i < n_ && s_[i] != '\'') ++i; return i + 1; }
        if (c == '"') { ++i; while (i < n_ && s_[i] != '"') i = s_[i] == '\\' ? i + 2 : s_[i] == '$' && (at(i + 1) == '(' || at(i + 1) == '{') ? quoted(i) : i + 1; return i + 1; }
        if (c == '$' && (at(i + 1) == '(' || at(i + 1) == '{')) {
            char open = at(i + 1), close = open == '(' ? ')' : '}'; int d = 1; i += 2;
            while (i < n_ && d) { char q = s_[i]; if (q == open) { ++d; ++i; } else if (q == close) { --d; ++i; } else if (q == '\\' || q == '\'' || q == '"' || (q == '$' && (at(i + 1) == '(' || at(i + 1) == '{'))) i = quoted(i); else ++i; }
            return i;
        }
        return i + 1;
    }
    bool compoundAt(int i) const { static const char* const W[] = { "for", "while", "until", "if", "case", "{" }; for (const char* w : W) if (isWord(i, w)) return true; return false; }
    bool stopAt(const char* const* stops) const { if (stops) for (; *stops; ++stops) if ((*stops)[0] == ';' ? at(i_) == ';' && at(i_ + 1) == ';' : isWord(i_, *stops)) return true; return false; }
    bool expect(const char* w) { gaps(); if (!isWord(i_, w)) { sf(errBuf_, sizeof(errBuf_), "не хватает %s", w); if (!err_) err_ = errBuf_; return false; } i_ += (int)strlen(w); return true; }

    int list(const char* const* stops, bool run, int st) {
        while (!err_) {
            gaps();
            if (i_ >= n_ || stopAt(stops)) return st;
            if (at(i_) == ';' || at(i_) == ')') { if (stops) error("не на месте", i_); return st; }
            if (run && stopped()) run = false;            // дочитать до конца блока, не выполняя
            int was = i_;
            st = statement(run, st);
            if (i_ == was && !err_) { error("не понимаю", i_); return st; }
            if (run) g_lastStatus = st;
        }
        return st;
    }

    int statement(bool run, int st) {
        static const char* const STRAY[] = { "do", "done", "then", "else", "elif", "fi", "esac", "}" };
        for (const char* w : STRAY) if (isWord(i_, w)) { error("не на месте", i_); return 2; }
        if (isWord(i_, "!")) { ++i_; blanks(); int r = statement(run, st); return run ? !r : st; }
        if (isWord(i_, "function")) { i_ += 8; blanks(); }
        if (defineFunc(run)) return 0;
        if (compoundAt(i_)) return compound(run, st, nullptr);
        return simple(run, st);
    }

    bool defineFunc(bool run) {
        int i = i_, l = 0; char name[48];
        while (l < 47 && !wordEnd(at(i)) && at(i) != '=' && at(i) != '"' && at(i) != '\'' && at(i) != '$') name[l++] = s_[i++];
        name[l] = 0;
        while (at(i) == ' ') ++i;
        if (!l || at(i) != '(') return false;
        ++i; while (at(i) == ' ') ++i;
        if (at(i) != ')') return false;
        i_ = i + 1; gaps();
        if (!isWord(i_, "{")) { error("у функции нет тела { }", i_); return true; }
        int from = i_; compoundBody(false, 0);
        if (err_ || !run) return true;
        Func* f = findFunc(name);
        if (!f) { if (g_nfuncs >= 64) { error("слишком много функций", from); return true; } f = &g_funcs[g_nfuncs++]; strcpyN(f->name, name, sizeof(f->name)); f->text = nullptr; }
        char* t = static_cast<char*>(heap::kmalloc((u64)(i_ - from) + 1)); if (!t) return true;
        memcpy(t, s_ + from, (u64)(i_ - from)); t[i_ - from] = 0;
        // Старый текст не освобождаем, если функция сейчас выполняется: она может переопределять себя.
        if (f->text && !g_funcDepth) heap::kfree(f->text);
        f->text = t;
        return true;
    }

    // Простая команда: до ';', конца строки или до составной после | && ||.
    int simple(bool run, int st) {
        int from = i_, i = i_; bool word = false; int here = -1;
        while (i < n_) {
            char c = s_[i];
            if (c == '\\' && at(i + 1) == '\n') { i += 2; continue; }
            if (c == '\n' || c == ';' || c == ')') break;
            if (c == '#' && !word) { while (i < n_ && s_[i] != '\n') ++i; break; }
            if (c == '<' && at(i + 1) == '<' && at(i + 2) != '<' && here < 0) { here = i; i += 2; word = false; continue; }
            if (c == '|' || (c == '&' && at(i + 1) == '&')) {
                int op = i; bool dbl = at(i + 1) == c; i += dbl ? 2 : 1;
                int save = i_; i_ = i; gaps(); i = i_; i_ = save;                 // после оператора можно переносить строку
                if (compoundAt(i)) { i_ = i; return joined(from, op, dbl ? c : '-', run, st); }
                word = false; continue;
            }
            if (c == '\\' || c == '\'' || c == '"' || c == '$') { i = quoted(i); word = true; continue; }
            word = !(c == ' ' || c == '\t'); ++i;
        }
        if (i > n_) i = n_;
        i_ = i;
        Str cmd; ScriptIn in{}; Str body;
        for (int k = from; k < i; ++k) { if (s_[k] == '\\' && at(k + 1) == '\n') { cmd.addc(' '); ++k; } else cmd.addc(s_[k] == '\n' ? ' ' : s_[k]); }
        if (here >= 0) heredoc(here - from, cmd, body);
        if (!run || err_) return st;
        ScriptIn* save = g_scriptIn;
        const char* one = g_hereIn; u64 oneN = g_hereInLen;
        if (here >= 0) { in = { body.c(), (u64)body.n, 0 }; g_scriptIn = &in; g_hereIn = body.c(); g_hereInLen = (u64)body.n; }
        int r = runSimple(cmd.c());
        g_hereIn = one; g_hereInLen = oneN; g_scriptIn = save;
        return r;
    }

    // <<КОНЕЦ: тело начинается со следующей строки. at - место "<<" в cmd.
    void heredoc(int at0, Str& cmd, Str& body) {
        int k = at0 + 2; bool tabs = cmd.d[k] == '-'; if (tabs) ++k;
        while (cmd.d[k] == ' ') ++k;
        char end[64]; int l = 0; bool raw = false;
        while (cmd.d[k] && !(wordEnd(cmd.d[k])) && l < 63) { char c = cmd.d[k++]; if (c == '\'' || c == '"' || c == '\\') raw = true; else end[l++] = c; }
        end[l] = 0;
        for (int q = at0; q < k; ++q) cmd.d[q] = ' ';
        int p = i_; while (p < n_ && s_[p] != '\n') ++p;
        // Остаток строки после ';' сюда не попадёт: <<КОНЕЦ ставят последним.
        int head = p; ++p; Str text; bool found = false;
        while (p < n_) {
            int e = p; while (e < n_ && s_[e] != '\n') ++e;
            int b = p; if (tabs) while (b < e && s_[b] == '\t') ++b;
            int w = e; if (w > b && s_[w - 1] == '\r') --w;
            if (w - b == l && !strncmp(s_ + b, end, (u64)l)) { p = e; found = true; break; }
            text.add(s_ + b, e - b); text.addc('\n'); p = e + 1;
        }
        if (!found) { sf(errBuf_, sizeof(errBuf_), "не найден конец %s", end); err_ = errBuf_; return; }
        (void)head; i_ = p;
        if (raw) { body.add(text.c(), text.n); return; }
        // Подставить $имя и $(команду): как в двойных кавычках, но сами кавычки обычные.
        Str q; q.addc('"'); for (int j = 0; j < text.n; ++j) { if (text.d[j] == '"') q.addc('\\'); q.addc(text.d[j]); } q.addc('"');
        Args a; expandWord(q.c(), a, false);
        for (int j = 0; j < a.n; ++j) body.adds(a.at(j));
    }

    // "левая часть | while ..." и "левая часть && { ...; }". Стоим на начале составной.
    int joined(int from, int op, char kind, bool run, int st) {
        Str left; left.add(s_ + from, op - from);
        if (!run) return compound(false, st, nullptr);
        if (kind != '-') { int r = runSimple(left.c()); g_lastStatus = r; bool go = kind == '&' ? r == 0 : r != 0; int c = compound(go && !stopped(), r, nullptr); return go ? c : r; }
        Sink cap; Sink* out = g_out; g_out = &cap; runSimple(left.c()); g_out = out;
        ScriptIn in{ cap.d ? cap.d : "", cap.n, 0 };
        int r = compound(true, st, &in);
        sinkFree(cap);
        return r;
    }

    // Составная команда с хвостом: "done | sort", "fi > файл", "done < файл && ...".
    int compound(bool run, int st, ScriptIn* in) {
        int from = i_; compoundBody(false, st);
        if (err_) return 2;
        int end = i_; blanks();
        int tail = i_, p = i_;
        while (p < n_ && s_[p] != '\n' && s_[p] != ';' && s_[p] != ')' && !(s_[p] == '#' && (p == tail || s_[p - 1] == ' '))) p = s_[p] == '\\' || s_[p] == '\'' || s_[p] == '"' || s_[p] == '$' ? quoted(p) : p + 1;
        if (p > n_) p = n_;
        if (p == tail) { i_ = end; if (!run) return st; i_ = from; int r = withInput(in, st); i_ = end; return r; }
        Str rest; rest.add(s_ + tail, p - tail);
        const char* t = rest.c();
        if (t[0] != '|' && t[0] != '>' && t[0] != '<' && t[0] != '&' && !(t[0] == '2' && t[1] == '>')) { error("лишнее после блока", tail); return 2; }
        // За хвостом может стоять ещё один блок: "done | while read x; do ... done".
        int after = p, q = tail;
        for (; q < p; ++q) { if (s_[q] != '|' && s_[q] != '&') continue; int z = q; while (z < p && (s_[z] == '|' || s_[z] == '&')) ++z; while (at(z) == ' ') ++z; if (compoundAt(z)) { i_ = z; compoundBody(false, 0); while (i_ < n_ && s_[i_] != '\n' && s_[i_] != ';') i_ = quoted(i_); after = i_ > n_ ? n_ : i_; break; } }
        if (after != p) { rest.clear(); rest.add(s_ + tail, after - tail); t = rest.c(); }
        if (!run) { i_ = after; return st; }

        Str file; ScriptIn fin{};
        while (t[0] == '<') {
            ++t; while (*t == ' ') ++t;
            Str name; while (*t && *t != ' ' && *t != '|' && *t != '>' && *t != '&') name.addc(*t++);
            while (*t == ' ') ++t;
            Args a; expandWord(name.c(), a); FileText ft; fs::Node* f = a.n ? fs::resolve(a.at(0), g_cwd) : nullptr;
            if (!f || f->isDir || !ft.load(f)) { prc(term::C_ERROR, a.n ? a.at(0) : "<"); prc(term::C_ERROR, ": нет такого файла\n"); i_ = after; return 1; }
            file.clear(); file.add(ft.d, (int)ft.n); fin = { file.c(), (u64)file.n, 0 }; in = &fin;
        }
        int r; i_ = from;
        if (!*t || (t[0] == '&' && t[1] == '&') || (t[0] == '|' && t[1] == '|')) {
            r = withInput(in, st); g_lastStatus = r;
            if (*t && !stopped() && (t[0] == '&') == (r == 0)) { Script more(t + 2, (int)strlen(t + 2)); r = more.run(); }
        } else {
            Sink cap, errs; Sink* out = g_out; Sink* e = g_err; bool quiet = t[0] == '2';
            if (quiet) g_err = &errs; else g_out = &cap;
            r = withInput(in, st); g_out = out; g_err = e;
            Str cat; cat.adds("cat "); cat.adds(quiet ? t + 1 : t);              // 2> файл пишется как > файл
            Sink& got = quiet ? errs : cap; const char* one = g_hereIn; u64 oneN = g_hereInLen;
            g_hereIn = got.d ? got.d : ""; g_hereInLen = got.n;
            Script more(cat.c(), cat.n); int m = more.run(); if (!quiet) r = m;
            g_hereIn = one; g_hereInLen = oneN;
            sinkFree(cap); sinkFree(errs);
        }
        i_ = after;
        return r;
    }
    int withInput(ScriptIn* in, int st) { ScriptIn* save = g_scriptIn; if (in) g_scriptIn = in; int r = compoundBody(true, st); g_scriptIn = save; return r; }

    // Тело цикла кончилось: продолжать ли следующий круг.
    static bool nextRound() {
        if (g_cancel || g_exitReq || g_returnReq) return false;
        if (!g_loopCtl) return true;
        if (g_loopN > 1) { --g_loopN; return false; }
        bool go = g_loopCtl == LC_CONTINUE; g_loopCtl = LC_NONE;
        return go;
    }

    int compoundBody(bool run, int st) {
        if (isWord(i_, "{")) { static const char* const E[] = { "}", nullptr }; ++i_; int r = list(E, run, 0); if (!expect("}")) return 2; return run ? r : st; }
        if (isWord(i_, "if")) return ifBody(run, st);
        if (isWord(i_, "for")) return forBody(run, st);
        if (isWord(i_, "case")) return caseBody(run, st);
        bool until = isWord(i_, "until"); i_ += 5;
        static const char* const D[] = { "do", nullptr }; static const char* const E[] = { "done", nullptr };
        int cond = i_, r = 0; if (run) ++g_loopDepth;
        for (;;) {
            i_ = cond; int c = list(D, run, 0); if (!expect("do")) break;
            bool go = run && !stopped() && (c == 0) != until;
            int b = list(E, go, 0); if (!expect("done")) break;
            if (!go) break;
            r = b;
            if (!nextRound()) break;
            sched::yield();
        }
        if (run) { --g_loopDepth; }
        return err_ ? 2 : run ? r : st;
    }

    int ifBody(bool run, int st) {
        static const char* const T[] = { "then", nullptr }; static const char* const E[] = { "elif", "else", "fi", nullptr };
        bool done = false; int r = 0; i_ += 2;
        for (;;) {
            int c = list(T, run && !done, 0); if (!expect("then")) return 2;
            bool go = run && !done && c == 0 && !stopped();
            int b = list(E, go, 0); if (go) { r = b; done = true; }
            if (err_) return 2;
            if (isWord(i_, "elif")) { i_ += 4; continue; }
            if (isWord(i_, "else")) { static const char* const F[] = { "fi", nullptr }; i_ += 4; bool g = run && !done && !stopped(); b = list(F, g, 0); if (g) r = b; }
            if (!expect("fi")) return 2;
            return run ? r : st;
        }
    }

    int forBody(bool run, int st) {
        i_ += 3; blanks(); char name[32]; int l = 0;
        while (!wordEnd(at(i_)) && l < 31) name[l++] = s_[i_++];
        name[l] = 0;
        if (!validVarName(name, l)) { error("после for нужно имя", i_); return 2; }
        gaps(); Args words;
        if (isWord(i_, "in")) {
            i_ += 2;
            for (;;) {
                blanks(); char c = at(i_);
                if (!c || c == '\n' || c == ';') break;
                if (c == '|' || c == '&' || c == '<' || c == '>' || c == '(' || c == ')') { error("не на месте", i_); return 2; }
                int b = i_; while (i_ < n_ && !wordEnd(at(i_))) i_ = quoted(i_);
                if (i_ > n_) i_ = n_;
                if (run) { Str w; w.add(s_ + b, i_ - b); braceExpand(w.c(), words); }
            }
        } else if (run) for (int k = 1; k < g_npos; ++k) if (g_pos[k]) words.add(g_pos[k], (int)strlen(g_pos[k]));
        if (!expect("do")) return 2;
        static const char* const E[] = { "done", nullptr }; int body = i_, r = 0; bool any = false;
        if (run) ++g_loopDepth;
        for (int k = 0; run && k < words.n && !err_; ++k) {
            setVar(name, l, words.at(k)); i_ = body; any = true;
            r = list(E, true, 0);
            if (!nextRound()) break;
            sched::yield();
        }
        if (run) --g_loopDepth;
        if (!any) list(E, false, 0);
        if (!expect("done")) return 2;
        return run ? r : st;
    }

    int caseBody(bool run, int st) {
        i_ += 4; blanks(); int b = i_; while (i_ < n_ && !wordEnd(at(i_))) i_ = quoted(i_);
        Args v; if (run) { Str w; w.add(s_ + b, i_ - b); expandWord(w.c(), v, false); }
        const char* val = v.n ? v.at(0) : ""; if (!expect("in")) return 2;
        bool done = false; int r = 0; static const char* const E[] = { ";;", "esac", nullptr };
        for (;;) {
            gaps(); if (at(i_) == ';' && at(i_ + 1) == ';') { i_ += 2; continue; }
            if (isWord(i_, "esac")) { i_ += 4; return run ? r : st; }
            if (i_ >= n_) { error("не хватает esac", i_); return 2; }
            if (at(i_) == '(') ++i_;
            bool hit = false;
            for (;;) {
                blanks(); int p = i_; while (i_ < n_ && s_[i_] != '|' && s_[i_] != ')' && s_[i_] != '\n') i_ = quoted(i_);
                int e = i_; while (e > p && s_[e - 1] == ' ') --e;
                if (run && !done) { Str w; w.add(s_ + p, e - p); Args a; expandWord(w.c(), a, false); if (globMatch(a.n ? a.at(0) : "", val)) hit = true; }
                if (at(i_) == '|') { ++i_; continue; }
                break;
            }
            if (at(i_) != ')') { error("в case нужна скобка )", i_); return 2; }
            ++i_; bool go = run && hit && !done && !stopped();
            int b2 = list(E, go, 0); if (err_) return 2;
            if (go) { r = b2; done = true; }
        }
    }

    // {1..5} и {a,b,c}, потом обычная подстановка.
    static void braceExpand(const char* w, Args& out) {
        int o = -1, c = -1; bool comma = false, dots = false;
        for (int i = 0; w[i]; ++i) { if (w[i] == '\'' || w[i] == '"' || w[i] == '\\') break; if (w[i] == '{' && (!i || w[i - 1] != '$')) { o = i; comma = dots = false; } else if (o >= 0 && w[i] == ',') comma = true; else if (o >= 0 && w[i] == '.' && w[i + 1] == '.') dots = true; else if (w[i] == '}' && o >= 0) { c = i; break; } }
        if (o < 0 || c < 0 || (!comma && !dots)) { expandWord(w, out); return; }
        auto one = [&](const char* s, int l) { Str t; t.add(w, o); t.add(s, l); t.adds(w + c + 1); braceExpand(t.c(), out); };
        if (comma) { for (int a = o + 1; a <= c;) { int e = a; while (w[e] != ',' && e < c) ++e; one(w + a, e - a); a = e + 1; } return; }
        char a[16], b[16]; int k = 0, i = o + 1; for (; w[i] != '.' && k < 15; ++i) a[k++] = w[i]; a[k] = 0; i += 2; k = 0; for (; i < c && k < 15; ++i) b[k++] = w[i]; b[k] = 0;
        int x, y; if (!parseNum(a, x) || !parseNum(b, y) || (x > y ? x - y : y - x) > 100000) { expandWord(w, out); return; }
        int width = a[0] == '0' && a[1] ? (int)strlen(a) : 0;
        for (int v = x;; v += x <= y ? 1 : -1) { char t[24]; int l = 0; if (width) { char z[24]; int zl = sf(z, sizeof(z), "%d", v); while (l + zl < width) t[l++] = '0'; } l += sf(t + l, 24 - l, "%d", v); one(t, l); if (v == y) break; }
    }
    friend void expandBraces(const char*, Args&);
};

void expandBraces(const char* w, Args& out) { Script::braceExpand(w, out); }

// Нужен ли разбор сценария: есть управляющее слово, функция, <<КОНЕЦ или несколько строк.
bool isScript(const char* s) {
    static const char* const W[] = { "for", "while", "until", "if", "case", "{", "function", "!" };
    bool start = true;
    for (int i = 0; s[i];) {
        char c = s[i];
        if (c == '\n') return true;
        if (c == ' ' || c == '\t' || c == '\r') { ++i; continue; }
        if (c == '#' ) { while (s[i] && s[i] != '\n') ++i; continue; }
        if (c == '<' && s[i + 1] == '<') return true;
        if (c == '|' || c == '&' || c == ';') { start = true; ++i; continue; }
        if (c == '\'') { ++i; while (s[i] && s[i] != '\'') ++i; if (s[i]) ++i; start = false; continue; }
        if (c == '"') { ++i; while (s[i] && s[i] != '"') i += s[i] == '\\' && s[i + 1] ? 2 : 1; if (s[i]) ++i; start = false; continue; }
        int e = i; while (s[e] && s[e] != ' ' && s[e] != ';' && s[e] != '|' && s[e] != '&' && s[e] != '\n' && s[e] != '"' && s[e] != '\'' && s[e] != '(' && s[e] != '\t') ++e;
        if (start) { for (const char* w : W) if ((int)strlen(w) == e - i && !strncmp(w, s + i, (u64)(e - i))) return true; if (e > i && s[e] == '(' && s[e + 1] == ')') return true; }
        start = false; i = e > i ? e : i + 1;
        if (s[i] == '(') { int d = 0; do { if (s[i] == '(') ++d; else if (s[i] == ')') --d; if (s[i]) ++i; } while (s[i] && d); }
    }
    return false;
}

int runLine(const char* line) {
    // Старая запись `команда` - то же, что $(команда).
    Str t; bool tick = false, sq = false, dq = false, any = false;
    for (const char* p = line; *p; ++p) if (*p == '`') any = true;
    if (any) {
        for (const char* p = line; *p; ++p) {
            if (*p == '\\' && p[1]) { t.addc(*p); t.addc(*++p); continue; }
            if (*p == '\'' && !dq) sq = !sq; else if (*p == '"' && !sq) dq = !dq;
            if (*p == '`' && !sq) { if (tick) t.addc(')'); else t.adds("$("); tick = !tick; } else t.addc(*p);
        }
        line = t.c();
    }
    if (!isScript(line)) return runSimple(line);
    static int depth = 0;
    if (depth >= 48) { prc(term::C_ERROR, "слишком глубокая вложенность\n"); return g_lastStatus = 1; }
    ++depth;
    Script s(line, (int)strlen(line)); int st = s.run();
    --depth;
    return g_lastStatus = st;
}

// Вызов функции из runPrepared: доводы команды становятся $1, $2...
int callFunc(const Func& f) {
    if (g_funcDepth >= 16) { fail(1, "слишком глубокая рекурсия"); return 1; }
    const char* save[10]; int saveN = g_npos;
    for (int i = 0; i < 10; ++i) { save[i] = g_pos[i]; if (i) g_pos[i] = i < g_argc ? g_argv[i] : nullptr; }
    g_npos = g_argc < 10 ? g_argc : 10;
    ++g_funcDepth; ++g_scriptDepth;
    int loops = g_loopDepth; g_loopDepth = 0;
    Script s(f.text, (int)strlen(f.text)); int st = s.run();
    if (g_returnReq) { st = g_lastStatus; g_returnReq = false; }
    g_loopDepth = loops; --g_scriptDepth; --g_funcDepth;
    for (int i = 0; i < 10; ++i) g_pos[i] = save[i];
    g_npos = saveN;
    return st;
}

void loopControl(bool brk, int n) {
    if (!g_loopDepth) { fail(1, "это бывает только внутри цикла"); return; }
    g_loopCtl = brk ? LC_BREAK : LC_CONTINUE; g_loopN = n < g_loopDepth ? n : g_loopDepth;
}
bool returnFrom(int code) { if (!g_funcDepth) return false; g_returnReq = true; g_lastStatus = code; return true; }
bool readScriptLine(Str& out) {
    ScriptIn own{ g_stdin, g_stdinLen, 0 };
    ScriptIn* in = g_scriptIn ? g_scriptIn : &own;
    if (!in->d || in->at >= in->n) return false;
    u64 e = in->at; while (e < in->n && in->d[e] != '\n') ++e;
    int l = (int)(e - in->at); if (l && in->d[e - 1] == '\r') --l;
    out.add(in->d + in->at, l); in->at = e + 1;
    return true;
}
