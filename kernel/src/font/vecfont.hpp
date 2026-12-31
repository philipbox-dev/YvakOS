// ЫвакОС - векторные шрифты: TrueType и CFF (OTF, а также голый CFF из PDF).
// Файл шрифта чужой, поэтому каждое чтение идёт через проверку границ: битый шрифт даёт
// пустую букву, а не чтение за краем. Про экран и систему не знает, собирается и в тесте.
#pragma once
#include "../doc/rich.hpp"

namespace yvak::font {
// Контур буквы в единицах шрифта, ось y вверх.
struct Outline {
    enum : u8 { MOVE, LINE, QUAD, CUBIC };
    struct Seg { u8 kind; float x, y, ax, ay, bx, by; };   // a и b - управляющие точки
    doc::Vec<Seg> seg;
    void clear() { seg.clear(); }
    void move(float x, float y) { seg.push({ MOVE, x, y, 0, 0, 0, 0 }); }
    void line(float x, float y) { seg.push({ LINE, x, y, 0, 0, 0, 0 }); }
    void quad(float ax, float ay, float x, float y) { seg.push({ QUAD, x, y, ax, ay, 0, 0 }); }
    void cubic(float ax, float ay, float bx, float by, float x, float y) { seg.push({ CUBIC, x, y, ax, ay, bx, by }); }
};

struct Bytes {
    const u8* p = nullptr; u32 n = 0;
    u8  b(u32 o) const { return o < n ? p[o] : 0; }
    u32 u2(u32 o) const { return (u32)b(o) << 8 | b(o + 1); }
    int s2(u32 o) const { return (int)(short)u2(o); }
    u32 u4(u32 o) const { return u2(o) << 16 | u2(o + 2); }
    Bytes sub(u32 o, u32 len) const { if (o > n) return {}; return { p + o, len < n - o ? len : n - o }; }
    Bytes from(u32 o) const { return sub(o, n); }
};

class VecFont {
public:
    // Память шрифта должна жить, пока жив объект. index - номер в сборнике .ttc.
    bool open(const u8* d, u64 len, int index = 0) {
        *this = VecFont();
        if (!d || len < 12 || len > (64u << 20)) return false;
        f_ = { d, (u32)len };
        u32 base = 0;
        if (f_.u4(0) == tag("ttcf")) {
            if (index < 0 || (u32)index >= f_.u4(8)) return false;
            base = f_.u4(12 + 4 * (u32)index);
        }
        u32 v = f_.u4(base);
        if (v != 0x00010000 && v != tag("OTTO") && v != tag("true")) return f_.b(0) == 1 && openCff(f_);
        u32 count = f_.u2(base + 4);
        for (u32 i = 0; i < count && i < 128; ++i) {
            u32 r = base + 12 + 16 * i, t = f_.u4(r);
            Bytes s = f_.sub(f_.u4(r + 8), f_.u4(r + 12));
            if (t == tag("head")) head_ = s; else if (t == tag("maxp")) maxp_ = s;
            else if (t == tag("hhea")) hhea_ = s; else if (t == tag("hmtx")) hmtx_ = s;
            else if (t == tag("loca")) loca_ = s; else if (t == tag("glyf")) glyf_ = s;
            else if (t == tag("cmap")) cmap_ = s; else if (t == tag("OS/2")) os2_ = s;
            else if (t == tag("name")) name_ = s; else if (t == tag("post")) post_ = s;
            else if (t == tag("CFF ")) cffTable_ = s;
        }
        if (cffTable_.n) { if (!openCff(cffTable_)) return false; }
        else if (!glyf_.n || !loca_.n || !head_.n) return false;
        else { glyphs_ = maxp_.n >= 6 ? (int)maxp_.u2(4) : 0; u32 room = loca_.n / (head_.s2(50) ? 4 : 2); if (glyphs_ <= 0 || (u32)glyphs_ >= room) glyphs_ = (int)room - 1; }
        if (head_.n >= 20 && head_.u2(18)) upem_ = (int)head_.u2(18);
        pickCmap();
        return glyphs_ > 0;
    }

    bool isCff() const { return cff_.n != 0; }
    bool isCid() const { return cid_; }
    bool hasCmap() const { return sub_.n != 0; }
    bool symbolic() const { return symbol_; }
    int  glyphs() const { return glyphs_; }
    int  unitsPerEm() const { return upem_; }
    int  ascent() const { return hhea_.n >= 8 ? hhea_.s2(4) : upem_ * 4 / 5; }
    int  descent() const { return hhea_.n >= 8 ? -hhea_.s2(6) : upem_ / 5; }
    int  weight() const { return os2_.n >= 6 ? (int)os2_.u2(4) : 400; }
    bool italic() const { return os2_.n >= 64 ? os2_.u2(62) & 1 : head_.n >= 46 && (head_.u2(44) & 2); }
    bool mono() const { return post_.n >= 16 && post_.u4(12); }

