// ЫвакОС - обычные утилиты Unix: сравнение и кодирование файлов, контрольные суммы,
// склейка и колонки, архивы, время. Ключи и вывод как у GNU.

// ---- чтение и запись ----

bool writeRedirect(const char* path, const Sink& s, bool append);
int  runArgv(int argc, const char* const* argv);
bool arith(const char* e, i64& out);
bool hasGlobChars(const char* s);
void varValue(const char* name, int nl, Str& out);
void xEnv();

// Записать файл от имени пользователя. Проверяет права сама.
bool saveFile(const char* path, const char* d, u64 n, bool append = false) {
    if (curUid() && denyPath(path, g_argv[0])) { g_status = 1; return false; }
    Sink s; s.d = const_cast<char*>(d); s.n = n;
    if (writeRedirect(path, s, append)) return true;
    if (!g_status) g_status = 1;
    return false;
}

// Файл целиком ("-" или nullptr - вход конвейера).
bool openInput(const char* a, FileText& t) {
    if (!a || streq(a, "-")) {
        if (!g_stdin) { fail(1, "нужен файл или вход из конвейера"); return false; }
        t.d = g_stdin; t.n = g_stdinLen;
        return true;
    }
    fs::Node* f = fs::resolve(a, g_cwd);
    if (!f) { fail(1, "%s: нет такого файла", a); return false; }
    if (f->isDir) { fail(1, "%s: это папка", a); return false; }
    if (!canRead(f, g_argv[0], a)) { g_status = 1; return false; }
    if (!t.load(f)) { fail(1, "%s: не читается (или больше 64 МБ)", a); return false; }
    return true;
}

// Сообщение мимо данных: в поток ошибок, но ошибкой команды не считается.
void note(const char* s) { int st = g_status; g_errLine = true; pr(s); g_errLine = false; g_status = st; }

bool noOptions(char, const char*, const char*) { return false; }

struct HeapBuf {
    u8* d; explicit HeapBuf(u64 n) : d(static_cast<u8*>(heap::kmalloc(n ? n : 1))) {}
    ~HeapBuf() { if (d) heap::kfree(d); }
    HeapBuf(const HeapBuf&) = delete; HeapBuf& operator=(const HeapBuf&) = delete;
};

// Число с приставкой: 512, 4K, 10M, 2G, 1kB.
bool parseSize(const char* s, u64& out) {
    if (!s || *s < '0' || *s > '9') return false;
    u64 v = 0; while (*s >= '0' && *s <= '9') { if (v > (1ull << 50)) return false; v = v * 10 + (u64)(*s++ - '0'); }
    u64 k = s[0] && s[1] == 'B' ? 1000 : 1024, m = 1;
    switch (*s) { case 0: case 'c': case 'b': break; case 'k': case 'K': m = k; break; case 'm': case 'M': m = k * k; break; case 'g': case 'G': m = k * k * k; break; default: return false; }
    if (v > (1ull << 50) / m) return false;
    out = v * m;
    return true;
}

// ---- контрольные суммы ----

enum HashKind { H_MD5, H_SHA1, H_SHA224, H_SHA256, H_SHA384, H_SHA512 };
struct HashName { const char* cmd; int kind, len; };
constexpr HashName HASHES[] = { { "md5sum", H_MD5, 16 }, { "sha1sum", H_SHA1, 20 }, { "sha224sum", H_SHA224, 28 }, { "sha256sum", H_SHA256, 32 }, { "sha384sum", H_SHA384, 48 }, { "sha512sum", H_SHA512, 64 } };

struct Hasher {
    int kind; union { br_md5_context md5; br_sha1_context sha1; br_sha224_context s2; br_sha384_context s5; };
    explicit Hasher(int k) : kind(k) {
        switch (k) { case H_MD5: br_md5_init(&md5); break; case H_SHA1: br_sha1_init(&sha1); break; case H_SHA224: br_sha224_init(&s2); break;
                     case H_SHA256: br_sha256_init(&s2); break; case H_SHA384: br_sha384_init(&s5); break; default: br_sha512_init(&s5); }
    }
    void add(const void* d, u64 n) {
        switch (kind) { case H_MD5: br_md5_update(&md5, d, n); break; case H_SHA1: br_sha1_update(&sha1, d, n); break;
                        case H_SHA224: case H_SHA256: br_sha224_update(&s2, d, n); break; default: br_sha384_update(&s5, d, n); }
    }
    void hex(int len, char* out) {
        u8 r[64];
        switch (kind) { case H_MD5: br_md5_out(&md5, r); break; case H_SHA1: br_sha1_out(&sha1, r); break; case H_SHA224: br_sha224_out(&s2, r); break;
                        case H_SHA256: br_sha256_out(&s2, r); break; case H_SHA384: br_sha384_out(&s5, r); break; default: br_sha512_out(&s5, r); }
        for (int i = 0; i < len; ++i) sf(out + i * 2, 3, "%02x", (u32)r[i]);
    }
};

// Файл любого размера кусками: образ на несколько гигабайт в память не поместится.
bool hashFile(const char* a, const HashName& h, char* out) {
    Hasher s(h.kind);
    if (!a || streq(a, "-")) { if (!g_stdin) { fail(1, "нужен файл"); return false; } s.add(g_stdin, g_stdinLen); s.hex(h.len, out); return true; }
    fs::Node* f = fs::resolve(a, g_cwd);
    if (!f || f->isDir) { fail(1, "%s: %s", a, f ? "это папка" : "нет такого файла"); return false; }
    if (!canRead(f, g_argv[0], a)) { g_status = 1; return false; }
    constexpr u64 CH = 256 * 1024;
    HeapBuf b(CH); u64 size = fs::sizeOf(f);
    if (!b.d) { fail(1, "нет памяти"); return false; }
    for (u64 at = 0; at < size && !g_cancel;) {
        i64 k = fs::readAt(f, at, b.d, size - at < CH ? size - at : CH);
        if (k <= 0) { fail(1, "%s: ошибка чтения", a); return false; }
        s.add(b.d, (u64)k); at += (u64)k;
    }
    s.hex(h.len, out);
    return true;
}

void xHash() {
    const HashName* h = &HASHES[3];
    for (auto& x : HASHES) if (streq(x.cmd, g_argv[0])) h = &x;
    bool check = false; Operands ops;
    if (!getopts(g_argv[0], "", nullptr, 0, ops, [&](char c, const char* l, const char*) { if (c == 'c' || (l && streq(l, "check"))) { check = true; return true; } return c == 'b' || c == 't'; })) { g_status = 1; return; }
    char hex[130];
    if (!check) {
        if (!ops.n) ops.add("-");
        for (int i = 0; i < ops.n; ++i) if (hashFile(ops.v[i], *h, hex)) pf("%s  %s\n", hex, ops.v[i]);
        return;
    }
    FileText t; if (!openInput(ops.n ? ops.v[0] : nullptr, t)) return;
    int bad = 0;
    forLines(t.d, t.n, [&](const char* s, int l) {
        while (l && (s[l - 1] == '\r' || s[l - 1] == ' ')) --l;
        if (l < h->len * 2 + 3) return;
        char name[256]; int k = 0; for (int i = h->len * 2 + 2; i < l && k < 255; ++i) name[k++] = s[i];
        name[k] = 0;
        bool ok = hashFile(name, *h, hex);
        for (int i = 0; ok && i < h->len * 2; ++i) if ((s[i] | (s[i] >= 'A' ? 32 : 0)) != hex[i]) ok = false;
        pf("%s: ", name); prc(ok ? term::C_OK : term::C_WARN, ok ? "OK\n" : "FAILED\n");
        if (!ok) ++bad;
    });
    if (bad) fail(1, "не сошлось: %d", bad);
}

void xCksum() {
    Operands ops; if (!getopts("cksum", "", nullptr, 0, ops, noOptions)) { g_status = 1; return; }
    if (!ops.n) ops.add("-");
    for (int i = 0; i < ops.n; ++i) {
        FileText t; if (!openInput(ops.v[i], t)) continue;
        // CRC из POSIX: старшим битом вперёд, в конце дописывается длина.
        u32 c = 0;
        auto step = [&](u8 b) { c ^= (u32)b << 24; for (int k = 0; k < 8; ++k) c = c & 0x80000000u ? c << 1 ^ 0x04C11DB7u : c << 1; };
        for (u64 k = 0; k < t.n; ++k) step((u8)t.d[k]);
        for (u64 n = t.n; n; n >>= 8) step((u8)n);
        pf("%u %lu", ~c, t.n); if (!streq(ops.v[i], "-")) pf(" %s", ops.v[i]); pr("\n");
    }
}

// ---- base64, base32, od, strings ----

void xBase() {
    bool b64 = streq(g_argv[0], "base64"), dec = false; int wrap = 76; Operands ops;
    if (!getopts(g_argv[0], "w", nullptr, 0, ops, [&](char c, const char* l, const char* v) { if (c == 'd' || (l && streq(l, "decode"))) { dec = true; return true; } return c == 'i' || (c == 'w' && parseNum(v, wrap) && wrap >= 0); })) { g_status = 1; return; }
    FileText t; if (!openInput(ops.n ? ops.v[0] : nullptr, t)) return;
    const char* ABC = b64 ? "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/" : "ABCDEFGHIJKLMNOPQRSTUVWXYZ234567";
    int bits = b64 ? 6 : 5, group = b64 ? 4 : 8;
    Str out; u32 acc = 0; int have = 0;
    if (dec) {
        for (u64 i = 0; i < t.n; ++i) {
            char c = t.d[i]; if (c == '=' || c <= ' ') continue;
            const char* p = ABC; while (*p && *p != c) ++p;
            if (!*p) { fail(1, "неверный вход"); break; }
            acc = acc << bits | (u32)(p - ABC); have += bits;
            if (have >= 8) { have -= 8; out.addc((char)(acc >> have)); }
        }
        prN(out.c(), (u64)out.n);
        return;
    }
    int cols = 0, chars = 0;
    auto put = [&](char c) { out.addc(c); ++chars; if (wrap && ++cols == wrap) { out.addc('\n'); cols = 0; } };
    for (u64 i = 0; i < t.n; ++i) {
        acc = acc << 8 | (u8)t.d[i]; have += 8;
        while (have >= bits) { have -= bits; put(ABC[acc >> have & ((1u << bits) - 1)]); }
    }
    if (have) put(ABC[acc << (bits - have) & ((1u << bits) - 1)]);
    while (chars % group) put('=');
    if (cols) out.addc('\n');
    prN(out.c(), (u64)out.n);
}

void xOd() {
    char mode = 'o', addr = 'o'; u64 limit = ~0ull, skip = 0; Operands ops;
    if (!getopts("od", "tANj", nullptr, 0, ops, [&](char c, const char*, const char* v) {
        switch (c) { case 'c': mode = 'c'; return true; case 'x': mode = 'x'; return true; case 'b': mode = 'b'; return true; case 'v': return true;
                     case 't': mode = v[0] == 'x' ? 'X' : v[0] == 'c' ? 'c' : v[0] == 'd' || v[0] == 'u' ? 'd' : 'b'; return true;
                     case 'A': addr = v[0]; return true; case 'N': return parseSize(v, limit); case 'j': return parseSize(v, skip); }
        return false;
    })) { g_status = 1; return; }
    FileText t; if (!openInput(ops.n ? ops.v[0] : nullptr, t)) return;
    auto oct = [&](u64 v, int w) { char b[24]; for (int i = w - 1; i >= 0; --i) { b[i] = (char)('0' + (v & 7)); v >>= 3; } b[w] = 0; pr(b); };
    auto at = [&](u64 v) { if (addr == 'x') pf("%06lx", v); else if (addr == 'd') pf("%07lu", v); else if (addr == 'o') oct(v, 7); };
    u64 end = skip > t.n ? t.n : limit < t.n - skip ? skip + limit : t.n, i = skip > t.n ? t.n : skip;
    for (; i < end && !g_cancel; i += 16) {
        at(i);
        for (u64 k = i; k < i + 16 && k < end; ++k) {
            u8 c = (u8)t.d[k];
            if (mode == 'o' || mode == 'x') { if ((k - i) & 1) continue; u32 w = c | (k + 1 < end ? (u32)(u8)t.d[k + 1] << 8 : 0); pr(" "); if (mode == 'x') pf("%04x", w); else oct(w, 6); }
            else if (mode == 'X') pf(" %02x", (u32)c);
            else if (mode == 'd') pf(" %3u", (u32)c);
            else if (mode == 'b') { pr(" "); oct(c, 3); }
            else if (c == '\n') pr("  \\n"); else if (c == '\t') pr("  \\t"); else if (c == '\r') pr("  \\r"); else if (!c) pr("  \\0");
            else if (c >= 32 && c < 127) pf("   %c", (int)c); else { pr(" "); oct(c, 3); }
        }
        pr("\n");
    }
    if (addr != 'n') { at(end); pr("\n"); }
}

