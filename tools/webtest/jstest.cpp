// Хостовая проверка страниц со скриптами: HTML -> стили -> JS -> вёрстка -> PNG.
// Можно нажимать на элементы по тексту и смотреть, что поменялось.
//   jstest page.html out.ppm [ширина] [высота] [клик:текст ...] [ждать:мс ...]
#include "web/page.hpp"
#include "js/dom.hpp"
#include "ui/gfx.hpp"
#include "ui/image.hpp"
#include "ui/icons.hpp"
#include "net/http.hpp"
#include "fs/ramfs.hpp"
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <cstdarg>
#include <ctime>
#include <unistd.h>
#include <string>
#include <vector>
#include <thread>
#include <chrono>

using namespace yvak;
using namespace yvak::web;

static u64 g_fake = 0;
static u64 hostMs() { timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return (u64)t.tv_sec * 1000 + t.tv_nsec / 1000000; }
// Ядро медленнее хоста: SLOW=4 растягивает время для бюджетов скриптов.
static u64 slow() { static u64 k = getenv("SLOW") ? atoi(getenv("SLOW")) : 1; return k ? k : 1; }

namespace yvak::heap { void* kmalloc(u64 n) { return malloc(n); } void kfree(void* p) { free(p); } u64 totalBytes() { return 0; } u64 usedBytes() { return 0; } }
namespace yvak::pit { u64 ticks() { return hostMs() * slow() + g_fake; } u32 hz() { return 1000; } }
namespace yvak::sched { void yield() { std::this_thread::sleep_for(std::chrono::milliseconds(1)); } int create(void (*f)(), u64) { std::thread(f).detach(); return 1; } void setName(int, const char*) {} }
namespace yvak::klog { void f(const char* fmt, ...) { va_list a; va_start(a, fmt); vfprintf(stderr, fmt, a); va_end(a); } }
namespace yvak::shell { const char* userHome() { return "/home/test"; } }
namespace yvak::fs {
Node* resolve(const char*, Node*) { return nullptr; }
Node* mkdirs(const char*) { return nullptr; }
Node* writePath(const char*, const char*, u64) { return nullptr; }
bool load(Node*) { return false; }
i64 readAt(Node*, u64, void*, u64) { return 0; }
}
namespace yvak::net::http {
bool get(const char* url, Response& r, const Options& o) {
    fprintf(stderr, "http: %s %s%s%s\n", o.postData ? "POST" : o.method, url, o.headers ? "\n" : "", o.headers ? o.headers : "");
    if (o.postData) fprintf(stderr, "  тело: %.300s\n", o.postData);
    // FIXTURE=файл: ответ сервера на любой запрос (проверка без сети).
    if (const char* fx = getenv("FIXTURE")) {
        FILE* f = fopen(fx, "rb"); if (!f) return false;
        fseek(f, 0, SEEK_END); long n = ftell(f); fseek(f, 0, SEEK_SET);
        r.body = (u8*)malloc(n + 1); r.len = fread(r.body, 1, n, f); r.body[r.len] = 0; fclose(f);
        r.status = 200; snprintf(r.contentType, sizeof r.contentType, "text/html; charset=utf-8"); snprintf(r.finalUrl, sizeof r.finalUrl, "%s", url);
        return true;
    }
    r.status = 0; return false;
}
void free(Response&) {}
const char* userAgent() { return "Mozilla/5.0 (X11; YvakOS) Ындекс"; }
void cookieString(const char*, char* out, int) { out[0] = 0; }
void cookieSet(const char*, const char*) {}
void resolveUrl(const char* base, const char* ref, char* out, int cap) { snprintf(out, cap, "%s", ref); (void)base; }
}

static std::string readFile(const std::string& p) {
    FILE* f = fopen(p.c_str(), "rb"); if (!f) return "";
    std::string s; char buf[65536]; size_t n;
    while ((n = fread(buf, 1, sizeof buf, f)) > 0) s.append(buf, n);
    fclose(f); return s;
}
static std::string unescape(const char* u) {
    if (!strncmp(u, "file://", 7)) u += 7;
    std::string s;
    for (; *u && *u != '?' && *u != '#'; ++u) {
        if (*u == '%' && u[1] && u[2]) { char h[3] = { u[1], u[2], 0 }; s += (char)strtol(h, nullptr, 16); u += 2; }
        else s += *u;
    }
    return s;
}
static bool fetchText(void*, const char* url, char** out, u64* len) {
    std::string d = readFile(unescape(url));
    if (d.empty()) return false;
    *out = (char*)malloc(d.size() + 1); memcpy(*out, d.data(), d.size()); (*out)[d.size()] = 0; *len = d.size();
    return true;
}

