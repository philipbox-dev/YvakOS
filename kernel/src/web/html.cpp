// ЫвакОС - разбор HTML: токенизатор и сборка дерева по упрощённым правилам HTML5.

#include "dom.hpp"
#include "../mem/heap.hpp"
#include "../lib/string.h"
#include "../lib/new.hpp"

namespace yvak::web {
void* Arena::alloc(u64 n) {
    n = (n + 15) & ~15ull;
    if (!head || head->used + n > head->cap) {
        const u64 hdr = (sizeof(Chunk) + 15) & ~15ull;
        u64 cap = n + hdr > 256 * 1024 ? n + hdr : 256 * 1024;
        Chunk* c = static_cast<Chunk*>(heap::kmalloc(cap));
        if (!c) return nullptr;
        c->next = head; c->used = hdr; c->cap = cap;
        head = c;
        total += cap;
    }
    void* p = reinterpret_cast<u8*>(head) + head->used;
    head->used += n;
    memset(p, 0, n);
    return p;
}

char* Arena::dup(const char* s, int len) {
    if (len < 0) len = (int)strlen(s);
    char* d = static_cast<char*>(alloc((u64)len + 1));
    if (!d) return nullptr;
    memcpy(d, s, (usize)len);
    d[len] = 0;
    return d;
}

void Arena::freeAll() {
    while (head) { Chunk* n = head->next; heap::kfree(head); head = n; }
    total = 0;
}

namespace {
Node* newNode(Arena& a) { void* m = a.alloc(sizeof(Node)); return m ? new (m) Node() : nullptr; }

char lower(char c) { return c >= 'A' && c <= 'Z' ? (char)(c + 32) : c; }
bool isSpace(char c) { return c == ' ' || c == '\t' || c == '\n' || c == '\r' || c == '\f'; }
bool eqCiN(const char* a, const char* b, int n) { for (int i = 0; i < n; ++i) if (lower(a[i]) != lower(b[i])) return false; return true; }

struct TagName { const char* n; u16 t; };
const TagName TAGS[] = {
    {"html",T_HTML},{"head",T_HEAD},{"body",T_BODY},{"title",T_TITLE},{"meta",T_META},{"link",T_LINK},
    {"style",T_STYLE},{"script",T_SCRIPT},{"noscript",T_NOSCRIPT},{"base",T_BASE},{"div",T_DIV},{"p",T_P},
    {"span",T_SPAN},{"a",T_A},{"b",T_B},{"strong",T_STRONG},{"i",T_I},{"em",T_EM},{"u",T_U},{"s",T_S},
    {"strike",T_S},{"del",T_DEL},{"ins",T_INS},{"small",T_SMALL},{"big",T_BIG},{"code",T_CODE},{"pre",T_PRE},
    {"kbd",T_KBD},{"samp",T_SAMP},{"tt",T_TT},{"var",T_VAR},{"sub",T_SUB},{"sup",T_SUP},{"br",T_BR},
    {"hr",T_HR},{"img",T_IMG},{"h1",T_H1},{"h2",T_H2},{"h3",T_H3},{"h4",T_H4},{"h5",T_H5},{"h6",T_H6},
    {"ul",T_UL},{"ol",T_OL},{"li",T_LI},{"dl",T_DL},{"dt",T_DT},{"dd",T_DD},{"menu",T_MENU},
    {"table",T_TABLE},{"thead",T_THEAD},{"tbody",T_TBODY},{"tfoot",T_TFOOT},{"tr",T_TR},{"td",T_TD},
    {"th",T_TH},{"caption",T_CAPTION},{"col",T_COL},{"colgroup",T_COLGROUP},{"form",T_FORM},
    {"input",T_INPUT},{"button",T_BUTTON},{"select",T_SELECT},{"option",T_OPTION},{"optgroup",T_OPTGROUP},
    {"textarea",T_TEXTAREA},{"label",T_LABEL},{"fieldset",T_FIELDSET},{"legend",T_LEGEND},
    {"blockquote",T_BLOCKQUOTE},{"center",T_CENTER},{"font",T_FONT},{"nav",T_NAV},{"header",T_HEADER},
    {"footer",T_FOOTER},{"main",T_MAIN},{"section",T_SECTION},{"article",T_ARTICLE},{"aside",T_ASIDE},
    {"figure",T_FIGURE},{"figcaption",T_FIGCAPTION},{"address",T_ADDRESS},{"iframe",T_IFRAME},
    {"svg",T_SVG},{"canvas",T_CANVAS},{"video",T_VIDEO},{"audio",T_AUDIO},{"template",T_TEMPLATE},
    {"details",T_DETAILS},{"summary",T_SUMMARY},{"mark",T_MARK},{"abbr",T_ABBR},{"acronym",T_ABBR},
    {"cite",T_CITE},{"q",T_Q},{"time",T_TIME},{"picture",T_PICTURE},{"source",T_SOURCE},{"nobr",T_NOBR},
    {"wbr",T_WBR},{"dialog",T_DIALOG},{"object",T_OBJECT},{"embed",T_EMBED},{"map",T_MAP},{"area",T_AREA},
    {"hgroup",T_HGROUP},{"dfn",T_DFN},{"bdi",T_BDI},{"bdo",T_BDO},{"data",T_DATA},
};

bool isVoid(u16 t) {
    switch (t) {
        case T_BR: case T_HR: case T_IMG: case T_INPUT: case T_META: case T_LINK: case T_BASE: case T_COL:
        case T_SOURCE: case T_WBR: case T_EMBED: case T_AREA: return true;
        default: return false;
    }
}
bool isHeadTag(u16 t) { return t == T_TITLE || t == T_META || t == T_LINK || t == T_STYLE || t == T_SCRIPT || t == T_BASE || t == T_NOSCRIPT || t == T_TEMPLATE; }

bool closesP(u16 t) {
    switch (t) {
        case T_ADDRESS: case T_ARTICLE: case T_ASIDE: case T_BLOCKQUOTE: case T_CENTER: case T_DETAILS: case T_DIALOG:
        case T_DIV: case T_DL: case T_FIELDSET: case T_FIGCAPTION: case T_FIGURE: case T_FOOTER: case T_FORM:
        case T_H1: case T_H2: case T_H3: case T_H4: case T_H5: case T_H6: case T_HEADER: case T_HGROUP: case T_HR:
        case T_MAIN: case T_MENU: case T_NAV: case T_OL: case T_P: case T_PRE: case T_SECTION: case T_SUMMARY:
        case T_TABLE: case T_UL: return true;
        default: return false;
    }
}

struct Ent { const char* n; u32 cp; };
const Ent ENTS[] = {
    {"amp",'&'},{"lt",'<'},{"gt",'>'},{"quot",'"'},{"apos",'\''},{"nbsp",0xA0},{"copy",0xA9},{"reg",0xAE},
    {"trade",0x2122},{"hellip",0x2026},{"mdash",0x2014},{"ndash",0x2013},{"laquo",0xAB},{"raquo",0xBB},
    {"bull",0x2022},{"middot",0xB7},{"times",0xD7},{"divide",0xF7},{"deg",0xB0},{"plusmn",0xB1},{"sect",0xA7},
    {"para",0xB6},{"euro",0x20AC},{"pound",0xA3},{"yen",0xA5},{"cent",0xA2},{"rarr",0x2192},{"larr",0x2190},
    {"uarr",0x2191},{"darr",0x2193},{"harr",0x2194},{"rArr",0x21D2},{"lArr",0x21D0},{"hearts",0x2665},
    {"lsquo",0x2018},{"rsquo",0x2019},{"ldquo",0x201C},{"rdquo",0x201D},{"sbquo",0x201A},{"bdquo",0x201E},
    {"prime",0x2032},{"Prime",0x2033},{"frac12",0xBD},{"frac14",0xBC},{"frac34",0xBE},{"sup1",0xB9},{"sup2",0xB2},
    {"sup3",0xB3},{"iexcl",0xA1},{"iquest",0xBF},{"shy",0xAD},{"zwj",0x200D},{"zwnj",0x200C},{"thinsp",0x2009},
    {"ensp",0x2002},{"emsp",0x2003},{"le",0x2264},{"ge",0x2265},{"ne",0x2260},{"minus",0x2212},{"infin",0x221E},
    {"asymp",0x2248},{"alpha",0x3B1},{"beta",0x3B2},{"gamma",0x3B3},{"delta",0x3B4},{"pi",0x3C0},{"sigma",0x3C3},
    {"mu",0x3BC},{"lambda",0x3BB},{"omega",0x3C9},{"Omega",0x3A9},{"Delta",0x394},{"micro",0xB5},{"acute",0xB4},
    {"ordm",0xBA},{"ordf",0xAA},{"not",0xAC},{"macr",0xAF},{"cedil",0xB8},{"uml",0xA8},{"brvbar",0xA6},
    {"curren",0xA4},{"dagger",0x2020},{"Dagger",0x2021},{"permil",0x2030},{"lsaquo",0x2039},{"rsaquo",0x203A},
    {"oline",0x203E},{"check",0x2713},{"star",0x2606},{"spades",0x2660},{"clubs",0x2663},{"diams",0x2666},
    {"eacute",0xE9},{"egrave",0xE8},{"agrave",0xE0},{"aacute",0xE1},{"ouml",0xF6},{"uuml",0xFC},{"auml",0xE4},
    {"Ouml",0xD6},{"Uuml",0xDC},{"Auml",0xC4},{"szlig",0xDF},{"ccedil",0xE7},{"ntilde",0xF1},{"oacute",0xF3},
    {"iacute",0xED},{"uacute",0xFA},{"ecirc",0xEA},{"ocirc",0xF4},{"aring",0xE5},{"oslash",0xF8},{"aelig",0xE6},
};

int putUtf8(char* o, u32 cp) {
    if (cp < 0x80) { o[0] = (char)cp; return 1; }
    if (cp < 0x800) { o[0] = (char)(0xC0 | (cp >> 6)); o[1] = (char)(0x80 | (cp & 0x3F)); return 2; }
    if (cp < 0x10000) { o[0] = (char)(0xE0 | (cp >> 12)); o[1] = (char)(0x80 | ((cp >> 6) & 0x3F)); o[2] = (char)(0x80 | (cp & 0x3F)); return 3; }
    o[0] = (char)(0xF0 | (cp >> 18)); o[1] = (char)(0x80 | ((cp >> 12) & 0x3F)); o[2] = (char)(0x80 | ((cp >> 6) & 0x3F)); o[3] = (char)(0x80 | (cp & 0x3F)); return 4;
}

char* decodeEntities(Arena& a, const char* s, int n, int& outLen) {
    bool any = false;
    for (int i = 0; i < n; ++i) if (s[i] == '&') { any = true; break; }
    if (!any) { outLen = n; return a.dup(s, n); }
    char* o = static_cast<char*>(a.alloc((u64)n + 1));
    int k = 0;
    for (int i = 0; i < n;) {
        if (s[i] != '&') { o[k++] = s[i++]; continue; }
        int j = i + 1;
        u32 cp = 0; bool ok = false;
        if (j < n && s[j] == '#') {
            ++j;
            bool hex = j < n && (s[j] == 'x' || s[j] == 'X');
            if (hex) ++j;
            int st = j;
            while (j < n && j - st < 8 && ((s[j] >= '0' && s[j] <= '9') || (hex && ((s[j] | 32) >= 'a' && (s[j] | 32) <= 'f')))) {
                int d = s[j] <= '9' ? s[j] - '0' : (s[j] | 32) - 'a' + 10;
                cp = cp * (hex ? 16 : 10) + (u32)d; ++j;
            }
            ok = j > st;
            if (ok && cp == 0) cp = 0xFFFD;
            if (cp >= 0x80 && cp < 0xA0) {
                static const u16 W[32] = { 0x20AC,0,0x201A,0x192,0x201E,0x2026,0x2020,0x2021,0x2C6,0x2030,0x160,0x2039,0x152,0,0x17D,0,
                                           0,0x2018,0x2019,0x201C,0x201D,0x2022,0x2013,0x2014,0x2DC,0x2122,0x161,0x203A,0x153,0,0x17E,0x178 };
                if (W[cp - 0x80]) cp = W[cp - 0x80];
            }
        } else {
            int st = j;
            while (j < n && j - st < 10 && ((s[j] >= 'a' && s[j] <= 'z') || (s[j] >= 'A' && s[j] <= 'Z') || (s[j] >= '0' && s[j] <= '9'))) ++j;
            int l = j - st;
            for (const Ent& e : ENTS) if ((int)strlen(e.n) == l && !memcmp(e.n, s + st, (usize)l)) { cp = e.cp; ok = true; break; }
        }
        if (!ok || cp > 0x10FFFF) { o[k++] = s[i++]; continue; }
        if (j < n && s[j] == ';') ++j;
        char u[4]; int m = putUtf8(u, cp);
        if (k + m > n + 0) {
            o[k++] = s[i++]; continue;
        }
        for (int q = 0; q < m; ++q) o[k++] = u[q];
        i = j;
    }
    o[k] = 0;
    outLen = k;
    return o;
}

struct Builder {
    Arena& a;
    Node* root;
    Node* html = nullptr;
    Node* head = nullptr;
    Node* body = nullptr;
    Node* stack[256];
    int depth = 0;

