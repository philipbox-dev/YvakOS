// ЫвакОС - загрузка страниц: фоновый поток браузера, стили, картинки, формы.

#include "page.hpp"
#include "../js/dom.hpp"
#include "../net/http.hpp"
#include "../net/net.hpp"
#include "../fs/ramfs.hpp"
#include "../mem/heap.hpp"
#include "../sched/sched.hpp"
#include "../cpu/pit.hpp"
#include "../lib/string.h"
#include "../lib/klog.hpp"
#include "../lib/new.hpp"
#include "../ui/image.hpp"
#include "svg.hpp"
#include "challenge.hpp"

extern "C" const yvak::u8 yvak_browser_logo_start[], yvak_browser_logo_end[];
extern "C" const yvak::u8 yvak_home_shop_start[], yvak_home_shop_end[];
extern "C" const yvak::u8 yvak_home_aurora_start[], yvak_home_aurora_end[];
extern "C" const yvak::u8 yvak_home_zen_start[], yvak_home_zen_end[];
extern "C" const yvak::u8 yvak_home_plan_start[], yvak_home_plan_end[];

// Обои стола для главной Ындекса; в проверках на хосте стола нет, поэтому слабая ссылка.
namespace yvak::desk { __attribute__((weak)) char* homeWallpaper(yvak::u64& len); }