void xStrings() {
    int min = 4; Operands ops;
    if (!getopts("strings", "n", nullptr, 0, ops, [&](char c, const char*, const char* v) { return c == 'a' || ((c == 'n' || c == '0') && parseNum(v, min) && min > 0); })) { g_status = 1; return; }
    FileText t; if (!openInput(ops.n ? ops.v[0] : nullptr, t)) return;
    u64 start = 0; int letters = 0;
    auto flush = [&](u64 e) { if (letters >= min) { prN(t.d + start, e - start); pr("\n"); } letters = 0; };
    for (u64 i = 0; i < t.n && !g_cancel;) {
        u8 c = (u8)t.d[i]; int l = 1;
        bool ok = c == '\t' || (c >= 32 && c < 127);
        // Русские буквы в UTF-8 тоже текст.
        if ((c == 0xD0 || c == 0xD1) && i + 1 < t.n && ((u8)t.d[i + 1] & 0xC0) == 0x80) { ok = true; l = 2; }
        if (!ok) { flush(i); ++i; start = i; continue; }
        if (!letters) start = i;
        ++letters; i += (u64)l;
    }
    flush(t.n);
}

// ---- сравнение ----

void xCmp() {
    bool silent = false; Operands ops;
    if (!getopts("cmp", "", nullptr, 0, ops, [&](char c, const char*, const char*) { return c == 's' ? silent = true : false; }) || ops.n < 2) { if (ops.n < 2) pr("cmp [-s] <файл1> <файл2>\n"); g_status = 2; return; }
    FileText a, b; if (!openInput(ops.v[0], a) || !openInput(ops.v[1], b)) { g_status = 2; return; }
    u64 n = a.n < b.n ? a.n : b.n, line = 1;
    for (u64 i = 0; i < n; ++i) {
        if (a.d[i] != b.d[i]) { if (!silent) pf("%s %s differ: byte %lu, line %lu\n", ops.v[0], ops.v[1], i + 1, line); g_status = 1; return; }
        if (a.d[i] == '\n') ++line;
    }
    if (a.n != b.n) { if (!silent) pf("cmp: EOF on %s after byte %lu\n", a.n < b.n ? ops.v[0] : ops.v[1], n); g_status = 1; }
}

struct Line { const char* s; int n; u32 h; };
struct Lines {
    Line* v = nullptr; int n = 0; bool ok = false;
    void split(const char* d, u64 len, bool noCase, bool noSpace) {
        int cnt = 0; forLines(d, len, [&](const char*, int) { ++cnt; });
        v = static_cast<Line*>(heap::kmalloc(sizeof(Line) * (u64)(cnt + 1)));
        if (!v) return;
        forLines(d, len, [&](const char* s, int l) {
            u32 h = 2166136261u;
            for (int i = 0; i < l; ++i) {
                char c = s[i];
                if (noSpace && (c == ' ' || c == '\t' || c == '\r')) continue;
                if (noCase && c >= 'A' && c <= 'Z') c = (char)(c + 32);
                h = (h ^ (u8)c) * 16777619u;
            }
            v[n++] = { s, l, h };
        });
        ok = true;
    }
    ~Lines() { if (v) heap::kfree(v); }
};

// Алгоритм Майерса с пополам делением: памяти линейно, времени O(ND).
struct Diff {
    const Line* a; const Line* b; int na, nb; bool noCase, noSpace;
    u8* da; u8* db;            // 1 - строки нет в другом файле
    int* vf; int* vb; int off;

    bool same(int i, int j) const {
        if (a[i].h != b[j].h) return false;
        if (noCase || noSpace) return true;
        return a[i].n == b[j].n && !memcmp(a[i].s, b[j].s, (u64)a[i].n);
    }
    void walk(int al, int ah, int bl, int bh) {
        while (al < ah && bl < bh && same(al, bl)) { ++al; ++bl; }
        while (al < ah && bl < bh && same(ah - 1, bh - 1)) { --ah; --bh; }
        if (al == ah) { for (; bl < bh; ++bl) db[bl] = 1; return; }
        if (bl == bh) { for (; al < ah; ++al) da[al] = 1; return; }
        int x, y;
        if (!middle(al, ah, bl, bh, x, y)) { for (; al < ah; ++al) da[al] = 1; for (; bl < bh; ++bl) db[bl] = 1; return; }
        walk(al, x, bl, y);
        walk(x, ah, y, bh);
    }
    bool middle(int al, int ah, int bl, int bh, int& mx, int& my) {
        int dmin = al - bh, dmax = ah - bl, fm = al - bl, bm = ah - bh;
        bool odd = (fm - bm) & 1;
        int* f = vf + off; int* r = vb + off;
        f[fm] = al; r[bm] = ah;
        int fl = fm, fh = fm, rl = bm, rh = bm;
        for (int c = 1;; ++c) {
            if (g_cancel || c > 20000) return false;
            if (fl > dmin) f[--fl - 1] = -1; else ++fl;
            if (fh < dmax) f[++fh + 1] = -1; else --fh;
            for (int d = fh; d >= fl; d -= 2) {
                int lo = f[d - 1], hi = f[d + 1], x = lo >= hi ? lo + 1 : hi, y = x - d;
                while (x < ah && y < bh && same(x, y)) { ++x; ++y; }
                f[d] = x;
                if (odd && rl <= d && d <= rh && r[d] <= x) { mx = x; my = y; return true; }
            }
            constexpr int BIG = 0x3FFFFFFF;
            if (rl > dmin) r[--rl - 1] = BIG; else ++rl;
            if (rh < dmax) r[++rh + 1] = BIG; else --rh;
            for (int d = rh; d >= rl; d -= 2) {
                int lo = r[d - 1], hi = r[d + 1], x = lo < hi ? lo : hi - 1, y = x - d;
                while (x > al && y > bl && same(x - 1, y - 1)) { --x; --y; }
                r[d] = x;
                if (!odd && fl <= d && d <= fh && x <= f[d]) { mx = x; my = y; return true; }
            }
        }
    }
};

void diffRange(int from, int to, char* out) { if (to - from <= 1) sf(out, 24, "%d", to > from ? from + 1 : from); else sf(out, 24, "%d,%d", from + 1, to); }

bool diffFiles(const char* na, const char* nb, int ctx, bool noCase, bool noSpace, bool brief) {
    FileText a, b; if (!openInput(na, a) || !openInput(nb, b)) { g_status = 2; return false; }
    if (a.n == b.n && !memcmp(a.d, b.d, a.n)) return true;
    if (brief) { pf("Файлы %s и %s различаются\n", na, nb); return false; }
    for (u64 i = 0; i < a.n && i < 4096; ++i) if (!a.d[i]) { pf("Двоичные файлы %s и %s различаются\n", na, nb); return false; }
    Lines la, lb; la.split(a.d, a.n, noCase, noSpace); lb.split(b.d, b.n, noCase, noSpace);
    u64 span = (u64)(la.n + lb.n + 6);
    HeapBuf ma((u64)la.n + 1), mb((u64)lb.n + 1), vf(span * 4 + 32), vb(span * 4 + 32);
    if (!la.ok || !lb.ok || !ma.d || !mb.d || !vf.d || !vb.d) { fail(2, "не хватает памяти"); return false; }
    memset(ma.d, 0, (u64)la.n + 1); memset(mb.d, 0, (u64)lb.n + 1);
    Diff d{ la.v, lb.v, la.n, lb.n, noCase, noSpace, ma.d, mb.d, reinterpret_cast<int*>(vf.d), reinterpret_cast<int*>(vb.d), lb.n + 3 };
    d.walk(0, la.n, 0, lb.n);
    auto line = [&](u8 col, const char* mark, const Line& l) { Str s; s.adds(mark); s.add(l.s, l.n); s.addc('\n'); prc(col, s.c()); };
    int i = 0, j = 0; bool head = false, any = false;
    while (i < la.n || j < lb.n) {
        if (i < la.n && j < lb.n && !ma.d[i] && !mb.d[j]) { ++i; ++j; continue; }
        any = true;
        if (ctx < 0) {
            int i0 = i, j0 = j; while (i < la.n && ma.d[i]) ++i; while (j < lb.n && mb.d[j]) ++j;
            char ra[24], rb[24]; diffRange(i0, i, ra); diffRange(j0, j, rb);
            pf("%s%s%s\n", ra, i == i0 ? "a" : j == j0 ? "d" : "c", rb);
            for (int k = i0; k < i; ++k) line(term::C_WARN, "< ", la.v[k]);
            if (i > i0 && j > j0) pr("---\n");
            for (int k = j0; k < j; ++k) line(term::C_OK, "> ", lb.v[k]);
            continue;
        }
        if (!head) { head = true; pf("--- %s\n+++ %s\n", na, nb); }
        // Кусок с окружением: соседние правки ближе 2*ctx строк идут в один кусок.
        int sa = i - ctx < 0 ? 0 : i - ctx, sb = j - (i - sa); if (sb < 0) { sa -= sb; sb = 0; }
        int ei = i, ej = j;
        for (int quiet = 0; ei < la.n || ej < lb.n;) {
            if (ei < la.n && ej < lb.n && !ma.d[ei] && !mb.d[ej]) { if (++quiet > ctx * 2) break; ++ei; ++ej; }
            else { quiet = 0; if (ei < la.n && ma.d[ei]) ++ei; else if (ej < lb.n && mb.d[ej]) ++ej; else break; }
        }
        // Хвост общих строк длиннее ctx отрезаем.
        int tail = 0; while (tail < ei - sa && tail < ej - sb && ei - tail > 0 && ej - tail > 0 && !ma.d[ei - tail - 1] && !mb.d[ej - tail - 1]) ++tail;
        if (tail > ctx) { ei -= tail - ctx; ej -= tail - ctx; }
        char hd[80]; sf(hd, 80, "@@ -%d,%d +%d,%d @@\n", ei > sa ? sa + 1 : sa, ei - sa, ej > sb ? sb + 1 : sb, ej - sb); prc(term::C_INFO, hd);
        for (i = sa, j = sb; i < ei || j < ej;) {
            if (i < ei && ma.d[i]) line(term::C_WARN, "-", la.v[i++]);
            else if (j < ej && mb.d[j]) line(term::C_OK, "+", lb.v[j++]);
            else { line(0, " ", la.v[i]); ++i; ++j; }
        }
    }
    return !any;
}

void diffDirs(fs::Node* a, fs::Node* b, const char* pa, const char* pb, int ctx, bool nc, bool ns, bool brief, int depth) {
    if (depth > 32) return;
    fs::list(a); fs::list(b);
    char x[512], y[512];
    for (fs::Node* c = a->firstChild; c && !g_cancel; c = c->nextSibling) {
        fs::Node* o = fs::find(b, c->name);
        sf(x, 512, "%s/%s", pa, c->name); sf(y, 512, "%s/%s", pb, c->name);
        if (!o) { pf("Только в %s: %s\n", pa, c->name); g_status = 1; }
        else if (c->isDir && o->isDir) diffDirs(c, o, x, y, ctx, nc, ns, brief, depth + 1);
        else if (c->isDir != o->isDir) { pf("%s и %s разного вида\n", x, y); g_status = 1; }
        else if (!diffFiles(x, y, ctx, nc, ns, brief) && !g_status) g_status = 1;
    }
    for (fs::Node* c = b->firstChild; c; c = c->nextSibling) if (!fs::find(a, c->name)) { pf("Только в %s: %s\n", pb, c->name); g_status = 1; }
}

void xDiff() {
    int ctx = -1; bool nc = false, ns = false, brief = false, rec = false; Operands ops;
    if (!getopts("diff", "U", nullptr, 0, ops, [&](char c, const char* l, const char* v) {
        if (l) { if (streq(l, "brief")) c = 'q'; else return !strncmp(l, "color", 5); }
        switch (c) { case 'u': if (ctx < 0) ctx = 3; return true; case 'U': return parseNum(v, ctx) && ctx >= 0 && ctx < 100000; case 'i': nc = true; return true;
                     case 'w': case 'b': ns = true; return true; case 'q': brief = true; return true; case 'r': rec = true; return true; case 'N': case 'a': return true; }
        return false;
    }) || ops.n < 2) { if (ops.n < 2) pr("diff [-u] [-i] [-w] [-q] [-r] <было> <стало>\n"); g_status = 2; return; }
    fs::Node* a = streq(ops.v[0], "-") ? nullptr : fs::resolve(ops.v[0], g_cwd); fs::Node* b = streq(ops.v[1], "-") ? nullptr : fs::resolve(ops.v[1], g_cwd);
    if (a && b && a->isDir && b->isDir) { diffDirs(a, b, ops.v[0], ops.v[1], ctx, nc, ns, brief, rec ? 0 : 32); return; }
    if (!diffFiles(ops.v[0], ops.v[1], ctx, nc, ns, brief) && !g_status) g_status = 1;
}