struct Walk { std::vector<std::pair<bool, std::string>> sheets; std::vector<std::string> imgs; std::vector<Node*> scripts; };
static void walk(Page* pg, Node* n, Walk& w) {
    for (Node* k = n->first; k; k = k->next) {
        if (!k->isElement()) continue;
        if (k->tag == T_TITLE && !pg->title[0]) collectText(k, pg->title, sizeof pg->title);
        if (k->tag == T_STYLE && k->first) w.sheets.push_back({false, std::string(k->first->text, k->first->textLen)});
        if (k->tag == T_LINK && k->attr("rel") && strstr(k->attr("rel"), "stylesheet") && k->attr("href")) w.sheets.push_back({true, k->attr("href")});
        if (k->tag == T_SCRIPT) w.scripts.push_back(k);
        if (k->tag == T_INPUT || k->tag == T_TEXTAREA || k->tag == T_SELECT) ensureValue(pg, k);
        walk(pg, k, w);
    }
}
static void images(Page* pg, Node* n, Walk& w) {
    for (Node* k = n->first; k; k = k->next) {
        if (!k->isElement()) continue;
        if (k->tag == T_IMG && k->attr("src")) {
            std::string src = k->attr("src"); int idx = -1;
            for (size_t i = 0; i < w.imgs.size(); ++i) if (w.imgs[i] == src) idx = (int)i;
            if (idx < 0) { idx = (int)w.imgs.size(); w.imgs.push_back(src); }
            k->imgIndex = idx;
        }
        images(pg, k, w);
    }
}

// Самый глубокий элемент DOM, чей текст содержит образец (кнопки и прочие контролы).
static Node* domText(Node* n, const char* want) {
    for (Node* k = n->first; k; k = k->next) {
        if (!k->isElement()) continue;
        if (Node* d = domText(k, want)) return d;
        char buf[4096]; collectText(k, buf, sizeof buf);
        if (strstr(buf, want)) return k;
    }
    return nullptr;
}
static Page* g_page = nullptr;
// Первый видимый элемент, чей текст содержит образец.
static Node* byText(Layout& L, const char* want) {
    for (int i = 0; i < L.n; ++i) {
        const Item& it = L.items[i];
        if (it.kind != IT_TEXT || !it.node) continue;
        std::string t(it.text, it.len);
        if (t.find(want) != std::string::npos) return it.node->isElement() ? it.node : it.node->parent;
    }
    return g_page ? domText(g_page->root, want) : nullptr;
}

static void render(Page* pg, StyleSet* set, Layout& L, int width) {
    computeStyles(set, pg->root);
    L.~Layout(); new (&L) Layout();
    LayoutOpts o; o.width = width; o.zoom = 100;
    layoutPage(L, pg, o);
    js::geometryBegin();
    for (int i = 0; i < L.n; ++i) if (L.items[i].node) js::geometryAdd(L.items[i].node, L.items[i].x, L.items[i].y, L.items[i].w, L.items[i].h);
}

static void tick(Page* pg, StyleSet* set, Layout& L, int width, u64 ms) {
    for (u64 t = 0; t <= ms; t += 50) {
        js::setViewport(pg, width, 900, 0);
        js::TickResult r; js::tick(pg, r);
        if (r.changed) render(pg, set, L, width);
        if (r.alert[0]) fprintf(stderr, "alert: %s\n", r.alert);
        if (r.nav[0]) fprintf(stderr, "переход: %s\n", r.nav);
        if (r.open[0]) fprintf(stderr, "окно: %s\n", r.open);
        g_fake += 50;
    }
}