    int advance(int g) const {
        if (hmtx_.n && hhea_.n >= 36) {
            u32 k = hhea_.u2(34);
            if (!k) return 0;
            return (int)hmtx_.u2(4 * ((u32)g < k ? (u32)g : k - 1));
        }
        return upem_ / 2;
    }

    // Номер буквы по юникоду, 0 - такой нет.
    int glyphFor(u32 cp) const {
        int g = lookup(sub_, cp);
        if (!g && symbol_ && cp < 256) g = lookup(sub_, 0xF000 + cp);
        return g;
    }
    // Таблица старого Mac: ею пользуются PDF с "символьными" шрифтами.
    int glyphForMac(int code) const { return mac_.n ? lookup(mac_, (u32)code) : 0; }
    // CFF: номер буквы по CID или по коду встроенной кодировки.
    int glyphForCid(int cid) const {
        if (!cff_.n) return cid;
        if (!cid_) return cid;
        for (int g = 0; g < glyphs_; ++g) if (charsetOf(g) == cid) return g;
        return 0;
    }
    int glyphForCode(int code) const { return code >= 0 && code < 256 ? enc_[code] : 0; }
    // Имя буквы для CFF без CID. 0, если имени нет.
    int glyphForName(const char* s, int n) const {
        if (!cff_.n || cid_ || !std_) return 0;
        for (int g = 1; g < glyphs_; ++g) {
            int sid = charsetOf(g); Bytes nm;
            if (sid >= STD_STRINGS) nm = item(strings_, (u32)(sid - STD_STRINGS));
            else { const char* q = std_(sid); u32 l = q ? (u32)strlen(q) : 0; nm = { (const u8*)q, l }; }
            if (nm.p && (int)nm.n == n && !memcmp(nm.p, s, (u64)n)) return g;
        }
        return 0;
    }
    // Названия первых 391 букв CFF даёт хозяин: таблица нужна только тем, кто читает PDF.
    void setStdNames(const char* (*fn)(int)) { std_ = fn; }

    // Название из таблицы name: 1 семейство, 2 начертание, 4 полное.
    bool nameOf(int id, char* out, int cap) const {
        out[0] = 0;
        u32 count = name_.u2(2), store = name_.u2(4);
        for (int pass = 0; pass < 2 && !out[0]; ++pass)
            for (u32 i = 0; i < count && i < 512; ++i) {
                u32 r = 6 + 12 * i;
                if ((int)name_.u2(r + 6) != id) continue;
                bool win = name_.u2(r) == 3 || name_.u2(r) == 0;
                if (win != (pass == 0)) continue;
                Bytes s = name_.sub(store + name_.u2(r + 10), name_.u2(r + 8));
                int k = 0;
                if (win) for (u32 j = 0; j + 1 < s.n && k < cap - 4; j += 2) { u32 c = s.u2(j); if (c >= 32) k += doc::utf8Put(c, out + k); }
                else for (u32 j = 0; j < s.n && k < cap - 1; ++j) if (s.p[j] >= 32 && s.p[j] < 127) out[k++] = (char)s.p[j];
                out[k] = 0;
                if (win && name_.u2(r + 4) == 0x409) return k > 0;
            }
        return out[0] != 0;
    }

    bool outline(int g, Outline& o) const {
        o.clear();
        if (g < 0 || g >= glyphs_) return false;
        if (cff_.n) return cffOutline(g, o);
        float id[6] = { 1, 0, 0, 1, 0, 0 };
        int budget = 64;
        return ttOutline(g, o, id, 0, budget);
    }

private:
    static constexpr int STD_STRINGS = 391, MAX_POINTS = 8192;
    Bytes f_, head_, maxp_, hhea_, hmtx_, loca_, glyf_, cmap_, os2_, name_, post_, cffTable_, sub_, mac_;
    Bytes cff_, gsubr_, strings_, chars_, lsubr_, fdArray_, fdSelect_, charset_;
    bool symbol_ = false, cid_ = false;
    int glyphs_ = 0, upem_ = 1000;
    u16 enc_[256] = {};
    const char* (*std_)(int) = nullptr;

    static constexpr u32 tag(const char (&s)[5]) { return (u32)(u8)s[0] << 24 | (u32)(u8)s[1] << 16 | (u32)(u8)s[2] << 8 | (u8)s[3]; }