// ---- строки: comm, join, paste, fold, fmt, column, expand, shuf, split ----

int lineCmp(const Line& a, const Line& b) { int n = a.n < b.n ? a.n : b.n; int c = memcmp(a.s, b.s, (u64)n); return c ? c : a.n - b.n; }

void xComm() {
    bool hide[4] = {}; Operands ops;
    // Ключи тут цифры (-12), поэтому разбираем сами.
    for (int i = 1; i < g_argc; ++i) if (g_argv[i][0] == '-' && g_argv[i][1]) { for (const char* p = g_argv[i] + 1; *p; ++p) if (*p >= '1' && *p <= '3') hide[*p - '0'] = true; } else if (ops.n < 64) ops.v[ops.n++] = g_argv[i];
    if (ops.n < 2) { pr("comm [-1] [-2] [-3] <файл1> <файл2>   (оба отсортированы)\n"); g_status = 1; return; }
    FileText a, b; if (!openInput(ops.v[0], a) || !openInput(ops.v[1], b)) return;
    Lines x, y; x.split(a.d, a.n, false, false); y.split(b.d, b.n, false, false);
    if (!x.ok || !y.ok) return;
    auto out = [&](int col, const Line& l) { if (hide[col]) return; for (int k = 1; k < col; ++k) if (!hide[k]) pr("\t"); prN(l.s, (u64)l.n); pr("\n"); };
    for (int i = 0, j = 0; i < x.n || j < y.n;) {
        int c = i >= x.n ? 1 : j >= y.n ? -1 : lineCmp(x.v[i], y.v[j]);
        if (c < 0) out(1, x.v[i++]); else if (c > 0) out(2, y.v[j++]); else { out(3, x.v[i]); ++i; ++j; }
    }
}

struct Field { const char* s; int n; };
Field fieldOf(const Line& l, int k, char sep) {
    int i = 0;
    for (int f = 1;; ++f) {
        if (!sep) while (i < l.n && (l.s[i] == ' ' || l.s[i] == '\t')) ++i;
        int b = i; while (i < l.n && (sep ? l.s[i] != sep : l.s[i] != ' ' && l.s[i] != '\t')) ++i;
        if (f == k) return { l.s + b, i - b };
        if (i >= l.n) return { l.s + l.n, 0 };
        ++i;
    }
}

void xJoin() {
    int f1 = 1, f2 = 1; char sep = 0; Operands ops;
    for (int i = 1; i < g_argc; ++i) {
        const char* a = g_argv[i];
        if (streq(a, "-1") && i + 1 < g_argc) parseNum(g_argv[++i], f1); else if (streq(a, "-2") && i + 1 < g_argc) parseNum(g_argv[++i], f2);
        else if (streq(a, "-t") && i + 1 < g_argc) sep = g_argv[++i][0]; else ops.add(a);
    }
    if (ops.n < 2 || f1 < 1 || f2 < 1) { pr("join [-1 поле] [-2 поле] [-t разделитель] <файл1> <файл2>\n"); g_status = 1; return; }
    FileText a, b; if (!openInput(ops.v[0], a) || !openInput(ops.v[1], b)) return;
    Lines x, y; x.split(a.d, a.n, false, false); y.split(b.d, b.n, false, false);
    if (!x.ok || !y.ok) return;
    char sp[2] = { sep ? sep : ' ', 0 };
    auto rest = [&](const Line& l, int skip) { for (int k = 1;; ++k) { Field f = fieldOf(l, k, sep); if (f.s >= l.s + l.n && !f.n) break; if (k != skip) { pr(sp); prN(f.s, (u64)f.n); } if (f.s + f.n >= l.s + l.n) break; } };
    for (int i = 0; i < x.n && !g_cancel; ++i) {
        Field k = fieldOf(x.v[i], f1, sep);
        for (int j = 0; j < y.n; ++j) {
            Field m = fieldOf(y.v[j], f2, sep);
            if (k.n != m.n || memcmp(k.s, m.s, (u64)k.n)) continue;
            prN(k.s, (u64)k.n); rest(x.v[i], f1); rest(y.v[j], f2); pr("\n");
        }
    }
}

void xPaste() {
    const char* sep = "\t"; bool serial = false; Operands ops;
    if (!getopts("paste", "d", nullptr, 0, ops, [&](char c, const char*, const char* v) { if (c == 's') return serial = true; if (c == 'd') { sep = streq(v, "\\n") ? "\n" : streq(v, "\\t") ? "\t" : v; return true; } return false; })) { g_status = 1; return; }
    if (!ops.n) ops.add("-");
    constexpr int MAX = 12; if (ops.n > MAX) { fail(1, "не больше %d файлов", MAX); return; }
    FileText t[MAX]; Lines l[MAX]; int most = 0, sl = (int)strlen(sep);
    auto putSep = [&](int k) { if (sl) prN(sep + k % sl, 1); };
    for (int i = 0; i < ops.n; ++i) { if (!openInput(ops.v[i], t[i])) return; l[i].split(t[i].d, t[i].n, false, false); if (!l[i].ok) return; if (l[i].n > most) most = l[i].n; }
    if (serial) { for (int i = 0; i < ops.n; ++i) { for (int k = 0; k < l[i].n; ++k) { if (k) putSep(k - 1); prN(l[i].v[k].s, (u64)l[i].v[k].n); } pr("\n"); } return; }
    for (int k = 0; k < most; ++k) { for (int i = 0; i < ops.n; ++i) { if (i) putSep(i - 1); if (k < l[i].n) prN(l[i].v[k].s, (u64)l[i].v[k].n); } pr("\n"); }
}

int colsN(const char* s, int n) { int c = 0; for (int i = 0; i < n; ++i) if (((u8)s[i] & 0xC0) != 0x80) ++c; return c; }

// Ширина куска строки с учётом табов (до ближайшей колонки, кратной 8).
int foldEnd(const char* s, int l, int w, bool words) {
    int c = 0, sp = 0, i = 0;
    while (i < l) {
        int step = s[i] == '\t' ? 8 - c % 8 : 1;
        if (c + step > w && i) return words && sp ? sp : i;
        c += step;
        if (s[i] == ' ') sp = i + 1;
        i += u8Len((u8)s[i]);
    }
    return l;
}

void xFold() {
    bool fmt = streq(g_argv[0], "fmt"), words = fmt; int w = fmt ? 75 : 80; Operands ops;
    if (!getopts(g_argv[0], "w", nullptr, 0, ops, [&](char c, const char*, const char* v) { if (c == 's') return words = true; return c == 'b' || ((c == 'w' || c == '0') && parseNum(v, w) && w > 0); })) { g_status = 1; return; }
    FileText t; if (!openInput(ops.n ? ops.v[0] : nullptr, t)) return;
    int col = 0;
    if (fmt) {
        forLines(t.d, t.n, [&](const char* s, int l) {
            int i = 0; bool any = false;
            while (i < l) {
                while (i < l && (s[i] == ' ' || s[i] == '\t' || s[i] == '\r')) ++i;
                int b = i; while (i < l && s[i] != ' ' && s[i] != '\t' && s[i] != '\r') ++i;
                if (i == b) break;
                any = true; int c = colsN(s + b, i - b);
                if (col && col + 1 + c > w) { pr("\n"); col = 0; }
                if (col) { pr(" "); ++col; }
                prN(s + b, (u64)(i - b)); col += c;
            }
            if (!any) { if (col) pr("\n"); pr("\n"); col = 0; }
        });
        if (col) pr("\n");
        return;
    }
    forLines(t.d, t.n, [&](const char* s, int l) {
        for (int i; (i = foldEnd(s, l, w, words)) < l; s += i, l -= i) { prN(s, (u64)i); pr("\n"); }
        prN(s, (u64)l); pr("\n");
    });
}

void xColumn() {
    bool table = false; char sep = 0; Operands ops;
    if (!getopts("column", "sco", nullptr, 0, ops, [&](char c, const char*, const char* v) { if (c == 't') return table = true; if (c == 's') { sep = v[0]; return true; } return c == 'c' || c == 'o'; })) { g_status = 1; return; }
    FileText t; if (!openInput(ops.n ? ops.v[0] : nullptr, t)) return;
    Lines l; l.split(t.d, t.n, false, false); if (!l.ok) return;
    if (table) {
        constexpr int MAX = 64; int w[MAX] = {};
        for (int pass = 0; pass < 2; ++pass) for (int i = 0; i < l.n; ++i) {
            if (!l.v[i].n) continue;
            for (int k = 1; k <= MAX; ++k) {
                Field f = fieldOf(l.v[i], k, sep); int c = colsN(f.s, f.n); bool end = f.s + f.n >= l.v[i].s + l.v[i].n;
                if (!pass) { if (c > w[k - 1]) w[k - 1] = c; } else { prN(f.s, (u64)f.n); if (!end) for (; c < w[k - 1] + 2; ++c) pr(" "); }
                if (end) break;
            }
            if (pass) pr("\n");
        }
        return;
    }
    int w = 1; for (int i = 0; i < l.n; ++i) { int c = colsN(l.v[i].s, l.v[i].n); if (c >= w) w = c + 2; }
    int cols = (g_out ? 80 : term::cols()) / w; if (cols < 1) cols = 1; int rows = (l.n + cols - 1) / cols;
    for (int r = 0; r < rows; ++r) { for (int c = 0; c < cols; ++c) { int i = c * rows + r; if (i >= l.n) break; prN(l.v[i].s, (u64)l.v[i].n); if (i + rows < l.n) for (int k = colsN(l.v[i].s, l.v[i].n); k < w; ++k) pr(" "); } pr("\n"); }
}

void xExpand() {
    bool un = streq(g_argv[0], "unexpand"), all = !un; int tab = 8; Operands ops;
    if (!getopts(g_argv[0], "t", nullptr, 0, ops, [&](char c, const char*, const char* v) { if (c == 'a') return all = true; if (c == 'i') { all = false; return true; } return (c == 't' || c == '0') && parseNum(v, tab) && tab > 0 && tab < 1000; })) { g_status = 1; return; }
    FileText t; if (!openInput(ops.n ? ops.v[0] : nullptr, t)) return;
    int col = 0, sp = 0; bool lead = true;
    auto spaces = [&]() { for (; sp; --sp) pr(" "); };
    for (u64 i = 0; i < t.n && !g_cancel; ++i) {
        char c = t.d[i];
        if (c == '\n') { spaces(); pr("\n"); col = 0; lead = true; continue; }
        if (!un) { if (c == '\t' && (lead || all)) { do { pr(" "); ++col; } while (col % tab); continue; } if (c != ' ' && c != '\t') lead = false; prN(&c, 1); if (((u8)c & 0xC0) != 0x80) ++col; continue; }
        if ((c == ' ' || c == '\t') && (lead || all)) { if (c == '\t') { sp += tab - col % tab; col += tab - col % tab; } else { ++sp; ++col; } if (col % tab == 0 && sp > 1) { pr("\t"); sp = 0; } continue; }
        spaces(); lead = false; prN(&c, 1); if (((u8)c & 0xC0) != 0x80) ++col;
    }
    spaces();
}

u32 rnd32() { u32 v; net::tls::randomBytes(&v, 4); return v; }

void xShuf() {
    int n = 1 << 30, lo = 0, hi = -1; bool echo = false; Operands ops;
    if (!getopts("shuf", "ni", nullptr, 0, ops, [&](char c, const char*, const char* v) {
        if (c == 'e') return echo = true;
        if (c == 'n') return parseNum(v, n) && n >= 0;
        if (c == 'i') { char a[16]; int k = 0; while (*v && *v != '-' && k < 15) a[k++] = *v++; a[k] = 0; return *v == '-' && parseNum(a, lo) && parseNum(v + 1, hi) && hi >= lo && hi - lo < 1000000; }
        return false;
    })) { g_status = 1; return; }
    FileText t; Lines l; bool range = hi >= 0;
    if (!range && !echo) { if (!openInput(ops.n ? ops.v[0] : nullptr, t)) return; l.split(t.d, t.n, false, false); if (!l.ok) return; }
    int total = range ? hi - lo + 1 : echo ? ops.n : l.n;
    HeapBuf b((u64)total * 4 + 4); int* idx = reinterpret_cast<int*>(b.d); if (!idx) return;
    for (int i = 0; i < total; ++i) idx[i] = i;
    for (int i = 0; i < total && i < n; ++i) {
        int j = i + (int)(rnd32() % (u32)(total - i)); int x = idx[i]; idx[i] = idx[j]; idx[j] = x;
        if (range) pf("%d\n", lo + idx[i]); else if (echo) pf("%s\n", ops.v[idx[i]]); else { prN(l.v[idx[i]].s, (u64)l.v[idx[i]].n); pr("\n"); }
    }
}