namespace yvak::web {
namespace {
namespace http = yvak::net::http;

void scopy(char* d, const char* s, int cap) { int i = 0; if (s) for (; s[i] && i < cap - 1; ++i) d[i] = s[i]; d[i] = 0; }
void scat(char* d, const char* s, int cap) { int n = (int)strlen(d); scopy(d + n, s, cap - n); }
char lower(char c) { return c >= 'A' && c <= 'Z' ? (char)(c + 32) : c; }
bool startsCi(const char* s, const char* p) { for (; *p; ++s, ++p) if (lower(*s) != lower(*p)) return false; return true; }
bool eqCi(const char* a, const char* b) { for (; *a && *b; ++a, ++b) if (lower(*a) != lower(*b)) return false; return *a == *b; }
bool hasCi(const char* s, const char* sub) {
    int l = (int)strlen(sub);
    for (; *s; ++s) { int i = 0; while (i < l && s[i] && lower(s[i]) == lower(sub[i])) ++i; if (i == l) return true; }
    return false;
}
u64 nowMs() { return pit::ticks() * 1000 / pit::hz(); }

Lock g_lk;
Loader* g_loaders[16];
int g_tid = -1;

void freePage(Page* p) {
    js::pageFree(p);
    for (int i = 0; i < p->nimg; ++i) {
        p->imgs[i].surf.release();
        p->imgs[i].scaled.release();
        p->imgs[i].bgScaled.release();
        if (p->imgs[i].ownUrl) heap::kfree(p->imgs[i].url);
    }
    if (p->imgs) heap::kfree(p->imgs);
    if (p->raw) heap::kfree(p->raw);
    p->arena.freeAll();
    p->~Page();
    heap::kfree(p);
}

void releaseLocked(Page* p) {
    if (!p) return;
    if (--p->refs <= 0) freePage(p);
}

Page* newPage() {
    void* m = heap::kmalloc(sizeof(Page));
    if (!m) return nullptr;
    return new (m) Page();
}

struct Job { Loader* l; u32 req; };

bool progressCb(void* ctx, u64 got, u64 total) {
    Job* j = static_cast<Job*>(ctx);
    j->l->got = got; j->l->total = total;
    return !j->l->dead && j->l->want == j->req;
}

bool cancelled(const Job& j) { return j.l->dead || j.l->want != j.req; }

int b64v(char c) {
    if (c >= 'A' && c <= 'Z') return c - 'A';
    if (c >= 'a' && c <= 'z') return c - 'a' + 26;
    if (c >= '0' && c <= '9') return c - '0' + 52;
    if (c == '+' || c == '-') return 62;
    if (c == '/' || c == '_') return 63;
    return -1;
}

u8* decodeDataUrl(const char* url, u64& len) {
    const char* comma = url; while (*comma && *comma != ',') ++comma;
    if (!*comma) return nullptr;
    bool b64 = false;
    for (const char* p = url; p < comma; ++p) if (startsCi(p, ";base64")) b64 = true;
    const char* d = comma + 1;
    u64 n = strlen(d);
    u8* out = static_cast<u8*>(heap::kmalloc(n + 1));
    if (!out) return nullptr;
    u64 k = 0;
    if (b64) {
        u32 acc = 0; int bits = 0;
        for (u64 i = 0; i < n; ++i) {
            int v = b64v(d[i]);
            if (v < 0) continue;
            acc = (acc << 6) | (u32)v; bits += 6;
            if (bits >= 8) { bits -= 8; out[k++] = (u8)(acc >> bits); }
        }
    } else {
        for (u64 i = 0; i < n; ++i) {
            if (d[i] == '%' && i + 2 < n) {
                auto hv = [](char c) { return c >= '0' && c <= '9' ? c - '0' : (lower(c) >= 'a' && lower(c) <= 'f' ? lower(c) - 'a' + 10 : -1); };
                int a = hv(d[i + 1]), b = hv(d[i + 2]);
                if (a >= 0 && b >= 0) { out[k++] = (u8)(a * 16 + b); i += 2; continue; }
            }
            out[k++] = (u8)d[i];
        }
    }
    len = k;
    return out;
}

u8* readLocal(const char* url, u64& len) {
    const char* path = url;
    if (startsCi(path, "file://")) path += 7;
    char dec[1024]; int k = 0;
    for (const char* p = path; *p && k < 1023; ++p) {
        if (*p == '%' && p[1] && p[2]) {
            auto hv = [](char c) { return c >= '0' && c <= '9' ? c - '0' : (lower(c) >= 'a' && lower(c) <= 'f' ? lower(c) - 'a' + 10 : -1); };
            int a = hv(p[1]), b = hv(p[2]);
            if (a >= 0 && b >= 0) { dec[k++] = (char)(a * 16 + b); p += 2; continue; }
        }
        if (*p == '?' || *p == '#') break;
        dec[k++] = *p;
    }
    dec[k] = 0;
    fs::Node* n = fs::resolve(dec, nullptr);
    if (!n || n->isDir) return nullptr;
    if (!fs::load(n)) return nullptr;
    u8* out = static_cast<u8*>(heap::kmalloc(n->size + 1));
    if (!out) return nullptr;
    i64 got = fs::readAt(n, 0, out, n->size);
    if (got < 0) { heap::kfree(out); return nullptr; }
    len = (u64)got;
    out[len] = 0;
    return out;
}

struct Fetched {
    u8* body = nullptr;
    u64 len = 0;
    int status = 0;
    char type[128] = {};
    char charset[32] = {};
    char url[2048] = {};
    char error[160] = {};
};

bool fetch(const char* url, Fetched& f, Job* job, const char* accept, const char* post, u64 maxBody) {
    scopy(f.url, url, sizeof(f.url));
    if (startsCi(url, "data:")) {
        f.body = decodeDataUrl(url, f.len);
        const char* p = url + 5; int k = 0;
        while (*p && *p != ';' && *p != ',' && k < 127) f.type[k++] = *p++;
        f.type[k] = 0;
        f.status = f.body ? 200 : 0;
        return f.body != nullptr;
    }
    // Картинки самого браузера лежат в ядре: главная страница не должна ждать диск и сеть.
    struct Builtin { const char* url; const u8 *from, *to; const char* type; };
    static const Builtin BUILTIN[] = {
        { "yvak:browser-logo", yvak_browser_logo_start, yvak_browser_logo_end, "image/png" },
        { "yvak:home-shop", yvak_home_shop_start, yvak_home_shop_end, "image/jpeg" },
        { "yvak:home-aurora", yvak_home_aurora_start, yvak_home_aurora_end, "image/jpeg" },
        { "yvak:home-zen", yvak_home_zen_start, yvak_home_zen_end, "image/jpeg" },
        { "yvak:home-plan", yvak_home_plan_start, yvak_home_plan_end, "image/jpeg" },
    };
    for (const Builtin& b : BUILTIN) {
        if (!startsCi(url, b.url)) continue;
        u64 size = (u64)(b.to - b.from);
        f.body = (u8*)heap::kmalloc(size);
        if (!f.body) return false;
        memcpy(f.body, b.from, size);
        f.len = size;
        scopy(f.type, b.type, sizeof(f.type));
        f.status = 200;
        return true;
    }
    if (startsCi(url, "yvak:home-wall")) {
        f.body = desk::homeWallpaper ? (u8*)desk::homeWallpaper(f.len) : nullptr;
        scopy(f.type, "image/bmp", sizeof(f.type));
        f.status = f.body ? 200 : 0;
        return f.body != nullptr;
    }
    if (startsCi(url, "file:") || url[0] == '/') {
        f.body = readLocal(url, f.len);
        if (!f.body) { scopy(f.error, "файл не найден", sizeof(f.error)); return false; }
        f.status = 200;
        const char* e = url + strlen(url);
        while (e > url && e[-1] != '.' && e[-1] != '/') --e;
        if (eqCi(e, "html") || eqCi(e, "htm") || eqCi(e, "xhtml")) scopy(f.type, "text/html", sizeof(f.type));
        else if (eqCi(e, "css")) scopy(f.type, "text/css", sizeof(f.type));
        else if (eqCi(e, "png") || eqCi(e, "jpg") || eqCi(e, "jpeg") || eqCi(e, "gif") || eqCi(e, "qoi")) scopy(f.type, "image/x", sizeof(f.type));
        else scopy(f.type, "text/plain", sizeof(f.type));
        return true;
    }
    http::Response r;
    http::Options o;
    o.accept = accept;
    o.maxBody = maxBody;
    if (post) { o.method = "POST"; o.postData = post; }
    if (job) { o.progress = progressCb; o.ctx = job; }
    bool ok = http::get(url, r, o);
    f.status = r.status;
    scopy(f.type, r.contentType, sizeof(f.type));
    scopy(f.charset, r.charset, sizeof(f.charset));
    if (r.finalUrl[0]) scopy(f.url, r.finalUrl, sizeof(f.url));
    scopy(f.error, r.error, sizeof(f.error));
    if (!ok && !r.body) { http::free(r); return false; }
    f.body = r.body; f.len = r.len;
    r.body = nullptr;
    http::free(r);
    return true;
}

struct SheetRef { bool external; const char* text; u64 len; char* url; };

constexpr int IMG_EXTRA = 512;      // мест под картинки, которые появятся после разбора
constexpr int MAX_SHEETS = 32;      // внешних таблиц на страницу, вместе с @import
constexpr int MAX_IMPORT_DEPTH = 3;

const char* skipCssSpace(const char* p, const char* e) {
    for (;;) {
        while (p < e && (*p == ' ' || *p == '\n' || *p == '\r' || *p == '\t')) ++p;
        if (p + 1 < e && p[0] == '/' && p[1] == '*') {
            p += 2; while (p + 1 < e && !(p[0] == '*' && p[1] == '/')) ++p;
            p = p + 1 < e ? p + 2 : e;
            continue;
        }
        return p;
    }
}

void addSheetText(Job& j, StyleSet* set, Page* p, const char* base, const char* text, u64 len, int depth, int& ext);

// @import стоят в начале таблицы (после @charset): грузим их раньше её самой,
// как требует каскад. Импорт только для печати пропускаем.
void loadImports(Job& j, StyleSet* set, Page* p, const char* base, const char* text, u64 len, int depth, int& ext) {
    const char* c = text; const char* e = text + len;
    for (;;) {
        c = skipCssSpace(c, e);
        if (e - c > 8 && startsCi(c, "@charset")) { while (c < e && *c != ';') ++c; if (c < e) ++c; continue; }
        if (e - c < 8 || !startsCi(c, "@import")) return;
        c += 7;
        c = skipCssSpace(c, e);
        char ref[1024]; int k = 0;
        bool fn = e - c > 4 && startsCi(c, "url(");
        if (fn) { c += 4; c = skipCssSpace(c, e); }
        char q = (c < e && (*c == '"' || *c == '\'')) ? *c++ : 0;
        while (c < e && k < 1023 && (q ? *c != q : (*c != ')' && *c != ' ' && *c != ';'))) ref[k++] = *c++;
        ref[k] = 0;
        if (q && c < e) ++c;
        if (fn) { while (c < e && *c != ')') ++c; if (c < e) ++c; }
        const char* media = c;
        while (c < e && *c != ';') ++c;
        bool printOnly = false;
        { char m[128]; int n = 0; for (const char* x = media; x < c && n < 127; ++x) m[n++] = *x; m[n] = 0; printOnly = hasCi(m, "print") && !hasCi(m, "screen") && !hasCi(m, "all"); }
        if (c < e) ++c;
        if (!k || printOnly || depth >= MAX_IMPORT_DEPTH || ext >= MAX_SHEETS || cancelled(j)) continue;
        char abs[2048]; resolveRef(base, ref, abs, sizeof(abs));
        ++ext;
        Fetched f;
        if (fetch(abs, f, &j, "text/css,*/*;q=0.1", nullptr, 3ull << 20) && f.body && f.status < 400) {
            addSheetText(j, set, p, f.url[0] ? f.url : abs, reinterpret_cast<const char*>(f.body), f.len, depth + 1, ext);
            p->bytes += f.len;
            ++p->sheets;
        } else klog::f("браузер: @import не загрузился: %s (%s)\n", abs, f.error);
        if (f.body) heap::kfree(f.body);
    }
}

void addSheetText(Job& j, StyleSet* set, Page* p, const char* base, const char* text, u64 len, int depth, int& ext) {
    loadImports(j, set, p, base, text, len, depth, ext);
    cssAdd(set, text, len);
}

struct Build {
    Page* page;
    Job* job;
    SheetRef sheets[48];
    int nsheets = 0;
    char* imgUrls[300];
    int nimg = 0;
    Node* scripts[256];
    int nscripts = 0;
    Node* svgs[128];
    int nsvg = 0;
};

void addSheetUrl(Build& b, const char* href) {
    if (b.nsheets >= 48) return;
    char abs[2048];
    resolveRef(b.page->base, href, abs, sizeof(abs));
    SheetRef& s = b.sheets[b.nsheets++];
    s.external = true; s.text = nullptr; s.len = 0;
    s.url = b.page->arena.dup(abs);
}

int imageIndex(Build& b, const char* src) {
    char abs[2048];
    resolveRef(b.page->base, src, abs, sizeof(abs));
    if (startsCi(abs, "javascript:") || startsCi(abs, "about:")) return -1;
    for (int i = 0; i < b.nimg; ++i) if (!strcmp(b.imgUrls[i], abs)) return i;
    if (b.nimg >= 300) return -1;
    b.imgUrls[b.nimg] = b.page->arena.dup(abs);
    return b.nimg++;
}

const char* srcsetFirst(Arena& a, const char* ss) {
    while (*ss == ' ' || *ss == '\n') ++ss;
    const char* e = ss; while (*e && *e != ' ' && *e != ',') ++e;
    if (e == ss) return nullptr;
    return a.dup(ss, (int)(e - ss));
}

void walk(Build& b, Node* n, int depth) {
    if (depth > 300) return;
    for (Node* k = n->first; k; k = k->next) {
        if (!k->isElement()) continue;
        switch (k->tag) {
            case T_BASE:
                if (const char* h = k->attr("href")) { char abs[2048]; resolveRef(b.page->url, h, abs, sizeof(abs)); scopy(b.page->base, abs, sizeof(b.page->base)); }
                break;
            case T_TITLE:
                if (!b.page->title[0]) collectText(k, b.page->title, sizeof(b.page->title));
                break;
            case T_META: {
                const char* he = k->attr("http-equiv");
                if (he && eqCi(he, "refresh")) {
                    const char* ct = k->attr("content");
                    if (ct) {
                        int sec = 0; while (*ct >= '0' && *ct <= '9') sec = sec * 10 + (*ct++ - '0');
                        while (*ct == ';' || *ct == ',' || *ct == ' ') ++ct;
                        if (startsCi(ct, "url=")) ct += 4;
                        if (*ct == '\'' || *ct == '"') ++ct;
                        char u[1024]; scopy(u, ct, sizeof(u));
                        int l = (int)strlen(u); while (l && (u[l - 1] == '\'' || u[l - 1] == '"' || u[l - 1] == ' ')) u[--l] = 0;
                        if (u[0]) { resolveRef(b.page->base, u, b.page->refresh, sizeof(b.page->refresh)); b.page->refreshSec = sec; }
                    }
                }
                break;
            }
            case T_LINK: {
                const char* rel = k->attr("rel");
                const char* href = k->attr("href");
                const char* media = k->attr("media");
                if (rel && href && hasCi(rel, "stylesheet") && !hasCi(rel, "alternate") && !(media && (hasCi(media, "print") && !hasCi(media, "screen"))))
                    addSheetUrl(b, href);
                break;
            }
            case T_STYLE: {
                const char* media = k->attr("media");
                if (media && hasCi(media, "print") && !hasCi(media, "screen")) break;
                if (k->first && k->first->tag == T_TEXT && b.nsheets < 48) {
                    SheetRef& s = b.sheets[b.nsheets++];
                    s.external = false; s.text = k->first->text; s.len = (u64)k->first->textLen; s.url = nullptr;
                }
                break;
            }
            case T_IMG: {
                const char* src = k->attr("src");

                const char* lazy = k->attr("data-src");
                if (!lazy) lazy = k->attr("data-lazy-src");
                if (!lazy) lazy = k->attr("data-original");
                if (lazy && (!src || startsCi(src, "data:") || !*src)) src = lazy;
                if ((!src || !*src) && k->attr("srcset")) src = srcsetFirst(b.page->arena, k->attr("srcset"));
                if ((!src || !*src) && k->attr("data-srcset")) src = srcsetFirst(b.page->arena, k->attr("data-srcset"));
                if (src && *src) k->imgIndex = imageIndex(b, src);
                break;
            }
            case T_INPUT: {
                const char* t = inputType(k);
                if (!strcmp(t, "image")) { if (const char* src = k->attr("src")) k->imgIndex = imageIndex(b, src); }
                ensureValue(b.page, k);
                break;
            }
            case T_TEXTAREA: case T_SELECT:
                ensureValue(b.page, k);
                break;
            case T_SCRIPT:
                if (b.nscripts < 256) b.scripts[b.nscripts++] = k;
                break;
            default: break;
        }
        if (k->tag != T_TEXTAREA && k->tag != T_SELECT) walk(b, k, depth + 1);
    }
}

void collectSvgs(Build& b, Node* n, int depth) {
    if (depth > 300) return;
    for (Node* k = n->first; k; k = k->next) {
        if (!k->isElement()) continue;
        if (k->tag == T_SVG) {
            if (k->imgIndex < 0 && b.nsvg < 128 && b.nimg < 300 && k->style && k->style->display != D_NONE) {
                b.imgUrls[b.nimg] = b.page->arena.dup("svg:");
                k->imgIndex = b.nimg++;
                b.svgs[b.nsvg++] = k;
            }
            continue;
        }
        collectSvgs(b, k, depth + 1);
    }
}

void renderSvgNode(Page* p, Node* n) {
    if (n->imgIndex < 0 || n->imgIndex >= p->nimg) return;
    PageImage& im = p->imgs[n->imgIndex];
    im.state = IMG_FAIL;
    u64 cap = 64;
    for (int i = 0; i < n->nattrs; ++i) cap += strlen(n->attrs[i].name) + (n->attrs[i].value ? strlen(n->attrs[i].value) : 0) + 8;
    Node* t = n->first;
    if (t && t->tag == T_TEXT) cap += (u64)t->textLen;
    char* src = static_cast<char*>(heap::kmalloc(cap));
    if (!src) return;
    u64 k = 0;
    auto put = [&](const char* s, u64 l) { if (k + l < cap) { memcpy(src + k, s, l); k += l; } };
    put("<svg", 4);
    for (int i = 0; i < n->nattrs; ++i) {
        const char* v = n->attrs[i].value ? n->attrs[i].value : "";
        put(" ", 1); put(n->attrs[i].name, strlen(n->attrs[i].name)); put("=\"", 2); put(v, strlen(v)); put("\"", 1);
    }
    put(">", 1);
    if (t && t->tag == T_TEXT) put(t->text, (u64)t->textLen);
    put("</svg>", 6);
    int w, h;
    if (svgSize(src, k, w, h)) {
        const Style* s = n->style;
        if (s->width > 0 && !s->widthPct) w = s->width;
        if (s->height > 0) h = s->height;
        if (w > 1024) w = 1024;
        if (h > 1024) h = 1024;
        int k2 = (w <= 64 && h <= 64) ? 2 : 1;
        if (svgRender(src, k, s->color, w * k2, h * k2, im.surf)) { im.w = w; im.h = h; im.state = IMG_OK; }
    }
    heap::kfree(src);
}

// После скриптов: картинки, которые они добавили.
void walkImages(Build& b, Node* n, int depth) {
    if (depth > 300) return;
    for (Node* k = n->first; k; k = k->next) {
        if (!k->isElement()) continue;
        if (k->tag == T_IMG && k->imgIndex < 0) {
            const char* src = k->attr("src");
            if ((!src || !*src || startsCi(src, "data:")) && k->attr("data-src")) src = k->attr("data-src");
            if ((!src || !*src) && k->attr("srcset")) src = srcsetFirst(b.page->arena, k->attr("srcset"));
            if (src && *src) k->imgIndex = imageIndex(b, src);
        }
        if (k->tag == T_INPUT || k->tag == T_TEXTAREA || k->tag == T_SELECT) ensureValue(b.page, k);
        walkImages(b, k, depth + 1);
    }
}

bool g_scripts = true;

bool scriptFetch(void* ctx, const char* url, char** out, u64* len) {
    Job* j = static_cast<Job*>(ctx);
    if (cancelled(*j)) return false;
    Fetched f;
    if (!fetch(url, f, j, "*/*", nullptr, 8ull << 20) || !f.body || f.status >= 400) { if (f.body) heap::kfree(f.body); return false; }
    *out = reinterpret_cast<char*>(f.body);
    *len = f.len;
    return true;
}

void escapeInto(char* out, int cap, const char* s, u64 n) {
    int k = (int)strlen(out);
    for (u64 i = 0; i < n && k < cap - 8; ++i) {
        char c = s[i];
        if (c == '<') { memcpy(out + k, "&lt;", 4); k += 4; }
        else if (c == '>') { memcpy(out + k, "&gt;", 4); k += 4; }
        else if (c == '&') { memcpy(out + k, "&amp;", 5); k += 5; }
        else if (c == '"') { memcpy(out + k, "&quot;", 6); k += 6; }
        else out[k++] = c;
    }
    out[k] = 0;
}

char* errorHtml(const char* url, const char* what, const char* detail) {
    char* h = static_cast<char*>(heap::kmalloc(8192));
    if (!h) return nullptr;
    h[0] = 0;
    scat(h, "<html><head><title>Не открылось</title></head><body style=\"font-family:sans-serif;background:#f6f4ef;color:#1b1f27;margin:0\">"
            "<div style=\"max-width:640px;margin:80px auto;padding:0 24px\"><h1 style=\"font-size:30px;margin-bottom:8px\">", 8192);
    escapeInto(h, 8192, what, strlen(what));
    scat(h, "</h1><p style=\"color:#5b6170;font-size:17px\">", 8192);
    escapeInto(h, 8192, detail, strlen(detail));
    scat(h, "</p><p style=\"color:#8a8f99;font-size:14px\">", 8192);
    escapeInto(h, 8192, url, strlen(url));
    scat(h, "</p><ul style=\"color:#5b6170;font-size:15px;line-height:1.6\"><li>Проверьте адрес на опечатки.</li>"
            "<li>Есть ли связь: значок сети справа внизу, команда <code>ip</code> в Терминале.</li>"
            "</ul></div></body></html>", 8192);
    return h;
}

// Вместо капчи, которую браузер не пройдёт: что случилось и тот же запрос в DuckDuckGo.
char* challengeHtml(const char* url, Challenge kind) {
    constexpr int CAP = 8192;
    char* h = static_cast<char*>(heap::kmalloc(CAP));
    if (!h) return nullptr;
    const bool google = kind == CH_GOOGLE_SORRY || kind == CH_GOOGLE_JS;
    const bool blocked = kind == CH_CLOUDFLARE_BLOCK;
    const char* what = kind == CH_CLOUDFLARE ? "Cloudflare просит подтвердить, что вы человек"
                     : blocked ? "Сайт закрыл доступ через Cloudflare"
                     : kind == CH_BOTWALL ? "Сайт просит подтвердить, что вы человек"
                     : kind == CH_GOOGLE_SORRY ? "Google просит подтвердить, что вы человек"
                     : "Поиск Google работает только с его проверочным скриптом";
    h[0] = 0;
    scat(h, "<html><head><title>Нужна проверка</title></head><body style=\"font-family:sans-serif;background:#f6f4ef;color:#1b1f27;margin:0\">"
            "<div style=\"max-width:660px;margin:80px auto;padding:0 24px\"><h1 style=\"font-size:28px;margin-bottom:8px\">", CAP);
    escapeInto(h, CAP, what, strlen(what));
    scat(h, "</h1><p style=\"color:#5b6170;font-size:17px;line-height:1.5\">", CAP);
    if (blocked) {
        scat(h, "Капчи здесь нет: защита сайта решила не пускать этот браузер или этот адрес. "
                "Обычно так режут незнакомые браузеры, VPN и целые страны, повтор не поможет.", CAP);
    } else {
        scat(h, google ? "Google показывает результаты только браузерам, которые выполнили его скрытую проверку (BotGuard и reCAPTCHA). "
                       : kind == CH_CLOUDFLARE ? "Сайт закрыт проверкой Cloudflare Turnstile. "
                       : "Сайт закрыт защитой от ботов (DataDome или PerimeterX). ", CAP);
        scat(h, "Это большой запутанный скрипт: он сверяет DOM, canvas, движения мыши и отпечаток TLS с настоящими Chrome и Firefox. "
                "Браузер ЫвакОС его не потянет, поэтому капча тут не загрузится.", CAP);
    }
    scat(h, "</p><p style=\"color:#8a8f99;font-size:14px\">", CAP);
    escapeInto(h, CAP, url, strlen(url));
    scat(h, "</p><p style=\"margin-top:28px\">", CAP);
    const char* btn = "display:inline-block;padding:10px 18px;border-radius:8px;text-decoration:none;margin:0 10px 10px 0;";
    char q[512], enc[1600];
    if (searchQuery(url, q, sizeof(q))) {
        urlEncode(q, enc, sizeof(enc), true);
        scat(h, "<a style=\"", CAP); scat(h, btn, CAP);
        scat(h, "background:#de5833;color:#fff\" href=\"https://html.duckduckgo.com/html/?q=", CAP);
        scat(h, enc, CAP); scat(h, "\">Найти &quot;", CAP);
        escapeInto(h, CAP, q, strlen(q));
        scat(h, "&quot; в DuckDuckGo</a>", CAP);
    } else {
        scat(h, "<a style=\"", CAP); scat(h, btn, CAP);
        scat(h, "background:#de5833;color:#fff\" href=\"https://html.duckduckgo.com/html/\">Открыть DuckDuckGo</a>", CAP);
    }
    if (!blocked) {
        scat(h, "<a style=\"", CAP); scat(h, btn, CAP);
        scat(h, "background:#e4e1da;color:#1b1f27\" href=\"", CAP);
        escapeInto(h, CAP, url, strlen(url));
        scat(h, "\">Попробовать ещё раз</a>", CAP);
    }
    scat(h, "</p><ul style=\"color:#5b6170;font-size:15px;line-height:1.6\">", CAP);
    scat(h, google ? "<li>Поиск по умолчанию меняется в настройках браузера: DuckDuckGo работает без капчи.</li>"
                   : "<li>Многие сайты открываются без проверки, защиту включает сам владелец сайта.</li>", CAP);
    scat(h, "<li>Через VPN и общие адреса проверку показывают чаще.</li></ul></div></body></html>", CAP);
    return h;
}

char* textHtml(const u8* body, u64 len, const char* url) {
    u64 cap = len * 6 + 512;
    if (cap > 24ull << 20) cap = 24ull << 20;
    char* h = static_cast<char*>(heap::kmalloc(cap));
    if (!h) return nullptr;
    h[0] = 0;
    scat(h, "<html><head><title>", (int)cap);
    const char* nm = url + strlen(url);
    while (nm > url && nm[-1] != '/') --nm;
    escapeInto(h, (int)cap, nm, strlen(nm));
    scat(h, "</title></head><body style=\"margin:16px\"><pre style=\"white-space:pre-wrap;font-size:14px\">", (int)cap);
    escapeInto(h, (int)cap, reinterpret_cast<const char*>(body), len);
    scat(h, "</pre></body></html>", (int)cap);
    return h;
}

bool looksHtml(const u8* b, u64 n) {
    for (u64 i = 0; i < n && i < 512; ++i) {
        if (b[i] == '<') {
            const char* s = reinterpret_cast<const char*>(b + i);
            return startsCi(s, "<!doctype") || startsCi(s, "<html") || startsCi(s, "<head") || startsCi(s, "<body") || startsCi(s, "<!--") || startsCi(s, "<meta") || startsCi(s, "<div") || startsCi(s, "<p") || startsCi(s, "<title") || startsCi(s, "<h1") || startsCi(s, "<table");
        }
        if (b[i] != ' ' && b[i] != '\n' && b[i] != '\r' && b[i] != '\t' && b[i] != 0xEF && b[i] != 0xBB && b[i] != 0xBF) return false;
    }
    return false;
}

void fileNameOf(const char* url, char* out, int cap) {
    const char* e = url; while (*e && *e != '?' && *e != '#') ++e;
    const char* s = e; while (s > url && s[-1] != '/') --s;
    int k = 0;
    for (const char* p = s; p < e && k < cap - 1; ++p) {
        char c = *p;
        if (c == '%' && p + 2 < e) {
            auto hv = [](char x) { return x >= '0' && x <= '9' ? x - '0' : (lower(x) >= 'a' && lower(x) <= 'f' ? lower(x) - 'a' + 10 : -1); };
            int a = hv(p[1]), b = hv(p[2]);
            if (a >= 0 && b >= 0) { c = (char)(a * 16 + b); p += 2; }
        }
        if (c == '/' || c == '\\' || c == ':' || (u8)c < 32) c = '_';
        out[k++] = c;
    }
    out[k] = 0;
    if (!k) scopy(out, "загрузка", cap);
}

// У картинок с CDN имя часто без расширения ("photo?w=400"): без него Файлы и
// просмотрщик не узнают картинку. Расширение берём по типу ответа или по первым байтам.
void addImageExtension(char* name, int cap, const char* type, const u8* d, u64 n) {
    const char* dot = nullptr;
    for (const char* p = name; *p; ++p) if (*p == '.') dot = p;
    if (dot && strlen(dot) >= 2 && strlen(dot) <= 5) return;
    const char* ext = nullptr;
    if (n >= 8 && d[0] == 0x89 && d[1] == 'P' && d[2] == 'N' && d[3] == 'G') ext = ".png";
    else if (n >= 3 && d[0] == 0xFF && d[1] == 0xD8 && d[2] == 0xFF) ext = ".jpg";
    else if (n >= 6 && d[0] == 'G' && d[1] == 'I' && d[2] == 'F') ext = ".gif";
    else if (n >= 12 && d[0] == 'R' && d[1] == 'I' && d[2] == 'F' && d[3] == 'F' && d[8] == 'W' && d[9] == 'E' && d[10] == 'B' && d[11] == 'P') ext = ".webp";
    else if (hasCi(type, "svg")) ext = ".svg";
    else if (hasCi(type, "bmp") || (n >= 2 && d[0] == 'B' && d[1] == 'M')) ext = ".bmp";
    if (ext) scat(name, ext, cap);
}

Page* buildPage(Job& j, const char* url, const char* html, u64 len, const char* charset, int viewportW) {
    Page* p = newPage();
    if (!p) return nullptr;
    u64 t0 = nowMs();
    scopy(p->url, url, sizeof(p->url));
    scopy(p->base, url, sizeof(p->base));
    j.l->phase = 3;
    char cs[32];
    scopy(cs, charset, sizeof(cs));
    if (!cs[0]) sniffCharset(html, len, cs, sizeof(cs));
    u64 ulen;
    const char* utf = toUtf8(p->arena, html, len, cs, ulen);
    p->root = parseHtml(p->arena, utf, ulen);
    if (!p->root) { freePage(p); return nullptr; }
    Build* b = static_cast<Build*>(heap::kmalloc(sizeof(Build)));
    if (!b) { freePage(p); return nullptr; }
    new (b) Build();
    b->page = p; b->job = &j;
    walk(*b, p->root, 0);

    j.l->phase = 2;
    StyleSet* set = cssNew(p->arena, viewportW);
    int ext = 0;
    for (int i = 0; i < b->nsheets && !cancelled(j); ++i) {
        SheetRef& s = b->sheets[i];
        if (!s.external) { addSheetText(j, set, p, p->base, s.text, s.len, 0, ext); ++p->sheets; continue; }
        if (++ext > MAX_SHEETS) continue;
        Fetched f;
        if (fetch(s.url, f, &j, "text/css,*/*;q=0.1", nullptr, 3ull << 20) && f.body && f.status < 400) {
            addSheetText(j, set, p, f.url[0] ? f.url : s.url, reinterpret_cast<const char*>(f.body), f.len, 0, ext);
            p->bytes += f.len;
            ++p->sheets;
        } else klog::f("браузер: стиль не загрузился: %s (%s)\n", s.url, f.error);
        if (f.body) heap::kfree(f.body);
    }
    j.l->phase = 3;
    p->styles = set;
    computeStyles(set, p->root);
    if (g_scripts && b->nscripts && !cancelled(j)) {
        j.l->phase = 4;
        js::runScripts(p, b->scripts, b->nscripts, viewportW, scriptFetch, &j);
        if (p->script) {
            computeStyles(set, p->root);
            walkImages(*b, p->root, 0);
            if (!p->title[0]) { Node* t = findFirst(p->root, T_TITLE); if (t) collectText(t, p->title, sizeof(p->title)); }
        }
    }
    collectSvgs(*b, p->root, 0);
    // С запасом: скрипты и фоны добавляют картинки уже после разбора (pageImage).
    {
        int cap = b->nimg + IMG_EXTRA;
        p->imgs = static_cast<PageImage*>(heap::kmalloc(sizeof(PageImage) * (u64)cap));
        if (p->imgs) {
            p->imgCap = cap;
            for (int i = 0; i < b->nimg; ++i) { new (&p->imgs[i]) PageImage(); p->imgs[i].url = b->imgUrls[i]; }
            p->nimg = b->nimg;
            for (int i = 0; i < b->nsvg; ++i) renderSvgNode(p, b->svgs[i]);
        }
    }
    heap::kfree(b);
    p->loadMs = nowMs() - t0;
    klog::f("браузер: %s - %u байт, стилей %d, правил %d, картинок %d, разбор %u мс\n",
            url, (unsigned)len, p->sheets, cssRuleCount(set), p->nimg, (unsigned)p->loadMs);
    return p;
}

void deliver(Loader* l, u32 req, Page* p) {
    Guard g(g_lk);
    if (l->want != req || l->dead) { if (p) releaseLocked(p); return; }
    if (l->result) releaseLocked(l->result);
    if (l->current) { l->current->abandoned = true; releaseLocked(l->current); l->current = nullptr; }
    if (p) {
        p->refs = 2;
        l->result = p;
        l->current = p;
    }
    l->done = req;
    l->phase = 0;
}

void loadPage(Loader* l, u32 req, char* url, char* post, char* data, u64 dataLen, int vw) {
    Job j{ l, req };
    l->got = 0; l->total = 0; l->phase = 1;
    if (data) {
        Page* p = buildPage(j, url, data, dataLen, "utf-8", vw);
        deliver(l, req, p);
        return;
    }
    Fetched f;
    bool ok = fetch(url, f, &j, "text/html,application/xhtml+xml,text/plain;q=0.9,image/*;q=0.8,*/*;q=0.5", post, 48ull << 20);
    if (cancelled(j)) { if (f.body) heap::kfree(f.body); return; }
    Page* p = nullptr;
    if (!ok || !f.body) {
        const char* what = f.status ? "Сервер не ответил как надо" : "Не удалось открыть страницу";
        char* h = errorHtml(url, what, f.error[0] ? f.error : "нет ответа");
        if (h) { p = buildPage(j, url, h, strlen(h), "utf-8", vw); heap::kfree(h); }
        if (p) { scopy(p->error, f.error, sizeof(p->error)); p->status = f.status; }
        if (f.body) heap::kfree(f.body);
        deliver(l, req, p);
        return;
    }
    if (l->saveOnly && f.status < 400) {
        // Сохраняем как есть, без разбора: картинка, страница или что угодно.
        p = newPage();
        if (p) {
            p->download = true;
            p->raw = f.body; p->rawLen = f.len;
            f.body = nullptr;
            scopy(p->url, f.url, sizeof(p->url));
            fileNameOf(f.url, p->fileName, sizeof(p->fileName));
            addImageExtension(p->fileName, sizeof(p->fileName), f.type, p->raw, p->rawLen);
        }
        deliver(l, req, p);
        return;
    }
    bool html = hasCi(f.type, "html") || hasCi(f.type, "xml") || (!f.type[0] && looksHtml(f.body, f.len));
    bool image = hasCi(f.type, "image/") || (!html && ui::isImageData(f.body, f.len));
    bool text = !html && !image && (hasCi(f.type, "text/") || hasCi(f.type, "json") || hasCi(f.type, "javascript") || (!f.type[0] && f.len < (1 << 20)));
    if (!html && !image && !text && looksHtml(f.body, f.len)) html = true;
    const Challenge ch = html ? challengeKind(f.url, reinterpret_cast<const char*>(f.body), f.len) : CH_NONE;
    if (ch != CH_NONE) {
        klog::f("браузер: %s - страница проверки (%d), показываю объяснение\n", f.url, (int)ch);
        char* h = challengeHtml(f.url, ch);
        if (h) { p = buildPage(j, f.url, h, strlen(h), "utf-8", vw); heap::kfree(h); }
        if (p) { p->status = f.status; p->bytes += f.len; }
    } else if (html) {
        p = buildPage(j, f.url, reinterpret_cast<const char*>(f.body), f.len, f.charset, vw);
        if (p) { p->status = f.status; p->bytes += f.len; }
    } else if (image) {
        char h[2600];
        scopy(h, "<html><head><title>", sizeof(h));
        char nm[128]; fileNameOf(f.url, nm, sizeof(nm));
        escapeInto(h, sizeof(h), nm, strlen(nm));
        scat(h, "</title></head><body style=\"margin:0;background:#2a2d33;text-align:center\"><img src=\"", sizeof(h));
        escapeInto(h, sizeof(h), f.url, strlen(f.url));
        scat(h, "\"></body></html>", sizeof(h));
        p = buildPage(j, f.url, h, strlen(h), "utf-8", vw);
        if (p && p->nimg == 1) {
            PageImage& im = p->imgs[0];
            if (ui::decodeImage(f.body, f.len, im.surf)) { im.w = im.surf.w; im.h = im.surf.h; im.state = IMG_OK; }
            else im.state = IMG_FAIL;
            p->isImage = true;
            p->bytes = f.len;
        }
    } else if (text) {
        char* h = textHtml(f.body, f.len, f.url);
        if (h) { p = buildPage(j, f.url, h, strlen(h), "utf-8", vw); heap::kfree(h); }
        if (p) p->bytes = f.len;
    } else {
        p = newPage();
        if (p) {
            p->download = true;
            p->raw = f.body; p->rawLen = f.len;
            f.body = nullptr;
            scopy(p->url, f.url, sizeof(p->url));
            fileNameOf(f.url, p->fileName, sizeof(p->fileName));
        }
    }
    if (f.body) heap::kfree(f.body);
    deliver(l, req, p);
}

bool g_images = true;

bool loadNextImage(Page* p) {
    if (!g_images) { bool any = false; for (int i = 0; i < p->nimg; ++i) if (p->imgs[i].state == IMG_WAIT) { p->imgs[i].state = IMG_FAIL; any = true; } if (any) p->imgVersion = p->imgVersion + 1; return false; }
    int idx = -1;
    for (int i = 0; i < p->nimg; ++i) if (p->imgs[i].state == IMG_WAIT) { idx = i; break; }
    if (idx < 0) return false;
    PageImage& im = p->imgs[idx];
    im.state = IMG_LOADING;
    Fetched f;
    bool ok = fetch(im.url, f, nullptr, "image/png,image/jpeg,image/gif;q=0.9,*/*;q=0.5", nullptr, 12ull << 20);
    if (p->abandoned) { if (f.body) heap::kfree(f.body); im.state = IMG_FAIL; return true; }
    u8 st = IMG_FAIL;
    if (ok && f.body && f.status < 400) {
        int w, h;
        if (ui::imageSize(f.body, f.len, w, h) && (u64)w * (u64)h <= 12000000ull) {
            ui::Surface s;
            if (ui::decodeImage(f.body, f.len, s)) {
                im.w = s.w; im.h = s.h;

                if (s.w > 1600 || s.h > 1600) {
                    int nw = s.w, nh = s.h;
                    while (nw > 1600 || nh > 1600) { nw = nw * 3 / 4; nh = nh * 3 / 4; }
                    ui::Surface small;
                    if (small.alloc(nw > 1 ? nw : 1, nh > 1 ? nh : 1)) { ui::scaleInto(s, small, false); s.release(); im.surf = small; }
                    else im.surf = s;
                } else im.surf = s;
                st = IMG_OK;
            }
        }
        p->bytes += f.len;
    }
    if (ok && st == IMG_FAIL && f.body && f.status < 400 && looksLikeSvg(f.body, f.len)) {
        int w, h;
        const char* src = reinterpret_cast<const char*>(f.body);
        if (svgSize(src, f.len, w, h)) {
            while (w > 1024 || h > 1024) { w = w * 3 / 4; h = h * 3 / 4; }
            if (svgRender(src, f.len, 0xFF000000, w, h, im.surf)) { im.w = w; im.h = h; st = IMG_OK; }
        }
    }
    if (!ok || st == IMG_FAIL) klog::f("браузер: картинка не показана: %s (%s, тип %s)\n", im.url, f.error[0] ? f.error : "формат", f.type);
    if (f.body) heap::kfree(f.body);
    im.state = st;
    p->imgVersion = p->imgVersion + 1;
    return true;
}

[[noreturn]] void worker() {
    for (;;) {
        bool did = false;
        for (int i = 0; i < 16; ++i) {
            g_lk.lock();
            Loader* l = g_loaders[i];
            if (!l) { g_lk.unlock(); continue; }
            if (l->dead) {
                g_loaders[i] = nullptr;
                if (l->result) releaseLocked(l->result);
                if (l->current) { l->current->abandoned = true; releaseLocked(l->current); }
                if (l->post) heap::kfree(l->post);
                if (l->data) heap::kfree(l->data);
                l->~Loader();
                heap::kfree(l);
                g_lk.unlock();
                continue;
            }
            if (l->want != l->done) {
                u32 req = l->want;
                char* url = static_cast<char*>(heap::kmalloc(2048));
                if (!url) { g_lk.unlock(); continue; }
                scopy(url, l->url, 2048);
                char* post = l->post; l->post = nullptr;
                char* data = l->data; u64 dlen = l->dataLen; l->data = nullptr;
                int vw = l->viewportW;
                g_lk.unlock();
                loadPage(l, req, url, post, data, dlen, vw);
                heap::kfree(url);
                if (post) heap::kfree(post);
                if (data) heap::kfree(data);

                did = true;
                continue;
            }
            Page* p = l->current;
            if (p && !p->abandoned) {
                ++p->refs;
                g_lk.unlock();
                bool more = loadNextImage(p);
                g_lk.lock();
                // Страницу не отпускаем и когда картинки кончились: скрипты и фоны могут
                // попросить новые (pageImage). Отпустит переход на другую страницу.
                releaseLocked(p);
                g_lk.unlock();
                if (more) did = true;
                continue;
            }
            if (p && p->abandoned) { releaseLocked(p); l->current = nullptr; }
            g_lk.unlock();
        }
        if (!did) {
            u64 t0 = pit::ticks();
            while (pit::ticks() - t0 < 3) sched::nap();
        }
    }
}
}

int pageImage(Page* p, const char* src) {
    if (!p || !p->imgs || !src || !*src) return -1;
    if (startsCi(src, "data:")) return -1;
    char abs[2048];
    resolveRef(p->base[0] ? p->base : p->url, src, abs, sizeof(abs));
    Guard g(p->imgLk);
    int n = p->nimg;
    for (int i = 0; i < n; ++i) if (p->imgs[i].url && !strcmp(p->imgs[i].url, abs)) return i;
    if (n >= p->imgCap) return -1;
    u64 len = strlen(abs);
    char* u = static_cast<char*>(heap::kmalloc(len + 1));
    if (!u) return -1;
    memcpy(u, abs, len + 1);
    PageImage& im = p->imgs[n];
    new (&im) PageImage();
    im.url = u;
    im.ownUrl = true;
    __sync_synchronize();      // загрузчик видит картинку только целиком
    p->nimg = n + 1;
    return n;
}

void pageRelease(Page* p) {
    if (!p) return;
    Guard g(g_lk);
    p->abandoned = true;
    releaseLocked(p);
}

Loader* loaderNew() {
    void* m = heap::kmalloc(sizeof(Loader));
    if (!m) return nullptr;
    Loader* l = new (m) Loader();
    Guard g(g_lk);
    if (g_tid < 0) {
        g_tid = sched::create(worker, 512 * 1024);
        if (g_tid >= 0) sched::setName(g_tid, "Браузер");
    }
    for (int i = 0; i < 16; ++i) if (!g_loaders[i]) { g_loaders[i] = l; return l; }
    l->~Loader();
    heap::kfree(l);
    return nullptr;
}

void loaderClose(Loader* l) {
    if (!l) return;
    Guard g(g_lk);
    l->dead = true;
}

void navigate(Loader* l, const char* url, const char* post, int viewportW) {
    if (!l) return;
    Guard g(g_lk);
    scopy(l->url, url, sizeof(l->url));
    if (l->post) { heap::kfree(l->post); l->post = nullptr; }
    if (l->data) { heap::kfree(l->data); l->data = nullptr; }
    if (post) {
        u64 n = strlen(post);
        l->post = static_cast<char*>(heap::kmalloc(n + 1));
        if (l->post) memcpy(l->post, post, n + 1);
    }
    l->viewportW = viewportW;
    l->got = 0; l->total = 0; l->phase = 1;
    l->want = l->want + 1;
}

void navigateHtml(Loader* l, const char* url, const char* html, int viewportW) {
    if (!l) return;
    Guard g(g_lk);
    scopy(l->url, url, sizeof(l->url));
    if (l->post) { heap::kfree(l->post); l->post = nullptr; }
    if (l->data) heap::kfree(l->data);
    u64 n = strlen(html);
    l->data = static_cast<char*>(heap::kmalloc(n + 1));
    if (l->data) memcpy(l->data, html, n + 1);
    l->dataLen = n;
    l->viewportW = viewportW;
    l->phase = 3;
    l->want = l->want + 1;
}

Page* takeResult(Loader* l) {
    if (!l) return nullptr;
    Guard g(g_lk);
    Page* p = l->result;
    l->result = nullptr;
    return p;
}

bool loading(Loader* l) { return l && l->want != l->done; }

void resolveRef(const char* base, const char* ref, char* out, int cap) {
    while (*ref == ' ' || *ref == '\n' || *ref == '\t') ++ref;

    const char* p = ref;
    while ((*p >= 'a' && *p <= 'z') || (*p >= 'A' && *p <= 'Z') || (*p >= '0' && *p <= '9') || *p == '+' || *p == '-' || *p == '.') ++p;
    if (*p == ':' && p > ref + 1) {
        if (startsCi(ref, "http:") && ref[5] != '/') {  }
        else { scopy(out, ref, cap); return; }
    }
    if (startsCi(base, "http://") || startsCi(base, "https://")) { http::resolveUrl(base, ref, out, cap); return; }
    if (startsCi(base, "file://") || base[0] == '/') {
        const char* path = startsCi(base, "file://") ? base + 7 : base;
        char tmp[2048];
        if (ref[0] == '/') scopy(tmp, ref, sizeof(tmp));
        else if (ref[0] == '#') { scopy(tmp, path, sizeof(tmp)); char* h = tmp; while (*h && *h != '#') ++h; *h = 0; scat(tmp, ref, sizeof(tmp)); }
        else {
            scopy(tmp, path, sizeof(tmp));
            int l = (int)strlen(tmp);
            while (l > 0 && tmp[l - 1] != '/') --l;
            tmp[l] = 0;
            scat(tmp, ref, sizeof(tmp));
        }
        scopy(out, "file://", cap);
        scat(out, tmp, cap);
        return;
    }
    scopy(out, ref, cap);
}

const char* inputType(const Node* n) {
    if (n->tag != T_INPUT) return n->tag == T_BUTTON ? "submit" : "";
    const char* t = n->attr("type");
    if (!t || !*t) return "text";
    static char buf[16];
    int k = 0; for (; t[k] && k < 15; ++k) buf[k] = lower(t[k]);
    buf[k] = 0;
    return buf;
}

bool isTextInput(const Node* n) {
    if (n->tag == T_TEXTAREA) return true;
    if (n->tag != T_INPUT) return false;
    const char* t = inputType(n);
    return !strcmp(t, "text") || !strcmp(t, "search") || !strcmp(t, "email") || !strcmp(t, "password") || !strcmp(t, "url") ||
           !strcmp(t, "tel") || !strcmp(t, "number") || !strcmp(t, "date") || !strcmp(t, "time") || !strcmp(t, "datetime-local") ||
           !strcmp(t, "month") || !strcmp(t, "week") || !strcmp(t, "color") || !strcmp(t, "range");
}

void ensureValue(Page* page, Node* n) {
    if (n->value) return;
    n->valueCap = n->tag == T_TEXTAREA ? 8192 : 1024;
    n->value = static_cast<char*>(page->arena.alloc((u64)n->valueCap));
    if (!n->value) { n->valueCap = 0; return; }
    n->value[0] = 0;
    if (n->tag == T_TEXTAREA) {
        int k = 0;
        for (Node* t = n->first; t; t = t->next) if (t->tag == T_TEXT) for (int i = 0; i < t->textLen && k < n->valueCap - 1; ++i) n->value[k++] = t->text[i];
        int s = 0; if (k && n->value[0] == '\n') s = 1;
        if (s) { for (int i = 1; i < k; ++i) n->value[i - 1] = n->value[i]; --k; }
        n->value[k] = 0;
        n->valueLen = k;
    } else if (n->tag == T_SELECT) {
        int idx = 0, sel = 0;
        auto scan = [&](Node* parent) {
            for (Node* o = parent->first; o; o = o->next) {
                if (o->tag == T_OPTION) { if (o->hasAttr("selected")) sel = idx; ++idx; }
            }
        };
        scan(n);
        for (Node* g = n->first; g; g = g->next) if (g->tag == T_OPTGROUP) scan(g);
        n->selIndex = sel;
    } else {
        const char* v = n->attr("value");
        scopy(n->value, v ? v : "", n->valueCap);
        n->valueLen = (int)strlen(n->value);
        n->checked = n->hasAttr("checked");
    }
}

Node* formOf(Node* control) {
    for (Node* p = control->parent; p; p = p->parent) if (p->tag == T_FORM) return p;
    return nullptr;
}

void urlEncode(const char* s, char* out, int cap, bool form) {
    const char* h = "0123456789ABCDEF";
    int k = 0;
    for (; *s && k < cap - 4; ++s) {
        u8 c = (u8)*s;
        if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '-' || c == '_' || c == '.' || c == '~') out[k++] = (char)c;
        else if (c == ' ' && form) out[k++] = '+';
        else { out[k++] = '%'; out[k++] = h[c >> 4]; out[k++] = h[c & 15]; }
    }
    out[k] = 0;
}

