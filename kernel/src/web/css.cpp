// ЫвакОС - CSS: разбор таблиц стилей, селекторы, каскад, наследование.

#include "../mem/heap.hpp"
#include "dom.hpp"
#include "../lib/lock.hpp"
#include "../lib/string.h"
#include "../lib/new.hpp"

namespace yvak::web {
namespace {
char lower(char c) { return c >= 'A' && c <= 'Z' ? (char)(c + 32) : c; }
bool isSpace(char c) { return c == ' ' || c == '\t' || c == '\n' || c == '\r' || c == '\f'; }
bool isIdent(char c) { return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '-' || c == '_' || (u8)c >= 0x80; }
bool eqCiN(const char* a, const char* b, int n) { for (int i = 0; i < n; ++i) if (lower(a[i]) != lower(b[i])) return false; return true; }

bool eqLit(const char* s, int n, const char* lit) { int l = (int)strlen(lit); return l == n && eqCiN(s, lit, n); }
bool hasSub(const char* s, int n, const char* sub) {
    int l = (int)strlen(sub);
    for (int i = 0; i + l <= n; ++i) if (eqCiN(s + i, sub, l)) return true;
    return false;
}
u32 hashStr(const char* s, int n) { u32 h = 2166136261u; for (int i = 0; i < n; ++i) { h ^= (u8)s[i]; h *= 16777619u; } return h; }
u32 hashZ(const char* s) { return hashStr(s, (int)strlen(s)); }

enum Unit : u8 { U_PX, U_EM, U_REM, U_PCT, U_VW, U_VH, U_NUM, U_CALC };
enum ValKind : u8 { VK_NONE, VK_LEN, VK_COLOR, VK_KW, VK_AUTO, VK_INHERIT };

struct Val {
    u8 kind = VK_NONE;
    u8 unit = U_PX;
    u16 kw = 0;
    float num = 0;
    u32 color = 0;
    float em = 0, rem = 0, pct = 0, vw = 0;
};

enum Prop : u8 {
    P_DISPLAY, P_COLOR, P_BG, P_FONT_SIZE, P_FONT_WEIGHT, P_FONT_STYLE, P_MONO, P_TEXT_ALIGN, P_DECO,
    P_WS, P_MT, P_MR, P_MB, P_ML, P_PT, P_PR, P_PB, P_PL, P_BWT, P_BWR, P_BWB, P_BWL, P_BCT, P_BCR, P_BCB, P_BCL,
    P_WIDTH, P_MIN_WIDTH, P_MAX_WIDTH, P_HEIGHT, P_MIN_HEIGHT, P_LIST_STYLE, P_LIST_POS, P_VISIBILITY, P_FLOAT,
    P_CLEAR, P_VALIGN, P_TRANSFORM, P_POSITION, P_LEFT, P_TOP, P_FLEX_DIR, P_LINE_HEIGHT, P_CLIP, P_RADIUS,
    P_BOX_SIZING, P_INDENT, P_COLLAPSE, P_SPACING, P_OVERFLOW,
    P_FLEX_WRAP, P_GROW, P_SHRINK, P_BASIS, P_JUSTIFY, P_ALIGN_ITEMS, P_ALIGN_SELF, P_GAP_COL, P_GAP_ROW, P_GRID_COLS,
    P_RIGHT, P_BOTTOM, P_XLATE_X, P_XLATE_Y, P_ZINDEX, P_GRID_COL, P_BREAK_WORD,
    P_BG_IMAGE, P_BG_SIZE, P_BG_POS, P_BG_REPEAT,
    P_CUSTOM,
    P_DEFER,
    P_COUNT
};

struct Decl {
    u8 prop; u8 important; Val v;
    const char* name = nullptr;
    const char* raw = nullptr;
    u16 nameLen = 0, rawLen = 0;
    u32 hash = 0;
};

enum Kw : u16 {
    K_NONE_ = 1, K_BLOCK, K_INLINE, K_INLINE_BLOCK, K_LIST_ITEM, K_TABLE, K_INLINE_TABLE, K_TABLE_ROW, K_TABLE_CELL,
    K_TABLE_ROW_GROUP, K_TABLE_HEADER_GROUP, K_TABLE_FOOTER_GROUP, K_TABLE_CAPTION, K_TABLE_COLUMN, K_TABLE_COLUMN_GROUP,
    K_FLEX, K_INLINE_FLEX, K_GRID, K_INLINE_GRID, K_CONTENTS, K_FLOW_ROOT,
    K_BOLD, K_BOLDER, K_LIGHTER, K_NORMAL, K_ITALIC, K_OBLIQUE, K_LEFT, K_RIGHT, K_CENTER, K_JUSTIFY, K_START, K_END,
    K_UNDERLINE, K_LINE_THROUGH, K_OVERLINE, K_NOWRAP, K_PRE, K_PRE_WRAP, K_PRE_LINE, K_BREAK_SPACES, K_HIDDEN, K_VISIBLE,
    K_COLLAPSE, K_DISC, K_CIRCLE, K_SQUARE, K_DECIMAL, K_DECIMAL_LZ, K_LOWER_ALPHA, K_UPPER_ALPHA, K_LOWER_LATIN,
    K_UPPER_LATIN, K_LOWER_ROMAN, K_UPPER_ROMAN, K_INSIDE, K_OUTSIDE, K_BOTH, K_SUB, K_SUPER, K_MIDDLE, K_TOP, K_BOTTOM,
    K_BASELINE, K_TEXT_TOP, K_TEXT_BOTTOM, K_UPPERCASE, K_LOWERCASE, K_CAPITALIZE, K_ABSOLUTE, K_FIXED, K_RELATIVE, K_STATIC,
    K_STICKY, K_ROW, K_COLUMN, K_ROW_REVERSE, K_COLUMN_REVERSE, K_AUTO, K_TRANSPARENT, K_INHERIT, K_INITIAL, K_UNSET,
    K_SMALLER, K_LARGER, K_XX_SMALL, K_X_SMALL, K_SMALL, K_MEDIUM, K_LARGE, K_X_LARGE, K_XX_LARGE, K_XXX_LARGE,
    K_BORDER_BOX, K_CONTENT_BOX, K_SOLID, K_DASHED, K_DOTTED, K_DOUBLE, K_GROOVE, K_RIDGE, K_INSET, K_OUTSET,
    K_THIN, K_THICK, K_CURRENTCOLOR, K_SEPARATE, K_SCROLL, K_CLIP_, K_REVERT, K_MAX_CONTENT, K_MIN_CONTENT, K_FIT_CONTENT,
    K_WRAP, K_WRAP_REVERSE, K_FLEX_START, K_FLEX_END, K_SPACE_BETWEEN, K_SPACE_AROUND, K_SPACE_EVENLY, K_STRETCH,
    K_BREAK_WORD, K_ANYWHERE, K_BREAK_ALL,
    K_COUNT
};
const char* const KWS[K_COUNT] = {
    "", "none", "block", "inline", "inline-block", "list-item", "table", "inline-table", "table-row", "table-cell",
    "table-row-group", "table-header-group", "table-footer-group", "table-caption", "table-column", "table-column-group",
    "flex", "inline-flex", "grid", "inline-grid", "contents", "flow-root",
    "bold", "bolder", "lighter", "normal", "italic", "oblique", "left", "right", "center", "justify", "start", "end",
    "underline", "line-through", "overline", "nowrap", "pre", "pre-wrap", "pre-line", "break-spaces", "hidden", "visible",
    "collapse", "disc", "circle", "square", "decimal", "decimal-leading-zero", "lower-alpha", "upper-alpha", "lower-latin",
    "upper-latin", "lower-roman", "upper-roman", "inside", "outside", "both", "sub", "super", "middle", "top", "bottom",
    "baseline", "text-top", "text-bottom", "uppercase", "lowercase", "capitalize", "absolute", "fixed", "relative", "static",
    "sticky", "row", "column", "row-reverse", "column-reverse", "auto", "transparent", "inherit", "initial", "unset",
    "smaller", "larger", "xx-small", "x-small", "small", "medium", "large", "x-large", "xx-large", "xxx-large",
    "border-box", "content-box", "solid", "dashed", "dotted", "double", "groove", "ridge", "inset", "outset",
    "thin", "thick", "currentcolor", "separate", "scroll", "clip", "revert", "max-content", "min-content", "fit-content",
    "wrap", "wrap-reverse", "flex-start", "flex-end", "space-between", "space-around", "space-evenly", "stretch",
    "break-word", "anywhere", "break-all",
};
u16 kwOf(const char* s, int n) {
    for (int i = 1; i < K_COUNT; ++i) if (eqLit(s, n, KWS[i])) return (u16)i;
    return 0;
}

struct NamedColor { const char* n; u32 c; };
const NamedColor COLORS[] = {
    {"black",0x000000},{"white",0xFFFFFF},{"red",0xFF0000},{"green",0x008000},{"blue",0x0000FF},{"yellow",0xFFFF00},
    {"gray",0x808080},{"grey",0x808080},{"silver",0xC0C0C0},{"maroon",0x800000},{"purple",0x800080},{"fuchsia",0xFF00FF},
    {"magenta",0xFF00FF},{"lime",0x00FF00},{"olive",0x808000},{"navy",0x000080},{"teal",0x008080},{"aqua",0x00FFFF},
    {"cyan",0x00FFFF},{"orange",0xFFA500},{"darkgray",0xA9A9A9},{"darkgrey",0xA9A9A9},{"lightgray",0xD3D3D3},
    {"lightgrey",0xD3D3D3},{"dimgray",0x696969},{"dimgrey",0x696969},{"gainsboro",0xDCDCDC},{"whitesmoke",0xF5F5F5},
    {"darkblue",0x00008B},{"darkred",0x8B0000},{"darkgreen",0x006400},{"lightblue",0xADD8E6},{"lightgreen",0x90EE90},
    {"pink",0xFFC0CB},{"brown",0xA52A2A},{"gold",0xFFD700},{"beige",0xF5F5DC},{"ivory",0xFFFFF0},{"khaki",0xF0E68C},
    {"coral",0xFF7F50},{"salmon",0xFA8072},{"tomato",0xFF6347},{"crimson",0xDC143C},{"indigo",0x4B0082},{"violet",0xEE82EE},
    {"orchid",0xDA70D6},{"plum",0xDDA0DD},{"tan",0xD2B48C},{"wheat",0xF5DEB3},{"linen",0xFAF0E6},{"snow",0xFFFAFA},
    {"azure",0xF0FFFF},{"aliceblue",0xF0F8FF},{"ghostwhite",0xF8F8FF},{"honeydew",0xF0FFF0},{"lavender",0xE6E6FA},
    {"mintcream",0xF5FFFA},{"mistyrose",0xFFE4E1},{"seashell",0xFFF5EE},{"steelblue",0x4682B4},{"royalblue",0x4169E1},
    {"dodgerblue",0x1E90FF},{"skyblue",0x87CEEB},{"lightskyblue",0x87CEFA},{"deepskyblue",0x00BFFF},{"slategray",0x708090},
    {"slategrey",0x708090},{"lightslategray",0x778899},{"darkslategray",0x2F4F4F},{"darkslateblue",0x483D8B},
    {"midnightblue",0x191970},{"cornflowerblue",0x6495ED},{"cadetblue",0x5F9EA0},{"darkcyan",0x008B8B},
    {"darkorange",0xFF8C00},{"firebrick",0xB22222},{"forestgreen",0x228B22},{"seagreen",0x2E8B57},{"limegreen",0x32CD32},
    {"darkolivegreen",0x556B2F},{"olivedrab",0x6B8E23},{"chocolate",0xD2691E},{"sienna",0xA0522D},{"goldenrod",0xDAA520},
    {"darkgoldenrod",0xB8860B},{"lightyellow",0xFFFFE0},{"lemonchiffon",0xFFFACD},{"papayawhip",0xFFEFD5},
    {"cornsilk",0xFFF8DC},{"oldlace",0xFDF5E6},{"floralwhite",0xFFFAF0},{"antiquewhite",0xFAEBD7},{"bisque",0xFFE4C4},
    {"peachpuff",0xFFDAB9},{"navajowhite",0xFFDEAD},{"moccasin",0xFFE4B5},{"burlywood",0xDEB887},{"rosybrown",0xBC8F8F},
    {"sandybrown",0xF4A460},{"peru",0xCD853F},{"saddlebrown",0x8B4513},{"darkkhaki",0xBDB76B},{"palegoldenrod",0xEEE8AA},
    {"lightcoral",0xF08080},{"indianred",0xCD5C5C},{"darksalmon",0xE9967A},{"lightsalmon",0xFFA07A},{"orangered",0xFF4500},
    {"hotpink",0xFF69B4},{"deeppink",0xFF1493},{"palevioletred",0xDB7093},{"mediumvioletred",0xC71585},{"thistle",0xD8BFD8},
    {"darkviolet",0x9400D3},{"darkorchid",0x9932CC},{"darkmagenta",0x8B008B},{"blueviolet",0x8A2BE2},{"mediumpurple",0x9370DB},
    {"slateblue",0x6A5ACD},{"mediumslateblue",0x7B68EE},{"rebeccapurple",0x663399},{"lightsteelblue",0xB0C4DE},
    {"powderblue",0xB0E0E6},{"paleturquoise",0xAFEEEE},{"turquoise",0x40E0D0},{"mediumturquoise",0x48D1CC},
    {"darkturquoise",0x00CED1},{"lightcyan",0xE0FFFF},{"aquamarine",0x7FFFD4},{"mediumaquamarine",0x66CDAA},
    {"lightseagreen",0x20B2AA},{"mediumseagreen",0x3CB371},{"darkseagreen",0x8FBC8F},{"palegreen",0x98FB98},
    {"springgreen",0x00FF7F},{"mediumspringgreen",0x00FA9A},{"lawngreen",0x7CFC00},{"chartreuse",0x7FFF00},
    {"greenyellow",0xADFF2F},{"yellowgreen",0x9ACD32},{"mediumblue",0x0000CD},{"lightpink",0xFFB6C1},{"lavenderblush",0xFFF0F5},
    {"blanchedalmond",0xFFEBCD},{"lightgoldenrodyellow",0xFAFAD2},{"darkslategrey",0x2F4F4F},{"lightslategrey",0x778899},
};

int hexv(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    c = lower(c);
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    return -1;
}

int parseNum(const char* s, int n, float& out) {
    int i = 0; bool neg = false;
    if (i < n && (s[i] == '+' || s[i] == '-')) { neg = s[i] == '-'; ++i; }
    float v = 0; bool any = false;
    while (i < n && s[i] >= '0' && s[i] <= '9') { v = v * 10 + (float)(s[i] - '0'); ++i; any = true; }
    if (i < n && s[i] == '.' && i + 1 < n && s[i + 1] >= '0' && s[i + 1] <= '9') {
        ++i; float f = 0.1f;
        while (i < n && s[i] >= '0' && s[i] <= '9') { v += f * (float)(s[i] - '0'); f *= 0.1f; ++i; any = true; }
    }
    if (!any) return 0;
    if (i + 1 < n && (s[i] == 'e' || s[i] == 'E') && ((s[i + 1] >= '0' && s[i + 1] <= '9') || s[i + 1] == '-')) {
        int j = i + 1; bool en = false;
        if (s[j] == '-') { en = true; ++j; }
        int e = 0; while (j < n && s[j] >= '0' && s[j] <= '9') { e = e * 10 + (s[j] - '0'); ++j; }
        for (int k = 0; k < e && k < 30; ++k) v = en ? v / 10 : v * 10;
        i = j;
    }
    out = neg ? -v : v;
    return i;
}

int funcArgs(const char* s, int n, float* out, bool* pct, int max) {
    int k = 0, i = 0;
    while (i < n && k < max) {
        while (i < n && (isSpace(s[i]) || s[i] == ',' || s[i] == '/')) ++i;
        if (i >= n) break;
        float v; int l = parseNum(s + i, n - i, v);
        if (!l) {
            while (i < n && !isSpace(s[i]) && s[i] != ',' && s[i] != '/') ++i;
            continue;
        }
        i += l;
        pct[k] = i < n && s[i] == '%';
        while (i < n && !isSpace(s[i]) && s[i] != ',' && s[i] != '/') ++i;
        out[k++] = v;
    }
    return k;
}

float hue2rgb(float p, float q, float t) {
    if (t < 0) t += 1;
    if (t > 1) t -= 1;
    if (t < 1.f / 6) return p + (q - p) * 6 * t;
    if (t < 0.5f) return q;
    if (t < 2.f / 3) return p + (q - p) * (2.f / 3 - t) * 6;
    return p;
}

int clamp255(float v) { return v < 0 ? 0 : (v > 255 ? 255 : (int)(v + 0.5f)); }
}

bool cssColor(const char* s, int n, u32& out) {
    while (n && isSpace(*s)) { ++s; --n; }
    while (n && isSpace(s[n - 1])) --n;
    if (!n) return false;
    if (s[0] == '#') {
        int d[8]; int m = n - 1;
        if (m != 3 && m != 4 && m != 6 && m != 8) return false;
        for (int i = 0; i < m; ++i) { d[i] = hexv(s[1 + i]); if (d[i] < 0) return false; }
        u32 r, g, b, a = 255;
        if (m <= 4) { r = (u32)d[0] * 17; g = (u32)d[1] * 17; b = (u32)d[2] * 17; if (m == 4) a = (u32)d[3] * 17; }
        else { r = (u32)(d[0] * 16 + d[1]); g = (u32)(d[2] * 16 + d[3]); b = (u32)(d[4] * 16 + d[5]); if (m == 8) a = (u32)(d[6] * 16 + d[7]); }
        out = (a << 24) | (r << 16) | (g << 8) | b;
        return true;
    }
    int fl = 0; while (fl < n && s[fl] != '(') ++fl;
    if (fl < n) {
        const char* a = s + fl + 1; int an = n - fl - 2;
        if (an < 0) return false;
        float v[4]; bool pc[4] = {};
        int k = funcArgs(a, an, v, pc, 4);
        if (k < 3) return false;
        float al = k >= 4 ? (pc[3] ? v[3] / 100 : v[3]) : 1.f;
        if (eqLit(s, fl, "rgb") || eqLit(s, fl, "rgba")) {
            int r = clamp255(pc[0] ? v[0] * 2.55f : v[0]), g = clamp255(pc[1] ? v[1] * 2.55f : v[1]), b = clamp255(pc[2] ? v[2] * 2.55f : v[2]);
            out = ((u32)clamp255(al * 255) << 24) | ((u32)r << 16) | ((u32)g << 8) | (u32)b;
            return true;
        }
        if (eqLit(s, fl, "hsl") || eqLit(s, fl, "hsla")) {
            float h = v[0] / 360.f; h -= (float)(int)h; if (h < 0) h += 1;
            float sat = v[1] / 100.f, l = v[2] / 100.f;
            float r, g, b;
            if (sat <= 0) r = g = b = l;
            else {
                float q = l < 0.5f ? l * (1 + sat) : l + sat - l * sat, p = 2 * l - q;
                r = hue2rgb(p, q, h + 1.f / 3); g = hue2rgb(p, q, h); b = hue2rgb(p, q, h - 1.f / 3);
            }
            out = ((u32)clamp255(al * 255) << 24) | ((u32)clamp255(r * 255) << 16) | ((u32)clamp255(g * 255) << 8) | (u32)clamp255(b * 255);
            return true;
        }
        return false;
    }
    if (eqLit(s, n, "transparent")) { out = 0; return true; }
    for (const NamedColor& c : COLORS) if (eqLit(s, n, c.n)) { out = 0xFF000000u | c.c; return true; }
    return false;
}

namespace {
enum Pseudo : u16 { PS_FIRST = 1, PS_LAST = 2, PS_ROOT = 4, PS_LINK = 8, PS_ONLY = 16, PS_EMPTY = 32,
                   PS_CHECKED = 64, PS_DISABLED = 128, PS_ENABLED = 256, PS_FIRST_T = 512, PS_LAST_T = 1024, PS_NTH = 2048 };
enum NthKind : u8 { NTH_CHILD, NTH_LAST, NTH_TYPE, NTH_LAST_TYPE };
enum AttrOp : u8 { AO_HAS, AO_EQ, AO_WORD, AO_PREFIX, AO_SUFFIX, AO_SUB, AO_DASH };

struct AttrSel { const char* name; const char* val; u8 op; bool ci; };

struct Compound {
    u16 tag = 0;
    const char* tagName = nullptr;
    const char* id = nullptr;
    const char** cls = nullptr;
    u8 ncls = 0;
    AttrSel* attrs = nullptr;
    u8 nattr = 0;
    u16 pseudo = 0;
    i16 nthA = 0, nthB = 0;
    u8 nthKind = 0;
    Compound* nots = nullptr;
    u8 nnot = 0;
    char comb = 0;
};

struct Selector { Compound* parts; int n; u32 spec; };

struct Rule {
    Selector sel;
    Decl* decls;
    int nd;
    u32 order;
    u8 origin;
};

struct RawDecl { const char* name; int nl; const char* val; int vl; bool imp; };

struct RuleRef { Rule* r; RuleRef* next; };

constexpr int HB = 512;
}

struct StyleSet {
    Arena* a;
    int viewportW;
    const StyleSet* base = nullptr;

