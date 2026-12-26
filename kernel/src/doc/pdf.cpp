// ЫвакОС - разбор PDF: объекты, страницы, поток рисования.
// Шрифты из файла не растеризуем: текст рисуем своим шрифтом, но ставим
// каждую букву туда, где её ждёт документ, по ширинам из самого PDF.

#include "pdf.hpp"
#include "../ui/gfx.hpp"
#include "../ui/text.hpp"
#include "../ui/image.hpp"
#include "../ui/theme.hpp"
#include "../lib/klog.hpp"
#include "../lib/string.h"
#include "../lib/new.hpp"

namespace yvak::doc::pdf {
using namespace yvak::ui;

namespace {

enum { V_NULL = 0, V_BOOL, V_NUM, V_STR, V_NAME, V_ARR, V_DICT, V_REF, V_STREAM };

struct Val {
    u8 k = V_NULL;
    double num = 0;
    int a = 0, b = 0;
};

template <class T>
struct Vec {
    T* p = nullptr;
    int n = 0, cap = 0;
    ~Vec() { freeBytes(p); }
    bool grow(int need) {
        if (need <= cap) return true;
        int nc = cap ? cap * 2 : 16;
        while (nc < need) nc *= 2;
        T* np = (T*)allocBytes((u64)nc * sizeof(T));
        if (!np) return false;
        if (n) memcpy(np, p, (u64)n * sizeof(T));
        freeBytes(p);
        p = np; cap = nc;
        return true;
    }
    int push(const T& v) {
        if (!grow(n + 1)) return -1;
        p[n] = v;
        return n++;
    }
    T& operator[](int i) { return p[i]; }
    const T& operator[](int i) const { return p[i]; }
};

struct Ent { Val key, val; };
struct Strm { Val dict; const u8* d; u64 off, len; };
struct ObjRec { int num; u64 off; Val v; u8 state; };

bool isWs(u8 c) { return c == ' ' || c == '\n' || c == '\r' || c == '\t' || c == '\f' || c == 0; }
bool isDelim(u8 c) { return c == '(' || c == ')' || c == '<' || c == '>' || c == '[' || c == ']' || c == '{' || c == '}' || c == '/' || c == '%'; }
bool isReg(u8 c) { return !isWs(c) && !isDelim(c); }
int hexv(u8 c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

struct Mat {
    double a = 1, b = 0, c = 0, d = 1, e = 0, f = 0;
};
Mat mul(const Mat& m, const Mat& n) {
    Mat r;
    r.a = m.a * n.a + m.b * n.c;
    r.b = m.a * n.b + m.b * n.d;
    r.c = m.c * n.a + m.d * n.c;
    r.d = m.c * n.b + m.d * n.d;
    r.e = m.e * n.a + m.f * n.c + n.e;
    r.f = m.e * n.b + m.f * n.d + n.f;
    return r;
}
void apply(const Mat& m, double x, double y, double& ox, double& oy) {
    ox = m.a * x + m.c * y + m.e;
    oy = m.b * x + m.d * y + m.f;
}
double absd(double v) { return v < 0 ? -v : v; }
double sqrtd(double v) {
    if (v <= 0) return 0;
    double r = v;
    for (int i = 0; i < 24; ++i) r = (r + v / r) * 0.5;
    return r;
}

// Код -> значение, без хэша: шрифты в PDF обычно урезанные, записей мало.
struct IMap {
    Vec<int> key, val;
    void set(int k, int v) {
        for (int i = 0; i < key.n; ++i) if (key[i] == k) { val[i] = v; return; }
        key.push(k); val.push(v);
    }
    int get(int k, int def) const {
        for (int i = 0; i < key.n; ++i) if (key[i] == k) return val[i];
        return def;
    }
    bool has(int k) const { for (int i = 0; i < key.n; ++i) if (key[i] == k) return true; return false; }
};

struct FontInfo {
    int obj = -1;
    bool cid = false;
    bool bold = false;
    bool mono = false;
    int defWidth = 500;
    IMap widths;
    IMap uni;
};

// Имена глифов, которые встречаются чаще всего.
struct NamedGlyph { const char* name; u32 cp; };
const NamedGlyph GLYPHS[] = {
    { "space", ' ' }, { "exclam", '!' }, { "quotedbl", '"' }, { "numbersign", '#' },
    { "dollar", '$' }, { "percent", '%' }, { "ampersand", '&' }, { "quotesingle", '\'' },
    { "parenleft", '(' }, { "parenright", ')' }, { "asterisk", '*' }, { "plus", '+' },
    { "comma", ',' }, { "hyphen", '-' }, { "period", '.' }, { "slash", '/' },
    { "zero", '0' }, { "one", '1' }, { "two", '2' }, { "three", '3' }, { "four", '4' },
    { "five", '5' }, { "six", '6' }, { "seven", '7' }, { "eight", '8' }, { "nine", '9' },
    { "colon", ':' }, { "semicolon", ';' }, { "less", '<' }, { "equal", '=' }, { "greater", '>' },
    { "question", '?' }, { "at", '@' }, { "bracketleft", '[' }, { "backslash", '\\' },
    { "bracketright", ']' }, { "underscore", '_' }, { "braceleft", '{' }, { "bar", '|' },
    { "braceright", '}' }, { "quoteright", 0x2019 }, { "quoteleft", 0x2018 },
    { "quotedblleft", 0x201C }, { "quotedblright", 0x201D }, { "endash", 0x2013 },
    { "emdash", 0x2014 }, { "bullet", 0x2022 }, { "ellipsis", 0x2026 }, { "nbspace", ' ' },
};

u32 glyphNameToCp(const char* s, int n) {
    if (n == 1) return (u8)s[0];
    // afii10017..afii10049 - А..Я, afii10065..afii10097 - а..я.
    if (n >= 8 && s[0] == 'a' && s[1] == 'f' && s[2] == 'i' && s[3] == 'i') {
        int v = 0;
        for (int i = 4; i < n; ++i) { if (s[i] < '0' || s[i] > '9') return 0; v = v * 10 + (s[i] - '0'); }
        if (v >= 10017 && v <= 10049) return 0x410 + (u32)(v - 10017);
        if (v >= 10065 && v <= 10097) return 0x430 + (u32)(v - 10065);
        if (v == 10145) return 0x40E;
        if (v == 10016) return 0x401;
        if (v == 10071) return 0x451;
        return 0;
    }
    if ((n == 3 || n == 4) && s[0] == 'u' && s[1] == 'n' && s[2] == 'i') return 0;
    if (n > 3 && s[0] == 'u' && s[1] == 'n' && s[2] == 'i') {
        u32 v = 0;
        for (int i = 3; i < n; ++i) { int h = hexv((u8)s[i]); if (h < 0) return 0; v = v * 16 + (u32)h; }
        return v;
    }
    for (const NamedGlyph& g : GLYPHS) {
        int i = 0;
        while (g.name[i] && i < n && g.name[i] == s[i]) ++i;
        if (!g.name[i] && i == n) return g.cp;
    }
    return 0;
}

// Верхняя половина WinAnsi, остальное совпадает с латиницей.
const u16 WINANSI_HI[128] = {
    0x20AC, 0x0000, 0x201A, 0x0192, 0x201E, 0x2026, 0x2020, 0x2021,
    0x02C6, 0x2030, 0x0160, 0x2039, 0x0152, 0x0000, 0x017D, 0x0000,
    0x0000, 0x2018, 0x2019, 0x201C, 0x201D, 0x2022, 0x2013, 0x2014,
    0x02DC, 0x2122, 0x0161, 0x203A, 0x0153, 0x0000, 0x017E, 0x0178,
    0x00A0, 0x00A1, 0x00A2, 0x00A3, 0x00A4, 0x00A5, 0x00A6, 0x00A7,
    0x00A8, 0x00A9, 0x00AA, 0x00AB, 0x00AC, 0x00AD, 0x00AE, 0x00AF,
    0x00B0, 0x00B1, 0x00B2, 0x00B3, 0x00B4, 0x00B5, 0x00B6, 0x00B7,
    0x00B8, 0x00B9, 0x00BA, 0x00BB, 0x00BC, 0x00BD, 0x00BE, 0x00BF,
    0x00C0, 0x00C1, 0x00C2, 0x00C3, 0x00C4, 0x00C5, 0x00C6, 0x00C7,
    0x00C8, 0x00C9, 0x00CA, 0x00CB, 0x00CC, 0x00CD, 0x00CE, 0x00CF,
    0x00D0, 0x00D1, 0x00D2, 0x00D3, 0x00D4, 0x00D5, 0x00D6, 0x00D7,
    0x00D8, 0x00D9, 0x00DA, 0x00DB, 0x00DC, 0x00DD, 0x00DE, 0x00DF,
    0x00E0, 0x00E1, 0x00E2, 0x00E3, 0x00E4, 0x00E5, 0x00E6, 0x00E7,
    0x00E8, 0x00E9, 0x00EA, 0x00EB, 0x00EC, 0x00ED, 0x00EE, 0x00EF,
    0x00F0, 0x00F1, 0x00F2, 0x00F3, 0x00F4, 0x00F5, 0x00F6, 0x00F7,
    0x00F8, 0x00F9, 0x00FA, 0x00FB, 0x00FC, 0x00FD, 0x00FE, 0x00FF,
};
}

struct Document::Impl {
    const u8* d = nullptr;
    u64 n = 0;