    // ---- cmap ----
    void pickCmap() {
        int best = -1;
        u32 n = cmap_.u2(2);
        for (u32 i = 0; i < n && i < 64; ++i) {
            u32 r = 4 + 8 * i, pl = cmap_.u2(r), en = cmap_.u2(r + 2);
            Bytes s = cmap_.from(cmap_.u4(r + 4));
            if (!s.n) continue;
            int score = pl == 3 && en == 10 ? 5 : pl == 0 && en >= 3 && en != 5 ? 4 : pl == 3 && en == 1 ? 4 : pl == 0 && en != 5 ? 3 : pl == 3 && en == 0 ? 2 : -1;
            if (score > best) { best = score; sub_ = s; symbol_ = score == 2; }
            if (pl == 1 && en == 0) mac_ = s;
        }
    }
    int lookup(const Bytes& s, u32 c) const {
        if (!s.n) return 0;
        u32 fmt = s.u2(0), g = 0;
        if (fmt == 0) g = c < 256 ? s.b(6 + c) : 0;
        else if (fmt == 6) { u32 a = s.u2(6), k = s.u2(8); g = c >= a && c - a < k ? s.u2(10 + 2 * (c - a)) : 0; }
        else if (fmt == 4 && c < 0x10000) {
            u32 n = s.u2(6) / 2, lo = 0, hi = n;
            while (lo < hi) { u32 m = (lo + hi) / 2; if (s.u2(14 + 2 * m) < c) lo = m + 1; else hi = m; }
            if (lo < n) {
                u32 st = s.u2(16 + 2 * n + 2 * lo), dl = s.u2(16 + 4 * n + 2 * lo), at = 16 + 6 * n + 2 * lo, ro = s.u2(at);
                if (c >= st) { if (!ro) g = (c + dl) & 0xFFFF; else { g = s.u2(at + ro + 2 * (c - st)); if (g) g = (g + dl) & 0xFFFF; } }
            }
        } else if (fmt == 12) {
            u32 lo = 0, hi = s.u4(12);
            if (hi > s.n / 12) hi = s.n / 12;
            while (lo < hi) {
                u32 m = (lo + hi) / 2, r = 16 + 12 * m;
                if (c < s.u4(r)) hi = m; else if (c > s.u4(r + 4)) lo = m + 1; else { g = s.u4(r + 8) + (c - s.u4(r)); break; }
            }
        }
        return g < (u32)glyphs_ ? (int)g : 0;
    }