void xSplit() {
    int lines = 1000; u64 bytes = 0; bool digits = false; Operands ops;
    if (!getopts("split", "lb", nullptr, 0, ops, [&](char c, const char*, const char* v) { if (c == 'd') return digits = true; if (c == 'b') return parseSize(v, bytes) && bytes; return (c == 'l' || c == '0') && parseNum(v, lines) && lines > 0; })) { g_status = 1; return; }
    FileText t; if (!openInput(ops.n ? ops.v[0] : nullptr, t)) return;
    const char* pre = ops.n > 1 ? ops.v[1] : "x"; int part = 0;
    for (u64 at = 0; at < t.n && !g_cancel; ++part) {
        u64 e = at;
        if (bytes) e = t.n - at < bytes ? t.n : at + bytes; else for (int k = 0; k < lines && e < t.n; ++k) { while (e < t.n && t.d[e] != '\n') ++e; if (e < t.n) ++e; }
        if (part >= (digits ? 100 : 676)) { fail(1, "слишком много частей"); return; }
        char nm[256]; int k = sf(nm, 250, "%s", pre);
        nm[k] = (char)((digits ? '0' : 'a') + part / (digits ? 10 : 26)); nm[k + 1] = (char)((digits ? '0' : 'a') + part % (digits ? 10 : 26)); nm[k + 2] = 0;
        if (!saveFile(nm, t.d + at, e - at)) return;
        at = e;
    }
}

// ---- кодировки и переводы строк ----

u32 cp1251(u8 c) {
    static constexpr u16 HI[64] = { 0x402,0x403,0x201A,0x453,0x201E,0x2026,0x2020,0x2021,0x20AC,0x2030,0x409,0x2039,0x40A,0x40C,0x40B,0x40F,0x452,0x2018,0x2019,0x201C,0x201D,0x2022,0x2013,0x2014,0xFFFD,0x2122,0x459,0x203A,0x45A,0x45C,0x45B,0x45F,
        0xA0,0x40E,0x45E,0x408,0xA4,0x490,0xA6,0xA7,0x401,0xA9,0x404,0xAB,0xAC,0xAD,0xAE,0x407,0xB0,0xB1,0x406,0x456,0x491,0xB5,0xB6,0xB7,0x451,0x2116,0x454,0xBB,0x458,0x405,0x455,0x457 };
    return c < 0x80 ? c : c >= 0xC0 ? 0x410u + (c - 0xC0) : HI[c - 0x80];
}
u32 cp866(u8 c) { return c < 0x80 ? c : c < 0xB0 ? 0x410u + (c - 0x80) : c >= 0xE0 && c < 0xF0 ? 0x440u + (c - 0xE0) : c == 0xF0 ? 0x401 : c == 0xF1 ? 0x451 : c == 0xFC ? 0x2116 : c == 0xFF ? 0xA0 : 0x2592; }
u32 koi8r(u8 c) {
    static const char* const T = "юабцдефгхийклмнопярстужвьызшэщчъЮАБЦДЕФГХИЙКЛМНОПЯРСТУЖВЬЫЗШЭЩЧЪ";
    if (c < 0x80) return c;
    if (c < 0xC0) return c == 0xA3 ? 0x451 : c == 0xB3 ? 0x401 : 0x2592;
    u32 cp; dec8(T + (c - 0xC0) * 2, cp); return cp;
}
enum { CS_UTF8, CS_1251, CS_866, CS_KOI8, CS_16LE, CS_16BE, CS_LATIN1 };
int charsetOf(const char* s) {
    char u[24]; int k = 0; for (; *s && *s != '/' && k < 23; ++s) if (*s != '-' && *s != '_') u[k++] = *s >= 'A' && *s <= 'Z' ? (char)(*s + 32) : *s;
    u[k] = 0;
    struct N { const char* n; int c; };
    static constexpr N NAMES[] = { { "utf8", CS_UTF8 }, { "cp1251", CS_1251 }, { "windows1251", CS_1251 }, { "win1251", CS_1251 }, { "cp866", CS_866 }, { "866", CS_866 }, { "ibm866", CS_866 }, { "koi8r", CS_KOI8 }, { "utf16le", CS_16LE }, { "utf16", CS_16LE }, { "utf16be", CS_16BE }, { "latin1", CS_LATIN1 }, { "iso88591", CS_LATIN1 }, { "ascii", CS_UTF8 }, { "usascii", CS_UTF8 } };
    for (auto& n : NAMES) if (streq(n.n, u)) return n.c;
    return -1;
}
u32 byteCp(int cs, u8 c) { return cs == CS_1251 ? cp1251(c) : cs == CS_866 ? cp866(c) : cs == CS_KOI8 ? koi8r(c) : c; }

void xIconv() {
    int from = CS_UTF8, to = CS_UTF8; bool skip = false; const char* outName = nullptr; Operands ops;
    if (!getopts("iconv", "fto", nullptr, 0, ops, [&](char c, const char*, const char* v) {
        if (c == 'c') return skip = true;
        if (c == 'l') { ops.n = 0; from = -2; return true; }
        if (c == 'o') { outName = v; return true; }
        if (c == 'f' || c == 't') { int s = charsetOf(v); if (s < 0) fail(1, "кодировки %s не знаю", v); (c == 'f' ? from : to) = s; return s >= 0; }
        return false;
    })) { g_status = 1; return; }
    if (from == -2) { pr("UTF-8 UTF-16LE UTF-16BE CP1251 CP866 KOI8-R LATIN1\n"); return; }
    FileText t; if (!openInput(ops.n ? ops.v[0] : nullptr, t)) return;
    Str out; const u8* d = reinterpret_cast<const u8*>(t.d);
    for (u64 i = 0; i < t.n;) {
        u32 cp;
        if (from == CS_UTF8) {
            int l = d[i] < 0x80 ? 1 : u8Len(d[i]);
            if (i + (u64)l > t.n) break;
            if (l == 1) cp = d[i]; else { cp = d[i] & (0xFFu >> (l + 1)); for (int k = 1; k < l; ++k) cp = cp << 6 | (d[i + (u64)k] & 0x3F); }
            i += (u64)l;
        } else if (from == CS_16LE || from == CS_16BE) {
            if (i + 1 >= t.n) break;
            auto unit = [&](u64 o) { return from == CS_16LE ? (u32)(d[o] | d[o + 1] << 8) : (u32)(d[o] << 8 | d[o + 1]); };
            cp = unit(i); i += 2;
            if (cp >= 0xD800 && cp < 0xDC00 && i + 1 < t.n) { cp = 0x10000 + ((cp - 0xD800) << 10) + (unit(i) - 0xDC00); i += 2; }
            if (cp == 0xFEFF && out.n == 0) continue;
        } else cp = byteCp(from, d[i++]);
        if (to == CS_UTF8) {
            char b[4]; int l = 0;
            if (cp >= 0x10000) { b[0] = (char)(0xF0 | cp >> 18); b[1] = (char)(0x80 | (cp >> 12 & 63)); b[2] = (char)(0x80 | (cp >> 6 & 63)); b[3] = (char)(0x80 | (cp & 63)); l = 4; } else l = utf8enc(cp, b);
            out.add(b, l);
        } else if (to == CS_16LE || to == CS_16BE) {
            auto put = [&](u32 u) { char b[2] = { (char)(to == CS_16LE ? u : u >> 8), (char)(to == CS_16LE ? u >> 8 : u) }; out.add(b, 2); };
            if (cp >= 0x10000) { put(0xD800 + ((cp - 0x10000) >> 10)); put(0xDC00 + ((cp - 0x10000) & 0x3FF)); } else put(cp);
        } else {
            int hit = cp < 0x80 ? (int)cp : -1; for (int c = 0x80; hit < 0 && c < 256; ++c) if (byteCp(to, (u8)c) == cp) hit = c;
            if (hit < 0) { if (skip) continue; fail(1, "буквы с кодом U+%04x в этой кодировке нет (ключ -c пропускает такие)", cp); return; }
            out.addc((char)hit);
        }
    }
    if (outName) saveFile(outName, out.c(), (u64)out.n); else prN(out.c(), (u64)out.n);
}

void xDos2unix() {
    bool toDos = streq(g_argv[0], "unix2dos"); Operands ops;
    if (!getopts(g_argv[0], "", nullptr, 0, ops, noOptions)) { g_status = 1; return; }
    for (int i = 0; i < (ops.n ? ops.n : 1); ++i) {
        FileText t; if (!openInput(ops.n ? ops.v[i] : nullptr, t)) continue;
        Str o; for (u64 k = 0; k < t.n; ++k) { if (t.d[k] == '\r' && k + 1 < t.n && t.d[k + 1] == '\n') continue; if (toDos && t.d[k] == '\n') o.addc('\r'); o.addc(t.d[k]); }
        if (ops.n) saveFile(ops.v[i], o.c(), (u64)o.n); else prN(o.c(), (u64)o.n);
    }
}

// ---- что это за файл ----