    Vec<Val> arr;
    Vec<Ent> ent;
    Vec<Strm> strm;
    Vec<u8> blob;
    Vec<ObjRec> objs;
    Vec<u8*> owned;

    Vec<Val> pageList;
    Val root;

    ~Impl() { for (int i = 0; i < owned.n; ++i) freeBytes(owned[i]); }

    // ---- разбор значений -------------------------------------------------

    struct P { Impl* im; const u8* d; u64 n, p; };

    static void ws(P& s) {
        while (s.p < s.n) {
            u8 c = s.d[s.p];
            if (isWs(c)) { ++s.p; continue; }
            if (c == '%') { while (s.p < s.n && s.d[s.p] != '\n' && s.d[s.p] != '\r') ++s.p; continue; }
            break;
        }
    }

    int putBlob(const u8* src, int len) {
        int at = blob.n;
        if (!blob.grow(blob.n + len + 1)) return at;
        for (int i = 0; i < len; ++i) blob.p[blob.n + i] = src[i];
        blob.p[blob.n + len] = 0;
        blob.n += len + 1;
        return at;
    }

    Val parse(P& s) {
        ws(s);
        Val v;
        if (s.p >= s.n) return v;
        u8 c = s.d[s.p];

        if (c == '/') {
            ++s.p;
            u8 tmp[256];
            int k = 0;
            while (s.p < s.n && isReg(s.d[s.p])) {
                u8 ch = s.d[s.p++];
                if (ch == '#' && s.p + 1 < s.n) {
                    int h1 = hexv(s.d[s.p]), h2 = hexv(s.d[s.p + 1]);
                    if (h1 >= 0 && h2 >= 0) { ch = (u8)(h1 * 16 + h2); s.p += 2; }
                }
                if (k < (int)sizeof(tmp)) tmp[k++] = ch;
            }
            v.k = V_NAME;
            v.a = putBlob(tmp, k);
            v.b = k;
            return v;
        }
        if (c == '(') {
            ++s.p;
            int depth = 1;
            Vec<u8> out;
            while (s.p < s.n) {
                u8 ch = s.d[s.p++];
                if (ch == '\\') {
                    if (s.p >= s.n) break;
                    u8 e = s.d[s.p++];
                    switch (e) {
                        case 'n': out.push('\n'); break;
                        case 'r': out.push('\r'); break;
                        case 't': out.push('\t'); break;
                        case 'b': out.push('\b'); break;
                        case 'f': out.push('\f'); break;
                        case '\n': break;
                        case '\r': if (s.p < s.n && s.d[s.p] == '\n') ++s.p; break;
                        default:
                            if (e >= '0' && e <= '7') {
                                int o = e - '0';
                                for (int i = 0; i < 2 && s.p < s.n && s.d[s.p] >= '0' && s.d[s.p] <= '7'; ++i) o = o * 8 + (s.d[s.p++] - '0');
                                out.push((u8)o);
                            } else out.push(e);
                    }
                    continue;
                }
                if (ch == '(') ++depth;
                if (ch == ')') { if (--depth == 0) break; }
                out.push(ch);
            }
            v.k = V_STR;
            v.a = putBlob(out.p ? out.p : (const u8*)"", out.n);
            v.b = out.n;
            return v;
        }
        if (c == '<' && s.p + 1 < s.n && s.d[s.p + 1] == '<') {
            s.p += 2;
            return parseDict(s);
        }
        if (c == '<') {
            ++s.p;
            Vec<u8> out;
            int hi = -1;
            while (s.p < s.n && s.d[s.p] != '>') {
                int h = hexv(s.d[s.p++]);
                if (h < 0) continue;
                if (hi < 0) hi = h;
                else { out.push((u8)(hi * 16 + h)); hi = -1; }
            }
            if (hi >= 0) out.push((u8)(hi * 16));
            if (s.p < s.n) ++s.p;
            v.k = V_STR;
            v.a = putBlob(out.p ? out.p : (const u8*)"", out.n);
            v.b = out.n;
            return v;
        }
        if (c == '[') {
            ++s.p;
            Vec<Val> items;
            while (true) {
                ws(s);
                if (s.p >= s.n || s.d[s.p] == ']') { if (s.p < s.n) ++s.p; break; }
                Val it = parse(s);
                if (it.k == V_NULL && s.p >= s.n) break;
                items.push(it);
            }
            v.k = V_ARR;
            v.a = arr.n;
            v.b = items.n;
            for (int i = 0; i < items.n; ++i) arr.push(items[i]);
            return v;
        }
        if ((c >= '0' && c <= '9') || c == '+' || c == '-' || c == '.') {
            u64 save = s.p;
            double num = readNum(s);
            // "12 0 R" - ссылка на объект.
            u64 after = s.p;
            ws(s);
            if (s.p < s.n && s.d[s.p] >= '0' && s.d[s.p] <= '9') {
                u64 p2 = s.p;
                double gen = readNum(s);
                ws(s);
                if (s.p < s.n && s.d[s.p] == 'R' && (s.p + 1 >= s.n || !isReg(s.d[s.p + 1]))) {
                    ++s.p;
                    v.k = V_REF;
                    v.a = (int)num;
                    v.b = (int)gen;
                    return v;
                }
                s.p = p2;
            }
            s.p = after;
            (void)save;
            v.k = V_NUM;
            v.num = num;
            return v;
        }
        // Ключевые слова.
        u8 tok[32];
        int k = 0;
        while (s.p < s.n && isReg(s.d[s.p]) && k < (int)sizeof(tok)) tok[k++] = s.d[s.p++];
        if (!k) { ++s.p; return v; }
        if (k == 4 && tok[0] == 't') { v.k = V_BOOL; v.num = 1; return v; }
        if (k == 5 && tok[0] == 'f') { v.k = V_BOOL; v.num = 0; return v; }
        return v;
    }

    static double readNum(P& s) {
        bool neg = false;
        if (s.p < s.n && (s.d[s.p] == '+' || s.d[s.p] == '-')) { neg = s.d[s.p] == '-'; ++s.p; }
        double ip = 0;
        while (s.p < s.n && s.d[s.p] >= '0' && s.d[s.p] <= '9') ip = ip * 10 + (s.d[s.p++] - '0');
        if (s.p < s.n && s.d[s.p] == '.') {
            ++s.p;
            double f = 0.1;
            while (s.p < s.n && s.d[s.p] >= '0' && s.d[s.p] <= '9') { ip += (s.d[s.p++] - '0') * f; f *= 0.1; }
        }
        return neg ? -ip : ip;
    }

    Val parseDict(P& s) {
        Vec<Ent> items;
        while (true) {
            ws(s);
            if (s.p + 1 < s.n && s.d[s.p] == '>' && s.d[s.p + 1] == '>') { s.p += 2; break; }
            if (s.p >= s.n) break;
            Val key = parse(s);
            if (key.k != V_NAME) { if (s.p < s.n && key.k == V_NULL) continue; }
            Val val = parse(s);
            Ent e; e.key = key; e.val = val;
            items.push(e);
        }
        Val v;
        v.k = V_DICT;
        v.a = ent.n;
        v.b = items.n;
        for (int i = 0; i < items.n; ++i) ent.push(items[i]);

        // За словарём может идти поток.
        u64 save = s.p;
        ws(s);
        if (s.p + 6 <= s.n && !memcmp(s.d + s.p, "stream", 6)) {
            s.p += 6;
            if (s.p < s.n && s.d[s.p] == '\r') ++s.p;
            if (s.p < s.n && s.d[s.p] == '\n') ++s.p;
            u64 start = s.p;
            Val lenv = resolve(dgetIn(v, "Length"));
            u64 len = lenv.k == V_NUM && lenv.num > 0 ? (u64)lenv.num : 0;
            if (!len || start + len > s.n || !endsAt(s, start + len)) {
                // Длина соврала: ищем endstream сами.
                u64 q = start;
                while (q + 9 <= s.n && memcmp(s.d + q, "endstream", 9)) ++q;
                len = q > start ? q - start : 0;
                while (len && (s.d[start + len - 1] == '\n' || s.d[start + len - 1] == '\r')) --len;
            }
            Strm st;
            st.dict = v;
            st.d = s.d;
            st.off = start;
            st.len = len;
            Val sv;
            sv.k = V_STREAM;
            sv.a = strm.push(st);
            sv.b = 0;
            s.p = start + len;
            while (s.p < s.n && isWs(s.d[s.p])) ++s.p;
            if (s.p + 9 <= s.n && !memcmp(s.d + s.p, "endstream", 9)) s.p += 9;
            return sv;
        }
        s.p = save;
        return v;
    }