    // ---- TrueType ----
    Bytes glyphData(int g) const {
        bool wide = head_.s2(50) != 0;
        u32 a = wide ? loca_.u4(4 * (u32)g) : loca_.u2(2 * (u32)g) * 2, b = wide ? loca_.u4(4 * (u32)g + 4) : loca_.u2(2 * (u32)g + 2) * 2;
        return b > a ? glyf_.sub(a, b - a) : Bytes{};
    }
    bool ttOutline(int g, Outline& o, const float* m, int depth, int& budget) const {
        if (g < 0 || g >= glyphs_ || depth > 6 || --budget < 0) return false;
        Bytes d = glyphData(g);
        if (d.n < 10) return true;                          // пробел: контура нет
        int nc = d.s2(0);
        if (nc < 0) return ttComposite(d, o, m, depth, budget);
        u32 at = 10 + 2 * (u32)nc;
        int np = nc ? (int)d.u2(at - 2) + 1 : 0;
        if (np <= 0 || np > MAX_POINTS || at > d.n) return true;
        at += 2 + d.u2(at);
        struct Pt { float x, y; bool on; };
        doc::Vec<Pt> pt; doc::Vec<u8> fl;
        if (!pt.resize((u64)np) || !fl.resize((u64)np)) return false;
        for (int i = 0; i < np;) {
            if (at >= d.n) return false;
            u8 v = d.b(at++); int rep = v & 8 ? d.b(at++) : 0;
            for (; rep >= 0 && i < np; --rep) fl[(u64)i++] = v;
        }
        for (int axis = 0; axis < 2; ++axis) {
            int v = 0; u8 sh = axis ? 4 : 2, same = axis ? 32 : 16;
            for (int i = 0; i < np; ++i) {
                u8 q = fl[(u64)i];
                if (q & sh) { int k = d.b(at++); v += q & same ? k : -k; }
                else if (!(q & same)) { v += d.s2(at); at += 2; }
                (axis ? pt[(u64)i].y : pt[(u64)i].x) = (float)v;
                pt[(u64)i].on = q & 1;
            }
        }
        for (int i = 0; i < np; ++i) { Pt& q = pt[(u64)i]; float x = q.x * m[0] + q.y * m[2] + m[4]; q.y = q.x * m[1] + q.y * m[3] + m[5]; q.x = x; }
        int start = 0;
        for (int c = 0; c < nc; ++c) {
            int end = (int)d.u2(10 + 2 * (u32)c);
            if (end >= np || end < start) break;
            int n = end - start + 1;
            auto P = [&](int i) -> Pt& { return pt[(u64)(start + i % n)]; };
            int s = 0; while (s < n && !P(s).on) ++s;
            Pt first; int from;
            if (s < n) { first = P(s); from = s + 1; }
            else { first = { (P(0).x + P(n - 1).x) / 2, (P(0).y + P(n - 1).y) / 2, true }; from = 0; }
            o.move(first.x, first.y);
            int left = s < n ? n - 1 : n;
            for (int k = 0; k < left; ++k) {
                Pt a = P(from + k);
                if (a.on) { o.line(a.x, a.y); continue; }
                Pt e = k + 1 < left ? P(from + k + 1) : first;
                if (e.on) { o.quad(a.x, a.y, e.x, e.y); ++k; }
                else o.quad(a.x, a.y, (a.x + e.x) / 2, (a.y + e.y) / 2);
            }
            o.line(first.x, first.y);
            start = end + 1;
        }
        return true;
    }
    bool ttComposite(const Bytes& d, Outline& o, const float* m, int depth, int& budget) const {
        u32 at = 10;
        for (int part = 0; part < 64; ++part) {
            u32 fl = d.u2(at); int g = (int)d.u2(at + 2); at += 4;
            float t[6] = { 1, 0, 0, 1, 0, 0 };
            if (fl & 1) { if (fl & 2) { t[4] = (float)d.s2(at); t[5] = (float)d.s2(at + 2); } at += 4; }
            else { if (fl & 2) { t[4] = (float)(i8)d.b(at); t[5] = (float)(i8)d.b(at + 1); } at += 2; }
            auto f2 = [&]() { float v = (float)d.s2(at) / 16384.0f; at += 2; return v; };
            if (fl & 8) t[0] = t[3] = f2();
            else if (fl & 64) { t[0] = f2(); t[3] = f2(); }
            else if (fl & 128) { t[0] = f2(); t[1] = f2(); t[2] = f2(); t[3] = f2(); }
            float r[6] = { t[0] * m[0] + t[1] * m[2], t[0] * m[1] + t[1] * m[3], t[2] * m[0] + t[3] * m[2], t[2] * m[1] + t[3] * m[3],
                           t[4] * m[0] + t[5] * m[2] + m[4], t[4] * m[1] + t[5] * m[3] + m[5] };
            if (!ttOutline(g, o, r, depth + 1, budget)) return false;
            if (!(fl & 32) || at >= d.n) return true;
        }
        return true;
    }

