// ЫвакОС - JavaScript на страницах (QuickJS): базовые операции над DOM для
// prelude.js, где на них построен обычный API браузера.
#include "dom.hpp"
#include "quickjs.h"
#include "../mem/heap.hpp"
#include "../lib/klog.hpp"
#include "../lib/string.h"
#include "../lib/lock.hpp"
#include "../sched/sched.hpp"
#include "../cpu/pit.hpp"
#include "../net/http.hpp"
#include "../fs/ramfs.hpp"
#include "../apps/shell.hpp"
#include "../lib/new.hpp"
#include "audio_js.hpp"

extern "C" const char yvak_js_prelude[];
extern "C" const char yvak_js_tinymce[];

namespace yvak::js {

using namespace yvak::web;

namespace {

u64 nowMs() { u64 hz = pit::hz() ? pit::hz() : 1000; return pit::ticks() * 1000 / hz; }
void scopy(char* d, const char* s, int cap) { int i = 0; if (s) for (; s[i] && i < cap - 1; ++i) d[i] = s[i]; d[i] = 0; }
void scat(char* d, const char* s, int cap) { int n = (int)strlen(d); scopy(d + n, s, cap - n); }

struct Doc;

struct NetReq {
    Doc* doc;
    int id;
    char method[8];
    char* url;
    char* body;
    char ctype[96];
    char* hdrs;
    volatile int state;         // 0 ждёт, 1 идёт, 2 готов
    bool orphan, noLocal;
    int status;
    char type[128];
    char finalUrl[2048];
    u8* data;
    u64 len;
    NetReq* next;
};

Lock g_netLk;
NetReq* g_net = nullptr;
int g_netTid = -1;

struct Timer { int id; u64 due; };

struct Doc {
    JSRuntime* rt = nullptr;
    JSContext* ctx = nullptr;
    Page* page = nullptr;
    JSValue proto = JS_UNDEFINED;
    JSValue api = JS_UNDEFINED;
    Node** wrapped = nullptr;
    int nwrapped = 0, capWrapped = 0;
    Timer timers[256];
    int ntimers = 0;
    bool dirty = false, titleChanged = false;
    bool stale = true;              // DOM менялся после последней вёрстки
    int reflows = 0;                // перевёрстки за текущий заход скрипта
    char nav[2048] = {};
    bool navReplace = false;
    char open[2048] = {};
    char alert[512] = {};
    char pushUrl[2048] = {};
    Node* submit = nullptr;
    Node* focus = nullptr;
    int scrollTo = -1;
    int vw = 1000, vh = 700, scrollY = 0;
    u64 deadline = 0;
    char host[256] = {};
    Node* curScript = nullptr;
};

JSClassID g_cls = 0;
u32 g_geomGen = 1;

void addGeometry(Node* n, int x, int y, int w, int h) {
    for (int depth = 0; n && depth < 64; n = n->parent, ++depth) {
        if (n->ggen != g_geomGen) { n->ggen = g_geomGen; n->gx = x; n->gy = y; n->gw = w; n->gh = h; continue; }
        int x1 = n->gx + n->gw, y1 = n->gy + n->gh;
        if (x < n->gx) n->gx = x;
        if (y < n->gy) n->gy = y;
        if (x + w > x1) x1 = x + w;
        if (y + h > y1) y1 = y + h;
        n->gw = x1 - n->gx; n->gh = y1 - n->gy;
    }
}

Doc* docOf(JSContext* ctx) { return static_cast<Doc*>(JS_GetContextOpaque(ctx)); }
Node* N(JSValueConst v) { return static_cast<Node*>(JS_GetOpaque(v, g_cls)); }

JSValue W(Doc* d, Node* n) {
    if (!n) return JS_NULL;
    if (n->js) return JS_DupValue(d->ctx, JS_MKPTR(JS_TAG_OBJECT, n->js));
    JSValue o = JS_NewObjectProtoClass(d->ctx, d->proto, g_cls);
    if (JS_IsException(o)) return o;
    JS_SetOpaque(o, n);
    if (d->nwrapped >= d->capWrapped) {
        int nc = d->capWrapped ? d->capWrapped * 2 : 256;
        Node** nw = static_cast<Node**>(heap::kmalloc(sizeof(Node*) * (u64)nc));
        if (!nw) return o;
        if (d->wrapped) { memcpy(nw, d->wrapped, sizeof(Node*) * (usize)d->nwrapped); heap::kfree(d->wrapped); }
        d->wrapped = nw; d->capWrapped = nc;
    }
    d->wrapped[d->nwrapped++] = n;
    n->js = JS_VALUE_GET_PTR(o);
    return JS_DupValue(d->ctx, o);
}

// Строка из JS во временный буфер ядра (освободить heap::kfree).
char* str(JSContext* ctx, JSValueConst v, int* lenOut = nullptr) {
    size_t len = 0;
    const char* s = JS_ToCStringLen(ctx, &len, v);
    if (!s) return nullptr;
    char* r = static_cast<char*>(heap::kmalloc(len + 1));
    if (r) { memcpy(r, s, len); r[len] = 0; }
    JS_FreeCString(ctx, s);
    if (lenOut) *lenOut = (int)len;
    return r;
}

void logExc(JSContext* ctx, const char* where) {
    JSValue e = JS_GetException(ctx);
    const char* s = JS_ToCString(ctx, e);
    JSValue st = JS_IsObject(e) ? JS_GetPropertyStr(ctx, e, "stack") : JS_UNDEFINED;
    const char* ss = JS_IsString(st) ? JS_ToCString(ctx, st) : nullptr;
    klog::f("js: %s: %s %s\n", where, s ? s : "?", ss ? ss : "");
    if (ss) JS_FreeCString(ctx, ss);
    if (s) JS_FreeCString(ctx, s);
    JS_FreeValue(ctx, st);
    JS_FreeValue(ctx, e);
}

void runJobs(Doc* d) {
    JSContext* c;
    for (int i = 0; i < 1000; ++i) {
        int r = JS_ExecutePendingJob(d->rt, &c);
        if (r <= 0) { if (r < 0) logExc(c, "промис"); if (r == 0) break; }
    }
}

int interrupt(JSRuntime*, void* op) {
    Doc* d = static_cast<Doc*>(op);
    return d->deadline && nowMs() > d->deadline;
}

void enter(Doc* d, u64 budgetMs) {
    JS_UpdateStackTop(d->rt);
    d->deadline = nowMs() + budgetMs;
    d->reflows = 0;
}

// Скрипт спрашивает размеры после правки DOM: верстаем сразу, как браузеры.
// Анимации меряют на каждом шаге, поэтому за один заход не больше MAX_REFLOWS.
constexpr int MAX_REFLOWS = 40;
void reflow(Doc* d) {
    if (!d->stale || d->reflows >= MAX_REFLOWS) return;
    Page* p = d->page;
    if (!p->styles || !p->root) return;
    ++d->reflows;
    computeStyles(p->styles, p->root);
    Layout* L = static_cast<Layout*>(heap::kmalloc(sizeof(Layout)));
    if (!L) return;
    new (L) Layout();
    LayoutOpts o; o.width = d->vw > 0 ? d->vw : 1000; o.zoom = 100;
    layoutPage(*L, p, o);
    ++g_geomGen;
    for (int i = 0; i < L->n; ++i) if (L->items[i].node) addGeometry(L->items[i].node, L->items[i].x, L->items[i].y, L->items[i].w, L->items[i].h);
    layoutFree(*L);
    L->~Layout();
    heap::kfree(L);
    d->stale = false;
}

JSValue callApi(Doc* d, const char* fn, int argc, JSValue* argv) {
    JSValue f = JS_GetPropertyStr(d->ctx, d->api, fn);
    JSValue r = JS_Call(d->ctx, f, JS_UNDEFINED, argc, argv);
    JS_FreeValue(d->ctx, f);
    if (JS_IsException(r)) { logExc(d->ctx, fn); r = JS_UNDEFINED; }
    return r;
}

// ---- узлы ----

void detach(Node* c) {
    Node* p = c->parent;
    if (!p) return;
    Node* prev = nullptr;
    for (Node* k = p->first; k; prev = k, k = k->next) if (k == c) {
        if (prev) prev->next = c->next; else p->first = c->next;
        if (p->last == c) p->last = prev;
        break;
    }
    c->parent = nullptr; c->next = nullptr;
}

bool isAncestor(Node* a, Node* n) { for (Node* p = n; p; p = p->parent) if (p == a) return true; return false; }

void insertBefore(Node* p, Node* c, Node* ref) {
    if (ref && ref->parent != p) ref = nullptr;
    detach(c);
    c->parent = p;
    if (!ref) {
        c->next = nullptr;
        if (p->last) p->last->next = c; else p->first = c;
        p->last = c;
        return;
    }
    Node* prev = nullptr;
    for (Node* k = p->first; k && k != ref; k = k->next) prev = k;
    c->next = ref;
    if (prev) prev->next = c; else p->first = c;
}

Node* cloneNode(Arena& a, Node* n, bool deep) {
    Node* c = n->tag == T_TEXT ? newText(a, n->text, n->textLen) : newElement(a, n->name ? n->name : tagName(n->tag));
    if (!c) return nullptr;
    if (n->tag != T_TEXT) {
        c->tag = n->tag;
        for (int i = 0; i < n->nattrs; ++i) setAttr(a, c, n->attrs[i].name, n->attrs[i].value);
    }
    if (deep) for (Node* k = n->first; k; k = k->next) { Node* kc = cloneNode(a, k, true); if (kc) insertBefore(c, kc, nullptr); }
    return c;
}

struct Buf { char* p = nullptr; u64 n = 0, cap = 0; };
void bufPut(void* ctx, const char* s, int len) {
    Buf& b = *static_cast<Buf*>(ctx);
    if (b.n + (u64)len + 1 > b.cap) {
        u64 nc = b.cap ? b.cap * 2 : 1024;
        while (nc < b.n + (u64)len + 1) nc *= 2;
        char* np = static_cast<char*>(heap::kmalloc(nc));
        if (!np) return;
        if (b.p) { memcpy(np, b.p, b.n); heap::kfree(b.p); }
        b.p = np; b.cap = nc;
    }
    memcpy(b.p + b.n, s, (usize)len); b.n += (u64)len; b.p[b.n] = 0;
}
void textRec(Node* n, Buf& b, int depth) {
    if (depth > 300) return;
    if (n->tag == T_TEXT) { bufPut(&b, n->text, n->textLen); return; }
    if (n->tag == T_SCRIPT || n->tag == T_STYLE) return;
    for (Node* k = n->first; k; k = k->next) textRec(k, b, depth + 1);
}
JSValue bufStr(JSContext* ctx, Buf& b) {
    JSValue v = JS_NewStringLen(ctx, b.p ? b.p : "", b.n);
    if (b.p) heap::kfree(b.p);
    return v;
}

Node* findId(Node* n, const char* id, int depth) {
    if (depth > 300) return nullptr;
    for (Node* k = n->first; k; k = k->next) {
        if (!k->isElement()) continue;
        if (k->id && !strcmp(k->id, id)) return k;
        if (Node* r = findId(k, id, depth + 1)) return r;
    }
    return nullptr;
}

#define NATIVE(name) JSValue name(JSContext* ctx, JSValueConst, int argc, JSValueConst* argv)
#define ARG(i) (argc > (i) ? argv[i] : JS_UNDEFINED)

NATIVE(nType) {
    Node* n = N(ARG(0));
    Doc* d = docOf(ctx);
    if (!n) return JS_NewInt32(ctx, 0);
    if (n->tag == T_TEXT) return JS_NewInt32(ctx, 3);
    if (n->tag == T_ROOT) return JS_NewInt32(ctx, n == d->page->root ? 9 : 11);
    return JS_NewInt32(ctx, 1);
}
NATIVE(nTag) {
    Node* n = N(ARG(0));
    if (!n || !n->isElement()) return JS_NewString(ctx, n && n->tag == T_TEXT ? "#text" : "#document");
    const char* nm = n->name ? n->name : tagName(n->tag);
    char u[64]; int i = 0;
    for (; nm[i] && i < 63; ++i) u[i] = nm[i] >= 'a' && nm[i] <= 'z' ? (char)(nm[i] - 32) : nm[i];
    u[i] = 0;
    return JS_NewString(ctx, u);
}
NATIVE(nParent) { Node* n = N(ARG(0)); return W(docOf(ctx), n ? n->parent : nullptr); }
NATIVE(nFirst) { Node* n = N(ARG(0)); return W(docOf(ctx), n ? n->first : nullptr); }
NATIVE(nLast) { Node* n = N(ARG(0)); return W(docOf(ctx), n ? n->last : nullptr); }
NATIVE(nNext) { Node* n = N(ARG(0)); return W(docOf(ctx), n ? n->next : nullptr); }
NATIVE(nPrev) {
    Node* n = N(ARG(0));
    if (!n || !n->parent) return JS_NULL;
    Node* prev = nullptr;
    for (Node* k = n->parent->first; k && k != n; k = k->next) prev = k;
    return W(docOf(ctx), prev);
}
NATIVE(nChildren) {
    Node* n = N(ARG(0));
    bool elemsOnly = JS_ToBool(ctx, ARG(1));
    JSValue arr = JS_NewArray(ctx);
    if (!n) return arr;
    u32 i = 0;
    Doc* d = docOf(ctx);
    for (Node* k = n->first; k; k = k->next) if (!elemsOnly || k->isElement()) JS_SetPropertyUint32(ctx, arr, i++, W(d, k));
    return arr;
}
NATIVE(nData) { Node* n = N(ARG(0)); if (!n || n->tag != T_TEXT) return JS_NewString(ctx, ""); return JS_NewStringLen(ctx, n->text ? n->text : "", (size_t)n->textLen); }
NATIVE(nSetData) {
    Node* n = N(ARG(0)); Doc* d = docOf(ctx);
    if (!n || n->tag != T_TEXT) return JS_UNDEFINED;
    int len; char* s = str(ctx, ARG(1), &len);
    if (!s) return JS_EXCEPTION;
    n->text = d->page->arena.dup(s, len); n->textLen = len;
    heap::kfree(s);
    d->dirty = d->stale = true;
    return JS_UNDEFINED;
}
NATIVE(nGetAttr) {
    Node* n = N(ARG(0));
    if (!n || !n->isElement()) return JS_NULL;
    char* nm = str(ctx, ARG(1));
    if (!nm) return JS_EXCEPTION;
    for (char* c = nm; *c; ++c) if (*c >= 'A' && *c <= 'Z') *c = (char)(*c + 32);
    const char* v = n->attr(nm);
    heap::kfree(nm);
    return v ? JS_NewString(ctx, v) : JS_NULL;
}
NATIVE(nSetAttr) {
    Node* n = N(ARG(0)); Doc* d = docOf(ctx);
    if (!n || !n->isElement()) return JS_UNDEFINED;
    char* nm = str(ctx, ARG(1)); char* v = str(ctx, ARG(2));
    if (nm && v) {
        setAttr(d->page->arena, n, nm, v);
        if ((n->tag == T_INPUT || n->tag == T_TEXTAREA) && !strcmp(nm, "value")) { n->value = nullptr; ensureValue(d->page, n); }
        // Новый адрес картинки после загрузки страницы: в очередь загрузчика сразу.
        if (n->tag == T_IMG && (!strcmp(nm, "src") || !strcmp(nm, "SRC"))) n->imgIndex = pageImage(d->page, v);
        d->dirty = d->stale = true;
    }
    if (nm) heap::kfree(nm);
    if (v) heap::kfree(v);
    return JS_UNDEFINED;
}
NATIVE(nRemoveAttr) {
    Node* n = N(ARG(0)); Doc* d = docOf(ctx);
    if (!n || !n->isElement()) return JS_UNDEFINED;
    char* nm = str(ctx, ARG(1));
    if (nm) { for (char* c = nm; *c; ++c) if (*c >= 'A' && *c <= 'Z') *c = (char)(*c + 32); removeAttr(d->page->arena, n, nm); heap::kfree(nm); d->dirty = d->stale = true; }
    return JS_UNDEFINED;
}
NATIVE(nAttrNames) {
    Node* n = N(ARG(0));
    JSValue arr = JS_NewArray(ctx);
    if (n) for (int i = 0; i < n->nattrs; ++i) JS_SetPropertyUint32(ctx, arr, (u32)i, JS_NewString(ctx, n->attrs[i].name));
    return arr;
}
NATIVE(nCreate) {
    Doc* d = docOf(ctx);
    char* nm = str(ctx, ARG(0));
    if (!nm) return JS_EXCEPTION;
    Node* n = newElement(d->page->arena, nm);
    heap::kfree(nm);
    if (n && (n->tag == T_INPUT || n->tag == T_TEXTAREA || n->tag == T_SELECT)) ensureValue(d->page, n);
    return W(d, n);
}
NATIVE(nCreateText) {
    Doc* d = docOf(ctx);
    int len; char* s = str(ctx, ARG(0), &len);
    if (!s) return JS_EXCEPTION;
    Node* n = newText(d->page->arena, s, len);
    heap::kfree(s);
    return W(d, n);
}
NATIVE(nCreateFragment) {
    Doc* d = docOf(ctx);
    Node* n = newElement(d->page->arena, "#fragment");
    if (n) n->tag = T_ROOT;
    return W(d, n);
}
NATIVE(nInsert) {
    Node* p = N(ARG(0)); Node* c = N(ARG(1)); Node* ref = N(ARG(2));
    Doc* d = docOf(ctx);
    if (!p || !c || p == c || isAncestor(c, p)) return JS_ThrowTypeError(ctx, "insert: недопустимый узел");
    if (c->tag == T_ROOT && c != d->page->root) {
        while (c->first) insertBefore(p, c->first, ref);
    } else insertBefore(p, c, ref);
    d->dirty = d->stale = true;
    return JS_UNDEFINED;
}
NATIVE(nRemove) {
    Node* c = N(ARG(0));
    if (c && c->parent) { detach(c); docOf(ctx)->dirty = docOf(ctx)->stale = true; }
    return JS_UNDEFINED;
}
NATIVE(nClone) {
    Node* n = N(ARG(0)); Doc* d = docOf(ctx);
    if (!n) return JS_NULL;
    return W(d, cloneNode(d->page->arena, n, JS_ToBool(ctx, ARG(1))));
}
NATIVE(nHtml) {
    Node* n = N(ARG(0));
    Buf b;
    if (n) serialize(n, JS_ToBool(ctx, ARG(1)), bufPut, &b);
    return bufStr(ctx, b);
}
NATIVE(nParse) {
    Doc* d = docOf(ctx);
    int len; char* s = str(ctx, ARG(0), &len);
    if (!s) return JS_EXCEPTION;
    Node* body = parseFragment(d->page->arena, s, (u64)len);
    heap::kfree(s);
    Node* frag = newElement(d->page->arena, "#fragment");
    if (!frag) return JS_NULL;
    frag->tag = T_ROOT;
    if (body) while (body->first) insertBefore(frag, body->first, nullptr);
    for (Node* k = frag->first; k; k = k->next) if (k->tag == T_INPUT || k->tag == T_TEXTAREA || k->tag == T_SELECT) ensureValue(d->page, k);
    return W(d, frag);
}
NATIVE(nText) {
    Node* n = N(ARG(0));
    Buf b;
    if (n) textRec(n, b, 0);
    return bufStr(ctx, b);
}
NATIVE(nQuery) {
    Doc* d = docOf(ctx);
    Node* root = N(ARG(0));
    bool all = JS_ToBool(ctx, ARG(2));
    char* sel = str(ctx, ARG(1));
    if (!sel || !root) { if (sel) heap::kfree(sel); return all ? JS_NewArray(ctx) : JS_NULL; }
    int cap = all ? 4096 : 1;
    Node** out = static_cast<Node**>(heap::kmalloc(sizeof(Node*) * (u64)cap));
    int n = out ? cssQuery(d->page->styles, root, sel, out, cap) : 0;
    heap::kfree(sel);
    if (n < 0) { if (out) heap::kfree(out); return JS_ThrowSyntaxError(ctx, "селектор не поддерживается"); }
    JSValue r;
    if (all) { r = JS_NewArray(ctx); for (int i = 0; i < n; ++i) JS_SetPropertyUint32(ctx, r, (u32)i, W(d, out[i])); }
    else r = n > 0 ? W(d, out[0]) : JS_NULL;
    if (out) heap::kfree(out);
    return r;
}
NATIVE(nMatches) {
    Doc* d = docOf(ctx);
    Node* n = N(ARG(0));
    char* sel = str(ctx, ARG(1));
    int r = n && sel ? cssMatches(d->page->styles, sel, n) : 0;
    if (sel) heap::kfree(sel);
    if (r < 0) return JS_ThrowSyntaxError(ctx, "селектор не поддерживается");
    return JS_NewBool(ctx, r > 0);
}
NATIVE(nById) {
    Doc* d = docOf(ctx);
    char* id = str(ctx, ARG(0));
    if (!id) return JS_NULL;
    Node* r = findId(d->page->root, id, 0);
    heap::kfree(id);
    return W(d, r);
}
NATIVE(nRoot) { Doc* d = docOf(ctx); return W(d, d->page->root); }
NATIVE(nValue) {
    Node* n = N(ARG(0)); Doc* d = docOf(ctx);
    if (!n) return JS_NewString(ctx, "");
    ensureValue(d->page, n);
    return JS_NewStringLen(ctx, n->value ? n->value : "", (size_t)(n->value ? n->valueLen : 0));
}
NATIVE(nSetValue) {
    Node* n = N(ARG(0)); Doc* d = docOf(ctx);
    if (!n) return JS_UNDEFINED;
    int len; char* s = str(ctx, ARG(1), &len);
    if (!s) return JS_EXCEPTION;
    ensureValue(d->page, n);
    if (!n->value || len + 1 > n->valueCap) {
        int cap = len + 256;
        char* nv = static_cast<char*>(d->page->arena.alloc((u64)cap));
        if (nv) { n->value = nv; n->valueCap = cap; }
    }
    if (n->value && len + 1 <= n->valueCap) { memcpy(n->value, s, (usize)len); n->value[len] = 0; n->valueLen = len; }
    heap::kfree(s);
    d->dirty = d->stale = true;
    return JS_UNDEFINED;
}
NATIVE(nChecked) { Node* n = N(ARG(0)); return JS_NewBool(ctx, n && n->checked); }
NATIVE(nSetChecked) { Node* n = N(ARG(0)); if (n) { n->checked = JS_ToBool(ctx, ARG(1)); docOf(ctx)->dirty = docOf(ctx)->stale = true; } return JS_UNDEFINED; }
NATIVE(nSelIndex) { Node* n = N(ARG(0)); return JS_NewInt32(ctx, n ? n->selIndex : -1); }
NATIVE(nSetSelIndex) { Node* n = N(ARG(0)); int v = 0; JS_ToInt32(ctx, &v, ARG(1)); if (n) { n->selIndex = v; docOf(ctx)->dirty = docOf(ctx)->stale = true; } return JS_UNDEFINED; }
NATIVE(nRect) {
    Node* n = N(ARG(0)); Doc* d = docOf(ctx);
    reflow(d);
    JSValue a = JS_NewArray(ctx);
    bool ok = n && n->ggen == g_geomGen;
    JS_SetPropertyUint32(ctx, a, 0, JS_NewInt32(ctx, ok ? n->gx : 0));
    JS_SetPropertyUint32(ctx, a, 1, JS_NewInt32(ctx, ok ? n->gy - d->scrollY : 0));
    JS_SetPropertyUint32(ctx, a, 2, JS_NewInt32(ctx, ok ? n->gw : 0));
    JS_SetPropertyUint32(ctx, a, 3, JS_NewInt32(ctx, ok ? n->gh : 0));
    return a;
}
// getComputedStyle: значения после каскада, как строки CSS.
void csPut(JSContext* ctx, JSValue o, const char* k, const char* v) { JS_SetPropertyStr(ctx, o, k, JS_NewString(ctx, v)); }
void csPx(JSContext* ctx, JSValue o, const char* k, int v) {
    char b[24]; int n = 0; u32 a = (u32)(v < 0 ? -v : v);
    char t[12]; int m = 0; do { t[m++] = (char)('0' + a % 10); a /= 10; } while (a);
    if (v < 0) b[n++] = '-';
    while (m) b[n++] = t[--m];
    b[n++] = 'p'; b[n++] = 'x'; b[n] = 0;
    csPut(ctx, o, k, b);
}
void csColor(JSContext* ctx, JSValue o, const char* k, u32 c) {
    char b[48]; int n = 0;
    auto num = [&](u32 v) { char t[4]; int m = 0; do { t[m++] = (char)('0' + v % 10); v /= 10; } while (v); while (m) b[n++] = t[--m]; };
    u32 a = c >> 24;
    for (const char* x = a == 255 ? "rgb(" : "rgba("; *x; ++x) b[n++] = *x;
    num((c >> 16) & 255); b[n++] = ','; b[n++] = ' '; num((c >> 8) & 255); b[n++] = ','; b[n++] = ' '; num(c & 255);
    if (a != 255) { b[n++] = ','; b[n++] = ' '; if (!a) b[n++] = '0'; else { b[n++] = '0'; b[n++] = '.'; u32 f = a * 100 / 255; b[n++] = (char)('0' + f / 10); if (f % 10) b[n++] = (char)('0' + f % 10); } }
    b[n++] = ')'; b[n] = 0;
    csPut(ctx, o, k, b);
}
NATIVE(nCs) {
    Node* n = N(ARG(0)); Doc* d = docOf(ctx);
    if (!n || !n->isElement()) return JS_NULL;
    reflow(d);
    const Style* st = n->style;
    if (!st) return JS_NULL;
    JSValue o = JS_NewObject(ctx);
    static const char* const DISP[] = { "none", "block", "inline", "inline-block", "list-item", "table", "table-row", "table-cell",
                                        "table-row-group", "table-caption", "flex", "contents", "inline-table" };
    const char* disp = st->display < 13 ? DISP[st->display] : "block";
    if (st->display != D_NONE && st->flexBox) disp = st->grid ? "grid" : (st->display == D_INLINE_BLOCK ? "inline-flex" : "flex");
    csPut(ctx, o, "display", disp);
    csPut(ctx, o, "visibility", st->hidden ? "hidden" : "visible");
    static const char* const POS[] = { "static", "relative", "absolute", "fixed", "sticky" };
    csPut(ctx, o, "position", st->position < 5 ? POS[st->position] : "static");
    csPut(ctx, o, "float", st->floatSide == 1 ? "left" : st->floatSide == 2 ? "right" : "none");
    csPut(ctx, o, "overflow", st->overflow ? "hidden" : "visible");
    csPut(ctx, o, "box-sizing", st->borderBox ? "border-box" : "content-box");
    static const char* const SIDE[] = { "top", "right", "bottom", "left" };
    char k[32];
    for (int i = 0; i < 4; ++i) {
        scopy(k, "margin-", sizeof(k)); scat(k, SIDE[i], sizeof(k)); csPx(ctx, o, k, st->m[i]);
        scopy(k, "padding-", sizeof(k)); scat(k, SIDE[i], sizeof(k)); csPx(ctx, o, k, st->p[i]);
        scopy(k, "border-", sizeof(k)); scat(k, SIDE[i], sizeof(k)); scat(k, "-width", sizeof(k)); csPx(ctx, o, k, st->bw[i]);
        scopy(k, "border-", sizeof(k)); scat(k, SIDE[i], sizeof(k)); scat(k, "-color", sizeof(k)); csColor(ctx, o, k, st->bc[i]);
        if (st->inset[i] == INSET_AUTO || ((st->insetPct >> i) & 1)) csPut(ctx, o, SIDE[i], "auto"); else csPx(ctx, o, SIDE[i], st->inset[i]);
    }
    // Ширина и высота - содержимого, по последней вёрстке (так их ждёт jQuery).
    bool geo = n->ggen == g_geomGen;
    int w = geo ? n->gw - st->p[1] - st->p[3] - st->bw[1] - st->bw[3] : st->width;
    int h = geo ? n->gh - st->p[0] - st->p[2] - st->bw[0] - st->bw[2] : st->height;
    if (st->borderBox && !geo) { w = st->width; h = st->height; }
    // Геометрия узла складывается из его элементов вёрстки, и у блока без фона
    // это рамка текста. Явная ширина в px надёжнее.
    if (st->width >= 0 && !st->widthPct && !st->widthAdd) {
        w = st->width;
        if (st->borderBox) w -= st->p[1] + st->p[3] + st->bw[1] + st->bw[3];
        if (st->minWidth > w) w = st->minWidth;
    }
    if (w >= 0 && (geo || st->width >= 0)) csPx(ctx, o, "width", w < 0 ? 0 : w); else csPut(ctx, o, "width", "auto");
    if (h >= 0 && (geo || st->height >= 0)) csPx(ctx, o, "height", h < 0 ? 0 : h); else csPut(ctx, o, "height", "auto");
    if (st->maxWidth >= 0) csPx(ctx, o, "max-width", st->maxWidth); else csPut(ctx, o, "max-width", "none");
    if (st->minWidth >= 0) csPx(ctx, o, "min-width", st->minWidth); else csPut(ctx, o, "min-width", "0px");
    if (st->minHeight >= 0) csPx(ctx, o, "min-height", st->minHeight); else csPut(ctx, o, "min-height", "0px");
    csColor(ctx, o, "color", st->color);
    csColor(ctx, o, "background-color", st->bg);
    csPx(ctx, o, "font-size", st->fontSize);
    { char b[8]; int v = st->weight; b[0] = (char)('0' + v / 100); b[1] = '0'; b[2] = '0'; b[3] = 0; csPut(ctx, o, "font-weight", b); }
    csPut(ctx, o, "font-style", st->italic ? "italic" : "normal");
    if (st->lineHeight > 0) csPx(ctx, o, "line-height", st->lineHeight); else csPut(ctx, o, "line-height", "normal");
    static const char* const AL[] = { "left", "center", "right", "justify" };
    csPut(ctx, o, "text-align", st->align < 4 ? AL[st->align] : "left");
    static const char* const WS[] = { "normal", "nowrap", "pre", "pre-wrap", "pre-line" };
    csPut(ctx, o, "white-space", st->ws < 5 ? WS[st->ws] : "normal");
    if (st->position) { char b[8]; int v = st->zIndex, m = 0; char t[8]; bool neg = v < 0; if (neg) v = -v; do { t[m++] = (char)('0' + v % 10); v /= 10; } while (v); int q = 0; if (neg) b[q++] = '-'; while (m) b[q++] = t[--m]; b[q] = 0; csPut(ctx, o, "z-index", b); }
    else csPut(ctx, o, "z-index", "auto");
    if (st->flexBox) csPut(ctx, o, "flex-direction", st->flexCol ? "column" : "row");
    return o;
}
NATIVE(nViewport) {
    Doc* d = docOf(ctx);
    JSValue a = JS_NewArray(ctx);
    JS_SetPropertyUint32(ctx, a, 0, JS_NewInt32(ctx, d->vw));
    JS_SetPropertyUint32(ctx, a, 1, JS_NewInt32(ctx, d->vh));
    JS_SetPropertyUint32(ctx, a, 2, JS_NewInt32(ctx, d->scrollY));
    return a;
}
NATIVE(nTitle) { return JS_NewString(ctx, docOf(ctx)->page->title); }
NATIVE(nSetTitle) {
    Doc* d = docOf(ctx);
    char* s = str(ctx, ARG(0));
    if (s) { scopy(d->page->title, s, sizeof(d->page->title)); heap::kfree(s); d->titleChanged = true; }
    return JS_UNDEFINED;
}
NATIVE(nUrl) { return JS_NewString(ctx, docOf(ctx)->page->url); }
NATIVE(nUa) { return JS_NewString(ctx, net::http::userAgent()); }
NATIVE(nResolve) {
    Doc* d = docOf(ctx);
    char* s = str(ctx, ARG(0));
    if (!s) return JS_EXCEPTION;
    char out[2048]; resolveRef(d->page->base, s, out, sizeof(out));
    heap::kfree(s);
    return JS_NewString(ctx, out);
}
NATIVE(nNav) {
    Doc* d = docOf(ctx);
    char* s = str(ctx, ARG(0));
    if (s) { resolveRef(d->page->base, s, d->nav, sizeof(d->nav)); heap::kfree(s); d->navReplace = JS_ToBool(ctx, ARG(1)); }
    return JS_UNDEFINED;
}
NATIVE(nOpen) {
    Doc* d = docOf(ctx);
    char* s = str(ctx, ARG(0));
    if (s) { resolveRef(d->page->base, s, d->open, sizeof(d->open)); heap::kfree(s); }
    return JS_UNDEFINED;
}
NATIVE(nAlert) { Doc* d = docOf(ctx); char* s = str(ctx, ARG(0)); if (s) { scopy(d->alert, s, sizeof(d->alert)); heap::kfree(s); } return JS_UNDEFINED; }
NATIVE(nPushUrl) {
    Doc* d = docOf(ctx);
    char* s = str(ctx, ARG(0));
    if (s) { resolveRef(d->page->base, s, d->pushUrl, sizeof(d->pushUrl)); heap::kfree(s); }
    return JS_UNDEFINED;
}
NATIVE(nSubmit) { Doc* d = docOf(ctx); d->submit = N(ARG(0)); return JS_UNDEFINED; }
NATIVE(nFocus) { Doc* d = docOf(ctx); d->focus = N(ARG(0)); return JS_UNDEFINED; }
NATIVE(nScrollTo) { Doc* d = docOf(ctx); int y = 0; JS_ToInt32(ctx, &y, ARG(0)); d->scrollTo = y < 0 ? 0 : y; return JS_UNDEFINED; }
NATIVE(nTimer) {
    Doc* d = docOf(ctx);
    int id = 0, ms = 0;
    JS_ToInt32(ctx, &id, ARG(0)); JS_ToInt32(ctx, &ms, ARG(1));
    if (ms < 4) ms = 4;
    for (int i = 0; i < d->ntimers; ++i) if (d->timers[i].id == id) { d->timers[i].due = nowMs() + (u64)ms; return JS_UNDEFINED; }
    if (d->ntimers < 256) d->timers[d->ntimers++] = Timer{ id, nowMs() + (u64)ms };
    return JS_UNDEFINED;
}
NATIVE(nClearTimer) {
    Doc* d = docOf(ctx);
    int id = 0; JS_ToInt32(ctx, &id, ARG(0));
    for (int i = 0; i < d->ntimers; ++i) if (d->timers[i].id == id) { d->timers[i] = d->timers[--d->ntimers]; break; }
    return JS_UNDEFINED;
}
NATIVE(nLog) {
    char* s = str(ctx, ARG(1));
    if (s) { klog::f("js: %s\n", s); heap::kfree(s); }
    return JS_UNDEFINED;
}
NATIVE(nNow) { return JS_NewFloat64(ctx, (double)nowMs()); }

// ---- сеть ----

void netWorker() {
    for (;;) {
        NetReq* r = nullptr;
        {
            Guard g(g_netLk);
            for (NetReq* q = g_net; q; q = q->next) if (q->state == 0) { r = q; r->state = 1; break; }
        }
        if (!r) { sched::nap(); continue; }
        net::http::Response resp;
        net::http::Options o;
        o.method = r->method;
        o.postData = r->body;
        if (r->ctype[0]) o.postType = r->ctype;
        o.headers = r->hdrs;
        o.noLocal = r->noLocal;
        o.maxBody = 16ull << 20;
        bool ok = net::http::get(r->url, resp, o);
        Guard g(g_netLk);
        r->status = ok ? resp.status : 0;
        scopy(r->type, resp.contentType, sizeof(r->type));
        scopy(r->finalUrl, resp.finalUrl[0] ? resp.finalUrl : r->url, sizeof(r->finalUrl));
        r->data = resp.body; r->len = resp.len;
        resp.body = nullptr;
        r->state = 2;
        if (r->orphan) {
            NetReq** pp = &g_net;
            while (*pp && *pp != r) pp = &(*pp)->next;
            if (*pp) *pp = r->next;
            if (r->data) heap::kfree(r->data);
            if (r->url) heap::kfree(r->url);
            if (r->body) heap::kfree(r->body);
            if (r->hdrs) heap::kfree(r->hdrs);
            heap::kfree(r);
        }
    }
}

// Заголовки от скрипта: [[имя, значение], ...] в строки запроса. Служебные
// (Host, Cookie, длина) задаёт сам клиент, переводы строк внутри отбрасываем.
char* headerLines(JSContext* ctx, JSValueConst arr, const char* referer) {
    Buf b;
    auto bad = [](const char* n) {
        static const char* const DENY[] = { "host", "cookie", "content-length", "content-type", "connection", "accept-encoding", "user-agent", "referer", "transfer-encoding", "accept" };
        for (const char* x : DENY) { const char* a = n; const char* c = x; while (*a && *c && ((*a | 32) == *c)) { ++a; ++c; } if (!*a && !*c) return true; }
        return false;
    };
    auto putClean = [&](const char* s) { for (; *s; ++s) if (*s != '\r' && *s != '\n') bufPut(&b, s, 1); };
    if (JS_IsArray(arr)) {
        u32 n = 0; JSValue len = JS_GetPropertyStr(ctx, arr, "length"); JS_ToUint32(ctx, &n, len); JS_FreeValue(ctx, len);
        for (u32 i = 0; i < n && i < 32; ++i) {
            JSValue pair = JS_GetPropertyUint32(ctx, arr, i);
            JSValue k = JS_GetPropertyUint32(ctx, pair, 0), v = JS_GetPropertyUint32(ctx, pair, 1);
            const char* ks = JS_ToCString(ctx, k); const char* vs = JS_ToCString(ctx, v);
            if (ks && vs && *ks && !bad(ks)) { putClean(ks); bufPut(&b, ": ", 2); putClean(vs); bufPut(&b, "\r\n", 2); }
            if (ks) JS_FreeCString(ctx, ks); if (vs) JS_FreeCString(ctx, vs);
            JS_FreeValue(ctx, k); JS_FreeValue(ctx, v); JS_FreeValue(ctx, pair);
        }
    }
    if (referer && (!strncmp(referer, "http://", 7) || !strncmp(referer, "https://", 8))) { bufPut(&b, "Referer: ", 9); putClean(referer); bufPut(&b, "\r\n", 2); }
    return b.p;
}

NATIVE(nHttp) {
    Doc* d = docOf(ctx);
    int id = 0; JS_ToInt32(ctx, &id, ARG(0));
    char* m = str(ctx, ARG(1)); char* u = str(ctx, ARG(2));
    char* body = JS_IsString(ARG(3)) ? str(ctx, ARG(3)) : nullptr;
    char* ct = JS_IsString(ARG(4)) ? str(ctx, ARG(4)) : nullptr;
    NetReq* r = static_cast<NetReq*>(heap::kmalloc(sizeof(NetReq)));
    if (!r || !m || !u) { if (r) heap::kfree(r); if (m) heap::kfree(m); if (u) heap::kfree(u); if (body) heap::kfree(body); if (ct) heap::kfree(ct); return JS_UNDEFINED; }
    memset(r, 0, sizeof(NetReq));
    r->doc = d; r->id = id;
    for (char* c = m; *c; ++c) if ((*c | 32) < 'a' || (*c | 32) > 'z') { *c = 0; break; }     // перевод строки в методе дописал бы заголовки
    scopy(r->method, *m ? m : "GET", sizeof(r->method));
    for (char* c = ct; c && *c; ++c) if ((u8)*c < 32) *c = ' ';
    net::http::Url page;
    r->noLocal = !net::http::parseUrl(d->page->url, page) || (strncmp(page.host, "127.", 4) && strcmp(page.host, "localhost"));
    char abs[2048]; resolveRef(d->page->base, u, abs, sizeof(abs));
    r->url = static_cast<char*>(heap::kmalloc(strlen(abs) + 1));
    if (r->url) memcpy(r->url, abs, strlen(abs) + 1);
    r->body = body;
    r->hdrs = headerLines(ctx, ARG(5), d->page->url);
    scopy(r->ctype, ct ? ct : "", sizeof(r->ctype));
    heap::kfree(m); heap::kfree(u); if (ct) heap::kfree(ct);
    Guard g(g_netLk);
    r->next = g_net; g_net = r;
    if (g_netTid < 0) { g_netTid = sched::create(netWorker, 256 * 1024); if (g_netTid >= 0) sched::setName(g_netTid, "JS сеть"); }
    return JS_UNDEFINED;
}

// Тип ответа без текста внутри: звук, картинки, шрифты, архивы.
bool isBinaryType(const char* t) {
    auto pre = [&](const char* p) { return !strncmp(t, p, strlen(p)); };
    return pre("audio/") || pre("video/") || pre("image/") || pre("font/") ||
           pre("application/octet-stream") || pre("application/zip") || pre("application/wasm") ||
           pre("application/pdf") || pre("application/ogg");
}

// Байты UTF-8 из ArrayBuffer строкой (Response.text() у двоичного ответа, TextDecoder).
NATIVE(nUtf8) {
    size_t n = 0;
    u8* p = JS_GetArrayBuffer(ctx, &n, ARG(0));
    if (!p) { JS_FreeValue(ctx, JS_GetException(ctx)); return JS_NewString(ctx, ""); }
    return JS_NewStringLen(ctx, reinterpret_cast<const char*>(p), n);
}

// ---- localStorage и cookie ----

void storePath(Doc* d, char* out, int cap) {
    scopy(out, shell::userHome(), cap);
    scat(out, "/.ывак/browser/storage/", cap);
    scat(out, d->host[0] ? d->host : "local", cap);
    scat(out, ".json", cap);
}
NATIVE(nStoreLoad) {
    Doc* d = docOf(ctx);
    char p[512]; storePath(d, p, sizeof(p));
    fs::Node* f = fs::resolve(p, nullptr);
    if (!f || f->isDir || !f->data) return JS_NewString(ctx, "{}");
    return JS_NewStringLen(ctx, f->data, (size_t)f->size);
}
NATIVE(nStoreSave) {
    Doc* d = docOf(ctx);
    int len; char* s = str(ctx, ARG(0), &len);
    if (!s) return JS_UNDEFINED;
    char p[512]; storePath(d, p, sizeof(p));
    char dir[512]; scopy(dir, p, sizeof(dir)); { int l = (int)strlen(dir); while (l > 0 && dir[l - 1] != '/') --l; dir[l] = 0; }
    fs::mkdirs(dir);
    fs::writePath(p, s, (u64)len);
    heap::kfree(s);
    return JS_UNDEFINED;
}
NATIVE(nCookie) {
    Doc* d = docOf(ctx);
    char out[2048]; net::http::cookieString(d->host, out, sizeof(out), !strncmp(d->page->url, "https:", 6));
    return JS_NewString(ctx, out);
}
NATIVE(nSetCookie) {
    Doc* d = docOf(ctx);
    char* s = str(ctx, ARG(0));
    if (s) { net::http::cookieSet(d->host, s, !strncmp(d->page->url, "https:", 6)); heap::kfree(s); }
    return JS_UNDEFINED;
}
NATIVE(nWrite) {
    Doc* d = docOf(ctx);
    int len; char* s = str(ctx, ARG(0), &len);
    if (!s) return JS_UNDEFINED;
    Node* body = parseFragment(d->page->arena, s, (u64)len);
    heap::kfree(s);
    Node* at = d->curScript && d->curScript->parent ? d->curScript : nullptr;
    Node* parent = at ? at->parent : findFirst(d->page->root, T_BODY);
    if (body && parent) {
        Node* ref = at ? at->next : nullptr;
        while (body->first) { Node* k = body->first; insertBefore(parent, k, ref); }
        d->dirty = d->stale = true;
    }
    return JS_UNDEFINED;
}

const JSCFunctionListEntry API[] = {
    JS_CFUNC_DEF("type", 1, nType), JS_CFUNC_DEF("tag", 1, nTag),
    JS_CFUNC_DEF("parent", 1, nParent), JS_CFUNC_DEF("first", 1, nFirst), JS_CFUNC_DEF("last", 1, nLast),
    JS_CFUNC_DEF("next", 1, nNext), JS_CFUNC_DEF("prev", 1, nPrev), JS_CFUNC_DEF("children", 2, nChildren),
    JS_CFUNC_DEF("data", 1, nData), JS_CFUNC_DEF("setData", 2, nSetData),
    JS_CFUNC_DEF("getAttr", 2, nGetAttr), JS_CFUNC_DEF("setAttr", 3, nSetAttr), JS_CFUNC_DEF("removeAttr", 2, nRemoveAttr),
    JS_CFUNC_DEF("attrNames", 1, nAttrNames),
    JS_CFUNC_DEF("create", 1, nCreate), JS_CFUNC_DEF("createText", 1, nCreateText), JS_CFUNC_DEF("createFragment", 0, nCreateFragment),
    JS_CFUNC_DEF("insert", 3, nInsert), JS_CFUNC_DEF("remove", 1, nRemove), JS_CFUNC_DEF("clone", 2, nClone),
    JS_CFUNC_DEF("html", 2, nHtml), JS_CFUNC_DEF("parse", 1, nParse), JS_CFUNC_DEF("text", 1, nText),
    JS_CFUNC_DEF("query", 3, nQuery), JS_CFUNC_DEF("matches", 2, nMatches), JS_CFUNC_DEF("byId", 1, nById),
    JS_CFUNC_DEF("root", 0, nRoot),
    JS_CFUNC_DEF("value", 1, nValue), JS_CFUNC_DEF("setValue", 2, nSetValue),
    JS_CFUNC_DEF("checked", 1, nChecked), JS_CFUNC_DEF("setChecked", 2, nSetChecked),
    JS_CFUNC_DEF("selIndex", 1, nSelIndex), JS_CFUNC_DEF("setSelIndex", 2, nSetSelIndex),
    JS_CFUNC_DEF("rect", 1, nRect), JS_CFUNC_DEF("cs", 1, nCs), JS_CFUNC_DEF("viewport", 0, nViewport),
    JS_CFUNC_DEF("title", 0, nTitle), JS_CFUNC_DEF("setTitle", 1, nSetTitle),
    JS_CFUNC_DEF("url", 0, nUrl), JS_CFUNC_DEF("ua", 0, nUa), JS_CFUNC_DEF("resolve", 1, nResolve),
    JS_CFUNC_DEF("nav", 2, nNav), JS_CFUNC_DEF("open", 1, nOpen), JS_CFUNC_DEF("alert", 1, nAlert),
    JS_CFUNC_DEF("pushUrl", 1, nPushUrl), JS_CFUNC_DEF("submit", 1, nSubmit), JS_CFUNC_DEF("focus", 1, nFocus),
    JS_CFUNC_DEF("scrollTo", 1, nScrollTo),
    JS_CFUNC_DEF("timer", 2, nTimer), JS_CFUNC_DEF("clearTimer", 1, nClearTimer),
    JS_CFUNC_DEF("log", 2, nLog), JS_CFUNC_DEF("now", 0, nNow),
    JS_CFUNC_DEF("http", 6, nHttp), JS_CFUNC_DEF("utf8", 1, nUtf8),
    JS_CFUNC_DEF("storeLoad", 0, nStoreLoad), JS_CFUNC_DEF("storeSave", 1, nStoreSave),
    JS_CFUNC_DEF("cookie", 0, nCookie), JS_CFUNC_DEF("setCookie", 1, nSetCookie),
    JS_CFUNC_DEF("write", 1, nWrite),
};

const JSClassDef CLASS = { "HTMLElement", nullptr, nullptr, nullptr, nullptr };

Doc* docNew(Page* p, int vw) {
    Doc* d = static_cast<Doc*>(heap::kmalloc(sizeof(Doc)));
    if (!d) return nullptr;
    new (d) Doc();
    d->page = p;
    d->vw = vw;
    {
        const char* u = p->url;
        if (!strncmp(u, "https://", 8)) u += 8; else if (!strncmp(u, "http://", 7)) u += 7;
        int k = 0; while (u[k] && u[k] != '/' && u[k] != ':' && u[k] != '?' && k < 255) { d->host[k] = u[k]; ++k; } d->host[k] = 0;
    }
    d->rt = JS_NewRuntime();
    if (!d->rt) { heap::kfree(d); return nullptr; }
    JS_SetMemoryLimit(d->rt, 192ull << 20);
    JS_SetMaxStackSize(d->rt, 200 * 1024);
    JS_SetInterruptHandler(d->rt, interrupt, d);
    if (!g_cls) JS_NewClassID(d->rt, &g_cls);
    JS_NewClass(d->rt, g_cls, &CLASS);
    d->ctx = JS_NewContext(d->rt);
    if (!d->ctx) { JS_FreeRuntime(d->rt); heap::kfree(d); return nullptr; }
    JS_SetContextOpaque(d->ctx, d);
    d->proto = JS_NewObject(d->ctx);
    JS_SetClassProto(d->ctx, g_cls, JS_DupValue(d->ctx, d->proto));
    d->api = JS_NewObject(d->ctx);
    JS_SetPropertyFunctionList(d->ctx, d->api, API, sizeof(API) / sizeof(API[0]));
    audio::addApi(d->ctx, d->api);
    JSValue g = JS_GetGlobalObject(d->ctx);
    JS_SetPropertyStr(d->ctx, g, "__y", JS_DupValue(d->ctx, d->api));
    JS_SetPropertyStr(d->ctx, g, "__proto_node", JS_DupValue(d->ctx, d->proto));
    JS_FreeValue(d->ctx, g);
    enter(d, 3000);
    JSValue r = JS_Eval(d->ctx, yvak_js_prelude, strlen(yvak_js_prelude), "prelude.js", JS_EVAL_TYPE_GLOBAL);
    if (JS_IsException(r)) logExc(d->ctx, "prelude");
    JS_FreeValue(d->ctx, r);
    d->deadline = 0;
    return d;
}

void docFree(Doc* d) {
    if (!d) return;
    {
        Guard g(g_netLk);
        NetReq** pp = &g_net;
        while (*pp) {
            NetReq* r = *pp;
            if (r->doc != d) { pp = &r->next; continue; }
            if (r->state == 1) { r->orphan = true; r->doc = nullptr; pp = &r->next; continue; }
            *pp = r->next;
            if (r->data) heap::kfree(r->data);
            if (r->url) heap::kfree(r->url);
            if (r->body) heap::kfree(r->body);
            if (r->hdrs) heap::kfree(r->hdrs);
            heap::kfree(r);
        }
    }
    audio::freeOwner(d);   // звук страницы замолкает вместе с ней
    JS_UpdateStackTop(d->rt);
    for (int i = 0; i < d->nwrapped; ++i) {
        Node* n = d->wrapped[i];
        if (n->js) { JS_FreeValue(d->ctx, JS_MKPTR(JS_TAG_OBJECT, n->js)); n->js = nullptr; }
    }
    if (d->wrapped) heap::kfree(d->wrapped);
    JS_FreeValue(d->ctx, d->api);
    JS_FreeValue(d->ctx, d->proto);
    JS_FreeContext(d->ctx);
    JS_FreeRuntime(d->rt);
    d->~Doc();
    heap::kfree(d);
}

Doc* docOfPage(Page* p) { return p ? static_cast<Doc*>(p->script) : nullptr; }

JSValue eventInit(Doc* d, const char* type) {
    JSValue o = JS_NewObject(d->ctx);
    JS_SetPropertyStr(d->ctx, o, "type", JS_NewString(d->ctx, type));
    return o;
}

bool dispatch(Doc* d, Node* target, JSValue init) {
    JSValue args[2] = { W(d, target), init };
    JSValue r = callApi(d, "dispatch", 2, args);
    bool prevented = JS_ToBool(d->ctx, r);
    JS_FreeValue(d->ctx, r);
    JS_FreeValue(d->ctx, args[0]);
    JS_FreeValue(d->ctx, args[1]);
    runJobs(d);
    return prevented;
}

// tinymce.js, tinymce.min.js, tinymce.min.js?v=4 - но не плагины к нему.
bool isTinymce(const char* src) {
    const char* b = src; for (const char* c = src; *c && *c != '?' && *c != '#'; ++c) if (*c == '/') b = c + 1;
    auto low = [](char c) { return (char)(c >= 'A' && c <= 'Z' ? c + 32 : c); };
    const char* w = "tinymce"; int i = 0;
    for (; w[i]; ++i) if (low(b[i]) != w[i]) return false;
    b += i;
    if (!strncmp(b, ".min", 4)) b += 4;
    return !strncmp(b, ".js", 3) && (b[3] == 0 || b[3] == '?' || b[3] == '#');
}

} // namespace

void runScripts(Page* p, Node** scripts, int n, int viewportW, bool (*fetchText)(void*, const char*, char**, u64*), void* fctx) {
    if (!n) return;
    Doc* d = docNew(p, viewportW);
    if (!d) return;
    p->script = d;
    u64 t0 = nowMs();
    for (int i = 0; i < n; ++i) {
        Node* s = scripts[i];
        const char* type = s->attr("type");
        if (type && *type && strcmp(type, "text/javascript") && strcmp(type, "application/javascript") && strcmp(type, "module")) continue;
        if (nowMs() - t0 > 15000) { klog::f("js: слишком долго, остальные скрипты пропущены\n"); break; }
        const char* src = s->attr("src");
        char* code = nullptr; u64 len = 0;
        char name[256];
        if (src && *src && isTinymce(src)) {
            // Свой TinyMCE: настоящему нужны iframe и designMode.
            enter(d, 3000);
            JSValue r = JS_Eval(d->ctx, yvak_js_tinymce, strlen(yvak_js_tinymce), "tinymce.js", JS_EVAL_TYPE_GLOBAL);
            if (JS_IsException(r)) logExc(d->ctx, "tinymce.js");
            JS_FreeValue(d->ctx, r);
            d->deadline = 0;
            continue;
        }
        if (src && *src) {
            char abs[2048]; resolveRef(p->base, src, abs, sizeof(abs));
            scopy(name, abs, sizeof(name));
            if (!fetchText(fctx, abs, &code, &len)) { klog::f("js: не загрузился %s\n", abs); continue; }
        } else {
            Buf b;
            for (Node* k = s->first; k; k = k->next) if (k->tag == T_TEXT) bufPut(&b, k->text, k->textLen);
            code = b.p; len = b.n;
            scopy(name, "inline", sizeof(name));
        }
        if (!code) continue;
        d->curScript = s;
        enter(d, 5000);
        JSValue r = JS_Eval(d->ctx, code, (size_t)len, name, JS_EVAL_TYPE_GLOBAL);
        if (JS_IsException(r)) logExc(d->ctx, name);
        JS_FreeValue(d->ctx, r);
        runJobs(d);
        d->deadline = 0;
        heap::kfree(code);
    }
    d->curScript = nullptr;
    enter(d, 3000);
    JSValue r = callApi(d, "loaded", 0, nullptr);
    JS_FreeValue(d->ctx, r);
    runJobs(d);
    d->deadline = 0;
    klog::f("js: %s - %d скриптов, %u мс\n", p->url, n, (unsigned)(nowMs() - t0));
}

void pageFree(Page* p) {
    Doc* d = docOfPage(p);
    if (d) { p->script = nullptr; docFree(d); }
}

bool active(Page* p) { return docOfPage(p) != nullptr; }

void tick(Page* p, TickResult& out) {
    Doc* d = docOfPage(p);
    if (!d) return;
    enter(d, 2000);
    u64 now = nowMs();
    for (int guard = 0; guard < 64; ++guard) {
        int best = -1;
        for (int i = 0; i < d->ntimers; ++i) if (d->timers[i].due <= now && (best < 0 || d->timers[i].due < d->timers[best].due)) best = i;
        if (best < 0) break;
        int id = d->timers[best].id;
        d->timers[best] = d->timers[--d->ntimers];
        JSValue a = JS_NewInt32(d->ctx, id);
        JSValue r = callApi(d, "fireTimer", 1, &a);
        JS_FreeValue(d->ctx, r);
        runJobs(d);
        if (nowMs() > d->deadline) break;
    }
    for (;;) {
        NetReq* done = nullptr;
        {
            Guard g(g_netLk);
            NetReq** pp = &g_net;
            while (*pp) { if ((*pp)->doc == d && (*pp)->state == 2) { done = *pp; *pp = done->next; break; } pp = &(*pp)->next; }
        }
        if (!done) break;
        // Байты ответа отдаём как есть (ArrayBuffer): mp3 и картинки строкой UTF-8 портились,
        // и arrayBuffer() собирал из неё уже не тот файл. Строкой - только текст.
        bool bin = isBinaryType(done->type);
        const char* body = done->data && !bin ? reinterpret_cast<const char*>(done->data) : "";
        JSValue a[6] = {
            JS_NewInt32(d->ctx, done->id), JS_NewInt32(d->ctx, done->status), JS_NewString(d->ctx, done->finalUrl),
            JS_NewString(d->ctx, done->type), JS_NewStringLen(d->ctx, body, bin ? 0 : (size_t)done->len),
            JS_NewArrayBufferCopy(d->ctx, done->data ? done->data : reinterpret_cast<const u8*>(""), (size_t)done->len),
        };
        JSValue r = callApi(d, "httpDone", 6, a);
        JS_FreeValue(d->ctx, r);
        for (JSValue& v : a) JS_FreeValue(d->ctx, v);
        runJobs(d);
        if (done->data) heap::kfree(done->data);
        if (done->url) heap::kfree(done->url);
        if (done->body) heap::kfree(done->body);
        if (done->hdrs) heap::kfree(done->hdrs);
        heap::kfree(done);
    }
    runJobs(d);
    d->deadline = 0;
    out.changed = d->dirty; d->dirty = false;
    out.titleChanged = d->titleChanged; d->titleChanged = false;
    scopy(out.nav, d->nav, sizeof(out.nav)); d->nav[0] = 0; out.navReplace = d->navReplace;
    scopy(out.open, d->open, sizeof(out.open)); d->open[0] = 0;
    scopy(out.alert, d->alert, sizeof(out.alert)); d->alert[0] = 0;
    scopy(out.pushUrl, d->pushUrl, sizeof(out.pushUrl)); d->pushUrl[0] = 0;
    out.submit = d->submit; d->submit = nullptr;
    out.focus = d->focus; d->focus = nullptr;
    out.scrollTo = d->scrollTo; d->scrollTo = -1;
}

bool click(Page* p, Node* target, int x, int y, int button, int mods) {
    Doc* d = docOfPage(p);
    if (!d || !target) return false;
    enter(d, 2000);
    JSValue o = eventInit(d, "click");
    JS_SetPropertyStr(d->ctx, o, "clientX", JS_NewInt32(d->ctx, x));
    JS_SetPropertyStr(d->ctx, o, "clientY", JS_NewInt32(d->ctx, y));
    JS_SetPropertyStr(d->ctx, o, "button", JS_NewInt32(d->ctx, button == 2 ? 2 : button == 4 ? 1 : 0));
    JS_SetPropertyStr(d->ctx, o, "ctrlKey", JS_NewBool(d->ctx, (mods & 2) != 0));
    JS_SetPropertyStr(d->ctx, o, "shiftKey", JS_NewBool(d->ctx, (mods & 1) != 0));
    bool r = dispatch(d, target, o);
    d->deadline = 0;
    return r;
}

bool fire(Page* p, Node* target, const char* type) {
    Doc* d = docOfPage(p);
    if (!d || !target) return false;
    enter(d, 2000);
    bool r = dispatch(d, target, eventInit(d, type));
    d->deadline = 0;
    return r;
}

void runUrl(Page* p, const char* code) {
    Doc* d = docOfPage(p);
    if (!d || !code) return;
    int n = (int)strlen(code);
    char* src = static_cast<char*>(heap::kmalloc((u64)n + 1));
    if (!src) return;
    auto hv = [](char c) { return c >= '0' && c <= '9' ? c - '0' : (c | 32) >= 'a' && (c | 32) <= 'f' ? (c | 32) - 'a' + 10 : -1; };
    int k = 0;
    for (int i = 0; i < n; ++i) {
        if (code[i] == '%' && i + 2 < n && hv(code[i + 1]) >= 0 && hv(code[i + 2]) >= 0) { src[k++] = (char)(hv(code[i + 1]) * 16 + hv(code[i + 2])); i += 2; }
        else src[k++] = code[i];
    }
    src[k] = 0;
    enter(d, 2000);
    JSValue r = JS_Eval(d->ctx, src, (size_t)k, "javascript:", JS_EVAL_TYPE_GLOBAL);
    if (JS_IsException(r)) logExc(d->ctx, "javascript:");
    JS_FreeValue(d->ctx, r);
    runJobs(d);
    d->deadline = 0;
    heap::kfree(src);
}

bool key(Page* p, Node* target, const char* type, const char* k, int code, int mods) {
    Doc* d = docOfPage(p);
    if (!d) return false;
    enter(d, 2000);
    JSValue o = eventInit(d, type);
    JS_SetPropertyStr(d->ctx, o, "key", JS_NewString(d->ctx, k));
    JS_SetPropertyStr(d->ctx, o, "keyCode", JS_NewInt32(d->ctx, code));
    JS_SetPropertyStr(d->ctx, o, "ctrlKey", JS_NewBool(d->ctx, (mods & 2) != 0));
    JS_SetPropertyStr(d->ctx, o, "shiftKey", JS_NewBool(d->ctx, (mods & 1) != 0));
    JS_SetPropertyStr(d->ctx, o, "altKey", JS_NewBool(d->ctx, (mods & 4) != 0));
    bool r = dispatch(d, target ? target : p->root, o);
    d->deadline = 0;
    return r;
}

void setViewport(Page* p, int w, int h, int scrollY) {
    Doc* d = docOfPage(p);
    if (!d) return;
    d->vw = w; d->vh = h; d->scrollY = scrollY;
}

void geometryBegin() { ++g_geomGen; }

void geometryAdd(Node* n, int x, int y, int w, int h) { addGeometry(n, x, y, w, h); }

} // namespace yvak::js