    static bool endsAt(P& s, u64 at) {
        u64 q = at;
        while (q < s.n && isWs(s.d[q])) ++q;
        return q + 9 <= s.n && !memcmp(s.d + q, "endstream", 9);
    }

    // ---- объекты ---------------------------------------------------------

    int findObj(int num) const {
        for (int i = 0; i < objs.n; ++i) if (objs.p[i].num == num) return i;
        return -1;
    }

    Val object(int num) {
        int i = findObj(num);
        if (i < 0) return Val{};
        ObjRec& o = objs.p[i];
        if (o.state == 1) return o.v;
        if (o.state == 2) return Val{};
        o.state = 2;
        P s{ this, d, n, o.off };
        Val v = parse(s);
        // objs мог переехать при разборе вложенных объектов.
        int j = findObj(num);
        if (j >= 0) { objs.p[j].v = v; objs.p[j].state = 1; }
        return v;
    }

    Val resolve(Val v) {
        for (int guard = 0; guard < 16 && v.k == V_REF; ++guard) v = object(v.a);
        return v;
    }

    bool nameIs(Val v, const char* s) const {
        if (v.k != V_NAME) return false;
        const u8* p = blob.p + v.a;
        int i = 0;
        for (; i < v.b && s[i]; ++i) if (p[i] != (u8)s[i]) return false;
        return i == v.b && !s[i];
    }

    Val dgetIn(Val dict, const char* key) {
        Val dd = dict;
        if (dd.k == V_STREAM) dd = strm[dd.a].dict;
        if (dd.k != V_DICT) return Val{};
        for (int i = 0; i < dd.b; ++i) {
            Ent& e = ent.p[dd.a + i];
            if (nameIs(e.key, key)) return e.val;
        }
        return Val{};
    }
    Val dget(Val dict, const char* key) { return resolve(dgetIn(dict, key)); }

    double numOf(Val v, double def = 0) { v = resolve(v); return v.k == V_NUM ? v.num : def; }
    Val at(Val a, int i) { return (a.k == V_ARR && i >= 0 && i < a.b) ? arr[a.a + i] : Val{}; }

    // ---- фильтры ---------------------------------------------------------

    u8* decodeStream(Val sv, u64& outLen, bool keepImage = false) {
        outLen = 0;
        if (sv.k != V_STREAM) return nullptr;
        Strm& st = strm[sv.a];
        const u8* src = st.d + st.off;
        u64 slen = st.len;
        u8* cur = nullptr;

        Val filt = dget(sv, "Filter");
        Val parms = dget(sv, "DecodeParms");
        int nf = filt.k == V_ARR ? filt.b : (filt.k == V_NAME ? 1 : 0);
        for (int i = 0; i < nf; ++i) {
            Val f = filt.k == V_ARR ? resolve(at(filt, i)) : filt;
            Val pp = parms.k == V_ARR ? resolve(at(parms, i)) : parms;
            u8* res = nullptr;
            u64 rlen = 0;
            if (nameIs(f, "FlateDecode") || nameIs(f, "Fl")) res = doFlate(src, slen, rlen);
            else if (nameIs(f, "ASCIIHexDecode") || nameIs(f, "AHx")) res = doHex(src, slen, rlen);
            else if (nameIs(f, "ASCII85Decode") || nameIs(f, "A85")) res = do85(src, slen, rlen);
            else if (nameIs(f, "RunLengthDecode") || nameIs(f, "RL")) res = doRle(src, slen, rlen);
            else if (nameIs(f, "LZWDecode") || nameIs(f, "LZW")) res = doLzw(src, slen, rlen);
            else if (keepImage) break;      // DCTDecode и прочее отдаём как есть
            else { freeBytes(cur); return nullptr; }
            if (!res) { freeBytes(cur); return nullptr; }
            freeBytes(cur);
            cur = res;
            src = cur;
            slen = rlen;
            if (pp.k == V_DICT) {
                u64 pl = 0;
                u8* un = unpredict(src, slen, pp, pl);
                if (un) { freeBytes(cur); cur = un; src = cur; slen = pl; }
            }
        }
        if (!cur) {
            cur = (u8*)allocBytes(slen ? slen : 1);
            if (!cur) return nullptr;
            memcpy(cur, src, slen);
        }
        outLen = slen;
        owned.push(cur);
        return cur;
    }

    static u8* doFlate(const u8* s, u64 n, u64& out) {
        u64 cap = n * 8 + 65536;
        for (int tries = 0; tries < 4; ++tries) {
            u8* b = (u8*)allocBytes(cap);
            if (!b) return nullptr;
            u64 got = 0;
            if (inflateZlib(s, n, b, cap, got) || inflateRaw(s, n, b, cap, got)) {
                if (got < cap) { out = got; return b; }
            }
            freeBytes(b);
            cap *= 4;
            if (cap > 64ull * 1024 * 1024) break;
        }
        return nullptr;
    }

    static u8* doHex(const u8* s, u64 n, u64& out) {
        u8* b = (u8*)allocBytes(n / 2 + 2);
        if (!b) return nullptr;
        u64 k = 0;
        int hi = -1;
        for (u64 i = 0; i < n && s[i] != '>'; ++i) {
            int h = hexv(s[i]);
            if (h < 0) continue;
            if (hi < 0) hi = h;
            else { b[k++] = (u8)(hi * 16 + h); hi = -1; }
        }
        if (hi >= 0) b[k++] = (u8)(hi * 16);
        out = k;
        return b;
    }

    static u8* do85(const u8* s, u64 n, u64& out) {
        u8* b = (u8*)allocBytes(n * 5 / 4 + 8);
        if (!b) return nullptr;
        u64 k = 0;
        u32 acc = 0;
        int cnt = 0;
        for (u64 i = 0; i < n; ++i) {
            u8 c = s[i];
            if (c == '~') break;
            if (isWs(c)) continue;
            if (c == 'z' && !cnt) { b[k++] = 0; b[k++] = 0; b[k++] = 0; b[k++] = 0; continue; }
            if (c < '!' || c > 'u') continue;
            acc = acc * 85 + (u32)(c - '!');
            if (++cnt == 5) {
                b[k++] = (u8)(acc >> 24); b[k++] = (u8)(acc >> 16); b[k++] = (u8)(acc >> 8); b[k++] = (u8)acc;
                acc = 0; cnt = 0;
            }
        }
        if (cnt > 1) {
            for (int i = cnt; i < 5; ++i) acc = acc * 85 + 84;
            for (int i = 0; i < cnt - 1; ++i) b[k++] = (u8)(acc >> (24 - i * 8));
        }
        out = k;
        return b;
    }

    static u8* doRle(const u8* s, u64 n, u64& out) {
        u8* b = (u8*)allocBytes(n * 128 + 16);
        if (!b) return nullptr;
        u64 k = 0, i = 0;
        while (i < n) {
            u8 l = s[i++];
            if (l == 128) break;
            if (l < 128) { for (int j = 0; j <= l && i < n; ++j) b[k++] = s[i++]; }
            else { if (i < n) { u8 c = s[i++]; for (int j = 0; j < 257 - l; ++j) b[k++] = c; } }
        }
        out = k;
        return b;
    }