    struct Pending { const char* sel; int sl; RawDecl* d; int nd; u8 origin; Pending* next; };
    Pending* pend = nullptr;
    Pending* pendTail = nullptr;
    Pending* builtTail = nullptr;
    RuleRef* byId[HB] = {};
    RuleRef* byClass[HB] = {};
    RuleRef* byTag[T_COUNT] = {};
    RuleRef* byName[64] = {};
    RuleRef* any = nullptr;
    int nrules = 0;
    u32 order = 0;
    bool built = false;
    bool stateful = false;
};

namespace {
u16 parseTracks(const char* v, int vl);
bool gridLine(const char* t, int tl, int& line, int& span);

struct Parser {
    const char* s; u64 n; u64 i = 0;
    Parser(const char* s_, u64 n_) : s(s_), n(n_) {}

    void skipWs() {
        for (;;) {
            while (i < n && isSpace(s[i])) ++i;
            if (i + 1 < n && s[i] == '/' && s[i + 1] == '*') {
                i += 2;
                while (i + 1 < n && !(s[i] == '*' && s[i + 1] == '/')) ++i;
                i = i + 2 > n ? n : i + 2;
                continue;
            }
            if (i + 3 < n && s[i] == '<' && s[i + 1] == '!' && s[i + 2] == '-' && s[i + 3] == '-') { i += 4; continue; }
            if (i + 2 < n && s[i] == '-' && s[i + 1] == '-' && s[i + 2] == '>') { i += 3; continue; }
            break;
        }
    }

