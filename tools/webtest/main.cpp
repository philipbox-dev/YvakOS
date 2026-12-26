// Хостовая проверка веб-движка: HTML -> стили -> вёрстка -> PNG.
#include "web/page.hpp"
#include "ui/gfx.hpp"
#include "ui/image.hpp"
#include "ui/icons.hpp"
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <new>
#include <string>
#include <vector>

namespace yvak::heap {
void* kmalloc(u64 n) { return malloc(n); }
void kfree(void* p) { free(p); }
u64 totalBytes() { return 0; }
u64 usedBytes() { return 0; }
}

namespace yvak::sched { void yield() {} }

namespace yvak::web {
const char* inputType(const Node* n) {
    if (n->tag != T_INPUT) return n->tag == T_BUTTON ? "submit" : "";
    const char* t = n->attr("type");
    if (!t || !*t) return "text";
    static char buf[16]; int k = 0; for (; t[k] && k < 15; ++k) buf[k] = (char)tolower(t[k]); buf[k] = 0; return buf;
}
bool isTextInput(const Node* n) {
    if (n->tag == T_TEXTAREA) return true;
    if (n->tag != T_INPUT) return false;
    const char* t = inputType(n);
    return !strcmp(t, "text") || !strcmp(t, "search") || !strcmp(t, "email") || !strcmp(t, "password") || !strcmp(t, "url");
}
void ensureValue(Page* page, Node* n) {
    if (n->value) return;
    n->valueCap = 1024;
    n->value = (char*)page->arena.alloc(1024);
    const char* v = n->attr("value");
    if (n->tag == T_TEXTAREA) { collectText(n, n->value, 1024); }
    else snprintf(n->value, 1024, "%s", v ? v : "");
    n->valueLen = (int)strlen(n->value);
    n->checked = n->hasAttr("checked");
    if (n->tag == T_SELECT) { int i = 0; for (Node* o = n->first; o; o = o->next) if (o->tag == T_OPTION) { if (o->hasAttr("selected")) n->selIndex = i; ++i; } }
}
}

using namespace yvak;
using namespace yvak::web;

static std::string readFile(const std::string& p) {
    FILE* f = fopen(p.c_str(), "rb"); if (!f) return "";
    std::string s; char buf[65536]; size_t n;
    while ((n = fread(buf, 1, sizeof buf, f)) > 0) s.append(buf, n);
    fclose(f); return s;
}

static std::string dirOf(const std::string& p) { auto k = p.rfind('/'); return k == std::string::npos ? "." : p.substr(0, k); }

struct Walk { std::vector<std::pair<bool, std::string>> sheets; std::vector<std::string> imgs; };

static void walk(Page* pg, Node* n, Walk& w, const std::string& dir) {
    for (Node* k = n->first; k; k = k->next) {
        if (!k->isElement()) continue;
        if (k->tag == T_TITLE && !pg->title[0]) collectText(k, pg->title, sizeof pg->title);
        if (k->tag == T_STYLE && k->first) w.sheets.push_back({false, std::string(k->first->text, k->first->textLen)});
        if (k->tag == T_LINK && k->attr("rel") && strstr(k->attr("rel"), "stylesheet") && k->attr("href")) w.sheets.push_back({true, k->attr("href")});
        if (k->tag == T_IMG && k->attr("src")) {
            std::string src = k->attr("src");
            int idx = -1;
            for (size_t i = 0; i < w.imgs.size(); ++i) if (w.imgs[i] == src) idx = (int)i;
            if (idx < 0) { idx = (int)w.imgs.size(); w.imgs.push_back(src); }
            k->imgIndex = idx;
        }
        if (k->tag == T_INPUT || k->tag == T_TEXTAREA || k->tag == T_SELECT) ensureValue(pg, k);
        walk(pg, k, w, dir);
    }
}