namespace {
Node* nthOption(Node* sel, int idx) {
    int i = 0;
    for (Node* o = sel->first; o; o = o->next) {
        if (o->tag == T_OPTION) { if (i == idx) return o; ++i; }
        else if (o->tag == T_OPTGROUP) for (Node* q = o->first; q; q = q->next) if (q->tag == T_OPTION) { if (i == idx) return q; ++i; }
    }
    return nullptr;
}

void addPair(char* data, int cap, const char* name, const char* value) {
    char enc[3072];
    if (data[0]) scat(data, "&", cap);
    urlEncode(name, enc, sizeof(enc), true); scat(data, enc, cap);
    scat(data, "=", cap);
    urlEncode(value, enc, sizeof(enc), true); scat(data, enc, cap);
}

void collectForm(Node* n, Node* submitter, char* data, int cap, int depth) {
    if (depth > 200) return;
    for (Node* k = n->first; k; k = k->next) {
        if (!k->isElement()) continue;
        const char* name = k->attr("name");
        if (name && *name && !k->hasAttr("disabled")) {
            if (k->tag == T_INPUT) {
                const char* t = inputType(k);
                if (!strcmp(t, "submit") || !strcmp(t, "button") || !strcmp(t, "reset") || !strcmp(t, "image") || !strcmp(t, "file")) {
                    if (k == submitter && strcmp(t, "image")) addPair(data, cap, name, k->value ? k->value : "");
                } else if (!strcmp(t, "checkbox") || !strcmp(t, "radio")) {
                    if (k->checked) addPair(data, cap, name, (k->attr("value") ? k->attr("value") : "on"));
                } else addPair(data, cap, name, k->value ? k->value : (k->attr("value") ? k->attr("value") : ""));
            } else if (k->tag == T_TEXTAREA) addPair(data, cap, name, k->value ? k->value : "");
            else if (k->tag == T_SELECT) {
                Node* o = nthOption(k, k->selIndex);
                if (o) {
                    const char* v = o->attr("value");
                    char txt[512];
                    if (!v) { collectText(o, txt, sizeof(txt)); v = txt; }
                    addPair(data, cap, name, v);
                }
            } else if (k->tag == T_BUTTON && k == submitter) addPair(data, cap, name, k->attr("value") ? k->attr("value") : "");
        }
        if (k->tag != T_SELECT && k->tag != T_TEXTAREA) collectForm(k, submitter, data, cap, depth + 1);
    }
}
}

bool formData(Page* page, Node* control, Node* submitter, char* actionOut, int acap, char* data, int dcap, bool& post) {
    Node* form = formOf(control);
    data[0] = 0;
    post = false;
    if (!form) return false;
    const char* action = form->attr("action");
    if (submitter && submitter->attr("formaction")) action = submitter->attr("formaction");
    const char* method = form->attr("method");
    if (submitter && submitter->attr("formmethod")) method = submitter->attr("formmethod");
    post = method && eqCi(method, "post");
    if (!action || !*action) {
        scopy(actionOut, page->url, acap);

        if (!post) { char* q = actionOut; while (*q && *q != '?' && *q != '#') ++q; *q = 0; }
    } else resolveRef(page->base, action, actionOut, acap);
    collectForm(form, submitter, data, dcap, 0);
    if (!post) {
        char* q = actionOut; while (*q && *q != '?' && *q != '#') ++q; *q = 0;
        scat(actionOut, "?", acap);
        scat(actionOut, data, acap);
    }
    return true;
}
void setImagesEnabled(bool on) { g_images = on; }
void setScriptsEnabled(bool on) { g_scripts = on; }
}
