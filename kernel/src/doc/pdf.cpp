// ЫвакОС - разбор PDF: объекты, страницы, поток рисования.
// Буквы рисуются контурами из шрифта, вложенного в файл. Если шрифта нет или он в старом
// формате Type 1, берётся похожий из системы, а место каждой буквы - по ширинам из PDF.

#include "pdf.hpp"
#include "../ui/gfx.hpp"
#include "../ui/text.hpp"
#include "../ui/image.hpp"
#include "../ui/theme.hpp"
#include "../ui/vecface.hpp"
#include "../ui/vecoutlines.hpp"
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
    int push(T v) {                                        // копия: v могла лежать в этом же массиве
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

// Код -> значение. Коды в PDF не длиннее двух байт: страницы по 256 записей, занятые по нужде.
struct IMap {
    int* page[256] = {};
    bool any = false;
    IMap() = default;
    IMap(const IMap&) = delete;
    IMap& operator=(const IMap&) = delete;
    ~IMap() { for (int* q : page) freeBytes(q); }
    void set(int k, int v) {
        if (k < 0 || k > 0xFFFF) return;
        int*& q = page[k >> 8];
        if (!q) {
            q = (int*)allocBytes(256 * sizeof(int));
            if (!q) return;
            for (int i = 0; i < 256; ++i) q[i] = NONE;
        }
        q[k & 255] = v; any = true;
    }
    int get(int k, int def) const {
        if (k < 0 || k > 0xFFFF || !page[k >> 8]) return def;
        const int v = page[k >> 8][k & 255];
        return v == NONE ? def : v;
    }
private:
    static constexpr int NONE = -0x7FFFFFFF;
};

struct GlyphProc { int code; const u8* d; u64 len; };       // буква Type 3: поток рисования

struct FontInfo {
    int obj = -1;                                          // место словаря: шрифт разбирается один раз
    font::VecFont* own = nullptr;                          // вложенный шрифт
    const font::VecFont* sub = nullptr;                    // похожий из системы
    bool named = false;                                    // своя кодировка: Encoding в словаре есть
    int gid[256] = {};                                     // простой шрифт: код -> буква, 0 не найдена
    const u8* cidMap = nullptr; u64 cidMapLen = 0;         // CIDToGIDMap
    bool type3 = false;
    Mat matrix;
    Val procRes;
    Vec<GlyphProc> procs;
    ~FontInfo() { delete own; }
    bool cid = false;
    bool bold = false;
    bool mono = false;
    int defWidth = 500;
    IMap widths;
    IMap uni;
};

struct StdName { const char* name; u16 cp; };
const StdName CFF_NAMES[] = {
#include "../font/cffnames.inc"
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
    for (const StdName& g : CFF_NAMES) if ((int)strlen(g.name) == n && !memcmp(g.name, s, (u64)n)) return g.cp;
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
    Vec<FontInfo*> fonts;

    Vec<Val> pageList;
    Val root;

    // После перерисовки разобранный поток страницы не нужен. Если попутно разобрался новый объект,
    // он лежит вперемешку с потоком, и всё остаётся: такое бывает только в первый раз.
    struct Mark { int arr, ent, strm, blob, loads; };
    int loads = 0;
    Mark mark() const { return { arr.n, ent.n, strm.n, blob.n, loads }; }
    void rewind(const Mark& m) {
        if (m.loads != loads) return;
        arr.n = m.arr; ent.n = m.ent; strm.n = m.strm; blob.n = m.blob;
    }

    ~Impl() {
        for (int i = 0; i < fonts.n; ++i) delete fonts[i];
        for (int i = 0; i < owned.n; ++i) freeBytes(owned[i]);
    }
    // Разжатое больше не нужно: иначе каждая перерисовка страницы копила бы его до закрытия файла.
    void drop(u8* d) {
        for (int i = owned.n - 1; d && i >= 0; --i) if (owned[i] == d) { freeBytes(d); owned[i] = owned[owned.n - 1]; --owned.n; return; }
    }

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

    // Вложенность ограничена: "[[[[..." из чужого файла не должна съесть стек ядра.
    static constexpr int MAX_NEST = 48;
    int nest = 0;
    Val parse(P& s) {
        if (nest >= MAX_NEST) { ++s.p; return Val{}; }
        ++nest;
        Val v = parseOne(s);
        --nest;
        return v;
    }

    Val parseOne(P& s) {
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
            u64 len = lenv.k == V_NUM && lenv.num > 0 && lenv.num < (double)s.n ? (u64)lenv.num : 0;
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
        ++loads;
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
        const Strm st = strm[sv.a];                        // копия: dget ниже может сдвинуть массив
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

    int walked = 0;
    void collect(Val node, Val inhRes, Val inhBox, int depth) {
        if (depth > 32 || ++walked > 200000) return;       // дерево страниц может ходить по кругу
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
    double fillA = 1, strokeA = 1;
    bool fillInk = false, strokeInk = false;               // цвет задан долей краски: 1 - темно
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

struct InlineMask { const u8* at; u64 next; const u8* bits; u64 len; int w, h; bool one; };

struct Runner {
    Document::Impl* im;
    Painter* p = nullptr;
    TextOut* t = nullptr;
    Mat base;
    GState gs;
    GState stack[32];
    int sp = 0;
    Mat tm, tlm;
    Surface* s = nullptr;
    font::Outline path, shape;                             // путь в точках экрана, заготовка для заливки
    font::Raster raster;
    font::Mask mask;
    Vec<InlineMask> inl;
    double curX = 0, curY = 0, startX = 0, startY = 0;
    int depth = 0;
    u32 ops = 0;                                           // предел работы на страницу
    // Рамка текущего пути в точках экрана - для обрезки по W.
    int bx0 = 0, by0 = 0, bx1 = 0, by1 = 0;
    bool hasPath = false, pendingClip = false;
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
    auto near = [](double v) { return v > -30000 && v < 30000 ? (int)v : v > 0 ? 30000 : -30000; };   // дальше листа не важно
    int ix = near(dx), iy = near(dy);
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
    r.path.clear();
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
            for (int k = 0; k < a.b && k < 3; ++k) src = (src << 8) | im->blob[a.a + k];
            if (ch) {
                Val b = im->parse(s);
                if (b.k != V_STR || b.b < 2) continue;
                u32 u = (u32)((im->blob[b.a] << 8) | im->blob[b.a + 1]);
                map.set(src, (int)u);
            } else {
                Val b = im->parse(s);
                if (b.k != V_STR) break;
                int hi = 0;
                for (int k = 0; k < b.b && k < 3; ++k) hi = (hi << 8) | im->blob[b.a + k];
                Document::Impl::ws(s);
                Val c = im->parse(s);
                if (c.k == V_STR && c.b >= 2) {
                    u32 u = (u32)((im->blob[c.a] << 8) | im->blob[c.a + 1]);
                    for (int k = src; k <= hi && k < 65536; ++k) map.set(k, (int)(u + (u32)(k - src)));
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

const char* cffName(int i) { return i >= 0 && i < (int)(sizeof(CFF_NAMES) / sizeof(CFF_NAMES[0])) ? CFF_NAMES[i].name : nullptr; }

void loadOwn(Document::Impl* im, Val desc, FontInfo* f) {
    Val file = im->dget(desc, "FontFile2");
    if (file.k != V_STREAM) file = im->dget(desc, "FontFile3");
    if (file.k != V_STREAM) return;                        // FontFile - Type 1, его не читаем
    u64 n = 0;
    u8* d = im->decodeStream(file, n);
    font::VecFont* v = d ? new font::VecFont() : nullptr;
    if (v && v->open(d, n)) { v->setStdNames(cffName); f->own = v; return; }
    delete v;
    im->drop(d);
}

// Какая буква вложенного шрифта стоит за каждым кодом.
void mapCodes(Document::Impl* im, FontInfo* f, Val diff) {
    if (!f->own) return;
    const font::VecFont& v = *f->own;
    const bool names = v.isCff() && !v.isCid();
    for (int c = 0; c < 256; ++c) {
        const int cp = f->uni.get(c, 0);
        int g = 0;
        if (names) {
            if (f->named && cp) for (const StdName& s : CFF_NAMES) if (s.cp == cp && (g = v.glyphForName(s.name, (int)strlen(s.name)))) break;
            if (!g) g = v.glyphForCode(c);
        } else {
            if (f->named && !v.symbolic() && cp) g = v.glyphFor((u32)cp);
            if (!g && v.hasCmap() && (v.symbolic() || !f->named)) g = v.glyphFor((u32)c);
            if (!g) g = v.glyphForMac(c);
            if (!g && cp) g = v.glyphFor((u32)cp);
            if (!g && !v.hasCmap() && c < v.glyphs()) g = c;
        }
        f->gid[c] = g;
    }
    if (!names || diff.k != V_ARR) return;
    int code = 0;
    for (int i = 0; i < diff.b; ++i) {
        Val e = im->resolve(im->at(diff, i));
        if (e.k == V_NUM) { code = (int)e.num; continue; }
        if (e.k != V_NAME) continue;
        if (code >= 0 && code < 256) if (int g = v.glyphForName((const char*)(im->blob.p + e.a), e.b)) f->gid[code] = g;
        ++code;
    }
}

void loadProc(Document::Impl* im, Val fd, FontInfo* f, int code, Val name) {
    Val all = im->dget(fd, "CharProcs");
    if (all.k != V_DICT) return;
    for (int i = 0; i < all.b; ++i) {
        Ent e = im->ent.p[all.a + i];
        if (e.key.k != V_NAME || e.key.b != name.b || memcmp(im->blob.p + e.key.a, im->blob.p + name.a, (u64)name.b)) continue;
        GlyphProc p{ code, nullptr, 0 };
        p.d = im->decodeStream(im->resolve(e.val), p.len);
        if (p.d) f->procs.push(p);
        return;
    }
}

FontInfo* loadFont(Document::Impl* im, Val fd) {
    for (int i = 0; i < im->fonts.n; ++i) if (im->fonts[i]->obj == fd.a) return im->fonts[i];
    FontInfo* f = new FontInfo();
    if (!f) return nullptr;
    f->obj = fd.a;
    im->fonts.push(f);

    Val sub = im->dget(fd, "Subtype");
    f->cid = im->nameIs(sub, "Type0");

    // У Type 3 имени начертания нет, наш pdfwrite кладёт его в Name.
    bool type3 = im->nameIs(sub, "Type3");
    Val bf = im->dget(fd, type3 ? "Name" : "BaseFont");
    bool serif = false, italic = false;
    if (bf.k == V_NAME) {
        const u8* nm = im->blob.p + bf.a;
        for (int i = 0; i + 3 < bf.b; ++i) {
            if (!memcmp(nm + i, "Bold", 4)) f->bold = true;
            if (!memcmp(nm + i, "Ital", 4) || !memcmp(nm + i, "Obli", 4)) italic = true;
            if (!memcmp(nm + i, "Medi", 4) && i + 4 == bf.b) f->bold = true;
            if (!memcmp(nm + i, "Roma", 4) || !memcmp(nm + i, "Rom", 3) || !memcmp(nm + i, "Time", 4) || !memcmp(nm + i, "Seri", 4) || !memcmp(nm + i, "Geor", 4) || !memcmp(nm + i, "Camb", 4) || !memcmp(nm + i, "Garam", 4)) serif = true;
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
                if (c >= 0 && c2 < 65536) for (int k = c; k <= c2; ++k) f->widths.set(k, wd);
                i += 3;
            }
        }
        loadOwn(im, im->dget(d0, "FontDescriptor"), f);
        Val map = im->dget(d0, "CIDToGIDMap");
        if (map.k == V_STREAM) f->cidMap = im->decodeStream(map, f->cidMapLen);
    } else {
        int first = (int)im->numOf(im->dgetIn(fd, "FirstChar"), 0);
        Val w = im->dget(fd, "Widths");
        // Ширины Type 3 заданы в единицах самого шрифта, остальные в тысячных кегля.
        double unit = type3 ? im->numOf(im->at(im->dget(fd, "FontMatrix"), 0), 0.001) * 1000 : 1;
        for (int i = 0; i < w.b; ++i) f->widths.set(first + i, (int)(im->numOf(im->at(w, i), 0) * unit + (type3 ? 0.5 : 0)));
        Val fdsc = im->dget(fd, "FontDescriptor");
        f->defWidth = (int)im->numOf(im->dgetIn(fdsc, "MissingWidth"), f->widths.any ? 0 : 500);

        // Кодировка: базовая плюс /Differences.
        Val enc = im->dget(fd, "Encoding");
        f->named = enc.k == V_NAME || enc.k == V_DICT;
        bool winAnsi = im->nameIs(enc, "WinAnsiEncoding");
        Val diff;
        if (enc.k == V_DICT) {
            winAnsi = winAnsi || im->nameIs(im->dget(enc, "BaseEncoding"), "WinAnsiEncoding");
            diff = im->dget(enc, "Differences");
        }
        if (!f->uni.any) {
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
                if (type3) loadProc(im, fd, f, code, e);
                ++code;
            }
        }
        if (!type3) { loadOwn(im, fdsc, f); mapCodes(im, f, diff); }
    }
    if (type3) {
        f->type3 = true;
        Val m = im->dget(fd, "FontMatrix");
        f->matrix.a = im->numOf(im->at(m, 0), 0.001); f->matrix.b = im->numOf(im->at(m, 1), 0);
        f->matrix.c = im->numOf(im->at(m, 2), 0); f->matrix.d = im->numOf(im->at(m, 3), 0.001);
        f->matrix.e = im->numOf(im->at(m, 4), 0); f->matrix.f = im->numOf(im->at(m, 5), 0);
        f->procRes = im->dget(fd, "Resources");
    } else if (!f->own) {
        Val dsc = im->dget(f->cid ? im->resolve(im->at(im->dget(fd, "DescendantFonts"), 0)) : fd, "FontDescriptor");
        const int flags = (int)im->numOf(im->dgetIn(dsc, "Flags"), 0);   // 1 моно, 2 с засечками, 64 курсив
        if (flags & 1) f->mono = true;
        if (flags & 2) serif = true;
        if (flags & 64) italic = true;
        const char* like = f->mono ? "Liberation Mono" : serif ? "Liberation Serif" : "Liberation Sans";
        f->sub = vecOutlines(vecFamilyByName(like), f->bold ? BOLD : REGULAR, italic);
    }
    return f;
}

const Face* faceFor(const FontInfo* f, int size) {
    if (size < 5) size = 5;
    if (size > 200) size = 200;
    return ui::font(size, f && f->bold ? BOLD : REGULAR, f && f->mono ? MONO : SANS);
}

// ---- закраска ----
// Лист всегда непрозрачный, поэтому смешивание простое.
void ink(u32& d, Color c, u32 a) {
    if (a >= 255) { d = 0xFF000000u | (c & 0xFFFFFF); return; }
    u32 i = 255 - a, rb = (d & 0xFF00FF) * i + (c & 0xFF00FF) * a + 0x800080, g = (d & 0xFF00) * i + (c & 0xFF00) * a + 0x8000;
    d = 0xFF000000u | (rb >> 8 & 0xFF00FF) | (g >> 8 & 0xFF00);
}
Rect clipOf(const Runner& r) { return r.s ? r.gs.clip.intersect(Rect(0, 0, r.s->w, r.s->h)) : Rect(); }

void paintShape(Runner& r, const font::Outline& o, const float m[6], Color c, double alpha, bool evenOdd) {
    Rect k = clipOf(r);
    if (k.empty()) return;
    const int win[4] = { k.x, k.y, k.right(), k.bottom() };
    if (!r.raster.draw(o, m, r.mask, 1 << 14, win, evenOdd) || !r.mask.w) return;
    const u32 al = alpha >= 1 ? 256 : alpha <= 0 ? 0 : (u32)(alpha * 256);
    for (int y = 0; y < r.mask.h; ++y) {
        const u8* q = r.mask.px.data() + (u64)y * (u64)r.mask.w;
        u32* d = r.s->row(r.mask.y + y) + r.mask.x;
        for (int x = 0; x < r.mask.w; ++x) if (q[x]) ink(d[x], c, (q[x] * al) >> 8);
    }
}
const float SAME[6] = { 1, 0, 0, 1, 0, 0 };

constexpr u32 MAX_OPS = 20000000;
constexpr u8 SEG_CLOSE = 9;                                // метка "замкнуть" в пути, до Outline не доходит

void fillPath(Runner& r, bool evenOdd) {
    font::Outline& o = r.shape; o.clear();
    float sx = 0, sy = 0; bool open = false;
    for (u64 i = 0; i < r.path.seg.size(); ++i) {
        const font::Outline::Seg& s = r.path.seg[i];
        if (s.kind == font::Outline::MOVE || s.kind == SEG_CLOSE) { if (open) o.line(sx, sy); open = false; if (s.kind == SEG_CLOSE) continue; sx = s.x; sy = s.y; }
        else open = true;
        o.seg.push(s);
    }
    if (open) o.line(sx, sy);
    paintShape(r, o, SAME, r.gs.fill, r.gs.fillA, evenOdd);
}

// Отрезок линии четырёхугольником, всегда с одним направлением обхода: стыки не гасят друг друга.
void strokeSeg(font::Outline& o, float x0, float y0, float x1, float y1, float half, bool curve = false) {
    float dx = x1 - x0, dy = y1 - y0, l = (float)sqrtd((double)(dx * dx + dy * dy));
    if (l < 0.01f) { dx = 1; dy = 0; l = 1; }
    float ux = dx / l * half, uy = dy / l * half, e = half > 0.6f && !curve ? 0.5f : 0;   // чуть длиннее: угол без щели
    x0 -= ux * e; y0 -= uy * e; x1 += ux * e; y1 += uy * e;
    o.move(x0 - uy, y0 + ux); o.line(x1 - uy, y1 + ux); o.line(x1 + uy, y1 - ux); o.line(x0 + uy, y0 - ux); o.line(x0 - uy, y0 + ux);
}
void strokePath(Runner& r) {
    double k = sqrtd(absd(r.gs.ctm.a * r.gs.ctm.d - r.gs.ctm.b * r.gs.ctm.c)), sw = r.gs.lineW * k;
    if (sw < 0.8) sw = 0.8;
    const float half = (float)sw / 2;
    font::Outline& o = r.shape; o.clear();
    float px = 0, py = 0, sx = 0, sy = 0;
    for (u64 i = 0; i < r.path.seg.size(); ++i) {
        const font::Outline::Seg& s = r.path.seg[i];
        if (s.kind == font::Outline::MOVE) { px = sx = s.x; py = sy = s.y; continue; }
        if (s.kind == SEG_CLOSE) { strokeSeg(o, px, py, sx, sy, half); px = sx; py = sy; continue; }
        float ox = px, oy = py;
        int n = 1;
        if (s.kind == font::Outline::CUBIC) {
            double len = absd(s.ax - px) + absd(s.ay - py) + absd(s.bx - s.ax) + absd(s.by - s.ay) + absd(s.x - s.bx) + absd(s.y - s.by);
            n = len > 512 ? 128 : 4 + (int)(len / 4);
        }
        for (int j = 1; j <= n; ++j) {
            float t = (float)j / (float)n, u = 1 - t, x = s.x, y = s.y;
            if (n > 1) {
                x = u * u * u * ox + 3 * u * u * t * s.ax + 3 * u * t * t * s.bx + t * t * t * s.x;
                y = u * u * u * oy + 3 * u * u * t * s.ay + 3 * u * t * t * s.by + t * t * t * s.y;
            }
            strokeSeg(o, px, py, x, y, half, n > 1);
            px = x; py = y;
        }
    }
    paintShape(r, o, SAME, r.gs.stroke, r.gs.strokeA, false);
}

// Точка листа -> доля картинки: u вправо, v сверху вниз. false - картинка сжата в линию.
struct Unmap {
    double a, b, c, d, e, f;
    bool set(const Mat& m) {
        double q = m.a * m.d - m.b * m.c;
        if (absd(q) < 1e-9) return false;
        a = m.d / q; b = -m.b / q; c = -m.c / q; d = m.a / q; e = -(m.e * a + m.f * c); f = -(m.e * b + m.f * d);
        return true;
    }
    void at(double x, double y, double& u, double& v) const { u = x * a + y * c + e; v = 1 - (x * b + y * d + f); }
};
Rect boxOf(const Mat& m) {
    double x[4], y[4];
    apply(m, 0, 0, x[0], y[0]); apply(m, 1, 0, x[1], y[1]); apply(m, 1, 1, x[2], y[2]); apply(m, 0, 1, x[3], y[3]);
    double lx = x[0], hx = lx, ly = y[0], hy = ly;
    for (int i = 1; i < 4; ++i) { if (x[i] < lx) lx = x[i]; if (x[i] > hx) hx = x[i]; if (y[i] < ly) ly = y[i]; if (y[i] > hy) hy = y[i]; }
    if (!(lx > -1e6 && ly > -1e6 && hx < 1e6 && hy < 1e6)) return Rect();
    int l = (int)lx - 1, t = (int)ly - 1;
    return Rect(l, t, (int)hx + 2 - l, (int)hy + 2 - t);
}

// Трафарет: где бит "краска", ложится цвет заливки. one - краска там, где единица.
void drawStencil(Runner& r, const u8* bits, u64 len, int w, int h, bool one) {
    Unmap q;
    if (!r.s || w <= 0 || h <= 0 || !q.set(r.gs.ctm)) return;
    Rect k = boxOf(r.gs.ctm).intersect(clipOf(r));
    const u64 stride = (u64)(w + 7) / 8;
    constexpr int N = 3;
    for (int y = k.y; y < k.bottom(); ++y) {
        u32* d = r.s->row(y);
        for (int x = k.x; x < k.right(); ++x) {
            int hit = 0;
            for (int j = 0; j < N * N; ++j) {
                double u, v;
                q.at(x + (j % N + 0.5) / N, y + (j / N + 0.5) / N, u, v);
                if (u < 0 || v < 0 || u >= 1 || v >= 1) continue;
                int ix = (int)(u * w), iy = (int)(v * h);
                u64 at = (u64)iy * stride + (u64)ix / 8;
                if (at < len && ((bits[at] >> (7 - (ix & 7)) & 1) != 0) == one) ++hit;
            }
            if (hit) ink(d[x], r.gs.fill, (u32)(hit * 255 / (N * N) * r.gs.fillA));
        }
    }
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

// Картинка из файла: 1, 2, 4, 8 и 16 бит, серая, RGB, CMYK, с палитрой.
bool loadImage(Document::Impl* im, Val xo, Surface& s) {
    int w = (int)im->numOf(im->dgetIn(xo, "Width"), 0), h = (int)im->numOf(im->dgetIn(xo, "Height"), 0);
    if (w <= 0 || h <= 0 || w > 12000 || h > 12000) return false;
    Val filt = im->dget(xo, "Filter");
    if (filt.k == V_ARR && filt.b) filt = im->resolve(im->at(filt, filt.b - 1));
    u64 len = 0;
    u8* data = im->decodeStream(xo, len, true);
    if (!data || !len) return false;
    if (im->nameIs(filt, "DCTDecode") || im->nameIs(filt, "DCT")) { bool ok = decodeImage(data, len, s); im->drop(data); return ok; }

    const bool stencil = im->dget(xo, "ImageMask").num != 0;
    int bpc = stencil ? 1 : (int)im->numOf(im->dgetIn(xo, "BitsPerComponent"), 8);
    auto compsOf = [&](Val cs) {
        if (im->nameIs(cs, "DeviceRGB") || im->nameIs(cs, "RGB")) return 3;
        if (im->nameIs(cs, "DeviceCMYK") || im->nameIs(cs, "CMYK")) return 4;
        if (cs.k == V_ARR && cs.b) {
            Val n0 = im->resolve(im->at(cs, 0));
            if (im->nameIs(n0, "ICCBased")) return (int)im->numOf(im->dgetIn(im->resolve(im->at(cs, 1)), "N"), 3);
            if (im->nameIs(n0, "CalRGB") || im->nameIs(n0, "Lab")) return 3;
        }
        return 1;
    };
    Val cs = im->dget(xo, "ColorSpace");
    Val kind = cs.k == V_ARR && cs.b ? im->resolve(im->at(cs, 0)) : Val{};
    int comps = compsOf(cs), palN = 0, palC = 3, palAt = -1;
    const u8* pal = nullptr; u8* palOwn = nullptr; u64 palLen = 0;
    if (im->nameIs(kind, "Indexed") || im->nameIs(kind, "I")) {
        comps = 1;
        palC = compsOf(im->resolve(im->at(cs, 1)));
        palN = (int)im->numOf(im->at(cs, 2), 255) + 1;
        Val t = im->resolve(im->at(cs, 3));
        if (t.k == V_STREAM) pal = palOwn = im->decodeStream(t, palLen);
        else if (t.k == V_STR) { palAt = t.a; palLen = (u64)t.b; }
        if (!pal && palAt < 0) palN = 0;
    }
    const bool inkOnly = im->nameIs(kind, "Separation") || im->nameIs(kind, "DeviceN");
    Val dec = im->dget(xo, "Decode");
    const bool flip = dec.k == V_ARR && !palN && im->numOf(im->at(dec, 0), 0) > im->numOf(im->at(dec, 1), 1);
    bool ok = (bpc == 1 || bpc == 2 || bpc == 4 || bpc == 8 || bpc == 16) && comps >= 1 && comps <= 4 && s.alloc(w, h);
    const u64 stride = ((u64)w * (u64)comps * (u64)bpc + 7) / 8;
    const int top = bpc >= 8 ? 255 : (1 << bpc) - 1;
    if (palAt >= 0) pal = im->blob.p + palAt;              // дальше ничего не разбирается, место не сдвинется
    for (int y = 0; ok && y < h; ++y) {
        const u64 base = (u64)y * stride;
        u32* row = s.row(y);
        for (int x = 0; x < w; ++x) {
            int v[4] = {};
            for (int c = 0; c < comps; ++c) {
                u64 bit = ((u64)x * (u64)comps + (u64)c) * (u64)bpc, at = base + bit / 8;
                int q = at < len ? data[at] : top;
                if (bpc < 8) q = q >> (8 - bpc - (int)(bit & 7)) & top;
                v[c] = palN ? q : (q * 255 / top) ^ (flip ? 255 : 0);
            }
            if (palN) {
                int i = v[0] < palN ? v[0] : palN - 1;
                for (int c = 0; c < palC && c < 4; ++c) { u64 at = (u64)i * (u64)palC + (u64)c; v[c] = at < palLen ? pal[at] : 0; }
            }
            const int n = palN ? palC : comps;
            if (n == 4) { double q[4] = { v[0] / 255.0, v[1] / 255.0, v[2] / 255.0, v[3] / 255.0 }; row[x] = 0xFF000000u | (colorFrom(q, 4) & 0xFFFFFF); }
            else if (n == 3) row[x] = 0xFF000000u | (u32)v[0] << 16 | (u32)v[1] << 8 | (u32)v[2];
            else { u32 g = (u32)(inkOnly ? 255 - v[0] : v[0]); row[x] = 0xFF000000u | g << 16 | g << 8 | g; }
        }
    }
    im->drop(palOwn); im->drop(data);
    return ok;
}

void drawImage(Runner& r, Val xo) {
    if (!r.p) return;
    Document::Impl* im = r.im;
    if (im->dget(xo, "ImageMask").num != 0) {
        u64 len = 0; u8* bits = im->decodeStream(xo, len);
        Val d = im->dget(xo, "Decode");
        if (bits) drawStencil(r, bits, len, (int)im->numOf(im->dgetIn(xo, "Width"), 0), (int)im->numOf(im->dgetIn(xo, "Height"), 0), d.k == V_ARR && im->numOf(im->at(d, 0), 0) > 0.5);
        im->drop(bits);
        return;
    }
    Surface s, veil;
    if (!loadImage(im, xo, s) || !s.px) return;
    Val sm = im->dget(xo, "SMask");
    if (sm.k == V_STREAM) loadImage(im, sm, veil);
    const Mat& m = r.gs.ctm;
    Rect box = boxOf(m);
    Rect dst(box.x + 1, box.y + 1, box.w - 2, box.h - 2);
    const bool straight = m.a > 0 && m.d < 0 && absd(m.b) + absd(m.c) < 0.01 * (absd(m.a) + absd(m.d));
    if (straight && !veil.px && r.gs.fillA >= 1 && dst.w > 0 && dst.h > 0 && dst.w < 20000 && dst.h < 20000) {
        Painter::State st = r.p->save();
        r.p->clipRect(r.gs.clip);
        r.p->blitScaled(s, dst, true);
        r.p->restore(st);
    } else if (Unmap q; q.set(m)) {
        Rect k = box.intersect(clipOf(r));
        constexpr int N = 2;
        for (int y = k.y; y < k.bottom(); ++y) {
            u32* d = r.s->row(y);
            for (int x = k.x; x < k.right(); ++x) {
                u32 rr = 0, gg = 0, bb = 0, aa = 0;
                for (int j = 0; j < N * N; ++j) {
                    double u, v;
                    q.at(x + (j % N + 0.5) / N, y + (j / N + 0.5) / N, u, v);
                    if (u < 0 || v < 0 || u >= 1 || v >= 1) continue;
                    u32 c = s.row((int)(v * s.h))[(int)(u * s.w)], a = veil.px ? veil.row((int)(v * veil.h))[(int)(u * veil.w)] & 255 : 255;
                    rr += (c >> 16 & 255) * a; gg += (c >> 8 & 255) * a; bb += (c & 255) * a; aa += a;
                }
                if (aa) ink(d[x], (rr / aa) << 16 | (gg / aa) << 8 | (bb / aa), (u32)(aa / (N * N) * r.gs.fillA));
            }
        }
    }
    s.release(); veil.release();
}

void run(Runner& r, Val res, const u8* content, u64 len);

// Буква контуром или потоком Type 3. m - из кегля в точки листа. false - нарисовать нечем.
bool drawGlyph(Runner& r, FontInfo* f, int code, u32 cp, int width, const Mat& m, Val res) {
    if (f->type3) {
        for (int i = 0; i < f->procs.n; ++i) {
            if (f->procs[i].code != code) continue;
            const GlyphProc p = f->procs[i];
            GState save = r.gs; Mat tm = r.tm, tlm = r.tlm; int sp = r.sp;
            r.gs.ctm = mul(f->matrix, m);
            ++r.depth;
            run(r, f->procRes.k == V_DICT && f->procRes.b ? f->procRes : res, p.d, p.len);
            --r.depth;
            r.gs = save; r.tm = tm; r.tlm = tlm; r.sp = sp;
            return true;
        }
        return cp == ' ';
    }
    const font::VecFont* v = f->own ? f->own : f->sub;
    if (!v) return false;
    int g = 0;
    double squeeze = 1;
    if (!f->own) {
        g = v->glyphFor(cp);
        if (!g) return false;
        // Чужие ширины: буква подгоняется под место, которое ей отвёл документ.
        int own = v->advance(g) * 1000 / v->unitsPerEm();
        if (own > 0 && width > 0) squeeze = (double)width / own;
        if (squeeze < 0.6) squeeze = 0.6;
        if (squeeze > 1.15) squeeze = 1.15;
    } else if (!f->cid) g = f->gid[code & 255];
    else if (v->isCff()) g = v->glyphForCid(code);
    else if (f->cidMap) g = (u64)code * 2 + 1 < f->cidMapLen ? f->cidMap[code * 2] << 8 | f->cidMap[code * 2 + 1] : 0;
    else g = code;
    if (!g && f->own && cp > 32) return false;             // буквы нет во вложенном: пусть будет системная
    if (!v->outline(g, r.shape)) return true;
    const double k = 1.0 / v->unitsPerEm();
    const float q[6] = { (float)(m.a * k * squeeze), (float)(m.b * k * squeeze), (float)(m.c * k), (float)(m.d * k), (float)m.e, (float)m.f };
    paintShape(r, r.shape, q, r.gs.render == 1 ? r.gs.stroke : r.gs.fill, r.gs.fillA, false);
    return true;
}

void showText(Runner& r, Val sv, Val res) {
    Document::Impl* im = r.im;
    if (sv.k != V_STR) return;
    FontInfo* f = r.gs.fontIdx >= 0 && r.gs.fontIdx < r.im->fonts.n ? r.im->fonts[r.gs.fontIdx] : nullptr;
    int n = sv.b;
    int step = (f && f->cid) ? 2 : 1;

    for (int i = 0; i + step <= n; i += step) {
        const u8* s = im->blob.p + sv.a;                   // буква Type 3 разбирает свой поток, blob переезжает
        int code = step == 2 ? ((s[i] << 8) | s[i + 1]) : s[i];
        int wid = f ? f->widths.get(code, f->defWidth) : 500;
        u32 cp = 0;
        if (f) {
            int u = f->uni.get(code, -1);
            cp = u >= 0 ? (u32)u : (step == 1 ? (u32)code : 0);
        } else cp = (u32)code;
        // Стандартным шрифтам ширины можно не писать: берём у замены, они у неё такие же.
        if (f && f->sub && !f->widths.any) if (int g = f->sub->glyphFor(cp)) wid = f->sub->advance(g) * 1000 / f->sub->unitsPerEm();

        double adv = ((double)wid / 1000.0) * r.gs.fs + r.gs.charSp;
        if (step == 1 && code == 32) adv += r.gs.wordSp;
        adv *= r.gs.hscale;

        if ((cp && cp != 0xFFFD) || (f && (f->own || f->type3))) {
            Mat trm;
            trm.a = r.gs.fs * r.gs.hscale; trm.d = r.gs.fs; trm.f = r.gs.rise;
            Mat m = mul(mul(trm, r.tm), r.gs.ctm);
            if (r.p && r.gs.render != 3 && r.gs.render != 7) {
                double size = sqrtd(absd(m.a * m.d - m.b * m.c));
                if (!(absd(m.e) < 30000 && absd(m.f) < 30000)) {}
                else if (f && drawGlyph(r, f, code, cp, wid, m, res)) {}
                else if (size >= 3 && size < 300 && cp != ' ') {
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
            if (r.t && cp && cp != 0xFFFD) {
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

void pathTo(Runner& r, u8 kind, double x, double y, double ax = 0, double ay = 0, double bx = 0, double by = 0) {
    if (r.path.seg.size() > (1u << 20)) return;
    double X, Y, A = 0, B = 0, C = 0, D = 0;
    apply(r.gs.ctm, x, y, X, Y);
    addPt(r, x, y);
    if (kind == font::Outline::CUBIC) { apply(r.gs.ctm, ax, ay, A, B); apply(r.gs.ctm, bx, by, C, D); addPt(r, ax, ay); addPt(r, bx, by); }
    r.path.seg.push({ kind, (float)X, (float)Y, (float)A, (float)B, (float)C, (float)D });
}
void pathClose(Runner& r) { if (r.path.seg.size()) r.path.seg.push({ SEG_CLOSE, 0, 0, 0, 0, 0, 0 }); }

// Картинка прямо в потоке: BI ключи ID данные EI. Трафареты запоминаются: ими рисуют буквы.
void inlineImage(Runner& r, Document::Impl::P& s) {
    Document::Impl* im = r.im;
    const u8* at = s.d + s.p;
    for (int i = 0; i < r.inl.n; ++i) if (r.inl[i].at == at) { const InlineMask m = r.inl[i]; drawStencil(r, m.bits, m.len, m.w, m.h, m.one); s.p = m.next; return; }
    static const char* const LONG[][2] = { { "W", "Width" }, { "H", "Height" }, { "BPC", "BitsPerComponent" }, { "CS", "ColorSpace" }, { "F", "Filter" },
        { "DP", "DecodeParms" }, { "IM", "ImageMask" }, { "D", "Decode" } };
    Ent e[16]; int n = 0;
    while (s.p < s.n) {
        Document::Impl::ws(s);
        if (s.p + 1 < s.n && s.d[s.p] == 'I' && s.d[s.p + 1] == 'D') { s.p += 3; break; }
        if (s.p >= s.n || s.d[s.p] != '/') return;
        Val k = im->parse(s), v = im->parse(s);
        for (auto& l : LONG) if (im->nameIs(k, l[0])) { k.b = (int)strlen(l[1]); k.a = im->putBlob((const u8*)l[1], k.b); break; }
        if (n < 16) e[n++] = { k, v };
    }
    Val d; d.k = V_DICT; d.a = im->ent.n; d.b = n;
    for (int i = 0; i < n; ++i) im->ent.push(e[i]);
    // Конец данных: шестнадцатеричные кончаются на ">", остальные ищем по EI между пробелами.
    const u64 from = s.p; u64 end = from;
    while (end < s.n && !(isWs(s.d[end]) && end + 2 < s.n && s.d[end + 1] == 'E' && s.d[end + 2] == 'I' && (end + 3 >= s.n || isWs(s.d[end + 3])))) ++end;
    s.p = end + 3 < s.n ? end + 3 : s.n;
    if (!r.s) return;
    Val x; x.k = V_STREAM; x.a = im->strm.n;
    im->strm.push({ d, s.d, from, end - from });
    if (im->dget(x, "ImageMask").num != 0) {
        InlineMask m{ at, s.p, nullptr, 0, (int)im->numOf(im->dgetIn(x, "Width"), 0), (int)im->numOf(im->dgetIn(x, "Height"), 0), false };
        Val dec = im->dget(x, "Decode");
        m.one = dec.k == V_ARR && im->numOf(im->at(dec, 0), 0) > 0.5;
        m.bits = im->decodeStream(x, m.len);
        if (m.bits) { drawStencil(r, m.bits, m.len, m.w, m.h, m.one); r.inl.push(m); }
    } else drawImage(r, x);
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
        if (++r.ops > MAX_OPS) return;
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
                for (int i = 0; f && i < im->fonts.n; ++i) if (im->fonts[i] == f) r.gs.fontIdx = i;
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
            pathTo(r, font::Outline::MOVE, x, y); pathTo(r, font::Outline::LINE, x + w, y);
            pathTo(r, font::Outline::LINE, x + w, y + h); pathTo(r, font::Outline::LINE, x, y + h); pathClose(r);
            r.curX = r.startX = x; r.curY = r.startY = y;
        }
        else if (is("m")) { r.curX = r.startX = num(1); r.curY = r.startY = num(0); pathTo(r, font::Outline::MOVE, r.curX, r.curY); }
        else if (is("l")) { r.curX = num(1); r.curY = num(0); pathTo(r, font::Outline::LINE, r.curX, r.curY); }
        else if (is("c")) { double a = num(5), b = num(4), c = num(3), d = num(2); r.curX = num(1); r.curY = num(0); pathTo(r, font::Outline::CUBIC, r.curX, r.curY, a, b, c, d); }
        else if (is("v")) { double a = r.curX, b = r.curY, c = num(3), d = num(2); r.curX = num(1); r.curY = num(0); pathTo(r, font::Outline::CUBIC, r.curX, r.curY, a, b, c, d); }
        else if (is("y")) { double a = num(3), b = num(2); r.curX = num(1); r.curY = num(0); pathTo(r, font::Outline::CUBIC, r.curX, r.curY, a, b, r.curX, r.curY); }
        else if (is("h")) { r.curX = r.startX; r.curY = r.startY; pathClose(r); }
        else if (is("f") || is("F") || is("f*") || is("B") || is("B*") || is("b") || is("b*") || is("S") || is("s")) {
            const bool stroke = op[0] == 'S' || op[0] == 's' || op[0] == 'B' || op[0] == 'b';
            if (op[0] == 's' || op[0] == 'b') pathClose(r);
            if (r.s) {
                if (op[0] != 'S' && op[0] != 's') fillPath(r, k == 2);
                if (stroke) strokePath(r);
            }
            endPath(r);
        }
        else if (is("BI")) inlineImage(r, s);
        else if (is("gs")) {
            Val nm = ns ? st[ns - 1] : Val{}, all = im->dget(res, "ExtGState");
            for (int i = 0; nm.k == V_NAME && all.k == V_DICT && i < all.b; ++i) {
                Ent e = im->ent.p[all.a + i];
                if (e.key.k != V_NAME || e.key.b != nm.b || memcmp(im->blob.p + e.key.a, im->blob.p + nm.a, (u64)nm.b)) continue;
                Val g = im->resolve(e.val);
                r.gs.fillA = im->numOf(im->dgetIn(g, "ca"), r.gs.fillA); r.gs.strokeA = im->numOf(im->dgetIn(g, "CA"), r.gs.strokeA);
                r.gs.lineW = im->numOf(im->dgetIn(g, "LW"), r.gs.lineW);
                break;
            }
        }
        else if (is("cs") || is("CS")) {
            Val nm = ns ? st[ns - 1] : Val{}, all = im->dget(res, "ColorSpace"), cs;
            for (int i = 0; nm.k == V_NAME && all.k == V_DICT && i < all.b; ++i) {
                Ent e = im->ent.p[all.a + i];
                if (e.key.k == V_NAME && e.key.b == nm.b && !memcmp(im->blob.p + e.key.a, im->blob.p + nm.a, (u64)nm.b)) { cs = im->resolve(e.val); break; }
            }
            Val kind = cs.k == V_ARR && cs.b ? im->resolve(im->at(cs, 0)) : Val{};
            bool part = im->nameIs(kind, "Separation") || im->nameIs(kind, "DeviceN");
            if (op[0] == 'c') { r.gs.fillInk = part; r.gs.fill = 0xFF000000; } else { r.gs.strokeInk = part; r.gs.stroke = 0xFF000000; }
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
                if (cnt == 1 && (op[0] == 's' ? r.gs.fillInk : r.gs.strokeInk)) ord[0] = 1 - ord[0];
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
    r.s = &out;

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
    const Impl::Mark at = im->mark();
    run(r, res, content, len);
    for (int k = 0; k < r.inl.n; ++k) im->drop((u8*)r.inl[k].bits);
    im->rewind(at);
    im->drop(content);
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
        const Impl::Mark at = im->mark();
        run(r, res, content, len);
        im->rewind(at);
        im->drop(content);
    }
    out[t.len] = 0;
    return t.len;
}
}