const char* fileKind(const u8* d, u64 n, char* extra) {
    extra[0] = 0;
    auto is = [&](u64 at, const char* m, int l) { return n >= at + (u64)l && !memcmp(d + at, m, (u64)l); };
    auto be32 = [&](u64 o) { return (u32)d[o] << 24 | (u32)d[o + 1] << 16 | (u32)d[o + 2] << 8 | d[o + 3]; };
    if (!n) return "empty";
    if (is(0, "\x7f" "ELF", 4) && n > 19) { sf(extra, 80, "%s, %s, %s", d[4] == 2 ? "64-bit LSB" : "32-bit LSB", d[16] == 2 ? "executable" : d[16] == 3 ? "pie/shared object" : "relocatable", d[18] == 62 ? "x86-64" : d[18] == 183 ? "ARM aarch64" : d[18] == 3 ? "Intel 80386" : "?"); return "ELF"; }
    if (is(0, "\x89PNG\r\n\x1a\n", 8) && n > 26) { sf(extra, 80, "%u x %u, %d-bit", be32(16), be32(20), d[24]); return "PNG image data"; }
    if (is(0, "\xff\xd8\xff", 3)) return "JPEG image data";
    if (is(0, "GIF8", 4) && n > 10) { sf(extra, 80, "%d x %d", d[6] | d[7] << 8, d[8] | d[9] << 8); return "GIF image data"; }
    if (is(0, "RIFF", 4) && is(8, "WAVE", 4)) return "RIFF (little-endian) data, WAVE audio";
    if (is(0, "RIFF", 4) && is(8, "WEBP", 4)) return "RIFF (little-endian) data, Web/P image";
    if (is(0, "RIFF", 4) && is(8, "AVI ", 4)) return "RIFF (little-endian) data, AVI";
    if (is(0, "BM", 2) && n > 26 && !d[6] && !d[7]) return "PC bitmap";
    if (is(0, "qoif", 4) && n > 12) { sf(extra, 80, "%u x %u", be32(4), be32(8)); return "QOI image data"; }
    if (is(0, "%PDF-", 5)) { sf(extra, 80, "version %c.%c", n > 5 ? d[5] : '?', n > 7 ? d[7] : '?'); return "PDF document"; }
    if (is(0, "PK\3\4", 4)) {
        if (is(30, "mimetypeapplication/epub", 24)) return "EPUB document";
        if (is(30, "mimetypeapplication/vnd.oasis.opendocument.text", 47)) return "OpenDocument Text";
        if (is(30, "mimetypeapplication/vnd.oasis.opendocument.spre", 47)) return "OpenDocument Spreadsheet";
        for (u64 i = 30; i + 16 < n && i < 65536; ++i) { if (is(i, "word/", 5)) return "Microsoft Word 2007+"; if (is(i, "xl/", 3)) return "Microsoft Excel 2007+"; if (is(i, "ppt/", 4)) return "Microsoft PowerPoint 2007+"; }
        return "Zip archive data";
    }
    if (is(0, "\xd0\xcf\x11\xe0", 4)) return "Composite Document File V2 (doc, xls, ppt)";
    if (is(0, "{\\rtf", 5)) return "Rich Text Format data";
    if (is(0, "7z\xbc\xaf\x27\x1c", 6)) return "7-zip archive data";
    if (is(0, "Rar!", 4)) return "RAR archive data";
    if (is(0, "\x1f\x8b", 2)) return "gzip compressed data";
    if (is(0, "\x28\xb5\x2f\xfd", 4)) return "Zstandard compressed data";
    if (is(0, "BZh", 3)) return "bzip2 compressed data";
    if (is(0, "\xfd" "7zXZ", 5)) return "XZ compressed data";
    if (is(257, "ustar", 5)) return "POSIX tar archive";
    if (is(0, "ID3", 3) || (d[0] == 0xFF && n > 1 && (d[1] & 0xE6) == 0xE2)) return "Audio file, MPEG layer III";
    if (is(0, "OggS", 4)) return "Ogg data"; if (is(0, "fLaC", 4)) return "FLAC audio";
    if (is(4, "ftyp", 4)) return "ISO Media, MP4"; if (is(0, "\x1a\x45\xdf\xa3", 4)) return "Matroska / WebM data";
    if (is(0, "YKTX", 4)) return "документ ЫвакОС (YKTX)"; if (is(0, "MZ", 2)) return "PE32 / MS-DOS executable";
    if (is(0, "SQLite format 3", 15)) return "SQLite 3.x database"; if (is(32769, "CD001", 5)) return "ISO 9660 CD-ROM filesystem data";
    if (n > 1024 && is(1080, "\x53\xef", 2)) return "Linux ext2/ext3/ext4 filesystem data"; if (is(3, "NTFS    ", 8)) return "NTFS boot sector";
    if (is(0, "\0asm", 4)) return "WebAssembly module"; if (is(0, "wOF2", 4)) return "Web Open Font Format 2"; if (is(0, "\0\1\0\0", 4) && n > 12) return "TrueType Font data";
    if (is(0, "#!", 2)) { int k = 0; for (u64 i = 2; i < n && d[i] != '\n' && k < 60; ++i) extra[k++] = (char)d[i]; extra[k] = 0; return "script, text executable"; }
    if (is(0, "\xff\xfe", 2)) return "Unicode text, UTF-16, little-endian"; if (is(0, "\xef\xbb\xbf", 3)) return "Unicode text, UTF-8 (with BOM)";
    bool hi = false, utf = true, crlf = false;
    for (u64 i = 0; i < n; ++i) {
        u8 c = d[i];
        if (c < 32 && c != '\n' && c != '\r' && c != '\t' && c != 27 && c != 12) return "data";
        if (c == '\r' && i + 1 < n && d[i + 1] == '\n') crlf = true;
        if (c < 0x80) continue;
        hi = true; int l = (c >> 5) == 6 ? 2 : (c >> 4) == 14 ? 3 : (c >> 3) == 30 ? 4 : 0;
        if (!l) { utf = false; continue; }
        for (int k = 1; k < l && i + (u64)k < n; ++k) if ((d[i + (u64)k] & 0xC0) != 0x80) utf = false;
        if (utf) i += (u64)l - 1;
    }
    if (crlf) sf(extra, 80, "with CRLF line terminators");
    if (is(0, "<?xml", 5)) return "XML document text"; if (is(0, "<!DOCTYPE html", 14) || is(0, "<!doctype html", 14) || is(0, "<html", 5)) return "HTML document text";
    return !hi ? "ASCII text" : utf ? "Unicode text, UTF-8 text" : "Non-UTF text (скорее всего cp1251: iconv -f cp1251)";
}

void xFile() {
    bool brief = false; Operands ops;
    if (!getopts("file", "", nullptr, 0, ops, [&](char c, const char*, const char*) { return c == 'b' ? brief = true : c == 'L'; }) || !ops.n) { if (!ops.n) pr("file <файл>...\n"); g_status = 1; return; }
    HeapBuf b(65536); if (!b.d) return;
    for (int i = 0; i < ops.n; ++i) {
        fs::Node* f = fs::lookup(ops.v[i], g_cwd);
        if (!brief) pf("%s: ", ops.v[i]);
        if (!f) { pr("cannot open (нет такого файла)\n"); g_status = 1; continue; }
        if (f->isDir) { pr("directory\n"); continue; }
        if ((f->mode & fs::M_TYPE) == fs::M_BLK) { pr("block special\n"); continue; }
        if ((f->mode & fs::M_TYPE) == fs::M_CHR) { pr("character special\n"); continue; }
        if (!canRead(f, "file", ops.v[i])) { g_status = 1; continue; }
        i64 n = fs::readAt(f, 0, b.d, 65536);
        char ex[96]; const char* k = fileKind(b.d, n > 0 ? (u64)n : 0, ex);
        pr(k); if (ex[0]) pf(", %s", ex); pr("\n");
    }
}

// Текст любого документа, который открывают "Документы".
void xDocText() {
    Operands ops; const char* save = nullptr;
    if (!getopts("doctext", "o", nullptr, 0, ops, [&](char c, const char*, const char* v) { if (c == 'o') save = v; return c == 'o'; }) || !ops.n) {
        pr("doctext <документ>            текст из doc, docx, xls, xlsx, ppt, pptx, odt, ods, rtf, epub, fb2, csv, md\ndoctext -o новый.docx <документ>   пересохранить в docx\n"); g_status = 1; return;
    }
    for (int i = 0; i < ops.n; ++i) {
        FileText t; if (!openInput(ops.v[i], t)) continue;
        doc::Result r; u64 len = 0; u8* y = doc::convert(reinterpret_cast<const u8*>(t.d), t.n, ops.v[i], len, r);
        if (!y) { fail(1, "%s: %s", ops.v[i], r.error ? r.error : "не хватает памяти"); continue; }
        if (save) {
            u64 n = 0; u8* d = doc::toDocx(y, len, n);
            if (d) { saveFile(save, reinterpret_cast<char*>(d), n); heap::kfree(d); } else fail(1, "%s: не хватает памяти", save);
        } else { prN(reinterpret_cast<char*>(y) + 12, unzip::le32(y + 8)); pr("\n"); if (r.cutShort) note("документ показан не целиком\n"); }
        heap::kfree(y);
    }
}

// ---- архивы ----

// Снять сжатие в Str. what - untar::gunzip или untar::unzstd.
template <typename F> bool plainTo(const char* name, const FileText& t, Str& out, F&& what) {
    u64 got = 0;
    const char* e = what(reinterpret_cast<const u8*>(t.d), t.n, [&](u64 n) { return n <= 0x7FFFFFF0 && out.reserve((int)n) ? reinterpret_cast<u8*>(out.d) : nullptr; }, got);
    if (e) { fail(1, "%s: %s", name, e); return false; }
    out.n = (int)got; out.d[got] = 0;
    return true;
}
bool gunzip(const char* name, const FileText& t, Str& out) { return plainTo(name, t, out, [](const u8* d, u64 n, auto&& r, u64& g) { return untar::gunzip(d, n, r, g); }); }
bool unzstd(const char* name, const FileText& t, Str& out) { return plainTo(name, t, out, [](const u8* d, u64 n, auto&& r, u64& g) { return untar::unzstd(d, n, r, g); }); }

bool gzipTo(const char* d, u64 n, Str& out) {
    HeapBuf scratch(sizeof(i32) * deflate::HASH_N);
    u64 cap = n + n / 8 + 1024;
    if (!scratch.d || cap > 0x7FFFFFFF || !out.reserve((int)cap + 18)) { fail(1, "не хватает памяти"); return false; }
    static const u8 H[10] = { 0x1F, 0x8B, 8, 0, 0, 0, 0, 0, 0, 3 };
    memcpy(out.d, H, 10);
    u64 z = deflate::encode(reinterpret_cast<const u8*>(d), n, reinterpret_cast<u8*>(out.d) + 10, cap, reinterpret_cast<i32*>(scratch.d));
    if (!z) { fail(1, "не сжалось"); return false; }
    u8* e = reinterpret_cast<u8*>(out.d) + 10 + z;
    zip::le32(e, deflate::crc32(reinterpret_cast<const u8*>(d), n)); zip::le32(e + 4, (u32)n);
    out.n = (int)(z + 18); out.d[out.n] = 0;
    return true;
}

bool endsWith(const char* s, const char* e) { int a = (int)strlen(s), b = (int)strlen(e); return a > b && streq(s + a - b, e); }

void xGzip() {
    const char* cmd = g_argv[0]; bool zst = streq(cmd, "unzstd") || streq(cmd, "zstd") || streq(cmd, "zstdcat");
    bool dec = streq(cmd, "gunzip") || streq(cmd, "zcat") || streq(cmd, "unzstd") || streq(cmd, "zstdcat"), toOut = streq(cmd, "zcat") || streq(cmd, "zstdcat"), keep = zst; Operands ops;
    if (!getopts(cmd, "", nullptr, 0, ops, [&](char c, const char*, const char*) { switch (c) { case 'd': dec = true; return true; case 'c': toOut = true; return true; case 'k': keep = true; return true; case 'f': case 'v': case 'q': case '0': return true; } return false; })) { g_status = 1; return; }
    if (zst && !dec) { fail(1, "сжимать в zstd не умею, только распаковывать: zstd -d файл.zst"); return; }
    for (int i = 0; i < (ops.n ? ops.n : 1); ++i) {
        const char* a = ops.n ? ops.v[i] : nullptr; FileText t; Str out;
        if (!openInput(a, t)) continue;
        if (!(dec ? zst ? unzstd(a ? a : "вход", t, out) : gunzip(a ? a : "вход", t, out) : gzipTo(t.d, t.n, out))) continue;
        if (!a || toOut) { prN(out.c(), (u64)out.n); continue; }
        char nm[300]; const char* ext = zst ? ".zst" : ".gz";
        if (dec) {
            if (endsWith(a, ext)) { strcpyN(nm, a, sizeof(nm)); nm[strlen(nm) - strlen(ext)] = 0; }
            else if (endsWith(a, ".tgz")) { strcpyN(nm, a, sizeof(nm)); int l = (int)strlen(nm); nm[l - 2] = 'a'; nm[l - 1] = 'r'; }
            else { fail(1, "%s: непонятное окончание, распакую с ключом -c", a); continue; }
        } else sf(nm, sizeof(nm), "%s.gz", a);
        if (!saveFile(nm, out.c(), (u64)out.n)) continue;
        if (!keep) { fs::Node* f = fs::resolve(a, g_cwd); if (f && (!curUid() || fs::canChange(f, curUid()))) fs::remove(f); }
    }
}

// Имя из чужого архива не должно выводить за папку распаковки.
bool safeName(const char* s) {
    if (!*s || *s == '/') return false;
    for (const char* p = s; *p;) { const char* e = p; while (*e && *e != '/') ++e; if (e - p == 2 && p[0] == '.' && p[1] == '.') return false; p = *e ? e + 1 : e; }
    return true;
}
// Путь внутри папки назначения вместе с родителями. false - нельзя писать.
bool extractTo(const char* dir, const char* name, bool isDir, const char* d, u64 n) {
    if (!safeName(name)) { fail(1, "%s: опасное имя в архиве, пропускаю", name); return true; }
    fs::Node* base = fs::resolve(dir, g_cwd);
    if (!base || !base->isDir) { fail(1, "%s: нет такой папки", dir); return false; }
    if (curUid() && !fs::canCreateIn(base, curUid())) { fail(1, "%s: сюда писать нельзя", dir); return false; }
    char part[256];
    for (const char* p = name; *p;) {
        const char* e = p; while (*e && *e != '/') ++e;
        int l = (int)(e - p); if (l > 255) l = 255;
        memcpy(part, p, (u64)l); part[l] = 0;
        bool last = !*e || !e[1];
        if (l && !streq(part, ".")) {
            fs::Node* c = fs::find(base, part);
            if (!last || isDir) {
                if (!c) c = fs::mkdir(base, part);
                if (!c || !c->isDir || (curUid() && !fs::canCreateIn(c, curUid()))) { fail(1, "%s: не создаётся папка", name); return true; }
                base = c;
            } else {
                if (c && (c->isDir || (curUid() && !fs::canWrite(c, curUid())))) { fail(1, "%s: не перезаписывается", name); return true; }
                if (!c) c = fs::createFile(base, part);
                if (!c || !fs::write(c, d ? d : "", n, false)) { fail(1, "%s: не записался (нет места?)", name); return false; }
            }
        }
        if (last) break;
        p = e + 1;
    }
    return true;
}

