// ЫвакОС - документы, где разметка идёт прямо в тексте: RTF, HTML, FB2, CSV, Markdown.
// Здесь же кодировки и числа ячеек, общие для всех.
#include "parts.hpp"
#include "xml.hpp"

namespace yvak::doc {

// ---- кодировки ----

u32 byteToCp(int cp, u8 b) {
    if (b < 0x80) return b;
    static constexpr u16 W1251[64] = { 0x402,0x403,0x201A,0x453,0x201E,0x2026,0x2020,0x2021,0x20AC,0x2030,0x409,0x2039,0x40A,0x40C,0x40B,0x40F,0x452,0x2018,0x2019,0x201C,0x201D,0x2022,0x2013,0x2014,0xFFFD,0x2122,0x459,0x203A,0x45A,0x45C,0x45B,0x45F,
        0xA0,0x40E,0x45E,0x408,0xA4,0x490,0xA6,0xA7,0x401,0xA9,0x404,0xAB,0xAC,0xAD,0xAE,0x407,0xB0,0xB1,0x406,0x456,0x491,0xB5,0xB6,0xB7,0x451,0x2116,0x454,0xBB,0x458,0x405,0x455,0x457 };
    static constexpr u16 W1252[32] = { 0x20AC,0xFFFD,0x201A,0x192,0x201E,0x2026,0x2020,0x2021,0x2C6,0x2030,0x160,0x2039,0x152,0xFFFD,0x17D,0xFFFD,0xFFFD,0x2018,0x2019,0x201C,0x201D,0x2022,0x2013,0x2014,0x2DC,0x2122,0x161,0x203A,0x153,0xFFFD,0x17E,0x178 };
    if (cp == 1251) return b >= 0xC0 ? 0x410u + (b - 0xC0) : W1251[b - 0x80];
    if (cp == 866) return b < 0xB0 ? 0x410u + (b - 0x80) : b >= 0xE0 && b < 0xF0 ? 0x440u + (b - 0xE0) : b == 0xF0 ? 0x401 : b == 0xF1 ? 0x451 : 0x2592;
    if (cp == 20866) {
        static constexpr u8 K[32] = { 30,0,1,22,4,5,20,3,21,8,9,10,11,12,13,14,15,31,16,17,18,19,6,2,28,27,7,24,29,25,23,26 };
        if (b >= 0xE0) return 0x410u + K[b - 0xE0];
        if (b >= 0xC0) return 0x430u + K[b - 0xC0];
        return b == 0xA3 ? 0x451 : b == 0xB3 ? 0x401 : 0x2592;
    }
    return b < 0xA0 ? W1252[b - 0x80] : b;
}

namespace {
bool validUtf8(const u8* d, u64 n) {
    for (u64 i = 0; i < n;) {
        u8 c = d[i]; int l = c < 0x80 ? 1 : (c >> 5) == 6 ? 2 : (c >> 4) == 14 ? 3 : (c >> 3) == 30 ? 4 : 0;
        if (!l) return false;
        if (i + (u64)l > n) return true;           // обрезан на полубукве - не беда
        for (int k = 1; k < l; ++k) if ((d[i + (u64)k] & 0xC0) != 0x80) return false;
        i += (u64)l;
    }
    return true;
}
bool findText(const char* s, u64 n, const char* w) { u64 l = strlen(w); for (u64 i = 0; i + l <= n; ++i) { u64 k = 0; while (k < l && (s[i + k] | (s[i + k] >= 'A' && s[i + k] <= 'Z' ? 32 : 0)) == w[k]) ++k; if (k == l) return true; } return false; }
}

void toUtf8(const u8* d, u64 n, Text& out) {
    if (n >= 3 && d[0] == 0xEF && d[1] == 0xBB && d[2] == 0xBF) { d += 3; n -= 3; }
    bool le = n >= 2 && d[0] == 0xFF && d[1] == 0xFE, be = n >= 2 && d[0] == 0xFE && d[1] == 0xFF;
    if (le || be) {
        for (u64 i = 2; i + 1 < n; i += 2) {
            u32 c = le ? (u32)(d[i] | d[i + 1] << 8) : (u32)(d[i] << 8 | d[i + 1]);
            if (c >= 0xD800 && c < 0xDC00 && i + 3 < n) { u32 l = le ? (u32)(d[i + 2] | d[i + 3] << 8) : (u32)(d[i + 2] << 8 | d[i + 3]); c = 0x10000 + ((c - 0xD800) << 10) + ((l - 0xDC00) & 0x3FF); i += 2; }
            out.cp(c);
        }
        return;
    }
    if (validUtf8(d, n)) { out.append(reinterpret_cast<const char*>(d), n); return; }
    const char* s = reinterpret_cast<const char*>(d); u64 head = n < 400 ? n : 400;
    int cp = findText(s, head, "koi8-r") ? 20866 : findText(s, head, "866") ? 866 : findText(s, head, "iso-8859-1") || findText(s, head, "windows-1252") ? 1252 : 1251;
    for (u64 i = 0; i < n; ++i) out.cp(byteToCp(cp, d[i]));
}

// ---- числа ----

double parseDouble(const char* s) {
    bool neg = *s == '-'; if (neg || *s == '+') ++s;
    double v = 0; int e = 0;
    while (*s >= '0' && *s <= '9') v = v * 10 + (*s++ - '0');
    if (*s == '.' || *s == ',') for (++s; *s >= '0' && *s <= '9'; ++s) { v = v * 10 + (*s - '0'); --e; }
    if (*s == 'e' || *s == 'E') { ++s; bool en = *s == '-'; if (en || *s == '+') ++s; int x = 0; while (*s >= '0' && *s <= '9' && x < 1000) x = x * 10 + (*s++ - '0'); e += en ? -x : x; }
    double p = 1, b = 10; for (int k = e < 0 ? -e : e; k; k >>= 1, b *= b) if (k & 1) p *= b;
    v = e < 0 ? v / p : v * p;
    return neg ? -v : v;
}

namespace {
double pow10(int n) { double p = 1; while (n-- > 0) p *= 10; return p; }
void fixed(double v, int dec, bool groups, Text& o) {
    if (v < 0) { v = -v; if (v * pow10(dec) >= 0.5) o.add("-"); }
    if (dec > 15) dec = 15;
    while (dec && v * pow10(dec) > 9e17) --dec;
    if (v > 9e17) { o.add(">9E17"); return; }
    u64 p = 1; for (int i = 0; i < dec; ++i) p *= 10;
    u64 all = (u64)(v * (double)p + 0.5), whole = all / p, frac = all % p;
    char t[32]; int k = 0; u64 w = whole; do t[k++] = (char)('0' + w % 10); while (w /= 10);
    while (k) { o.add(t + --k, 1); if (groups && k && k % 3 == 0) o.cp(0xA0); }
    if (dec) { o.add(","); for (u64 q = p / 10; q; q /= 10) { char c = (char)('0' + frac / q % 10); o.add(&c, 1); } }
}
void expo(double v, int dec, Text& o, bool trim = false) {
    if (v < 0) { o.add("-"); v = -v; }
    int e = 0; if (v > 0) { while (v >= 10 && e < 400) { v /= 10; ++e; } while (v < 1 && e > -400) { v *= 10; --e; } }
    if (v * pow10(dec) + 0.5 >= 10 * pow10(dec)) { v /= 10; ++e; }
    fixed(v, dec, false, o); if (trim) { while (o.size() > 1 && o[o.size() - 1] == '0') o.cut(o.size() - 1); if (o[o.size() - 1] == ',') o.cut(o.size() - 1); } o.add(e < 0 ? "E-" : "E+"); if (e < 0) e = -e; if (e < 10) o.add("0"); o.num(e);
}
void general(double v, Text& o) {
    double a = v < 0 ? -v : v;
    if (a != 0 && (a >= 1e15 || a < 1e-5)) { expo(v, 5, o, true); return; }
    int d = 0;
    for (; d < 10; ++d) { double s = a * pow10(d), r = (double)(u64)(s + 0.5); double x = r - s; if (x < 0) x = -x; if (x <= s * 1e-11) break; }
    fixed(v, d, false, o);
}
void two(int v, Text& o) { char b[2] = { (char)('0' + v / 10 % 10), (char)('0' + v % 10) }; o.add(b, 2); }
}

void formatCell(double v, int id, const char* f, bool d1904, Text& out) {
    if (!(v == v)) { out.add("#ЧИСЛО!"); return; }
    bool date = false, time = false, pct = false, exp = false, groups = false, num = false, secs = false; int dec = 0; Text pre, post;
    if (!f) {
        if (id == 0 || id == 49 || id == 12 || id == 13) { general(v, out); return; }
        if (id >= 14 && id <= 17) date = true; else if ((id >= 18 && id <= 21) || (id >= 45 && id <= 47)) { time = true; secs = id == 19 || id == 21 || id >= 45; } else if (id == 22) date = time = true;
        else if (id == 9 || id == 10) { pct = num = true; dec = id == 10 ? 2 : 0; } else if (id == 11 || id == 48) { exp = true; dec = 2; }
        else if (id == 1 || id == 2) { num = true; dec = id == 2 ? 2 : 0; }
        else if ((id >= 3 && id <= 8) || (id >= 37 && id <= 44)) { groups = num = true; dec = id == 4 || id == 7 || id == 8 || id == 39 || id == 40 || id == 43 || id == 44 ? 2 : 0; }
        else { general(v, out); return; }
    } else {
        bool point = false, hash = false;
        for (const char* p = f; *p && *p != ';'; ++p) {
            Text& lit = num || hash ? post : pre;
            if (*p == '"') { for (++p; *p && *p != '"'; ++p) lit.add(p, 1); if (!*p) break; continue; }
            if (*p == '\\' && p[1]) { ++p; lit.add(p, 1); continue; }
            if (*p == '_' && p[1]) { ++p; continue; }
            if (*p == '*' && p[1]) { ++p; continue; }
            if (*p == '[') { if (p[1] == '$') for (const char* q = p + 2; *q && *q != ']' && *q != '-'; ++q) lit.add(q, 1); else if ((p[1] | 32) == 'h' || (p[1] | 32) == 'm') time = true; while (*p && *p != ']') ++p; if (!*p) break; continue; }
            char c = *p >= 'A' && *p <= 'Z' ? (char)(*p + 32) : *p;
            if (!strncmp(f, "General", 7) && p == f) { general(v, out); return; }
            if (c == 'y' || c == 'd' || c == 0) date = true; else if (c == 'h') time = true; else if (c == 's') { time = secs = true; }
            else if (c == 'm' && !time) { const char* q = p; while (*q == 'm' || *q == 'M') ++q; if (*q == ':' || *q == 's') time = true; else date = true; p = q - 1; }
            else if (c == '0' || c == '#' || c == '?') { num = true; hash = true; if (point) dec += c != '#'; } else if (c == '.') point = true; else if (c == ',') groups = groups || hash; else if (c == '%') pct = num = true;
            else if (c == 'e' && (p[1] == '+' || p[1] == '-')) { exp = true; break; } else if (c == ' ' && num) post.add(" "); else if ((u8)c >= 0x80 || c == '$') lit.add(p, 1);
        }
    }
    if (date || time) {
        double days = v < 0 ? 0 : v; if (days > 2958466) { general(v, out); return; }
        i64 z = (i64)days; int sec = (int)((days - (double)z) * 86400 + 0.5); if (sec >= 86400) { sec -= 86400; ++z; }
        if (date) {
            // Дни от 30.12.1899 (или 01.01.1904) в число, месяц, год.
            i64 q = z + (d1904 ? 24107 : 25569 - 2 * 25569) + 719468; if (!d1904) q = z - 25569 + 719468; else q = z - 24107 + 719468;
            i64 era = q / 146097; i64 doe = q - era * 146097, yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365, doy = doe - (365 * yoe + yoe / 4 - yoe / 100), mp = (5 * doy + 2) / 153;
            int d = (int)(doy - (153 * mp + 2) / 5 + 1), m = (int)(mp < 10 ? mp + 3 : mp - 9); i64 y = yoe + era * 400 + (m <= 2);
            two(d, out); out.add("."); two(m, out); out.add("."); out.num(y);
        }
        if (time) { if (date) out.add(" "); i64 h = date ? sec / 3600 : sec / 3600 + (f && f[0] == '[' ? z * 24 : 0); if (h > 99) out.num(h); else two((int)h, out); out.add(":"); two(sec / 60 % 60, out); if (secs) { out.add(":"); two(sec % 60, out); } }
        return;
    }
    if (!num && !exp) { if (pre.size()) out.append(pre.data(), pre.size()); general(v, out); return; }
    if (v < 0 && pre.size()) { out.add("-"); v = -v; }
    out.append(pre.data(), pre.size());
    if (exp) expo(v, dec, out); else fixed(pct ? v * 100 : v, dec, groups, out);
    if (pct) out.add("%");
    while (post.size() && post[post.size() - 1] == ' ') post.cut(post.size() - 1);
    out.append(post.data(), post.size());
}

// ---- html ----

void readHtml(Ctx& c, const char* s, u64 n) {
    Xml x(s, n, true); Rich& o = c.o; Vec<Fmt> st; Fmt cur; u8 para = 0; int pre = 0; bool space = true, inBody = !findText(s, n, "<body"); Vec<u8> lists;
    Table* tab = nullptr; Rich cell; int tdepth = 0; bool th = false; Rich* t = &o;
    auto block = [&]() { if (t->size() && t->last() != '\n') { t->f = Fmt{}; t->f.para = para; t->nl(); } space = true; };
    for (Xml::Tok k; (k = x.next()) != Xml::END && !o.full;) {
        if (x.is("body") && k != Xml::TEXT) { inBody = true; continue; }
        if (k == Xml::TEXT) {
            if (!inBody) continue;
            t->f = cur; t->f.para = para; if (pre) t->f.flags |= F_MONO;
            x.text([&](const char* b, u64 l) { for (u64 i = 0; i < l; ++i) { char ch = b[i]; if (!pre) { if (ch == '\n' || ch == '\t' || ch == '\r') ch = ' '; if (ch == ' ' && space) continue; space = ch == ' '; } t->put(&ch, 1); } });
            continue;
        }
        bool open = k == Xml::OPEN; const char* g = x.name;
        if (open && (x.is("script") || x.is("style") || x.is("head") || x.is("title") || x.is("svg"))) { x.skip(); continue; }
        if (!inBody) continue;
        bool inl = x.is("b") || x.is("strong") || x.is("u") || x.is("ins") || x.is("s") || x.is("del") || x.is("strike") || x.is("code") || x.is("tt") || x.is("kbd") || x.is("small") || x.is("i") || x.is("em") || x.is("a");
        if (inl) {
            if (!open) { if (st.size()) { cur = st[st.size() - 1]; st.cut(st.size() - 1); } continue; }
            st.push(cur);
            if (x.is("b") || x.is("strong")) cur.flags |= F_BOLD; else if (x.is("u") || x.is("ins")) cur.flags |= F_UNDER; else if (x.is("s") || x.is("del") || x.is("strike")) cur.flags |= F_STRIKE;
            else if (x.is("code") || x.is("tt") || x.is("kbd")) cur.flags |= F_MONO; else if (x.is("small")) cur.size = 13;
        }
        else if (x.is("br")) { if (open) { t->f = cur; t->f.para = para; t->nl(); space = true; } }
        else if (g[0] == 'h' && g[1] >= '1' && g[1] <= '6' && !g[2]) { block(); if (open && !tab) t->gap(); para = open ? headPara(g[1] - '0') : 0; }
        else if (x.is("ul") || x.is("ol")) { block(); if (open) lists.push(x.is("ol") ? P_NUM : P_BULLET); else if (lists.size()) lists.cut(lists.size() - 1); para = 0; }
        else if (x.is("li")) { block(); para = open ? (lists.size() ? lists[lists.size() - 1] : (u8)P_BULLET) : 0; }
        else if (x.is("pre")) { block(); pre += open ? 1 : pre ? -1 : 0; }
        else if (x.is("hr")) { if (open) { block(); t->f = Fmt{}; t->f.color = C_DIM; t->put("────────────────────\n"); } }
        else if (x.is("table")) {
            if (open) { if (!tdepth++) { block(); void* m = heap::kmalloc(sizeof(Table)); if (!m) return; tab = new (m) Table(); cell.cut(0); t = &cell; } }
            else if (tdepth && !--tdepth) { t = &o; drawTable(c, *tab); tab->~Table(); heap::kfree(tab); tab = nullptr; space = true; }
        }
        else if ((x.is("td") || x.is("th")) && tdepth == 1) { if (open) { cell.cut(0); th = x.is("th"); space = true; } else { tab->cell(cell.text(), cell.size(), th); cell.cut(0); } }
        else if (x.is("tr") && tdepth == 1) { if (!open) tab->endRow(); }
        else if (x.is("p") || x.is("div") || x.is("section") || x.is("article") || x.is("blockquote") || x.is("dt") || x.is("dd") || x.is("figure") || x.is("figcaption") || x.is("header") || x.is("footer") || x.is("tr")) {
            block(); char v[64];
            if (open && !(para & (P_BULLET | P_NUM))) { para = (u8)(para & 12); if ((x.attr("align", v, sizeof(v)) && !strcmp(v, "center")) || (x.attr("style", v, sizeof(v)) && findText(v, strlen(v), "center"))) para |= P_CENTER; } else if (!open && !(para & (P_BULLET | P_NUM))) para = 0;
        }
    }
    if (tab) { t = &o; drawTable(c, *tab); tab->~Table(); heap::kfree(tab); }
    block();
}

// ---- fb2 ----

bool readFb2(Ctx& c, const char* s, u64 n) {
    if (!findText(s, n < 4096 ? n : 4096, "<fictionbook")) return false;
    c.r.kind = "Книга FB2"; Xml x(s, n); Rich& o = c.o; Text title, author, first; bool info = false, body = false, inTitle = false, text = false, poem = false; int depth = 0; char want = 0; Fmt cur; u8 para = 0; int bodies = 0;
    auto endPara = [&]() { if (o.last() == ' ') o.cut(o.size() - 1); o.f = Fmt{}; o.f.para = para; o.nl(); };
    for (Xml::Tok k; (k = x.next()) != Xml::END && !o.full;) {
        if (k == Xml::TEXT) {
            if (want == 't') x.text(title); else if (want == 'a') { x.text(author); author.add(" "); }
            else if (text) { o.f = cur; o.f.para = para; x.text([&](const char* b, u64 l) { for (u64 i = 0; i < l; ++i) { char ch = b[i] == '\n' || b[i] == '\t' || b[i] == '\r' ? ' ' : b[i]; if (ch == ' ' && (o.last() == ' ' || o.last() == '\n')) continue; o.put(&ch, 1); } }); }
            continue;
        }
        bool open = k == Xml::OPEN;
        if (x.is("title-info")) { info = open; continue; }
        if (info) { want = !open ? 0 : x.is("book-title") ? 't' : x.is("first-name") || x.is("last-name") ? 'a' : 0; if (x.is("annotation") || x.is("coverpage") || x.is("translator")) { if (open) x.skip(); want = 0; } continue; }
        if (open && x.is("binary")) { x.skip(); continue; }
        if (x.is("body")) {
            body = open; depth = 0;
            if (open && !bodies++) { o.f.para = headPara(1); o.put(title.data(), title.size()); o.nl(); o.f = Fmt{}; o.f.color = C_DIM; o.put(author.data(), author.size()); o.nl(); o.f = Fmt{}; }
            continue;
        }
        if (!body) continue;
        if (x.is("section")) { depth += open ? 1 : depth ? -1 : 0; if (open) o.para(); }
        else if (open && x.is("title") && !depth && bodies == 1) x.skip();         // название книги уже написано
        else if (x.is("title")) { inTitle = open; if (open) { o.gap(); } }
        else if (x.is("p") || x.is("v") || x.is("subtitle") || x.is("text-author")) {
            if (open) { text = true; cur = Fmt{}; para = inTitle ? headPara(depth + 1) : x.is("subtitle") ? (u8)(headPara(3) | P_CENTER) : x.is("text-author") ? P_RIGHT : 0; if (poem) cur.color = 0; } else { endPara(); text = false; para = 0; }
        }
        else if (x.is("strong")) { if (open) cur.flags |= F_BOLD; else cur.flags &= (u8)~F_BOLD; }
        else if (x.is("strikethrough")) { if (open) cur.flags |= F_STRIKE; else cur.flags &= (u8)~F_STRIKE; }
        else if (x.is("code")) { if (open) cur.flags |= F_MONO; else cur.flags &= (u8)~F_MONO; }
        else if (x.is("poem")) { poem = open; o.para(); } else if (x.is("stanza") || x.is("empty-line")) { if (open) { o.f = Fmt{}; o.gap(); } }
    }
    return bodies > 0;
}

// ---- csv ----

bool readCsv(Ctx& c, const char* s, u64 n, bool tabs) {
    c.r.kind = tabs ? "Таблица TSV" : "Таблица CSV";
    // Разделитель тот, которого больше в первых строках вне кавычек.
    int cnt[3] = {}; bool q = false; u64 lines = 0;
    for (u64 i = 0; i < n && lines < 20; ++i) { if (s[i] == '"') q = !q; else if (!q) { if (s[i] == ';') ++cnt[0]; else if (s[i] == ',') ++cnt[1]; else if (s[i] == '\t') ++cnt[2]; else if (s[i] == '\n') ++lines; } }
    char sep = tabs || (cnt[2] > cnt[0] && cnt[2] > cnt[1]) ? '\t' : cnt[0] >= cnt[1] && cnt[0] ? ';' : ',';
    Table t; t.grid = false; t.maxWidth = SHEET_WIDTH; Text f; int row = 0;
    auto end = [&]() { bool num = f.size() > 0; for (u64 i = 0; i < f.size(); ++i) { char ch = f[i]; if (!((ch >= '0' && ch <= '9') || ch == '.' || ch == ',' || ch == '-' || ch == ' ' || ch == '%')) num = false; } t.cell(f.data(), f.size(), !row, num); f.clear(); };
    bool any = false;
    for (u64 i = 0; i < n;) {
        if (s[i] == '"' && !f.size()) { for (++i; i < n; ++i) { if (s[i] == '"') { if (i + 1 < n && s[i + 1] == '"') ++i; else break; } f.add(s + i, 1); } ++i; any = true; continue; }
        if (s[i] == sep) { end(); any = true; ++i; continue; }
        if (s[i] == '\n') { if (any || f.size()) { end(); t.endRow(); ++row; } any = false; ++i; continue; }
        if (s[i] != '\r') f.add(s + i, 1);
        ++i;
    }
    if (any || f.size()) end();
    if (t.empty()) return false;
    drawTable(c, t);
    return true;
}

// ---- markdown ----

namespace {
void mdInline(Rich& o, const char* s, u64 n, Fmt base) {
    o.f = base;
    for (u64 i = 0; i < n;) {
        char ch = s[i]; bool two = i + 1 < n && s[i + 1] == ch;
        if (ch == '\\' && i + 1 < n) { o.put(s + i + 1, 1); i += 2; continue; }
        if (ch == '`') { u64 e = i + 1; while (e < n && s[e] != '`') ++e; if (e < n) { u8 was = o.f.flags; o.f.flags |= F_MONO; o.put(s + i + 1, e - i - 1); o.f.flags = was; i = e + 1; continue; } }
        if ((ch == '*' || ch == '_') && two) { o.f.flags ^= F_BOLD; i += 2; continue; }
        if (ch == '~' && two) { o.f.flags ^= F_STRIKE; i += 2; continue; }
        if (ch == '*' && i + 1 < n && (s[i + 1] != ' ' || (i && s[i - 1] != ' '))) { ++i; continue; }
        if (ch == '[' || (ch == '!' && i + 1 < n && s[i + 1] == '[')) {
            u64 b = i + (ch == '!' ? 2 : 1), e = b; while (e < n && s[e] != ']') ++e;
            if (e + 1 < n && s[e + 1] == '(') { u64 z = e + 2; while (z < n && s[z] != ')') ++z; Fmt was = o.f; o.f.color = C_BLUE; o.put(s + b, e - b); o.f = was; i = z + 1; continue; }
        }
        o.put(s + i, 1); ++i;
    }
}
}

void readMarkdown(Ctx& c, const char* s, u64 n) {
    c.r.kind = "Markdown"; Rich& o = c.o; bool code = false; Table* tab = nullptr; int rows = 0;
    auto flush = [&]() { if (tab) { drawTable(c, *tab); tab->~Table(); heap::kfree(tab); tab = nullptr; } };
    for (u64 i = 0; i < n && !o.full;) {
        u64 e = i; while (e < n && s[e] != '\n') ++e;
        const char* l = s + i; u64 m = e - i; i = e + 1; if (m && l[m - 1] == '\r') --m;
        u64 sp = 0; while (sp < m && l[sp] == ' ') ++sp; const char* t = l + sp; u64 k = m - sp; Fmt f;
        if (k >= 3 && (!strncmp(t, "```", 3) || !strncmp(t, "~~~", 3))) { flush(); code = !code; continue; }
        if (code) { o.f = Fmt{}; o.f.flags = F_MONO; o.f.size = 14; o.put(l, m); o.nl(); continue; }
        if (k > 1 && t[0] == '|') {
            bool rule = true; for (u64 q = 0; q < k; ++q) if (t[q] != '|' && t[q] != '-' && t[q] != ':' && t[q] != ' ') rule = false;
            if (rule) continue;
            if (!tab) { void* p = heap::kmalloc(sizeof(Table)); if (!p) return; tab = new (p) Table(); rows = 0; }
            for (u64 a = 1; a < k;) { u64 z = a; while (z < k && t[z] != '|') ++z; if (z >= k && a == k) break; Rich cell; mdInline(cell, t + a, z - a, Fmt{}); tab->cell(cell.text(), cell.size(), !rows); a = z + 1; }
            tab->endRow(); ++rows; continue;
        }
        flush();
        u64 h = 0; while (h < k && t[h] == '#') ++h;
        if (h && h <= 6 && h < k && t[h] == ' ') { f.para = headPara((int)h); t += h + 1; k -= h + 1; }
        else if (k >= 3 && (t[0] == '-' || t[0] == '*' || t[0] == '_') && t[1] == t[0] && t[2] == t[0]) { o.f = Fmt{}; o.f.color = C_DIM; o.put("────────────────────\n"); continue; }
        else if (k > 1 && (t[0] == '-' || t[0] == '*' || t[0] == '+') && t[1] == ' ') { f.para = P_BULLET; t += 2; k -= 2; if (k > 3 && t[0] == '[' && t[2] == ']') { o.f = f; o.put(t[1] == ' ' ? "☐ " : "☑ "); t += 4; k -= 4; } }
        else if (k && t[0] == '>') { f.color = C_DIM; ++t; --k; if (k && t[0] == ' ') { ++t; --k; } }
        else { u64 d = 0; while (d < k && t[d] >= '0' && t[d] <= '9') ++d; if (d && d + 1 < k && (t[d] == '.' || t[d] == ')') && t[d + 1] == ' ') { f.para = P_NUM; t += d + 2; k -= d + 2; } }
        mdInline(o, t, k, f); o.f = Fmt{}; o.f.para = f.para; o.nl();
    }
    flush();
}

// ---- rtf ----

bool readRtf(Ctx& c, const u8* d, u64 n) {
    if (n < 6 || memcmp(d, "{\\rtf", 5)) return false;
    c.r.kind = "RTF"; Rich& o = c.o; Rich cell; Rich* t = &o; Table* tab = nullptr;
    struct St { Fmt f; u8 para; bool skip, inTab; u8 uc; }; Vec<St> st; St s{ Fmt{}, 0, false, false, 1 }; int cp = 1251, eat = 0, cur = 0; u32 hi = 0; Vec<u8> colors; Vec<u8> heads; bool colorTab = false, styleTab = false; int rgb[3] = {}; bool anyRgb = false; int styleNo = 0; Text styleName; u64 pStart = 0; bool listText = false, numbered = false;
    auto put = [&](u32 u) {
        if (colorTab) { if (u == ';') { colors.push(anyRgb ? nearColor((u32)(rgb[0] << 16 | rgb[1] << 8 | rgb[2])) : 0); rgb[0] = rgb[1] = rgb[2] = 0; anyRgb = false; } return; }
        if (styleTab) { if (u == ';') { const char* q = styleName.c(); int h = !strncmp(q, "heading ", 8) || !strncmp(q, "Heading ", 8) ? q[8] - '0' : 0; if (styleNo >= 0 && styleNo < 4096 && h > 0 && h < 10) { heads.resize((u64)styleNo + 1 > heads.size() ? (u64)styleNo + 1 : heads.size()); heads[(u64)styleNo] = (u8)h; } styleName.clear(); styleNo = 0; } else styleName.cp(u); return; }
        // Номер пункта Word пишет готовым текстом: по нему видно, что список с номерами.
        if (s.skip) { if (listText && u > ' ') { numbered = u >= '0' && u <= '9'; listText = false; } return; }
        listText = false;
        if (numbered && (s.para & P_BULLET)) s.para = (u8)((s.para & ~P_BULLET) | P_NUM);
        t->f = s.f; t->f.para = s.para; t->cp(u);
    };
    auto endTable = [&]() { if (tab && !s.inTab) { t = &o; drawTable(c, *tab); tab->~Table(); heap::kfree(tab); tab = nullptr; cell.cut(0); pStart = o.size(); } };
    for (u64 i = 0; i < n && !o.full;) {
        u8 ch = d[i];
        if (ch == '{') { if (st.size() > 4000) break; st.push(s); ++i; continue; }
        if (ch == '}') { ++i; if (!st.size()) break; bool was = s.skip; s = st[st.size() - 1]; st.cut(st.size() - 1); if (was != s.skip || !s.skip) { if (colorTab && !s.skip) colorTab = false; if (styleTab && cur > (int)st.size()) { styleTab = false; } } continue; }
        if (ch == '\r' || ch == '\n') { ++i; continue; }
        if (ch != '\\') { ++i; if (eat) { --eat; continue; } if (!s.skip || colorTab || styleTab) if (!s.skip || ch < 0x80) endTable(); put(byteToCp(cp, ch)); continue; }
        if (++i >= n) break;
        ch = d[i];
        if (ch == '\'') { auto hx = [](u8 x) { return x >= '0' && x <= '9' ? x - '0' : (x | 32) >= 'a' && (x | 32) <= 'f' ? (x | 32) - 'a' + 10 : 0; }; if (i + 2 >= n) break; u8 b = (u8)(hx(d[i + 1]) * 16 + hx(d[i + 2])); i += 3; if (eat) { --eat; continue; } if (!s.skip) endTable(); put(byteToCp(cp, b)); continue; }
        if (!((ch | 32) >= 'a' && (ch | 32) <= 'z')) { ++i; if (ch == '*') s.skip = true; else if (ch == '~') put(0xA0); else if (ch == '_') put('-'); else if (ch == '\\' || ch == '{' || ch == '}') put(ch); continue; }
        char w[32]; int k = 0; while (i < n && ((d[i] | 32) >= 'a' && (d[i] | 32) <= 'z')) { if (k < 31) w[k++] = (char)d[i]; ++i; } w[k] = 0;
        bool has = false, neg = false; int v = 0; if (i < n && d[i] == '-') { neg = true; ++i; } while (i < n && d[i] >= '0' && d[i] <= '9') { has = true; if (v < 100000000) v = v * 10 + (d[i] - '0'); ++i; } if (neg) v = -v; if (i < n && d[i] == ' ') ++i;
        auto is = [&](const char* q) { return !strcmp(w, q); }; bool on = !has || v;
        if (is("bin")) { if (v > 0 && (u64)v < n - i) i += (u64)v; else if (v > 0) i = n; continue; }
        if (is("colortbl")) { colorTab = true; cur = (int)st.size(); s.skip = true; continue; }
        if (is("stylesheet")) { styleTab = true; cur = (int)st.size(); s.skip = true; continue; }
        if (colorTab) { if (is("red")) { rgb[0] = v & 255; anyRgb = true; } else if (is("green")) { rgb[1] = v & 255; anyRgb = true; } else if (is("blue")) { rgb[2] = v & 255; anyRgb = true; } continue; }
        if (styleTab) { if (is("s")) styleNo = v; else if (is("u")) { put((u32)(v < 0 ? v + 65536 : v)); eat = s.uc; } continue; }
        static const char* const SKIP[] = { "fonttbl", "info", "pict", "object", "header", "headerl", "headerr", "headerf", "footer", "footerl", "footerr", "footerf", "footnote", "listtable", "listoverridetable", "generator", "themedata", "datastore", "fldinst", "xmlnstbl", "latentstyles", "listtext", "pntext", "nonshppict", "revtbl", "filetbl" };
        bool sk = false; for (const char* q : SKIP) if (is(q)) sk = true;
        if (sk) { s.skip = true; if (is("listtext") || is("pntext")) { listText = true; numbered = false; } continue; }
        if (is("ansicpg")) { cp = v == 1251 || v == 1252 || v == 866 ? v : 1252; continue; }
        if (is("uc")) { s.uc = (u8)(v < 0 ? 0 : v > 8 ? 8 : v); continue; }
        if (is("u")) { u32 u = (u32)(v < 0 ? v + 65536 : v) & 0xFFFF; eat = s.uc; if (u >= 0xD800 && u < 0xDC00) { hi = u; continue; } if (u >= 0xDC00 && u < 0xE000) { if (hi) put(0x10000 + ((hi - 0xD800) << 10) + (u - 0xDC00)); hi = 0; continue; } if (!s.skip) endTable(); put(u); continue; }
        eat = 0;
        if (s.skip) continue;
        if (is("par") || is("sect")) { endTable(); put('\n'); if (!tab || !s.inTab) { t->setPara(pStart < t->size() ? pStart : t->size(), s.para); pStart = t->size(); } }
        else if (is("line")) put('\n'); else if (is("tab")) put('\t'); else if (is("page")) { t->para(); }
        else if (is("emdash")) put(0x2014); else if (is("endash")) put(0x2013); else if (is("bullet")) put(0x2022); else if (is("lquote")) put(0x2018); else if (is("rquote")) put(0x2019); else if (is("ldblquote")) put(0x201C); else if (is("rdblquote")) put(0x201D);
        else if (is("b")) { if (on) s.f.flags |= F_BOLD; else s.f.flags &= (u8)~F_BOLD; } else if (is("ul")) { if (on) s.f.flags |= F_UNDER; else s.f.flags &= (u8)~F_UNDER; } else if (is("ulnone")) s.f.flags &= (u8)~F_UNDER; else if (is("strike")) { if (on) s.f.flags |= F_STRIKE; else s.f.flags &= (u8)~F_STRIKE; }
        else if (is("fs")) { int px = v * 2 / 3; s.f.size = (u8)(px < 11 ? 11 : px > 44 ? 44 : px); } else if (is("cf")) s.f.color = v > 0 && (u64)v < colors.size() ? colors[(u64)v] : 0; else if (is("plain")) s.f = Fmt{};
        else if (is("pard")) { s.para = 0; s.inTab = false; } else if (is("qc")) s.para = (u8)((s.para & ~3) | P_CENTER); else if (is("qr")) s.para = (u8)((s.para & ~3) | P_RIGHT); else if (is("ql") || is("qj")) s.para &= (u8)~3;
        else if (is("outlinelevel")) { if (v >= 0 && v < 9) s.para |= headPara(v + 1); } else if (is("s")) { if (v >= 0 && (u64)v < heads.size() && heads[(u64)v]) s.para |= headPara(heads[(u64)v]); }
        else if (is("ls")) { if (v > 0 && !(s.para & 12)) s.para |= P_BULLET; }
        else if (is("intbl")) { s.inTab = true; if (!tab) { o.para(); void* m = heap::kmalloc(sizeof(Table)); if (!m) return false; tab = new (m) Table(); cell.cut(0); t = &cell; } }
        else if (is("cell") && tab) { tab->cell(cell.text(), cell.size(), cell.size() && (cell.fmt()[0].flags & F_BOLD)); cell.cut(0); } else if (is("row") && tab) tab->endRow();
    }
    if (tab) { drawTable(c, *tab); tab->~Table(); heap::kfree(tab); }
    return true;
}
}