    explicit Builder(Arena& ar) : a(ar) {
        root = newNode(a);
        root->tag = T_ROOT;
        stack[depth++] = root;
    }

    Node* cur() { return stack[depth - 1]; }

    void append(Node* parent, Node* n) {
        n->parent = parent;
        if (parent->last) parent->last->next = n; else parent->first = n;
        parent->last = n;
    }

    void ensureHtml() {
        if (html) return;
        html = newNode(a);
        html->tag = T_HTML; html->name = "html";
        append(root, html);
        if (depth == 1) stack[depth++] = html;
    }
    void ensureHead() {
        ensureHtml();
        if (head) return;
        head = newNode(a);
        head->tag = T_HEAD; head->name = "head";
        append(html, head);
    }
    void ensureBody() {
        ensureHtml();
        if (body) return;
        ensureHead();
        body = newNode(a);
        body->tag = T_BODY; body->name = "body";
        append(html, body);

        while (depth > 2) --depth;
        if (depth < 256) stack[depth++] = body;
    }

    Node* contentParent() {
        if (!body) ensureBody();
        Node* c = cur();
        if (c == root || c == html || c == head) { ensureBody(); return body; }
        return c;
    }

    int findOpen(u16 tag, bool stopAtTable = true) {
        for (int i = depth - 1; i > 0; --i) {
            u16 t = stack[i]->tag;
            if (t == tag) return i;
            if (stopAtTable && (t == T_TABLE || t == T_TD || t == T_TH || t == T_BUTTON || t == T_HTML || t == T_BODY) && tag != t) {
                if (tag == T_TABLE || tag == T_BODY || tag == T_HTML) continue;
                return -1;
            }
        }
        return -1;
    }
    void popTo(int idx) { if (idx > 0) depth = idx; }