void zipDate(u16 date, u16 time, char* out) { sf(out, 24, "%d-%02d-%02d %02d:%02d", 1980 + (date >> 9), date >> 5 & 15, date & 31, time >> 11, time >> 5 & 63); }

void xUnzip() {
    bool list = false, toOut = false, over = false, quiet = false, test = false; const char* dir = "."; Operands ops;
    if (!getopts("unzip", "d", nullptr, 0, ops, [&](char c, const char*, const char* v) { switch (c) { case 'l': case 'v': list = true; return true; case 'p': toOut = true; return true; case 'o': over = true; return true; case 'n': return true; case 'q': quiet = true; return true; case 't': test = true; return true; case 'd': dir = v; return true; } return false; }) || !ops.n) { if (!ops.n) pr("unzip [-l] [-p] [-o] [-t] [-d папка] <архив.zip> [имя]...\n"); g_status = 1; return; }
    FileText t; if (!openInput(ops.v[0], t)) return;
    unzip::Archive z;
    if (!z.open(reinterpret_cast<const u8*>(t.d), t.n)) { fail(9, "%s: это не zip", ops.v[0]); return; }
    if (!streq(dir, ".") && !fs::resolve(dir, g_cwd)) { char p[256]; const char* a = dir; if (denyPath(dir, "unzip")) { g_status = 1; return; } if (a[0] == '/') strcpyN(p, a, sizeof(p)); else { fs::pathOf(g_cwd, p, sizeof(p)); int l = (int)strlen(p); sf(p + l, 256 - l, "%s%s", p[l - 1] == '/' ? "" : "/", a); } fs::mkdirs(p); }
    if (list) pf("Archive:  %s\n%9s  %-16s  %s\n---------  ----------------  ----\n", ops.v[0], "Length", "Date      Time", "Name");
    unzip::Entry e; z.rewind(); u64 total = 0; int files = 0;
    while (z.next(e) && !g_cancel) {
        char nm[520]; if (e.utf8) strcpyN(nm, e.name, sizeof(nm)); else { int k = 0; bool hi = false; for (const char* p = e.name; *p; ++p) if ((u8)*p >= 0x80) hi = true;
            // Без пометки UTF-8 русские имена обычно в cp866 (архивы из Windows). Если это уже UTF-8, оставляем.
            bool u = true; for (const u8* p = (const u8*)e.name; *p; ++p) if (*p >= 0x80) { if ((*p & 0xE0) == 0xC0 && (p[1] & 0xC0) == 0x80) ++p; else { u = false; break; } }
            if (!hi || u) strcpyN(nm, e.name, sizeof(nm)); else { for (const u8* p = (const u8*)e.name; *p && k < 512; ++p) k += utf8enc(cp866(*p), nm + k); nm[k] = 0; } }
        bool want = ops.n == 1; for (int i = 1; i < ops.n; ++i) if (globMatch(ops.v[i], nm)) want = true;
        if (!want) continue;
        ++files; total += e.size;
        if (list) { char dt[24]; zipDate(e.dosDate, e.dosTime, dt); pf("%9lu  %-16s  %s\n", e.size, dt, nm); continue; }
        if (e.dir) { if (!test && !toOut) { if (!quiet) pf("   creating: %s\n", nm); if (!extractTo(dir, nm, true, nullptr, 0)) return; } continue; }
        if (e.encrypted) { fail(1, "%s: под паролем, такие не открываю", nm); continue; }
        if (e.size > (512ull << 20)) { fail(1, "%s: слишком большой", nm); continue; }
        HeapBuf b(e.size + 1); if (!b.d) { fail(1, "%s: не хватает памяти", nm); continue; }
        if (!z.extract(e, b.d)) { fail(1, "%s: испорчен или сжат незнакомым способом", nm); continue; }
        if (test) { pf("    testing: %-40s OK\n", nm); continue; }
        if (toOut) { prN(reinterpret_cast<char*>(b.d), e.size); continue; }
        if (!over) { char p[800]; sf(p, sizeof(p), "%s/%s", dir, nm); if (fs::resolve(p, g_cwd)) { if (!quiet) pf("   есть уже: %s (перезаписать: -o)\n", nm); continue; } }
        if (!quiet) pf("  inflating: %s\n", nm);
        if (!extractTo(dir, nm, false, reinterpret_cast<char*>(b.d), e.size)) return;
    }
    if (list) pf("---------                    -------\n%9lu                    %d files\n", total, files);
    if (!files) fail(11, "ничего не нашлось");
}

// Обойти файлы для zip и tar. fn(узел, имя в архиве) -> false остановит.
template <typename Fn>
bool walkFiles(fs::Node* f, char* path, int len, bool rec, int depth, Fn&& fn) {
    if (g_cancel || depth > 64) return false;
    if (!fs::permits(f, curUid(), f->isDir ? fs::M_R | fs::M_X : fs::M_R)) { fail(1, "%s: нет доступа", path); return true; }
    if (!fn(f, path)) return false;
    if (!f->isDir || !rec) return true;
    fs::list(f);
    for (fs::Node* c = f->firstChild; c; c = c->nextSibling) {
        int nl = (int)strlen(c->name); if (len + nl + 2 > 500) continue;
        path[len] = '/'; memcpy(path + len + 1, c->name, (u64)nl + 1);
        if (!walkFiles(c, path, len + 1 + nl, rec, depth + 1, fn)) return false;
        path[len] = 0;
    }
    return true;
}
int archiveName(const char* a, char* out) { while (*a == '/') ++a; while (a[0] == '.' && a[1] == '/') a += 2; strcpyN(out, a, 500); int l = (int)strlen(out); while (l > 1 && out[l - 1] == '/') out[--l] = 0; return l; }

void xZip() {
    bool rec = false; Operands ops;
    if (!getopts("zip", "", nullptr, 0, ops, [&](char c, const char*, const char*) { return c == 'r' ? rec = true : c == 'q' || c == '0'; }) || ops.n < 2) { if (ops.n < 2) pr("zip [-r] <архив.zip> <файл или папка>...\n"); g_status = 1; return; }
    constexpr int MAX = 4096;
    HeapBuf eb(sizeof(zip::Entry) * MAX); zip::Entry* e = reinterpret_cast<zip::Entry*>(eb.d); if (!e) return;
    Str names; HeapBuf offs(sizeof(int) * MAX); int* off = reinterpret_cast<int*>(offs.d); int n = 0; u64 sum = 0; bool ok = off != nullptr;
    char* path = static_cast<char*>(heap::kmalloc(512)); if (!path) return;
    for (int i = 1; i < ops.n && ok; ++i) {
        fs::Node* f = fs::resolve(ops.v[i], g_cwd); if (!f) { fail(1, "%s: нет такого файла", ops.v[i]); continue; }
        int l = archiveName(ops.v[i], path);
        ok = walkFiles(f, path, l, rec, 0, [&](fs::Node* x, const char* p) {
            if (n >= MAX) { fail(1, "больше %d файлов не соберу", MAX); return false; }
            zip::Entry& z = e[n]; z = {}; z.dir = x->isDir;
            rtc::DateTime d = rtc::localFromEpoch(x->mtime); if (d.year >= 1980) { z.dosDate = (u16)((d.year - 1980) << 9 | d.month << 5 | d.day); z.dosTime = (u16)(d.hour << 11 | d.minute << 5 | d.second / 2); }
            if (!x->isDir) {
                u64 sz = fs::sizeOf(x); sum += sz; if (sum > (512ull << 20)) { fail(1, "больше 512 МБ не соберу"); return false; }
                u8* b = static_cast<u8*>(heap::kmalloc(sz + 1)); if (!b) { fail(1, "не хватает памяти"); return false; }
                z.data = b; z.len = sz; if (sz && fs::readAt(x, 0, b, sz) != (i64)sz) fail(1, "%s: не читается", p);
            }
            off[n++] = names.n; names.adds(p); names.addc(0); pf("  adding: %s%s\n", p, x->isDir ? "/" : ""); return true;
        });
    }
    if (ok && n) {
        for (int i = 0; i < n; ++i) e[i].name = names.c() + off[i];
        u64 cap = zip::bound(e, n); HeapBuf out(cap), sc(sizeof(i32) * deflate::HASH_N); u64 len = out.d && sc.d ? zip::build(e, n, out.d, cap, reinterpret_cast<i32*>(sc.d)) : 0;
        char nm[300]; strcpyN(nm, ops.v[0], 290); if (!endsWith(nm, ".zip")) { int l = (int)strlen(nm); strcpyN(nm + l, ".zip", 8); }
        if (!len) fail(1, "архив не собрался, не хватает памяти"); else saveFile(nm, reinterpret_cast<char*>(out.d), len);
    }
    for (int i = 0; i < n; ++i) if (e[i].data) heap::kfree(const_cast<u8*>(e[i].data));
    heap::kfree(path);
}

void tarRead(const char* d, u64 n, bool list, bool toOut, bool verbose, const char* dir, const Operands& ops, int strip) {
    untar::Reader r(d, n); untar::Item e;
    while (!g_cancel && r.next(e)) {
        const char* use = e.name;
        for (int k = 0; k < strip && *use; ++k) { while (*use && *use != '/') ++use; if (*use) ++use; }
        if (!*use) continue;
        bool want = ops.n == 0; for (int i = 0; i < ops.n; ++i) { int l = (int)strlen(ops.v[i]); if (globMatch(ops.v[i], use) || (!strncmp(ops.v[i], use, (u64)l) && (use[l] == '/' || (l && use[l - 1] == '/')))) want = true; }
        if (!want) continue;
        bool isDir = e.isDir();
        if (list) {
            if (verbose) { rtc::DateTime t = rtc::localFromEpoch(e.mtime); u32 m = e.mode; char s[11] = "-rwxrwxrwx"; if (isDir) s[0] = 'd'; else if (e.type == '2') s[0] = 'l'; for (int i = 0; i < 9; ++i) if (!(m >> (8 - i) & 1)) s[i + 1] = '-'; pf("%s %10lu %d-%02d-%02d %02d:%02d ", s, e.size, t.year, t.month, t.day, t.hour, t.minute); }
            pr(use); if (e.type == '2') pf(" -> %s", e.link); pr("\n"); continue;
        }
        if (!e.isFile() && !isDir) { fail(2, "%s: ссылки и устройства не умею, пропускаю", use); continue; }
        if (toOut) { prN(e.body, e.size); continue; }
        if (verbose) pf("%s\n", use);
        if (!extractTo(dir, use, isDir, e.body, e.size)) return;
    }
    if (r.error) fail(2, "%s", r.error);
}