    static u8* doLzw(const u8* s, u64 n, u64& out) {
        u64 cap = n * 8 + 65536;
        u8* b = (u8*)allocBytes(cap);
        if (!b) return nullptr;
        struct E { int prev; u8 c; int len; };
        E* tab = (E*)allocBytes(4096 * sizeof(E));
        if (!tab) { freeBytes(b); return nullptr; }
        for (int i = 0; i < 256; ++i) { tab[i].prev = -1; tab[i].c = (u8)i; tab[i].len = 1; }
        int next = 258, bits = 9, prev = -1;
        u64 k = 0;
        u32 acc = 0;
        int nb = 0;
        auto emit = [&](int code) {
            u8 tmp[4096];
            int l = 0;
            int c = code;
            while (c >= 0 && l < 4096) { tmp[l++] = tab[c].c; c = tab[c].prev; }
            while (l && k < cap) b[k++] = tmp[--l];
        };
        for (u64 i = 0; i < n; ++i) {
            acc = (acc << 8) | s[i];
            nb += 8;
            while (nb >= bits) {
                int code = (int)((acc >> (nb - bits)) & ((1u << bits) - 1));
                nb -= bits;
                if (code == 256) { next = 258; bits = 9; prev = -1; continue; }
                if (code == 257) { nb = 0; i = n; break; }
                if (prev < 0) { emit(code); }
                else if (code < next) {
                    u64 before = k;
                    emit(code);
                    if (next < 4096) { tab[next].prev = prev; tab[next].c = b[before]; tab[next].len = tab[prev].len + 1; ++next; }
                } else {
                    u64 before = k;
                    emit(prev);
                    if (k < cap) b[k++] = b[before];
                    if (next < 4096) { tab[next].prev = prev; tab[next].c = b[before]; tab[next].len = tab[prev].len + 1; ++next; }
                }
                prev = code;
                if (next + 1 >= (1 << bits) && bits < 12) ++bits;
            }
        }
        freeBytes(tab);
        out = k;
        return b;
    }

    u8* unpredict(const u8* s, u64 n, Val pp, u64& out) {
        int pred = (int)numOf(dgetIn(pp, "Predictor"), 1);
        if (pred < 2) return nullptr;
        int colors = (int)numOf(dgetIn(pp, "Colors"), 1);
        int bpc = (int)numOf(dgetIn(pp, "BitsPerComponent"), 8);
        int cols = (int)numOf(dgetIn(pp, "Columns"), 1);
        int bpp = (colors * bpc + 7) / 8;
        if (bpp < 1) bpp = 1;
        int rowLen = (cols * colors * bpc + 7) / 8;
        if (rowLen < 1) return nullptr;
        if (pred == 2) return nullptr;

        u64 rows = n / (u64)(rowLen + 1);
        u8* b = (u8*)allocBytes(rows * (u64)rowLen + 1);
        if (!b) return nullptr;
        memset(b, 0, rows * (u64)rowLen + 1);
        for (u64 r = 0; r < rows; ++r) {
            const u8* src = s + r * (u64)(rowLen + 1);
            u8 ft = src[0];
            ++src;
            u8* cur = b + r * (u64)rowLen;
            const u8* up = r ? cur - rowLen : nullptr;
            for (int i = 0; i < rowLen; ++i) {
                int a = i >= bpp ? cur[i - bpp] : 0;
                int bb = up ? up[i] : 0;
                int c = (up && i >= bpp) ? up[i - bpp] : 0;
                int x = src[i];
                switch (ft) {
                    case 0: cur[i] = (u8)x; break;
                    case 1: cur[i] = (u8)(x + a); break;
                    case 2: cur[i] = (u8)(x + bb); break;
                    case 3: cur[i] = (u8)(x + ((a + bb) >> 1)); break;
                    default: {
                        int p = a + bb - c;
                        int pa = p > a ? p - a : a - p;
                        int pb = p > bb ? p - bb : bb - p;
                        int pc = p > c ? p - c : c - p;
                        int pr = (pa <= pb && pa <= pc) ? a : (pb <= pc ? bb : c);
                        cur[i] = (u8)(x + pr);
                        break;
                    }
                }
            }
        }
        out = rows * (u64)rowLen;
        return b;
    }

    // ---- сборка документа -------------------------------------------------

    void scanObjects() {
        for (u64 i = 0; i + 3 < n; ++i) {
            if (d[i] != 'o' || d[i + 1] != 'b' || d[i + 2] != 'j') continue;
            if (i + 3 < n && isReg(d[i + 3])) continue;
            // Назад: пробелы, поколение, пробелы, номер.
            i64 q = (i64)i - 1;
            while (q >= 0 && isWs(d[q])) --q;
            i64 ge = q;
            while (q >= 0 && d[q] >= '0' && d[q] <= '9') --q;
            if (q == ge) continue;
            i64 gs = q + 1;
            while (q >= 0 && isWs(d[q])) --q;
            if (q == gs - 1) continue;
            i64 ne = q;
            while (q >= 0 && d[q] >= '0' && d[q] <= '9') --q;
            if (q == ne) continue;
            i64 ns = q + 1;
            if (ne - ns >= 10) continue;
            int num = 0;
            for (i64 k = ns; k <= ne; ++k) num = num * 10 + (d[k] - '0');
            ObjRec o;
            o.num = num;
            o.off = i + 3;
            o.state = 0;
            int ex = findObj(num);
            if (ex >= 0) objs.p[ex].off = o.off;   // позже в файле - свежее
            else objs.push(o);
        }
    }

    void expandObjStreams() {
        int count = objs.n;
        for (int i = 0; i < count; ++i) {
            int num = objs.p[i].num;
            Val v = object(num);
            if (v.k != V_STREAM) continue;
            if (!nameIs(dget(v, "Type"), "ObjStm")) continue;
            u64 len = 0;
            u8* data = decodeStream(v, len);
            if (!data || !len) continue;
            int cnt = (int)numOf(dgetIn(v, "N"), 0);
            int first = (int)numOf(dgetIn(v, "First"), 0);
            P hs{ this, data, (u64)first, 0 };
            for (int k = 0; k < cnt; ++k) {
                ws(hs);
                if (hs.p >= hs.n) break;
                int onum = (int)readNum(hs);
                ws(hs);
                int ooff = (int)readNum(hs);
                if (findObj(onum) >= 0) continue;
                P os{ this, data, len, (u64)(first + ooff) };
                Val ov = parse(os);
                ObjRec o;
                o.num = onum;
                o.off = 0;
                o.v = ov;
                o.state = 1;
                objs.push(o);
            }
        }
    }

    void findRoot() {
        for (int i = 0; i < objs.n; ++i) {
            Val v = object(objs.p[i].num);
            if (v.k != V_DICT) continue;
            if (nameIs(dget(v, "Type"), "Catalog")) { root = v; return; }
        }
        // Каталога нет: соберём страницы напрямую.
        root = Val{};
    }

    void collect(Val node, Val inhRes, Val inhBox, int depth) {
        if (depth > 32) return;
        node = resolve(node);
        if (node.k != V_DICT) return;
        Val res = dgetIn(node, "Resources");
        if (res.k == V_NULL) res = inhRes;
        Val box = dgetIn(node, "MediaBox");
        if (box.k == V_NULL) box = inhBox;

        if (nameIs(dget(node, "Type"), "Pages") || dgetIn(node, "Kids").k != V_NULL) {
            Val kids = dget(node, "Kids");
            for (int i = 0; i < kids.b; ++i) collect(at(kids, i), res, box, depth + 1);
            return;
        }
        // Страница: допишем унаследованное, чтобы потом не искать.
        Ent e1; e1.key.k = V_NAME; e1.key.a = putBlob((const u8*)"Resources", 9); e1.key.b = 9; e1.val = res;
        Ent e2; e2.key.k = V_NAME; e2.key.a = putBlob((const u8*)"MediaBox", 8); e2.key.b = 8; e2.val = box;
        Val page;
        page.k = V_DICT;
        page.a = ent.n;
        page.b = node.b + 2;
        for (int i = 0; i < node.b; ++i) ent.push(ent.p[node.a + i]);
        ent.push(e1);
        ent.push(e2);
        pageList.push(page);
    }

    void buildPages() {
        if (root.k == V_DICT) {
            Val pages = dget(root, "Pages");
            collect(pages, Val{}, Val{}, 0);
        }
        if (!pageList.n) {
            for (int i = 0; i < objs.n; ++i) {
                Val v = object(objs.p[i].num);
                if (v.k == V_DICT && nameIs(dget(v, "Type"), "Page")) collect(v, Val{}, Val{}, 0);
            }
        }
    }

    void box(int i, double& x0, double& y0, double& x1, double& y1) {
        x0 = 0; y0 = 0; x1 = 612; y1 = 792;
        if (i < 0 || i >= pageList.n) return;
        Val mb = dget(pageList[i], "MediaBox");
        if (mb.k == V_ARR && mb.b >= 4) {
            double v[4];
            for (int k = 0; k < 4; ++k) v[k] = numOf(at(mb, k), 0);
            x0 = v[0] < v[2] ? v[0] : v[2];
            x1 = v[0] < v[2] ? v[2] : v[0];
            y0 = v[1] < v[3] ? v[1] : v[3];
            y1 = v[1] < v[3] ? v[3] : v[1];
            if (x1 - x0 < 1 || y1 - y0 < 1) { x0 = 0; y0 = 0; x1 = 612; y1 = 792; }
        }
    }