    // ---- CFF ----
    struct Dict { double v[48]; int n = 0; };
    // Список INDEX целиком: сколько байт занял, начиная с o.
    static u32 indexSize(const Bytes& s, u32 o) {
        u32 n = s.u2(o), z = s.b(o + 2);
        if (!n) return 2;
        if (z < 1 || z > 4) return 0;
        u32 last = offAt(s, o + 3, z, n);
        u64 all = 3ull + (u64)(n + 1) * z + last - 1;
        return last && all <= s.n ? (u32)all : 0;
    }
    static u32 offAt(const Bytes& s, u32 o, u32 z, u32 i) { u32 v = 0; for (u32 k = 0; k < z; ++k) v = v << 8 | s.b(o + i * z + k); return v; }
    static Bytes item(const Bytes& ix, u32 i) {
        u32 n = ix.u2(0), z = ix.b(2);
        if (i >= n || z < 1 || z > 4) return {};
        u32 a = offAt(ix, 3, z, i), b = offAt(ix, 3, z, i + 1), base = 2 + (n + 1) * z;
        return a && b >= a ? ix.sub(base + a, b - a) : Bytes{};
    }
    // Значения одного ключа словаря. Ключи из двух байт: 1200 + второй.
    static bool dictGet(const Bytes& d, int key, Dict& out) {
        out.n = 0;
        Dict cur;
        for (u32 i = 0; i < d.n;) {
            int b = d.b(i++);
            if (b <= 21) {
                int k = b == 12 ? 1200 + d.b(i++) : b;
                if (k == key) { out = cur; return true; }
                cur.n = 0; continue;
            }
            double v = 0;
            if (b == 28) { v = d.s2(i); i += 2; }
            else if (b == 29) { v = (int)d.u4(i); i += 4; }
            else if (b == 30) v = realAt(d, i);
            else if (b >= 32 && b <= 246) v = b - 139;
            else if (b >= 247 && b <= 250) v = (b - 247) * 256 + d.b(i++) + 108;
            else if (b >= 251 && b <= 254) v = -(b - 251) * 256 - d.b(i++) - 108;
            if (cur.n < 48) cur.v[cur.n++] = v;
        }
        return false;
    }
    static double realAt(const Bytes& d, u32& i) {
        double v = 0, frac = 0; int e = 0, es = 0; bool neg = false;
        while (i < d.n) {
            u8 b = d.b(i++);
            for (int h = 0; h < 2; ++h) {
                int q = h ? b & 15 : b >> 4;
                if (q == 15) {
                    int k = es * e; if (k > 60) k = 60; if (k < -60) k = -60;
                    for (; k > 0; --k) v *= 10;
                    for (; k < 0; ++k) v /= 10;
                    return neg ? -v : v;
                }
                if (q <= 9) { if (es) { if (e < 1000) e = e * 10 + q; } else if (frac > 0) { v += q * frac; frac /= 10; } else v = v * 10 + q; }
                else if (q == 10) frac = 0.1;
                else if (q == 11) es = 1;
                else if (q == 12) es = -1;
                else if (q == 14) neg = true;
            }
        }
        return neg ? -v : v;
    }
    static Bytes subrsOf(const Bytes& cff, const Bytes& dict) {
        Dict p, s;
        if (!dictGet(dict, 18, p) || p.n < 2 || p.v[0] < 0 || p.v[1] < 0) return {};
        u32 len = (u32)p.v[0], off = (u32)p.v[1];
        if (!dictGet(cff.sub(off, len), 19, s) || !s.n || s.v[0] <= 0) return {};
        return cff.from(off + (u32)s.v[0]);
    }
    bool openCff(const Bytes& c) {
        cff_ = c;
        u32 o = c.b(2), z = indexSize(c, o);
        if (!z) return false;
        o += z; Bytes tops = c.from(o); z = indexSize(c, o);
        if (!z) return false;
        o += z; strings_ = c.from(o); z = indexSize(c, o);
        if (!z) return false;
        gsubr_ = c.from(o + z);
        Bytes top = item(tops, 0); Dict d;
        if (!top.n || !dictGet(top, 17, d) || !d.n || d.v[0] <= 0) return false;
        chars_ = c.from((u32)d.v[0]);
        glyphs_ = (int)chars_.u2(0);
        if (dictGet(top, 1207, d) && d.n == 6 && d.v[0] > 0.00001) upem_ = (int)(1.0 / d.v[0] + 0.5);
        cid_ = dictGet(top, 1230, d);
        if (dictGet(top, 15, d) && d.n && d.v[0] > 2) charset_ = c.from((u32)d.v[0]);
        if (cid_) {
            if (dictGet(top, 1236, d) && d.n) fdArray_ = c.from((u32)d.v[0]);
            if (dictGet(top, 1237, d) && d.n) fdSelect_ = c.from((u32)d.v[0]);
        } else {
            lsubr_ = subrsOf(c, top);
            if (dictGet(top, 16, d) && d.n && d.v[0] > 1) readEncoding(c.from((u32)d.v[0]));
        }
        return glyphs_ > 0;
    }
    void readEncoding(const Bytes& e) {
        int fmt = e.b(0) & 127, n = e.b(1), g = 1;
        if (fmt == 0) for (int i = 0; i < n; ++i, ++g) enc_[e.b(2 + (u32)i)] = (u16)g;
        else if (fmt == 1) for (int i = 0; i < n; ++i) { int c = e.b(2 + 2 * (u32)i), k = e.b(3 + 2 * (u32)i); for (; k >= 0 && c < 256; --k, ++c, ++g) enc_[c] = (u16)g; }
    }
    int charsetOf(int g) const {
        if (!charset_.n) return g;                          // стандартный набор: номера идут подряд
        if (g <= 0) return 0;
        int fmt = charset_.b(0);
        if (fmt == 0) return (int)charset_.u2(1 + 2 * (u32)(g - 1));
        int at = 1; u32 o = 1;
        while (o < charset_.n) {
            int first = (int)charset_.u2(o), left = fmt == 1 ? charset_.b(o + 2) : (int)charset_.u2(o + 2);
            if (g <= at + left) return first + g - at;
            at += left + 1; o += fmt == 1 ? 3 : 4;
        }
        return 0;
    }
    int fdOf(int g) const {
        if (!fdSelect_.n) return 0;
        if (fdSelect_.b(0) == 0) return fdSelect_.b(1 + (u32)g);
        u32 n = fdSelect_.u2(1);
        for (u32 i = 0; i < n; ++i) if (g < (int)fdSelect_.u2(3 + 3 * (i + 1))) return fdSelect_.b(5 + 3 * i);
        return 0;
    }

