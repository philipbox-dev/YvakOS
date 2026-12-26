// ЫвакОС - простой SVG: path, rect, circle, ellipse, line, polyline, polygon, g.
#include "svg.hpp"
#include "dom.hpp"
#include "../lib/string.h"
#include "../lib/new.hpp"
#include "../mem/heap.hpp"

extern "C" double sin(double);
extern "C" double cos(double);
extern "C" double sqrt(double);
extern "C" double atan2(double, double);
extern "C" double fabs(double);

namespace yvak::web {
namespace {

struct Pt { float x, y; };

struct Mat {
    float a = 1, b = 0, c = 0, d = 1, e = 0, f = 0;
    Pt map(float x, float y) const { return { a * x + c * y + e, b * x + d * y + f }; }
    Mat mul(const Mat& m) const {
        Mat r;
        r.a = a * m.a + c * m.b; r.b = b * m.a + d * m.b;
        r.c = a * m.c + c * m.d; r.d = b * m.c + d * m.d;
        r.e = a * m.e + c * m.f + e; r.f = b * m.e + d * m.f + f;
        return r;
    }
    float scale() const { float s = a * d - b * c; return (float)sqrt(s < 0 ? -s : s); }
};

struct Paint {
    u32 fill = 0xFF000000;
    u32 stroke = 0;
    float sw = 1;
    bool evenOdd = false;
    bool roundJoin = false;
    float opacity = 1, fillOp = 1, strokeOp = 1;
    Mat m;
};

constexpr int MAXPTS = 40000;
constexpr int MAXCONT = 4000;

struct Shape {
    Pt* pts;
    int np = 0;
    int start[MAXCONT];
    bool closed[MAXCONT];
    int nc = 0;

    void begin() { if (nc < MAXCONT) { start[nc] = np; closed[nc] = false; ++nc; } }
    void add(Pt p) {
        if (!nc) begin();
        if (np < MAXPTS) pts[np++] = p;
    }
    void close() { if (nc) closed[nc - 1] = true; }
    int count(int i) const { return (i + 1 < nc ? start[i + 1] : np) - start[i]; }
};

struct Edge { float x0, y0, x1, y1; int dir; };

struct Raster {
    ui::Surface* out;
    Edge* edges;
    int ne = 0, cap = 0;
    float* acc;
    struct X { float x; int d; } xs[1024];

    void edge(Pt a, Pt b) {
        if (a.y == b.y || ne >= cap) return;
        Edge& e = edges[ne++];
        if (a.y < b.y) { e = { a.x, a.y, b.x, b.y, 1 }; }
        else { e = { b.x, b.y, a.x, a.y, -1 }; }
    }

    void poly(const Pt* p, int n, bool forceCcw) {
        if (n < 3) return;
        bool rev = false;
        if (forceCcw) {
            float area = 0;
            for (int i = 0; i < n; ++i) { const Pt& u = p[i]; const Pt& v = p[(i + 1) % n]; area += u.x * v.y - v.x * u.y; }
            rev = area < 0;
        }
        for (int i = 0; i < n; ++i) {
            Pt u = p[i], v = p[(i + 1) % n];
            if (rev) edge(v, u); else edge(u, v);
        }
    }