    int rotation(int i) {
        if (i < 0 || i >= pageList.n) return 0;
        int r = (int)numOf(dgetIn(pageList[i], "Rotate"), 0);
        r %= 360;
        if (r < 0) r += 360;
        return r;
    }
};

// ---------------------------------------------------------------------------
// Исполнение потока рисования.
// ---------------------------------------------------------------------------

namespace {
struct GState {
    Mat ctm;
    Rect clip = Rect(-30000, -30000, 60000, 60000);
    Color fill = 0xFF000000;
    Color stroke = 0xFF000000;
    double lineW = 1;
    // Текстовое состояние
    int fontIdx = -1;
    double fs = 12, charSp = 0, wordSp = 0, hscale = 1, leading = 0, rise = 0;
    int render = 0;
};

struct TextOut {
    char* buf;
    int cap;
    int len;
    double lastY, lastX;
    bool started;
};

struct Runner {
    Document::Impl* im;
    Painter* p = nullptr;
    TextOut* t = nullptr;
    Mat base;
    GState gs;
    GState stack[32];
    int sp = 0;
    Mat tm, tlm;
    Vec<FontInfo*> fonts;
    double px[64], py[64];
    int np = 0;
    double curX = 0, curY = 0, startX = 0, startY = 0;
    int depth = 0;
    // Рамка текущего пути в точках экрана - для обрезки по W.
    int bx0 = 0, by0 = 0, bx1 = 0, by1 = 0;
    bool hasPath = false, pendingClip = false;