void xTar() {
    // tar xzf a.tgz, tar -xzf a.tgz, tar --extract -f a.tgz: первый довод может быть без минуса.
    char mode = 0; bool toOut = false, gz = false, verbose = false, zst = false; const char* file = nullptr; const char* dir = "."; int strip = 0; Operands ops;
    bool need = false, bad = false;
    for (int i = 1; i < g_argc && !bad; ++i) {
        const char* a = g_argv[i];
        if (a[0] == '-' && a[1] == '-') { if (!strncmp(a, "--strip-components=", 19)) bad = !parseNum(a + 19, strip); else if (streq(a, "--extract")) mode = 'x'; else if (streq(a, "--create")) mode = 'c'; else if (streq(a, "--list")) mode = 't'; else if (streq(a, "--gzip")) gz = true; else if (streq(a, "--zstd")) zst = true; else bad = true; continue; }
        if (i > 1 && a[0] != '-') { if (need && !file) { file = a; need = false; } else ops.add(a); continue; }
        for (const char* p = a[0] == '-' ? a + 1 : a; *p; ++p)
            switch (*p) { case 'x': case 'c': case 't': mode = *p; break; case 'z': gz = true; break; case 'v': verbose = true; break; case 'O': toOut = true; break; case 'p': case 'a': break;
                          case 'f': if (p[1] && a[0] == '-') { file = p + 1; p += strlen(p) - 1; } else need = true; break;
                          case 'C': if (i + 1 < g_argc) dir = g_argv[++i]; else bad = true; break; default: bad = true; }
    }
    if (bad || !mode || (mode == 'c' && !ops.n)) { pr("tar -czf архив.tar.gz папка...    собрать (z - сжать)\ntar -xf архив [-C куда] [имя]...  распаковать (сжатие узнаётся само: gzip, zstd)\ntar -tvf архив                    список\n"); g_status = 2; return; }
    if (mode != 'c') {
        FileText t; if (!openInput(file, t)) { g_status = 2; return; }
        const u8* d = reinterpret_cast<const u8*>(t.d); Str un; const char* p = t.d; u64 n = t.n; (void)zst;
        if (n > 4 && d[0] == 0x1F && d[1] == 0x8B) { if (!gunzip(file ? file : "вход", t, un)) return; p = un.c(); n = (u64)un.n; }
        else if (n > 4 && unzip::le32(d) == 0xFD2FB528u) { if (!unzstd(file ? file : "вход", t, un)) return; p = un.c(); n = (u64)un.n; }
        else if (n > 5 && (!memcmp(d, "BZh", 3) || !memcmp(d + 1, "7zXZ", 4))) { fail(2, "сжатие bzip2 и xz пока не умею"); return; }
        tarRead(p, n, mode == 't', toOut, verbose, dir, ops, strip);
        return;
    }
    if (file && (endsWith(file, ".gz") || endsWith(file, ".tgz"))) gz = true;
    Str out; char* path = static_cast<char*>(heap::kmalloc(512)); if (!path) return;
    auto header = [&](const char* name, u64 size, u32 mode, u32 mtime, char type) {
        u8 h[512]; memset(h, 0, 512); memcpy(h, name, strlen(name) < 100 ? strlen(name) : 100);
        auto oct = [&](int at, int w, u64 v) { for (int i = w - 2; i >= 0; --i) { h[at + i] = (u8)('0' + (v & 7)); v >>= 3; } };
        oct(100, 8, mode); oct(108, 8, 0); oct(116, 8, 0); oct(124, 12, size); oct(136, 12, mtime); h[156] = (u8)type; memcpy(h + 257, "ustar\00000", 8);
        memset(h + 148, ' ', 8); u32 s = 0; for (u8 b : h) s += b; for (int i = 5; i >= 0; --i) { h[148 + i] = (u8)('0' + (s & 7)); s >>= 3; } h[154] = 0;
        out.add(reinterpret_cast<char*>(h), 512);
    };
    auto pad = [&]() { static const char Z[512] = {}; if (out.n % 512) out.add(Z, 512 - out.n % 512); };
    bool ok = true;
    for (int i = 0; i < ops.n && ok; ++i) {
        fs::Node* f = fs::resolve(ops.v[i], g_cwd); if (!f) { fail(2, "%s: нет такого файла", ops.v[i]); continue; }
        int l = archiveName(ops.v[i], path);
        ok = walkFiles(f, path, l, true, 0, [&](fs::Node* x, const char* p) {
            char nm[520]; sf(nm, sizeof(nm), "%s%s", p, x->isDir ? "/" : ""); u64 sz = x->isDir ? 0 : fs::sizeOf(x);
            if ((u64)out.n + sz > (512ull << 20)) { fail(2, "больше 512 МБ не соберу"); return false; }
            if (strlen(nm) > 100) { header("././@LongLink", strlen(nm) + 1, 0644, 0, 'L'); out.add(nm, (int)strlen(nm) + 1); pad(); }
            header(nm, sz, x->mode & 0777, x->mtime, x->isDir ? '5' : '0');
            if (sz) { if (!out.reserve(out.n + (int)sz)) { fail(2, "не хватает памяти"); return false; } if (fs::readAt(x, 0, out.d + out.n, sz) != (i64)sz) { fail(2, "%s: не читается", p); return false; } out.n += (int)sz; out.d[out.n] = 0; pad(); }
            if (verbose) pf("%s\n", nm);
            return true;
        });
    }
    heap::kfree(path);
    if (!ok) return;
    static const char Z[1024] = {}; out.add(Z, 1024);
    Str z; if (gz && !gzipTo(out.c(), (u64)out.n, z)) return;
    const Str& r = gz ? z : out;
    if (file && !streq(file, "-")) saveFile(file, r.c(), (u64)r.n); else prN(r.c(), (u64)r.n);
}

// ---- файлы: dd, truncate, mktemp, realpath, locate ----

void xDd() {
    const char* in = nullptr; const char* outName = nullptr; u64 bs = 512, count = ~0ull, skip = 0, seek = 0;
    for (int i = 1; i < g_argc; ++i) {
        const char* a = g_argv[i]; bool ok = true;
        if (!strncmp(a, "if=", 3)) in = a + 3; else if (!strncmp(a, "of=", 3)) outName = a + 3; else if (!strncmp(a, "bs=", 3)) ok = parseSize(a + 3, bs) && bs && bs <= (64u << 20);
        else if (!strncmp(a, "count=", 6)) ok = parseSize(a + 6, count); else if (!strncmp(a, "skip=", 5)) ok = parseSize(a + 5, skip); else if (!strncmp(a, "seek=", 5)) ok = parseSize(a + 5, seek);
        else ok = !strncmp(a, "status=", 7) || !strncmp(a, "conv=", 5) || !strncmp(a, "oflag=", 6);
        if (!ok) { fail(1, "непонятно: %s", a); return; }
    }
    if (outName && !strncmp(outName, "/dev/", 5) && !streq(outName, "/dev/null")) { fail(1, "на диски напрямую не пишу: так стирают систему по ошибке. Для этого есть Установка и Файлы."); return; }
    if (seek) { fail(1, "seek не поддерживается"); return; }
    u64 t0 = pit::ticks(); Str out; const char* d = nullptr; u64 n = 0; FileText t; constexpr u64 LIM = 512ull << 20;
    if (in && (streq(in, "/dev/zero") || streq(in, "/dev/urandom") || streq(in, "/dev/random"))) {
        if (count == ~0ull || count > LIM / bs) { fail(1, "сколько писать? count=N, всего не больше 512 МБ"); return; }
        n = bs * count; if (!out.reserve((int)n)) { fail(1, "не хватает памяти"); return; }
        if (streq(in, "/dev/zero")) memset(out.d, 0, n); else for (u64 k = 0; k < n && !g_cancel; k += 4096) net::tls::randomBytes(out.d + k, n - k < 4096 ? (int)(n - k) : 4096);
        d = out.d;
    } else if (in) {
        fs::Node* f = fs::resolve(in, g_cwd); if (!f || f->isDir) { fail(1, "%s: нет такого файла", in); return; }
        if (!canRead(f, "dd", in)) { g_status = 1; return; }
        u64 size = fs::sizeOf(f), at = skip > size / bs ? size : skip * bs; n = size - at; if (count < (n + bs - 1) / bs) n = count * bs;
        if (n > LIM || !out.reserve((int)n)) { fail(1, "больше 512 МБ за раз не скопирую, для этого есть cp"); return; }
        if (n && fs::readAt(f, at, out.d, n) != (i64)n) { fail(1, "%s: ошибка чтения", in); return; }
        d = out.d;
    } else { if (!openInput(nullptr, t)) return; u64 at = skip > t.n / bs ? t.n : skip * bs; d = t.d + at; n = t.n - at; if (count < (n + bs - 1) / bs) n = count * bs; }
    if (outName) { if (!saveFile(outName, d, n)) return; } else prN(d, n);
    u64 ms = (pit::ticks() - t0) * 1000 / (pit::hz() ? pit::hz() : 1000); char h[16], sp[16]; humanStr(n, h); humanStr(ms ? n * 1000 / ms : n, sp);
    // Сводка идёт в поток ошибок, чтобы не попасть в данные.
    { char m[200]; sf(m, sizeof(m), "%lu+%d records in\n%lu+%d records out\n%lu bytes (%s) copied, %lu,%03lu s, %s/s\n", n / bs, n % bs != 0, n / bs, n % bs != 0, n, h, ms / 1000, ms % 1000, sp); note(m); }
}

void xTruncate() {
    const char* sz = nullptr; Operands ops;
    if (!getopts("truncate", "s", nullptr, 0, ops, [&](char c, const char*, const char* v) { if (c == 's') { sz = v; return true; } return c == 'c'; }) || !sz || !ops.n) { pr("truncate -s размер <файл>...   (512, 4K, 10M, +1K, -1K)\n"); g_status = 1; return; }
    for (int i = 0; i < ops.n; ++i) {
        fs::Node* f = fs::resolve(ops.v[i], g_cwd); u64 was = f ? fs::sizeOf(f) : 0, v; char sg = *sz == '+' || *sz == '-' ? *sz : 0;
        if (!parseSize(sg ? sz + 1 : sz, v)) { fail(1, "непонятный размер"); return; }
        u64 n = sg == '+' ? was + v : sg == '-' ? (v > was ? 0 : was - v) : v;
        if (n > (512ull << 20)) { fail(1, "не больше 512 МБ"); return; }
        Str b; if (!b.reserve((int)n)) { fail(1, "не хватает памяти"); return; } memset(b.d, 0, n);
        u64 keep = was < n ? was : n; if (keep) { if (!canRead(f, "truncate", ops.v[i])) { g_status = 1; continue; } fs::readAt(f, 0, b.d, keep); }
        saveFile(ops.v[i], b.d, n);
    }
}

void xMktemp() {
    bool dir = hasFlag("-d"); char nm[64];
    for (int t = 0; t < 20; ++t) {
        int k = sf(nm, sizeof(nm), "/tmp/tmp."); for (int i = 0; i < 10; ++i) nm[k++] = "ABCDEFGHJKLMNPQRSTUVWXYZabcdefghijkmnopqrstuvwxyz23456789"[rnd32() % 57]; nm[k] = 0;
        if (fs::resolve(nm, nullptr)) continue;
        fs::Node* p = fs::resolve("/tmp", nullptr); if (!p) break;
        fs::Node* f = dir ? fs::mkdir(p, nm + 5) : fs::createFile(p, nm + 5); if (!f) break;
        f->mode = (u16)((f->mode & ~0777) | (dir ? 0700 : 0600)); pf("%s\n", nm); return;
    }
    fail(1, "в /tmp не пишется");
}

void xRealpath() {
    Operands ops; if (!getopts(g_argv[0], "", nullptr, 0, ops, [](char c, const char*, const char*) { return c == 'f' || c == 'e' || c == 'm'; }) || !ops.n) { if (!ops.n) pf("%s <путь>...\n", g_argv[0]); g_status = 1; return; }
    for (int i = 0; i < ops.n; ++i) {
        fs::Node* f = fs::lookup(ops.v[i], g_cwd); char p[600];
        if (f) { fs::pathOf(f, p, sizeof(p)); pf("%s\n", p); continue; }
        fs::Node* parent; const char* name;
        if (streq(g_argv[0], "realpath") && splitPath(ops.v[i], parent, name)) { fs::pathOf(parent, p, sizeof(p)); pf("%s%s%s\n", p, streq(p, "/") ? "" : "/", name); continue; }
        fail(1, "%s: нет такого пути", ops.v[i]);
    }
}

void locateWalk(fs::Node* d, const char* what, bool ci, int limit, int& hits, int depth) {
    if (depth > 40 || g_cancel || hits >= limit || !fs::permits(d, curUid(), fs::M_R | fs::M_X)) return;
    fs::list(d); bool glob = hasGlobChars(what);
    for (fs::Node* c = d->firstChild; c && hits < limit; c = c->nextSibling) {
        if (c->flags & fs::NF_VIRTUAL) continue;
        if (glob ? globMatch(what, c->name) : findCi(c->name, (int)strlen(c->name), what, ci) >= 0) { char p[600]; fs::pathOf(c, p, sizeof(p)); pf("%s\n", p); ++hits; }
        if (c->isDir) locateWalk(c, what, ci, limit, hits, depth + 1);
    }
}
void xLocate() {
    int limit = 1 << 30; bool ci = false; Operands ops;
    if (!getopts("locate", "nl", nullptr, 0, ops, [&](char c, const char*, const char* v) { if (c == 'i') return ci = true; return (c == 'n' || c == 'l') && parseNum(v, limit); }) || !ops.n) { if (!ops.n) pr("locate [-i] [-n N] <часть имени или *.шаблон>\n"); g_status = 1; return; }
    int hits = 0; locateWalk(fs::root(), ops.v[0], ci, limit, hits, 0); if (!hits) g_status = 1;
}

void xSync() { if (!fs::sync() && fs::mounted()) fail(1, "не записалось"); }

// ---- время и запуск ----