    void text(const char* s, int n) {
        if (n <= 0) return;
        Node* p = cur();

        if (p->tag == T_TITLE || p->tag == T_STYLE || p->tag == T_SCRIPT || p->tag == T_TEXTAREA) {
            Node* t = newNode(a);
            if (!t) return;
            t->tag = T_TEXT;
            if (p->tag == T_TITLE || p->tag == T_TEXTAREA) { int len; t->text = decodeEntities(a, s, n, len); t->textLen = len; }
            else { t->text = a.dup(s, n); t->textLen = n; }
            append(p, t);
            return;
        }
        bool ws = true;
        for (int i = 0; i < n; ++i) if (!isSpace(s[i])) { ws = false; break; }
        if (ws && (p == root || p == html || p == head || !body)) return;
        if (!ws || body) p = contentParent();

        if (ws && (p->tag == T_TABLE || p->tag == T_TBODY || p->tag == T_THEAD || p->tag == T_TFOOT || p->tag == T_TR ||
                   p->tag == T_UL || p->tag == T_OL || p->tag == T_SELECT || p->tag == T_DL)) return;

        int len;
        char* d = decodeEntities(a, s, n, len);
        if (p->last && p->last->tag == T_TEXT) {
            Node* t = p->last;
            char* m = static_cast<char*>(a.alloc((u64)(t->textLen + len) + 1));
            memcpy(m, t->text, (usize)t->textLen); memcpy(m + t->textLen, d, (usize)len);
            t->text = m; t->textLen += len;
            return;
        }
        Node* t = newNode(a);
        t->tag = T_TEXT; t->text = d; t->textLen = len;
        append(p, t);
    }

