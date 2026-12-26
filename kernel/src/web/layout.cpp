// ЫвакОС - вёрстка страницы: блоки, строки, обтекание, списки, таблицы.

#include "page.hpp"
#include "../ui/text.hpp"
#include "../mem/heap.hpp"
#include "../lib/string.h"

namespace yvak::web {
namespace {
using ui::Face;
using ui::imax;
using ui::imin;

bool isSpaceB(char c) { return c == ' ' || c == '\t' || c == '\n' || c == '\r' || c == '\f'; }

struct Seg {
    int first, last;
    int x, w;
    int asc, desc;
    int top;
    u8 valign;
    bool atom;
    bool space;
};

struct Float { int x, y, w, h; u8 side; };

struct Marker { bool pending = false; u8 style = 0; int num = 0; int x = 0; const Face* f = nullptr; u32 color = 0; };

struct Ctx;

struct Flow {
    Ctx* c;
    int x = 0, w = 0;
    int y = 0;
    int pendMargin = 0;
    u8 align = A_LEFT;
    int indent = 0;
    bool firstLine = true;
    const Style* st = nullptr;

    bool open = false;
    int lineX = 0;
    int lineLeft = 0, lineW = 0;
    int segStart = 0;
    bool pendingSpace = false;
    bool nowrapRun = false;
    int lines = 0;
};

constexpr int MAX_SEGS = 1024;

struct Ctx {
    Layout* L;
    Page* page;
    int zoom;
    u32 gen;
    Float floats[256];
    int nf = 0;
    int floatBase = 0;
    Seg segs[MAX_SEGS];
    int nseg = 0;
    Node* link = nullptr;
    Node* textOwner = nullptr;
    u32 inlineBg = 0;
    Marker marker;
    const char* anchor = nullptr;
    int anchorY = -1;
    int depth = 0;
    // mark - пустой элемент вёрстки в статическом положении: его сдвигают вместе
    // с соседями (flex, таблицы, float), и абсолютный блок встаёт куда надо.
    struct AbsEntry { Node* e; int mark, cb; };
    struct CBox { int x, y, w, first; };
    AbsEntry abs[512];
    int nabs = 0;
    CBox cbs[64];
    int ncb = 0;
    u8 layer = 0;
};

int Z(Ctx& c, int v) { return v * c.zoom / 100; }

Item* push(Ctx& c, u8 kind) {
    Layout& L = *c.L;
    if (L.n >= L.cap) {
        int nc = L.cap ? L.cap * 2 : 1024;
        if (nc > 400000) return nullptr;
        Item* ni = static_cast<Item*>(heap::kmalloc(sizeof(Item) * (u64)nc));
        if (!ni) return nullptr;
        if (L.items) { memcpy(ni, L.items, sizeof(Item) * (usize)L.n); heap::kfree(L.items); }
        L.items = ni; L.cap = nc;
    }
    Item* it = &L.items[L.n++];
    *it = Item{};
    it->kind = kind;
    it->layer = c.layer;
    return it;
}

void shiftItems(Ctx& c, int from, int to, int dx, int dy) {
    for (int i = from; i < to; ++i) { c.L->items[i].x += dx; c.L->items[i].y += dy; }
}

void layoutAbsolute(Ctx& c, int level, int cbH);
int hExtra(Ctx& c, const Style* s);
bool outOfFlow(const Node* k) { return k->style && (k->style->position == 2 || k->style->position == 3); }

void registerAbs(Ctx& c, Node* k, int sx, int sy) {
    // fixed отсчитывается от окна, а не от позиционированного предка.
    int level = k->style && k->style->position == 3 ? 0 : c.ncb - 1;
    if (c.nabs >= 512 || c.ncb <= 0) return;
    Item* m = push(c, IT_BOX);
    if (!m) return;
    m->x = sx; m->y = sy;
    c.abs[c.nabs++] = Ctx::AbsEntry{ k, c.L->n - 1, level };
}

int insetPx(Ctx& c, const Style* s, int side, int base) {
    i16 v = s->inset[side];
    if (v == INSET_AUTO) return INSET_AUTO;
    return ((s->insetPct >> side) & 1) ? base * v / 100 : v * c.zoom / 100;
}

const Face* faceOf(Ctx& c, const Style* s) {
    int sz = Z(c, s->fontSize);
    if (sz < 8) sz = 8;
    int w = s->weight >= 600 ? ui::BOLD : ui::REGULAR;
    return ui::font(sz, w, s->mono ? ui::MONO : ui::SANS);
}

int lineH(Ctx& c, const Style* s, const Face* f) {
    int base = ui::ascent(f) + ui::descent(f);
    if (s->lineHeight > 0) return imax(Z(c, s->lineHeight), 1);
    if (s->lineHeight < 0) return imax(Z(c, s->fontSize) * -s->lineHeight / 100, 1);
    return imax(ui::lineHeight(f), base);
}

void availAt(Ctx& c, int y, int h, int x0, int w0, int& left, int& right) {
    left = x0; right = x0 + w0;
    for (int i = c.floatBase; i < c.nf; ++i) {
        const Float& f = c.floats[i];
        if (f.y >= y + h || f.y + f.h <= y) continue;
        if (f.side == 1) left = imax(left, f.x + f.w);
        else right = imin(right, f.x);
    }
}

int floatsBottom(Ctx& c, int side) {
    int b = 0;
    for (int i = c.floatBase; i < c.nf; ++i) if (side == 3 || c.floats[i].side == side) b = imax(b, c.floats[i].y + c.floats[i].h);
    return b;
}

int nextFloatEdge(Ctx& c, int y, int h) {
    int best = -1;
    for (int i = c.floatBase; i < c.nf; ++i) {
        const Float& f = c.floats[i];
        if (f.y >= y + h || f.y + f.h <= y) continue;
        int b = f.y + f.h;
        if (best < 0 || b < best) best = b;
    }
    return best < 0 ? y : best;
}

void layoutChildren(Ctx& c, Flow& fl, Node* e);
int  layoutBlockBox(Ctx& c, Node* e, int x, int y, int cbW, int& outMb, bool atom, int forcedW = -1);
void inlineNode(Ctx& c, Flow& fl, Node* e);
void intrinsic(Ctx& c, Node* e, int& mn, int& mx);
int  layoutTable(Ctx& c, Node* t, int x, int y, int cbW, bool atom);
void blockChild(Ctx& c, Flow& fl, Node* k);

bool isWhiteText(const Node* t) {
    for (int i = 0; i < t->textLen; ++i) if (!isSpaceB(t->text[i])) return false;
    return true;
}

bool isBlockLevel(const Style* s) {
    switch (s->display) {
        case D_BLOCK: case D_LIST_ITEM: case D_TABLE: case D_FLEX: case D_TABLE_CAPTION: case D_TABLE_ROW:
        case D_TABLE_GROUP: case D_TABLE_CELL: return true;
        default: return false;
    }
}

bool isAtomTag(const Node* e) {
    switch (e->tag) {
        case T_IMG: case T_SVG: case T_INPUT: case T_BUTTON: case T_SELECT: case T_TEXTAREA: return true;
        default: return false;
    }
}

void finishLine(Ctx& c, Flow& fl, bool forced);

void openLine(Ctx& c, Flow& fl, int needH) {
    if (fl.open) return;
    fl.open = true;
    fl.segStart = c.nseg;
    fl.pendingSpace = false;
    int left, right;
    for (int guard = 0; guard < 50; ++guard) {
        availAt(c, fl.y, needH, fl.x, fl.w, left, right);
        if (right - left >= imin(fl.w, Z(c, 60)) || c.nf == c.floatBase) break;
        int ny = nextFloatEdge(c, fl.y, needH);
        if (ny <= fl.y) break;
        fl.y = ny;
    }
    fl.lineLeft = left;
    fl.lineW = imax(right - left, 1);
    fl.lineX = fl.firstLine ? Z(c, fl.indent) : 0;
    if (c.marker.pending && c.marker.x == 0) {}
}

int strutAsc(Ctx& c, Flow& fl, int& desc) {
    const Face* f = faceOf(c, fl.st);
    int a = ui::ascent(f), d = ui::descent(f);
    int lh = lineH(c, fl.st, f);
    int half = (lh - (a + d)) / 2;
    desc = d + (lh - (a + d)) - half;
    return a + half;
}

const char* romanOf(int n, bool upper, char* buf) {
    static const int V[] = { 1000, 900, 500, 400, 100, 90, 50, 40, 10, 9, 5, 4, 1 };
    static const char* S[] = { "m", "cm", "d", "cd", "c", "xc", "l", "xl", "x", "ix", "v", "iv", "i" };
    int k = 0;
    if (n <= 0 || n > 3999) { buf[0] = '?'; buf[1] = 0; return buf; }
    for (int i = 0; i < 13; ++i) while (n >= V[i]) { for (const char* s = S[i]; *s; ++s) buf[k++] = upper ? (char)(*s - 32) : *s; n -= V[i]; }
    buf[k] = 0;
    return buf;
}

void emitMarker(Ctx& c, int baseline) {
    Marker& m = c.marker;
    if (!m.pending) return;
    m.pending = false;
    if (m.style == L_NONE) return;
    const Face* f = m.f;
    if (m.style == L_DISC || m.style == L_CIRCLE || m.style == L_SQUARE) {
        Item* it = push(c, IT_BULLET);
        if (!it) return;
        int sz = imax(ui::faceSize(f) * 2 / 5, 4);
        it->bullet = m.style;
        it->w = it->h = sz;
        it->x = m.x - sz - Z(c, 8);
        it->y = baseline - ui::ascent(f) * 2 / 5 - sz / 2;
        it->color = m.color;
        return;
    }
    char buf[24];
    int k = 0;
    if (m.style == L_DECIMAL) {
        char t[12]; int n = m.num, tl = 0; bool neg = n < 0; if (neg) n = -n;
        do { t[tl++] = (char)('0' + n % 10); n /= 10; } while (n && tl < 11);
        if (neg) buf[k++] = '-';
        while (tl) buf[k++] = t[--tl];
    } else if (m.style == L_LOWER_ALPHA || m.style == L_UPPER_ALPHA) {
        int n = m.num; char t[8]; int tl = 0;
        while (n > 0 && tl < 7) { --n; t[tl++] = (char)((m.style == L_LOWER_ALPHA ? 'a' : 'A') + n % 26); n /= 26; }
        while (tl) buf[k++] = t[--tl];
    } else {
        romanOf(m.num, m.style == L_UPPER_ROMAN, buf);
        k = (int)strlen(buf);
    }
    buf[k++] = '.';
    buf[k] = 0;
    char* txt = c.L->arena.dup(buf, k);
    Item* it = push(c, IT_TEXT);
    if (!it || !txt) return;
    it->text = txt; it->len = k; it->face = f; it->color = m.color;
    it->w = ui::textWidth(f, txt, k);
    it->h = ui::ascent(f) + ui::descent(f);
    it->x = m.x - it->w - Z(c, 6);
    it->asc = (i16)ui::ascent(f);
    it->y = baseline - it->asc;
}

void finishLine(Ctx& c, Flow& fl, bool forced) {
    if (!fl.open) {
        if (forced) {
            int d, a = strutAsc(c, fl, d);
            if (c.marker.pending) emitMarker(c, fl.y + a);
            fl.y += a + d;
            fl.firstLine = false;
        }
        return;
    }
    fl.open = false;
    int sd, sa = strutAsc(c, fl, sd);
    int asc = sa, desc = sd;
    bool any = false;
    for (int i = fl.segStart; i < c.nseg; ++i) {
        Seg& s = c.segs[i];
        if (s.first == s.last && !s.atom) continue;
        any = true;
        if (s.valign == V_TOP || s.valign == V_BOTTOM) continue;
        if (s.valign == V_MIDDLE && s.atom) {
            int mid = sa / 3;
            asc = imax(asc, mid + (s.asc + s.desc) / 2);
            desc = imax(desc, (s.asc + s.desc) / 2 - mid);
            continue;
        }
        asc = imax(asc, s.asc);
        desc = imax(desc, s.desc);
    }
    if (!any && !forced) { c.nseg = fl.segStart; return; }
    int lh = asc + desc;
    for (int i = fl.segStart; i < c.nseg; ++i) {
        Seg& s = c.segs[i];
        if (s.valign == V_TOP || s.valign == V_BOTTOM) lh = imax(lh, s.asc + s.desc);
    }

    int used = 0;
    for (int i = fl.segStart; i < c.nseg; ++i) used = imax(used, c.segs[i].x + c.segs[i].w);
    int free = fl.lineW - used;
    int dx = 0;
    if (free > 0) {
        if (fl.align == A_CENTER) dx = free / 2;
        else if (fl.align == A_RIGHT) dx = free;
    }
    int baseline = fl.y + asc;
    for (int i = fl.segStart; i < c.nseg; ++i) {
        Seg& s = c.segs[i];
        int sx = fl.lineLeft + s.x + dx;
        int sy;
        if (s.atom) {
            int top;
            if (s.valign == V_TOP) top = fl.y;
            else if (s.valign == V_BOTTOM) top = fl.y + lh - (s.asc + s.desc);
            else if (s.valign == V_MIDDLE) top = baseline - sa / 3 - (s.asc + s.desc) / 2;
            else top = baseline - s.asc;
            sy = top;
            shiftItems(c, s.first, s.last, sx, sy);
        } else {
            int shift = s.valign == V_SUB ? (s.asc / 5) : s.valign == V_SUPER ? -(s.asc / 3) : 0;
            for (int k = s.first; k < s.last; ++k) {
                Item& it = c.L->items[k];
                it.x += sx;
                it.y = baseline - it.asc + shift;
            }
        }
    }
    if (c.marker.pending) emitMarker(c, baseline);
    fl.y += lh;
    fl.firstLine = false;
    ++fl.lines;
    c.nseg = fl.segStart;
}

Seg* addSeg(Ctx& c, Flow& fl, int w, int asc, int desc, bool atom, u8 valign, int lh) {
    if (!fl.open) openLine(c, fl, lh);
    if (c.nseg >= MAX_SEGS - 1) { finishLine(c, fl, false); openLine(c, fl, lh); }
    Seg& s = c.segs[c.nseg++];
    s.first = s.last = c.L->n;
    s.x = fl.lineX; s.w = w; s.asc = asc; s.desc = desc; s.atom = atom; s.valign = valign; s.space = false;
    s.top = 0;
    fl.lineX += w;
    return &s;
}

void placeAtom(Ctx& c, Flow& fl, int first, int w, int h, u8 valign, int baseFromTop = -1) {
    int lh = h;
    if (fl.pendingSpace && fl.open && fl.lineX > 0) {
        const Face* f = faceOf(c, fl.st);
        fl.lineX += ui::textWidth(f, " ", 1);
    }
    fl.pendingSpace = false;
    if (fl.open && fl.lineX + w > fl.lineW && fl.lineX > 0 && !fl.nowrapRun) finishLine(c, fl, false);
    if (!fl.open) openLine(c, fl, lh);
    if (c.nseg >= MAX_SEGS - 1) { finishLine(c, fl, false); openLine(c, fl, lh); }
    Seg& s = c.segs[c.nseg++];
    s.first = first; s.last = c.L->n;
    s.x = fl.lineX; s.w = w;
    int asc = baseFromTop >= 0 ? baseFromTop : h;
    s.asc = asc; s.desc = h - asc;
    s.atom = true; s.valign = valign; s.space = false; s.top = 0;
    fl.lineX += w;
}

const char* normText(Ctx& c, const Node* t, const Style* s, int& outLen, bool& leadSpace, bool& trailSpace) {
    const char* src = t->text; int n = t->textLen;
    char* o = static_cast<char*>(c.L->arena.alloc((u64)n * 2 + 2));
    if (!o) { outLen = 0; return ""; }
    int k = 0;
    bool collapse = s->ws == WS_NORMAL || s->ws == WS_NOWRAP || s->ws == WS_PRE_LINE;
    bool keepNl = s->ws != WS_NORMAL && s->ws != WS_NOWRAP;
    leadSpace = trailSpace = false;
    bool lastSp = true;
    bool capNext = true;
    int col = 0;
    for (int i = 0; i < n;) {
        u8 ch = (u8)src[i];
        if (collapse && isSpaceB((char)ch) && !(keepNl && ch == '\n')) {
            if (k == 0 && !lastSp) {}
            if (!lastSp) { o[k++] = ' '; lastSp = true; }
            else if (k == 0) leadSpace = true;
            ++i; capNext = true;
            continue;
        }
        if (ch == '\r') { ++i; continue; }
        if (ch == '\n') { if (keepNl) { if (k && o[k - 1] == ' ' && collapse) --k; o[k++] = '\n'; lastSp = collapse; col = 0; } ++i; capNext = true; continue; }
        if (ch == '\t') { int sp = 8 - col % 8; for (int q = 0; q < sp; ++q) o[k++] = ' '; col += sp; ++i; lastSp = false; continue; }

        if (ch == 0xC2 && i + 1 < n && (u8)src[i + 1] == 0xAD) { i += 2; continue; }
        if (ch == 0xE2 && i + 2 < n && (u8)src[i + 1] == 0x80 && ((u8)src[i + 2] == 0x8B || (u8)src[i + 2] == 0x8C || (u8)src[i + 2] == 0x8D || (u8)src[i + 2] == 0x8E || (u8)src[i + 2] == 0x8F)) { i += 3; continue; }
        if (ch == 0xEF && i + 2 < n && (u8)src[i + 1] == 0xBB && (u8)src[i + 2] == 0xBF) { i += 3; continue; }
        lastSp = false;
        u32 cp; int l = ui::utf8Decode(src + i, n - i, cp);
        if (s->transform) {
            bool up = s->transform == 1 || (s->transform == 3 && capNext);
            bool down = s->transform == 2;
            if (up) { if (cp >= 'a' && cp <= 'z') cp -= 32; else if (cp >= 0x430 && cp <= 0x44F) cp -= 0x20; else if (cp == 0x451) cp = 0x401; else if (cp >= 0xE0 && cp <= 0xFE && cp != 0xF7) cp -= 0x20; }
            if (down) { if (cp >= 'A' && cp <= 'Z') cp += 32; else if (cp >= 0x410 && cp <= 0x42F) cp += 0x20; else if (cp == 0x401) cp = 0x451; }
            k += ui::utf8Encode(cp, o + k);
        } else { for (int q = 0; q < l; ++q) o[k + q] = src[i + q]; k += l; }
        capNext = false;
        i += l; ++col;
    }
    if (k && o[k - 1] == ' ' && collapse) { --k; trailSpace = true; }
    o[k] = 0;
    outLen = k;
    return o;
}

void addTextItem(Ctx& c, Flow& fl, const Style* s, const Face* f, const char* w, int wl, int ww, int lh) {
    int a = ui::ascent(f), d = ui::descent(f);
    int half = (lh - (a + d)) / 2;
    u8 deco = s->underline ? 1 : (s->strike ? 2 : 0);

    if (fl.open && c.nseg > fl.segStart) {
        Seg& p = c.segs[c.nseg - 1];
        if (!p.atom && p.last == c.L->n && p.last > p.first && c.L->items[p.last - 1].kind == IT_TEXT && c.L->items[p.last - 1].text) {
            Item& it = c.L->items[p.last - 1];
            int gap = 0;
            const char* end = it.text + it.len;
            if (fl.pendingSpace && end[0] == ' ' && end + 1 == w) gap = 1;
            else if (!fl.pendingSpace && end == w) gap = 0;
            else gap = -1;
            if (gap >= 0 && it.face == f && it.color == s->color && it.link == c.link && it.deco == deco && it.bg == c.inlineBg &&
                p.valign == s->valign) {
                int spW = gap ? ui::textWidth(f, " ", 1) : 0;
                it.len += gap + wl;
                it.w += spW + ww;
                p.w += spW + ww;
                fl.lineX += spW + ww;
                fl.pendingSpace = false;
                return;
            }
        }
    }
    if (fl.pendingSpace && fl.open && fl.lineX > 0) fl.lineX += ui::textWidth(faceOf(c, s), " ", 1);
    fl.pendingSpace = false;
    Seg* sg = addSeg(c, fl, ww, a + half, d + (lh - (a + d)) - half, false, s->valign, lh);
    Item* it = push(c, IT_TEXT);
    if (!it) return;
    it->text = w; it->len = wl; it->face = f; it->color = s->color; it->bg = c.inlineBg;
    it->deco = deco; it->link = c.link; it->node = c.textOwner;
    it->x = 0; it->w = ww; it->h = a + d; it->asc = (i16)a;
    sg->last = c.L->n;
}

void textNode(Ctx& c, Flow& fl, Node* t) {
    c.textOwner = t->parent;
    const Style* s = t->style;
    if (!s || s->hidden) {
        if (!s) return;
    }
    int n; bool lead, trail;
    const char* txt = normText(c, t, s, n, lead, trail);
    if (lead && fl.open && fl.lineX > 0) fl.pendingSpace = true;
    if (!n) { if (trail || lead) { if (fl.open && fl.lineX > 0) fl.pendingSpace = true; } return; }
    const Face* f = faceOf(c, s);
    int lh = lineH(c, s, f);
    bool wrap = s->ws == WS_NORMAL || s->ws == WS_PRE_WRAP || s->ws == WS_PRE_LINE;
    bool pre = s->ws == WS_PRE || s->ws == WS_PRE_WRAP;
    int spW = ui::textWidth(f, " ", 1);
    int i = 0;
    while (i < n) {
        if (txt[i] == '\n') { finishLine(c, fl, true); ++i; continue; }
        if (txt[i] == ' ' && !pre) { fl.pendingSpace = true; ++i; continue; }
        int st = i;
        if (pre && !wrap) { while (i < n && txt[i] != '\n') ++i; }
        else if (pre) {
            while (i < n && txt[i] != '\n' && txt[i] != ' ') ++i;
            while (i < n && txt[i] == ' ') ++i;
        } else while (i < n && txt[i] != ' ' && txt[i] != '\n') {
            ++i;
            if ((txt[i - 1] == '-' || txt[i - 1] == '/') && i - st > 2 && i < n && txt[i] != ' ') break;
        }
        int wl = i - st;
        const char* w = txt + st;
        int ww = ui::textWidth(f, w, wl);
        if (!s->hidden) {
            if (!fl.open) openLine(c, fl, lh);
            int need = ww + ((fl.pendingSpace && fl.lineX > 0) ? spW : 0);
            if (wrap && fl.lineX > 0 && fl.lineX + need > fl.lineW && !fl.nowrapRun) {
                finishLine(c, fl, false);
                fl.pendingSpace = false;
                openLine(c, fl, lh);
            }

            // Слово рвём по буквам только по просьбе CSS или если оно шире окна
            // (длинная ссылка), иначе оно вылезает за край, как в других браузерах.
            bool canBreak = s->breakWord || (c.ncb > 0 && ww > c.cbs[0].w);
            while (wrap && canBreak && ww > fl.lineW - fl.lineX && wl > 1) {
                int fit = ui::fitBytes(f, w, wl, imax(fl.lineW - fl.lineX, 1));
                if (fit <= 0) {
                    if (fl.lineX > 0) { finishLine(c, fl, false); openLine(c, fl, lh); continue; }
                    fit = ui::utf8Next(w, wl, 0);
                }
                int fw = ui::textWidth(f, w, fit);
                addTextItem(c, fl, s, f, w, fit, fw, lh);
                finishLine(c, fl, false);
                openLine(c, fl, lh);
                w += fit; wl -= fit;
                ww = ui::textWidth(f, w, wl);
            }
            addTextItem(c, fl, s, f, w, wl, ww, lh);
        } else {
            // visibility:hidden - место занимает и размер у узла есть
            // (скрипты меряют такие окна перед показом), но не рисуется.
            if (!fl.open) openLine(c, fl, lh);
            int before = c.L->n;
            addTextItem(c, fl, s, f, w, wl, ww, lh);
            for (int k = before; k < c.L->n; ++k) {
                Item& hid = c.L->items[k];
                if (hid.kind != IT_TEXT) continue;
                hid.kind = IT_BOX; hid.text = nullptr; hid.len = 0; hid.bg = 0; hid.link = nullptr;
            }
        }
    }
    if (trail && !pre) fl.pendingSpace = true;
}

int pctOf(int base, int pct) { return base * pct / 100; }

int specWidth(Ctx& c, const Style* s, int cbW) {
    int w = -1;
    if (s->widthPct) w = pctOf(cbW, s->widthPct) + Z(c, s->widthAdd);
    else if (s->width >= 0) w = Z(c, s->width);
    if (w >= 0 && s->borderBox) w -= Z(c, s->p[1] + s->p[3]) + Z(c, s->bw[1] + s->bw[3]);
    return w < 0 ? -1 : w;
}

int clampW(Ctx& c, const Style* s, int w, int cbW) {
    int mx = -1;
    if (s->maxWidthPct) mx = pctOf(cbW, s->maxWidthPct);
    else if (s->maxWidth >= 0) mx = Z(c, s->maxWidth);
    if (mx >= 0 && s->borderBox) mx -= Z(c, s->p[1] + s->p[3]) + Z(c, s->bw[1] + s->bw[3]);
    if (mx >= 0 && w > mx) w = mx;
    if (s->minWidth >= 0 && w < Z(c, s->minWidth)) w = Z(c, s->minWidth);
    return w < 0 ? 0 : w;
}

int hExtra(Ctx& c, const Style* s) { return Z(c, s->p[1] + s->p[3] + s->bw[1] + s->bw[3]); }
int hMargins(Ctx& c, const Style* s) { return Z(c, s->m[1] + s->m[3]); }

bool imageBox(Ctx& c, Node* e, int cbW, int& w, int& h) {
    const Style* s = e->style;
    int sw = (s->widthPct && cbW <= 0) ? -1 : specWidth(c, s, cbW);
    int sh = s->height >= 0 ? Z(c, s->height) : -1;
    int nw = 0, nh = 0;
    if (e->imgIndex >= 0 && e->imgIndex < c.page->nimg) {
        PageImage& im = c.page->imgs[e->imgIndex];
        if (im.state == IMG_OK) { nw = Z(c, im.w); nh = Z(c, im.h); }
    }
    if (sw >= 0 && sh >= 0) { w = sw; h = sh; }
    else if (sw >= 0) { w = sw; h = nw ? sw * nh / imax(nw, 1) : (sh >= 0 ? sh : sw); if (!nw) c.L->needImages = true; }
    else if (sh >= 0) { h = sh; w = nh ? sh * nw / imax(nh, 1) : sh; if (!nh) c.L->needImages = true; }
    else if (nw) { w = nw; h = nh; }
    else {
        // Индекс мог прийти из разметки скрипта раньше, чем страница завела картинку:
        // без этой проверки браузер ронял всю систему на zftsh.online.
        w = h = 0;
        if (e->imgIndex >= 0 && e->imgIndex < c.page->nimg && c.page->imgs[e->imgIndex].state != IMG_FAIL) c.L->needImages = true;
        return false;
    }
    int mx = -1;
    if (s->maxWidthPct) mx = pctOf(cbW, s->maxWidthPct);
    else if (s->maxWidth >= 0) mx = Z(c, s->maxWidth);
    if (cbW > 0 && (mx < 0 || mx > cbW)) mx = cbW;
    if (mx > 0 && w > mx) { h = h * mx / imax(w, 1); w = mx; }
    return true;
}

struct CtlSize { int w, h, base; };

const Face* ctlFace(Ctx& c, const Style* s) {
    int sz = Z(c, s->fontSize > 15 ? 15 : (s->fontSize < 12 ? 12 : s->fontSize));
    return ui::font(imax(sz, 9), s->weight >= 600 ? ui::BOLD : ui::REGULAR, s->mono ? ui::MONO : ui::SANS);
}

void buttonLabel(Node* e, char* out, int cap) {
    if (e->tag == T_BUTTON) { collectText(e, out, cap); if (!out[0]) { const char* v = e->attr("value"); int i = 0; if (v) for (; v[i] && i < cap - 1; ++i) out[i] = v[i]; out[i] = 0; } return; }
    const char* v = e->attr("value");
    const char* t = inputType(e);
    if (!v || !*v) v = !strcmp(t, "reset") ? "Сбросить" : !strcmp(t, "submit") ? "Отправить" : !strcmp(t, "file") ? "Выбрать файл" : (e->attr("alt") ? e->attr("alt") : "Кнопка");
    int i = 0; for (; v[i] && i < cap - 1; ++i) out[i] = v[i]; out[i] = 0;
}

CtlSize controlSize(Ctx& c, Node* e, int cbW) {
    const Style* s = e->style;
    const Face* f = ctlFace(c, s);
    int lh = ui::ascent(f) + ui::descent(f);
    CtlSize r{0, 0, 0};
    int padV = Z(c, 6), padH = Z(c, 10);
    const char* t = inputType(e);
    bool button = e->tag == T_BUTTON || (e->tag == T_INPUT && (!strcmp(t, "submit") || !strcmp(t, "button") || !strcmp(t, "reset") || !strcmp(t, "file")));
    if (e->tag == T_INPUT && (!strcmp(t, "checkbox") || !strcmp(t, "radio"))) {
        int sz = Z(c, 15);
        r.w = sz + Z(c, 6); r.h = sz; r.base = sz - Z(c, 2);
        return r;
    }
    if (button) {
        char lab[160]; buttonLabel(e, lab, sizeof(lab));
        r.w = ui::textWidth(f, lab) + 2 * Z(c, 14);
        r.h = lh + 2 * padV;
    } else if (e->tag == T_SELECT) {
        int mw = Z(c, 40);
        for (Node* o = e->first; o; o = o->next) {
            Node* opts[2] = { o, nullptr };
            if (o->tag == T_OPTGROUP) { for (Node* q = o->first; q; q = q->next) if (q->tag == T_OPTION) { char b[160]; collectText(q, b, sizeof(b)); mw = imax(mw, ui::textWidth(f, b)); } continue; }
            (void)opts;
            if (o->tag == T_OPTION) { char b[160]; collectText(o, b, sizeof(b)); mw = imax(mw, ui::textWidth(f, b)); }
        }
        r.w = imin(mw, Z(c, 420)) + padH + Z(c, 28);
        r.h = lh + 2 * padV;
    } else if (e->tag == T_TEXTAREA) {
        int cols = 0, rows = 0;
        if (const char* v = e->attr("cols")) for (; *v >= '0' && *v <= '9'; ++v) cols = cols * 10 + (*v - '0');
        if (const char* v = e->attr("rows")) for (; *v >= '0' && *v <= '9'; ++v) rows = rows * 10 + (*v - '0');
        if (cols <= 0 || cols > 200) cols = 40;
        if (rows <= 0 || rows > 60) rows = 3;
        r.w = cols * ui::textWidth(f, "n", 1) + 2 * padH;
        r.h = rows * ui::lineHeight(f) + 2 * padV;
    } else {
        int size = 0;
        if (const char* v = e->attr("size")) for (; *v >= '0' && *v <= '9'; ++v) size = size * 10 + (*v - '0');
        if (size <= 0 || size > 200) size = 22;
        r.w = size * ui::textWidth(f, "n", 1) + 2 * padH;
        r.h = lh + 2 * padV;
    }
    int sw = (s->widthPct && cbW <= 0) ? -1 : specWidth(c, s, cbW);
    if (sw >= 0) r.w = sw + (s->borderBox ? 0 : 0);
    if (s->height >= 0 && e->tag == T_TEXTAREA) r.h = Z(c, s->height);
    if (r.w > cbW && cbW > 40) r.w = cbW;
    r.base = r.h - padV - ui::descent(f);
    return r;
}

struct IW { int mn = 0, mx = 0, line = 0; bool lineSp = false; };

void iwText(Ctx& c, IW& a, Node* t) {
    const Style* s = t->style;
    if (!s) return;
    const Face* f = faceOf(c, s);
    int n; bool lead, trail;
    const char* txt = normText(c, t, s, n, lead, trail);
    bool nowrap = s->ws == WS_NOWRAP || s->ws == WS_PRE;
    int spW = ui::textWidth(f, " ", 1);
    if (lead && a.line) a.line += spW;
    int i = 0, run = 0;
    while (i < n) {
        if (txt[i] == '\n') { a.mx = imax(a.mx, a.line); a.line = 0; ++i; run = 0; continue; }
        if (txt[i] == ' ') { a.line += spW; if (nowrap) run += spW; else run = 0; ++i; continue; }
        int st = i; while (i < n && txt[i] != ' ' && txt[i] != '\n') ++i;
        int ww = ui::textWidth(f, txt + st, i - st);
        a.line += ww;
        run += ww;
        a.mn = imax(a.mn, imin(run, Z(c, 400)));
    }
    if (trail) a.line += spW;
}

void iwInline(Ctx& c, IW& a, Node* e);

void iwFlushLine(IW& a) { a.mx = imax(a.mx, a.line); a.line = 0; }

void iwChildren(Ctx& c, IW& a, Node* e) {
    for (Node* k = e->first; k; k = k->next) {
        if (k->tag == T_TEXT) { iwText(c, a, k); continue; }
        if (!k->isElement() || !k->style || k->style->display == D_NONE) continue;
        const Style* s = k->style;
        if (s->display == D_CONTENTS) { iwChildren(c, a, k); continue; }
        if (outOfFlow(k)) continue;
        if (k->tag == T_BR) { iwFlushLine(a); continue; }
        if (isBlockLevel(s) && !s->floatSide) {
            iwFlushLine(a);
            int mn, mx; intrinsic(c, k, mn, mx);
            a.mn = imax(a.mn, mn); a.mx = imax(a.mx, mx);
            continue;
        }
        iwInline(c, a, k);
    }
}

void iwInline(Ctx& c, IW& a, Node* e) {
    const Style* s = e->style;
    if (isAtomTag(e) || s->display == D_INLINE_BLOCK || s->display == D_INLINE_TABLE || s->floatSide) {
        int mn, mx; intrinsic(c, e, mn, mx);
        a.line += mx;
        a.mn = imax(a.mn, mn);
        return;
    }
    a.line += Z(c, s->p[1] + s->p[3] + s->m[1] + s->m[3]);
    iwChildren(c, a, e);
}

void tableIntrinsic(Ctx& c, Node* t, int& mn, int& mx);

void intrinsic(Ctx& c, Node* e, int& mn, int& mx) {
    if (e->iGen == c.gen) { mn = e->iMin; mx = e->iMax; return; }
    const Style* s = e->style;
    mn = mx = 0;
    if (!s || s->display == D_NONE) { e->iGen = c.gen; e->iMin = e->iMax = 0; return; }
    int extra = hExtra(c, s) + hMargins(c, s);
    if (e->tag == T_IMG || e->tag == T_SVG || (e->tag == T_INPUT && !strcmp(inputType(e), "image"))) {
        int w, h;
        imageBox(c, e, 0, w, h);
        mn = mx = w + extra;
        if (s->maxWidthPct || s->widthPct) mn = imin(mn, Z(c, 32));
    } else if (isAtomTag(e)) {
        CtlSize cs = controlSize(c, e, 0);
        mn = mx = cs.w + Z(c, s->m[1] + s->m[3]);
    } else if (s->display == D_TABLE || s->display == D_INLINE_TABLE) {
        tableIntrinsic(c, e, mn, mx);
        mn += hMargins(c, s); mx += hMargins(c, s);
    } else {
        int sw = s->widthPct ? -1 : specWidth(c, s, 0);
        if (sw >= 0) { mn = mx = sw + extra; }
        else if (s->flexBox) {
            bool row = !s->flexCol || s->grid;
            bool wrap = s->flexWrap || s->grid;
            int gap = Z(c, s->gapCol), cnt = 0;
            int smn = 0, smx = 0, xmn = 0, xmx = 0;
            for (Node* k = e->first; k; k = k->next) {
                int a = 0, b = 0;
                if (k->tag == T_TEXT) { if (!k->style || isWhiteText(k)) continue; IW w; iwText(c, w, k); iwFlushLine(w); a = w.mn; b = imax(w.mx, w.mn); }
                else if (k->isElement() && k->style && k->style->display != D_NONE && !outOfFlow(k)) intrinsic(c, k, a, b);
                else continue;
                smn += a; smx += b; xmn = imax(xmn, a); xmx = imax(xmx, b); ++cnt;
            }
            if (row) { mx = smx + gap * imax(cnt - 1, 0); mn = wrap ? xmn : smn + gap * imax(cnt - 1, 0); }
            else { mx = xmx; mn = xmn; }
            mn += extra; mx += extra;
            if (s->maxWidth >= 0) { int m = Z(c, s->maxWidth) + extra; mx = imin(mx, m); mn = imin(mn, m); }
        }
        else {
            IW a;
            iwChildren(c, a, e);
            iwFlushLine(a);
            mn = a.mn + extra; mx = imax(a.mx, a.mn) + extra;
            if (s->maxWidth >= 0) { int m = Z(c, s->maxWidth) + extra; mx = imin(mx, m); mn = imin(mn, m); }
        }
        if (s->minWidth >= 0) { mn = imax(mn, Z(c, s->minWidth) + extra); mx = imax(mx, mn); }
    }
    e->iGen = c.gen; e->iMin = mn; e->iMax = mx;
}

int reserveBox(Ctx& c, const Style* s, Node* e) {
    // visibility:hidden прячет и фон с рамкой, не только текст. Иначе закрытые выпадающие
    // меню Википедии (opacity:0, visibility:hidden) ложились белыми плитами поверх статьи.
    if (s->hidden) return -1;
    bool hasBorder = s->bw[0] || s->bw[1] || s->bw[2] || s->bw[3];
    if (!s->bg && !hasBorder && !s->bgImg) return -1;
    if ((e->tag == T_BODY || e->tag == T_HTML) && !hasBorder && !s->bgImg) return -1;
    Item* it = push(c, IT_BOX);
    if (!it) return -1;
    it->bg = (e->tag == T_BODY || e->tag == T_HTML) ? 0 : s->bg;
    for (int i = 0; i < 4; ++i) {
        it->bw[i] = (u8)imin(Z(c, s->bw[i]) + (s->bw[i] && !Z(c, s->bw[i]) ? 1 : 0), 40);
        u32 col = s->bc[i] ? s->bc[i] : s->color;
        it->bc[i] = col;
    }
    it->radius = (i16)Z(c, s->radius);
    it->node = e;
    return c.L->n - 1;
}

void setBox(Ctx& c, int idx, int x, int y, int w, int h) {
    if (idx < 0) return;
    Item& it = c.L->items[idx];
    it.x = x; it.y = y; it.w = w; it.h = h;
}

void checkAnchor(Ctx& c, Node* e, int y) {
    if (!c.anchor || c.anchorY >= 0) return;
    if (e->id && !strcmp(e->id, c.anchor)) { c.anchorY = y; return; }
    if (e->tag == T_A) { const char* nm = e->attr("name"); if (nm && !strcmp(nm, c.anchor)) c.anchorY = y; }
}

void layoutFloat(Ctx& c, Flow& fl, Node* e) {
    const Style* s = e->style;
    int cbW = fl.w;
    int w;
    int first = c.L->n;
    int sw = specWidth(c, s, cbW);
    bool img = e->tag == T_IMG || e->tag == T_SVG;
    int h = 0;
    if (img) {
        int iw, ih;
        if (!imageBox(c, e, cbW, iw, ih)) return;
        int ml = Z(c, s->m[3]), mr = Z(c, s->m[1]), mt = Z(c, s->m[0]), mb = Z(c, s->m[2]);
        Item* it = push(c, IT_IMAGE);
        if (!it) return;
        it->x = ml; it->y = mt; it->w = iw; it->h = ih; it->img = e->imgIndex; it->node = e; it->link = c.link;
        w = iw + ml + mr; h = ih + mt + mb;
    } else {
        if (sw < 0) {
            int mn, mx; intrinsic(c, e, mn, mx);
            w = imin(imax(mn, imin(mx, cbW)), cbW);
        } else w = sw + hExtra(c, s) + hMargins(c, s);
        int mb;
        int saveBase = c.floatBase, saveNf = c.nf;
        c.floatBase = c.nf;
        Marker saveM = c.marker; c.marker.pending = false;
        int bh;
        if (s->display == D_TABLE) bh = layoutTable(c, e, 0, 0, w, true);
        else bh = layoutBlockBox(c, e, 0, 0, w, mb, true, w - hMargins(c, s));
        c.marker = saveM;
        c.floatBase = saveBase; c.nf = saveNf;
        h = bh;
    }

    int y = fl.open ? fl.y : fl.y + fl.pendMargin;
    int left, right;
    for (int guard = 0; guard < 50; ++guard) {
        availAt(c, y, imax(h, 1), fl.x, fl.w, left, right);
        if (right - left >= w || c.nf == c.floatBase) break;
        int ny = nextFloatEdge(c, y, imax(h, 1));
        if (ny <= y) break;
        y = ny;
    }
    int x = s->floatSide == 1 ? left : right - w;
    if (x < fl.x) x = fl.x;
    shiftItems(c, first, c.L->n, x, y);
    if (c.nf < 256) c.floats[c.nf++] = Float{ x, y, w, h, s->floatSide };

    if (fl.open) {
        int l2, r2; availAt(c, fl.y, 1, fl.x, fl.w, l2, r2);
        if (fl.lineX == 0) { fl.lineLeft = l2; fl.lineW = imax(r2 - l2, 1); }
    }
}

void atomNode(Ctx& c, Flow& fl, Node* e);

void blockChild(Ctx& c, Flow& fl, Node* k) {
    const Style* s = k->style;
    if (s->floatSide) { layoutFloat(c, fl, k); return; }
    finishLine(c, fl, false);

    if (isAtomTag(k)) {
        int mt = Z(c, s->m[0]);
        fl.y += imax(mt, fl.pendMargin);
        fl.pendMargin = 0;
        u8 saveAlign = fl.align;
        if (s->mAutoL && s->mAutoR) fl.align = A_CENTER;
        atomNode(c, fl, k);
        finishLine(c, fl, false);
        fl.align = saveAlign;
        fl.pendMargin = Z(c, s->m[2]);
        fl.firstLine = true;
        return;
    }
    int mt = Z(c, s->m[0]);

    int top;
    if (mt >= 0 && fl.pendMargin >= 0) top = fl.y + imax(mt, fl.pendMargin);
    else top = fl.y + mt + fl.pendMargin;
    if (s->clear) { int b = floatsBottom(c, s->clear); if (b > top) top = b; }
    fl.pendMargin = 0;
    int mb = 0;
    int h;
    if (s->display == D_TABLE || k->tag == T_TABLE) {
        int x = fl.x, w = fl.w;

        int l, r; availAt(c, top, 1, fl.x, fl.w, l, r);
        x = l; w = r - l;
        Node* tk = k;
        bool centerLegacy = fl.align == A_CENTER && !s->mAutoL;
        int first = c.L->n;
        h = layoutTable(c, tk, x, top, w, false);
        if (centerLegacy) {
            int tw = 0; for (int i = first; i < c.L->n; ++i) tw = imax(tw, c.L->items[i].x + c.L->items[i].w - x);
            if (tw < w) shiftItems(c, first, c.L->n, (w - tw) / 2, 0);
        }
        mb = Z(c, s->m[2]);
        h -= 0;
    } else {
        int x = fl.x, w = fl.w;
        if (s->overflow) { int l, r; availAt(c, top, 1, fl.x, fl.w, l, r); x = l; w = r - l; }
        h = layoutBlockBox(c, k, x, top - Z(c, s->m[0]), w, mb, false);
        h -= Z(c, s->m[0]);
    }
    fl.y = top + h;
    fl.pendMargin = mb;
    fl.firstLine = true;
}

void atomNode(Ctx& c, Flow& fl, Node* e) {
    const Style* s = e->style;
    int cbW = fl.w;
    int first = c.L->n;
    checkAnchor(c, e, fl.y);
    if (e->tag == T_IMG || e->tag == T_SVG || (e->tag == T_INPUT && !strcmp(inputType(e), "image"))) {
        int w, h;
        if (!imageBox(c, e, cbW, w, h)) {
            if (e->imgIndex >= 0 && e->imgIndex < c.page->nimg && c.page->imgs[e->imgIndex].state == IMG_FAIL) {
                const char* alt = e->attr("alt");
                if (alt && *alt) {
                    Node tmp; tmp.tag = T_TEXT; tmp.text = alt; tmp.textLen = (int)strlen(alt); tmp.style = e->style;
                    textNode(c, fl, &tmp);
                }
            }
            return;
        }
        int ml = Z(c, s->m[3]), mr = Z(c, s->m[1]), mt = Z(c, s->m[0]), mb = Z(c, s->m[2]);
        int bw = Z(c, s->bw[0]);
        if (bw) {
            Item* b = push(c, IT_BOX);
            if (b) { b->x = ml; b->y = mt; b->w = w + 2 * bw; b->h = h + 2 * bw; for (int i = 0; i < 4; ++i) { b->bw[i] = (u8)bw; b->bc[i] = s->bc[i] ? s->bc[i] : s->color; } }
        }
        Item* it = push(c, IT_IMAGE);
        if (!it) return;
        it->x = ml + bw; it->y = mt + bw; it->w = w; it->h = h; it->img = e->imgIndex; it->node = e; it->link = c.link;
        it->radius = (i16)Z(c, s->radius);
        if (e->tag == T_INPUT) it->kind = IT_IMAGE;
        placeAtom(c, fl, first, w + ml + mr + 2 * bw, h + mt + mb + 2 * bw, s->valign);
        return;
    }
    if (isAtomTag(e)) {
        CtlSize cs = controlSize(c, e, cbW);
        int ml = Z(c, s->m[3]), mr = Z(c, s->m[1] + 2);
        Item* it = push(c, IT_CONTROL);
        if (!it) return;
        it->x = ml; it->y = 0; it->w = cs.w; it->h = cs.h; it->node = e; it->face = ctlFace(c, s);
        it->color = s->color; it->bg = s->bg; it->link = c.link;
        it->radius = (i16)Z(c, s->radius >= 0 ? s->radius : 6);
        placeAtom(c, fl, first, cs.w + ml + mr, cs.h, s->valign, cs.base);
        return;
    }

    int sw = specWidth(c, s, cbW);
    int w;
    if (sw < 0) {
        int mn, mx; intrinsic(c, e, mn, mx);
        w = imin(imax(mn, imin(mx, cbW)), imax(cbW, mn));
    } else w = sw + hExtra(c, s) + hMargins(c, s);
    int saveBase = c.floatBase, saveNf = c.nf;
    c.floatBase = c.nf;
    Marker saveM = c.marker; c.marker.pending = false;
    Node* saveLink = c.link; u32 saveBg = c.inlineBg;
    c.inlineBg = 0;
    int mb, h;
    if (s->display == D_INLINE_TABLE) h = layoutTable(c, e, 0, 0, w, true);
    else h = layoutBlockBox(c, e, 0, 0, w, mb, true, w - hMargins(c, s));
    c.link = saveLink; c.inlineBg = saveBg;
    c.marker = saveM;
    c.floatBase = saveBase; c.nf = saveNf;

    int tw = 0, base = -1;
    for (int i = first; i < c.L->n; ++i) {
        const Item& it = c.L->items[i];
        tw = imax(tw, it.x + it.w);
        if (it.kind == IT_TEXT) base = imax(base, it.y + it.asc);
        else if (it.kind == IT_CONTROL) base = imax(base, it.y + it.h * 2 / 3);
    }
    if (sw < 0) w = imin(w, imax(tw + Z(c, s->m[1]) + Z(c, s->p[1]) + Z(c, s->bw[1]), 1));
    placeAtom(c, fl, first, w, h, s->valign, base >= 0 && base <= h ? base : -1);
}

void inlineNode(Ctx& c, Flow& fl, Node* e) {
    const Style* s = e->style;
    if (!s || s->display == D_NONE) return;
    if (++c.depth > 200) { --c.depth; return; }
    if (s->display == D_CONTENTS) { layoutChildren(c, fl, e); --c.depth; return; }
    if (s->floatSide) { layoutFloat(c, fl, e); --c.depth; return; }
    if (isBlockLevel(s)) { blockChild(c, fl, e); --c.depth; return; }
    if (e->tag == T_BR) { finishLine(c, fl, true); fl.pendingSpace = false; --c.depth; return; }
    if (isAtomTag(e) || s->display == D_INLINE_BLOCK || s->display == D_INLINE_TABLE) { atomNode(c, fl, e); --c.depth; return; }
    checkAnchor(c, e, fl.y);
    Node* saveLink = c.link;
    u32 saveBg = c.inlineBg;
    if (e->tag == T_A && e->hasAttr("href")) c.link = e;
    if (s->bg) c.inlineBg = s->bg;
    int padL = Z(c, s->p[3] + s->m[3] + s->bw[3]), padR = Z(c, s->p[1] + s->m[1] + s->bw[1]);
    if (padL > 0) {
        if (fl.pendingSpace && fl.open && fl.lineX > 0) { fl.lineX += ui::textWidth(faceOf(c, s), " ", 1); fl.pendingSpace = false; }
        if (!fl.open) openLine(c, fl, 1);
        fl.lineX += padL;
    }
    bool saveNowrap = fl.nowrapRun;
    if (s->ws == WS_NOWRAP) fl.nowrapRun = false;
    layoutChildren(c, fl, e);
    fl.nowrapRun = saveNowrap;
    if (padR > 0 && fl.open) fl.lineX += padR;
    c.link = saveLink;
    c.inlineBg = saveBg;
    --c.depth;
}

void layoutChildren(Ctx& c, Flow& fl, Node* e) {
    for (Node* k = e->first; k; k = k->next) {
        if (k->tag == T_TEXT) { textNode(c, fl, k); continue; }
        if (!k->isElement() || !k->style) continue;
        if (k->style->display == D_NONE) continue;
        if (k->style->display == D_CONTENTS) { layoutChildren(c, fl, k); continue; }
        if (outOfFlow(k)) { registerAbs(c, k, fl.open ? fl.x + fl.lineX : fl.x, fl.y); continue; }
        if (isBlockLevel(k->style) || k->style->floatSide) {
            if (++c.depth > 200) { --c.depth; continue; }
            blockChild(c, fl, k);
            --c.depth;
        }
        else inlineNode(c, fl, k);
    }
}

struct FItem {
    Node* n;
    bool text;
    int ml, mr, mt, mb;
    bool autoL, autoR;
    int basis;
    int minW, maxW;
    int w;
    int h;
    int first, last;
    int box;
    u8 grow, shrink, align;
};

int collectFlex(Node* e, FItem* out, int max, int n) {
    for (Node* k = e->first; k && n < max; k = k->next) {
        if (k->tag == T_TEXT) {
            if (!k->style || isWhiteText(k)) continue;
            FItem& it = out[n++]; it = FItem{}; it.n = k; it.text = true;
            continue;
        }
        if (!k->isElement() || !k->style || k->style->display == D_NONE) continue;
        if (k->style->display == D_CONTENTS) { n = collectFlex(k, out, max, n); continue; }
        if (outOfFlow(k)) continue;
        FItem& it = out[n++]; it = FItem{}; it.n = k;
    }
    return n;
}

int countFlex(Node* e) {
    int n = 0;
    for (Node* k = e->first; k; k = k->next) {
        if (k->isElement() && k->style && k->style->display == D_CONTENTS) n += countFlex(k);
        else ++n;
    }
    return n;
}

void flexPlace(Ctx& c, FItem& it, int w) {
    it.first = c.L->n;
    it.box = -1;
    if (it.text) {
        Flow f;
        f.c = &c; f.x = 0; f.w = imax(w, 1); f.y = 0; f.st = it.n->style; f.align = it.n->style->align;
        textNode(c, f, it.n);
        finishLine(c, f, false);
        it.h = f.y;
        it.last = c.L->n;
        return;
    }
    Node* k = it.n;
    const Style* s = k->style;
    Node* saveLink = c.link;
    if (k->tag == T_A && k->hasAttr("href")) c.link = k;
    if (k->tag == T_IMG || k->tag == T_SVG || (k->tag == T_INPUT && !strcmp(inputType(k), "image"))) {
        int iw, ih;
        if (imageBox(c, k, w, iw, ih)) {
            if (iw > w) { ih = ih * w / imax(iw, 1); iw = w; }
            Item* im = push(c, IT_IMAGE);
            if (im) { im->x = it.ml; im->y = it.mt; im->w = iw; im->h = ih; im->img = k->imgIndex; im->node = k; im->link = c.link; im->radius = (i16)Z(c, s->radius); }
            it.h = ih + it.mt + it.mb;
        } else it.h = 0;
    } else if (isAtomTag(k)) {
        CtlSize cs = controlSize(c, k, w);
        Item* ct = push(c, IT_CONTROL);
        if (ct) {
            ct->x = it.ml; ct->y = it.mt; ct->w = w; ct->h = cs.h; ct->node = k; ct->face = ctlFace(c, s);
            ct->color = s->color; ct->bg = s->bg; ct->link = c.link; ct->radius = (i16)Z(c, s->radius);
        }
        it.h = cs.h + it.mt + it.mb;
    } else {
        int saveBase = c.floatBase, saveNf = c.nf;
        c.floatBase = c.nf;
        Marker saveM = c.marker; c.marker.pending = false;
        u32 saveBg = c.inlineBg; c.inlineBg = 0;
        int mb = 0;
        if (s->display == D_TABLE || s->display == D_INLINE_TABLE) it.h = layoutTable(c, k, 0, 0, w + it.ml + it.mr, true);
        else { it.h = layoutBlockBox(c, k, 0, 0, w + it.ml + it.mr, mb, true, w); it.h += mb; }
        c.marker = saveM; c.inlineBg = saveBg;
        c.floatBase = saveBase; c.nf = saveNf;
        if (c.L->n > it.first && c.L->items[it.first].kind == IT_BOX && c.L->items[it.first].node == k) it.box = it.first;
    }
    c.link = saveLink;
    it.last = c.L->n;
}

void gridLayout(Ctx& c, Flow& fl, Node* e) {
    const Style* cs = e->style;
    int cap = countFlex(e);
    if (!cap) return;
    FItem* items = static_cast<FItem*>(c.L->arena.alloc(sizeof(FItem) * (u64)cap));
    int* place = static_cast<int*>(c.L->arena.alloc(sizeof(int) * 3 * (u64)cap));
    if (!items || !place) return;
    int n = collectFlex(e, items, cap, 0);
    int avail = fl.w;
    int gap = Z(c, cs->gapCol), rgap = Z(c, cs->gapRow);

    int cols, colW[24], colX[24];
    const GridTracks* tr = gridTracks(cs->gridTracks);
    if (tr) {
        cols = tr->n;
        int fixed = gap * (cols - 1);
        float fr = 0;
        for (int k = 0; k < cols; ++k) {
            const GridTrack& t = tr->t[k];
            if (t.kind == GT_PX) { colW[k] = Z(c, (int)t.v); fixed += colW[k]; }
            else if (t.kind == GT_PCT) { colW[k] = (int)(avail * t.v / 100); fixed += colW[k]; }
            else { colW[k] = 0; fr += t.kind == GT_FR ? t.v : 1; }
        }
        int rest = imax(avail - fixed, 0);
        for (int k = 0; k < cols; ++k) {
            const GridTrack& t = tr->t[k];
            if (t.kind != GT_FR && t.kind != GT_AUTO) continue;
            float f = t.kind == GT_FR ? t.v : 1;
            colW[k] = fr > 0 ? (int)(rest * f / fr) : 0;
            if (t.mn > 0) colW[k] = imax(colW[k], Z(c, (int)t.mn));
        }
    } else {
        cols = cs->gridCols;
        if (cs->gridMin > 0) { int mw = Z(c, cs->gridMin); cols = imax((avail + gap) / imax(mw + gap, 1), 1); }
        if (cols <= 0) cols = 1;
        if (cols > 24) cols = 24;
        int w = imax((avail - gap * (cols - 1)) / cols, 1);
        for (int k = 0; k < cols; ++k) colW[k] = w;
    }
    for (int k = 0, x = 0; k < cols; ++k) { colX[k] = x; x += colW[k] + gap; }

    int row = 0, col = 0;
    for (int i = 0; i < n; ++i) {
        int start = 0, span = 1;
        if (!items[i].text) {
            const Style* s = items[i].n->style;
            int a = s->gcStart, b = s->gcEnd;
            if (a < 0) a = cols + 2 + a;
            if (b < 0) b = cols + 2 + b;
            if (s->gcSpan) span = s->gcSpan;
            if (a > 0 && b > a) span = b - a;
            if (a > 0) start = a;
            else if (b > 1) start = imax(b - span, 1);
        }
        if (span > cols) span = cols;
        if (start > 0) {
            int c0 = imin(start - 1, cols - span);
            if (c0 < col) ++row;
            col = c0;
        } else if (col + span > cols) { ++row; col = 0; }
        place[i * 3] = row; place[i * 3 + 1] = col; place[i * 3 + 2] = span;
        col += span;
        if (col >= cols) { ++row; col = 0; }
    }
    int rows = col ? row + 1 : row;
    if (rows <= 0) return;
    int* rowH = static_cast<int*>(c.L->arena.alloc(sizeof(int) * (u64)rows));
    if (!rowH) return;
    for (int r = 0; r < rows; ++r) rowH[r] = 0;

    for (int i = 0; i < n; ++i) {
        FItem& it = items[i];
        int c0 = place[i * 3 + 1], sp = place[i * 3 + 2];
        int w = colX[c0 + sp - 1] + colW[c0 + sp - 1] - colX[c0];
        if (it.text) { it.ml = it.mr = it.mt = it.mb = 0; it.align = cs->alignItems; }
        else {
            const Style* s = it.n->style;
            it.ml = Z(c, s->m[3]); it.mr = Z(c, s->m[1]); it.mt = Z(c, s->m[0]); it.mb = Z(c, s->m[2]);
            it.align = s->alignSelf != 255 ? s->alignSelf : cs->alignItems;
        }
        flexPlace(c, it, imax(w - it.ml - it.mr, 1));
        rowH[place[i * 3]] = imax(rowH[place[i * 3]], it.h);
    }
    int* rowY = static_cast<int*>(c.L->arena.alloc(sizeof(int) * (u64)rows));
    if (!rowY) return;
    for (int r = 0, y = 0; r < rows; ++r) { rowY[r] = y; y += rowH[r] + rgap; }
    for (int i = 0; i < n; ++i) {
        FItem& it = items[i];
        int r = place[i * 3], c0 = place[i * 3 + 1];
        int dy = 0;
        if (it.align == 2) dy = (rowH[r] - it.h) / 2;
        else if (it.align == 3) dy = rowH[r] - it.h;
        else if (it.align == 0 && it.box >= 0 && it.n->style->height < 0) {
            int grow = rowH[r] - it.h;
            if (grow > 0) c.L->items[it.box].h += grow;
        }
        shiftItems(c, it.first, it.last, fl.x + colX[c0], fl.y + rowY[r] + dy);
    }
    fl.y += rowY[rows - 1] + rowH[rows - 1];
}

void flexRow(Ctx& c, Flow& fl, Node* e) {
    const Style* cs = e->style;
    if (cs->grid) { gridLayout(c, fl, e); return; }
    int cap = countFlex(e);
    if (!cap) return;
    FItem* items = static_cast<FItem*>(c.L->arena.alloc(sizeof(FItem) * (u64)cap));
    if (!items) return;
    int n = collectFlex(e, items, cap, 0);
    int avail = fl.w;
    int gap = Z(c, cs->gapCol), rgap = Z(c, cs->gapRow);
    bool wrap = cs->flexWrap;

    int gridW = -1;
    if (cs->grid) {
        int cols = cs->gridCols;
        if (cs->gridMin > 0) { int mw = Z(c, cs->gridMin); cols = imax((avail + gap) / imax(mw + gap, 1), 1); }
        if (cols <= 0) cols = 1;
        gridW = imax((avail - gap * (cols - 1)) / cols, 1);
        wrap = true;
    }
    for (int i = 0; i < n; ++i) {
        FItem& it = items[i];
        if (it.text) {
            IW a; iwText(c, a, it.n); iwFlushLine(a);
            it.basis = imax(a.mx, a.mn); it.minW = a.mn; it.maxW = 1 << 28;
            it.grow = 0; it.shrink = 1; it.align = cs->alignItems;
        } else {
            const Style* s = it.n->style;
            it.ml = Z(c, s->m[3]); it.mr = Z(c, s->m[1]); it.mt = Z(c, s->m[0]); it.mb = Z(c, s->m[2]);
            it.autoL = s->mAutoL; it.autoR = s->mAutoR;
            int extra = hExtra(c, s);
            int mn, mx;
            if (isAtomTag(it.n)) {
                if (it.n->tag == T_IMG || it.n->tag == T_SVG) { int iw, ih; imageBox(c, it.n, avail, iw, ih); mn = mx = iw; }
                else { CtlSize z = controlSize(c, it.n, avail); mn = mx = z.w; }
                if (it.n->tag == T_INPUT && isTextInput(it.n)) mn = imin(mn, Z(c, 60));
            } else {
                intrinsic(c, it.n, mn, mx);
                mn -= it.ml + it.mr; mx -= it.ml + it.mr;
            }
            int sw = specWidth(c, s, avail);
            if (s->basisPct) it.basis = pctOf(avail, s->basisPct);
            else if (s->basis >= 0) it.basis = Z(c, s->basis) + (s->borderBox ? 0 : extra);
            else if (sw >= 0) it.basis = sw + extra;
            else it.basis = mx;
            if (s->widthPct && s->widthAdd) it.basis += Z(c, s->widthAdd);
            it.minW = s->minWidth >= 0 ? Z(c, s->minWidth) : (s->overflow ? 0 : imin(mn, sw >= 0 ? sw + extra : mn));
            it.maxW = s->maxWidth >= 0 ? Z(c, s->maxWidth) + (s->borderBox ? 0 : extra) : (s->maxWidthPct ? pctOf(avail, s->maxWidthPct) : (1 << 28));
            it.grow = s->grow; it.shrink = s->shrink;
            it.align = s->alignSelf != 255 ? s->alignSelf : cs->alignItems;
        }
        if (gridW > 0) { it.basis = gridW - it.ml - it.mr; it.grow = 0; it.shrink = 0; it.minW = 0; }
        if (it.basis > it.maxW) it.basis = it.maxW;
        if (it.basis < 0) it.basis = 0;
        it.w = it.basis;
    }
    int y = fl.y;
    int i = 0;
    while (i < n) {
        int j = i, used = 0;
        while (j < n) {
            int outer = items[j].basis + items[j].ml + items[j].mr + (j > i ? gap : 0);
            if (wrap && j > i && used + outer > avail) break;
            used += outer;
            ++j;
        }
        int free = avail - used;
        int nAuto = 0, sumGrow = 0;
        i64 sumShrink = 0;
        for (int k = i; k < j; ++k) { nAuto += items[k].autoL + items[k].autoR; sumGrow += items[k].grow; sumShrink += (i64)items[k].shrink * imax(items[k].basis, 1); }
        if (free > 0 && sumGrow > 0) {
            int left = free;
            for (int k = i; k < j; ++k) if (items[k].grow) {
                int add = (int)((i64)free * items[k].grow / sumGrow);
                int nw = imin(items[k].basis + add, items[k].maxW);
                left -= nw - items[k].w;
                items[k].w = nw;
            }
            free = imax(left, 0);
        } else if (free < 0 && sumShrink > 0) {
            int deficit = -free;
            for (int k = i; k < j; ++k) {
                int cut = (int)((i64)deficit * items[k].shrink * imax(items[k].basis, 1) / sumShrink);
                items[k].w = imax(items[k].basis - cut, items[k].minW);
            }
            free = 0;
        }

        int x0 = 0, extraGap = 0, autoShare = 0;
        if (free > 0 && nAuto) autoShare = free / nAuto;
        else if (free > 0) {
            int cnt = j - i;
            switch (cs->justify) {
                case 1: x0 = free / 2; break;
                case 2: x0 = free; break;
                case 3: extraGap = cnt > 1 ? free / (cnt - 1) : 0; break;
                case 4: extraGap = free / cnt; x0 = extraGap / 2; break;
                case 5: extraGap = free / (cnt + 1); x0 = extraGap; break;
                default: break;
            }
            if (!cs->justify && fl.align == A_CENTER && cs->display == D_INLINE_BLOCK) {}
        }
        int lineH = 0;
        int x = x0;
        for (int k = i; k < j; ++k) {
            FItem& it = items[k];
            if (it.autoL) x += autoShare;
            flexPlace(c, it, it.w);
            int itemX = x;
            x += it.ml + it.w + it.mr + gap + extraGap;
            if (it.autoR) x += autoShare;
            lineH = imax(lineH, it.h);
            it.mt = itemX;
        }
        if (cs->height >= 0 && j - i > 0 && !wrap) lineH = imax(lineH, Z(c, cs->height) - Z(c, cs->p[0] + cs->p[2]));
        for (int k = i; k < j; ++k) {
            FItem& it = items[k];
            int dy = 0;
            u8 al = it.align;
            if (al == 2) dy = (lineH - it.h) / 2;
            else if (al == 3) dy = lineH - it.h;
            else if (al == 0 && it.box >= 0) {
                Item& b = c.L->items[it.box];
                const Style* s = it.n->style;
                int grow = lineH - it.h;
                if (grow > 0 && s->height < 0) b.h += grow;
            }
            shiftItems(c, it.first, it.last, fl.x + it.mt, y + dy);
        }
        y += lineH + (j < n ? rgap : 0);
        i = j;
    }
    fl.y = y;
}

void flexColumn(Ctx& c, Flow& fl, Node* e) {
    const Style* cs = e->style;
    int gap = Z(c, cs->gapRow);
    bool first = true;
    for (Node* k = e->first; k; k = k->next) {
        if (k->tag == T_TEXT) {
            if (isWhiteText(k)) continue;
            textNode(c, fl, k); finishLine(c, fl, false);
            first = false;
            continue;
        }
        if (!k->isElement() || !k->style || k->style->display == D_NONE) continue;
        if (outOfFlow(k)) continue;   // уже записан в registerAbs, верстается отдельно
        const Style* s = k->style;
        if (!first) fl.y += gap;
        first = false;
        u8 al = s->alignSelf != 255 ? s->alignSelf : cs->alignItems;
        int sw = specWidth(c, s, fl.w);
        if ((al == 2 || al == 3) && !isAtomTag(k)) {
            int mn, mx; intrinsic(c, k, mn, mx);
            int w = sw >= 0 ? sw + hExtra(c, s) + hMargins(c, s) : imin(imax(mn, mx), fl.w);
            int x = fl.x + (al == 2 ? (fl.w - w) / 2 : fl.w - w);
            int mb = 0;
            int saveBase = c.floatBase; c.floatBase = c.nf;
            int h = s->display == D_TABLE ? layoutTable(c, k, x, fl.y, w, true) : layoutBlockBox(c, k, x, fl.y, w, mb, true, w - hMargins(c, s));
            c.floatBase = saveBase;
            fl.y += h + mb;
            continue;
        }
        if (isAtomTag(k)) {
            finishLine(c, fl, false);
            u8 saveAlign = fl.align;
            if (al == 2) fl.align = A_CENTER; else if (al == 3) fl.align = A_RIGHT;
            atomNode(c, fl, k);
            finishLine(c, fl, false);
            fl.align = saveAlign;
            continue;
        }
        int mb = 0;
        int saveBase = c.floatBase; c.floatBase = c.nf;
        int h = s->display == D_TABLE ? layoutTable(c, k, fl.x, fl.y, fl.w, false) : layoutBlockBox(c, k, fl.x, fl.y, fl.w, mb, false);
        c.floatBase = saveBase;
        fl.y += h + mb;
    }
}

int layoutBlockBox(Ctx& c, Node* e, int x, int y, int cbW, int& outMb, bool atom, int forcedW) {
    const Style* s = e->style;
    checkAnchor(c, e, y);
    int ml = Z(c, s->m[3]), mr = Z(c, s->m[1]), mt = Z(c, s->m[0]), mb = Z(c, s->m[2]);
    int bl = Z(c, s->bw[3]), br = Z(c, s->bw[1]), bt = Z(c, s->bw[0]), bb = Z(c, s->bw[2]);
    if (s->bw[3] && !bl) bl = 1;
    if (s->bw[1] && !br) br = 1;
    if (s->bw[0] && !bt) bt = 1;
    if (s->bw[2] && !bb) bb = 1;
    int pl = Z(c, s->p[3]), pr = Z(c, s->p[1]), pt = Z(c, s->p[0]), pb = Z(c, s->p[2]);
    int cw;
    int sw = forcedW >= 0 ? forcedW - (bl + br + pl + pr) : specWidth(c, s, cbW);
    if (sw >= 0 && forcedW < 0) sw = clampW(c, s, sw, cbW);
    if (sw < 0) {
        cw = cbW - ml - mr - bl - br - pl - pr;
        int cl = clampW(c, s, cw, cbW);
        if (cl < cw) {
            int extra = cw - cl;
            if (s->mAutoL && s->mAutoR) ml += extra / 2;
            else if (s->mAutoL) ml += extra;
            cw = cl;
        }
    } else {
        cw = sw;
        int extra = cbW - ml - mr - bl - br - pl - pr - cw;
        if (extra > 0 && forcedW < 0) {
            if (s->mAutoL && s->mAutoR) ml += extra / 2;
            else if (s->mAutoL) ml += extra;
        }
    }
    if (cw < 0) cw = 0;
    int firstItem = c.L->n;
    bool isCb = s->position != 0 && c.ncb < 64;
    if (isCb) c.cbs[c.ncb++] = Ctx::CBox{ x + ml + bl, y + mt + bt, cw + pl + pr, c.nabs };
    u8 savedLayer = c.layer;
    if (s->position) c.layer = (u8)imax(c.layer, imin(imax(s->zIndex, 0), 250) + 1);
    int box = reserveBox(c, s, e);
    bool clip = s->overflow && s->height >= 0;
    if (clip) { Item* it = push(c, IT_CLIP); if (it) { it->x = x + ml; it->y = y + mt; it->w = cw + bl + br + pl + pr; it->h = Z(c, s->height) + bt + bb + pt + pb; } }
    Flow fl;
    fl.c = &c;
    fl.x = x + ml + bl + pl;
    fl.w = cw;
    fl.y = y + mt + bt + pt;
    fl.align = s->align;
    fl.indent = s->textIndent;
    fl.st = s;
    int contentTop = fl.y;

    if (s->display == D_LIST_ITEM && e->tag != T_SUMMARY) {
        c.marker.pending = true;
        c.marker.style = s->listStyle;
        c.marker.x = fl.x;
        c.marker.f = faceOf(c, s);
        c.marker.color = s->color;
        if (s->listInside && s->listStyle != L_NONE) { c.marker.x = fl.x + Z(c, 24); fl.indent += 24; }
    }
    int saveBase = c.floatBase, saveNf = c.nf;
    bool bfc = atom || s->overflow || s->display == D_TABLE_CELL || s->display == D_FLEX || s->flexBox || e->tag == T_HTML;
    if (bfc) c.floatBase = c.nf;

    if ((e->tag == T_OL || e->tag == T_UL || e->tag == T_MENU) && !s->flexBox) {
        int num = 1;
        if (const char* st = e->attr("start")) { int v = 0; bool neg = false; if (*st == '-') { neg = true; ++st; } while (*st >= '0' && *st <= '9') v = v * 10 + (*st++ - '0'); num = neg ? -v : v; }
        bool rev = e->hasAttr("reversed");
        if (rev && !e->attr("start")) { num = 0; for (Node* k = e->first; k; k = k->next) if (k->style && k->style->display == D_LIST_ITEM) ++num; }
        for (Node* k = e->first; k; k = k->next) {
            if (k->tag == T_TEXT) { textNode(c, fl, k); continue; }
            if (!k->isElement() || !k->style || k->style->display == D_NONE) continue;
            if (outOfFlow(k)) { registerAbs(c, k, fl.x, fl.y); continue; }
            if (k->style->display == D_LIST_ITEM) {
                if (const char* v = k->attr("value")) { int x2 = 0; while (*v >= '0' && *v <= '9') x2 = x2 * 10 + (*v++ - '0'); num = x2; }
                c.marker.num = num;
                num += rev ? -1 : 1;

                Marker save = c.marker;
                (void)save;
                if (k->style->floatSide) { layoutFloat(c, fl, k); continue; }
                int nm = c.marker.num;
                finishLine(c, fl, false);
                int mt2 = Z(c, k->style->m[0]);
                int top = fl.y + (mt2 >= 0 && fl.pendMargin >= 0 ? imax(mt2, fl.pendMargin) : mt2 + fl.pendMargin);
                fl.pendMargin = 0;
                int mb2;
                c.marker.num = nm;
                int h = layoutBlockBox(c, k, fl.x, top - mt2, fl.w, mb2, false);
                fl.y = top + h - mt2;
                fl.pendMargin = mb2;
                continue;
            }
            if (isBlockLevel(k->style)) blockChild(c, fl, k);
            else inlineNode(c, fl, k);
        }
    } else if (s->flexBox && (!s->flexCol || s->grid)) {
        for (Node* k = e->first; k; k = k->next) if (k->isElement() && outOfFlow(k) && k->style->display != D_NONE) registerAbs(c, k, fl.x, fl.y);
        flexRow(c, fl, e);
    } else if (s->flexBox) {
        for (Node* k = e->first; k; k = k->next) if (k->isElement() && outOfFlow(k) && k->style->display != D_NONE) registerAbs(c, k, fl.x, fl.y);
        flexColumn(c, fl, e);
    } else if (s->display == D_TABLE_ROW || s->display == D_TABLE_GROUP) {
        layoutChildren(c, fl, e);
    } else {
        int saveNum = c.marker.num; (void)saveNum;
        layoutChildren(c, fl, e);
    }
    finishLine(c, fl, false);
    if (s->display == D_LIST_ITEM && c.marker.pending) {
        const Face* f = c.marker.f;
        emitMarker(c, contentTop + ui::ascent(f));
    }
    int contentH = fl.y - contentTop;
    if (!atom || true) contentH += 0;
    if (bfc) {
        int fb = floatsBottom(c, 3) - contentTop;
        if (fb > contentH) contentH = fb;
        c.floatBase = saveBase; c.nf = saveNf;
    }

    if (fl.pendMargin > 0 && (bt || pb || bfc)) contentH += fl.pendMargin;
    else if (fl.pendMargin > 0) mb = imax(mb, fl.pendMargin);
    if (s->height >= 0) {
        int hh = Z(c, s->height);
        if (s->borderBox) hh -= pt + pb + bt + bb;
        if (clip) contentH = imax(hh, 0);
        else contentH = imax(contentH, hh);
    }
    if (s->minHeight >= 0) contentH = imax(contentH, Z(c, s->minHeight) - (s->borderBox ? pt + pb + bt + bb : 0));
    int boxH = bt + pt + contentH + pb + bb;
    setBox(c, box, x + ml, y + mt, bl + pl + cw + pr + br, boxH);
    if (isCb) {
        int level = c.ncb - 1;
        layoutAbsolute(c, level, pt + contentH + pb);
        // Свёрстанные убираем, а записи внешних блоков (fixed) оставляем.
        int keep = c.cbs[level].first;
        for (int i = keep; i < c.nabs; ++i) if (c.abs[i].cb < level) c.abs[keep++] = c.abs[i];
        c.nabs = keep;
        --c.ncb;
    }
    if (clip) push(c, IT_UNCLIP);
    c.layer = savedLayer;
    if (s->position == 1 || s->position == 4 || s->tx || s->ty) {
        int dx = 0, dy = 0;
        if (s->position == 1 || s->position == 4) {
            int L = insetPx(c, s, 3, cbW), R = insetPx(c, s, 1, cbW), T = insetPx(c, s, 0, 0), B = insetPx(c, s, 2, 0);
            if (L != INSET_AUTO) dx = L; else if (R != INSET_AUTO) dx = -R;
            if (s->position == 1) { if (T != INSET_AUTO) dy = T; else if (B != INSET_AUTO) dy = -B; }
        }
        int bwTotal = bl + pl + cw + pr + br;
        dx += (s->txPct & 1) ? bwTotal * s->tx / 100 : Z(c, s->tx);
        dy += (s->txPct & 2) ? boxH * s->ty / 100 : Z(c, s->ty);
        if (dx || dy) shiftItems(c, firstItem, c.L->n, dx, dy);
    }
    outMb = mb;
    return mt + boxH;
}

void layoutAbsolute(Ctx& c, int level, int cbH) {
    Ctx::CBox cb = c.cbs[level];
    for (int i = cb.first; i < c.nabs; ++i) {
        if (c.abs[i].cb != level) continue;
        Node* e = c.abs[i].e;
        const Style* s = e->style;
        const Item& mark = c.L->items[c.abs[i].mark];
        if (!s || s->display == D_NONE) continue;
        int L = insetPx(c, s, 3, cb.w), R = insetPx(c, s, 1, cb.w), T = insetPx(c, s, 0, cbH), B = insetPx(c, s, 2, cbH);
        int ml = Z(c, s->m[3]), mr = Z(c, s->m[1]);
        int extras = hExtra(c, s);
        int sw = specWidth(c, s, cb.w);
        int bw;
        if (sw >= 0) bw = clampW(c, s, sw, cb.w) + extras;
        else if (L != INSET_AUTO && R != INSET_AUTO) bw = imax(cb.w - L - R - ml - mr, 0);
        else {
            int mn, mx; intrinsic(c, e, mn, mx);
            mn -= ml + mr; mx -= ml + mr;
            int avail = cb.w - (L != INSET_AUTO ? L : 0) - (R != INSET_AUTO ? R : 0) - ml - mr;
            bw = imax(imin(mx, imax(avail, 0)), mn);
        }
        if (bw < 0) bw = 0;
        int x = L != INSET_AUTO ? cb.x + L : R != INSET_AUTO ? cb.x + cb.w - R - bw - ml - mr : mark.x;
        int y = T != INSET_AUTO ? cb.y + T : mark.y;
        int first = c.L->n;
        int saveNf = c.nf, saveBase = c.floatBase;
        int mb;
        int h = layoutBlockBox(c, e, x, y, cb.w, mb, true, bw);
        c.nf = saveNf; c.floatBase = saveBase;
        if (T == INSET_AUTO && B != INSET_AUTO) {
            int dy = cb.y + cbH - B - (y + h + mb);
            if (dy) shiftItems(c, first, c.L->n, 0, dy);
        }
    }
}

struct Cell { Node* n; int row, col, rs, cs; int box; int first, last; int h; };

struct TableInfo {
    Node* rows[2048];
    Node* rowGroup[2048];
    int nrows = 0;
    Node* caps[4];
    int ncap = 0;
};

void collectRows(TableInfo& t, Node* e, int depth) {
    for (Node* k = e->first; k; k = k->next) {
        if (!k->isElement() || !k->style || k->style->display == D_NONE) continue;
        u8 d = k->style->display;
        if (d == D_TABLE_ROW) { if (t.nrows < 2048) { t.rowGroup[t.nrows] = e; t.rows[t.nrows++] = k; } }
        else if (d == D_TABLE_CAPTION) { if (t.ncap < 4) t.caps[t.ncap++] = k; }
        else if (d == D_TABLE || d == D_INLINE_TABLE) continue;
        else if (depth < 4) collectRows(t, k, depth + 1);
    }
}

int collectCells(Node* row, Node** out, int max) {
    int n = 0;
    for (Node* k = row->first; k && n < max; k = k->next) {
        if (!k->isElement() || !k->style || k->style->display == D_NONE) continue;
        if (k->style->display == D_TABLE_CELL) out[n++] = k;
        else if (k->style->display != D_TABLE_ROW) {
            for (Node* q = k->first; q && n < max; q = q->next)
                if (q->isElement() && q->style && q->style->display == D_TABLE_CELL) out[n++] = q;
        }
    }
    return n;
}

int attrNum(const Node* e, const char* a, int def) {
    const char* v = e->attr(a);
    if (!v) return def;
    while (*v == ' ') ++v;
    if (*v < '0' || *v > '9') return def;
    int x = 0; while (*v >= '0' && *v <= '9') { x = x * 10 + (*v - '0'); if (x > 100000) break; ++v; }
    return x;
}

struct TableGrid {
    TableInfo info;
    Cell cells[4096];
    int ncells = 0;
    int ncols = 0;
    int nrows = 0;
    int rowY[2049];
    int rowH[2048];
    int rowBox[2048];
};

void buildGrid(TableGrid& g, Node* t) {
    collectRows(g.info, t, 0);
    g.nrows = g.info.nrows;

    static u8 occ[256][64];
    int R = g.nrows < 256 ? g.nrows : 256;
    for (int r = 0; r < R; ++r) for (int q = 0; q < 64; ++q) occ[r][q] = 0;
    Node* cs[64];
    for (int r = 0; r < g.nrows; ++r) {
        int n = collectCells(g.info.rows[r], cs, 64);
        int col = 0;
        for (int i = 0; i < n && g.ncells < 4096; ++i) {
            while (r < R && col < 64 && occ[r][col]) ++col;
            if (col >= 64) break;
            int colspan = attrNum(cs[i], "colspan", 1), rowspan = attrNum(cs[i], "rowspan", 1);
            if (colspan < 1) colspan = 1;
            if (colspan > 64 - col) colspan = 64 - col;
            if (rowspan < 1) rowspan = 1;
            if (rowspan > g.nrows - r) rowspan = g.nrows - r;
            Cell& c = g.cells[g.ncells++];
            c.n = cs[i]; c.row = r; c.col = col; c.rs = rowspan; c.cs = colspan; c.box = -1; c.h = 0;
            for (int rr = r; rr < r + rowspan && rr < R; ++rr) for (int cc = col; cc < col + colspan; ++cc) occ[rr][cc] = 1;
            col += colspan;
            if (col > g.ncols) g.ncols = col;
        }
    }
}

int cellPadAttr(const Node* t) { return attrNum(t, "cellpadding", -1); }

int spacingOf(Ctx& c, const Node* t) {
    const Style* s = t->style;
    if (s->collapse) return 0;
    int sp = attrNum(t, "cellspacing", -1);
    if (sp >= 0) return Z(c, sp);
    if (s->spacing >= 0) return Z(c, s->spacing);
    return Z(c, 2);
}

void cellExtras(Ctx& c, const Node* t, const Node* cell, int& padH, int& bord) {
    int cp = cellPadAttr(t);
    const Style* s = cell->style;
    if (cp >= 0) padH = 2 * Z(c, cp);
    else padH = Z(c, s->p[1] + s->p[3]);
    bord = Z(c, s->bw[1] + s->bw[3]);
    if (!bord && attrNum(t, "border", 0) > 0) bord = 2;
}

void columnWidths(Ctx& c, TableGrid& g, Node* t, int* cmin, int* cmax, int* cfix, int* cpct) {
    for (int i = 0; i < g.ncols; ++i) { cmin[i] = 0; cmax[i] = 0; cfix[i] = -1; cpct[i] = 0; }
    for (int pass = 0; pass < 2; ++pass) {
        for (int i = 0; i < g.ncells; ++i) {
            Cell& cl = g.cells[i];
            if ((cl.cs == 1) != (pass == 0)) continue;
            int padH, bord; cellExtras(c, t, cl.n, padH, bord);
            int mn, mx;
            IW a;
            iwChildren(c, a, cl.n);
            iwFlushLine(a);
            mn = a.mn; mx = imax(a.mx, a.mn);
            const Style* s = cl.n->style;
            if (s->ws == WS_NOWRAP) mn = mx;
            mn += padH + bord; mx += padH + bord;
            int fixed = -1;
            if (s->width >= 0 && !s->widthPct) { fixed = Z(c, s->width) + (s->borderBox ? 0 : padH + bord); mn = imax(mn, fixed); mx = imax(mn, fixed); }
            if (pass == 0) {
                cmin[cl.col] = imax(cmin[cl.col], mn);
                cmax[cl.col] = imax(cmax[cl.col], mx);
                if (fixed >= 0) cfix[cl.col] = imax(cfix[cl.col], fixed);
                if (s->widthPct) cpct[cl.col] = imax(cpct[cl.col], (int)s->widthPct);
            } else {
                int smn = 0, smx = 0;
                for (int k = cl.col; k < cl.col + cl.cs; ++k) { smn += cmin[k]; smx += cmax[k]; }
                if (mn > smn) { int d = (mn - smn) / cl.cs + 1; for (int k = cl.col; k < cl.col + cl.cs; ++k) cmin[k] += d; }
                if (mx > smx) { int d = (mx - smx) / cl.cs + 1; for (int k = cl.col; k < cl.col + cl.cs; ++k) cmax[k] += d; }
            }
        }
    }
    for (int i = 0; i < g.ncols; ++i) {
        if (cmax[i] < cmin[i]) cmax[i] = cmin[i];
        if (cfix[i] >= 0) cmax[i] = imax(cmin[i], cfix[i]);
    }
}

TableGrid* g_gridPool[8];
int g_gridDepth = 0;

TableGrid* gridAlloc() {
    if (g_gridDepth >= 8) return nullptr;
    if (!g_gridPool[g_gridDepth]) g_gridPool[g_gridDepth] = static_cast<TableGrid*>(heap::kmalloc(sizeof(TableGrid)));
    TableGrid* g = g_gridPool[g_gridDepth];
    if (!g) return nullptr;
    ++g_gridDepth;
    g->info.nrows = 0; g->info.ncap = 0; g->ncells = 0; g->ncols = 0; g->nrows = 0;
    return g;
}
void gridFree() { if (g_gridDepth) --g_gridDepth; }

void tableIntrinsic(Ctx& c, Node* t, int& mn, int& mx) {
    TableGrid* g = gridAlloc();
    mn = mx = 0;
    if (!g) return;
    buildGrid(*g, t);
    int cmin[64], cmax[64], cfix[64], cpct[64];
    columnWidths(c, *g, t, cmin, cmax, cfix, cpct);
    int sp = spacingOf(c, t);
    for (int i = 0; i < g->ncols; ++i) { mn += cmin[i]; mx += cmax[i]; }
    int extra = sp * (g->ncols + 1) + hExtra(c, t->style);
    mn += extra; mx += extra;
    const Style* s = t->style;
    if (s->width >= 0 && !s->widthPct) { int w = Z(c, s->width); mx = imax(mn, w); mn = imax(mn, imin(w, mn)); }
    gridFree();
}

int layoutTable(Ctx& c, Node* t, int x, int y, int cbW, bool atom) {
    const Style* s = t->style;
    TableGrid* gp = gridAlloc();
    if (!gp) return 0;
    TableGrid& g = *gp;
    buildGrid(g, t);
    checkAnchor(c, t, y);
    int ml = Z(c, s->m[3]), mr = Z(c, s->m[1]), mt = Z(c, s->m[0]), mb = Z(c, s->m[2]);
    int bl = Z(c, s->bw[3]), br = Z(c, s->bw[1]), bt = Z(c, s->bw[0]), bb = Z(c, s->bw[2]);
    if (s->bw[3] && !bl) bl = 1;
    if (s->bw[1] && !br) br = 1;
    if (s->bw[0] && !bt) bt = 1;
    if (s->bw[2] && !bb) bb = 1;
    int pl = Z(c, s->p[3]), pr = Z(c, s->p[1]), pt = Z(c, s->p[0]), pb = Z(c, s->p[2]);
    int sp = spacingOf(c, t);
    int cmin[64], cmax[64], cfix[64], cpct[64];
    columnWidths(c, g, t, cmin, cmax, cfix, cpct);
    int nc = imax(g.ncols, 1);
    int smin = 0, smax = 0;
    for (int i = 0; i < g.ncols; ++i) { smin += cmin[i]; smax += cmax[i]; }
    int avail = cbW - ml - mr - bl - br - pl - pr - sp * (nc + 1);
    int spec = -1;
    if (s->widthPct) spec = pctOf(cbW - ml - mr, s->widthPct) - bl - br - pl - pr - sp * (nc + 1);
    else if (s->width >= 0) spec = Z(c, s->width) - (s->borderBox || true ? bl + br + pl + pr + sp * (nc + 1) : 0);
    if (spec >= 0 && spec > avail && !atom) spec = imax(avail, smin);
    int W;
    if (spec >= 0) W = imax(spec, smin);
    else W = imax(smin, imin(smax, avail));
    int colW[64];
    if (g.ncols) {
        for (int i = 0; i < g.ncols; ++i) if (cpct[i]) { int pw = W * cpct[i] / 100; if (pw > cmin[i]) { cmin[i] = pw; cmax[i] = imax(cmax[i], pw); } }
        smin = 0; smax = 0;
        for (int i = 0; i < g.ncols; ++i) { smin += cmin[i]; smax += cmax[i]; }
        if (smin > W) W = smin;
        if (smax <= W) {
            int extra = W - smax;

            int flexSum = 0, flexN = 0;
            for (int i = 0; i < g.ncols; ++i) if (cfix[i] < 0 && !cpct[i]) { flexSum += cmax[i]; ++flexN; }
            for (int i = 0; i < g.ncols; ++i) {
                colW[i] = cmax[i];
                if (!extra) continue;
                if (flexN) { if (cfix[i] < 0 && !cpct[i]) colW[i] += flexSum ? (int)((i64)extra * cmax[i] / flexSum) : extra / flexN; }
                else colW[i] += smax ? (int)((i64)extra * cmax[i] / smax) : extra / g.ncols;
            }
        } else {
            int d = smax - smin;
            for (int i = 0; i < g.ncols; ++i)
                colW[i] = cmin[i] + (d ? (int)((i64)(W - smin) * (cmax[i] - cmin[i]) / d) : 0);
        }
        int sum = 0; for (int i = 0; i < g.ncols; ++i) sum += colW[i];
        W = sum;
    }
    int tableW = W + sp * (nc + 1) + bl + br + pl + pr;

    int xoff = 0;
    int room = cbW - ml - mr - tableW;
    if (room > 0 && s->mAutoL && s->mAutoR) xoff = room / 2;
    else if (room > 0 && s->mAutoL) xoff = room;
    int tx = x + ml + xoff;
    int cury = y + mt;

    for (int i = 0; i < g.info.ncap; ++i) {
        int mb2;
        int h = layoutBlockBox(c, g.info.caps[i], tx, cury, tableW, mb2, false);
        cury += h + mb2;
    }
    int box = reserveBox(c, s, t);
    int top = cury;
    int ry = top + bt + pt + sp;
    int colX[65];
    colX[0] = tx + bl + pl + sp;
    for (int i = 0; i < g.ncols; ++i) colX[i + 1] = colX[i] + colW[i] + sp;
    int* rowY = g.rowY;
    int* rowH = g.rowH;
    int R = imin(g.nrows, 2048);
    for (int r = 0; r < R; ++r) rowH[r] = 0;
    int ci = 0;
    int* rowBox = g.rowBox;
    int cp = cellPadAttr(t);
    bool tBorder = attrNum(t, "border", 0) > 0;
    for (int r = 0; r < R; ++r) {
        rowY[r] = ry;
        Node* row = g.info.rows[r];
        const Style* rs = row->style;
        rowBox[r] = -1;
        if (rs->bg) { Item* it = push(c, IT_BOX); if (it) { it->bg = rs->bg; rowBox[r] = c.L->n - 1; } }
        int rh = rs->height >= 0 ? Z(c, rs->height) : 0;
        for (; ci < g.ncells && g.cells[ci].row == r; ++ci) {
            Cell& cl = g.cells[ci];
            Style* cs = cl.n->style;
            int cx = colX[cl.col];
            int cw = colX[cl.col + cl.cs] - sp - cx;

            i16 sp4[4]; u8 sb[4]; u32 sbc[4];
            for (int q = 0; q < 4; ++q) { sp4[q] = cs->p[q]; sb[q] = cs->bw[q]; sbc[q] = cs->bc[q]; }
            if (cp >= 0) for (int q = 0; q < 4; ++q) cs->p[q] = (i16)cp;
            if (tBorder && !cs->bw[0] && !cs->bw[1] && !cs->bw[2] && !cs->bw[3]) for (int q = 0; q < 4; ++q) { cs->bw[q] = 1; cs->bc[q] = 0xFF9A9A9A; }
            i16 saveW = cs->width; u8 savePct = cs->widthPct; i16 saveMax = cs->maxWidth; u8 saveMaxPct = cs->maxWidthPct;
            cs->width = -1; cs->widthPct = 0; cs->maxWidth = -1; cs->maxWidthPct = 0;
            i16 saveM[4]; for (int q = 0; q < 4; ++q) { saveM[q] = cs->m[q]; cs->m[q] = 0; }
            cl.first = c.L->n;
            int mb2;
            int h = layoutBlockBox(c, cl.n, cx, ry, cw, mb2, true);
            cl.last = c.L->n;
            cl.box = -1;

            if (cl.first < cl.last && c.L->items[cl.first].kind == IT_BOX && c.L->items[cl.first].node == cl.n) cl.box = cl.first;
            for (int q = 0; q < 4; ++q) { cs->p[q] = sp4[q]; cs->bw[q] = sb[q]; cs->bc[q] = sbc[q]; cs->m[q] = saveM[q]; }
            cs->width = saveW; cs->widthPct = savePct; cs->maxWidth = saveMax; cs->maxWidthPct = saveMaxPct;
            if (cs->height >= 0) h = imax(h, Z(c, cs->height));
            cl.h = h;
            if (cl.rs == 1) rh = imax(rh, h);
        }
        rowH[r] = rh;
        ry += rh + sp;
    }
    rowY[R] = ry;

    for (int i = 0; i < g.ncells; ++i) {
        Cell& cl = g.cells[i];
        if (cl.rs <= 1 || cl.row >= R) continue;
        int last = imin(cl.row + cl.rs, R) - 1;
        int span = rowY[last] + rowH[last] - rowY[cl.row];
        if (cl.h > span) {
            int d = cl.h - span;
            rowH[last] += d;

            for (int j = 0; j < g.ncells; ++j) if (g.cells[j].row > last) shiftItems(c, g.cells[j].first, g.cells[j].last, 0, d);
            for (int r = last + 1; r <= R; ++r) rowY[r] += d;
        }
    }

    for (int i = 0; i < g.ncells; ++i) {
        Cell& cl = g.cells[i];
        if (cl.row >= R) continue;
        int last = imin(cl.row + cl.rs, R) - 1;
        int full = rowY[last] + rowH[last] - rowY[cl.row];
        u8 va = cl.n->style->valign;
        if (va == V_BASELINE) {
            const Style* rs = g.info.rows[cl.row]->style;
            va = rs->valign != V_BASELINE ? rs->valign : V_MIDDLE;
        }
        int d = full - cl.h;
        if (d > 0 && (va == V_MIDDLE || va == V_BOTTOM)) {
            int dy = va == V_MIDDLE ? d / 2 : d;
            int from = cl.box >= 0 ? cl.box + 1 : cl.first;
            shiftItems(c, from, cl.last, 0, dy);
        }
        if (cl.box >= 0) c.L->items[cl.box].h = full;
    }
    for (int r = 0; r < R; ++r) if (rowBox[r] >= 0) {
        Item& it = c.L->items[rowBox[r]];
        it.x = colX[0]; it.y = rowY[r]; it.w = colX[g.ncols] - sp - colX[0]; it.h = rowH[r];
    }
    int contentH = (R ? rowY[R] : ry) - (top + bt + pt);
    if (!R) contentH = sp;
    if (s->height >= 0) contentH = imax(contentH, Z(c, s->height) - bt - bb - pt - pb);
    int boxH = bt + pt + contentH + pb + bb;
    setBox(c, box, tx, top, tableW, boxH);
    gridFree();
    return (top - y) + boxH + mb;
}
}

void layoutFree(Layout& L) {
    if (L.items) heap::kfree(L.items);
    L.items = nullptr; L.n = L.cap = 0;
    L.arena.freeAll();
    L.width = L.height = 0;
    L.anchorY = -1;
    L.needImages = false;
}

void sortLayers(Layout& L) {
    int cnt[256] = {};
    for (int i = 0; i < L.n; ++i) ++cnt[L.items[i].layer];
    if (cnt[0] == L.n) return;
    Item* out = static_cast<Item*>(heap::kmalloc(sizeof(Item) * (u64)L.cap));
    if (!out) return;
    int pos[256], p = 0;
    for (int k = 0; k < 256; ++k) { pos[k] = p; p += cnt[k]; }
    for (int i = 0; i < L.n; ++i) out[pos[L.items[i].layer]++] = L.items[i];
    heap::kfree(L.items);
    L.items = out;
}

void layoutPage(Layout& L, Page* page, const LayoutOpts& o) {
    layoutFree(L);
    if (!page || !page->root) return;
    static Ctx* cp = nullptr;
    if (!cp) cp = static_cast<Ctx*>(heap::kmalloc(sizeof(Ctx)));
    if (!cp) return;
    static u32 gen = 0;
    Ctx& c = *cp;
    c.L = &L; c.page = page; c.zoom = o.zoom < 25 ? 25 : (o.zoom > 400 ? 400 : o.zoom);
    c.gen = ++gen; c.nf = 0; c.floatBase = 0; c.nseg = 0; c.link = nullptr; c.inlineBg = 0;
    c.marker = Marker{}; c.anchor = o.anchor && o.anchor[0] ? o.anchor : nullptr; c.anchorY = -1; c.depth = 0;
    g_gridDepth = 0;
    Node* html = findFirst(page->root, T_HTML);
    if (!html || !html->style) return;
    Node* body = findFirst(html, T_BODY);

    L.bg = 0xFFFFFFFF;
    if (html->style->bg) L.bg = html->style->bg | 0xFF000000u;
    else if (body && body->style && body->style->bg) L.bg = body->style->bg | 0xFF000000u;
    c.nabs = 0; c.ncb = 0; c.layer = 0;
    c.cbs[c.ncb++] = Ctx::CBox{ 0, 0, o.width, 0 };
    int mb;
    int h = layoutBlockBox(c, html, 0, 0, o.width, mb, false);
    int fb = floatsBottom(c, 3);
    layoutAbsolute(c, 0, imax(h + mb, fb));
    c.ncb = 0; c.nabs = 0;
    L.height = imax(h + mb, fb) + Z(c, 8);
    int maxX = o.width;
    for (int i = 0; i < L.n; ++i) maxX = imax(maxX, L.items[i].x + L.items[i].w);
    L.width = maxX;
    L.anchorY = c.anchorY;
    sortLayers(L);
}
}