    ~Runner() { for (int i = 0; i < fonts.n; ++i) { fonts[i]->~FontInfo(); freeBytes(fonts[i]); } }
};
}

namespace {

void utf8Put(TextOut* t, u32 cp) {
    if (!t || t->len + 4 >= t->cap) return;
    char tmp[4];
    int n = utf8Encode(cp, tmp);
    for (int i = 0; i < n; ++i) t->buf[t->len++] = tmp[i];
}

void addPt(Runner& r, double x, double y) {
    double dx, dy;
    apply(r.gs.ctm, x, y, dx, dy);
    int ix = (int)dx, iy = (int)dy;
    if (!r.hasPath) { r.bx0 = r.bx1 = ix; r.by0 = r.by1 = iy; r.hasPath = true; return; }
    if (ix < r.bx0) r.bx0 = ix;
    if (ix > r.bx1) r.bx1 = ix;
    if (iy < r.by0) r.by0 = iy;
    if (iy > r.by1) r.by1 = iy;
}

// W задаёт обрезку, но действует она только после того, как путь закрыт.
void endPath(Runner& r) {
    if (r.pendingClip && r.hasPath)
        r.gs.clip = r.gs.clip.intersect(Rect(r.bx0, r.by0, r.bx1 - r.bx0 + 1, r.by1 - r.by0 + 1));
    r.pendingClip = false;
    r.hasPath = false;
    r.np = 0;
}

void parseToUnicode(Document::Impl* im, Val sv, IMap& map) {
    u64 len = 0;
    u8* d = im->decodeStream(sv, len);
    if (!d || !len) return;
    for (u64 i = 0; i + 8 < len; ++i) {
        bool ch = !memcmp(d + i, "beginbfchar", 11 <= len - i ? 11 : 0);
        bool rg = !memcmp(d + i, "beginbfrange", 12 <= len - i ? 12 : 0);
        if (!ch && !rg) continue;
        Document::Impl::P s{ im, d, len, i + (ch ? 11u : 12u) };
        while (s.p < s.n) {
            Document::Impl::ws(s);
            if (s.p + 3 <= s.n && (!memcmp(s.d + s.p, "end", 3))) break;
            Val a = im->parse(s);
            if (a.k != V_STR) break;
            int src = 0;
            for (int k = 0; k < a.b; ++k) src = (src << 8) | im->blob[a.a + k];
            if (ch) {
                Val b = im->parse(s);
                if (b.k != V_STR || b.b < 2) continue;
                u32 u = (u32)((im->blob[b.a] << 8) | im->blob[b.a + 1]);
                map.set(src, (int)u);
            } else {
                Val b = im->parse(s);
                if (b.k != V_STR) break;
                int hi = 0;
                for (int k = 0; k < b.b; ++k) hi = (hi << 8) | im->blob[b.a + k];
                Document::Impl::ws(s);
                Val c = im->parse(s);
                if (c.k == V_STR && c.b >= 2) {
                    u32 u = (u32)((im->blob[c.a] << 8) | im->blob[c.a + 1]);
                    for (int k = src; k <= hi && k - src < 65536; ++k) map.set(k, (int)(u + (u32)(k - src)));
                } else if (c.k == V_ARR) {
                    for (int k = 0; k < c.b && src + k <= hi; ++k) {
                        Val e = im->at(c, k);
                        if (e.k == V_STR && e.b >= 2) map.set(src + k, (int)((im->blob[e.a] << 8) | im->blob[e.a + 1]));
                    }
                }
            }
        }
        i = s.p;
    }
}

FontInfo* loadFont(Document::Impl* im, Val fd) {
    FontInfo* f = (FontInfo*)allocBytes(sizeof(FontInfo));
    if (!f) return nullptr;
    new (f) FontInfo();

    Val sub = im->dget(fd, "Subtype");
    f->cid = im->nameIs(sub, "Type0");

    Val bf = im->dget(fd, "BaseFont");
    if (bf.k == V_NAME) {
        const u8* nm = im->blob.p + bf.a;
        for (int i = 0; i + 3 < bf.b; ++i) {
            if (!memcmp(nm + i, "Bold", 4)) f->bold = true;
            if (!memcmp(nm + i, "Mono", 4) || !memcmp(nm + i, "Cour", 4)) f->mono = true;
        }
    }

    Val tu = im->dget(fd, "ToUnicode");
    if (tu.k == V_STREAM) parseToUnicode(im, tu, f->uni);

    if (f->cid) {
        Val desc = im->dget(fd, "DescendantFonts");
        Val d0 = im->resolve(im->at(desc, 0));
        f->defWidth = (int)im->numOf(im->dgetIn(d0, "DW"), 1000);
        Val w = im->dget(d0, "W");
        for (int i = 0; i < w.b;) {
            int c = (int)im->numOf(im->at(w, i), 0);
            Val nx = im->resolve(im->at(w, i + 1));
            if (nx.k == V_ARR) {
                for (int k = 0; k < nx.b; ++k) f->widths.set(c + k, (int)im->numOf(im->at(nx, k), 0));
                i += 2;
            } else {
                int c2 = (int)nx.num;
                int wd = (int)im->numOf(im->at(w, i + 2), 0);
                if (c2 - c < 65536) for (int k = c; k <= c2; ++k) f->widths.set(k, wd);
                i += 3;
            }
        }
    } else {
        int first = (int)im->numOf(im->dgetIn(fd, "FirstChar"), 0);
        Val w = im->dget(fd, "Widths");
        for (int i = 0; i < w.b; ++i) f->widths.set(first + i, (int)im->numOf(im->at(w, i), 0));
        Val fdsc = im->dget(fd, "FontDescriptor");
        f->defWidth = (int)im->numOf(im->dgetIn(fdsc, "MissingWidth"), f->widths.key.n ? 0 : 500);

        // Кодировка: базовая плюс /Differences.
        Val enc = im->dget(fd, "Encoding");
        bool winAnsi = im->nameIs(enc, "WinAnsiEncoding");
        Val diff;
        if (enc.k == V_DICT) {
            winAnsi = winAnsi || im->nameIs(im->dget(enc, "BaseEncoding"), "WinAnsiEncoding");
            diff = im->dget(enc, "Differences");
        }
        if (!f->uni.key.n) {
            for (int c = 32; c < 127; ++c) f->uni.set(c, c);
            if (winAnsi) for (int c = 128; c < 256; ++c) if (WINANSI_HI[c - 128]) f->uni.set(c, WINANSI_HI[c - 128]);
        }
        if (diff.k == V_ARR) {
            int code = 0;
            for (int i = 0; i < diff.b; ++i) {
                Val e = im->resolve(im->at(diff, i));
                if (e.k == V_NUM) { code = (int)e.num; continue; }
                if (e.k != V_NAME) continue;
                u32 cp = glyphNameToCp((const char*)(im->blob.p + e.a), e.b);
                if (cp) f->uni.set(code, (int)cp);
                ++code;
            }
        }
    }
    return f;
}

const Face* faceFor(const FontInfo* f, int size) {
    if (size < 5) size = 5;
    if (size > 200) size = 200;
    return font(size, f && f->bold ? BOLD : REGULAR, f && f->mono ? MONO : SANS);
}

void drawRect(Runner& r, double x0, double y0, double x1, double y1, Color c) {
    if (!r.p) return;
    double ax, ay, bx, by, cx, cy, dx2, dy2;
    apply(r.gs.ctm, x0, y0, ax, ay);
    apply(r.gs.ctm, x1, y0, bx, by);
    apply(r.gs.ctm, x1, y1, cx, cy);
    apply(r.gs.ctm, x0, y1, dx2, dy2);
    double lx = ax, hx = ax, ly = ay, hy = ay;
    double xs[3] = { bx, cx, dx2 }, ys[3] = { by, cy, dy2 };
    for (int i = 0; i < 3; ++i) {
        if (xs[i] < lx) lx = xs[i];
        if (xs[i] > hx) hx = xs[i];
        if (ys[i] < ly) ly = ys[i];
        if (ys[i] > hy) hy = ys[i];
    }
    int w = (int)(hx - lx + 0.5), h = (int)(hy - ly + 0.5);
    if (w < 1) w = 1;
    if (h < 1) h = 1;
    if (w > 20000 || h > 20000) return;
    Rect rc = Rect((int)(lx + 0.5), (int)(ly + 0.5), w, h).intersect(r.gs.clip);
    if (rc.w <= 0 || rc.h <= 0) return;
    r.p->fill(rc, c);
}

Color colorFrom(double* v, int n) {
    auto cl = [](double x) { int i = (int)(x * 255 + 0.5); return (u8)(i < 0 ? 0 : i > 255 ? 255 : i); };
    if (n >= 4) {
        double c = v[0], m = v[1], y = v[2], k = v[3];
        return rgb(((u32)cl((1 - c) * (1 - k)) << 16) | ((u32)cl((1 - m) * (1 - k)) << 8) | cl((1 - y) * (1 - k)));
    }
    if (n == 3) return rgb(((u32)cl(v[0]) << 16) | ((u32)cl(v[1]) << 8) | cl(v[2]));
    if (n == 1) { u8 g = cl(v[0]); return rgb(((u32)g << 16) | ((u32)g << 8) | g); }
    return 0xFF000000;
}

void drawImage(Runner& r, Val xo) {
    if (!r.p) return;
    Document::Impl* im = r.im;
    int w = (int)im->numOf(im->dgetIn(xo, "Width"), 0);
    int h = (int)im->numOf(im->dgetIn(xo, "Height"), 0);
    if (w <= 0 || h <= 0 || w > 8000 || h > 8000) return;

    Surface s;
    u64 len = 0;
    Val filt = im->dget(xo, "Filter");
    bool jpeg = im->nameIs(filt, "DCTDecode");
    if (filt.k == V_ARR && filt.b) jpeg = im->nameIs(im->resolve(im->at(filt, filt.b - 1)), "DCTDecode");

    u8* data = im->decodeStream(xo, len, true);
    if (!data || !len) return;

    if (jpeg) {
        if (!decodeImage(data, len, s)) return;
    } else {
        int bpc = (int)im->numOf(im->dgetIn(xo, "BitsPerComponent"), 8);
        Val cs = im->dget(xo, "ColorSpace");
        int comps = im->nameIs(cs, "DeviceRGB") ? 3 : im->nameIs(cs, "DeviceCMYK") ? 4 : 1;
        if (cs.k == V_ARR && cs.b >= 1 && im->nameIs(im->resolve(im->at(cs, 0)), "ICCBased")) {
            Val ic = im->resolve(im->at(cs, 1));
            comps = (int)im->numOf(im->dgetIn(ic, "N"), 3);
        }
        if (bpc != 8 || !s.alloc(w, h)) {
            if (bpc != 1 || !s.alloc(w, h)) return;
            // Чёрно-белая маска.
            int stride = (w + 7) / 8;
            for (int y = 0; y < h; ++y) {
                u32* row = s.row(y);
                for (int x = 0; x < w; ++x) {
                    u64 at = (u64)y * stride + x / 8;
                    int bit = at < len ? (data[at] >> (7 - (x & 7))) & 1 : 1;
                    u8 g = bit ? 255 : 0;
                    row[x] = 0xFF000000u | ((u32)g << 16) | ((u32)g << 8) | g;
                }
            }
            goto haveSurface;
        }
        for (int y = 0; y < h; ++y) {
            u32* row = s.row(y);
            for (int x = 0; x < w; ++x) {
                u64 at = ((u64)y * w + x) * comps;
                if (at + comps > len) { row[x] = 0xFFFFFFFFu; continue; }
                u8 rr, gg, bb;
                if (comps >= 3) { rr = data[at]; gg = data[at + 1]; bb = data[at + 2]; }
                else { rr = gg = bb = data[at]; }
                if (comps == 4) {
                    double v[4] = { data[at] / 255.0, data[at + 1] / 255.0, data[at + 2] / 255.0, data[at + 3] / 255.0 };
                    Color c = colorFrom(v, 4);
                    row[x] = 0xFF000000u | (c & 0xFFFFFFu);
                    continue;
                }
                row[x] = 0xFF000000u | ((u32)rr << 16) | ((u32)gg << 8) | bb;
            }
        }
    }

haveSurface:
    if (!s.px) return;
    double ax, ay, bx, by, cx, cy, dx2, dy2;
    apply(r.gs.ctm, 0, 0, ax, ay);
    apply(r.gs.ctm, 1, 0, bx, by);
    apply(r.gs.ctm, 1, 1, cx, cy);
    apply(r.gs.ctm, 0, 1, dx2, dy2);
    double lx = ax, hx = ax, ly = ay, hy = ay;
    double xs[3] = { bx, cx, dx2 }, ys[3] = { by, cy, dy2 };
    for (int i = 0; i < 3; ++i) {
        if (xs[i] < lx) lx = xs[i];
        if (xs[i] > hx) hx = xs[i];
        if (ys[i] < ly) ly = ys[i];
        if (ys[i] > hy) hy = ys[i];
    }
    Rect dst((int)(lx + 0.5), (int)(ly + 0.5), (int)(hx - lx + 0.5), (int)(hy - ly + 0.5));
    if (dst.w > 0 && dst.h > 0 && dst.w < 20000 && dst.h < 20000) {
        Painter::State st = r.p->save();
        r.p->clipRect(r.gs.clip);
        r.p->blitScaled(s, dst, true);
        r.p->restore(st);
    }
    s.release();
}

void run(Runner& r, Val res, const u8* content, u64 len);

void showText(Runner& r, Val sv, Val res) {
    Document::Impl* im = r.im;
    if (sv.k != V_STR) return;
    FontInfo* f = r.gs.fontIdx >= 0 && r.gs.fontIdx < r.fonts.n ? r.fonts[r.gs.fontIdx] : nullptr;
    const u8* s = im->blob.p + sv.a;
    int n = sv.b;
    int step = (f && f->cid) ? 2 : 1;

    for (int i = 0; i + step <= n; i += step) {
        int code = step == 2 ? ((s[i] << 8) | s[i + 1]) : s[i];
        int wid = f ? f->widths.get(code, f->defWidth) : 500;
        u32 cp = 0;
        if (f) {
            int u = f->uni.get(code, -1);
            cp = u >= 0 ? (u32)u : (step == 1 ? (u32)code : 0);
        } else cp = (u32)code;

        double adv = ((double)wid / 1000.0) * r.gs.fs + r.gs.charSp;
        if (step == 1 && code == 32) adv += r.gs.wordSp;
        adv *= r.gs.hscale;

        if (cp && cp != 0xFFFD) {
            Mat trm;
            trm.a = r.gs.fs * r.gs.hscale; trm.d = r.gs.fs; trm.f = r.gs.rise;
            Mat m = mul(mul(trm, r.tm), r.gs.ctm);
            if (r.p && r.gs.render != 3 && r.gs.render != 7) {
                double size = sqrtd(absd(m.a * m.d - m.b * m.c));
                if (size >= 3 && size < 300) {
                    char u8b[8];
                    int bn = utf8Encode(cp, u8b);
                    u8b[bn] = 0;
                    const Face* fc = faceFor(f, (int)(size + 0.5));
                    Painter::State st = r.p->save();
                    r.p->clipRect(r.gs.clip);
                    r.p->textBaseline((int)(m.e + 0.5), (int)(m.f + 0.5), u8b, fc, r.gs.fill, bn);
                    r.p->restore(st);
                }
            }
            if (r.t) {
                Mat m2 = mul(mul(trm, r.tm), r.gs.ctm);
                if (!r.t->started) { r.t->started = true; r.t->lastY = m2.f; r.t->lastX = m2.e; }
                if (absd(m2.f - r.t->lastY) > r.gs.fs * 0.6) {
                    utf8Put(r.t, '\n');
                    r.t->lastY = m2.f;
                    r.t->lastX = m2.e;
                } else if (m2.e - r.t->lastX > r.gs.fs * 0.6 && cp != ' ') {
                    utf8Put(r.t, ' ');
                }
                utf8Put(r.t, cp);
                r.t->lastX = m2.e + adv;
            }
        }
        Mat tr;
        tr.e = adv;
        r.tm = mul(tr, r.tm);
    }
    (void)res;
}

void run(Runner& r, Val res, const u8* content, u64 len) {
    if (r.depth > 8) return;
    Document::Impl* im = r.im;
    Document::Impl::P s{ im, content, len, 0 };
    Val st[48];
    int ns = 0;
    double pend[8];
    int npend = 0;
    (void)pend; (void)npend;

    auto num = [&](int i) { return (i < ns && st[ns - 1 - i].k == V_NUM) ? st[ns - 1 - i].num : 0.0; };

    while (s.p < s.n) {
        Document::Impl::ws(s);
        if (s.p >= s.n) break;
        u8 c = s.d[s.p];
        if (c == '/' || c == '[' || c == '(' || c == '<' || (c >= '0' && c <= '9') || c == '+' || c == '-' || c == '.') {
            Val v = im->parse(s);
            if (ns < 48) st[ns++] = v;
            continue;
        }
        // Оператор.
        u8 op[32];
        int k = 0;
        while (s.p < s.n && isReg(s.d[s.p]) && k < 31) op[k++] = s.d[s.p++];
        if (!k) { ++s.p; continue; }
        op[k] = 0;
        auto is = [&](const char* t) { int i = 0; while (t[i] && i < k && op[i] == (u8)t[i]) ++i; return !t[i] && i == k; };

        if (is("q")) { if (r.sp < 32) r.stack[r.sp++] = r.gs; }
        else if (is("Q")) { if (r.sp > 0) r.gs = r.stack[--r.sp]; }
        else if (is("cm")) {
            Mat m;
            m.a = num(5); m.b = num(4); m.c = num(3); m.d = num(2); m.e = num(1); m.f = num(0);
            r.gs.ctm = mul(m, r.gs.ctm);
        }
        else if (is("BT")) { r.tm = Mat(); r.tlm = Mat(); }
        else if (is("ET")) {}
        else if (is("Tf")) {
            r.gs.fs = num(0);
            Val fname = ns >= 2 ? st[ns - 2] : Val{};
            Val fdicts = im->dget(res, "Font");
            Val fd;
            if (fname.k == V_NAME && fdicts.k == V_DICT) {
                for (int i = 0; i < fdicts.b; ++i) {
                    Ent& e = im->ent.p[fdicts.a + i];
                    if (e.key.k == V_NAME && e.key.b == fname.b &&
                        !memcmp(im->blob.p + e.key.a, im->blob.p + fname.a, (u64)fname.b)) {
                        fd = im->resolve(e.val);
                        break;
                    }
                }
            }
            r.gs.fontIdx = -1;
            if (fd.k == V_DICT) {
                FontInfo* f = loadFont(im, fd);
                if (f) r.gs.fontIdx = r.fonts.push(f);
            }
        }
        else if (is("Td")) { Mat m; m.e = num(1); m.f = num(0); r.tlm = mul(m, r.tlm); r.tm = r.tlm; }
        else if (is("TD")) { r.gs.leading = -num(0); Mat m; m.e = num(1); m.f = num(0); r.tlm = mul(m, r.tlm); r.tm = r.tlm; }
        else if (is("Tm")) {
            Mat m;
            m.a = num(5); m.b = num(4); m.c = num(3); m.d = num(2); m.e = num(1); m.f = num(0);
            r.tm = m; r.tlm = m;
        }
        else if (is("T*")) { Mat m; m.f = -r.gs.leading; r.tlm = mul(m, r.tlm); r.tm = r.tlm; }
        else if (is("TL")) r.gs.leading = num(0);
        else if (is("Tc")) r.gs.charSp = num(0);
        else if (is("Tw")) r.gs.wordSp = num(0);
        else if (is("Tz")) r.gs.hscale = num(0) / 100.0;
        else if (is("Ts")) r.gs.rise = num(0);
        else if (is("Tr")) r.gs.render = (int)num(0);
        else if (is("Tj")) { if (ns) showText(r, st[ns - 1], res); }
        else if (is("'")) {
            Mat m; m.f = -r.gs.leading; r.tlm = mul(m, r.tlm); r.tm = r.tlm;
            if (ns) showText(r, st[ns - 1], res);
        }
        else if (is("\"")) {
            if (ns >= 3) { r.gs.wordSp = st[ns - 3].num; r.gs.charSp = st[ns - 2].num; }
            Mat m; m.f = -r.gs.leading; r.tlm = mul(m, r.tlm); r.tm = r.tlm;
            if (ns) showText(r, st[ns - 1], res);
        }
        else if (is("TJ")) {
            Val a = ns ? st[ns - 1] : Val{};
            for (int i = 0; i < a.b; ++i) {
                Val e = im->at(a, i);
                if (e.k == V_STR) showText(r, e, res);
                else if (e.k == V_NUM) {
                    Mat m;
                    m.e = -e.num / 1000.0 * r.gs.fs * r.gs.hscale;
                    r.tm = mul(m, r.tm);
                    if (r.t && -e.num > 180) utf8Put(r.t, ' ');
                }
            }
        }
        else if (is("re")) {
            double x = num(3), y = num(2), w = num(1), h = num(0);
            if (r.np + 2 <= 64) {
                r.px[r.np] = x; r.py[r.np] = y; ++r.np;
                r.px[r.np] = x + w; r.py[r.np] = y + h; ++r.np;
            }
            addPt(r, x, y);
            addPt(r, x + w, y + h);
        }
        else if (is("m")) { r.curX = num(1); r.curY = num(0); r.startX = r.curX; r.startY = r.curY; addPt(r, r.curX, r.curY); }
        else if (is("l")) {
            double x = num(1), y = num(0);
            if (r.p) {
                double ax, ay, bx, by;
                apply(r.gs.ctm, r.curX, r.curY, ax, ay);
                apply(r.gs.ctm, x, y, bx, by);
                double sw = r.gs.lineW * sqrtd(absd(r.gs.ctm.a * r.gs.ctm.d - r.gs.ctm.b * r.gs.ctm.c));
                if (sw < 1) sw = 1;
                if (sw > 20) sw = 20;
                Painter::State st = r.p->save();
                r.p->clipRect(r.gs.clip);
                r.p->line((float)ax, (float)ay, (float)bx, (float)by, (float)sw, r.gs.stroke);
                r.p->restore(st);
            }
            r.curX = x; r.curY = y;
            addPt(r, x, y);
        }
        else if (is("c")) {
            addPt(r, num(5), num(4));
            addPt(r, num(3), num(2));
            r.curX = num(1); r.curY = num(0);
            addPt(r, r.curX, r.curY);
        }
        else if (is("v") || is("y")) {
            addPt(r, num(3), num(2));
            r.curX = num(1); r.curY = num(0);
            addPt(r, r.curX, r.curY);
        }
        else if (is("h")) { r.curX = r.startX; r.curY = r.startY; }
        else if (is("f") || is("F") || is("f*") || is("B") || is("B*") || is("b")) {
            for (int i = 0; i + 1 < r.np; i += 2) drawRect(r, r.px[i], r.py[i], r.px[i + 1], r.py[i + 1], r.gs.fill);
            endPath(r);
        }
        else if (is("S") || is("s")) {
            double sw = r.gs.lineW * sqrtd(absd(r.gs.ctm.a * r.gs.ctm.d - r.gs.ctm.b * r.gs.ctm.c));
            if (sw < 1) sw = 1;
            double t = sw / sqrtd(absd(r.gs.ctm.a * r.gs.ctm.d - r.gs.ctm.b * r.gs.ctm.c) + 0.0001);
            for (int i = 0; i + 1 < r.np; i += 2) {
                double x0 = r.px[i], y0 = r.py[i], x1 = r.px[i + 1], y1 = r.py[i + 1];
                drawRect(r, x0, y0, x1, y0 + t, r.gs.stroke);
                drawRect(r, x0, y1 - t, x1, y1, r.gs.stroke);
                drawRect(r, x0, y0, x0 + t, y1, r.gs.stroke);
                drawRect(r, x1 - t, y0, x1, y1, r.gs.stroke);
            }
            endPath(r);
        }
        else if (is("W") || is("W*")) r.pendingClip = true;
        else if (is("n")) endPath(r);
        else if (is("w")) r.gs.lineW = num(0);
        else if (is("g") || is("G")) { double v[1] = { num(0) }; Color c = colorFrom(v, 1); if (is("g")) r.gs.fill = c; else r.gs.stroke = c; }
        else if (is("rg") || is("RG")) { double v[3] = { num(2), num(1), num(0) }; Color c = colorFrom(v, 3); if (is("rg")) r.gs.fill = c; else r.gs.stroke = c; }
        else if (is("k") || is("K")) { double v[4] = { num(3), num(2), num(1), num(0) }; Color c = colorFrom(v, 4); if (is("k")) r.gs.fill = c; else r.gs.stroke = c; }
        else if (is("sc") || is("scn") || is("SC") || is("SCN")) {
            int cnt = 0;
            double v[4];
            for (int i = 0; i < 4 && i < ns; ++i) {
                Val e = st[ns - 1 - i];
                if (e.k != V_NUM) break;
                v[i] = e.num;
                ++cnt;
            }
            // Без чисел это узор или градиент: рисуем светло-серым, чтобы
            // не залить страницу чёрным.
            Color c = cnt ? Color(0) : rgb(0xDDDDDD);
            if (cnt) {
                double ord[4];
                for (int i = 0; i < cnt; ++i) ord[i] = v[cnt - 1 - i];
                c = colorFrom(ord, cnt);
            }
            if (op[0] == 's') r.gs.fill = c; else r.gs.stroke = c;
        }
        else if (is("Do")) {
            Val nm = ns ? st[ns - 1] : Val{};
            Val xobjs = im->dget(res, "XObject");
            Val xo;
            if (nm.k == V_NAME && xobjs.k == V_DICT) {
                for (int i = 0; i < xobjs.b; ++i) {
                    Ent& e = im->ent.p[xobjs.a + i];
                    if (e.key.k == V_NAME && e.key.b == nm.b &&
                        !memcmp(im->blob.p + e.key.a, im->blob.p + nm.a, (u64)nm.b)) { xo = im->resolve(e.val); break; }
                }
            }
            if (xo.k == V_STREAM) {
                Val sub = im->dget(xo, "Subtype");
                if (im->nameIs(sub, "Image")) drawImage(r, xo);
                else if (im->nameIs(sub, "Form")) {
                    u64 fl = 0;
                    u8* fd = im->decodeStream(xo, fl);
                    if (fd && fl) {
                        GState save = r.gs;
                        Mat savedTm = r.tm, savedTlm = r.tlm;
                        Val mtx = im->dget(xo, "Matrix");
                        if (mtx.k == V_ARR && mtx.b >= 6) {
                            Mat m;
                            m.a = im->numOf(im->at(mtx, 0), 1); m.b = im->numOf(im->at(mtx, 1), 0);
                            m.c = im->numOf(im->at(mtx, 2), 0); m.d = im->numOf(im->at(mtx, 3), 1);
                            m.e = im->numOf(im->at(mtx, 4), 0); m.f = im->numOf(im->at(mtx, 5), 0);
                            r.gs.ctm = mul(m, r.gs.ctm);
                        }
                        Val fres = im->dget(xo, "Resources");
                        ++r.depth;
                        run(r, fres.k == V_DICT ? fres : res, fd, fl);
                        --r.depth;
                        r.gs = save;
                        r.tm = savedTm;
                        r.tlm = savedTlm;
                    }
                }
            }
        }
        ns = 0;
    }
}

u8* pageContent(Document::Impl* im, int i, u64& len) {
    len = 0;
    Val c = im->dget(im->pageList[i], "Contents");
    if (c.k == V_STREAM) return im->decodeStream(c, len);
    if (c.k != V_ARR) return nullptr;
    Vec<u8> all;
    for (int k = 0; k < c.b; ++k) {
        Val s = im->resolve(im->at(c, k));
        if (s.k != V_STREAM) continue;
        u64 l = 0;
        u8* d = im->decodeStream(s, l);
        if (!d) continue;
        for (u64 j = 0; j < l; ++j) all.push(d[j]);
        all.push('\n');
    }
    if (!all.n) return nullptr;
    u8* out = (u8*)allocBytes((u64)all.n);
    if (!out) return nullptr;
    memcpy(out, all.p, (u64)all.n);
    im->owned.push(out);
    len = (u64)all.n;
    return out;
}
}

// ---------------------------------------------------------------------------

bool looksLikePdf(const u8* d, u64 n) {
    if (!d || n < 5) return false;
    for (u64 i = 0; i < 1024 && i + 5 <= n; ++i)
        if (!memcmp(d + i, "%PDF-", 5)) return true;
    return false;
}

Document* Document::open(const u8* data, u64 size) {
    if (!looksLikePdf(data, size)) return nullptr;
    Document* doc = new Document();
    if (!doc) return nullptr;
    doc->im = new Impl();
    if (!doc->im) { delete doc; return nullptr; }
    doc->im->d = data;
    doc->im->n = size;
    doc->im->scanObjects();
    doc->im->expandObjStreams();
    doc->im->findRoot();
    doc->im->buildPages();
    klog::f("pdf: объектов %d, страниц %d\n", doc->im->objs.n, doc->im->pageList.n);
    if (!doc->im->pageList.n) { delete doc; return nullptr; }
    return doc;
}

Document::~Document() { delete im; }

int Document::pages() const { return im ? im->pageList.n : 0; }

void Document::pageSize(int i, float& w, float& h) const {
    w = 612; h = 792;
    if (!im) return;
    double x0, y0, x1, y1;
    im->box(i, x0, y0, x1, y1);
    int rot = im->rotation(i);
    double pw = x1 - x0, ph = y1 - y0;
    if (rot == 90 || rot == 270) { double t = pw; pw = ph; ph = t; }
    w = (float)pw;
    h = (float)ph;
}

bool Document::render(int i, Surface& out, float scale) {
    if (!im || i < 0 || i >= im->pageList.n) return false;
    float pw = 0, ph = 0;
    pageSize(i, pw, ph);
    int W = (int)(pw * scale + 0.5), H = (int)(ph * scale + 0.5);
    if (W < 8 || H < 8 || W > 6000 || H > 6000) return false;
    if (!out.alloc(W, H)) return false;
    out.clear(0xFFFFFFFFu);

    double x0, y0, x1, y1;
    im->box(i, x0, y0, x1, y1);
    int rot = im->rotation(i);

    Painter p(out);
    Runner r;
    r.im = im;
    r.p = &p;

    // PDF считает снизу вверх, экран - сверху вниз.
    Mat m;
    m.a = scale; m.b = 0; m.c = 0; m.d = -scale;
    m.e = -x0 * scale;
    m.f = (y1) * scale;
    if (rot == 90) { Mat q; q.a = 0; q.b = 1; q.c = -1; q.d = 0; q.e = (double)W; q.f = 0; m = mul(m, q); }
    else if (rot == 180) { Mat q; q.a = -1; q.b = 0; q.c = 0; q.d = -1; q.e = (double)W; q.f = (double)H; m = mul(m, q); }
    else if (rot == 270) { Mat q; q.a = 0; q.b = -1; q.c = 1; q.d = 0; q.e = 0; q.f = (double)H; m = mul(m, q); }
    r.gs.ctm = m;
    r.base = m;

    u64 len = 0;
    u8* content = pageContent(im, i, len);
    if (!content) return true;
    Val res = im->dget(im->pageList[i], "Resources");
    run(r, res, content, len);
    return true;
}

int Document::text(int i, char* out, int cap) {
    if (!im || i < 0 || i >= im->pageList.n || cap < 8) return 0;
    TextOut t{ out, cap, 0, 0, 0, false };
    Runner r;
    r.im = im;
    r.t = &t;
    double x0, y0, x1, y1;
    im->box(i, x0, y0, x1, y1);
    Mat m;
    m.a = 1; m.d = -1; m.e = -x0; m.f = y1;
    r.gs.ctm = m;
    u64 len = 0;
    u8* content = pageContent(im, i, len);
    if (content) {
        Val res = im->dget(im->pageList[i], "Resources");
        run(r, res, content, len);
    }
    out[t.len] = 0;
    return t.len;
}
}