    void autoClose(u16 t) {
        if (closesP(t)) { int i = findOpen(T_P); if (i > 0) popTo(i); }
        if (t == T_LI) {
            for (int i = depth - 1; i > 0; --i) {
                u16 x = stack[i]->tag;
                if (x == T_LI) { popTo(i); break; }
                if (x == T_UL || x == T_OL || x == T_MENU || x == T_TABLE || x == T_DIV || x == T_BODY) break;
            }
        }
        if (t == T_DT || t == T_DD) {
            for (int i = depth - 1; i > 0; --i) {
                u16 x = stack[i]->tag;
                if (x == T_DT || x == T_DD) { popTo(i); break; }
                if (x == T_DL || x == T_TABLE || x == T_BODY) break;
            }
        }
        if (t == T_OPTION || t == T_OPTGROUP) { int i = findOpen(T_OPTION); if (i > 0) popTo(i); }
        if (t == T_TR || t == T_TBODY || t == T_THEAD || t == T_TFOOT) {
            for (int i = depth - 1; i > 0; --i) {
                u16 x = stack[i]->tag;
                if (x == T_TD || x == T_TH || x == T_TR || (t != T_TR && (x == T_TBODY || x == T_THEAD || x == T_TFOOT))) { popTo(i); continue; }
                if (x == T_TABLE) break;
            }
        }
        if (t == T_TD || t == T_TH) {
            for (int i = depth - 1; i > 0; --i) {
                u16 x = stack[i]->tag;
                if (x == T_TD || x == T_TH) { popTo(i); break; }
                if (x == T_TR || x == T_TABLE) break;
            }
        }
        if (t == T_A) { int i = findOpen(T_A); if (i > 0) popTo(i); }
        if ((t >= T_H1 && t <= T_H6)) {
            u16 c = cur()->tag;
            if (c >= T_H1 && c <= T_H6) --depth;
        }
    }

    Node* start(u16 t, const char* name, Attr* attrs, int nattrs, bool selfClose) {
        if (t == T_HTML) { ensureHtml(); mergeAttrs(html, attrs, nattrs); return html; }
        if (t == T_HEAD) { ensureHead(); return head; }
        if (t == T_BODY) { ensureBody(); mergeAttrs(body, attrs, nattrs); return body; }
        Node* parent;
        if (isHeadTag(t) && !body) { ensureHead(); parent = head; }
        else {
            autoClose(t);
            parent = contentParent();

            if ((t == T_TD || t == T_TH) && parent->tag != T_TR) {
                if (parent->tag == T_TABLE || parent->tag == T_TBODY || parent->tag == T_THEAD || parent->tag == T_TFOOT) {
                    Node* tr = makeNode(T_TR, "tr", nullptr, 0);
                    append(parent, tr);
                    if (depth < 255) stack[depth++] = tr;
                    parent = tr;
                }
            }
        }
        Node* n = makeNode(t, name, attrs, nattrs);
        append(parent, n);
        if (!isVoid(t) && !selfClose && depth < 255) stack[depth++] = n;
        return n;
    }