static void dump(Node* n, int d) {
    for (Node* k = n->first; k; k = k->next) {
        if (k->tag == T_TEXT) { std::string t(k->text, k->textLen < 40 ? k->textLen : 40); for (auto& c : t) if (c == '\n') c = ' '; printf("%*s\"%s\"\n", d * 2, "", t.c_str()); continue; }
        printf("%*s<%s cls=%s> flex=%d col=%d wrap=%d disp=%d fs=%d w=%d col=%08x bg=%08x m=%d,%d,%d,%d p=%d,%d,%d,%d\n", d * 2, "", k->name ? k->name : tagName(k->tag), k->attr("class") ? k->attr("class") : "",
               k->style ? k->style->flexBox : 0, k->style ? k->style->flexCol : 0, k->style ? k->style->flexWrap : 0,
               k->style ? k->style->display : -1, k->style ? k->style->fontSize : 0, k->style ? k->style->width : 0,
               k->style ? k->style->color : 0, k->style ? k->style->bg : 0,
               k->style ? k->style->m[0] : 0, k->style ? k->style->m[1] : 0, k->style ? k->style->m[2] : 0, k->style ? k->style->m[3] : 0,
               k->style ? k->style->p[0] : 0, k->style ? k->style->p[1] : 0, k->style ? k->style->p[2] : 0, k->style ? k->style->p[3] : 0);
        dump(k, d + 1);
    }
}

int main(int argc, char** argv) {
    if (argc < 3) { fprintf(stderr, "usage: webtest page.html out.ppm [width] [maxh] [dump]\n"); return 1; }
    int width = argc > 3 ? atoi(argv[3]) : 1000;
    int maxh = argc > 4 ? atoi(argv[4]) : 3000;
    bool doDump = argc > 5;
    ui::fontsInit();
    ui::icons::init();
    std::string html = readFile(argv[1]);
    std::string dir = dirOf(argv[1]);
    Page* pg = new Page();
    snprintf(pg->url, sizeof pg->url, "file://%s", argv[1]);
    char cs[32]; sniffCharset(html.data(), html.size(), cs, sizeof cs);
    u64 ul; const char* u = toUtf8(pg->arena, html.data(), html.size(), cs, ul);
    pg->root = parseHtml(pg->arena, u, ul);
    Walk w; walk(pg, pg->root, w, dir);
    StyleSet* set = cssNew(pg->arena, width);
    for (auto& s : w.sheets) {
        if (!s.first) cssAdd(set, s.second.data(), s.second.size());
        else { std::string c = readFile(dir + "/" + s.second); if (!c.empty()) cssAdd(set, c.data(), c.size()); else fprintf(stderr, "no css %s\n", s.second.c_str()); }
    }
    computeStyles(set, pg->root);
    fprintf(stderr, "rules=%d imgs=%zu title=%s\n", cssRuleCount(set), w.imgs.size(), pg->title);
    if (doDump) dump(pg->root, 0);
    pg->nimg = (int)w.imgs.size();
    pg->imgs = new PageImage[pg->nimg ? pg->nimg : 1];
    for (int i = 0; i < pg->nimg; ++i) {
        std::string d = readFile(dir + "/" + w.imgs[i]);
        if (!d.empty() && ui::decodeImage((const u8*)d.data(), d.size(), pg->imgs[i].surf)) { pg->imgs[i].state = IMG_OK; pg->imgs[i].w = pg->imgs[i].surf.w; pg->imgs[i].h = pg->imgs[i].surf.h; }
        else pg->imgs[i].state = IMG_FAIL;
    }
    Layout L; LayoutOpts o; o.width = width; o.zoom = 100;
    layoutPage(L, pg, o);
    fprintf(stderr, "items=%d size=%dx%d\n", L.n, L.width, L.height);
    if (getenv("ITEMS")) for (int i = 0; i < L.n; ++i) { const Item& it = L.items[i]; printf("%4d k=%d %5d %5d %4d %4d %.*s\n", i, it.kind, it.x, it.y, it.w, it.h, it.kind == IT_TEXT ? (it.len > 40 ? 40 : it.len) : 0, it.text ? it.text : ""); }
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