    struct T2 { Outline* o; Bytes local; float st[48]; int n = 0, hints = 0, budget = 200000; float x = 0, y = 0, sx = 0, sy = 0; bool open = false, first = true; };
    static void t2Close(T2& t) { if (t.open) t.o->line(t.sx, t.sy); t.open = false; }
    static void t2Move(T2& t, float dx, float dy) { t2Close(t); t.x += dx; t.y += dy; t.sx = t.x; t.sy = t.y; t.o->move(t.x, t.y); t.open = true; }
    static void t2Line(T2& t, float dx, float dy) { t.x += dx; t.y += dy; t.o->line(t.x, t.y); }
    static void t2Curve(T2& t, float a, float b, float c, float d, float e, float f) {
        float x1 = t.x + a, y1 = t.y + b, x2 = x1 + c, y2 = y1 + d;
        t.x = x2 + e; t.y = y2 + f;
        t.o->cubic(x1, y1, x2, y2, t.x, t.y);
    }
    bool cffOutline(int g, Outline& o) const {
        T2 t; t.o = &o;
        t.local = cid_ ? subrsOf(cff_, item(fdArray_, (u32)fdOf(g))) : lsubr_;
        bool ok = t2Run(t, item(chars_, (u32)g), 0) >= 0;
        t2Close(t);
        return ok;
    }
    static int bias(const Bytes& ix) { u32 n = ix.u2(0); return n < 1240 ? 107 : n < 33900 ? 1131 : 32768; }
    // 1 - endchar, 0 - конец подпрограммы, -1 - ошибка.
    int t2Run(T2& t, Bytes c, int depth) const {
        if (depth > 10) return -1;
        float* s = t.st;
        for (u32 i = 0; i < c.n;) {
            if (--t.budget < 0) return -1;
            int b = c.b(i++);
            if (b == 28 || b >= 32) {
                float v;
                if (b == 28) { v = (float)c.s2(i); i += 2; }
                else if (b <= 246) v = (float)(b - 139);
                else if (b <= 250) v = (float)((b - 247) * 256 + c.b(i++) + 108);
                else if (b <= 254) v = (float)(-(b - 251) * 256 - c.b(i++) - 108);
                else { v = (float)(int)c.u4(i) / 65536.0f; i += 4; }
                if (t.n >= 48) return -1;
                s[t.n++] = v;
                continue;
            }
            // Перед первой командой может лежать ширина: лишнее число снизу.
            auto width = [&](bool extra) { if (t.first && extra) { for (int k = 1; k < t.n; ++k) s[k - 1] = s[k]; --t.n; } t.first = false; };
            int n = t.n;
            switch (b) {
                case 1: case 3: case 18: case 23: width(n & 1); t.hints += t.n / 2; t.n = 0; break;
                case 19: case 20: width(n & 1); t.hints += t.n / 2; t.n = 0; i += (u32)(t.hints + 7) / 8; break;
                case 21: width(n > 2); if (t.n >= 2) t2Move(t, s[0], s[1]); t.n = 0; break;
                case 22: width(n > 1); if (t.n >= 1) t2Move(t, s[0], 0); t.n = 0; break;
                case 4:  width(n > 1); if (t.n >= 1) t2Move(t, 0, s[0]); t.n = 0; break;
                case 5: for (int k = 0; k + 1 < n; k += 2) t2Line(t, s[k], s[k + 1]); t.n = 0; break;
                case 6: case 7: { bool h = b == 6; for (int k = 0; k < n; ++k, h = !h) t2Line(t, h ? s[k] : 0, h ? 0 : s[k]); t.n = 0; break; }
                case 8: for (int k = 0; k + 5 < n; k += 6) t2Curve(t, s[k], s[k + 1], s[k + 2], s[k + 3], s[k + 4], s[k + 5]); t.n = 0; break;
                case 24: { int k = 0; for (; k + 7 < n; k += 6) t2Curve(t, s[k], s[k + 1], s[k + 2], s[k + 3], s[k + 4], s[k + 5]); if (k + 1 < n) t2Line(t, s[k], s[k + 1]); t.n = 0; break; }
                case 25: { int k = 0; for (; k + 7 < n; k += 2) t2Line(t, s[k], s[k + 1]); if (k + 5 < n) t2Curve(t, s[k], s[k + 1], s[k + 2], s[k + 3], s[k + 4], s[k + 5]); t.n = 0; break; }
                case 26: { int k = n & 1; float d = k ? s[0] : 0; for (; k + 3 < n; k += 4) { t2Curve(t, d, s[k], s[k + 1], s[k + 2], 0, s[k + 3]); d = 0; } t.n = 0; break; }
                case 27: { int k = n & 1; float d = k ? s[0] : 0; for (; k + 3 < n; k += 4) { t2Curve(t, s[k], d, s[k + 1], s[k + 2], s[k + 3], 0); d = 0; } t.n = 0; break; }
                case 30: case 31: {
                    bool h = b == 31;
                    for (int k = 0; k + 3 < n; k += 4, h = !h) {
                        float last = n - k == 5 ? s[k + 4] : 0;
                        if (h) t2Curve(t, s[k], 0, s[k + 1], s[k + 2], last, s[k + 3]);
                        else t2Curve(t, 0, s[k], s[k + 1], s[k + 2], s[k + 3], last);
                    }
                    t.n = 0; break;
                }
                case 10: case 29: {
                    if (t.n < 1) return -1;
                    const Bytes& ix = b == 10 ? t.local : gsubr_;
                    int k = (int)s[--t.n] + bias(ix);
                    if (k < 0 || !ix.n) return -1;
                    int r = t2Run(t, item(ix, (u32)k), depth + 1);
                    if (r) return r;
                    break;
                }
                case 11: return 0;
                case 14: width(n == 1 || n == 5); return 1;
                case 12: {
                    int e = c.b(i++);
                    if (e == 35 && n >= 12) { t2Curve(t, s[0], s[1], s[2], s[3], s[4], s[5]); t2Curve(t, s[6], s[7], s[8], s[9], s[10], s[11]); }
                    else if (e == 34 && n >= 7) { t2Curve(t, s[0], 0, s[1], s[2], s[3], 0); t2Curve(t, s[4], 0, s[5], -s[2], s[6], 0); }
                    else if (e == 36 && n >= 9) { t2Curve(t, s[0], s[1], s[2], s[3], s[4], 0); t2Curve(t, s[5], 0, s[6], s[7], s[8], -(s[1] + s[3] + s[7])); }
                    else if (e == 37 && n >= 11) {
                        float dx = s[0] + s[2] + s[4] + s[6] + s[8], dy = s[1] + s[3] + s[5] + s[7] + s[9];
                        bool h = (dx < 0 ? -dx : dx) > (dy < 0 ? -dy : dy);
                        t2Curve(t, s[0], s[1], s[2], s[3], s[4], s[5]);
                        t2Curve(t, s[6], s[7], s[8], s[9], h ? s[10] : -dx, h ? -dy : s[10]);
                    }
                    t.n = 0; break;
                }
                default: t.n = 0; break;
            }
        }
        return 0;
    }
};

// Маска буквы: покрытие 0..255, x и y - где её левый верхний угол относительно начала координат.
struct Mask { int x = 0, y = 0, w = 0, h = 0; doc::Vec<u8> px; };

// Закраска контура с точным сглаживанием. m: x' = x*m0 + y*m2 + m4, y' = x*m1 + y*m3 + m5,
// на выходе ось y вниз. limit - предел стороны, больше не рисуем. win {x0, y0, x1, y1} - рисовать
// только этот кусок. evenOdd - правило чётности вместо сплошной заливки.
class Raster {
public:
    bool draw(const Outline& o, const float m[6], Mask& out, int limit = 4096, const int* win = nullptr, bool evenOdd = false) {
        out.w = out.h = 0;
        u64 n = o.seg.size();
        if (!n) return true;
        float lx = 1e9f, ly = 1e9f, hx = -1e9f, hy = -1e9f;
        auto grow = [&](float x, float y) {
            float X = x * m[0] + y * m[2] + m[4], Y = x * m[1] + y * m[3] + m[5];
            if (X < lx) lx = X;
            if (X > hx) hx = X;
            if (Y < ly) ly = Y;
            if (Y > hy) hy = Y;
        };
        for (u64 i = 0; i < n; ++i) { const Outline::Seg& s = o.seg[i]; grow(s.x, s.y); if (s.kind >= Outline::QUAD) grow(s.ax, s.ay); if (s.kind == Outline::CUBIC) grow(s.bx, s.by); }
        if (!(lx > -1e6f && ly > -1e6f && hx < 1e6f && hy < 1e6f)) return false;
        int x0 = down(lx), y0 = down(ly), x1 = down(hx) + 1, y1 = down(hy) + 1;
        if (win) {
            if (x0 < win[0]) x0 = win[0];
            if (y0 < win[1]) y0 = win[1];
            if (x1 > win[2]) x1 = win[2];
            if (y1 > win[3]) y1 = win[3];
            if (x1 <= x0 || y1 <= y0) return true;
        }
        w_ = x1 - x0; h_ = y1 - y0;
        if (w_ > limit || h_ > limit) return false;
        u64 cells = (u64)(w_ + 2) * (u64)h_;
        a_.clear();
        if (!a_.resize(cells) || !out.px.resize((u64)w_ * (u64)h_)) return false;
        float px = 0, py = 0;
        for (u64 i = 0; i < n; ++i) {
            const Outline::Seg& s = o.seg[i];
            auto X = [&](float x, float y) { return x * m[0] + y * m[2] + m[4] - (float)x0; };
            auto Y = [&](float x, float y) { return x * m[1] + y * m[3] + m[5] - (float)y0; };
            float ex = X(s.x, s.y), ey = Y(s.x, s.y);
            if (s.kind == Outline::LINE) line(px, py, ex, ey);
            else if (s.kind != Outline::MOVE) {
                bool cu = s.kind == Outline::CUBIC;
                float ax = X(s.ax, s.ay), ay = Y(s.ax, s.ay), bx = cu ? X(s.bx, s.by) : ax, by = cu ? Y(s.bx, s.by) : ay;
                float span = mag(ax - px) + mag(ay - py) + mag(bx - ax) + mag(by - ay) + mag(ex - bx) + mag(ey - by);
                int k = 2 + (int)(span / 6); if (k > 64) k = 64;
                float qx = px, qy = py;
                for (int j = 1; j <= k; ++j) {
                    float t = (float)j / (float)k, u = 1 - t, nx, ny;
                    if (cu) { float c0 = u * u * u, c1 = 3 * u * u * t, c2 = 3 * u * t * t, c3 = t * t * t; nx = c0 * px + c1 * ax + c2 * bx + c3 * ex; ny = c0 * py + c1 * ay + c2 * by + c3 * ey; }
                    else { nx = u * u * px + 2 * u * t * ax + t * t * ex; ny = u * u * py + 2 * u * t * ay + t * t * ey; }
                    line(qx, qy, nx, ny); qx = nx; qy = ny;
                }
            }
            px = ex; py = ey;
        }
        for (int y = 0; y < h_; ++y) {
            float sum = 0;
            for (int x = 0; x < w_; ++x) {
                sum += a_[(u64)y * (u64)(w_ + 2) + (u64)x];
                float t = mag(sum);
                if (evenOdd) { t -= (float)((int)t / 2 * 2); if (t > 1) t = 2 - t; }
                float v = t * 255 + 0.5f;
                out.px[(u64)y * (u64)w_ + (u64)x] = v > 255 ? 255 : (u8)v;
            }
        }
        out.x = x0; out.y = y0; out.w = w_; out.h = h_;
        return true;
    }

private:
    doc::Vec<float> a_;
    int w_ = 0, h_ = 0;
    static float mag(float v) { return v < 0 ? -v : v; }
    static int down(float v) { int i = (int)v; return (float)i > v ? i - 1 : i; }