    void end(u16 t, const char* name) {
        if (t == T_HTML || t == T_BODY || t == T_HEAD) return;
        if (t == T_UNKNOWN) {
            for (int i = depth - 1; i > 0 && i > depth - 20; --i)
                if (stack[i]->tag == T_UNKNOWN && stack[i]->name && !strcmp(stack[i]->name, name)) { popTo(i); return; }
            return;
        }
        if (t == T_P && findOpen(T_P) < 0) return;
        int i = findOpen(t, t != T_TABLE);
        if (i > 0) popTo(i);
    }

    void mergeAttrs(Node* n, Attr* attrs, int nattrs) {
        if (!nattrs) return;
        if (!n->nattrs) { setAttrs(n, attrs, nattrs); return; }
    }

    void setAttrs(Node* n, Attr* attrs, int nattrs) {
        if (!nattrs) return;
        n->attrs = static_cast<Attr*>(a.alloc(sizeof(Attr) * (u64)nattrs));
        memcpy(n->attrs, attrs, sizeof(Attr) * (usize)nattrs);
        n->nattrs = nattrs;
        for (int i = 0; i < nattrs; ++i) {
            if (!strcmp(attrs[i].name, "id")) n->id = attrs[i].value;
            else if (!strcmp(attrs[i].name, "class")) {
                const char* v = attrs[i].value;
                int cnt = 0;
                for (const char* p = v; *p;) { while (isSpace(*p)) ++p; if (!*p) break; ++cnt; while (*p && !isSpace(*p)) ++p; }
                if (!cnt) continue;
                n->classes = static_cast<const char**>(a.alloc(sizeof(char*) * (u64)cnt));
                int k = 0;
                for (const char* p = v; *p && k < cnt;) {
                    while (isSpace(*p)) ++p;
                    if (!*p) break;
                    const char* s = p; while (*p && !isSpace(*p)) ++p;
                    n->classes[k++] = a.dup(s, (int)(p - s));
                }
                n->nclasses = k;
            }
        }
    }