void xSleep() {
    if (g_argc < 2) { pr("sleep 5 | 0.5 | 2m | 1h\n"); g_status = 1; return; }
    u64 ms = 0;
    for (int i = 1; i < g_argc; ++i) {
        const char* p = g_argv[i]; u64 v = 0, f = 0, k = 1000; if (!((*p >= '0' && *p <= '9') || *p == '.')) { fail(1, "непонятное время: %s", p); return; }
        while (*p >= '0' && *p <= '9' && v < 100000000) v = v * 10 + (u64)(*p++ - '0'); if (*p == '.' || *p == ',') for (++p; *p >= '0' && *p <= '9'; ++p) { k /= 10; f += (u64)(*p - '0') * k; }
        ms += (v * 1000 + f) * (*p == 'm' ? 60 : *p == 'h' ? 3600 : *p == 'd' ? 86400 : 1);
    }
    u64 t0 = pit::ticks(), hz = pit::hz() ? pit::hz() : 1000; while (!g_cancel && (pit::ticks() - t0) * 1000 / hz < ms) sched::nap(10);
}

// Выполнить хвост строки аргументов как команду.
int runTail(int from) { if (from >= g_argc) return 0; return runArgv(g_argc - from, g_argv + from); }

void xTime() {
    if (g_argc < 2) { pr("time <команда>\n"); return; }
    u64 t0 = pit::ticks(); int st = runTail(1); u64 ms = (pit::ticks() - t0) * 1000 / (pit::hz() ? pit::hz() : 1000);
    // Время пишем мимо конвейера, как настоящая time.
    char m[48]; sf(m, sizeof(m), "\nreal    %lum%lu,%03lus\n", ms / 60000, ms / 1000 % 60, ms % 1000); note(m); g_status = st;
}

void xTimeout() {
    // Прерываемся тем же способом, что и Ctrl+C: команда сама смотрит на g_cancel.
    if (g_argc < 3) { pr("timeout <секунды> <команда>\n"); g_status = 125; return; }
    int s; char num[16]; strcpyN(num, g_argv[1], 16); int l = (int)strlen(num), k = 1; if (l && num[l - 1] == 's') num[l - 1] = 0; else if (l && num[l - 1] == 'm') { num[l - 1] = 0; k = 60; }
    if (!parseNum(num, s) || s < 0) { fail(125, "непонятное время: %s", g_argv[1]); return; }
    g_alarmAt = pit::ticks() + (u64)s * (u64)k * (pit::hz() ? pit::hz() : 1000); g_alarmHit = false;
    int st = runTail(2); g_alarmAt = 0;
    if (g_alarmHit) { g_cancel = false; g_alarmHit = false; st = 124; } g_status = st;
}

void xWatch() {
    int sec = 2, i = 1; for (; i < g_argc && g_argv[i][0] == '-'; ++i) if (streq(g_argv[i], "-n") && i + 1 < g_argc) parseNum(g_argv[++i], sec);
    if (i >= g_argc) { pr("watch [-n секунд] <команда>\n"); g_status = 1; return; }
    if (sec < 1) sec = 1;
    while (!g_cancel) {
        Sink f; Sink* was = g_out; g_out = &f; runTail(i); g_out = was;
        g_sbLen = 0; g_sb[0] = 0; term::clear(); rtc::DateTime d = rtc::local(); pf("Каждые %d с: ", sec); for (int k = i; k < g_argc; ++k) pf("%s ", g_argv[k]); pf("   %02d:%02d:%02d\n\n", d.hour, d.minute, d.second);
        if (f.d) prN(f.d, f.n); sinkFree(f); for (int k = 0; k < sec * 20 && !g_cancel; ++k) sched::nap(50);
    }
}

void xYes() {
    // В настоящем yes строк бесконечно много. Конвейер у нас ждёт конца команды, поэтому туда идёт 10000.
    Str s; if (g_argc < 2) s.adds("y"); for (int i = 1; i < g_argc; ++i) { if (i > 1) s.addc(' '); s.adds(g_argv[i]); } s.addc('\n');
    for (int i = 0; !g_cancel && (!g_out || i < 10000); ++i) { pr(s.c()); if (!g_out) sched::nap(5); }
}

void xFactor() {
    for (int i = 1; i < g_argc; ++i) {
        u64 v = 0; const char* p = g_argv[i]; while (*p >= '0' && *p <= '9' && v < 1000000000000000000ull) v = v * 10 + (u64)(*p++ - '0');
        if (*p || p == g_argv[i]) { fail(1, "%s: не число (или слишком большое)", g_argv[i]); continue; }
        pf("%lu:", v); for (u64 d = 2; d * d <= v && !g_cancel; d += d == 2 ? 1 : 2) while (v % d == 0) { pf(" %lu", d); v /= d; } if (v > 1) pf(" %lu", v); pr("\n");
    }
}

void xTty() { pr("/dev/tty\n"); }
void xPrintenv() {
    if (g_argc < 2) { xEnv(); return; }
    Str v; varValue(g_argv[1], (int)strlen(g_argv[1]), v); if (!v.n) { g_status = 1; return; } pf("%s\n", v.c());
}

void xExpr() {
    // Доводы уже разделены: склеиваем в выражение. = у expr значит сравнение.
    if (g_argc < 2) { pr("expr 2 + 3 '*' 4, expr length строка, expr substr строка от сколько\n"); g_status = 2; return; }
    if (streq(g_argv[1], "length") && g_argc > 2) { pf("%d\n", colsOf(g_argv[2])); return; }
    if (streq(g_argv[1], "substr") && g_argc > 4) { int a = toInt(g_argv[3], 1), n = toInt(g_argv[4], 0); const char* s = g_argv[2]; for (int i = 1; *s && i < a + n; ++i) { int l = u8Len((u8)*s); if (i >= a) prN(s, (u64)l); s += l; } pr("\n"); return; }
    if (g_argc == 4 && (streq(g_argv[2], "=") || streq(g_argv[2], "!="))) { bool r = streq(g_argv[1], g_argv[3]) == (g_argv[2][0] == '='); pr(r ? "1\n" : "0\n"); g_status = !r; return; }
    Str e; for (int i = 1; i < g_argc; ++i) { const char* a = g_argv[i]; e.adds(streq(a, "=") ? "==" : streq(a, "|") ? "||" : streq(a, "&") ? "&&" : a); e.addc(' '); }
    i64 v; if (!arith(e.c(), v)) { fail(2, "неверное выражение"); return; } pf("%ld\n", v); g_status = v == 0;
}

// ---- псевдонимы ----

bool strchrIn(const char* set, char c) { for (; *set; ++set) if (*set == c) return true; return false; }
struct Alias { char name[32]; char body[256]; };
Alias g_alias[48]; int g_nalias = 0;
const char* aliasOf(const char* n) { for (int i = 0; i < g_nalias; ++i) if (streq(g_alias[i].name, n)) return g_alias[i].body; return nullptr; }
void xAlias() {
    if (g_argc < 2) { for (int i = 0; i < g_nalias; ++i) pf("alias %s='%s'\n", g_alias[i].name, g_alias[i].body); return; }
    for (int i = 1; i < g_argc; ++i) {
        const char* a = g_argv[i]; const char* eq = a; while (*eq && *eq != '=') ++eq;
        if (!*eq) { const char* b = aliasOf(a); if (b) pf("alias %s='%s'\n", a, b); else fail(1, "%s: не найдено", a); continue; }
        int l = (int)(eq - a); if (l < 1 || l > 31 || strlen(eq + 1) > 255) { fail(1, "слишком длинно"); continue; }
        char n[32]; memcpy(n, a, (u64)l); n[l] = 0; Alias* p = nullptr; for (int k = 0; k < g_nalias; ++k) if (streq(g_alias[k].name, n)) p = &g_alias[k];
        if (!p) { if (g_nalias >= 48) { fail(1, "мест больше нет"); return; } p = &g_alias[g_nalias++]; }
        strcpyN(p->name, n, 32); strcpyN(p->body, eq + 1, 256);
    }
}
void xUnalias() { for (int i = 1; i < g_argc; ++i) { if (streq(g_argv[i], "-a")) { g_nalias = 0; continue; } bool hit = false; for (int k = 0; k < g_nalias; ++k) if (streq(g_alias[k].name, g_argv[i])) { g_alias[k] = g_alias[--g_nalias]; hit = true; break; } if (!hit) fail(1, "%s: не найдено", g_argv[i]); } }


// Подставить псевдонимы там, где стоит имя команды: в начале и после | ; && ||.
// Сам себя псевдоним не раскрывает (alias ls='ls -l').
bool expandAliases(const char* s, Str& out) {
    if (!g_nalias) return false;
    bool cmd = true, hit = false; char q = 0;
    while (*s) {
        if (q) { if (*s == '\\' && q == '"' && s[1]) out.addc(*s++); else if (*s == q) q = 0; out.addc(*s++); continue; }
        if (cmd && *s != ' ' && *s != '\t' && *s != '|' && *s != ';' && *s != '&') {
            int l = 0; while (s[l] && !strchrIn(" \t|;&<>()'\"$", s[l])) ++l;
            cmd = false;
            char w[32];
            if (l && l < 32) { memcpy(w, s, (u64)l); w[l] = 0; if (const char* b = aliasOf(w)) { out.adds(b); s += l; hit = true; continue; } }
            if (l) { out.add(s, l); s += l; continue; }
        }
        if (*s == '\'' || *s == '"') q = *s;
        if (*s == '\\' && s[1]) out.addc(*s++);
        else if (*s == '|' || *s == ';' || (*s == '&' && s[1] == '&')) { if (s[1] == *s) out.addc(*s++); cmd = true; }
        out.addc(*s++);
    }
    return hit;
}

// Терминал и так хранит вывод и листается колесом, поэтому less просто показывает файл.
void xLess() { if (argN(0)) xCat(); else if (g_stdin) prN(g_stdin, g_stdinLen); else { pr("less <файл>\n"); g_status = 1; } }
void xBc() {
    if (g_argc > 1 && g_argv[1][0] != '-') { xCalc(); return; }
    if (!g_stdin) { pr("echo '2^10 / 3' | bc   (или calc выражение)\n"); return; }
    char** v = g_argv; int c = g_argc;
    forLines(g_stdin, g_stdinLen, [&](const char* s, int n) {
        while (n && (*s == ' ' || *s == '\t')) { ++s; --n; }
        if (!n || *s == '#' || !strncmp(s, "scale", 5)) return;
        Str l; l.add(s, n); char* a[2] = { v[0], l.d };
        Sink o; Sink* was = g_out; g_out = &o; g_argv = a; g_argc = 2; xCalc(); g_out = was;
        if (o.d) { u64 k = o.n > 1 && o.d[0] == '=' ? 2 : 0; prN(o.d + k, o.n - k); }
        sinkFree(o);
    });
    g_argv = v; g_argc = c;
}

// ---- команды сценариев (сам разбор в shell_script.inc) ----

struct ScriptIn;
void loopControl(bool brk, int n);
bool readScriptLine(Str& out);
bool returnFrom(int code);

void xBreak() { int n = 1; if (g_argc > 1 && (!parseNum(g_argv[1], n) || n < 1)) { fail(1, "нужно число больше нуля"); return; } loopControl(streq(g_argv[0], "break"), n); }
void xReturn() { int c = g_lastStatus; if (g_argc > 1 && !parseNum(g_argv[1], c)) { fail(2, "нужно число: %s", g_argv[1]); return; } if (!returnFrom(c)) { fail(1, "return бывает только в функции"); return; } g_status = c; }
void xShift() { int n = 1; if (g_argc > 1) parseNum(g_argv[1], n); if (n < 0 || n >= g_npos + (g_npos == 0)) { g_status = 1; return; } for (int i = 1; i < 10; ++i) g_pos[i] = i + n < 10 && i + n < g_npos ? g_pos[i + n] : nullptr; g_npos -= n; }

void xRead() {
    Operands ops; bool raw = false;
    if (!getopts("read", "p", nullptr, 0, ops, [&](char c, const char*, const char* v) { if (c == 'p') pr(v); else if (c == 'r') raw = true; else return false; return true; })) { g_status = 1; return; }
    Str line;
    if (!readScriptLine(line)) { g_status = 1; for (int i = 0; i < ops.n; ++i) setVar(ops.v[i], (int)strlen(ops.v[i]), ""); return; }
    if (!ops.n) ops.add("REPLY");
    const char* p = line.c(); (void)raw;
    for (int i = 0; i < ops.n; ++i) {
        while (*p == ' ' || *p == '\t') ++p;
        const char* e = p; if (i + 1 < ops.n) while (*e && *e != ' ' && *e != '\t') ++e; else { e = p + strlen(p); while (e > p && (e[-1] == ' ' || e[-1] == '\t')) --e; }
        Str v; v.add(p, (int)(e - p));
        int l = (int)strlen(ops.v[i]); if (!validVarName(ops.v[i], l)) { fail(1, "неверное имя: %s", ops.v[i]); return; }
        setVar(ops.v[i], l, v.c()); p = e;
    }
}