    void skipBlock() {
        int depth = 1;
        while (i < n && depth) {
            char c = s[i];
            if (c == '"' || c == '\'') { ++i; while (i < n && s[i] != c) { if (s[i] == '\\') ++i; ++i; } }
            else if (c == '/' && i + 1 < n && s[i + 1] == '*') { i += 2; while (i + 1 < n && !(s[i] == '*' && s[i + 1] == '/')) ++i; ++i; }
            else if (c == '{') ++depth;
            else if (c == '}') --depth;
            ++i;
        }
    }
};

bool evalMediaFeature(const char* s, int n, int vw) {
    while (n && (isSpace(*s) || *s == '(')) { ++s; --n; }
    while (n && (isSpace(s[n - 1]) || s[n - 1] == ')')) --n;
    int c = 0; while (c < n && s[c] != ':') ++c;
    const char* nm = s; int nl = c;
    while (nl && isSpace(nm[nl - 1])) --nl;
    const char* v = s + c + 1; int vl = n - c - 1;
    while (vl > 0 && isSpace(*v)) { ++v; --vl; }
    float num = 0; int l = vl > 0 ? parseNum(v, vl, num) : 0;
    if (l && l + 1 < vl && (v[l] == 'e' || v[l] == 'r') ) num *= 16;
    if (eqLit(nm, nl, "min-width")) return vw >= (int)num;
    if (eqLit(nm, nl, "max-width")) return vw <= (int)num;
    if (eqLit(nm, nl, "min-device-width")) return vw >= (int)num;
    if (eqLit(nm, nl, "max-device-width")) return vw <= (int)num;
    if (eqLit(nm, nl, "orientation")) return eqLit(v, vl, "landscape");
    if (eqLit(nm, nl, "hover") || eqLit(nm, nl, "any-hover")) return eqLit(v, vl, "hover");
    if (eqLit(nm, nl, "pointer") || eqLit(nm, nl, "any-pointer")) return eqLit(v, vl, "fine");
    if (eqLit(nm, nl, "prefers-color-scheme")) return eqLit(v, vl, "light");
    if (eqLit(nm, nl, "prefers-reduced-motion")) return eqLit(v, vl, "no-preference");
    if (eqLit(nm, nl, "color")) return true;
    if (eqLit(nm, nl, "min-height")) return 700 >= (int)num;
    if (eqLit(nm, nl, "max-height")) return 700 <= (int)num;
    return false;
}

bool evalMedia(const char* s, int n, int vw) {
    int i = 0;
    if (n <= 0) return true;
    while (i < n) {
        int st = i, depth = 0;
        while (i < n && !(s[i] == ',' && depth == 0)) { if (s[i] == '(') ++depth; else if (s[i] == ')') --depth; ++i; }
        const char* q = s + st; int ql = i - st;
        ++i;

        bool ok = true, neg = false;
        int j = 0;
        while (j < ql) {
            while (j < ql && isSpace(q[j])) ++j;
            if (j >= ql) break;
            if (q[j] == '(') {
                int d = 0, k = j;
                while (k < ql) { if (q[k] == '(') ++d; else if (q[k] == ')') { --d; if (!d) break; } ++k; }
                if (!evalMediaFeature(q + j, k - j + 1, vw)) ok = false;
                j = k + 1;
                continue;
            }
            int k = j; while (k < ql && !isSpace(q[k]) && q[k] != '(') ++k;
            const char* w = q + j; int wl = k - j;
            if (eqLit(w, wl, "not")) neg = true;
            else if (eqLit(w, wl, "only") || eqLit(w, wl, "and") || eqLit(w, wl, "screen") || eqLit(w, wl, "all")) {}
            else ok = false;
            j = k;
        }
        if (neg) ok = !ok;
        if (ok) return true;
    }
    return false;
}

void addPending(StyleSet* set, const char* sel, int sl, RawDecl* d, int nd, u8 origin) {
    auto* p = static_cast<StyleSet::Pending*>(set->a->alloc(sizeof(StyleSet::Pending)));
    if (!p) return;
    p->sel = sel; p->sl = sl; p->d = d; p->nd = nd; p->origin = origin; p->next = nullptr;
    if (set->pendTail) set->pendTail->next = p; else set->pend = p;
    set->pendTail = p;
}

int parseDecls(Parser& p, RawDecl* out, int max) {
    int nd = 0;
    for (;;) {
        p.skipWs();
        if (p.i >= p.n) break;
        if (p.s[p.i] == '}') { ++p.i; break; }
        if (p.s[p.i] == ';') { ++p.i; continue; }
        u64 ns = p.i;
        while (p.i < p.n && p.s[p.i] != ':' && p.s[p.i] != ';' && p.s[p.i] != '}' && p.s[p.i] != '{') ++p.i;
        if (p.i >= p.n) break;
        if (p.s[p.i] == '{') { ++p.i; p.skipBlock(); continue; }
        if (p.s[p.i] != ':') { if (p.s[p.i] == ';') ++p.i; continue; }
        int nl = (int)(p.i - ns);
        const char* nm = p.s + ns;
        while (nl && isSpace(nm[nl - 1])) --nl;
        ++p.i;
        while (p.i < p.n && isSpace(p.s[p.i])) ++p.i;
        u64 vs = p.i;
        int depth = 0;
        while (p.i < p.n) {
            char c = p.s[p.i];
            if (c == '"' || c == '\'') { ++p.i; while (p.i < p.n && p.s[p.i] != c) { if (p.s[p.i] == '\\') ++p.i; ++p.i; } ++p.i; continue; }
            if (c == '(') ++depth;
            else if (c == ')') { if (depth) --depth; }
            else if (depth == 0 && (c == ';' || c == '}')) break;
            else if (depth == 0 && c == '{') break;
            ++p.i;
        }
        if (p.i < p.n && p.s[p.i] == '{') { ++p.i; p.skipBlock(); continue; }
        int vl = (int)(p.i - vs);
        const char* v = p.s + vs;
        while (vl && isSpace(v[vl - 1])) --vl;
        bool imp = false;
        if (vl >= 10) {
            int k = vl - 1;
            while (k > 0 && p.s[vs + k] != '!') --k;
            if (k > 0 && hasSub(v + k, vl - k, "important")) { imp = true; vl = k; while (vl && isSpace(v[vl - 1])) --vl; }
        }
        if (nl && nm[0] == '-' && !(nl > 2 && nm[1] == '-')) continue;
        if (nd < max) { out[nd].name = nm; out[nd].nl = nl; out[nd].val = v; out[nd].vl = vl; out[nd].imp = imp; ++nd; }
    }
    return nd;
}

void parseSheet(StyleSet* set, Parser& p, u8 origin, int depth) {
    RawDecl tmp[160];
    while (p.i < p.n) {
        p.skipWs();
        if (p.i >= p.n) break;
        char c = p.s[p.i];
        if (c == '}') { ++p.i; if (depth) return; continue; }
        if (c == '@') {
            u64 as = ++p.i;
            while (p.i < p.n && isIdent(p.s[p.i])) ++p.i;
            const char* kw = p.s + as; int kl = (int)(p.i - as);
            u64 ps = p.i;
            while (p.i < p.n && p.s[p.i] != '{' && p.s[p.i] != ';') ++p.i;
            const char* pre = p.s + ps; int pl = (int)(p.i - ps);
            if (p.i >= p.n) break;
            if (p.s[p.i] == ';') { ++p.i; continue; }
            ++p.i;
            if (eqLit(kw, kl, "media")) {
                if (evalMedia(pre, pl, set->viewportW) && depth < 8) parseSheet(set, p, origin, depth + 1);
                else p.skipBlock();
            } else if (eqLit(kw, kl, "layer") || eqLit(kw, kl, "container") || eqLit(kw, kl, "scope")) {
                if (depth < 8) parseSheet(set, p, origin, depth + 1); else p.skipBlock();
            } else if (eqLit(kw, kl, "supports")) {
                if (!hasSub(pre, pl, "not") && !hasSub(pre, pl, "grid") && depth < 8) parseSheet(set, p, origin, depth + 1);
                else p.skipBlock();
            } else p.skipBlock();
            continue;
        }
        u64 ss = p.i;
        while (p.i < p.n && p.s[p.i] != '{' && p.s[p.i] != '}') {
            char q = p.s[p.i];
            if (q == '"' || q == '\'') { ++p.i; while (p.i < p.n && p.s[p.i] != q) ++p.i; }
            ++p.i;
        }
        if (p.i >= p.n) break;
        if (p.s[p.i] == '}') { ++p.i; if (depth) return; continue; }
        const char* sel = p.s + ss; int sl = (int)(p.i - ss);
        while (sl && isSpace(sel[sl - 1])) --sl;
        ++p.i;
        int nd = parseDecls(p, tmp, 160);
        if (!nd || !sl) continue;
        RawDecl* d = static_cast<RawDecl*>(set->a->alloc(sizeof(RawDecl) * (u64)nd));
        if (!d) return;
        memcpy(d, tmp, sizeof(RawDecl) * (usize)nd);
        addPending(set, sel, sl, d, nd, origin);
    }
}

struct VarScope { const VarScope* parent; const Decl* d; int n; };

const Decl* findVar(const VarScope* sc, const char* nm, int nl) {
    u32 h = hashStr(nm, nl);
    for (; sc; sc = sc->parent)
        for (int i = sc->n - 1; i >= 0; --i) {
            const Decl* d = &sc->d[i];
            if (d->hash == h && d->nameLen == nl && !memcmp(d->name, nm, (usize)nl)) return d;
        }
    return nullptr;
}

int substVars(const VarScope* sc, const char* v, int vl, char* out, int cap, int depth) {
    int k = 0;
    for (int i = 0; i < vl;) {
        if (k >= cap - 1) return -1;
        if (i + 4 < vl && eqCiN(v + i, "var(", 4)) {
            int j = i + 4, d = 1;
            int st = j;
            while (j < vl && d) { if (v[j] == '(') ++d; else if (v[j] == ')') --d; if (d) ++j; }

            int c = st; while (c < j && v[c] != ',') ++c;
            int ns = st, ne = c;
            while (ns < ne && isSpace(v[ns])) ++ns;
            while (ne > ns && isSpace(v[ne - 1])) --ne;
            const Decl* e = findVar(sc, v + ns, ne - ns);
            int r;
            if (e && depth < 6) r = substVars(sc, e->raw, e->rawLen, out + k, cap - k, depth + 1);
            else if (c < j && depth < 6) {
                int fs = c + 1; while (fs < j && isSpace(v[fs])) ++fs;
                r = substVars(sc, v + fs, j - fs, out + k, cap - k, depth + 1);
            } else return -1;
            if (r < 0) return -1;
            k += r;
            i = j + 1;
            continue;
        }
        out[k++] = v[i++];
    }
    out[k] = 0;
    return k;
}

int splitWords(const char* v, int vl, const char** w, int* wl, int max) {
    int k = 0, i = 0;
    while (i < vl && k < max) {
        while (i < vl && (isSpace(v[i]) || v[i] == ',')) ++i;
        if (i >= vl) break;
        int st = i, d = 0;
        if (v[i] == '/') { w[k] = v + i; wl[k] = 1; ++k; ++i; continue; }
        while (i < vl && (d || (!isSpace(v[i]) && v[i] != ',' && v[i] != '/'))) {
            if (v[i] == '(') ++d; else if (v[i] == ')') { if (d) --d; }
            else if (v[i] == '"' || v[i] == '\'') { char q = v[i++]; while (i < vl && v[i] != q) ++i; }
            ++i;
        }
        w[k] = v + st; wl[k] = i - st; ++k;
    }
    return k;
}

struct Lin { float px = 0, em = 0, rem = 0, pct = 0, vw = 0; bool num = false; bool ok = false; };

float linApprox(const Lin& l) { return l.px + l.em * 16 + l.rem * 16 + l.pct * 10 + l.vw * 12.8f; }

Lin linScale(Lin a, float k) { a.px *= k; a.em *= k; a.rem *= k; a.pct *= k; a.vw *= k; return a; }
Lin linAdd(Lin a, const Lin& b, float sign) { a.px += sign * b.px; a.em += sign * b.em; a.rem += sign * b.rem; a.pct += sign * b.pct; a.vw += sign * b.vw; a.num = a.num && b.num; return a; }

Lin calcExpr(const char* s, int n, int& i, int depth);

Lin calcFactor(const char* s, int n, int& i, int depth) {
    Lin r;
    while (i < n && isSpace(s[i])) ++i;
    if (i >= n || depth > 8) return r;
    auto fn = [&](const char* name) { int l = (int)strlen(name); return i + l <= n && eqCiN(s + i, name, l); };
    if (s[i] == '(' || fn("calc(")) {
        while (s[i] != '(') ++i;
        ++i;
        r = calcExpr(s, n, i, depth + 1);
        while (i < n && isSpace(s[i])) ++i;
        if (i < n && s[i] == ')') ++i; else r.ok = false;
        return r;
    }
    if (fn("min(") || fn("max(") || fn("clamp(")) {
        int kind = fn("min(") ? 0 : fn("max(") ? 1 : 2;
        while (s[i] != '(') ++i;
        ++i;
        Lin args[3]; int na = 0;
        while (i < n && na < 3) {
            args[na] = calcExpr(s, n, i, depth + 1);
            if (!args[na].ok) return r;
            ++na;
            while (i < n && isSpace(s[i])) ++i;
            if (i < n && s[i] == ',') { ++i; continue; }
            break;
        }
        if (i < n && s[i] == ')') ++i; else return r;
        if (!na) return r;
        if (kind == 2 && na == 3) {
            Lin v = linApprox(args[1]) < linApprox(args[2]) ? args[1] : args[2];
            return linApprox(args[0]) > linApprox(v) ? args[0] : v;
        }
        Lin best = args[0];
        for (int k = 1; k < na; ++k) {
            bool better = kind == 0 ? linApprox(args[k]) < linApprox(best) : linApprox(args[k]) > linApprox(best);
            if (better) best = args[k];
        }
        return best;
    }
    float v; int l = parseNum(s + i, n - i, v);
    if (!l) return r;
    i += l;
    int us = i;
    while (i < n && ((s[i] >= 'a' && s[i] <= 'z') || (s[i] >= 'A' && s[i] <= 'Z') || s[i] == '%')) ++i;
    const char* u = s + us; int ul = i - us;
    r.ok = true;
    if (!ul) { r.num = true; r.px = v; }
    else if (eqLit(u, ul, "px")) r.px = v;
    else if (eqLit(u, ul, "em")) r.em = v;
    else if (eqLit(u, ul, "rem")) r.rem = v;
    else if (eqLit(u, ul, "%")) r.pct = v;
    else if (eqLit(u, ul, "vw") || eqLit(u, ul, "vmin")) r.vw = v;
    else if (eqLit(u, ul, "vh") || eqLit(u, ul, "vmax")) r.px = v * 7;
    else if (eqLit(u, ul, "pt")) r.px = v * 4 / 3;
    else if (eqLit(u, ul, "ch") || eqLit(u, ul, "ex")) r.em = v / 2;
    else r.ok = false;
    return r;
}

Lin calcTerm(const char* s, int n, int& i, int depth) {
    Lin a = calcFactor(s, n, i, depth);
    for (;;) {
        if (!a.ok) return a;
        int j = i; while (j < n && isSpace(s[j])) ++j;
        if (j >= n || (s[j] != '*' && s[j] != '/')) return a;
        char op = s[j]; i = j + 1;
        Lin b = calcFactor(s, n, i, depth);
        if (!b.ok) { a.ok = false; return a; }
        if (op == '*') {
            if (b.num) a = linScale(a, b.px);
            else if (a.num) { float k = a.px; a = linScale(b, k); }
            else { a.ok = false; return a; }
        } else {
            if (!b.num || b.px == 0) { a.ok = false; return a; }
            a = linScale(a, 1.f / b.px);
        }
    }
}

Lin calcExpr(const char* s, int n, int& i, int depth) {
    Lin a = calcTerm(s, n, i, depth);
    for (;;) {
        if (!a.ok) return a;
        int j = i; while (j < n && isSpace(s[j])) ++j;
        if (j >= n || (s[j] != '+' && s[j] != '-')) return a;
        float sign = s[j] == '+' ? 1.f : -1.f;
        i = j + 1;
        Lin b = calcTerm(s, n, i, depth);
        if (!b.ok) { a.ok = false; return a; }
        bool bothNum = a.num && b.num;
        a = linAdd(a, b, sign);
        a.num = bothNum;
    }
}

bool parseLen(const char* s, int n, Val& out, bool allowNum = false) {
    float num;
    if (eqLit(s, n, "auto")) { out.kind = VK_AUTO; return true; }
    if (eqLit(s, n, "inherit")) { out.kind = VK_INHERIT; return true; }
    if (n > 4 && (eqCiN(s, "calc(", 5) || eqCiN(s, "min(", 4) || eqCiN(s, "max(", 4) || eqCiN(s, "clamp(", 6))) {
        int i = 0;
        Lin r = calcFactor(s, n, i, 0);
        if (!r.ok) return false;
        out.kind = VK_LEN;
        if (r.num) { out.unit = allowNum ? U_NUM : U_PX; out.num = r.px; return true; }
        if (!r.em && !r.rem && !r.pct && !r.vw) { out.unit = U_PX; out.num = r.px; return true; }
        if (!r.px && !r.em && !r.rem && !r.vw) { out.unit = U_PCT; out.num = r.pct; return true; }
        out.unit = U_CALC; out.num = r.px; out.em = r.em; out.rem = r.rem; out.pct = r.pct; out.vw = r.vw;
        return true;
    }
    int l = parseNum(s, n, num);
    if (!l) return false;
    const char* u = s + l; int ul = n - l;
    out.kind = VK_LEN; out.num = num;
    if (ul == 0) { if (num == 0) { out.unit = U_PX; return true; } if (allowNum) { out.unit = U_NUM; return true; } out.unit = U_PX; return true; }
    if (eqLit(u, ul, "px")) out.unit = U_PX;
    else if (eqLit(u, ul, "em")) out.unit = U_EM;
    else if (eqLit(u, ul, "rem")) out.unit = U_REM;
    else if (eqLit(u, ul, "%")) out.unit = U_PCT;
    else if (eqLit(u, ul, "vw")) out.unit = U_VW;
    else if (eqLit(u, ul, "vh")) out.unit = U_VH;
    else if (eqLit(u, ul, "pt")) { out.unit = U_PX; out.num = num * 4 / 3; }
    else if (eqLit(u, ul, "pc")) { out.unit = U_PX; out.num = num * 16; }
    else if (eqLit(u, ul, "in")) { out.unit = U_PX; out.num = num * 96; }
    else if (eqLit(u, ul, "cm")) { out.unit = U_PX; out.num = num * 37.8f; }
    else if (eqLit(u, ul, "mm")) { out.unit = U_PX; out.num = num * 3.78f; }
    else if (eqLit(u, ul, "ex") || eqLit(u, ul, "ch")) { out.unit = U_EM; out.num = num * 0.5f; }
    else if (eqLit(u, ul, "vmin") || eqLit(u, ul, "svw") || eqLit(u, ul, "dvw") || eqLit(u, ul, "lvw")) out.unit = U_VW;
    else if (eqLit(u, ul, "vmax") || eqLit(u, ul, "svh") || eqLit(u, ul, "dvh") || eqLit(u, ul, "lvh")) out.unit = U_VH;
    else return false;
    return true;
}

bool parseColorVal(const char* s, int n, Val& out) {
    if (eqLit(s, n, "currentcolor")) { out.kind = VK_KW; out.kw = K_CURRENTCOLOR; return true; }
    if (eqLit(s, n, "inherit")) { out.kind = VK_INHERIT; return true; }
    u32 c;
    if (!cssColor(s, n, c)) return false;
    out.kind = VK_COLOR; out.color = c;
    return true;
}

struct DeclOut {
    Decl* d; int n, cap; bool imp;
    void add(u8 prop, const Val& v) { if (n < cap) { d[n].prop = prop; d[n].important = imp; d[n].v = v; ++n; } }
};

Val kwVal(u16 k) { Val v; v.kind = VK_KW; v.kw = k; return v; }

void boxSides(DeclOut& o, u8 p0, const char* v, int vl, bool color) {
    const char* w[4]; int wl[4];
    int k = splitWords(v, vl, w, wl, 4);
    if (!k) return;
    Val vals[4];
    for (int i = 0; i < k; ++i) {
        if (color) { if (!parseColorVal(w[i], wl[i], vals[i])) return; }
        else if (!parseLen(w[i], wl[i], vals[i])) return;
    }
    Val t = vals[0], r = k > 1 ? vals[1] : t, b = k > 2 ? vals[2] : t, l = k > 3 ? vals[3] : r;
    o.add(p0, t); o.add((u8)(p0 + 1), r); o.add((u8)(p0 + 2), b); o.add((u8)(p0 + 3), l);
}

bool borderWidthWord(const char* s, int n, Val& v) {
    if (eqLit(s, n, "thin")) { v.kind = VK_LEN; v.unit = U_PX; v.num = 1; return true; }
    if (eqLit(s, n, "medium")) { v.kind = VK_LEN; v.unit = U_PX; v.num = 3; return true; }
    if (eqLit(s, n, "thick")) { v.kind = VK_LEN; v.unit = U_PX; v.num = 5; return true; }
    float x; if (parseNum(s, n, x) && parseLen(s, n, v)) return v.kind == VK_LEN;
    return false;
}

void borderShort(DeclOut& o, int side, const char* v, int vl) {
    const char* w[6]; int wl[6];
    int k = splitWords(v, vl, w, wl, 6);
    Val width; width.kind = VK_LEN; width.unit = U_PX; width.num = 3;
    Val col; col.kind = VK_KW; col.kw = K_CURRENTCOLOR;
    bool none = false, styled = false;
    for (int i = 0; i < k; ++i) {
        u16 kw = kwOf(w[i], wl[i]);
        if (kw == K_NONE_ || kw == K_HIDDEN) { none = true; continue; }
        if (kw >= K_SOLID && kw <= K_OUTSET) { styled = true; continue; }
        Val t;
        if (borderWidthWord(w[i], wl[i], t)) { width = t; continue; }
        if (parseColorVal(w[i], wl[i], t)) { col = t; continue; }
    }
    if (none || !styled) { width.kind = VK_LEN; width.unit = U_PX; width.num = 0; }
    for (int s = 0; s < 4; ++s) {
        if (side >= 0 && s != side) continue;
        o.add((u8)(P_BWT + s), width);
        o.add((u8)(P_BCT + s), col);
    }
}

void fontFamily(DeclOut& o, const char* v, int vl) {
    bool mono = hasSub(v, vl, "mono") || hasSub(v, vl, "courier") || hasSub(v, vl, "consolas") ||
                hasSub(v, vl, "menlo") || hasSub(v, vl, "monaco") || hasSub(v, vl, "code");
    Val x; x.kind = VK_KW; x.kw = mono ? 1 : 0;
    o.add(P_MONO, x);
}

void fontShort(DeclOut& o, const char* v, int vl) {
    const char* w[12]; int wl[12];
    int k = splitWords(v, vl, w, wl, 12);
    int i = 0;
    Val st = kwVal(K_NORMAL), wt = kwVal(K_NORMAL);
    for (; i < k; ++i) {
        u16 kw = kwOf(w[i], wl[i]);
        if (kw == K_ITALIC || kw == K_OBLIQUE) { st = kwVal(K_ITALIC); continue; }
        if (kw == K_BOLD || kw == K_BOLDER || kw == K_LIGHTER) { wt = kwVal(kw); continue; }
        if (kw == K_NORMAL || eqLit(w[i], wl[i], "small-caps")) continue;
        float num; int l = parseNum(w[i], wl[i], num);
        if (l == wl[i] && num >= 100 && num <= 1000) { wt.kind = VK_LEN; wt.unit = U_NUM; wt.num = num; continue; }
        break;
    }
    if (i >= k) return;
    Val sz;
    u16 kw = kwOf(w[i], wl[i]);
    if (kw >= K_SMALLER && kw <= K_XXX_LARGE) sz = kwVal(kw);
    else if (!parseLen(w[i], wl[i], sz)) return;
    ++i;
    o.add(P_FONT_STYLE, st);
    o.add(P_FONT_WEIGHT, wt);
    o.add(P_FONT_SIZE, sz);
    if (i < k && wl[i] == 1 && w[i][0] == '/') {
        ++i;
        Val lh;
        if (i < k && parseLen(w[i], wl[i], lh, true)) o.add(P_LINE_HEIGHT, lh);
        ++i;
    }
    if (i < k) fontFamily(o, w[i], (int)(v + vl - w[i]));
}

// Адреса фоновых картинок: в Style лежит только номер. Таблица общая на все страницы,
// одинаковые адреса делят место; больше 4096 разных - новые фоны не показываются.
constexpr int MAX_URLS = 4096;
char* g_urls[MAX_URLS];
int g_nurls = 0;
Lock g_urlLk;

u16 internUrl(const char* s, int n) {
    if (n <= 0 || n > 2000) return 0;
    Guard g(g_urlLk);
    for (int i = 0; i < g_nurls; ++i) if ((int)strlen(g_urls[i]) == n && !memcmp(g_urls[i], s, (u64)n)) return (u16)(i + 1);
    if (g_nurls >= MAX_URLS) return 0;
    char* d = static_cast<char*>(heap::kmalloc((u64)n + 1));
    if (!d) return 0;
    memcpy(d, s, (u64)n); d[n] = 0;
    g_urls[g_nurls] = d;
    return (u16)++g_nurls;
}

// url(...) в значении: адрес без кавычек. false - url нет.
bool findUrl(const char* v, int vl, const char*& u, int& ul) {
    for (int i = 0; i + 4 <= vl; ++i) {
        if (!eqCiN(v + i, "url(", 4)) continue;
        int a = i + 4;
        while (a < vl && isSpace(v[a])) ++a;
        char q = a < vl && (v[a] == '"' || v[a] == '\'') ? v[a] : 0;
        if (q) ++a;
        int b = a;
        while (b < vl && (q ? v[b] != q : (v[b] != ')' && !isSpace(v[b])))) ++b;
        u = v + a; ul = b - a;
        return ul > 0;
    }
    return false;
}

// Число с единицей: % или px (прочие единицы считаем px). false - не число.
bool bgLen(const char* w, int wl, float& out, bool& pct) {
    int l = parseNum(w, wl, out);
    if (!l) return false;
    pct = l < wl && w[l] == '%';
    if (!pct && l + 2 <= wl && eqCiN(w + l, "em", 2)) out *= 16;
    return true;
}

void emitBgImage(DeclOut& o, const char* v, int vl) {
    Val x; x.kind = VK_LEN; x.color = 0;
    const char* u; int ul;
    if (findUrl(v, vl, u, ul)) x.color = internUrl(u, ul);
    o.add(P_BG_IMAGE, x);
}

void emitBgSize(DeclOut& o, const char* const* w, const int* wl, int k) {
    Val x; x.kind = VK_LEN; x.color = 0; x.num = 0; x.rem = 0; x.em = 0;
    if (k >= 1 && eqLit(w[0], wl[0], "cover")) x.color = 1;
    else if (k >= 1 && eqLit(w[0], wl[0], "contain")) x.color = 2;
    else if (k >= 1) {
        int fl = 0; float a = 0, b = 0; bool pa = false, pb = false;
        if (eqLit(w[0], wl[0], "auto")) fl |= 4; else if (!bgLen(w[0], wl[0], a, pa)) return;
        if (k < 2 || eqLit(w[1], wl[1], "auto")) fl |= 8; else if (!bgLen(w[1], wl[1], b, pb)) fl |= 8;
        if (pa) fl |= 1;
        if (pb) fl |= 2;
        x.color = (fl & 12) == 12 ? 0 : 3;
        x.num = a; x.rem = b; x.em = (float)fl;
    }
    o.add(P_BG_SIZE, x);
}

// background-position: слова и проценты, по одному или два значения.
void emitBgPos(DeclOut& o, const char* const* w, const int* wl, int k) {
    Val x; x.kind = VK_LEN; x.color = 3; x.num = 0; x.rem = 0;
    bool haveX = false, haveY = false;
    for (int i = 0; i < k && i < 4; ++i) {
        float n; bool pct;
        if (eqLit(w[i], wl[i], "left")) { x.num = 0; x.color |= 1; haveX = true; }
        else if (eqLit(w[i], wl[i], "right")) { x.num = 100; x.color |= 1; haveX = true; }
        else if (eqLit(w[i], wl[i], "top")) { x.rem = 0; x.color |= 2; haveY = true; }
        else if (eqLit(w[i], wl[i], "bottom")) { x.rem = 100; x.color |= 2; haveY = true; }
        else if (eqLit(w[i], wl[i], "center")) { if (!haveX) { x.num = 50; haveX = true; } else { x.rem = 50; haveY = true; } }
        else if (bgLen(w[i], wl[i], n, pct)) {
            if (!haveX) { x.num = n; if (!pct) x.color &= ~1u; haveX = true; }
            else { x.rem = n; if (!pct) x.color &= ~2u; haveY = true; }
        }
    }
    if (haveX && !haveY) { x.rem = 50; x.color |= 2; }
    if (!haveX && haveY) { x.num = 50; x.color |= 1; }
    if (!haveX && !haveY) return;
    o.add(P_BG_POS, x);
}

void emitBgRepeat(DeclOut& o, const char* v, int vl) {
    Val x; x.kind = VK_LEN; x.color = 0;
    if (eqLit(v, vl, "no-repeat")) x.color = 1;
    else if (eqLit(v, vl, "repeat-x")) x.color = 2;
    else if (eqLit(v, vl, "repeat-y")) x.color = 3;
    else if (!eqLit(v, vl, "repeat") && !eqLit(v, vl, "round") && !eqLit(v, vl, "space")) return;
    o.add(P_BG_REPEAT, x);
}

// Сокращение background: цвет уже разобран, тут картинка, место, размер и повтор.
// Как в CSS, сокращение сбрасывает их в начальные значения, если они не названы.
void bgShorthand(DeclOut& o, const char* v, int vl) {
    const char* w[16]; int wl[16];
    int k = splitWords(v, vl, w, wl, 16);
    emitBgImage(o, v, vl);
    Val r; r.kind = VK_LEN; r.color = 0; o.add(P_BG_REPEAT, r);
    for (int i = 0; i < k; ++i) emitBgRepeat(o, w[i], wl[i]);
    const char* pw[4]; int pwl[4]; int np = 0;
    int slash = -1;
    for (int i = 0; i < k; ++i) {
        if (wl[i] == 1 && w[i][0] == '/') { slash = i; break; }
        float n; bool pct;
        if (eqLit(w[i], wl[i], "left") || eqLit(w[i], wl[i], "right") || eqLit(w[i], wl[i], "top") ||
            eqLit(w[i], wl[i], "bottom") || eqLit(w[i], wl[i], "center") || bgLen(w[i], wl[i], n, pct)) {
            if (np < 4) { pw[np] = w[i]; pwl[np] = wl[i]; ++np; }
        }
    }
    Val p0; p0.kind = VK_LEN; p0.color = 3; p0.num = 0; p0.rem = 0; o.add(P_BG_POS, p0);
    if (np) emitBgPos(o, pw, pwl, np);
    Val s0; s0.kind = VK_LEN; s0.color = 0; s0.em = 12; o.add(P_BG_SIZE, s0);
    if (slash >= 0 && slash + 1 < k) emitBgSize(o, w + slash + 1, wl + slash + 1, k - slash - 1 > 2 ? 2 : k - slash - 1);
}

void convert(DeclOut& o, const char* nm, int nl, const char* v, int vl) {
    const char* w[8]; int wl[8];
    Val x;
    auto kwProp = [&](u8 prop) { u16 k = kwOf(v, vl); if (k) o.add(prop, kwVal(k)); };
    auto lenProp = [&](u8 prop, bool num = false) {
        if (parseLen(v, vl, x, num)) o.add(prop, x);
        else { u16 k = kwOf(v, vl); if (k == K_NONE_ || k == K_NORMAL || k == K_MAX_CONTENT || k == K_FIT_CONTENT || k == K_MIN_CONTENT) o.add(prop, kwVal(k)); }
    };
    auto is = [&](const char* lit) { return eqLit(nm, nl, lit); };

    if (is("display")) {
        int k = splitWords(v, vl, w, wl, 3);
        if (k == 2) {
            u16 a = kwOf(w[0], wl[0]), b = kwOf(w[1], wl[1]);
            if (a == K_INLINE && (b == K_FLEX)) { o.add(P_DISPLAY, kwVal(K_INLINE_FLEX)); return; }
            if (a == K_INLINE) { o.add(P_DISPLAY, kwVal(K_INLINE_BLOCK)); return; }
            if (b == K_FLEX) { o.add(P_DISPLAY, kwVal(K_FLEX)); return; }
            o.add(P_DISPLAY, kwVal(K_BLOCK)); return;
        }
        kwProp(P_DISPLAY);
    }
    else if (is("color")) { if (parseColorVal(v, vl, x)) o.add(P_COLOR, x); }
    else if (is("background-color")) { if (parseColorVal(v, vl, x)) o.add(P_BG, x); }
    else if (is("background-image")) emitBgImage(o, v, vl);
    else if (is("background-size")) { int k = splitWords(v, vl, w, wl, 8); emitBgSize(o, w, wl, k); }
    else if (is("background-position")) { int k = splitWords(v, vl, w, wl, 8); emitBgPos(o, w, wl, k); }
    else if (is("background-repeat")) { int k = splitWords(v, vl, w, wl, 8); if (k) emitBgRepeat(o, w[0], wl[0]); }
    else if (is("background")) {
        bgShorthand(o, v, vl);
        int k = splitWords(v, vl, w, wl, 8);
        bool found = false;
        for (int i = 0; i < k; ++i) if (parseColorVal(w[i], wl[i], x) && x.kind == VK_COLOR) { o.add(P_BG, x); found = true; }
        if (!found && (kwOf(v, vl) == K_NONE_ || kwOf(v, vl) == K_TRANSPARENT)) { x.kind = VK_COLOR; x.color = 0; o.add(P_BG, x); }
    }
    else if (is("font-size")) {
        u16 k = kwOf(v, vl);
        if (k >= K_SMALLER && k <= K_XXX_LARGE) o.add(P_FONT_SIZE, kwVal(k));
        else if (k == K_INHERIT) { x.kind = VK_INHERIT; o.add(P_FONT_SIZE, x); }
        else if (parseLen(v, vl, x) && x.kind == VK_LEN) o.add(P_FONT_SIZE, x);
    }
    else if (is("font-weight")) {
        float num; int l = parseNum(v, vl, num);
        if (l && l == vl) { x.kind = VK_LEN; x.unit = U_NUM; x.num = num; o.add(P_FONT_WEIGHT, x); }
        else kwProp(P_FONT_WEIGHT);
    }
    else if (is("font-style")) kwProp(P_FONT_STYLE);
    else if (is("font-family")) fontFamily(o, v, vl);
    else if (is("font")) fontShort(o, v, vl);
    else if (is("text-align")) kwProp(P_TEXT_ALIGN);
    else if (is("text-decoration") || is("text-decoration-line")) {
        int k = splitWords(v, vl, w, wl, 6);
        u16 r = K_NONE_;
        for (int i = 0; i < k; ++i) { u16 kk = kwOf(w[i], wl[i]); if (kk == K_UNDERLINE || kk == K_LINE_THROUGH || kk == K_OVERLINE) r = kk; }
        if (k) o.add(P_DECO, kwVal(r));
    }
    else if (is("white-space") || is("white-space-collapse")) kwProp(P_WS);
    else if (is("overflow-wrap") || is("word-wrap") || is("word-break")) kwProp(P_BREAK_WORD);
    else if (is("margin")) boxSides(o, P_MT, v, vl, false);
    else if (is("margin-top") || is("margin-block-start")) lenProp(P_MT);
    else if (is("margin-right") || is("margin-inline-end")) lenProp(P_MR);
    else if (is("margin-bottom") || is("margin-block-end")) lenProp(P_MB);
    else if (is("margin-left") || is("margin-inline-start")) lenProp(P_ML);
    else if (is("margin-inline")) { int k = splitWords(v, vl, w, wl, 2); if (k && parseLen(w[0], wl[0], x)) { o.add(P_ML, x); if (k > 1) parseLen(w[1], wl[1], x); o.add(P_MR, x); } }
    else if (is("margin-block")) { int k = splitWords(v, vl, w, wl, 2); if (k && parseLen(w[0], wl[0], x)) { o.add(P_MT, x); if (k > 1) parseLen(w[1], wl[1], x); o.add(P_MB, x); } }
    else if (is("padding")) boxSides(o, P_PT, v, vl, false);
    else if (is("padding-top") || is("padding-block-start")) lenProp(P_PT);
    else if (is("padding-right") || is("padding-inline-end")) lenProp(P_PR);
    else if (is("padding-bottom") || is("padding-block-end")) lenProp(P_PB);
    else if (is("padding-left") || is("padding-inline-start")) lenProp(P_PL);
    else if (is("padding-inline")) { int k = splitWords(v, vl, w, wl, 2); if (k && parseLen(w[0], wl[0], x)) { o.add(P_PL, x); if (k > 1) parseLen(w[1], wl[1], x); o.add(P_PR, x); } }
    else if (is("padding-block")) { int k = splitWords(v, vl, w, wl, 2); if (k && parseLen(w[0], wl[0], x)) { o.add(P_PT, x); if (k > 1) parseLen(w[1], wl[1], x); o.add(P_PB, x); } }
    else if (is("border")) borderShort(o, -1, v, vl);
    else if (is("border-top") || is("border-block-start")) borderShort(o, 0, v, vl);
    else if (is("border-right") || is("border-inline-end")) borderShort(o, 1, v, vl);
    else if (is("border-bottom") || is("border-block-end")) borderShort(o, 2, v, vl);
    else if (is("border-left") || is("border-inline-start")) borderShort(o, 3, v, vl);
    else if (is("border-width")) {
        int k = splitWords(v, vl, w, wl, 4);
        Val vals[4];
        for (int i = 0; i < k; ++i) if (!borderWidthWord(w[i], wl[i], vals[i])) return;
        if (!k) return;
        Val t = vals[0], r = k > 1 ? vals[1] : t, b = k > 2 ? vals[2] : t, l = k > 3 ? vals[3] : r;
        o.add(P_BWT, t); o.add(P_BWR, r); o.add(P_BWB, b); o.add(P_BWL, l);
    }
    else if (is("border-color")) boxSides(o, P_BCT, v, vl, true);
    else if (is("border-style")) {
        u16 k = kwOf(v, vl);
        if (k == K_NONE_ || k == K_HIDDEN) { x.kind = VK_LEN; x.unit = U_PX; x.num = 0; o.add(P_BWT, x); o.add(P_BWR, x); o.add(P_BWB, x); o.add(P_BWL, x); }
    }
    else if (is("border-top-width")) { if (borderWidthWord(v, vl, x)) o.add(P_BWT, x); }
    else if (is("border-right-width")) { if (borderWidthWord(v, vl, x)) o.add(P_BWR, x); }
    else if (is("border-bottom-width")) { if (borderWidthWord(v, vl, x)) o.add(P_BWB, x); }
    else if (is("border-left-width")) { if (borderWidthWord(v, vl, x)) o.add(P_BWL, x); }
    else if (is("border-top-color")) { if (parseColorVal(v, vl, x)) o.add(P_BCT, x); }
    else if (is("border-right-color")) { if (parseColorVal(v, vl, x)) o.add(P_BCR, x); }
    else if (is("border-bottom-color")) { if (parseColorVal(v, vl, x)) o.add(P_BCB, x); }
    else if (is("border-left-color")) { if (parseColorVal(v, vl, x)) o.add(P_BCL, x); }
    else if (is("border-radius")) { int k = splitWords(v, vl, w, wl, 1); if (k && parseLen(w[0], wl[0], x)) o.add(P_RADIUS, x); }
    else if (is("border-collapse")) kwProp(P_COLLAPSE);
    else if (is("border-spacing")) { int k = splitWords(v, vl, w, wl, 1); if (k && parseLen(w[0], wl[0], x)) o.add(P_SPACING, x); }
    else if (is("width") || is("inline-size")) lenProp(P_WIDTH);
    else if (is("min-width") || is("min-inline-size")) lenProp(P_MIN_WIDTH);
    else if (is("max-width") || is("max-inline-size")) lenProp(P_MAX_WIDTH);
    else if (is("height") || is("block-size")) lenProp(P_HEIGHT);
    else if (is("min-height") || is("min-block-size")) lenProp(P_MIN_HEIGHT);
    else if (is("list-style-type")) kwProp(P_LIST_STYLE);
    else if (is("list-style-position")) kwProp(P_LIST_POS);
    else if (is("list-style")) {
        int k = splitWords(v, vl, w, wl, 4);
        for (int i = 0; i < k; ++i) {
            u16 kk = kwOf(w[i], wl[i]);
            if (kk == K_INSIDE || kk == K_OUTSIDE) o.add(P_LIST_POS, kwVal(kk));
            else if (kk == K_NONE_ || (kk >= K_DISC && kk <= K_UPPER_ROMAN)) o.add(P_LIST_STYLE, kwVal(kk));
        }
    }
    else if (is("visibility")) kwProp(P_VISIBILITY);
    else if (is("float")) kwProp(P_FLOAT);
    else if (is("clear")) kwProp(P_CLEAR);
    else if (is("vertical-align")) kwProp(P_VALIGN);
    else if (is("text-transform")) kwProp(P_TRANSFORM);
    else if (is("position")) kwProp(P_POSITION);
    else if (is("left") || is("inset-inline-start")) lenProp(P_LEFT);
    else if (is("top") || is("inset-block-start")) lenProp(P_TOP);
    else if (is("right") || is("inset-inline-end")) lenProp(P_RIGHT);
    else if (is("bottom") || is("inset-block-end")) lenProp(P_BOTTOM);
    else if (is("inset")) {
        int k = splitWords(v, vl, w, wl, 4);
        static const u8 SIDES[4] = { P_TOP, P_RIGHT, P_BOTTOM, P_LEFT };
        Val sv[4]; int n = 0;
        for (int i = 0; i < k && i < 4; ++i) { if (parseLen(w[i], wl[i], sv[n])) ++n; else { u16 kk = kwOf(w[i], wl[i]); if (kk) sv[n++] = kwVal(kk); } }
        if (n == 1) { sv[1] = sv[2] = sv[3] = sv[0]; }
        else if (n == 2) { sv[2] = sv[0]; sv[3] = sv[1]; }
        else if (n == 3) { sv[3] = sv[1]; }
        if (n) for (int i = 0; i < 4; ++i) o.add(SIDES[i], sv[i]);
    }
    else if (is("transform")) {
        const char* p = v; const char* e = v + vl;
        bool any = false;
        while (p < e) {
            while (p < e && (*p == ' ' || *p == ',')) ++p;
            const char* fs = p; while (p < e && *p != '(') ++p;
            int fl = (int)(p - fs);
            if (p >= e) break;
            const char* as = ++p; int depth = 1;
            while (p < e && depth) { if (*p == '(') ++depth; else if (*p == ')') --depth; if (depth) ++p; }
            const char* ae = p; if (p < e) ++p;
            const char* aw[3]; int al[3]; int na = 0;
            for (const char* q = as; q < ae && na < 3;) {
                while (q < ae && (*q == ' ' || *q == ',')) ++q;
                if (q >= ae) break;
                const char* st = q; while (q < ae && *q != ',' && *q != ' ') ++q;
                aw[na] = st; al[na] = (int)(q - st); ++na;
            }
            Val tv;
            bool isT = eqLit(fs, fl, "translate") || eqLit(fs, fl, "translate3d");
            if ((isT || eqLit(fs, fl, "translateX")) && na >= 1 && parseLen(aw[0], al[0], tv)) { o.add(P_XLATE_X, tv); any = true; }
            if (isT && na >= 2 && parseLen(aw[1], al[1], tv)) { o.add(P_XLATE_Y, tv); any = true; }
            if (eqLit(fs, fl, "translateY") && na >= 1 && parseLen(aw[0], al[0], tv)) { o.add(P_XLATE_Y, tv); any = true; }
        }
        (void)any;
    }
    else if (is("flex-direction")) kwProp(P_FLEX_DIR);
    else if (is("flex-flow")) { int k = splitWords(v, vl, w, wl, 2); for (int i = 0; i < k; ++i) { u16 kk = kwOf(w[i], wl[i]); if (kk >= K_ROW && kk <= K_COLUMN_REVERSE) o.add(P_FLEX_DIR, kwVal(kk)); } }
    else if (is("line-height")) lenProp(P_LINE_HEIGHT, true);
    else if (is("clip") || is("clip-path")) { if (hasSub(v, vl, "rect(0") || hasSub(v, vl, "rect(1px") || hasSub(v, vl, "inset(50%")) o.add(P_CLIP, kwVal(K_HIDDEN)); }
    else if (is("box-sizing")) kwProp(P_BOX_SIZING);
    else if (is("text-indent")) lenProp(P_INDENT);
    else if (is("overflow") || is("overflow-x")) kwProp(P_OVERFLOW);
    else if (is("flex-wrap")) kwProp(P_FLEX_WRAP);
    else if (is("z-index")) {
        float num; int l = parseNum(v, vl, num);
        if (l && l == vl) { x.kind = VK_LEN; x.unit = U_NUM; x.num = num; o.add(P_ZINDEX, x); }
    }
    else if (is("flex-grow") || is("flex-shrink")) {
        float num; int l = parseNum(v, vl, num);
        if (l && l == vl) { x.kind = VK_LEN; x.unit = U_NUM; x.num = num; o.add(is("flex-grow") ? P_GROW : P_SHRINK, x); }
    }
    else if (is("flex-basis")) lenProp(P_BASIS);
    else if (is("flex")) {
        int k = splitWords(v, vl, w, wl, 3);
        Val g, sh, b;
        g.kind = sh.kind = VK_LEN; g.unit = sh.unit = U_NUM;
        u16 kw0 = k ? kwOf(w[0], wl[0]) : 0;
        if (kw0 == K_NONE_) { g.num = 0; sh.num = 0; b.kind = VK_AUTO; }
        else if (kw0 == K_AUTO) { g.num = 1; sh.num = 1; b.kind = VK_AUTO; }
        else if (kw0 == K_INITIAL) { g.num = 0; sh.num = 1; b.kind = VK_AUTO; }
        else {
            g.num = 0; sh.num = 1; b.kind = VK_LEN; b.unit = U_PX; b.num = 0;
            int gi = 0;
            bool basisSet = false;
            for (int i = 0; i < k; ++i) {
                float num; int l = parseNum(w[i], wl[i], num);
                if (l && l == wl[i]) { if (gi == 0) g.num = num; else sh.num = num; ++gi; }
                else if (parseLen(w[i], wl[i], b)) { basisSet = true; if (gi == 0) g.num = 1; }
            }
            (void)basisSet;
        }
        o.add(P_GROW, g); o.add(P_SHRINK, sh); o.add(P_BASIS, b);
    }
    else if (is("flex-flow")) {
        int k = splitWords(v, vl, w, wl, 2);
        for (int i = 0; i < k; ++i) {
            u16 kk = kwOf(w[i], wl[i]);
            if (kk >= K_ROW && kk <= K_COLUMN_REVERSE) o.add(P_FLEX_DIR, kwVal(kk));
            if (kk == K_WRAP || kk == K_NOWRAP || kk == K_WRAP_REVERSE) o.add(P_FLEX_WRAP, kwVal(kk));
        }
    }
    else if (is("justify-content")) {
        int k = splitWords(v, vl, w, wl, 2);
        if (k) { u16 kk = kwOf(w[k - 1], wl[k - 1]); if (kk) o.add(P_JUSTIFY, kwVal(kk)); }
    }
    else if (is("align-items")) { int k = splitWords(v, vl, w, wl, 2); if (k) { u16 kk = kwOf(w[k - 1], wl[k - 1]); if (kk) o.add(P_ALIGN_ITEMS, kwVal(kk)); } }
    else if (is("align-self")) { int k = splitWords(v, vl, w, wl, 2); if (k) { u16 kk = kwOf(w[k - 1], wl[k - 1]); if (kk) o.add(P_ALIGN_SELF, kwVal(kk)); } }
    else if (is("gap") || is("grid-gap")) {
        int k = splitWords(v, vl, w, wl, 2);
        if (k && parseLen(w[0], wl[0], x)) { o.add(P_GAP_ROW, x); if (k > 1) parseLen(w[1], wl[1], x); o.add(P_GAP_COL, x); }
    }
    else if (is("grid-column") || is("grid-column-start") || is("grid-column-end") || is("grid-area")) {
        const char* e = v + vl;
        const char* parts[4]; int pl[4]; int np = 0;
        const char* s = v;
        while (np < 4) { const char* q = s; while (q < e && *q != '/') ++q; parts[np] = s; pl[np] = (int)(q - s); ++np; if (q >= e) break; s = q + 1; }
        int a = 0, b = 0, sa = 0, sb = 0;
        bool ok = true;
        if (is("grid-area")) { if (np >= 2) ok = gridLine(parts[1], pl[1], a, sa) && (np < 4 || gridLine(parts[3], pl[3], b, sb)); else ok = false; }
        else if (is("grid-column-end")) ok = gridLine(parts[0], pl[0], b, sb);
        else { ok = gridLine(parts[0], pl[0], a, sa); if (ok && np > 1 && is("grid-column")) ok = gridLine(parts[1], pl[1], b, sb); }
        if (ok) {
            x.kind = VK_LEN; x.unit = U_NUM;
            x.num = (float)a; x.pct = (float)b; x.em = (float)(sa ? sa : sb);
            x.rem = is("grid-column-start") ? 1 : is("grid-column-end") ? 2 : 3;
            o.add(P_GRID_COL, x);
        }
    }
    else if (is("column-gap") || is("grid-column-gap")) lenProp(P_GAP_COL);
    else if (is("row-gap") || is("grid-row-gap")) lenProp(P_GAP_ROW);
    else if (is("grid-template-columns") || is("grid-template")) {
        const char* e = v + vl;
        if (is("grid-template")) { const char* sl = v; while (sl < e && *sl != '/') ++sl; if (sl >= e) return; v = sl + 1; vl = (int)(e - v); }
        int count = 0; float minPx = 0;
        int i = 0;
        while (i < vl) {
            while (i < vl && isSpace(v[i])) ++i;
            if (i >= vl) break;
            if (v[i] == '[') { while (i < vl && v[i] != ']') ++i; ++i; continue; }
            int st = i, d = 0;
            while (i < vl && (d || !isSpace(v[i]))) { if (v[i] == '(') ++d; else if (v[i] == ')') --d; ++i; }
            const char* t = v + st; int tl = i - st;
            if (tl > 7 && eqCiN(t, "repeat(", 7)) {
                int a = 7; while (a < tl && isSpace(t[a])) ++a;
                if (a + 9 <= tl && (eqCiN(t + a, "auto-fill", 9) || eqCiN(t + a, "auto-fit", 8))) {
                    const char* mm = t + a; int ml = tl - a;
                    for (int q = 0; q + 7 < ml; ++q) if (eqCiN(mm + q, "minmax(", 7)) {
                        int r0 = q + 7; while (r0 < ml && isSpace(mm[r0])) ++r0;
                        int r1 = r0; while (r1 < ml && mm[r1] != ',' && mm[r1] != ')') ++r1;
                        Val mv; if (parseLen(mm + r0, r1 - r0, mv) && mv.kind == VK_LEN) minPx = mv.unit == U_REM || mv.unit == U_EM ? mv.num * 16 : mv.num;
                        break;
                    }
                    if (!minPx) { int r0 = a; while (r0 < tl && t[r0] != ',') ++r0; ++r0; while (r0 < tl && isSpace(t[r0])) ++r0; int r1 = r0; while (r1 < tl && t[r1] != ')' && !isSpace(t[r1])) ++r1; Val mv; if (parseLen(t + r0, r1 - r0, mv) && mv.kind == VK_LEN && mv.unit != U_PCT) minPx = mv.unit == U_REM || mv.unit == U_EM ? mv.num * 16 : mv.num; }
                    count = 1;
                    break;
                }
                float rep; int l = parseNum(t + a, tl - a, rep);
                if (!l) return;

                int inner = 0, q = a + l;
                while (q < tl && t[q] != ',') ++q;
                ++q;
                while (q < tl - 1) {
                    while (q < tl - 1 && isSpace(t[q])) ++q;
                    if (q >= tl - 1) break;
                    int d2 = 0; int s2 = q;
                    while (q < tl - 1 && (d2 || !isSpace(t[q]))) { if (t[q] == '(') ++d2; else if (t[q] == ')') --d2; ++q; }
                    if (q > s2) ++inner;
                }
                count += (int)rep * (inner ? inner : 1);
                continue;
            }
            if (eqLit(t, tl, "none") || eqLit(t, tl, "subgrid") || eqLit(t, tl, "masonry")) { count = 0; break; }
            ++count;
        }
        x.kind = VK_LEN; x.unit = U_NUM; x.num = (float)count; x.pct = minPx;
        x.color = minPx ? 0 : parseTracks(v, vl);
        o.add(P_GRID_COLS, x);
    }
}

bool parseCompound(StyleSet* set, const char*& s, const char* e, Compound& c, u32& spec, int depth);

GridTracks g_tracks[256];
int g_ntracks = 0;
Lock g_trLk;

u16 internTracks(const GridTracks& t) {
    g_trLk.lock();
    for (int i = 0; i < g_ntracks; ++i) {
        const GridTracks& o = g_tracks[i];
        if (o.n != t.n) continue;
        bool same = true;
        for (int k = 0; k < t.n && same; ++k) same = o.t[k].v == t.t[k].v && o.t[k].mn == t.t[k].mn && o.t[k].kind == t.t[k].kind;
        if (same) { g_trLk.unlock(); return (u16)(i + 1); }
    }
    u16 h = 0;
    if (g_ntracks < 256) { g_tracks[g_ntracks] = t; h = (u16)++g_ntracks; }
    g_trLk.unlock();
    return h;
}

bool trackLen(const char* t, int tl, float& px, u8& kind) {
    while (tl && isSpace(*t)) { ++t; --tl; }
    while (tl && isSpace(t[tl - 1])) --tl;
    if (eqLit(t, tl, "auto") || eqLit(t, tl, "min-content") || eqLit(t, tl, "max-content") || (tl > 12 && eqCiN(t, "fit-content(", 12))) { kind = GT_AUTO; px = 0; return true; }
    float n; int l = parseNum(t, tl, n);
    if (!l) return false;
    if (tl - l == 2 && eqCiN(t + l, "fr", 2)) { kind = GT_FR; px = n; return true; }
    Val v;
    if (!parseLen(t, tl, v) || v.kind != VK_LEN) return false;
    if (v.unit == U_PCT) { kind = GT_PCT; px = v.num; return true; }
    kind = GT_PX;
    px = v.unit == U_EM || v.unit == U_REM ? v.num * 16 : v.num;
    return v.unit == U_PX || v.unit == U_EM || v.unit == U_REM || v.unit == U_NUM;
}

bool addTrack(GridTracks& g, const char* t, int tl) {
    if (g.n >= 24) return true;
    GridTrack tr{0, 0, GT_AUTO};
    if (tl > 7 && eqCiN(t, "minmax(", 7)) {
        int c = 7; while (c < tl && t[c] != ',') ++c;
        if (c >= tl) return false;
        float a, b; u8 ka, kb;
        if (!trackLen(t + 7, c - 7, a, ka) || !trackLen(t + c + 1, tl - c - 2, b, kb)) return false;
        tr.kind = kb; tr.v = b;
        if (ka == GT_PX) tr.mn = a;
        if (kb == GT_AUTO && ka == GT_PX) { tr.kind = GT_FR; tr.v = 1; }
    } else if (!trackLen(t, tl, tr.v, tr.kind)) return false;
    g.t[g.n++] = tr;
    return true;
}

u16 parseTracks(const char* v, int vl) {
    GridTracks g{};
    int i = 0;
    while (i < vl) {
        while (i < vl && isSpace(v[i])) ++i;
        if (i >= vl) break;
        if (v[i] == '[') { while (i < vl && v[i] != ']') ++i; ++i; continue; }
        int st = i, d = 0;
        while (i < vl && (d || !isSpace(v[i]))) { if (v[i] == '(') ++d; else if (v[i] == ')') --d; ++i; }
        const char* t = v + st; int tl = i - st;
        if (tl > 7 && eqCiN(t, "repeat(", 7)) {
            float rep; int a = 7; while (a < tl && isSpace(t[a])) ++a;
            int l = parseNum(t + a, tl - a, rep);
            if (!l) return 0;
            int q = a + l; while (q < tl && t[q] != ',') ++q; ++q;
            const char* body = t + q; int bl = tl - 1 - q;
            for (int r = 0; r < (int)rep && g.n < 24; ++r) {
                int k = 0;
                while (k < bl) {
                    while (k < bl && isSpace(body[k])) ++k;
                    if (k >= bl) break;
                    if (body[k] == '[') { while (k < bl && body[k] != ']') ++k; ++k; continue; }
                    int s2 = k, d2 = 0;
                    while (k < bl && (d2 || !isSpace(body[k]))) { if (body[k] == '(') ++d2; else if (body[k] == ')') --d2; ++k; }
                    if (!addTrack(g, body + s2, k - s2)) return 0;
                }
            }
            continue;
        }
        if (!addTrack(g, t, tl)) return 0;
    }
    return g.n ? internTracks(g) : 0;
}

bool gridLine(const char* t, int tl, int& line, int& span) {
    while (tl && isSpace(*t)) { ++t; --tl; }
    while (tl && isSpace(t[tl - 1])) --tl;
    line = 0; span = 0;
    if (!tl || eqLit(t, tl, "auto")) return true;
    if (tl > 4 && eqCiN(t, "span", 4)) { float n; int a = 4; while (a < tl && isSpace(t[a])) ++a; if (parseNum(t + a, tl - a, n)) span = (int)n; return true; }
    float n; int l = parseNum(t, tl, n);
    if (l == tl) { line = (int)n; return true; }
    return false;
}

bool parseNth(const char* s, const char* e, i16& A, i16& B) {
    while (s < e && isSpace(*s)) ++s;
    while (e > s && isSpace(e[-1])) --e;
    if (e - s == 3 && eqLit(s, 3, "odd")) { A = 2; B = 1; return true; }
    if (e - s == 4 && eqLit(s, 4, "even")) { A = 2; B = 0; return true; }
    int a = 0, b = 0;
    int sign = 1;
    if (s < e && (*s == '+' || *s == '-')) { if (*s == '-') sign = -1; ++s; }
    int v = 0; bool dig = false;
    while (s < e && *s >= '0' && *s <= '9') { v = v * 10 + (*s++ - '0'); dig = true; }
    if (s < e && (*s == 'n' || *s == 'N')) {
        ++s;
        a = sign * (dig ? v : 1);
        while (s < e && isSpace(*s)) ++s;
        if (s < e) {
            int bs = 1;
            if (*s == '+') ++s; else if (*s == '-') { bs = -1; ++s; } else return false;
            while (s < e && isSpace(*s)) ++s;
            int w = 0; bool d2 = false;
            while (s < e && *s >= '0' && *s <= '9') { w = w * 10 + (*s++ - '0'); d2 = true; }
            if (!d2) return false;
            b = bs * w;
        }
    } else {
        if (!dig) return false;
        b = sign * v;
    }
    if (s != e) return false;
    A = (i16)a; B = (i16)b;
    return true;
}

bool parseNot(StyleSet* set, const char* s, const char* e, Compound& c, u32& spec, int depth) {
    Compound tmp[4]; int k = 0;
    while (s < e && k < 4) {
        while (s < e && (isSpace(*s) || *s == ',')) ++s;
        if (s >= e) break;
        u32 sp = 0;
        if (!parseCompound(set, s, e, tmp[k], sp, depth + 1)) return false;
        while (s < e && isSpace(*s)) ++s;
        if (s < e && *s != ',') return false;
        spec += sp;
        ++k;
    }
    if (!k) return false;
    c.nots = static_cast<Compound*>(set->a->alloc(sizeof(Compound) * (u64)k));
    if (!c.nots) return false;
    for (int i = 0; i < k; ++i) c.nots[i] = tmp[i];
    c.nnot = (u8)k;
    return true;
}

bool parseCompound(StyleSet* set, const char*& s, const char* e, Compound& c, u32& spec, int depth) {
    const char* clsTmp[16]; int ncls = 0;
    AttrSel attrTmp[8]; int nattr = 0;
    bool any = false;
    if (s < e && *s == '*') { ++s; any = true; }
    else if (s < e && isIdent(*s)) {
        const char* st = s; while (s < e && isIdent(*s)) ++s;
        u16 t = tagFromName(st, (int)(s - st));
        c.tag = t;
        if (!t) {
            char* nm = set->a->dup(st, (int)(s - st));
            for (char* q = nm; *q; ++q) *q = lower(*q);
            c.tagName = nm;
            c.tag = T_UNKNOWN;
        }
        spec += 1;
        any = true;
    }
    while (s < e) {
        char ch = *s;
        if (ch == '#') {
            const char* st = ++s; while (s < e && isIdent(*s)) ++s;
            if (s == st) return false;
            c.id = set->a->dup(st, (int)(s - st));
            spec += 1 << 16;
        } else if (ch == '.') {
            const char* st = ++s; while (s < e && (isIdent(*s) || (*s == '\\' && s + 1 < e))) { if (*s == '\\') ++s; ++s; }
            if (s == st || ncls >= 16) return false;

            char* nm = static_cast<char*>(set->a->alloc((u64)(s - st) + 1));
            int k = 0; for (const char* q = st; q < s; ++q) { if (*q == '\\') continue; nm[k++] = *q; }
            nm[k] = 0;
            clsTmp[ncls++] = nm;
            spec += 1 << 8;
        } else if (ch == '[') {
            ++s;
            while (s < e && isSpace(*s)) ++s;
            const char* st = s; while (s < e && (isIdent(*s) || *s == ':')) ++s;
            int an = (int)(s - st);
            while (s < e && isSpace(*s)) ++s;
            AttrSel as{}; as.op = AO_HAS;
            if (s < e && *s != ']') {
                char op = *s;
                if (op == '=') { as.op = AO_EQ; ++s; }
                else if (s + 1 < e && s[1] == '=') {
                    as.op = op == '~' ? AO_WORD : op == '^' ? AO_PREFIX : op == '$' ? AO_SUFFIX : op == '*' ? AO_SUB : op == '|' ? AO_DASH : 255;
                    if (as.op == 255) return false;
                    s += 2;
                } else return false;
                while (s < e && isSpace(*s)) ++s;
                const char* vs; int vl;
                if (s < e && (*s == '"' || *s == '\'')) { char q = *s++; vs = s; while (s < e && *s != q) ++s; vl = (int)(s - vs); if (s < e) ++s; }
                else { vs = s; while (s < e && *s != ']' && !isSpace(*s)) ++s; vl = (int)(s - vs); }
                as.val = set->a->dup(vs, vl);
                while (s < e && isSpace(*s)) ++s;
                if (s < e && (*s == 'i' || *s == 'I')) { as.ci = true; ++s; }
                while (s < e && isSpace(*s)) ++s;
            }
            if (s >= e || *s != ']') return false;
            ++s;
            char* nm = set->a->dup(st, an);
            for (char* q = nm; *q; ++q) *q = lower(*q);
            as.name = nm;
            if (nattr >= 8) return false;
            attrTmp[nattr++] = as;
            spec += 1 << 8;
        } else if (ch == ':') {
            ++s;
            if (s < e && *s == ':') return false;
            const char* st = s; while (s < e && isIdent(*s)) ++s;
            int pl = (int)(s - st);
            const char* args = nullptr; const char* argsEnd = nullptr;
            if (s < e && *s == '(') {
                int d = 1; args = ++s;
                while (s < e && d) { if (*s == '(') ++d; else if (*s == ')') --d; if (d) ++s; }
                argsEnd = s;
                if (s < e) ++s;
            }
            if (eqLit(st, pl, "first-child")) c.pseudo |= PS_FIRST;
            else if (eqLit(st, pl, "last-child")) c.pseudo |= PS_LAST;
            else if (eqLit(st, pl, "only-child")) c.pseudo |= PS_ONLY;
            else if (eqLit(st, pl, "root")) c.pseudo |= PS_ROOT;
            else if (eqLit(st, pl, "empty")) c.pseudo |= PS_EMPTY;
            else if (eqLit(st, pl, "link") || eqLit(st, pl, "visited") || eqLit(st, pl, "any-link")) c.pseudo |= PS_LINK;
            else if (eqLit(st, pl, "checked")) c.pseudo |= PS_CHECKED;
            else if (eqLit(st, pl, "disabled")) c.pseudo |= PS_DISABLED;
            else if (eqLit(st, pl, "enabled")) c.pseudo |= PS_ENABLED;
            else if (eqLit(st, pl, "first-of-type")) c.pseudo |= PS_FIRST_T;
            else if (eqLit(st, pl, "last-of-type")) c.pseudo |= PS_LAST_T;
            else if (args && !(c.pseudo & PS_NTH) && (eqLit(st, pl, "nth-child") || eqLit(st, pl, "nth-last-child") || eqLit(st, pl, "nth-of-type") || eqLit(st, pl, "nth-last-of-type"))) {
                if (!parseNth(args, argsEnd, c.nthA, c.nthB)) return false;
                c.nthKind = eqLit(st, pl, "nth-child") ? NTH_CHILD : eqLit(st, pl, "nth-last-child") ? NTH_LAST : eqLit(st, pl, "nth-of-type") ? NTH_TYPE : NTH_LAST_TYPE;
                c.pseudo |= PS_NTH;
            }
            else if (eqLit(st, pl, "not") && args && depth < 2) { if (!parseNot(set, args, argsEnd, c, spec, depth)) return false; }
            else if ((eqLit(st, pl, "where") || eqLit(st, pl, "is")) && args && depth < 2) {
                const char* q = args;
                u32 sp = 0;
                Compound inner;
                if (!parseCompound(set, q, argsEnd, inner, sp, depth + 1)) return false;
                while (q < argsEnd && isSpace(*q)) ++q;
                if (q != argsEnd) return false;
                if (inner.tag && !c.tag) { c.tag = inner.tag; c.tagName = inner.tagName; }
                if (inner.id) c.id = inner.id;
                for (int i = 0; i < inner.ncls && ncls < 16; ++i) clsTmp[ncls++] = inner.cls[i];
                for (int i = 0; i < inner.nattr && nattr < 8; ++i) attrTmp[nattr++] = inner.attrs[i];
                c.pseudo |= inner.pseudo;
                if (eqLit(st, pl, "is")) spec += sp;
            }
            else return false;
            spec += 1 << 8;
        } else break;
    }
    if (!any && !c.id && !ncls && !nattr && !c.pseudo && !c.nnot) return false;
    if (ncls) {
        c.cls = static_cast<const char**>(set->a->alloc(sizeof(char*) * (u64)ncls));
        for (int i = 0; i < ncls; ++i) c.cls[i] = clsTmp[i];
        c.ncls = (u8)ncls;
    }
    if (nattr) {
        c.attrs = static_cast<AttrSel*>(set->a->alloc(sizeof(AttrSel) * (u64)nattr));
        for (int i = 0; i < nattr; ++i) c.attrs[i] = attrTmp[i];
        c.nattr = (u8)nattr;
    }
    return true;
}

bool parseSelector(StyleSet* set, const char* s, const char* e, Selector& out) {
    Compound parts[16]; int n = 0;
    u32 spec = 0;
    char comb = 0;
    while (s < e) {
        bool ws = false;
        while (s < e && isSpace(*s)) { ++s; ws = true; }
        if (s >= e) break;
        if (*s == '>' || *s == '+' || *s == '~') { comb = *s++; continue; }
        if (n && !comb && ws) comb = ' ';
        if (n >= 16) return false;
        parts[n] = Compound{};
        if (!parseCompound(set, s, e, parts[n], spec, 0)) return false;
        parts[n].comb = n ? (comb ? comb : ' ') : 0;
        if (n && !comb && !ws) return false;
        comb = 0;
        ++n;
    }
    if (!n || comb) return false;
    out.parts = static_cast<Compound*>(set->a->alloc(sizeof(Compound) * (u64)n));
    if (!out.parts) return false;
    for (int i = 0; i < n; ++i) out.parts[i] = parts[i];
    out.n = n;
    out.spec = spec;
    return true;
}

void indexRule(StyleSet* set, Rule* r) {
    const Compound& c = r->sel.parts[r->sel.n - 1];
    RuleRef* ref = static_cast<RuleRef*>(set->a->alloc(sizeof(RuleRef)));
    if (!ref) return;
    ref->r = r;
    RuleRef** list;
    if (c.id) list = &set->byId[hashZ(c.id) & (HB - 1)];
    else if (c.ncls) list = &set->byClass[hashZ(c.cls[0]) & (HB - 1)];
    else if (c.tag && c.tag != T_UNKNOWN) list = &set->byTag[c.tag];
    else if (c.tagName) list = &set->byName[hashZ(c.tagName) & 63];
    else list = &set->any;

    ref->next = nullptr;
    while (*list) list = &(*list)->next;
    *list = ref;
    ++set->nrules;
}

void build(StyleSet* set) {
    if (set->built) return;
    set->built = true;
    static Decl tmp[256];
    StyleSet::Pending* from = set->builtTail ? set->builtTail->next : set->pend;
    set->builtTail = set->pendTail;
    for (StyleSet::Pending* p = from; p; p = p->next) {
        DeclOut o{tmp, 0, 256, false};
        for (int i = 0; i < p->nd; ++i) {
            const RawDecl& rd = p->d[i];
            o.imp = rd.imp;
            bool custom = rd.nl > 2 && rd.name[0] == '-' && rd.name[1] == '-';
            if (custom || hasSub(rd.val, rd.vl, "var(")) {
                if (o.n >= o.cap) continue;
                Decl& d = o.d[o.n++];
                d = Decl{};
                d.prop = custom ? P_CUSTOM : P_DEFER; d.important = rd.imp;
                d.name = rd.name; d.nameLen = (u16)(rd.nl > 65535 ? 65535 : rd.nl);
                d.raw = rd.val; d.rawLen = (u16)(rd.vl > 65535 ? 65535 : rd.vl);
                d.hash = hashStr(rd.name, rd.nl);
            } else convert(o, rd.name, rd.nl, rd.val, rd.vl);
        }
        if (!o.n) continue;
        Decl* d = static_cast<Decl*>(set->a->alloc(sizeof(Decl) * (u64)o.n));
        if (!d) return;
        memcpy(d, tmp, sizeof(Decl) * (usize)o.n);

        const char* s = p->sel; const char* e = p->sel + p->sl;
        u32 ord = set->order++;
        while (s < e) {
            const char* st = s; int depth = 0;
            while (s < e && !(*s == ',' && depth == 0)) { if (*s == '(') ++depth; else if (*s == ')') --depth; ++s; }
            Selector sel;
            if (parseSelector(set, st, s, sel)) {
                Rule* r = static_cast<Rule*>(set->a->alloc(sizeof(Rule)));
                if (r) { r->sel = sel; r->decls = d; r->nd = o.n; r->order = ord; r->origin = p->origin; indexRule(set, r); }
                for (int k = 0; k < sel.n; ++k) if (sel.parts[k].pseudo & PS_CHECKED) set->stateful = true;
            }
            if (s < e) ++s;
        }
    }
}

Node* prevElement(Node* e) {
    if (!e->parent) return nullptr;
    Node* prev = nullptr;
    for (Node* c = e->parent->first; c && c != e; c = c->next) if (c->isElement()) prev = c;
    return prev;
}
Node* nextElement(Node* e) {
    for (Node* c = e->next; c; c = c->next) if (c->isElement()) return c;
    return nullptr;
}

bool hasClass(const Node* e, const char* c) {
    for (int i = 0; i < e->nclasses; ++i) if (!strcmp(e->classes[i], c)) return true;
    return false;
}

bool cmpCi(const char* a, const char* b, int n, bool ci) { return ci ? eqCiN(a, b, n) : !memcmp(a, b, (usize)n); }

bool matchAttr(const Node* e, const AttrSel& a) {
    const char* v = e->attr(a.name);
    if (!v) return false;
    if (a.op == AO_HAS) return true;
    int vl = (int)strlen(v), al = (int)strlen(a.val);
    switch (a.op) {
        case AO_EQ: return vl == al && cmpCi(v, a.val, al, a.ci);
        case AO_PREFIX: return al && vl >= al && cmpCi(v, a.val, al, a.ci);
        case AO_SUFFIX: return al && vl >= al && cmpCi(v + vl - al, a.val, al, a.ci);
        case AO_SUB: for (int i = 0; al && i + al <= vl; ++i) if (cmpCi(v + i, a.val, al, a.ci)) return true; return false;
        case AO_DASH: return (vl == al || (vl > al && v[al] == '-')) && cmpCi(v, a.val, al, a.ci);
        case AO_WORD:
            for (int i = 0; i < vl;) {
                while (i < vl && isSpace(v[i])) ++i;
                int s = i; while (i < vl && !isSpace(v[i])) ++i;
                if (i - s == al && cmpCi(v + s, a.val, al, a.ci)) return true;
            }
            return false;
    }
    return false;
}

bool sameType(Node* a, Node* b) {
    if (a->tag != b->tag) return false;
    return a->tag != T_UNKNOWN || (a->name && b->name && !strcmp(a->name, b->name));
}

int elementIndex(Node* e, bool fromEnd) {
    int i = 1;
    for (Node* k = fromEnd ? nextElement(e) : prevElement(e); k; k = fromEnd ? nextElement(k) : prevElement(k)) ++i;
    return i;
}

int sameTypeIndex(Node* e, bool fromEnd) {
    int i = 1;
    for (Node* k = fromEnd ? nextElement(e) : prevElement(e); k; k = fromEnd ? nextElement(k) : prevElement(k))
        if (sameType(k, e)) ++i;
    return i;
}

bool matchCompound(const Compound& c, Node* e) {
    if (c.tagName) { if (e->tag != T_UNKNOWN || !e->name || strcmp(e->name, c.tagName)) return false; }
    else if (c.tag && e->tag != c.tag) return false;
    if (c.id && (!e->id || strcmp(e->id, c.id))) return false;
    for (int i = 0; i < c.ncls; ++i) if (!hasClass(e, c.cls[i])) return false;
    for (int i = 0; i < c.nattr; ++i) if (!matchAttr(e, c.attrs[i])) return false;
    if (c.pseudo) {
        if ((c.pseudo & PS_ROOT) && e->tag != T_HTML) return false;
        if ((c.pseudo & PS_LINK) && !(e->tag == T_A && e->hasAttr("href"))) return false;
        if ((c.pseudo & (PS_FIRST | PS_ONLY)) && prevElement(e)) return false;
        if ((c.pseudo & (PS_LAST | PS_ONLY)) && nextElement(e)) return false;
        if (c.pseudo & PS_EMPTY) for (Node* k = e->first; k; k = k->next) if (k->isElement() || (k->tag == T_TEXT && k->textLen)) return false;
        if ((c.pseudo & PS_CHECKED) && !(e->tag == T_OPTION ? e->hasAttr("selected") : e->checked)) return false;
        if (c.pseudo & (PS_DISABLED | PS_ENABLED)) {
            bool form = e->tag == T_INPUT || e->tag == T_BUTTON || e->tag == T_SELECT || e->tag == T_TEXTAREA || e->tag == T_OPTION;
            if (!form) return false;
            if (((c.pseudo & PS_DISABLED) != 0) != e->hasAttr("disabled")) return false;
        }
        if ((c.pseudo & PS_FIRST_T) && sameTypeIndex(e, false) != 1) return false;
        if ((c.pseudo & PS_LAST_T) && sameTypeIndex(e, true) != 1) return false;
        if (c.pseudo & PS_NTH) {
            int i = c.nthKind == NTH_CHILD ? elementIndex(e, false) : c.nthKind == NTH_LAST ? elementIndex(e, true)
                  : sameTypeIndex(e, c.nthKind == NTH_LAST_TYPE);
            int d = i - c.nthB;
            if (c.nthA == 0) { if (d) return false; }
            else if (d % c.nthA || d / c.nthA < 0) return false;
        }
    }
    for (int i = 0; i < c.nnot; ++i) if (matchCompound(c.nots[i], e)) return false;
    return true;
}

bool matchFrom(const Selector& s, int idx, Node* e) {
    if (!matchCompound(s.parts[idx], e)) return false;
    if (idx == 0) return true;
    char comb = s.parts[idx].comb;
    if (comb == '>') { Node* p = e->parent; return p && p->isElement() && matchFrom(s, idx - 1, p); }
    if (comb == ' ') {
        for (Node* p = e->parent; p && p->isElement(); p = p->parent) if (matchFrom(s, idx - 1, p)) return true;
        return false;
    }
    if (comb == '+') { Node* p = prevElement(e); return p && matchFrom(s, idx - 1, p); }
    if (comb == '~') {
        if (!e->parent) return false;
        for (Node* c = e->parent->first; c && c != e; c = c->next) if (c->isElement() && matchFrom(s, idx - 1, c)) return true;
        return false;
    }
    return false;
}

struct SelList { Selector s[16]; int n = 0; };

bool parseSelList(StyleSet* set, const char* sel, SelList& out) {
    out.n = 0;
    const char* p = sel;
    while (*p && out.n < 16) {
        const char* st = p;
        int depth = 0;
        while (*p && !(depth == 0 && *p == ',')) { if (*p == '(' || *p == '[') ++depth; else if ((*p == ')' || *p == ']') && depth) --depth; ++p; }
        Selector one;
        if (parseSelector(set, st, p, one) && one.n > 0) out.s[out.n++] = one;
        else return false;
        if (*p == ',') ++p;
    }
    return out.n > 0;
}

bool selListMatch(const SelList& l, Node* e) {
    for (int i = 0; i < l.n; ++i) if (matchFrom(l.s[i], l.s[i].n - 1, e)) return true;
    return false;
}

void queryRec(const SelList& l, Node* n, Node** out, int max, int& cnt) {
    for (Node* k = n->first; k && cnt < max; k = k->next) {
        if (!k->isElement()) continue;
        if (selListMatch(l, k)) out[cnt++] = k;
        queryRec(l, k, out, max, cnt);
    }
}

struct Match { const Decl* d; u64 key; };

struct Ctx {
    StyleSet* set;
    int vw;
    Match* m;
    int nm, cap;
    Arena* a;
    u16 rootFont = 16;
    Decl inl[64];
};

void collectList(Ctx& c, RuleRef* list, Node* e) {
    for (RuleRef* r = list; r; r = r->next) {
        if (!matchFrom(r->r->sel, r->r->sel.n - 1, e)) continue;
        for (int i = 0; i < r->r->nd && c.nm < c.cap; ++i) {
            const Decl& d = r->r->decls[i];
            u64 key = ((u64)d.important << 62) | ((u64)r->r->origin << 60) | ((u64)r->r->sel.spec << 28) | ((u64)(r->r->order & 0xFFFFFF) << 4);
            if (d.important && r->r->origin == 0) key |= 3ull << 60;
            c.m[c.nm].d = &d; c.m[c.nm].key = key + (u64)(i & 15); ++c.nm;
        }
    }
}

void collectSet(Ctx& c, const StyleSet* s, Node* e) {
    if (e->id) collectList(c, s->byId[hashZ(e->id) & (HB - 1)], e);
    for (int i = 0; i < e->nclasses; ++i) {
        u32 h = hashZ(e->classes[i]) & (HB - 1);
        bool dup = false;
        for (int j = 0; j < i; ++j) if ((hashZ(e->classes[j]) & (HB - 1)) == h) { dup = true; break; }
        if (!dup) collectList(c, s->byClass[h], e);
    }
    if (e->tag != T_UNKNOWN) collectList(c, s->byTag[e->tag], e);
    else if (e->name) collectList(c, s->byName[hashZ(e->name) & 63], e);
    collectList(c, s->any, e);
}

void sortMatches(Match* m, int n) {
    for (int i = 1; i < n; ++i) {
        Match x = m[i]; int j = i - 1;
        while (j >= 0 && m[j].key > x.key) { m[j + 1] = m[j]; --j; }
        m[j + 1] = x;
    }
}

int toPx(const Val& v, int fs, int rootFs, int vw, int pctBase) {
    switch (v.unit) {
        case U_PX: return (int)(v.num + (v.num >= 0 ? 0.5f : -0.5f));
        case U_EM: return (int)(v.num * (float)fs + 0.5f);
        case U_REM: return (int)(v.num * (float)rootFs + 0.5f);
        case U_PCT: return (int)(v.num * (float)pctBase / 100.f + 0.5f);
        case U_VW: return (int)(v.num * (float)vw / 100.f + 0.5f);
        case U_VH: return (int)(v.num * 7.f + 0.5f);
        case U_NUM: return (int)(v.num * (float)fs + 0.5f);
        case U_CALC: {
            float r = v.num + v.em * (float)fs + v.rem * (float)rootFs + v.pct * (float)pctBase / 100.f + v.vw * (float)vw / 100.f;
            return (int)(r + (r >= 0 ? 0.5f : -0.5f));
        }
    }
    return 0;
}

i16 clampI16(int v) { return (i16)(v < -30000 ? -30000 : (v > 30000 ? 30000 : v)); }

const u16 FONT_KW[] = { 9, 10, 13, 16, 18, 24, 32, 48 };

void applyFontSize(Style& st, const Style& parent, const Val& v, int rootFs) {
    int pfs = parent.fontSize;
    int fs = st.fontSize;
    if (v.kind == VK_INHERIT) fs = pfs;
    else if (v.kind == VK_KW) {
        if (v.kw == K_SMALLER) fs = pfs * 5 / 6;
        else if (v.kw == K_LARGER) fs = pfs * 6 / 5;
        else if (v.kw >= K_XX_SMALL && v.kw <= K_XXX_LARGE) fs = FONT_KW[v.kw - K_XX_SMALL];
    } else if (v.kind == VK_LEN) {
        if (v.unit == U_PCT) fs = (int)(v.num * (float)pfs / 100.f + 0.5f);
        else if (v.unit == U_EM) fs = (int)(v.num * (float)pfs + 0.5f);
        else fs = toPx(v, pfs, rootFs, 1280, pfs);
    }
    if (fs < 6) fs = 6;
    if (fs > 120) fs = 120;
    st.fontSize = (u16)fs;
}

void applyDecl(Ctx& c, Style& st, const Style& par, const Decl& d) {
    const Val& v = d.v;
    int fs = st.fontSize;
    auto len = [&](int base) { return toPx(v, fs, c.rootFont, c.vw, base); };
    switch (d.prop) {
        case P_DISPLAY:
            if (v.kw) { st.flexBox = v.kw == K_FLEX || v.kw == K_INLINE_FLEX || v.kw == K_GRID || v.kw == K_INLINE_GRID; st.grid = v.kw == K_GRID || v.kw == K_INLINE_GRID; }
            switch (v.kw) {
                case K_NONE_: st.display = D_NONE; break;
                case K_BLOCK: st.display = D_BLOCK; break;
                case K_GRID: st.display = D_FLEX; break;
                case K_FLOW_ROOT: st.display = D_BLOCK; st.overflow = 1; break;
                case K_INLINE: st.display = D_INLINE; break;
                case K_INLINE_BLOCK: case K_INLINE_GRID: st.display = D_INLINE_BLOCK; break;
                case K_INLINE_FLEX: st.display = D_INLINE_BLOCK; break;
                case K_LIST_ITEM: st.display = D_LIST_ITEM; break;
                case K_TABLE: st.display = D_TABLE; break;
                case K_INLINE_TABLE: st.display = D_INLINE_TABLE; break;
                case K_TABLE_ROW: st.display = D_TABLE_ROW; break;
                case K_TABLE_CELL: st.display = D_TABLE_CELL; break;
                case K_TABLE_ROW_GROUP: case K_TABLE_HEADER_GROUP: case K_TABLE_FOOTER_GROUP: st.display = D_TABLE_GROUP; break;
                case K_TABLE_CAPTION: st.display = D_TABLE_CAPTION; break;
                case K_TABLE_COLUMN: case K_TABLE_COLUMN_GROUP: st.display = D_NONE; break;
                case K_INITIAL: case K_UNSET: case K_REVERT: st.display = D_INLINE; break;
                case K_FLEX: st.display = D_FLEX; break;
                case K_CONTENTS: st.display = D_CONTENTS; break;
                default: break;
            }
            break;
        case P_COLOR:
            if (v.kind == VK_COLOR) st.color = v.color;
            else if (v.kind == VK_INHERIT) st.color = par.color;
            break;
        case P_BG: if (v.kind == VK_COLOR) st.bg = v.color; else if (v.kind == VK_KW && v.kw == K_CURRENTCOLOR) st.bg = st.color; break;
        case P_BG_IMAGE: st.bgImg = (u16)v.color; st.bgIdx = -2; break;
        case P_BG_SIZE: st.bgSize = (u8)v.color; st.bgSzFlags = (u8)v.em; st.bgSzW = clampI16((int)v.num); st.bgSzH = clampI16((int)v.rem); break;
        case P_BG_POS: st.bgPosFlags = (u8)v.color; st.bgPosX = clampI16((int)v.num); st.bgPosY = clampI16((int)v.rem); break;
        case P_BG_REPEAT: st.bgRepeat = (u8)v.color; break;
        case P_FONT_SIZE: break;
        case P_FONT_WEIGHT:
            if (v.kind == VK_LEN) st.weight = (u16)(v.num < 100 ? 100 : (v.num > 900 ? 900 : v.num));
            else if (v.kw == K_BOLD) st.weight = 700;
            else if (v.kw == K_NORMAL) st.weight = 400;
            else if (v.kw == K_BOLDER) st.weight = par.weight >= 600 ? 900 : 700;
            else if (v.kw == K_LIGHTER) st.weight = par.weight >= 600 ? 400 : 300;
            else if (v.kw == K_INHERIT) st.weight = par.weight;
            break;
        case P_FONT_STYLE: st.italic = v.kw == K_ITALIC || v.kw == K_OBLIQUE; break;
        case P_MONO: st.mono = v.kw == 1; break;
        case P_TEXT_ALIGN:
            if (v.kw == K_LEFT || v.kw == K_START) st.align = A_LEFT;
            else if (v.kw == K_CENTER) st.align = A_CENTER;
            else if (v.kw == K_RIGHT || v.kw == K_END) st.align = A_RIGHT;
            else if (v.kw == K_JUSTIFY) st.align = A_JUSTIFY;
            else if (v.kw == K_INHERIT) st.align = par.align;
            break;
        case P_DECO:
            st.underline = v.kw == K_UNDERLINE;
            st.strike = v.kw == K_LINE_THROUGH;
            break;
        case P_WS:
            if (v.kw == K_NORMAL) st.ws = WS_NORMAL;
            else if (v.kw == K_NOWRAP) st.ws = WS_NOWRAP;
            else if (v.kw == K_PRE) st.ws = WS_PRE;
            else if (v.kw == K_PRE_WRAP || v.kw == K_BREAK_SPACES) st.ws = WS_PRE_WRAP;
            else if (v.kw == K_PRE_LINE) st.ws = WS_PRE_LINE;
            break;
        case P_BREAK_WORD:
            if (v.kw == K_INHERIT) st.breakWord = par.breakWord;
            else st.breakWord = v.kw == K_BREAK_WORD || v.kw == K_ANYWHERE || v.kw == K_BREAK_ALL;
            break;
        case P_MT: case P_MR: case P_MB: case P_ML: {
            int side = d.prop - P_MT;
            if (v.kind == VK_AUTO) {
                st.m[side] = 0;
                if (side == 1) st.mAutoR = true;
                if (side == 3) st.mAutoL = true;
            } else if (v.kind == VK_LEN) {
                st.m[side] = clampI16(len(c.vw));
                if (side == 1) st.mAutoR = false;
                if (side == 3) st.mAutoL = false;
            }
            break;
        }
        case P_PT: case P_PR: case P_PB: case P_PL:
            if (v.kind == VK_LEN) { int x = len(c.vw / 2); st.p[d.prop - P_PT] = clampI16(x < 0 ? 0 : x); }
            break;
        case P_BWT: case P_BWR: case P_BWB: case P_BWL:
            if (v.kind == VK_LEN) { int x = len(0); st.bw[d.prop - P_BWT] = (u8)(x < 0 ? 0 : (x > 40 ? 40 : x)); }
            break;
        case P_BCT: case P_BCR: case P_BCB: case P_BCL:
            st.bc[d.prop - P_BCT] = v.kind == VK_COLOR ? (v.color ? v.color : 0x00FFFFFF) : 0;
            break;
        case P_WIDTH:
            st.widthAdd = 0;
            if (v.kind == VK_LEN) {
                if (v.unit == U_PCT) { st.widthPct = (u8)(v.num <= 0 ? 0 : (v.num >= 100 ? 100 : (int)(v.num + 0.5f))); st.width = -1; }
                else if (v.unit == U_CALC && v.pct > 0) {
                    st.widthPct = (u8)(v.pct >= 100 ? 100 : (int)(v.pct + 0.5f));
                    Val rest = v; rest.pct = 0;
                    st.widthAdd = clampI16(toPx(rest, fs, c.rootFont, c.vw, 0));
                    st.width = -1;
                }
                else { st.width = clampI16(len(0)); st.widthPct = 0; if (st.width < 0) st.width = -1; }
            } else { st.width = -1; st.widthPct = 0; }
            break;
        case P_MIN_WIDTH: if (v.kind == VK_LEN && v.unit != U_PCT) st.minWidth = clampI16(len(0)); break;
        case P_MAX_WIDTH:
            if (v.kind == VK_LEN) {
                if (v.unit == U_PCT) { st.maxWidthPct = (u8)(v.num <= 0 ? 1 : (v.num >= 100 ? 100 : (int)v.num)); st.maxWidth = -1; }
                else { st.maxWidth = clampI16(len(0)); st.maxWidthPct = 0; }
            } else { st.maxWidth = -1; st.maxWidthPct = 0; }
            break;
        case P_HEIGHT: if (v.kind == VK_LEN && v.unit != U_PCT) st.height = clampI16(len(0)); else st.height = -1; break;
        case P_MIN_HEIGHT: if (v.kind == VK_LEN && v.unit != U_PCT) st.minHeight = clampI16(len(0)); break;
        case P_LIST_STYLE:
            switch (v.kw) {
                case K_NONE_: st.listStyle = L_NONE; break;
                case K_DISC: st.listStyle = L_DISC; break;
                case K_CIRCLE: st.listStyle = L_CIRCLE; break;
                case K_SQUARE: st.listStyle = L_SQUARE; break;
                case K_DECIMAL: case K_DECIMAL_LZ: st.listStyle = L_DECIMAL; break;
                case K_LOWER_ALPHA: case K_LOWER_LATIN: st.listStyle = L_LOWER_ALPHA; break;
                case K_UPPER_ALPHA: case K_UPPER_LATIN: st.listStyle = L_UPPER_ALPHA; break;
                case K_LOWER_ROMAN: st.listStyle = L_LOWER_ROMAN; break;
                case K_UPPER_ROMAN: st.listStyle = L_UPPER_ROMAN; break;
                default: break;
            }
            break;
        case P_LIST_POS: st.listInside = v.kw == K_INSIDE; break;
        case P_VISIBILITY: st.hidden = v.kw == K_HIDDEN || v.kw == K_COLLAPSE; break;
        case P_FLOAT: st.floatSide = v.kw == K_LEFT ? 1 : (v.kw == K_RIGHT ? 2 : 0); break;
        case P_CLEAR: st.clear = v.kw == K_LEFT ? 1 : v.kw == K_RIGHT ? 2 : v.kw == K_BOTH ? 3 : 0; break;
        case P_VALIGN:
            switch (v.kw) {
                case K_SUB: st.valign = V_SUB; break;
                case K_SUPER: st.valign = V_SUPER; break;
                case K_MIDDLE: st.valign = V_MIDDLE; break;
                case K_TOP: case K_TEXT_TOP: st.valign = V_TOP; break;
                case K_BOTTOM: case K_TEXT_BOTTOM: st.valign = V_BOTTOM; break;
                case K_BASELINE: st.valign = V_BASELINE; break;
                default: break;
            }
            break;
        case P_TRANSFORM: st.transform = v.kw == K_UPPERCASE ? 1 : v.kw == K_LOWERCASE ? 2 : v.kw == K_CAPITALIZE ? 3 : 0; break;
        case P_POSITION:
            st.position = v.kw == K_RELATIVE ? 1 : v.kw == K_ABSOLUTE ? 2 : v.kw == K_FIXED ? 3 : v.kw == K_STICKY ? 4 : 0;
            break;
        case P_LEFT: case P_TOP: case P_RIGHT: case P_BOTTOM: {
            int side = d.prop == P_TOP ? 0 : d.prop == P_RIGHT ? 1 : d.prop == P_BOTTOM ? 2 : 3;
            if (v.kind == VK_LEN) {
                if (v.unit == U_PCT) { st.inset[side] = clampI16((int)v.num); st.insetPct |= (u8)(1 << side); }
                else { st.inset[side] = clampI16(len(0)); st.insetPct &= (u8)~(1 << side); if (st.inset[side] == INSET_AUTO) st.inset[side] = INSET_AUTO + 1; }
            } else st.inset[side] = INSET_AUTO;
        }

            if (v.kind == VK_LEN && len(c.vw) < -900 && (st.position == 2 || st.position == 3)) st.display = D_NONE;
            break;
        case P_XLATE_X: case P_XLATE_Y: {
            bool y = d.prop == P_XLATE_Y;
            if (v.kind == VK_LEN) {
                int val = v.unit == U_PCT ? (int)v.num : len(0);
                if (y) { st.ty = clampI16(val); if (v.unit == U_PCT) st.txPct |= 2; else st.txPct &= (u8)~2; }
                else { st.tx = clampI16(val); if (v.unit == U_PCT) st.txPct |= 1; else st.txPct &= (u8)~1; }
            }
            break;
        }
        case P_FLEX_DIR: st.flexCol = v.kw == K_COLUMN || v.kw == K_COLUMN_REVERSE; break;
        case P_LINE_HEIGHT:
            if (v.kind == VK_LEN) {
                if (v.unit == U_NUM) st.lineHeight = (i16)-(int)(v.num * 100);
                else if (v.unit == U_PCT) st.lineHeight = (i16)-(int)v.num;
                else st.lineHeight = clampI16(len(fs));
            } else if (v.kind == VK_KW && v.kw == K_NORMAL) st.lineHeight = 0;
            break;
        case P_CLIP: if (st.position == 2 || st.position == 3) st.display = D_NONE; break;
        case P_RADIUS: if (v.kind == VK_LEN) { int x = len(0); st.radius = clampI16(x < 0 ? 0 : (x > 200 ? 200 : x)); } break;
        case P_BOX_SIZING: st.borderBox = v.kw == K_BORDER_BOX; break;
        case P_INDENT: if (v.kind == VK_LEN) st.textIndent = clampI16(len(0)); break;
        case P_COLLAPSE: st.collapse = v.kw == K_COLLAPSE; break;
        case P_SPACING: if (v.kind == VK_LEN) st.spacing = clampI16(len(0)); break;
        case P_FLEX_WRAP: st.flexWrap = v.kw == K_WRAP || v.kw == K_WRAP_REVERSE; break;
        case P_ZINDEX: if (v.kind == VK_LEN) st.zIndex = clampI16((int)v.num); break;
        case P_GROW: if (v.kind == VK_LEN) st.grow = (u8)(v.num <= 0 ? 0 : (v.num > 50 ? 50 : (int)(v.num * 4 + 0.5f) > 0 ? (int)(v.num * 4 + 0.5f) : 1)); break;
        case P_SHRINK: if (v.kind == VK_LEN) st.shrink = (u8)(v.num <= 0 ? 0 : (v.num > 50 ? 50 : 1)); break;
        case P_BASIS:
            st.basis = -1; st.basisPct = 0;
            if (v.kind == VK_LEN) {
                if (v.unit == U_PCT) st.basisPct = (u8)(v.num <= 0 ? 0 : (v.num >= 100 ? 100 : (int)(v.num + 0.5f)));
                else if (v.unit == U_CALC && v.pct > 0) st.basisPct = (u8)(v.pct >= 100 ? 100 : (int)(v.pct + 0.5f));
                else { int x = len(0); st.basis = clampI16(x < 0 ? 0 : x); }
                if (v.unit == U_PCT && v.num <= 0) st.basis = 0;
            }
            break;
        case P_JUSTIFY:
            switch (v.kw) {
                case K_CENTER: st.justify = 1; break;
                case K_FLEX_END: case K_END: case K_RIGHT: st.justify = 2; break;
                case K_SPACE_BETWEEN: st.justify = 3; break;
                case K_SPACE_AROUND: st.justify = 4; break;
                case K_SPACE_EVENLY: st.justify = 5; break;
                default: st.justify = 0; break;
            }
            break;
        case P_ALIGN_ITEMS: case P_ALIGN_SELF: {
            u8 a = 0;
            switch (v.kw) {
                case K_FLEX_START: case K_START: case K_TOP: a = 1; break;
                case K_CENTER: a = 2; break;
                case K_FLEX_END: case K_END: case K_BOTTOM: a = 3; break;
                case K_BASELINE: a = 4; break;
                case K_STRETCH: case K_NORMAL: a = 0; break;
                case K_AUTO: a = 255; break;
                default: a = 0; break;
            }
            if (d.prop == P_ALIGN_ITEMS) st.alignItems = a == 255 ? 0 : a; else st.alignSelf = a;
            break;
        }
        case P_GAP_COL: if (v.kind == VK_LEN) { int x = len(0); st.gapCol = clampI16(x < 0 ? 0 : x); } break;
        case P_GAP_ROW: if (v.kind == VK_LEN) { int x = len(0); st.gapRow = clampI16(x < 0 ? 0 : x); } break;
        case P_GRID_COLS: st.gridCols = (u8)(v.num < 0 ? 0 : (v.num > 24 ? 24 : (int)v.num)); st.gridMin = clampI16((int)v.pct); st.gridTracks = (u16)v.color; break;
        case P_GRID_COL: {
            auto cl = [](float f) { return (i8)(f < -24 ? -24 : f > 25 ? 25 : (int)f); };
            if ((int)v.rem & 1) st.gcStart = cl(v.num);
            if ((int)v.rem & 2) st.gcEnd = cl(v.pct);
            if (v.em > 0) st.gcSpan = (u8)(v.em > 24 ? 24 : (int)v.em);
            else if ((int)v.rem == 3) st.gcSpan = 0;
            break;
        }
        case P_OVERFLOW: st.overflow = (v.kw == K_HIDDEN || v.kw == K_AUTO || v.kw == K_SCROLL || v.kw == K_CLIP_) ? 1 : 0; break;
    }
}

int attrInt(const Node* e, const char* name, int def, bool* pct = nullptr) {
    const char* v = e->attr(name);
    if (!v) return def;
    while (isSpace(*v)) ++v;
    if (*v < '0' || *v > '9') return def;
    int x = 0; while (*v >= '0' && *v <= '9') { x = x * 10 + (*v - '0'); if (x > 100000) break; ++v; }
    if (pct) *pct = *v == '%';
    return x;
}

void presentational(Ctx& c, Node* e, Style& st, bool fontPass) {
    (void)c;
    const char* v;
    if (fontPass) {
        if (e->tag == T_FONT && (v = e->attr("size"))) {
            static const u16 SZ[] = { 10, 13, 16, 18, 24, 32, 48 };
            int n = 3, i = 0; bool rel = false, neg = false;
            while (isSpace(v[i])) ++i;
            if (v[i] == '+' || v[i] == '-') { rel = true; neg = v[i] == '-'; ++i; }
            int x = 0; while (v[i] >= '0' && v[i] <= '9') x = x * 10 + (v[i++] - '0');
            n = rel ? (neg ? 3 - x : 3 + x) : x;
            if (n < 1) n = 1;
            if (n > 7) n = 7;
            st.fontSize = SZ[n - 1];
        }
        return;
    }
    u32 col;
    if ((v = e->attr("bgcolor")) && cssColor(v, (int)strlen(v), col)) st.bg = col;
    if (e->tag == T_FONT) {
        if ((v = e->attr("color")) && cssColor(v, (int)strlen(v), col)) st.color = col;
        if ((v = e->attr("face"))) { int l = (int)strlen(v); if (hasSub(v, l, "mono") || hasSub(v, l, "courier")) st.mono = true; }
    }
    if (e->tag == T_BODY && (v = e->attr("text")) && cssColor(v, (int)strlen(v), col)) st.color = col;
    if ((v = e->attr("align"))) {
        int l = (int)strlen(v);
        bool center = eqLit(v, l, "center") || eqLit(v, l, "middle");
        bool left = eqLit(v, l, "left"), right = eqLit(v, l, "right");
        if (e->tag == T_TABLE) {
            if (center) { st.mAutoL = st.mAutoR = true; }
            else if (left) st.floatSide = 1;
            else if (right) st.floatSide = 2;
        } else if (e->tag == T_IMG || e->tag == T_IFRAME || e->tag == T_OBJECT) {
            if (left) st.floatSide = 1;
            else if (right) st.floatSide = 2;
            else if (center || eqLit(v, l, "absmiddle")) st.valign = V_MIDDLE;
        } else {
            if (center) st.align = A_CENTER;
            else if (right) st.align = A_RIGHT;
            else if (left) st.align = A_LEFT;
            else if (eqLit(v, l, "justify")) st.align = A_JUSTIFY;
        }
    }
    if ((e->tag == T_TD || e->tag == T_TH || e->tag == T_TR || e->tag == T_TBODY) && (v = e->attr("valign"))) {
        int l = (int)strlen(v);
        st.valign = eqLit(v, l, "top") ? V_TOP : eqLit(v, l, "bottom") ? V_BOTTOM : V_MIDDLE;
    }
    if (e->tag == T_TABLE || e->tag == T_TD || e->tag == T_TH || e->tag == T_IMG || e->tag == T_SVG || e->tag == T_HR || e->tag == T_COL ||
        e->tag == T_IFRAME || e->tag == T_INPUT || e->tag == T_TEXTAREA || e->tag == T_CANVAS || e->tag == T_VIDEO || e->tag == T_OBJECT || e->tag == T_EMBED) {
        bool pct = false;
        int w = attrInt(e, "width", -1, &pct);
        if (w >= 0) { if (pct) { st.widthPct = (u8)(w > 100 ? 100 : w); st.width = -1; } else st.width = (i16)(w > 30000 ? 30000 : w); }
        pct = false;
        int h = attrInt(e, "height", -1, &pct);
        if (h >= 0 && !pct) st.height = (i16)(h > 30000 ? 30000 : h);
    }
    if ((e->tag == T_TD || e->tag == T_TH) && e->hasAttr("nowrap")) st.ws = WS_NOWRAP;
    if (e->tag == T_IMG || e->tag == T_TABLE) {
        int b = attrInt(e, "border", -1);
        if (b >= 0) { u8 bb = (u8)(b > 10 ? 10 : b); for (int i = 0; i < 4; ++i) { st.bw[i] = bb; if (e->tag == T_TABLE) st.bc[i] = 0xFF808080; } }
        if (e->tag == T_TABLE && e->hasAttr("border") && b < 0) for (int i = 0; i < 4; ++i) { st.bw[i] = 1; st.bc[i] = 0xFF808080; }
        int hs = attrInt(e, "hspace", -1), vs = attrInt(e, "vspace", -1);
        if (hs > 0) { st.m[1] = st.m[3] = (i16)(hs > 100 ? 100 : hs); }
        if (vs > 0) { st.m[0] = st.m[2] = (i16)(vs > 100 ? 100 : vs); }
    }
    if (e->tag == T_HR) {
        if (e->hasAttr("noshade")) { for (int i = 0; i < 4; ++i) st.bc[i] = 0xFF808080; }
        int sz = attrInt(e, "size", -1);
        if (sz > 1) st.height = (i16)(sz > 50 ? 50 : sz);
    }
    if (e->tag == T_UL || e->tag == T_OL || e->tag == T_LI) {
        if ((v = e->attr("type"))) {
            if (!strcmp(v, "1")) st.listStyle = L_DECIMAL;
            else if (!strcmp(v, "a")) st.listStyle = L_LOWER_ALPHA;
            else if (!strcmp(v, "A")) st.listStyle = L_UPPER_ALPHA;
            else if (!strcmp(v, "i")) st.listStyle = L_LOWER_ROMAN;
            else if (!strcmp(v, "I")) st.listStyle = L_UPPER_ROMAN;
            else if (eqLit(v, (int)strlen(v), "circle")) st.listStyle = L_CIRCLE;
            else if (eqLit(v, (int)strlen(v), "square")) st.listStyle = L_SQUARE;
            else if (eqLit(v, (int)strlen(v), "disc")) st.listStyle = L_DISC;
        }
    }
}

int inlineDecls(const char* s, Decl* out, int cap) {
    Parser p(s, strlen(s));
    RawDecl raw[64];
    int nd = parseDecls(p, raw, 64);
    DeclOut o{out, 0, cap, false};
    for (int i = 0; i < nd; ++i) {
        o.imp = raw[i].imp;
        bool custom = raw[i].nl > 2 && raw[i].name[0] == '-' && raw[i].name[1] == '-';
        if (custom || hasSub(raw[i].val, raw[i].vl, "var(")) {
            if (o.n >= o.cap) continue;
            Decl& d = o.d[o.n++];
            d = Decl{};
            d.prop = custom ? P_CUSTOM : P_DEFER; d.important = raw[i].imp;
            d.name = raw[i].name; d.nameLen = (u16)raw[i].nl;
            d.raw = raw[i].val; d.rawLen = (u16)raw[i].vl;
            d.hash = hashStr(raw[i].name, raw[i].nl);
        } else convert(o, raw[i].name, raw[i].nl, raw[i].val, raw[i].vl);
    }
    return o.n;
}

void computeNode(Ctx& c, Node* e, const Style& par) {
    void* sm = c.a->alloc(sizeof(Style));
    if (!sm) return;
    Style* st = new (sm) Style();

    st->fontSize = par.fontSize; st->weight = par.weight; st->italic = par.italic; st->mono = par.mono;
    st->ws = par.ws; st->breakWord = par.breakWord; st->hidden = par.hidden; st->align = par.align; st->listStyle = par.listStyle;
    st->listInside = par.listInside; st->transform = par.transform; st->color = par.color; st->lineHeight = par.lineHeight;
    st->underline = par.underline; st->strike = par.strike;
    st->vars = par.vars;
    st->display = D_INLINE;
    e->style = st;

    c.nm = 0;
    if (c.set->base) collectSet(c, c.set->base, e);
    collectSet(c, c.set, e);
    Decl* inl = c.inl;
    int ninl = 0;
    if (const char* sa = e->attr("style")) ninl = inlineDecls(sa, inl, 64);
    for (int i = 0; i < ninl && c.nm < c.cap; ++i) {
        u64 key = ((u64)inl[i].important << 62) | (2ull << 60) | (u64)i;
        c.m[c.nm].d = &inl[i]; c.m[c.nm].key = key; ++c.nm;
    }
    sortMatches(c.m, c.nm);

    int ncust = 0;
    for (int i = 0; i < c.nm; ++i) if (c.m[i].d->prop == P_CUSTOM) ++ncust;
    if (ncust) {
        VarScope* sc = static_cast<VarScope*>(c.a->alloc(sizeof(VarScope)));
        Decl* arr = static_cast<Decl*>(c.a->alloc(sizeof(Decl) * (u64)ncust));
        if (sc && arr) {
            int k = 0;
            for (int i = 0; i < c.nm; ++i) if (c.m[i].d->prop == P_CUSTOM) arr[k++] = *c.m[i].d;
            sc->parent = static_cast<const VarScope*>(par.vars); sc->d = arr; sc->n = k;
            st->vars = sc;
        }
    }
    const VarScope* scope = static_cast<const VarScope*>(st->vars);

    static char vbuf[4096];
    static Decl tmp[32];
    bool presDone = false;
    for (int pass = 0; pass < 2; ++pass) {
        presDone = false;
        for (int i = 0; i < c.nm; ++i) {
            u64 origin = (c.m[i].key >> 60) & 3;
            if (!presDone && origin >= 1) { presentational(c, e, *st, pass == 0); presDone = true; }
            const Decl& d = *c.m[i].d;
            if (d.prop == P_CUSTOM) continue;
            if (d.prop == P_DEFER) {
                bool fontish = (d.nameLen == 9 && eqCiN(d.name, "font-size", 9)) || (d.nameLen == 4 && eqCiN(d.name, "font", 4));
                if (fontish != (pass == 0) && !(fontish && pass == 1)) continue;
                int l = substVars(scope, d.raw, d.rawLen, vbuf, sizeof(vbuf), 0);
                if (l < 0) continue;
                DeclOut o{tmp, 0, 32, d.important != 0};
                convert(o, d.name, d.nameLen, vbuf, l);
                for (int q = 0; q < o.n; ++q) {
                    if ((tmp[q].prop == P_FONT_SIZE) != (pass == 0)) continue;
                    if (pass == 0) applyFontSize(*st, par, tmp[q].v, c.rootFont);
                    else applyDecl(c, *st, par, tmp[q]);
                }
                continue;
            }
            if ((d.prop == P_FONT_SIZE) != (pass == 0)) continue;
            if (pass == 0) applyFontSize(*st, par, d.v, c.rootFont);
            else applyDecl(c, *st, par, d);
        }
        if (!presDone) presentational(c, e, *st, pass == 0);
    }

    if (st->overflow && st->height >= 0 && st->height <= 1) st->display = D_NONE;
    if ((st->position == 2 || st->position == 3) && st->width >= 0 && st->width <= 1 && st->height >= 0 && st->height <= 1) st->display = D_NONE;
    if (e->tag == T_HTML) c.rootFont = st->fontSize;
    for (Node* k = e->first; k; k = k->next) {
        if (k->tag == T_TEXT) k->style = st;
        else if (k->isElement()) computeNode(c, k, *st);
    }
}

const char UA_CSS[] =
    "html,body,div,p,h1,h2,h3,h4,h5,h6,ul,ol,dl,dt,dd,blockquote,pre,form,fieldset,legend,address,center,nav,header,"
    "footer,main,section,article,aside,figure,figcaption,hr,details,summary,dialog,hgroup,menu,listing,xmp,plaintext,"
    "optgroup,search{display:block}"
    "head,script,style,title,meta,link,base,template,area,param,datalist,noembed,noframes,canvas,video,audio,iframe,"
    "object,embed,source,track,map,col,colgroup,[hidden],input[type=hidden],dialog:not([open]),option{display:none}"
    "li{display:list-item}"
    "table{display:table;border-spacing:2px}tr{display:table-row}td,th{display:table-cell;padding:1px}"
    "thead,tbody,tfoot{display:table-row-group}caption{display:table-caption;text-align:center}"
    "th{font-weight:bold;text-align:center}"
    "body{margin:8px;line-height:1.35}"
    "p,dl,multicol{margin:1em 0}"
    "h1{font-size:2em;margin:.67em 0;font-weight:bold}h2{font-size:1.5em;margin:.83em 0;font-weight:bold}"
    "h3{font-size:1.17em;margin:1em 0;font-weight:bold}h4{margin:1.33em 0;font-weight:bold}"
    "h5{font-size:.83em;margin:1.67em 0;font-weight:bold}h6{font-size:.67em;margin:2.33em 0;font-weight:bold}"
    "ul,menu{display:block;list-style-type:disc;margin:1em 0;padding-left:40px}"
    "ol{display:block;list-style-type:decimal;margin:1em 0;padding-left:40px}"
    "ul ul,ol ul,menu ul{list-style-type:circle}ul ul ul,ol ul ul,ul ol ul{list-style-type:square}"
    "ul ul,ul ol,ol ol,ol ul,ul menu,menu ul{margin-top:0;margin-bottom:0}"
    "dd{margin-left:40px}blockquote,figure{margin:1em 40px}"
    "pre,listing,xmp,plaintext{white-space:pre;margin:1em 0}"
    "pre,code,kbd,samp,tt,listing,xmp,plaintext{font-family:monospace}"
    "b,strong{font-weight:bold}i,em,cite,var,dfn,address{font-style:italic}u,ins{text-decoration:underline}"
    "s,strike,del{text-decoration:line-through}small{font-size:smaller}big{font-size:larger}"
    "sub{vertical-align:sub;font-size:smaller}sup{vertical-align:super;font-size:smaller}"
    "a:link{color:#1a56c4;text-decoration:underline}"
    "mark{background-color:#ffe760;color:#000}"
    "hr{border-top:1px solid #c4c4c4;margin:.5em 0}"
    "center{text-align:center}"
    "fieldset{margin:0 2px;padding:.35em .75em .625em;border:1px solid #c8c8c8}legend{padding:0 2px}"
    "nobr{white-space:nowrap}"
    "summary{font-weight:bold}details:not([open])>:not(summary){display:none}"
    "button,input,select,textarea{display:inline-block}"
    "abbr[title]{text-decoration:underline}"
    "q{font-style:italic}"
    "img,svg{display:inline}"
    ;

Arena g_uaArena;
StyleSet* g_ua = nullptr;
}

StyleSet* cssNew(Arena& a, int viewportW) {
    if (!g_ua) {
        void* m = g_uaArena.alloc(sizeof(StyleSet));
        if (m) {
            g_ua = new (m) StyleSet();
            g_ua->a = &g_uaArena;
            g_ua->viewportW = 1280;
            Parser p(UA_CSS, sizeof(UA_CSS) - 1);
            parseSheet(g_ua, p, 0, 0);
            build(g_ua);
        }
    }
    void* m = a.alloc(sizeof(StyleSet));
    if (!m) return nullptr;
    StyleSet* s = new (m) StyleSet();
    s->a = &a;
    s->viewportW = viewportW;
    s->base = g_ua;
    return s;
}

void cssAdd(StyleSet* set, const char* src, u64 len) {
    if (!set || !src || !len) return;

    char* copy = set->a->dup(src, (int)len);
    if (!copy) return;
    Parser p(copy, len);
    parseSheet(set, p, 1, 0);
    set->built = false;
}

int cssRuleCount(const StyleSet* set) { return set ? set->nrules : 0; }
const GridTracks* gridTracks(u16 h) { return h && h <= g_ntracks ? &g_tracks[h - 1] : nullptr; }
const char* cssUrl(u16 h) { return h && h <= g_nurls ? g_urls[h - 1] : nullptr; }
bool cssStateful(const StyleSet* set) { return set && (set->stateful || (set->base && set->base->stateful)); }

Lock g_cssLk;

void computeStyles(StyleSet* set, Node* root) {
    if (!set || !root) return;
    Guard g(g_cssLk);
    build(set);
    Ctx c;
    c.set = set; c.vw = set->viewportW; c.a = set->a;
    c.cap = 512;
    c.m = static_cast<Match*>(set->a->alloc(sizeof(Match) * (u64)c.cap));
    c.nm = 0;
    if (!c.m) return;
    Style rootStyle;
    rootStyle.display = D_BLOCK;
    for (Node* k = root->first; k; k = k->next) if (k->isElement()) computeNode(c, k, rootStyle);
}

int cssQuery(StyleSet* set, Node* root, const char* sel, Node** out, int max) {
    SelList l;
    if (!set || !root || !parseSelList(set, sel, l)) return -1;
    int cnt = 0;
    queryRec(l, root, out, max, cnt);
    return cnt;
}

int cssMatches(StyleSet* set, const char* sel, Node* e) {
    SelList l;
    if (!set || !e || !parseSelList(set, sel, l)) return -1;
    return selListMatch(l, e) ? 1 : 0;
}
}