    void line(float x0, float y0, float x1, float y1) {
        if (y0 == y1) return;
        float dir = 1;
        if (y0 > y1) { float t = x0; x0 = x1; x1 = t; t = y0; y0 = y1; y1 = t; dir = -1; }
        float slope = (x1 - x0) / (y1 - y0), x = x0;
        if (y0 < 0) { x -= slope * y0; y0 = 0; }
        for (int y = down(y0); y < h_ && (float)y < y1; ++y) {
            if (y < 0) continue;
            float top = y0 > (float)y ? y0 : (float)y, bot = y1 < (float)(y + 1) ? y1 : (float)(y + 1), dy = bot - top;
            float next = x + slope * dy, d = dy * dir, a = x < next ? x : next, b = x < next ? next : x;
            x = next;
            if (a < 0) a = 0;
            if (b < a) b = a;
            if (b > (float)w_) b = (float)w_;
            if (a > b) a = b;
            float* row = &a_[(u64)y * (u64)(w_ + 2)];
            int ia = down(a), ib = down(b);
            if (ia >= w_) ia = ib = w_;
            if (ib <= ia) { float mid = (a + b) / 2 - (float)ia; row[ia] += d * (1 - mid); row[ia + 1] += d * mid; continue; }
            // Отрезок пересекает несколько клеток: площадь копится по клеткам.
            float inv = 1 / (b - a);
            for (int c = ia; c <= ib; ++c) {
                float l = c == ia ? a : (float)c, r = c == ib ? b : (float)(c + 1);
                float part = (r - l) * inv, mid = (l + r) / 2 - (float)c;
                row[c] += d * part * (1 - mid); row[c + 1] += d * part * mid;
            }
        }
    }
};
}