    Node* makeNode(u16 t, const char* name, Attr* attrs, int nattrs) {
        Node* n = newNode(a);
        n->tag = t;
        n->name = name;
        setAttrs(n, attrs, nattrs);
        return n;
    }
};
}

Tag tagFromName(const char* name, int len) {
    for (const TagName& t : TAGS) if ((int)strlen(t.n) == len && eqCiN(t.n, name, len)) return (Tag)t.t;
    return T_UNKNOWN;
}

const char* tagName(u16 tag) {
    for (const TagName& t : TAGS) if (t.t == tag) return t.n;
    return "?";
}

const char* Node::attr(const char* n) const {
    for (int i = 0; i < nattrs; ++i) if (!strcmp(attrs[i].name, n)) return attrs[i].value;
    return nullptr;
}
bool Node::hasAttr(const char* n) const { return attr(n) != nullptr; }

Node* parseHtml(Arena& a, const char* s, u64 n) {
    Builder b(a);
    u64 i = 0;
    u64 textStart = 0;
    Attr attrs[64];
    while (i < n) {
        if (s[i] != '<') { ++i; continue; }

        u64 lt = i;
        if (i + 1 >= n) break;
        char c = s[i + 1];
        if (c == '!') {
            if (i + 3 < n && s[i + 2] == '-' && s[i + 3] == '-') {
                b.text(s + textStart, (int)(lt - textStart));
                u64 j = i + 4;
                while (j + 2 < n && !(s[j] == '-' && s[j + 1] == '-' && s[j + 2] == '>')) ++j;
                i = j + 3 > n ? n : j + 3;
                textStart = i;
                continue;
            }
            b.text(s + textStart, (int)(lt - textStart));
            u64 j = i + 2; while (j < n && s[j] != '>') ++j;
            i = j + 1; textStart = i;
            continue;
        }
        if (c == '?') { b.text(s + textStart, (int)(lt - textStart)); u64 j = i; while (j < n && s[j] != '>') ++j; i = j + 1; textStart = i; continue; }
        bool closing = c == '/';
        u64 j = i + 1 + (closing ? 1 : 0);
        if (j >= n || !((s[j] >= 'a' && s[j] <= 'z') || (s[j] >= 'A' && s[j] <= 'Z'))) { ++i; continue; }
        b.text(s + textStart, (int)(lt - textStart));
        u64 ns = j;
        while (j < n && !isSpace(s[j]) && s[j] != '>' && s[j] != '/') ++j;
        int nl = (int)(j - ns);
        char* name = a.dup(s + ns, nl);
        for (int k = 0; k < nl; ++k) name[k] = lower(name[k]);
        u16 tag = tagFromName(name, nl);

        int na = 0;
        bool selfClose = false;
        while (j < n && s[j] != '>') {
            while (j < n && (isSpace(s[j]) || s[j] == '/')) { if (s[j] == '/' && j + 1 < n && s[j + 1] == '>') selfClose = true; ++j; }
            if (j >= n || s[j] == '>') break;
            u64 as = j;
            while (j < n && !isSpace(s[j]) && s[j] != '=' && s[j] != '>' && !(s[j] == '/' && j + 1 < n && s[j + 1] == '>')) ++j;
            int al = (int)(j - as);
            while (j < n && isSpace(s[j])) ++j;
            const char* val = "";
            int vlen = 0;
            const char* vstart = nullptr;
            if (j < n && s[j] == '=') {
                ++j;
                while (j < n && isSpace(s[j])) ++j;
                if (j < n && (s[j] == '"' || s[j] == '\'')) {
                    char q = s[j++]; u64 vs = j;
                    while (j < n && s[j] != q) ++j;
                    vstart = s + vs; vlen = (int)(j - vs);
                    if (j < n) ++j;
                } else {
                    u64 vs = j;
                    while (j < n && !isSpace(s[j]) && s[j] != '>') ++j;
                    vstart = s + vs; vlen = (int)(j - vs);
                }
            }
            if (!closing && al > 0 && na < 64) {
                char* an = a.dup(s + as, al);
                for (int k = 0; k < al; ++k) an[k] = lower(an[k]);
                bool dupe = false;
                for (int k = 0; k < na; ++k) if (!strcmp(attrs[k].name, an)) dupe = true;
                if (!dupe) {
                    if (vstart) { int dl; val = decodeEntities(a, vstart, vlen, dl); }
                    attrs[na].name = an; attrs[na].value = val; ++na;
                }
            }
        }
        i = j < n ? j + 1 : n;
        textStart = i;
        if (closing) { b.end(tag, name); continue; }
        b.start(tag, name, attrs, na, selfClose);

        if (tag == T_SCRIPT || tag == T_STYLE || tag == T_TEXTAREA || tag == T_TITLE || tag == T_SVG || tag == T_TEMPLATE) {
            if (selfClose) { b.end(tag, name); continue; }
            u64 k = i;
            while (k + nl + 2 < n) {
                if (s[k] == '<' && s[k + 1] == '/' && eqCiN(s + k + 2, name, nl)) break;
                ++k;
            }
            if (k + nl + 2 >= n) k = n;
            if (tag == T_STYLE || tag == T_TEXTAREA || tag == T_TITLE || tag == T_SCRIPT || tag == T_SVG) b.text(s + i, (int)(k - i));
            b.end(tag, name);
            u64 e = k; while (e < n && s[e] != '>') ++e;
            i = e < n ? e + 1 : n;
            textStart = i;
        }
    }
    b.text(s + textStart, (int)(n - textStart));
    if (!b.body) b.ensureBody();
    return b.root;
}

Node* findFirst(Node* root, u16 tag) {
    if (!root) return nullptr;
    if (root->tag == tag) return root;
    for (Node* c = root->first; c; c = c->next) if (Node* f = findFirst(c, tag)) return f;
    return nullptr;
}

int collectText(const Node* n, char* out, int cap) {
    int k = 0;
    auto rec = [&](auto&& self, const Node* x) -> void {
        if (x->tag == T_TEXT) {
            for (int i = 0; i < x->textLen && k < cap - 1; ++i) {
                char c = x->text[i];
                if (isSpace(c)) { if (k && out[k - 1] != ' ') out[k++] = ' '; }
                else out[k++] = c;
            }
            return;
        }
        if (x->tag == T_SCRIPT || x->tag == T_STYLE) return;
        for (const Node* c = x->first; c; c = c->next) self(self, c);
    };
    rec(rec, n);
    while (k && out[k - 1] == ' ') --k;
    int s = 0; while (s < k && out[s] == ' ') ++s;
    if (s) { for (int i = s; i < k; ++i) out[i - s] = out[i]; k -= s; }
    out[k] = 0;
    return k;
}

namespace {
const u16 CP1251[128] = {
    0x0402,0x0403,0x201A,0x0453,0x201E,0x2026,0x2020,0x2021,0x20AC,0x2030,0x0409,0x2039,0x040A,0x040C,0x040B,0x040F,
    0x0452,0x2018,0x2019,0x201C,0x201D,0x2022,0x2013,0x2014,0x0000,0x2122,0x0459,0x203A,0x045A,0x045C,0x045B,0x045F,
    0x00A0,0x040E,0x045E,0x0408,0x00A4,0x0490,0x00A6,0x00A7,0x0401,0x00A9,0x0404,0x00AB,0x00AC,0x00AD,0x00AE,0x0407,
    0x00B0,0x00B1,0x0406,0x0456,0x0491,0x00B5,0x00B6,0x00B7,0x0451,0x2116,0x0454,0x00BB,0x0458,0x0405,0x0455,0x0457,
    0x0410,0x0411,0x0412,0x0413,0x0414,0x0415,0x0416,0x0417,0x0418,0x0419,0x041A,0x041B,0x041C,0x041D,0x041E,0x041F,
    0x0420,0x0421,0x0422,0x0423,0x0424,0x0425,0x0426,0x0427,0x0428,0x0429,0x042A,0x042B,0x042C,0x042D,0x042E,0x042F,
    0x0430,0x0431,0x0432,0x0433,0x0434,0x0435,0x0436,0x0437,0x0438,0x0439,0x043A,0x043B,0x043C,0x043D,0x043E,0x043F,
    0x0440,0x0441,0x0442,0x0443,0x0444,0x0445,0x0446,0x0447,0x0448,0x0449,0x044A,0x044B,0x044C,0x044D,0x044E,0x044F,
};
const u16 KOI8R[128] = {
    0x2500,0x2502,0x250C,0x2510,0x2514,0x2518,0x251C,0x2524,0x252C,0x2534,0x253C,0x2580,0x2584,0x2588,0x258C,0x2590,
    0x2591,0x2592,0x2593,0x2320,0x25A0,0x2219,0x221A,0x2248,0x2264,0x2265,0x00A0,0x2321,0x00B0,0x00B2,0x00B7,0x00F7,
    0x2550,0x2551,0x2552,0x0451,0x2553,0x2554,0x2555,0x2556,0x2557,0x2558,0x2559,0x255A,0x255B,0x255C,0x255D,0x255E,
    0x255F,0x2560,0x2561,0x0401,0x2562,0x2563,0x2564,0x2565,0x2566,0x2567,0x2568,0x2569,0x256A,0x256B,0x256C,0x00A9,
    0x044E,0x0430,0x0431,0x0446,0x0434,0x0435,0x0444,0x0433,0x0445,0x0438,0x0439,0x043A,0x043B,0x043C,0x043D,0x043E,
    0x043F,0x044F,0x0440,0x0441,0x0442,0x0443,0x0436,0x0432,0x044C,0x044B,0x0437,0x0448,0x044D,0x0449,0x0447,0x044A,
    0x042E,0x0410,0x0411,0x0426,0x0414,0x0415,0x0424,0x0413,0x0425,0x0418,0x0419,0x041A,0x041B,0x041C,0x041D,0x041E,
    0x041F,0x042F,0x0420,0x0421,0x0422,0x0423,0x0416,0x0412,0x042C,0x042B,0x0417,0x0428,0x042D,0x0429,0x0427,0x042A,
};
bool csEq(const char* a, const char* b) { while (*a && *b) { if (lower(*a) != lower(*b)) return false; ++a; ++b; } return !*a && !*b; }
}

const char* toUtf8(Arena& a, const char* src, u64 len, const char* cs, u64& outLen) {
    const u16* table = nullptr;
    bool latin1 = false;
    if (cs && (csEq(cs, "windows-1251") || csEq(cs, "cp1251") || csEq(cs, "win-1251") || csEq(cs, "x-cp1251"))) table = CP1251;
    else if (cs && (csEq(cs, "koi8-r") || csEq(cs, "koi8r") || csEq(cs, "koi8-u"))) table = KOI8R;
    else if (cs && (csEq(cs, "iso-8859-1") || csEq(cs, "latin1") || csEq(cs, "windows-1252") || csEq(cs, "us-ascii"))) latin1 = true;
    if (!table && !latin1) { outLen = len; return src; }
    char* o = static_cast<char*>(a.alloc(len * 3 + 1));
    u64 k = 0;
    for (u64 i = 0; i < len; ++i) {
        u8 c = (u8)src[i];
        if (c < 0x80) { o[k++] = (char)c; continue; }
        u32 cp = table ? table[c - 0x80] : c;
        if (!cp) cp = 0xFFFD;
        k += (u64)putUtf8(o + k, cp);
    }
    o[k] = 0;
    outLen = k;
    return o;
}

void sniffCharset(const char* s, u64 n, char* out, int cap) {
    out[0] = 0;
    if (n > 4096) n = 4096;
    for (u64 i = 0; i + 8 < n; ++i) {
        if (eqCiN(s + i, "charset=", 8)) {
            u64 j = i + 8;
            if (j < n && (s[j] == '"' || s[j] == '\'')) ++j;
            int k = 0;
            while (j < n && k < cap - 1 && s[j] != '"' && s[j] != '\'' && s[j] != ';' && s[j] != '>' && !isSpace(s[j])) out[k++] = lower(s[j++]);
            out[k] = 0;
            if (k) return;
        }
    }
}

Node* newElement(Arena& a, const char* name) {
    Node* n = newNode(a);
    if (!n) return nullptr;
    int l = (int)strlen(name);
    char* nm = static_cast<char*>(a.alloc((u64)l + 1));
    if (!nm) return nullptr;
    for (int i = 0; i < l; ++i) nm[i] = lower(name[i]);
    nm[l] = 0;
    n->tag = tagFromName(nm, l);
    n->name = nm;
    return n;
}

Node* newText(Arena& a, const char* s, int len) {
    Node* n = newNode(a);
    if (!n) return nullptr;
    n->tag = T_TEXT;
    n->text = a.dup(s, len);
    n->textLen = len;
    return n;
}

static void refreshIdClass(Arena& a, Node* n) {
    n->id = nullptr; n->classes = nullptr; n->nclasses = 0;
    for (int i = 0; i < n->nattrs; ++i) {
        if (!strcmp(n->attrs[i].name, "id")) n->id = n->attrs[i].value;
        else if (!strcmp(n->attrs[i].name, "class")) {
            const char* v = n->attrs[i].value;
            int cnt = 0;
            for (const char* p = v; *p;) { while (isSpace(*p)) ++p; if (!*p) break; ++cnt; while (*p && !isSpace(*p)) ++p; }
            if (!cnt) continue;
            n->classes = static_cast<const char**>(a.alloc(sizeof(char*) * (u64)cnt));
            if (!n->classes) continue;
            int k = 0;
            for (const char* p = v; *p && k < cnt;) {
                while (isSpace(*p)) ++p;
                if (!*p) break;
                const char* st = p; while (*p && !isSpace(*p)) ++p;
                n->classes[k++] = a.dup(st, (int)(p - st));
            }
            n->nclasses = k;
        }
    }
}

void setAttr(Arena& a, Node* n, const char* name, const char* value) {
    char lname[64]; int l = 0;
    for (; name[l] && l < 63; ++l) lname[l] = lower(name[l]);
    lname[l] = 0;
    const char* v = a.dup(value, (int)strlen(value));
    for (int i = 0; i < n->nattrs; ++i) if (!strcmp(n->attrs[i].name, lname)) { n->attrs[i].value = v; refreshIdClass(a, n); return; }
    Attr* na = static_cast<Attr*>(a.alloc(sizeof(Attr) * (u64)(n->nattrs + 1)));
    if (!na) return;
    if (n->nattrs) memcpy(na, n->attrs, sizeof(Attr) * (usize)n->nattrs);
    na[n->nattrs].name = a.dup(lname, l);
    na[n->nattrs].value = v;
    n->attrs = na;
    ++n->nattrs;
    refreshIdClass(a, n);
}

void removeAttr(Arena& a, Node* n, const char* name) {
    for (int i = 0; i < n->nattrs; ++i) if (!strcmp(n->attrs[i].name, name)) {
        for (int k = i + 1; k < n->nattrs; ++k) n->attrs[k - 1] = n->attrs[k];
        --n->nattrs;
        refreshIdClass(a, n);
        return;
    }
}

Node* parseFragment(Arena& a, const char* s, u64 len) {
    Node* root = parseHtml(a, s, len);
    if (!root) return nullptr;
    Node* body = findFirst(root, T_BODY);
    return body ? body : root;
}

static void putEsc(void (*put)(void*, const char*, int), void* ctx, const char* s, int n, bool attr) {
    int st = 0;
    for (int i = 0; i < n; ++i) {
        const char* r = nullptr;
        if (s[i] == '&') r = "&amp;";
        else if (s[i] == '<' && !attr) r = "&lt;";
        else if (s[i] == '>' && !attr) r = "&gt;";
        else if (s[i] == '"' && attr) r = "&quot;";
        if (!r) continue;
        if (i > st) put(ctx, s + st, i - st);
        put(ctx, r, (int)strlen(r));
        st = i + 1;
    }
    if (n > st) put(ctx, s + st, n - st);
}

static void serializeRec(const Node* n, void (*put)(void*, const char*, int), void* ctx, int depth) {
    if (depth > 200) return;
    if (n->tag == T_TEXT) {
        bool raw = n->parent && (n->parent->tag == T_SCRIPT || n->parent->tag == T_STYLE);
        if (raw) put(ctx, n->text, n->textLen); else putEsc(put, ctx, n->text, n->textLen, false);
        return;
    }
    if (n->tag == T_ROOT) { for (const Node* k = n->first; k; k = k->next) serializeRec(k, put, ctx, depth + 1); return; }
    const char* nm = n->name ? n->name : tagName(n->tag);
    put(ctx, "<", 1); put(ctx, nm, (int)strlen(nm));
    for (int i = 0; i < n->nattrs; ++i) {
        put(ctx, " ", 1); put(ctx, n->attrs[i].name, (int)strlen(n->attrs[i].name));
        put(ctx, "=\"", 2); putEsc(put, ctx, n->attrs[i].value, (int)strlen(n->attrs[i].value), true); put(ctx, "\"", 1);
    }
    put(ctx, ">", 1);
    if (isVoid(n->tag)) return;
    for (const Node* k = n->first; k; k = k->next) serializeRec(k, put, ctx, depth + 1);
    put(ctx, "</", 2); put(ctx, nm, (int)strlen(nm)); put(ctx, ">", 1);
}

void serialize(const Node* n, bool outer, void (*put)(void*, const char*, int), void* ctx) {
    if (outer) { serializeRec(n, put, ctx, 0); return; }
    for (const Node* k = n->first; k; k = k->next) serializeRec(k, put, ctx, 0);
}
}