    void fill(u32 color, bool evenOdd) {
        if (!ne || !(color >> 24)) { ne = 0; return; }
        float miny = 1e9f, maxy = -1e9f;
        for (int i = 0; i < ne; ++i) { if (edges[i].y0 < miny) miny = edges[i].y0; if (edges[i].y1 > maxy) maxy = edges[i].y1; }
        int y0 = (int)miny; if (y0 < 0) y0 = 0;
        int y1 = (int)maxy + 1; if (y1 > out->h) y1 = out->h;
        const int SUB = 5;
        int W = out->w;
        for (int y = y0; y < y1; ++y) {
            for (int i = 0; i < W; ++i) acc[i] = 0;
            bool any = false;
            for (int s = 0; s < SUB; ++s) {
                float sy = y + (s + 0.5f) / SUB;
                int nx = 0;
                for (int i = 0; i < ne && nx < 1024; ++i) {
                    const Edge& e = edges[i];
                    if (sy < e.y0 || sy >= e.y1) continue;
                    xs[nx++] = { e.x0 + (sy - e.y0) * (e.x1 - e.x0) / (e.y1 - e.y0), e.dir };
                }
                if (nx < 2) continue;
                for (int i = 1; i < nx; ++i) { X t = xs[i]; int j = i - 1; while (j >= 0 && xs[j].x > t.x) { xs[j + 1] = xs[j]; --j; } xs[j + 1] = t; }
                int wind = 0;
                for (int i = 0; i + 1 < nx; ++i) {
                    wind += xs[i].d;
                    bool in = evenOdd ? ((i + 1) & 1) : wind != 0;
                    if (!in) continue;
                    float xa = xs[i].x, xb = xs[i + 1].x;
                    if (xa < 0) xa = 0;
                    if (xb > W) xb = (float)W;
                    if (xb <= xa) continue;
                    any = true;
                    int ia = (int)xa, ib = (int)xb;
                    if (ia == ib) { acc[ia] += (xb - xa) / SUB; continue; }
                    acc[ia] += (ia + 1 - xa) / SUB;
                    for (int k = ia + 1; k < ib; ++k) acc[k] += 1.0f / SUB;
                    if (ib < W) acc[ib] += (xb - ib) / SUB;
                }
            }
            if (!any) continue;
            u32* row = out->row(y);
            for (int i = 0; i < W; ++i) {
                float a = acc[i];
                if (a <= 0.002f) continue;
                if (a > 1) a = 1;
                u32 ca = (u32)((color >> 24) * a + 0.5f);
                row[i] = ui::over(row[i], ui::premul((color & 0xFFFFFF) | (ca << 24)));
            }
        }
        ne = 0;
    }
};

bool isNameCh(char c) { return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '-' || c == '_' || c == ':'; }
bool isWs(char c) { return c == ' ' || c == '\t' || c == '\n' || c == '\r'; }

bool eqN(const char* a, int n, const char* lit) {
    int i = 0;
    for (; i < n && lit[i]; ++i) if (a[i] != lit[i]) return false;
    return i == n && !lit[i];
}

const char* num(const char* s, const char* e, float& out) {
    while (s < e && (isWs(*s) || *s == ',')) ++s;
    const char* st = s;
    double v = 0, sign = 1;
    if (s < e && (*s == '-' || *s == '+')) { if (*s == '-') sign = -1; ++s; }
    bool dig = false;
    while (s < e && *s >= '0' && *s <= '9') { v = v * 10 + (*s - '0'); ++s; dig = true; }
    if (s < e && *s == '.') {
        ++s;
        double f = 0.1;
        while (s < e && *s >= '0' && *s <= '9') { v += (*s - '0') * f; f *= 0.1; ++s; dig = true; }
    }
    if (!dig) { out = 0; return st; }
    if (s < e && (*s == 'e' || *s == 'E') && s + 1 < e && (s[1] == '-' || s[1] == '+' || (s[1] >= '0' && s[1] <= '9'))) {
        ++s;
        int es = 1, ev = 0;
        if (*s == '-' || *s == '+') { if (*s == '-') es = -1; ++s; }
        while (s < e && *s >= '0' && *s <= '9') { ev = ev * 10 + (*s - '0'); ++s; }
        while (ev-- > 0) v = es > 0 ? v * 10 : v / 10;
    }
    out = (float)(v * sign);
    return s;
}

struct Attrs {
    const char* n[48]; int nl[48];
    const char* v[48]; int vl[48];
    int cnt = 0;
    bool get(const char* name, const char*& val, int& len) const {
        for (int i = 0; i < cnt; ++i) if (eqN(n[i], nl[i], name)) { val = v[i]; len = vl[i]; return true; }
        return false;
    }
    float f(const char* name, float def) const {
        const char* v; int l;
        if (!get(name, v, l)) return def;
        float x; const char* e = num(v, v + l, x);
        return e == v ? def : x;
    }
};

struct Grad { char id[48]; u32 color; };

struct Ctx {
    Raster R;
    Shape S;
    u32 current;
    Grad grads[32];
    int ngrad = 0;
};

bool parseColorTo(Ctx& c, const char* v, int l, u32& out) {
    while (l && isWs(*v)) { ++v; --l; }
    while (l && isWs(v[l - 1])) --l;
    if (eqN(v, l, "none")) { out = 0; return true; }
    if (eqN(v, l, "currentColor") || eqN(v, l, "currentcolor")) { out = c.current; return true; }
    if (l > 5 && !strncmp(v, "url(", 4)) {
        const char* h = v + 4; while (*h == '#' || *h == '\'' || *h == '"') ++h;
        int hl = 0; while (h + hl < v + l && h[hl] != ')' && h[hl] != '\'' && h[hl] != '"') ++hl;
        for (int i = 0; i < c.ngrad; ++i) if (eqN(h, hl, c.grads[i].id)) { out = c.grads[i].color; return true; }
        out = 0xFF808080;
        return true;
    }
    return cssColor(v, l, out);
}

void applyProp(Ctx& c, Paint& p, const char* n, int nl, const char* v, int vl) {
    u32 col;
    if (eqN(n, nl, "fill")) { if (parseColorTo(c, v, vl, col)) p.fill = col; }
    else if (eqN(n, nl, "stroke")) { if (parseColorTo(c, v, vl, col)) p.stroke = col; }
    else if (eqN(n, nl, "color")) { if (parseColorTo(c, v, vl, col)) c.current = col; }
    else if (eqN(n, nl, "stroke-width")) { float x; if (num(v, v + vl, x) != v) p.sw = x; }
    else if (eqN(n, nl, "fill-rule")) p.evenOdd = vl >= 7 && !strncmp(v, "evenodd", 7);
    else if (eqN(n, nl, "stroke-linejoin") || eqN(n, nl, "stroke-linecap")) { if (vl >= 5 && !strncmp(v, "round", 5)) p.roundJoin = true; }
    else if (eqN(n, nl, "opacity")) { float x; if (num(v, v + vl, x) != v) p.opacity *= x; }
    else if (eqN(n, nl, "fill-opacity")) { float x; if (num(v, v + vl, x) != v) p.fillOp = x; }
    else if (eqN(n, nl, "stroke-opacity")) { float x; if (num(v, v + vl, x) != v) p.strokeOp = x; }
}

Mat parseTransform(const char* s, const char* e) {
    Mat m;
    while (s < e) {
        while (s < e && (isWs(*s) || *s == ',')) ++s;
        const char* nm = s;
        while (s < e && *s != '(') ++s;
        int nl = (int)(s - nm);
        while (nl && isWs(nm[nl - 1])) --nl;
        if (s >= e) break;
        ++s;
        float a[6] = {0, 0, 0, 0, 0, 0}; int na = 0;
        while (s < e && *s != ')' && na < 6) { const char* q = num(s, e, a[na]); if (q == s) break; s = q; ++na; while (s < e && (isWs(*s) || *s == ',')) ++s; }
        while (s < e && *s != ')') ++s;
        if (s < e) ++s;
        Mat t;
        if (eqN(nm, nl, "matrix") && na == 6) { t.a = a[0]; t.b = a[1]; t.c = a[2]; t.d = a[3]; t.e = a[4]; t.f = a[5]; }
        else if (eqN(nm, nl, "translate")) { t.e = a[0]; t.f = na > 1 ? a[1] : 0; }
        else if (eqN(nm, nl, "scale")) { t.a = a[0]; t.d = na > 1 ? a[1] : a[0]; }
        else if (eqN(nm, nl, "rotate")) {
            double r = a[0] * 3.14159265358979 / 180;
            Mat rot; rot.a = (float)cos(r); rot.b = (float)sin(r); rot.c = -rot.b; rot.d = rot.a;
            if (na >= 3) { Mat t1, t2; t1.e = a[1]; t1.f = a[2]; t2.e = -a[1]; t2.f = -a[2]; t = t1.mul(rot).mul(t2); }
            else t = rot;
        }
        else if (eqN(nm, nl, "skewX")) { t.c = (float)(sin(a[0] * 0.0174533) / cos(a[0] * 0.0174533)); }
        else if (eqN(nm, nl, "skewY")) { t.b = (float)(sin(a[0] * 0.0174533) / cos(a[0] * 0.0174533)); }
        m = m.mul(t);
    }
    return m;
}

void applyAttrs(Ctx& c, Paint& p, const Attrs& a) {
    for (int i = 0; i < a.cnt; ++i) applyProp(c, p, a.n[i], a.nl[i], a.v[i], a.vl[i]);
    const char* st; int sl;
    if (a.get("style", st, sl)) {
        const char* s = st; const char* e = st + sl;
        while (s < e) {
            while (s < e && (isWs(*s) || *s == ';')) ++s;
            const char* n = s; while (s < e && *s != ':' && *s != ';') ++s;
            int nl = (int)(s - n); while (nl && isWs(n[nl - 1])) --nl;
            if (s >= e || *s != ':') continue;
            ++s;
            while (s < e && isWs(*s)) ++s;
            const char* v = s; while (s < e && *s != ';') ++s;
            applyProp(c, p, n, nl, v, (int)(s - v));
        }
    }
    const char* tv; int tl;
    if (a.get("transform", tv, tl)) p.m = p.m.mul(parseTransform(tv, tv + tl));
}

// Кривые и дуги в ломаные.
void cubic(Ctx& c, const Mat& m, Pt p0, Pt p1, Pt p2, Pt p3) {
    Pt a = m.map(p0.x, p0.y), d = m.map(p3.x, p3.y), b = m.map(p1.x, p1.y), cc = m.map(p2.x, p2.y);
    float len = (float)(fabs(b.x - a.x) + fabs(b.y - a.y) + fabs(cc.x - b.x) + fabs(cc.y - b.y) + fabs(d.x - cc.x) + fabs(d.y - cc.y));
    int n = (int)(len / 3); if (n < 3) n = 3; if (n > 64) n = 64;
    for (int i = 1; i <= n; ++i) {
        float t = (float)i / n, u = 1 - t;
        float x = u * u * u * p0.x + 3 * u * u * t * p1.x + 3 * u * t * t * p2.x + t * t * t * p3.x;
        float y = u * u * u * p0.y + 3 * u * u * t * p1.y + 3 * u * t * t * p2.y + t * t * t * p3.y;
        c.S.add(m.map(x, y));
    }
}

void quad(Ctx& c, const Mat& m, Pt p0, Pt p1, Pt p2) {
    cubic(c, m, p0, { p0.x + 2.f / 3 * (p1.x - p0.x), p0.y + 2.f / 3 * (p1.y - p0.y) },
          { p2.x + 2.f / 3 * (p1.x - p2.x), p2.y + 2.f / 3 * (p1.y - p2.y) }, p2);
}

void arc(Ctx& c, const Mat& m, Pt p0, float rx, float ry, float rot, bool large, bool sweep, Pt p1) {
    if (rx == 0 || ry == 0) { c.S.add(m.map(p1.x, p1.y)); return; }
    if (rx < 0) rx = -rx;
    if (ry < 0) ry = -ry;
    double phi = rot * 3.14159265358979 / 180, cp = cos(phi), sp = sin(phi);
    double dx = (p0.x - p1.x) / 2.0, dy = (p0.y - p1.y) / 2.0;
    double x1 = cp * dx + sp * dy, y1 = -sp * dx + cp * dy;
    double lam = (x1 * x1) / ((double)rx * rx) + (y1 * y1) / ((double)ry * ry);
    if (lam > 1) { double s = sqrt(lam); rx = (float)(rx * s); ry = (float)(ry * s); }
    double num_ = (double)rx * rx * ry * ry - (double)rx * rx * y1 * y1 - (double)ry * ry * x1 * x1;
    double den = (double)rx * rx * y1 * y1 + (double)ry * ry * x1 * x1;
    double co = den > 0 && num_ > 0 ? sqrt(num_ / den) : 0;
    if (large == sweep) co = -co;
    double cx1 = co * rx * y1 / ry, cy1 = -co * ry * x1 / rx;
    double cx = cp * cx1 - sp * cy1 + (p0.x + p1.x) / 2.0, cy = sp * cx1 + cp * cy1 + (p0.y + p1.y) / 2.0;
    double a0 = atan2((y1 - cy1) / ry, (x1 - cx1) / rx);
    double a1 = atan2((-y1 - cy1) / ry, (-x1 - cx1) / rx);
    double da = a1 - a0;
    const double PI2 = 6.28318530717959;
    if (sweep && da < 0) da += PI2;
    else if (!sweep && da > 0) da -= PI2;
    float sc = m.scale();
    int n = (int)(fabs(da) * (rx > ry ? rx : ry) * sc / 3); if (n < 4) n = 4; if (n > 96) n = 96;
    for (int i = 1; i <= n; ++i) {
        double a = a0 + da * i / n;
        double x = cx + rx * cos(a) * cp - ry * sin(a) * sp;
        double y = cy + rx * cos(a) * sp + ry * sin(a) * cp;
        c.S.add(m.map((float)x, (float)y));
    }
}

void pathData(Ctx& c, const Mat& m, const char* s, const char* e) {
    Pt cur{0, 0}, startP{0, 0}, ctl{0, 0};
    char cmd = 0, prev = 0;
    while (s < e) {
        while (s < e && (isWs(*s) || *s == ',')) ++s;
        if (s >= e) break;
        char ch = *s;
        if ((ch >= 'a' && ch <= 'z') || (ch >= 'A' && ch <= 'Z')) { cmd = ch; ++s; }
        else if (!cmd) break;
        bool rel = cmd >= 'a';
        char C = (char)(rel ? cmd - 32 : cmd);
        float v[7];
        auto need = [&](int n) {
            for (int i = 0; i < n; ++i) {
                if (C == 'A' && (i == 3 || i == 4)) {
                    while (s < e && (isWs(*s) || *s == ',')) ++s;
                    if (s < e && (*s == '0' || *s == '1')) { v[i] = (float)(*s - '0'); ++s; continue; }
                    return false;
                }
                const char* q = num(s, e, v[i]);
                if (q == s) return false;
                s = q;
            }
            return true;
        };
        float ox = rel ? cur.x : 0, oy = rel ? cur.y : 0;
        switch (C) {
            case 'M':
                if (!need(2)) return;
                cur = { v[0] + ox, v[1] + oy }; startP = cur;
                c.S.begin(); c.S.add(m.map(cur.x, cur.y));
                cmd = rel ? 'l' : 'L';
                break;
            case 'L': if (!need(2)) return; cur = { v[0] + ox, v[1] + oy }; c.S.add(m.map(cur.x, cur.y)); break;
            case 'H': if (!need(1)) return; cur.x = v[0] + ox; c.S.add(m.map(cur.x, cur.y)); break;
            case 'V': if (!need(1)) return; cur.y = v[0] + (rel ? cur.y : 0); c.S.add(m.map(cur.x, cur.y)); break;
            case 'C': {
                if (!need(6)) return;
                Pt p1{ v[0] + ox, v[1] + oy }, p2{ v[2] + ox, v[3] + oy }, p3{ v[4] + ox, v[5] + oy };
                cubic(c, m, cur, p1, p2, p3); ctl = p2; cur = p3; break;
            }
            case 'S': {
                if (!need(4)) return;
                Pt p1 = (prev == 'C' || prev == 'S') ? Pt{ 2 * cur.x - ctl.x, 2 * cur.y - ctl.y } : cur;
                Pt p2{ v[0] + ox, v[1] + oy }, p3{ v[2] + ox, v[3] + oy };
                cubic(c, m, cur, p1, p2, p3); ctl = p2; cur = p3; break;
            }
            case 'Q': {
                if (!need(4)) return;
                Pt p1{ v[0] + ox, v[1] + oy }, p2{ v[2] + ox, v[3] + oy };
                quad(c, m, cur, p1, p2); ctl = p1; cur = p2; break;
            }
            case 'T': {
                if (!need(2)) return;
                Pt p1 = (prev == 'Q' || prev == 'T') ? Pt{ 2 * cur.x - ctl.x, 2 * cur.y - ctl.y } : cur;
                Pt p2{ v[0] + ox, v[1] + oy };
                quad(c, m, cur, p1, p2); ctl = p1; cur = p2; break;
            }
            case 'A': {
                if (!need(7)) return;
                Pt p1{ v[5] + ox, v[6] + oy };
                arc(c, m, cur, v[0], v[1], v[2], v[3] != 0, v[4] != 0, p1); cur = p1; break;
            }
            case 'Z':
                c.S.close(); cur = startP;
                cmd = 0;
                break;
            default: return;
        }
        prev = C;
    }
}

void ellipse(Ctx& c, const Mat& m, float cx, float cy, float rx, float ry) {
    if (rx <= 0 || ry <= 0) return;
    int n = (int)((rx > ry ? rx : ry) * m.scale() * 0.8f); if (n < 12) n = 12; if (n > 128) n = 128;
    c.S.begin();
    for (int i = 0; i < n; ++i) { double a = 6.28318530717959 * i / n; c.S.add(m.map((float)(cx + rx * cos(a)), (float)(cy + ry * sin(a)))); }
    c.S.close();
}

void rect(Ctx& c, const Mat& m, float x, float y, float w, float h, float rx, float ry) {
    if (w <= 0 || h <= 0) return;
    if (rx > w / 2) rx = w / 2;
    if (ry > h / 2) ry = h / 2;
    c.S.begin();
    if (rx <= 0 || ry <= 0) {
        c.S.add(m.map(x, y)); c.S.add(m.map(x + w, y)); c.S.add(m.map(x + w, y + h)); c.S.add(m.map(x, y + h));
    } else {
        const float cxs[4] = { x + w - rx, x + w - rx, x + rx, x + rx }, cys[4] = { y + ry, y + h - ry, y + h - ry, y + ry };
        for (int q = 0; q < 4; ++q) for (int i = 0; i <= 6; ++i) {
            double a = (q - 1) * 1.5707963 + 1.5707963 * i / 6;
            c.S.add(m.map((float)(cxs[q] + rx * cos(a)), (float)(cys[q] + ry * sin(a))));
        }
    }
    c.S.close();
}

void points(Ctx& c, const Mat& m, const char* s, const char* e, bool closeIt) {
    c.S.begin();
    for (;;) {
        float x, y;
        const char* q = num(s, e, x); if (q == s) break; s = q;
        q = num(s, e, y); if (q == s) break; s = q;
        c.S.add(m.map(x, y));
    }
    if (closeIt) c.S.close();
}

void stroke(Ctx& c, const Paint& p, u32 color) {
    float hw = p.sw * p.m.scale() / 2;
    if (hw < 0.35f) hw = 0.35f;
    Shape& S = c.S;
    for (int ci = 0; ci < S.nc; ++ci) {
        int n = S.count(ci);
        const Pt* q = S.pts + S.start[ci];
        if (n < 2) continue;
        int segs = S.closed[ci] ? n : n - 1;
        for (int i = 0; i < segs; ++i) {
            Pt a = q[i], b = q[(i + 1) % n];
            float dx = b.x - a.x, dy = b.y - a.y;
            float l = (float)sqrt(dx * dx + dy * dy);
            if (l < 1e-4f) continue;
            float nx = -dy / l * hw, ny = dx / l * hw;
            Pt quadPts[4] = { { a.x + nx, a.y + ny }, { b.x + nx, b.y + ny }, { b.x - nx, b.y - ny }, { a.x - nx, a.y - ny } };
            c.R.poly(quadPts, 4, true);
        }
        if (hw >= 0.6f) {
            int k = (int)(hw * 2); if (k < 8) k = 8; if (k > 24) k = 24;
            int from = 0, to = n;
            if (!S.closed[ci] && !p.roundJoin) { from = 1; to = n - 1; }
            for (int i = from; i < to; ++i) {
                Pt circ[24];
                for (int j = 0; j < k; ++j) { double a = 6.28318530717959 * j / k; circ[j] = { (float)(q[i].x + hw * cos(a)), (float)(q[i].y + hw * sin(a)) }; }
                c.R.poly(circ, k, true);
            }
        }
    }
    c.R.fill(color, false);
}

u32 withAlpha(u32 col, float k) {
    float a = (col >> 24) * k;
    if (a < 0) a = 0;
    if (a > 255) a = 255;
    return (col & 0xFFFFFF) | ((u32)(a + 0.5f) << 24);
}

void draw(Ctx& c, const Paint& p) {
    if (c.S.nc && p.fill >> 24) {
        for (int ci = 0; ci < c.S.nc; ++ci) {
            int n = c.S.count(ci);
            const Pt* q = c.S.pts + c.S.start[ci];
            for (int i = 0; i < n; ++i) c.R.edge(q[i], q[(i + 1) % n]);
        }
        c.R.fill(withAlpha(p.fill, p.opacity * p.fillOp), p.evenOdd);
    }
    if (c.S.nc && p.stroke >> 24 && p.sw > 0) stroke(c, p, withAlpha(p.stroke, p.opacity * p.strokeOp));
    c.S.np = 0; c.S.nc = 0;
}

// Разбор тега: имя и атрибуты. s указывает после '<'.
const char* tag(const char* s, const char* e, const char*& name, int& nl, Attrs& a, bool& selfClose) {
    name = s;
    while (s < e && isNameCh(*s)) ++s;
    nl = (int)(s - name);
    a.cnt = 0; selfClose = false;
    while (s < e) {
        while (s < e && isWs(*s)) ++s;
        if (s >= e) break;
        if (*s == '>') { ++s; break; }
        if (*s == '/' && s + 1 < e && s[1] == '>') { selfClose = true; s += 2; break; }
        const char* an = s; while (s < e && isNameCh(*s)) ++s;
        int al = (int)(s - an);
        if (!al) { ++s; continue; }
        while (s < e && isWs(*s)) ++s;
        const char* av = s; int avl = 0;
        if (s < e && *s == '=') {
            ++s; while (s < e && isWs(*s)) ++s;
            if (s < e && (*s == '"' || *s == '\'')) { char q = *s++; av = s; while (s < e && *s != q) ++s; avl = (int)(s - av); if (s < e) ++s; }
            else { av = s; while (s < e && !isWs(*s) && *s != '>') ++s; avl = (int)(s - av); }
        }
        if (a.cnt < 48) { a.n[a.cnt] = an; a.nl[a.cnt] = al; a.v[a.cnt] = av; a.vl[a.cnt] = avl; ++a.cnt; }
    }
    return s;
}

const char* skipSpecial(const char* s, const char* e) {
    if (e - s >= 4 && !strncmp(s, "<!--", 4)) { for (s += 4; s + 3 <= e && strncmp(s, "-->", 3); ++s) {} return s + 3 <= e ? s + 3 : e; }
    if (e - s >= 9 && !strncmp(s, "<![CDATA[", 9)) { for (s += 9; s + 3 <= e && strncmp(s, "]]>", 3); ++s) {} return s + 3 <= e ? s + 3 : e; }
    while (s < e && *s != '>') ++s;
    return s < e ? s + 1 : e;
}

void collectGrads(Ctx& c, const char* s, const char* e) {
    while (s < e && c.ngrad < 32) {
        const char* g = s;
        while (g < e && !(*g == '<' && (g + 15 < e) && (!strncmp(g + 1, "linearGradient", 14) || !strncmp(g + 1, "radialGradient", 14)))) ++g;
        if (g >= e) break;
        const char* name; int nl; Attrs a; bool sc;
        const char* after = tag(g + 1, e, name, nl, a, sc);
        const char* idv; int idl;
        Grad& gr = c.grads[c.ngrad];
        gr.color = 0xFF808080;
        if (a.get("id", idv, idl) && idl < 47) {
            memcpy(gr.id, idv, (u64)idl); gr.id[idl] = 0;
            const char* st = after;
            while (st < e && !(*st == '<' && st + 5 < e && !strncmp(st + 1, "stop", 4))) {
                if (*st == '<' && st + 2 < e && st[1] == '/' && !strncmp(st + 2, name, (u64)nl)) break;
                ++st;
            }
            if (st < e && !strncmp(st + 1, "stop", 4)) {
                const char* n2; int l2; Attrs sa; bool s2;
                tag(st + 1, e, n2, l2, sa, s2);
                u32 col = 0xFF000000;
                const char* v; int vl;
                if (sa.get("stop-color", v, vl)) parseColorTo(c, v, vl, col);
                if (sa.get("style", v, vl)) {
                    for (const char* q = v; q + 11 < v + vl; ++q) if (!strncmp(q, "stop-color:", 11)) {
                        const char* cs = q + 11; const char* ce = cs; while (ce < v + vl && *ce != ';') ++ce;
                        parseColorTo(c, cs, (int)(ce - cs), col);
                    }
                }
                gr.color = col;
            }
            ++c.ngrad;
        }
        s = after;
    }
}

bool rootInfo(const char* s, const char* e, Attrs& a, const char*& body) {
    while (s < e) {
        while (s < e && *s != '<') ++s;
        if (s >= e) return false;
        if (s + 1 < e && (s[1] == '?' || s[1] == '!')) { s = skipSpecial(s, e); continue; }
        const char* name; int nl; bool sc;
        body = tag(s + 1, e, name, nl, a, sc);
        return eqN(name, nl, "svg") || (nl > 4 && !strncmp(name + nl - 4, ":svg", 4));
    }
    return false;
}

float lenAttr(const Attrs& a, const char* n, float def) {
    const char* v; int l;
    if (!a.get(n, v, l)) return def;
    float x; const char* q = num(v, v + l, x);
    if (q == v) return def;
    if (q < v + l && *q == '%') return def;
    if (q + 1 < v + l && q[0] == 'e' && q[1] == 'm') return x * 16;
    return x;
}

bool viewBox(const Attrs& a, float* vb) {
    const char* v; int l;
    if (!a.get("viewBox", v, l)) return false;
    const char* s = v; const char* e = v + l;
    for (int i = 0; i < 4; ++i) { const char* q = num(s, e, vb[i]); if (q == s) return false; s = q; }
    return vb[2] > 0 && vb[3] > 0;
}

} // namespace

bool svgSize(const char* src, u64 len, int& w, int& h) {
    Attrs a; const char* body;
    if (!rootInfo(src, src + len, a, body)) return false;
    float vb[4];
    bool hasVb = viewBox(a, vb);
    float fw = lenAttr(a, "width", -1), fh = lenAttr(a, "height", -1);
    if (fw <= 0 && fh <= 0) { fw = hasVb ? vb[2] : 300; fh = hasVb ? vb[3] : 150; }
    else if (fw <= 0) fw = hasVb ? fh * vb[2] / vb[3] : fh;
    else if (fh <= 0) fh = hasVb ? fw * vb[3] / vb[2] : fw;
    w = (int)(fw + 0.5f); h = (int)(fh + 0.5f);
    if (w < 1) w = 1;
    if (h < 1) h = 1;
    return true;
}

bool svgRender(const char* src, u64 len, u32 color, int w, int h, ui::Surface& out) {
    if (w < 1 || h < 1 || w > 2048 || h > 2048) return false;
    const char* e = src + len;
    Attrs ra; const char* body;
    if (!rootInfo(src, e, ra, body)) return false;
    int sw, sh;
    svgSize(src, len, sw, sh);
    if (!out.alloc(w, h)) return false;
    out.clear(0);

    Ctx* c = static_cast<Ctx*>(heap::kmalloc(sizeof(Ctx)));
    if (!c) { out.release(); return false; }
    new (c) Ctx();
    c->current = color | 0xFF000000u;
    c->S.pts = static_cast<Pt*>(heap::kmalloc(sizeof(Pt) * MAXPTS));
    c->R.cap = 60000;
    c->R.edges = static_cast<Edge*>(heap::kmalloc(sizeof(Edge) * (u64)c->R.cap));
    c->R.acc = static_cast<float*>(heap::kmalloc(sizeof(float) * (u64)w));
    c->R.out = &out;
    bool ok = c->S.pts && c->R.edges && c->R.acc;
    if (ok) {
        collectGrads(*c, body, e);
        float vb[4];
        Mat root;
        if (viewBox(ra, vb)) {
            float sx = w / vb[2], sy = h / vb[3];
            const char* par; int pl;
            bool none = ra.get("preserveAspectRatio", par, pl) && pl >= 4 && !strncmp(par, "none", 4);
            if (!none) { float s = sx < sy ? sx : sy; root.e = (w - vb[2] * s) / 2 - vb[0] * s; root.f = (h - vb[3] * s) / 2 - vb[1] * s; root.a = root.d = s; }
            else { root.a = sx; root.d = sy; root.e = -vb[0] * sx; root.f = -vb[1] * sy; }
        } else { root.a = (float)w / sw; root.d = (float)h / sh; }

        Paint stack[32];
        int sp = 0;
        stack[0].m = root;
        applyAttrs(*c, stack[0], ra);
        int skip = 0;
        const char* s = body;
        while (s < e) {
            while (s < e && *s != '<') ++s;
            if (s >= e) break;
            if (s + 1 < e && (s[1] == '!' || s[1] == '?')) { s = skipSpecial(s, e); continue; }
            if (s + 1 < e && s[1] == '/') {
                const char* nm = s + 2; const char* q = nm; while (q < e && isNameCh(*q)) ++q;
                int nl = (int)(q - nm);
                while (q < e && *q != '>') ++q;
                s = q < e ? q + 1 : e;
                if (skip) { --skip; continue; }
                if (eqN(nm, nl, "svg") && sp == 0) break;
                if (sp > 0) --sp;
                continue;
            }
            const char* name; int nl; Attrs a; bool sc;
            s = tag(s + 1, e, name, nl, a, sc);
            if (skip) { if (!sc) ++skip; continue; }
            bool container = eqN(name, nl, "g") || eqN(name, nl, "svg") || eqN(name, nl, "a") || eqN(name, nl, "switch");
            bool hidden = eqN(name, nl, "defs") || eqN(name, nl, "clipPath") || eqN(name, nl, "mask") || eqN(name, nl, "symbol")
                       || eqN(name, nl, "linearGradient") || eqN(name, nl, "radialGradient") || eqN(name, nl, "pattern")
                       || eqN(name, nl, "style") || eqN(name, nl, "title") || eqN(name, nl, "desc") || eqN(name, nl, "text")
                       || eqN(name, nl, "filter") || eqN(name, nl, "marker") || eqN(name, nl, "metadata") || eqN(name, nl, "foreignObject");
            if (hidden) { if (!sc) skip = 1; continue; }
            Paint p = stack[sp];
            const char* dv; int dl;
            if (a.get("display", dv, dl) && dl >= 4 && !strncmp(dv, "none", 4)) { if (!sc) skip = 1; continue; }
            u32 savedCur = c->current;
            applyAttrs(*c, p, a);
            if (container) {
                if (!sc && sp < 31) stack[++sp] = p;
                else if (!sc) ++skip;
                continue;
            }
            const Mat& m = p.m;
            if (eqN(name, nl, "path")) { if (a.get("d", dv, dl)) pathData(*c, m, dv, dv + dl); }
            else if (eqN(name, nl, "rect")) {
                float rx = a.f("rx", -1), ry = a.f("ry", -1);
                if (rx < 0) rx = ry; if (ry < 0) ry = rx; if (rx < 0) rx = ry = 0;
                rect(*c, m, a.f("x", 0), a.f("y", 0), a.f("width", 0), a.f("height", 0), rx, ry);
            }
            else if (eqN(name, nl, "circle")) { float r = a.f("r", 0); ellipse(*c, m, a.f("cx", 0), a.f("cy", 0), r, r); }
            else if (eqN(name, nl, "ellipse")) ellipse(*c, m, a.f("cx", 0), a.f("cy", 0), a.f("rx", 0), a.f("ry", 0));
            else if (eqN(name, nl, "line")) { c->S.begin(); c->S.add(m.map(a.f("x1", 0), a.f("y1", 0))); c->S.add(m.map(a.f("x2", 0), a.f("y2", 0))); }
            else if (eqN(name, nl, "polyline") || eqN(name, nl, "polygon")) { if (a.get("points", dv, dl)) points(*c, m, dv, dv + dl, eqN(name, nl, "polygon")); }
            if (eqN(name, nl, "line") || eqN(name, nl, "polyline")) { Paint q = p; q.fill = 0; draw(*c, q); }
            else draw(*c, p);
            c->current = savedCur;
            if (!sc) ++skip;
        }
    }
    if (c->S.pts) heap::kfree(c->S.pts);
    if (c->R.edges) heap::kfree(c->R.edges);
    if (c->R.acc) heap::kfree(c->R.acc);
    heap::kfree(c);
    if (!ok) out.release();
    return ok;
}

bool looksLikeSvg(const u8* d, u64 len) {
    u64 n = len < 1024 ? len : 1024;
    for (u64 i = 0; i + 4 < n; ++i) if (d[i] == '<' && d[i + 1] == 's' && d[i + 2] == 'v' && d[i + 3] == 'g') return true;
    return false;
}

} // namespace yvak::web