int main(int argc, char** argv) {
    if (argc < 3) { fprintf(stderr, "usage: jstest page.html out.ppm [width] [maxh] [клик:текст|ждать:мс]...\n"); return 1; }
    int width = argc > 3 ? atoi(argv[3]) : 1000;
    int maxh = argc > 4 ? atoi(argv[4]) : 3000;
    ui::fontsInit(); ui::icons::init();
    std::string path = argv[1];
    if (path[0] != '/') { char cwd[1024]; if (!getcwd(cwd, sizeof cwd)) cwd[0] = 0; path = std::string(cwd) + "/" + path; }
    std::string html = readFile(path);
    Page* pg = new Page();
    g_page = pg;
    snprintf(pg->url, sizeof pg->url, "file://%s", path.c_str());
    snprintf(pg->base, sizeof pg->base, "%s", pg->url);
    char cs[32]; sniffCharset(html.data(), html.size(), cs, sizeof cs);
    u64 ul; const char* u = toUtf8(pg->arena, html.data(), html.size(), cs, ul);
    pg->root = parseHtml(pg->arena, u, ul);
    Walk w; walk(pg, pg->root, w);
    StyleSet* set = cssNew(pg->arena, width);
    int ext = 0;
    for (auto& s : w.sheets) {
        if (!s.first) { cssAdd(set, s.second.data(), s.second.size()); continue; }
        if (++ext > 32) { fprintf(stderr, "стиль пропущен (больше 32): %s\n", s.second.c_str()); continue; }
        char abs[2048]; resolveRef(pg->base, s.second.c_str(), abs, sizeof abs);
        std::string c = readFile(unescape(abs)); if (!c.empty()) cssAdd(set, c.data(), c.size()); else fprintf(stderr, "нет стиля %s\n", abs);
    }
    pg->styles = set;
    computeStyles(set, pg->root);
    u64 t0 = hostMs();
    if (!getenv("NOJS")) js::runScripts(pg, w.scripts.data(), (int)w.scripts.size(), width, fetchText, nullptr);
    fprintf(stderr, "скрипты: %d за %llu мс хоста\n", (int)w.scripts.size(), (unsigned long long)(hostMs() - t0));
    images(pg, pg->root, w);
    pg->nimg = (int)w.imgs.size();
    pg->imgs = new PageImage[pg->nimg ? pg->nimg : 1];
    for (int i = 0; i < pg->nimg; ++i) {
        char abs[2048]; resolveRef(pg->base, w.imgs[i].c_str(), abs, sizeof abs);
        std::string d = readFile(unescape(abs));
        if (!d.empty() && ui::decodeImage((const u8*)d.data(), d.size(), pg->imgs[i].surf)) { pg->imgs[i].state = IMG_OK; pg->imgs[i].w = pg->imgs[i].surf.w; pg->imgs[i].h = pg->imgs[i].surf.h; }
        else pg->imgs[i].state = IMG_FAIL;
    }
    Layout L;
    render(pg, set, L, width);
    tick(pg, set, L, width, 500);
    for (int a = 5; a < argc; ++a) {
        if (!strncmp(argv[a], "клик:", strlen("клик:"))) {
            const char* want = argv[a] + strlen("клик:");
            Node* n = byText(L, want);
            fprintf(stderr, "клик %s: %s\n", want, n ? (n->name ? n->name : tagName(n->tag)) : "не найден");
            if (n) { bool pr = js::click(pg, n, 10, 10, 1, 0); fprintf(stderr, "  отменено скриптом: %d\n", pr); }
            tick(pg, set, L, width, 1000);
        } else if (!strncmp(argv[a], "js:", 3)) {
            js::runUrl(pg, argv[a] + 3);
            tick(pg, set, L, width, 100);
        } else if (!strncmp(argv[a], "есть:", strlen("есть:"))) {
            const char* want = argv[a] + strlen("есть:");
            fprintf(stderr, "есть %s: %s\n", want, byText(L, want) ? "да" : "нет");
        } else if (!strncmp(argv[a], "ждать:", strlen("ждать:"))) {
            tick(pg, set, L, width, atoi(argv[a] + strlen("ждать:")));
        }
    }
    render(pg, set, L, width);
    fprintf(stderr, "items=%d size=%dx%d\n", L.n, L.width, L.height);
    if (getenv("ITEMS")) for (int i = 0; i < L.n; ++i) { const Item& it = L.items[i]; printf("%4d k=%d %5d %5d %4d %4d %s %.*s\n", i, it.kind, it.x, it.y, it.w, it.h, it.node && it.node->attr("id") ? it.node->attr("id") : "-", it.kind == IT_TEXT ? (it.len > 40 ? 40 : it.len) : 0, it.text ? it.text : ""); }
    int H = L.height < maxh ? L.height : maxh; if (H < 10) H = 10;
    ui::Surface s; s.alloc(width, H);
    ui::Painter p(s);
    p.fill(ui::Rect(0, 0, width, H), L.bg);
    PaintOpts po;
    paintLayout(p, L, pg, 0, 0, 0, H, po);
    FILE* f = fopen(argv[2], "wb");
    fprintf(f, "P6\n%d %d\n255\n", width, H);
    for (int y = 0; y < H; ++y) for (int x = 0; x < width; ++x) { u32 c = s.row(y)[x]; unsigned char rgb[3] = { (unsigned char)(c >> 16), (unsigned char)(c >> 8), (unsigned char)c }; fwrite(rgb, 1, 3, f); }
    fclose(f);
    return 0;
}
