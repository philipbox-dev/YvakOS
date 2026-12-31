// ЫвакОС - Браузер: окно для веб-движка (web/).

#include "../ui/locale.hpp"
#include "../version.hpp"
#include "applist.hpp"
#include "fileutil.hpp"
#include "../web/page.hpp"
#include "../net/net.hpp"
#include "../drivers/keyboard.hpp"
#include "../ui/icons.hpp"
#include "../ui/image.hpp"
#include "../mem/heap.hpp"
#include "../lib/string.h"
#include "../lib/new.hpp"
#include "../net/http.hpp"
#include "../net/tls.hpp"
#include "../profile.hpp"
#include "../js/dom.hpp"
#include "../drivers/rtc.hpp"
#include "../lib/klog.hpp"

extern "C" const yvak::u8 yvak_browser_logo_start[], yvak_browser_logo_end[];
extern "C" const yvak::u8 yvak_browser_home_start[], yvak_browser_home_end[];

namespace yvak::desk {
namespace {
using namespace yvak::web;
using namespace yvak::keyboard;

void scopy(char* d, const char* s, int cap) { int i = 0; if (s) for (; s[i] && i < cap - 1; ++i) d[i] = s[i]; d[i] = 0; }
void scat(char* d, const char* s, int cap) { s = ui::locale::part(s); int n = (int)strlen(d); scopy(d + n, s, cap - n); }
char lowerc(char c) { return c >= 'A' && c <= 'Z' ? (char)(c + 32) : c; }
bool startsCi(const char* s, const char* p) { for (; *p; ++s, ++p) if (lowerc(*s) != lowerc(*p)) return false; return true; }

const char* HOME = "about:home";
constexpr int TOOL_H = 56;
constexpr int HIST = 48;

struct Mark { char url[512]; char title[128]; u32 t; };

int loadList(const char* file, Mark* out, int max) {
    fs::Node* dir = appDataDir("browser");
    if (!dir) return 0;
    fs::Node* f = fs::find(dir, file);
    if (!f) return 0;
    int len = 0;
    char* d = readAll(f, &len);
    if (!d) return 0;
    int n = 0;
    for (int i = 0; i < len && n < max;) {
        int s = i; while (i < len && d[i] != '\n') ++i;
        int e = i; ++i;
        int tab = s; while (tab < e && d[tab] != '\t') ++tab;
        if (tab == s) continue;
        int ul = tab - s < 511 ? tab - s : 511;
        memcpy(out[n].url, d + s, (usize)ul); out[n].url[ul] = 0;
        int t2 = tab < e ? tab + 1 : e;
        int t3 = t2; while (t3 < e && d[t3] != '\t') ++t3;
        int tl = t3 - t2; if (tl > 127) tl = 127;
        if (tl > 0) memcpy(out[n].title, d + t2, (usize)tl);
        out[n].title[tl > 0 ? tl : 0] = 0;
        u32 t = 0;
        for (int k = t3 + 1; k < e && d[k] >= '0' && d[k] <= '9'; ++k) t = t * 10 + (u32)(d[k] - '0');
        out[n].t = t;
        ++n;
    }
    freeBytes(d);
    return n;
}

void saveList(const char* file, const Mark* m, int n) {
    fs::Node* dir = appDataDir("browser");
    if (!dir) return;
    char* buf = static_cast<char*>(allocBytes((u64)n * 680 + 16));
    if (!buf) return;
    int k = 0;
    for (int i = 0; i < n; ++i) {
        for (const char* p = m[i].url; *p; ++p) buf[k++] = *p;
        buf[k++] = '\t';
        for (const char* p = m[i].title; *p; ++p) buf[k++] = (*p == '\n' || *p == '\t') ? ' ' : *p;
        buf[k++] = '\t';
        char tb[12]; int tn = 0; u32 t = m[i].t; do { tb[tn++] = (char)('0' + t % 10); t /= 10; } while (t);
        while (tn) buf[k++] = tb[--tn];
        buf[k++] = '\n';
    }
    writeAll(dir, file, buf, k);
    freeBytes(buf);
}

Mark* g_marks = nullptr;
int g_nmarks = -1;

void loadMarks() {
    if (g_nmarks >= 0) return;
    g_marks = static_cast<Mark*>(allocBytes(sizeof(Mark) * 200));
    g_nmarks = g_marks ? loadList("bookmarks.txt", g_marks, 200) : 0;
}

int findMark(const char* url) {
    loadMarks();
    for (int i = 0; i < g_nmarks; ++i) if (!strcmp(g_marks[i].url, url)) return i;
    return -1;
}

void toggleMark(const char* url, const char* ptitle) {
    loadMarks();
    if (!g_marks) return;
    int i = findMark(url);
    if (i >= 0) { for (int k = i; k + 1 < g_nmarks; ++k) g_marks[k] = g_marks[k + 1]; --g_nmarks; }
    else if (g_nmarks < 200) { scopy(g_marks[g_nmarks].url, url, 512); scopy(g_marks[g_nmarks].title, ptitle && *ptitle ? ptitle : url, 128); g_marks[g_nmarks].t = fs::nowStamp(); ++g_nmarks; }
    saveList("bookmarks.txt", g_marks, g_nmarks);
}

void addHistory(const char* url, const char* ptitle) {
    if (startsCi(url, "about:") || startsCi(url, "data:")) return;
    Mark* h = static_cast<Mark*>(allocBytes(sizeof(Mark) * 301));
    if (!h) return;
    int n = loadList("history.txt", h + 1, 300);

    int k = 1;
    for (int i = 1; i <= n; ++i) if (strcmp(h[i].url, url)) h[k++] = h[i];
    scopy(h[0].url, url, 512); scopy(h[0].title, ptitle && *ptitle ? ptitle : url, 128); h[0].t = fs::nowStamp();
    saveList("history.txt", h, k > 300 ? 300 : k);
    freeBytes(h);
}

void esc(char* out, int cap, const char* s) {
    int k = (int)strlen(out);
    for (; *s && k < cap - 8; ++s) {
        if (*s == '<') { memcpy(out + k, "&lt;", 4); k += 4; }
        else if (*s == '>') { memcpy(out + k, "&gt;", 4); k += 4; }
        else if (*s == '&') { memcpy(out + k, "&amp;", 5); k += 5; }
        else if (*s == '"') { memcpy(out + k, "&quot;", 6); k += 6; }
        else out[k++] = *s;
    }
    out[k] = 0;
}

int findCi(const char* s, int n, const char* q, int from);
struct Engine { const char* name; const char* action; const char* param; };
const Engine ENGINES[] = {
    { "DuckDuckGo", "https://html.duckduckgo.com/html/", "q" },
    { "DuckDuckGo Lite", "https://lite.duckduckgo.com/lite/", "q" },
    { "Google", "https://www.google.com/search", "q" },
    { "Bing", "https://www.bing.com/search", "q" },
    { "Яндекс", "https://yandex.ru/search/", "text" },
};
constexpr int NENGINES = 5;
const Engine& engine() { return ENGINES[iclamp(cfgInt("browser.engine", 0), 0, NENGINES - 1)]; }

const char* UAS[] = {
    "Mozilla/5.0 (YvakOS " YVAK_VERSION "; x86_64) YvakBrowser/" YVAK_VERSION,
    "Mozilla/5.0 (X11; Linux x86_64; rv:128.0) Gecko/20100101 Firefox/128.0",
    "Mozilla/5.0 (Linux; Android 14) AppleWebKit/537.36 (KHTML, like Gecko) Chrome/126.0 Mobile Safari/537.36",
};
const char* UA_NAMES[] = { "ЫвакОС", "Firefox на Linux", "Телефон" };

void applyPrefs() {
    web::setImagesEnabled(cfgInt("browser.images", 1) != 0);
    web::setScriptsEnabled(cfgInt("browser.js", 1) != 0);
    net::http::setUserAgent(UAS[iclamp(cfgInt("browser.ua", 0), 0, 2)]);
}

int hexv(char c) { return c >= '0' && c <= '9' ? c - '0' : (c | 32) >= 'a' && (c | 32) <= 'f' ? (c | 32) - 'a' + 10 : -1; }

// Параметр key из строки запроса url (с раскодированием).
bool qparam(const char* url, const char* key, char* out, int cap) {
    out[0] = 0;
    const char* q = url; while (*q && *q != '?') ++q;
    if (!*q) return false;
    ++q;
    int kl = (int)strlen(key);
    while (*q) {
        const char* e = q; while (*e && *e != '&') ++e;
        if (e - q >= kl && !strncmp(q, key, (usize)kl) && (q[kl] == '=' || q + kl == e)) {
            int k = 0;
            for (const char* c = q + kl + (q[kl] == '=' ? 1 : 0); c < e && k < cap - 1; ++c) {
                if (*c == '+') out[k++] = ' ';
                else if (*c == '%' && c + 2 < e + 1 && hexv(c[1]) >= 0 && hexv(c[2]) >= 0) { out[k++] = (char)(hexv(c[1]) * 16 + hexv(c[2])); c += 2; }
                else out[k++] = *c;
            }
            out[k] = 0;
            return true;
        }
        q = *e ? e + 1 : e;
    }
    return false;
}
int qint(const char* url, const char* key, int def) {
    char b[16];
    if (!qparam(url, key, b, sizeof(b)) || !b[0]) return def;
    int v = 0; bool neg = b[0] == '-';
    for (const char* c = b + (neg ? 1 : 0); *c >= '0' && *c <= '9'; ++c) v = v * 10 + (*c - '0');
    return neg ? -v : v;
}

void numStr(int v, char* out) { char t[12]; int k = 0; do { t[k++] = (char)('0' + v % 10); v /= 10; } while (v); int j = 0; while (k) out[j++] = t[--k]; out[j] = 0; }

void hostOf(const char* u, char* host, int cap) {
    if (startsCi(u, "https://")) u += 8; else if (startsCi(u, "http://")) u += 7;
    if (!strncmp(u, "www.", 4)) u += 4;
    int k = 0; while (u[k] && u[k] != '/' && u[k] != '?' && k < cap - 1) { host[k] = u[k]; ++k; } host[k] = 0;
}

const char* PAGE_CSS =
    "<style>body{margin:0;background:#f6f4ef;color:#1b1f27;font-family:sans-serif}"
    "a{color:#1b1f27}.wrap{max-width:820px;margin:0 auto;padding:32px 24px}"
    "h1{font-size:28px;margin:8px 0 18px 0}h2{font-size:15px;color:#6b7080;margin:28px 0 10px 0}"
    ".search{display:flex;gap:8px;margin:28px 0 8px 0}.search input[type=search]{flex:1;font-size:16px;padding:10px 12px}"
    ".search input[type=submit]{font-size:15px;padding:10px 18px}"
    ".tiles{display:flex;flex-wrap:wrap;gap:10px}"
    ".tile{width:180px;background:#fff;border:1px solid #d9d4c7;border-radius:8px;padding:10px 12px;text-decoration:none}"
    ".tile b{display:block;white-space:nowrap;overflow:hidden}.tile small{display:block;white-space:nowrap;overflow:hidden;color:#6b7080}"
    ".ic{display:inline-block;width:22px;height:22px;line-height:22px;text-align:center;border-radius:5px;background:#24334d;color:#fff;"
    "font-size:12px;font-weight:bold;margin-right:8px}"
    ".row{display:flex;gap:12px;align-items:center;padding:7px 0;border-bottom:1px solid #e6e1d5}.row .tm{color:#8a8f99;width:46px}"
    ".row .main{flex:1;overflow:hidden}.row small{color:#8a8f99}.row .del{color:#b0b4bd;text-decoration:none}"
    ".bar{display:flex;gap:10px;align-items:center;margin-bottom:6px}.bar form{flex:1}.bar input[type=search]{width:100%}"
    ".btn{border:1px solid #c9c3b4;border-radius:6px;padding:5px 10px;text-decoration:none;background:#fff;font-size:14px}"
    ".field{margin:14px 0}.field label{display:block;font-weight:bold;margin-bottom:5px}.field small{color:#6b7080}"
    ".note{color:#6b7080;font-size:13px;margin-top:30px}</style>";

// Ындекс: главная страница для своего движка (образ без слоя Linux). Сцены те же, что у
// страницы WebKit (browser-home.html), только неподвижные: снимки лежат в kernel/assets.
struct HomeScene {
    const char *id, *name, *bg, *card, *line, *text, *dim;
    const char* cardCss;        // полупрозрачная карточка поверх картинки
    int radius;
    bool plate;                 // тёмный фон: логотипу нужна светлая подложка
};
const HomeScene HOME_SCENES[] = {
    { "shop",   "Цех",      "#EDE6D6", "#FAF6EE", "#1B1F27", "#1B1F27", "#676C7A", "#FAF6EE", 12, false },
    { "aurora", "Сияние",   "#06122B", "#142648", "#35507A", "#EAF4FF", "#9DB4D4", "rgba(20,38,72,0.86)", 14, true },
    { "zen",    "Берег",    "#E9E3D6", "#FCF9F2", "#B9B2A3", "#38342C", "#7C7466", "rgba(252,249,242,0.92)", 18, false },
    { "plan",   "Чертёж",   "#1D4E89", "#18457B", "#BFD9F4", "#F2F8FF", "#B4CFEA", "#18457B", 0, true },
    { "wall",   "Мои обои", "#20242C", "#12151C", "#4A4F5A", "#F6F6F4", "#B9BEC8", "rgba(18,21,28,0.84)", 14, true },
};
const HomeScene& homeScene();
struct HomeAcc { const char* color; const char* on; };
const HomeAcc HOME_ACC[] = {
    { "#E04A32", "#FFFFFF" }, { "#3D6FE0", "#FFFFFF" }, { "#F2B42E", "#1B1F27" },
    { "#2E9E6A", "#FFFFFF" }, { "#8E6AE6", "#FFFFFF" }, { "#E86AA6", "#FFFFFF" },
};
constexpr int NHOME_ACC = sizeof(HOME_ACC) / sizeof(HOME_ACC[0]);

bool homeAction(const char* req) {
    char t[16];
    return qparam(req, "scene", t, sizeof(t)) || qparam(req, "acc", t, sizeof(t));
}

void homeCss(char* h, int cap, const HomeScene& b, const HomeAcc& a) {
    auto put = [&](const char* s) { scat(h, s, cap); };
    char rad[8]; numStr(b.radius, rad);
    // Карточка: фон, рамка и скругление сцены.
    auto card = [&]() { put("background:"); put(b.cardCss); put(";border:"); put(b.radius == 12 ? "2px" : "1px"); put(" solid "); put(b.line); put(";border-radius:"); put(rad); put("px;"); };
    put("<style>body{margin:0;background:"); put(b.bg); put(";color:"); put(b.text); put(";font-family:sans-serif}a{color:"); put(b.text); put(";text-decoration:none}");
    put(".scene{min-height:100vh;background-image:url(yvak:home-"); put(b.id); put(");background-size:cover;background-position:center;background-repeat:no-repeat}");
    put(".top{display:flex;gap:8px;align-items:center;padding:16px 22px}.day{flex:1;font-size:15px;color:"); put(b.dim); put("}.day span{"); if (!strcmp(b.id, "wall")) { put("display:inline-block;padding:7px 14px;"); card(); } put("}");
    put(".tool{display:inline-block;padding:7px 14px;font-size:14px;"); card(); put("}");
    put(".wrap{max-width:880px;margin:0 auto;padding:26px 24px 48px 24px}.logo{text-align:center;margin:0 0 28px 0}");
    if (b.plate) { put(".logo span{display:inline-block;background:#F6F1E6;padding:12px 24px;border-radius:"); put(rad); put("px}"); }
    put(".search{display:flex;gap:10px;align-items:center;max-width:680px;margin:0 auto 34px auto;padding:9px;"); card(); put("}");
    put(".search input[type=search]{flex:1;font-size:18px;padding:11px 14px;background:"); put(b.card); put(";color:"); put(b.text); put(";border-color:"); put(b.card); put("}");
    put(".search input[type=submit]{font-size:16px;font-weight:bold;padding:11px 24px;background:"); put(a.color); put(";color:"); put(a.on); put("}");
    put(".tiles{display:flex;flex-wrap:wrap;gap:14px;justify-content:center}.tile{width:124px;padding:14px;"); card(); put("}");
    put(".tile b{display:block;white-space:nowrap;overflow:hidden;margin-top:12px}.tile small{display:block;white-space:nowrap;overflow:hidden;color:"); put(b.dim); put("}");
    put(".ic{width:40px;height:40px;line-height:40px;text-align:center;border-radius:"); put(b.radius ? "10px" : "0"); put(";color:#fff;font-size:19px;font-weight:bold}");
    put(".list{margin:30px 0 0 0;padding:14px 20px;"); card(); put("}.list h2{font-size:16px;margin:0 0 8px 0}");
    put(".row{padding:9px 0;border-top:1px solid "); put(b.line); put("}.row small{color:"); put(b.dim); put("}");
    put(".note{text-align:center}.panel{max-width:680px;margin:0 auto 10px auto;padding:18px 22px;"); card(); put("}");
    put(".sws{display:flex;gap:12px;flex-wrap:wrap;padding:10px 0 18px 0}.sc{padding:9px 16px;border-radius:8px;border:2px solid "); put(b.line); put("}");
    put(".sc.on{background:"); put(a.color); put(";color:"); put(a.on); put("}");
    put(".sw{display:inline-block;width:44px;height:44px;line-height:44px;text-align:center;font-size:22px;font-weight:bold;border-radius:22px;border:2px solid "); put(b.line); put("}");
    put("</style>");
}

// Цвет значка сайта - по адресу, тот же способ, что на странице WebKit.
const char* siteColor(const char* host) {
    static const char* const HUES[] = { "#C8402B", "#2F5FCB", "#A86A0B", "#23795A", "#7350C4", "#B53C78", "#2A7390", "#5B6472" };
    u32 v = 0;
    for (const char* c = host; *c; ++c) v = v * 31 + (u8)*c;
    return HUES[v % 8];
}

void homeTile(char* h, int cap, const char* url, const char* title) {
    char host[80]; hostOf(url, host, sizeof(host));
    const char* name = title && *title ? title : host;
    // Длинный адрес движок не обрезает сам: укорачиваем до ширины плитки.
    char shortHost[80]; scopy(shortHost, host, sizeof(shortHost));
    if (strlen(shortHost) > 18) { int cut = 16; while (cut > 0 && ((u8)shortHost[cut] & 0xC0) == 0x80) --cut; shortHost[cut] = 0; scat(shortHost, "..", sizeof(shortHost)); }
    char letter[4] = "?";
    if (name[0]) { int l = (u8)name[0] >= 0xC0 ? 2 : 1; memcpy(letter, name, (usize)l); letter[l] = 0; if (letter[0] >= 'a' && letter[0] <= 'z') letter[0] -= 32; }
    scat(h, "<a class=tile href=\"", cap); esc(h, cap, url); scat(h, "\"><div class=ic style=\"background:", cap); scat(h, siteColor(host), cap);
    scat(h, "\">", cap); esc(h, cap, letter); scat(h, "</div><b>", cap); esc(h, cap, name); scat(h, "</b><small>", cap); esc(h, cap, shortHost); scat(h, "</small></a>", cap);
}

char* homeHtml(const char* req) {
    char want[16];
    if (qparam(req, "scene", want, sizeof(want))) for (const HomeScene& s : HOME_SCENES) if (!strcmp(want, s.id)) setCfg("browser.homeScene", s.id);
    if (qint(req, "acc", -1) >= 0) setCfgInt("browser.homeAccent", iclamp(qint(req, "acc", 0), 0, NHOME_ACC - 1));
    const HomeScene& scene = homeScene();
    int ai = iclamp(cfgInt("browser.homeAccent", 0), 0, NHOME_ACC - 1);
    bool edit = qint(req, "edit", 0) || homeAction(req);
    loadMarks();
    int cap = 96 * 1024;
    char* h = static_cast<char*>(heap::kmalloc((u64)cap));
    if (!h) return nullptr;
    h[0] = 0;
    const Engine& en = engine();
    scat(h, "<html><head><title>Ындекс</title>", cap);
    homeCss(h, cap, scene, HOME_ACC[ai]);
    scat(h, "</head><body><div class=scene><div class=top><div class=day><span>", cap);
    rtc::DateTime d = rtc::local();
    char num[12]; numStr(d.day, num);
    scat(h, rtc::weekdayName(rtc::weekdayOf(d.year, d.month, d.day)), cap); scat(h, ", ", cap); scat(h, num, cap); scat(h, " ", cap); scat(h, rtc::monthName(d.month), cap);
    scat(h, "</span></div><a class=tool href=\"about:history\">Журнал</a><a class=tool href=\"about:downloads\">Загрузки</a><a class=tool href=\"about:settings\">Настройки</a>", cap);
    scat(h, edit ? "<a class=tool href=\"about:home\">Готово</a></div>" : "<a class=tool href=\"about:home?edit=1\">Оформление</a></div>", cap);
    if (edit) {
        scat(h, "<div class=panel><b>Фон</b><div class=sws>", cap);
        for (const HomeScene& s : HOME_SCENES) {
            scat(h, &s == &scene ? "<a class=\"sc on\" href=\"about:home?scene=" : "<a class=sc href=\"about:home?scene=", cap);
            scat(h, s.id, cap); scat(h, "\">", cap); scat(h, s.name, cap); scat(h, "</a>", cap);
        }
        scat(h, "</div><b>Акцент</b><div class=sws>", cap);
        for (int i = 0; i < NHOME_ACC; ++i) {
            // Ссылка кликается по тексту, поэтому в кружке буква: у невыбранных она цвета фона.
            numStr(i, num);
            scat(h, "<a class=sw style=\"background:", cap); scat(h, HOME_ACC[i].color, cap); scat(h, ";color:", cap); scat(h, i == ai ? HOME_ACC[i].on : HOME_ACC[i].color, cap);
            scat(h, "\" href=\"about:home?acc=", cap); scat(h, num, cap); scat(h, "\">Ы</a>", cap);
        }
        scat(h, "</div></div>", cap);
    }
    scat(h, "<div class=wrap><div class=logo><span><img src=\"yvak:browser-logo\" alt=\"Ындекс\" width=360></span></div><form class=search action=\"", cap);
    scat(h, en.action, cap); scat(h, "\" method=get><input type=search name=\"", cap); scat(h, en.param, cap);
    scat(h, "\" placeholder=\"", cap); scat(h, en.name, cap); scat(h, "\"><input type=submit value=\"Найти\"></form>", cap);
    if (!net::online()) scat(h, "<p class=note>Нет сети</p>", cap);
    scat(h, "<div class=tiles>", cap);
    static const char* const DEF[][2] = { { "https://yvak.ru/", "Ывак Inc." }, { "https://ru.m.wikipedia.org/", "Википедия" },
        { "https://lite.duckduckgo.com/lite/", "DuckDuckGo" }, { "https://news.ycombinator.com/", "Hacker News" }, { "http://68k.news/", "68k.news" } };
    int shown = 0;
    for (; shown < g_nmarks && shown < 10; ++shown) homeTile(h, cap, g_marks[shown].url, g_marks[shown].title);
    for (int i = 0; i < 5 && shown < 5; ++i) if (findMark(DEF[i][0]) < 0) { homeTile(h, cap, DEF[i][0], DEF[i][1]); ++shown; }
    scat(h, "</div>", cap);
    Mark* m = static_cast<Mark*>(allocBytes(sizeof(Mark) * 10));
    if (m) {
        int n = loadList("history.txt", m, 10);
        if (n && cfgInt("browser.homeRecent", 1)) {
            scat(h, "<div class=list><h2>Недавно открывали</h2>", cap);
            for (int i = 0; i < n && i < 6; ++i) {
                char host[80]; hostOf(m[i].url, host, sizeof(host));
                scat(h, "<div class=row><a href=\"", cap); esc(h, cap, m[i].url); scat(h, "\">", cap);
                esc(h, cap, m[i].title); scat(h, "</a> <small>", cap); esc(h, cap, host); scat(h, "</small></div>", cap);
            }
            scat(h, "</div>", cap);
        }
        freeBytes(m);
    }
    scat(h, "</div></div></body></html>", cap);
    return h;
}

void dayTitle(u32 t, char* out, int cap) {
    if (!t) { scopy(out, "Раньше", cap); return; }
    rtc::DateTime d = rtc::localFromEpoch(t);
    rtc::DateTime now = rtc::local();
    u32 nowT = fs::nowStamp();
    rtc::DateTime y = rtc::localFromEpoch(nowT > 86400 ? nowT - 86400 : 0);
    if (d.year == now.year && d.month == now.month && d.day == now.day) { scopy(out, "Сегодня", cap); return; }
    if (d.year == y.year && d.month == y.month && d.day == y.day) { scopy(out, "Вчера", cap); return; }
    char n[8]; numStr(d.day, n);
    scopy(out, n, cap); scat(out, " ", cap); scat(out, rtc::monthName(d.month), cap);
    if (d.year != now.year) { numStr(d.year, n); scat(out, " ", cap); scat(out, n, cap); }
}
bool sameDay(u32 a, u32 b) {
    if (!a || !b) return a == b;
    rtc::DateTime x = rtc::localFromEpoch(a), y = rtc::localFromEpoch(b);
    return x.year == y.year && x.month == y.month && x.day == y.day;
}

char* historyHtml(const char* req) {
    Mark* m = static_cast<Mark*>(allocBytes(sizeof(Mark) * 300));
    if (!m) return nullptr;
    int n = loadList("history.txt", m, 300);
    int del = qint(req, "del", -1);
    char clr[16]; qparam(req, "clear", clr, sizeof(clr));
    if (del >= 0 && del < n) { for (int i = del; i + 1 < n; ++i) m[i] = m[i + 1]; --n; saveList("history.txt", m, n); }
    if (!strcmp(clr, "all")) { n = 0; saveList("history.txt", m, 0); }
    else if (!strcmp(clr, "today")) {
        u32 now = fs::nowStamp(); int k = 0;
        for (int i = 0; i < n; ++i) if (!sameDay(m[i].t, now)) m[k++] = m[i];
        n = k; saveList("history.txt", m, n);
    }
    char q[200]; qparam(req, "q", q, sizeof(q));
    int cap = 192 * 1024;
    char* h = static_cast<char*>(heap::kmalloc((u64)cap));
    if (!h) { freeBytes(m); return nullptr; }
    h[0] = 0;
    scat(h, "<html><head><title>Журнал</title>", cap);
    scat(h, PAGE_CSS, cap);
    scat(h, "</head><body><div class=wrap><h1>Журнал</h1><div class=bar><form action=\"about:history\" method=get>"
            "<input type=search name=q placeholder=\"Искать в журнале\" value=\"", cap);
    esc(h, cap, q);
    scat(h, "\"></form><a class=btn href=\"about:history?clear=today\">Удалить за сегодня</a>"
            "<a class=btn href=\"about:history?clear=all\">Очистить всё</a></div>", cap);
    int shown = 0;
    u32 lastDay = 1;
    for (int i = 0; i < n && (int)strlen(h) < cap - 4096; ++i) {
        if (q[0] && findCi(m[i].title, (int)strlen(m[i].title), q, 0) < 0 && findCi(m[i].url, (int)strlen(m[i].url), q, 0) < 0) continue;
        if (!shown || !sameDay(m[i].t, lastDay)) {
            char dt[48]; dayTitle(m[i].t, dt, sizeof(dt));
            scat(h, "<h2>", cap); esc(h, cap, dt); scat(h, "</h2>", cap);
            lastDay = m[i].t;
        }
        ++shown;
        char tm[8] = "";
        if (m[i].t) { rtc::DateTime d = rtc::localFromEpoch(m[i].t); tm[0] = (char)('0' + d.hour / 10); tm[1] = (char)('0' + d.hour % 10); tm[2] = ':'; tm[3] = (char)('0' + d.minute / 10); tm[4] = (char)('0' + d.minute % 10); tm[5] = 0; }
        char host[80]; hostOf(m[i].url, host, sizeof(host));
        char idx[12]; numStr(i, idx);
        scat(h, "<div class=row><span class=tm>", cap); scat(h, tm, cap); scat(h, "</span><div class=main><a href=\"", cap);
        esc(h, cap, m[i].url); scat(h, "\">", cap); esc(h, cap, m[i].title); scat(h, "</a> <small>", cap); esc(h, cap, host);
        scat(h, "</small></div><a class=del title=\"Удалить\" href=\"about:history?del=", cap); scat(h, idx, cap);
        if (q[0]) { char qe[600]; urlEncode(q, qe, sizeof(qe), true); scat(h, "&q=", cap); scat(h, qe, cap); }
        scat(h, "\">×</a></div>", cap);
    }
    if (!shown) scat(h, q[0] ? "<p>Ничего не нашлось.</p>" : "<p>Журнал пуст.</p>", cap);
    scat(h, "</div></body></html>", cap);
    freeBytes(m);
    return h;
}

void addDownload(const char* path, const char* from) {
    Mark* m = static_cast<Mark*>(allocBytes(sizeof(Mark) * 101));
    if (!m) return;
    int n = loadList("downloads.txt", m + 1, 100);
    scopy(m[0].url, path, 512); scopy(m[0].title, from, 128); m[0].t = fs::nowStamp();
    saveList("downloads.txt", m, n + 1);
    freeBytes(m);
}

char* downloadsHtml(const char* req) {
    Mark* m = static_cast<Mark*>(allocBytes(sizeof(Mark) * 100));
    if (!m) return nullptr;
    int n = loadList("downloads.txt", m, 100);
    int del = qint(req, "del", -1);
    char clr[16]; qparam(req, "clear", clr, sizeof(clr));
    if (del >= 0 && del < n) { for (int i = del; i + 1 < n; ++i) m[i] = m[i + 1]; --n; saveList("downloads.txt", m, n); }
    if (!strcmp(clr, "all")) { n = 0; saveList("downloads.txt", m, 0); }
    int cap = 96 * 1024;
    char* h = static_cast<char*>(heap::kmalloc((u64)cap));
    if (!h) { freeBytes(m); return nullptr; }
    h[0] = 0;
    scat(h, "<html><head><title>Загрузки</title>", cap);
    scat(h, PAGE_CSS, cap);
    char dirp[256]; fs::pathOf(userDir("Загрузки"), dirp, sizeof(dirp));
    scat(h, "</head><body><div class=wrap><h1>Загрузки</h1><div class=bar><span style=\"flex:1;color:#6b7080\">Папка: ", cap);
    esc(h, cap, dirp);
    scat(h, "</span><a class=btn href=\"show:", cap); esc(h, cap, dirp); scat(h, "\">Открыть папку</a>", cap);
    scat(h, "<a class=btn href=\"about:downloads?clear=all\">Очистить список</a></div>", cap);
    for (int i = 0; i < n && (int)strlen(h) < cap - 4096; ++i) {
        fs::Node* f = fs::resolve(m[i].url, nullptr);
        const char* name = m[i].url; for (const char* c = m[i].url; *c; ++c) if (*c == '/') name = c + 1;
        char sz[32] = "файл удалён"; if (f) sizeText(fs::sizeOf(f), sz);
        char dt[24] = ""; if (m[i].t) dateText(m[i].t, dt, true);
        char host[80]; hostOf(m[i].title, host, sizeof(host));
        char idx[12]; numStr(i, idx);
        char dir[512]; scopy(dir, m[i].url, sizeof(dir)); { int l = (int)strlen(dir); while (l > 0 && dir[l - 1] != '/') --l; if (l > 1) dir[l - 1] = 0; }
        scat(h, "<div class=row><div class=main>", cap);
        if (f) { scat(h, "<a href=\"open:", cap); esc(h, cap, m[i].url); scat(h, "\"><b>", cap); esc(h, cap, name); scat(h, "</b></a>", cap); }
        else { scat(h, "<b>", cap); esc(h, cap, name); scat(h, "</b>", cap); }
        scat(h, "<br><small>", cap); esc(h, cap, sz); scat(h, ", ", cap); esc(h, cap, host); scat(h, ", ", cap); esc(h, cap, dt); scat(h, "</small></div>", cap);
        if (f) { scat(h, "<a class=btn href=\"show:", cap); esc(h, cap, dir); scat(h, "\">В папке</a>", cap); }
        scat(h, "<a class=del title=\"Убрать из списка\" href=\"about:downloads?del=", cap); scat(h, idx, cap); scat(h, "\">×</a></div>", cap);
    }
    if (!n) scat(h, "<p>Загрузок нет.</p>", cap);
    scat(h, "</div></body></html>", cap);
    freeBytes(m);
    return h;
}

void option(char* h, int cap, int value, const char* text, int cur) {
    char v[8]; numStr(value, v);
    scat(h, "<option value=\"", cap); scat(h, v, cap); scat(h, value == cur ? "\" selected>" : "\">", cap); esc(h, cap, text); scat(h, "</option>", cap);
}

char* settingsHtml(const char* req) {
    char msg[64] = "";
    if (qint(req, "save", 0)) {
        char hp[512]; qparam(req, "home", hp, sizeof(hp));
        setCfg("browser.home", hp);
        setCfgInt("browser.engine", iclamp(qint(req, "engine", 0), 0, NENGINES - 1));
        setCfgInt("browser.images", qparam(req, "images", msg, sizeof(msg)) ? 1 : 0);
        setCfgInt("browser.js", qparam(req, "js", msg, sizeof(msg)) ? 1 : 0);
        setCfgInt("browser.zoom", iclamp(qint(req, "zoom", 100), 30, 300));
        setCfgInt("browser.ua", iclamp(qint(req, "ua", 0), 0, 2));
        applyPrefs();
        scopy(msg, "Сохранено.", sizeof(msg));
    }
    char what[16]; qparam(req, "clear", what, sizeof(what));
    if (!strcmp(what, "cookies")) { net::http::cookiesClear(); scopy(msg, "Cookies удалены.", sizeof(msg)); }
    if (!strcmp(what, "history")) { saveList("history.txt", nullptr, 0); scopy(msg, "Журнал очищен.", sizeof(msg)); }
    int cap = 48 * 1024;
    char* h = static_cast<char*>(heap::kmalloc((u64)cap));
    if (!h) return nullptr;
    h[0] = 0;
    scat(h, "<html><head><title>Настройки браузера</title>", cap);
    scat(h, PAGE_CSS, cap);
    scat(h, "</head><body><div class=wrap><h1>Настройки браузера</h1>", cap);
    if (msg[0]) { scat(h, "<p><b>", cap); esc(h, cap, msg); scat(h, "</b></p>", cap); }
    scat(h, "<form action=\"about:settings\" method=get><input type=hidden name=save value=1>", cap);
    scat(h, "<div class=field><label>Домашняя страница</label><input type=text name=home size=50 value=\"", cap);
    esc(h, cap, cfg("browser.home", "")); scat(h, "\"><br><small>Пусто: новая вкладка.</small></div>", cap);
    scat(h, "<div class=field><label>Поиск</label><select name=engine>", cap);
    int ce = iclamp(cfgInt("browser.engine", 0), 0, NENGINES - 1);
    for (int i = 0; i < NENGINES; ++i) option(h, cap, i, ENGINES[i].name, ce);
    scat(h, "</select></div><div class=field><label>Масштаб по умолчанию</label><select name=zoom>", cap);
    static const int Z[] = { 67, 80, 90, 100, 110, 125, 150, 175, 200 };
    int cz = cfgInt("browser.zoom", 100);
    for (int z : Z) { char t[8]; numStr(z, t); scat(t, "%", sizeof(t)); option(h, cap, z, t, cz); }
    scat(h, "</select></div><div class=field><label>Представляться сайтам как</label><select name=ua>", cap);
    int cu = iclamp(cfgInt("browser.ua", 0), 0, 2);
    for (int i = 0; i < 3; ++i) option(h, cap, i, UA_NAMES[i], cu);
    scat(h, "</select></div><div class=field><label><input type=checkbox name=images", cap);
    if (cfgInt("browser.images", 1)) scat(h, " checked", cap);
    scat(h, "> Загружать картинки</label></div><div class=field><label><input type=checkbox name=js", cap);
    if (cfgInt("browser.js", 1)) scat(h, " checked", cap);
    scat(h, "> Выполнять JavaScript</label></div><input type=submit value=\"Сохранить\"></form>", cap);
    scat(h, "<h2>Данные</h2><div class=bar><a class=btn href=\"about:settings?clear=cookies\">Удалить cookies</a>"
            "<a class=btn href=\"about:settings?clear=history\">Очистить журнал</a>"
            "<a class=btn href=\"about:downloads\">Загрузки</a></div></div></body></html>", cap);
    return h;
}

void normalizeInput(const char* in, char* out, int cap) {
    while (*in == ' ') ++in;
    char t[2048]; scopy(t, in, sizeof(t));
    int l = (int)strlen(t); while (l && t[l - 1] == ' ') t[--l] = 0;
    if (!l) { scopy(out, HOME, cap); return; }
    if (startsCi(t, "http://") || startsCi(t, "https://") || startsCi(t, "about:") || startsCi(t, "file:") || startsCi(t, "data:")) { scopy(out, t, cap); return; }
    if (t[0] == '/') { scopy(out, "file://", cap); scat(out, t, cap); return; }
    bool space = false, dot = false;
    for (int i = 0; i < l; ++i) { if (t[i] == ' ') space = true; if (t[i] == '.' || t[i] == ':') dot = true; }
    if (startsCi(t, "localhost")) dot = true;
    if (space || !dot) {
        char q[1500]; urlEncode(t, q, sizeof(q), true);
        const Engine& en = engine();
        scopy(out, en.action, cap); scat(out, "?", cap); scat(out, en.param, cap); scat(out, "=", cap);
        scat(out, q, cap);
        return;
    }
    scopy(out, "https://", cap);
    scat(out, t, cap);
}

u32 foldCp(u32 c) {
    if (c >= 'A' && c <= 'Z') return c + 32;
    if (c >= 0x410 && c <= 0x42F) return c + 0x20;
    if (c == 0x401) return 0x451;
    return c;
}
int findCi(const char* s, int n, const char* q, int from) {
    int ql = (int)strlen(q);
    if (!ql) return -1;
    for (int i = from; i + ql <= n; i = ui::utf8Next(s, n, i)) {
        int a = i, b = 0;
        while (b < ql && a < n) {
            u32 c1, c2;
            int l1 = ui::utf8Decode(s + a, n - a, c1), l2 = ui::utf8Decode(q + b, ql - b, c2);
            if (foldCp(c1) != foldCp(c2)) break;
            a += l1; b += l2;
        }
        if (b >= ql) return i;
    }
    return -1;
}

struct HEnt { char url[1024]; int sy; };
struct TPos { int item = -1, off = 0; };

struct TabState {
    Loader* ld = nullptr;
    Page* page = nullptr;
    web::Layout lay;
    bool needLayout = true;
    int layW = 0;
    int sy = 0, sx = 0;
    ScrollBar sb;
    int findItem = -1, findOff = 0;
    char url[2048] = {};
    char anchor[256] = {};
    HEnt* hist = nullptr;
    int hn = 0, hpos = -1;
    int restoreY = -1;
    Node* hoverLink = nullptr;
    Node* focusCtl = nullptr;
    TPos selA, selB;
    bool selecting = false, selMoved = false;
    Node* pressLink = nullptr;
    int pressX = 0, pressY = 0;
    int caret = 0;
    char status[600] = {};
    u32 seenImg = 0;
    u64 lastImgLayout = 0;
    u64 loadT0 = 0;
    u64 refreshAt = 0;
    char refreshUrl[1024] = {};
    bool secure = false;
    bool wasLoading = false;
    bool httpFallback = false;
    char ptitle[128] = {};
    u64 tailGuard = 0;      // без хвостового выравнивания: поля Browser не попадут внутрь при memcpy
};

constexpr int MAX_TABS = 12;
constexpr int TAB_H = 36;

class Browser;
Browser* g_last = nullptr;

class Browser : public Form, public TabState {
public:
    int zoom = 100;
    Button *bBack, *bFwd, *bReload, *bHome, *bStar, *bMenu;
    TextField* addr;
    TextField* fFind;
    Button* bFindClose;
    Label* findInfo;
    bool findOpen = false;
    TabState* tabs = nullptr;
    int ntab = 0, cur = 0;
    // Сохранения картинок идут своими загрузчиками: открытая страница и история не трогаются.
    static constexpr int MAX_SAVES = 4;
    Loader* saves[MAX_SAVES] = {};
    bool split = false, rightSide = false;
    int peer = -1;
    Rect tabR[MAX_TABS], tabX[MAX_TABS], tabPlus;
    int tabHover = -1;

    Browser(const char* start) : Form("Ындекс", 1120, 760) {
        minW = 480; minH = 320;
        setIcon("app-browser");
        Browser* self = this;
        auto tool = [&](const char* icon) { return add(new Button("", BTN_ICON, icon)); };
        bBack = tool("arrow-left");     bBack->onClick = [self]() { self->go(-1); };
        bFwd = tool("arrow-right");     bFwd->onClick = [self]() { self->go(1); };
        bReload = tool("rotate-cw");    bReload->onClick = [self]() { self->reloadOrStop(); };
        bHome = tool("house");          bHome->onClick = [self]() { self->open(homeUrl(), true); };
        addr = add(new TextField("Адрес или поиск"));
        scopy(addr->icon, "globe", 32);
        addr->onEnter = [self]() {
            char u[2048]; normalizeInput(self->addr->value(), u, sizeof(u));
            bool typedScheme = false; for (const char* c = self->addr->value(); *c; ++c) if (c[0] == ':' && c[1] == '/') typedScheme = true;
            self->open(u, true);
            self->httpFallback = !typedScheme && startsCi(u, "https://") && !startsCi(u, "https://html.duckduckgo.com");
            self->setFocus(nullptr);
        };
        bStar = tool("star");           bStar->onClick = [self]() { self->bookmark(); };
        bMenu = tool("ellipsis-vertical"); bMenu->onClick = [self]() { self->menu(); };
        fFind = add(new TextField("Найти на странице"));
        scopy(fFind->icon, "search", 32);
        fFind->onChange = [self]() { self->findItem = -1; self->findNext(true); };
        fFind->onEnter = [self]() { self->findNext(false); };
        bFindClose = add(new Button("", BTN_ICON, "x"));
        bFindClose->onClick = [self]() { self->toggleFind(false); };
        findInfo = add(new Label("", fonts().small));
        findInfo->role = 1;
        toggleFind(false);
        applyPrefs();
        tabs = static_cast<TabState*>(allocBytes(sizeof(TabState) * MAX_TABS));
        initState(*this);
        ntab = 1; cur = 0;
        zoom = cfgInt("browser.zoom", 100);
        setTimer(60);
        g_last = this;
        open(start && *start ? start : homeUrl(), true);
    }

    ~Browser() override {
        if (g_last == this) g_last = nullptr;
        saveCur();
        for (int i = 0; i < ntab; ++i) freeState(tabs[i]);
        for (Loader*& s : saves) if (s) { loaderClose(s); s = nullptr; }
        memset(static_cast<TabState*>(this), 0, sizeof(TabState));
        if (tabs) freeBytes(tabs);
    }

    static void initState(TabState& t) {
        memset(&t, 0, sizeof(TabState));
        t.needLayout = true; t.findItem = -1; t.hpos = -1; t.restoreY = -1;
        t.selA = TPos{}; t.selB = TPos{};
        t.lay.bg = 0xFFFFFFFF; t.lay.anchorY = -1;
        t.hist = static_cast<HEnt*>(allocBytes(sizeof(HEnt) * HIST));
        t.ld = loaderNew();
    }
    static void freeState(TabState& t) {
        if (t.ld) loaderClose(t.ld);
        pageRelease(t.page);
        layoutFree(t.lay);
        if (t.hist) freeBytes(t.hist);
        memset(&t, 0, sizeof(TabState));
    }
    void saveCur() { memcpy(&tabs[cur], static_cast<TabState*>(this), sizeof(TabState)); }
    void loadTab(int i) { memcpy(static_cast<TabState*>(this), &tabs[i], sizeof(TabState)); cur = i; }

    // Переключиться на вкладку i (без перерисовки интерфейса).
    void swapTo(int i) { if (i == cur) return; saveCur(); loadTab(i); }

    void syncUi() {
        addr->setText(startsCi(url, "about:home") ? "" : url);
        scopy(addr->icon, secure ? "lock-keyhole" : "globe", 32);
        setTitle(ptitle[0] ? ptitle : "Ындекс");
        needLayout = true;
        updateButtons();
        layout();
        invalidate();
    }

    void selectTab(int i) {
        if (i < 0 || i >= ntab || i == cur) return;
        if (split && i == peer) { peer = cur; rightSide = !rightSide; }
        swapTo(i);
        syncUi();
    }

    bool sessionItem(int i, char* out, int cap) override { if (i >= ntab) return false; scopy(out, i == cur ? url : tabs[i].url, cap); return true; }
    int sessionCurrent() override { return cur; }
    void sessionOpen(const char* item) override { newTab(item, true); }
    void sessionSelect(int i) override { selectTab(i); }
    void newTab(const char* u, bool background) {
        if (ntab >= MAX_TABS) { notify("Ындекс", "Слишком много вкладок.", "app-browser", N_WARN); return; }
        saveCur();
        int i = ntab++;
        initState(tabs[i]);
        int back = cur;
        loadTab(i);
        open(u && *u ? u : homeUrl(), true);
        if (background) { saveCur(); loadTab(back); syncUi(); }
        else syncUi();
    }

    void closeTab(int i) {
        if (ntab <= 1) { close(); return; }
        saveCur();
        freeState(tabs[i]);
        for (int k = i + 1; k < ntab; ++k) memcpy(&tabs[k - 1], &tabs[k], sizeof(TabState));
        --ntab;
        auto fix = [&](int x) { return x > i ? x - 1 : x; };
        int ncur = cur == i ? imin(i, ntab - 1) : fix(cur);
        if (split) {
            if (peer == i || cur == i) { split = false; peer = -1; rightSide = false; }
            else peer = fix(peer);
        }
        if (split && ncur == peer) { split = false; peer = -1; rightSide = false; }
        loadTab(ncur);
        syncUi();
    }

    void toggleSplit() {
        if (split) { split = false; peer = -1; rightSide = false; syncUi(); return; }
        if (ntab < 2) newTab(HOME, true);
        peer = cur + 1 < ntab ? cur + 1 : cur - 1;
        split = true; rightSide = false;
        syncUi();
        Browser* self = this;
        withTab(peer, [self]() { self->needLayout = true; });
    }

    // Выполнить f над вкладкой i, будто она активная, и вернуться.
    template <class F> void withTab(int i, F f) {
        if (i == cur) { f(); return; }
        int back = cur;
        bool side = rightSide;
        swapTo(i);
        if (split && i == peer) rightSide = !side;
        f();
        swapTo(back);
        rightSide = side;
    }

    static const char* homeUrl() { const char* h = cfg("browser.home", ""); return h[0] ? h : HOME; }

    Color background() const override { return lay.bg; }

    int topH() const { return TAB_H + TOOL_H + (findOpen ? 48 : 0); }
    Rect paneRect(bool right) const {
        int top = topH(), h = imax(clientH() - top, 0);
        if (!split) return Rect(0, top, clientW(), h);
        int half = (clientW() - 4) / 2;
        return right ? Rect(half + 4, top, clientW() - half - 4, h) : Rect(0, top, half, h);
    }
    Rect view() const { return paneRect(split && rightSide); }

    void layout() override {
        int w = clientW();
        int x = 10;
        int ty = TAB_H;
        bBack->r = Rect(x, ty + 9, 38, 38); x += 40;
        bFwd->r = Rect(x, ty + 9, 38, 38); x += 40;
        bReload->r = Rect(x, ty + 9, 38, 38); x += 40;
        bHome->r = Rect(x, ty + 9, 38, 38); x += 46;
        bMenu->r = Rect(w - 10 - 38, ty + 9, 38, 38);
        bStar->r = Rect(w - 10 - 38 - 40, ty + 9, 38, 38);
        addr->r = Rect(x, ty + 8, imax(w - x - 100, 80), 40);
        if (findOpen) {
            fFind->r = Rect(10, ty + TOOL_H + 4, 320, 38);
            findInfo->r = Rect(340, ty + TOOL_H + 4, imax(w - 400, 10), 38);
            bFindClose->r = Rect(w - 10 - 36, ty + TOOL_H + 5, 36, 36);
        }
        Rect v = view();
        sb.track = Rect(v.right() - 12, v.y, 12, v.h);
        if (v.w - 12 != layW) needLayout = true;
        invalidate();
    }

    void toggleFind(bool on) {
        findOpen = on;
        fFind->visible = bFindClose->visible = findInfo->visible = on;
        findItem = -1;
        layout();
        if (on) { setFocus(fFind); fFind->selectAll(); }
        else setFocus(nullptr);
    }

    int vwCss() const { return imax((view().w - 12) * 100 / imax(zoom, 25), 200); }

    void open(const char* u, bool push) {
        const char* hash = nullptr;
        for (const char* p = u; *p; ++p) if (*p == '#') { hash = p; break; }
        scopy(anchor, hash ? hash + 1 : "", sizeof(anchor));
        if (hash && page && !strncmpSame(u, url, (int)(hash - u))) {
            scopy(url, u, sizeof(url));
            addr->setText(url);
            if (push) pushHist(u);
            needLayout = true;
            restoreY = -2;
            invalidate();
            return;
        }
        if (push) pushHist(u);
        scopy(url, u, sizeof(url));
        scopy(ptitle, startsCi(u, "about:home") ? "Новая вкладка" : u, sizeof(ptitle));
        addr->setText(startsCi(u, "about:home") ? "" : u);
        focusCtl = nullptr;
        hoverLink = nullptr;
        refreshAt = 0;
        loadT0 = wm::nowMs();
        if (startsCi(u, "about:home") || !strcmp(u, "about:blank") || !strcmp(u, "about:newtab")) {
            char* h = homeHtml(u);
            // Выбор цвета сразу применён, в адресе остаётся только открытая панель.
            const char* shown = homeAction(u) || qint(u, "edit", 0) ? "about:home?edit=1" : "about:home";
            if (homeAction(u)) { scopy(url, shown, sizeof(url)); if (hist && hpos >= 0) scopy(hist[hpos].url, shown, sizeof(hist[hpos].url)); }
            if (h) { navigateHtml(ld, shown, h, vwCss()); heap::kfree(h); }
        } else if (startsCi(u, "about:history") || startsCi(u, "about:downloads") || startsCi(u, "about:settings")) {
            bool hi = startsCi(u, "about:history"), dl = startsCi(u, "about:downloads");
            const char* base = hi ? "about:history" : dl ? "about:downloads" : "about:settings";
            char* h = hi ? historyHtml(u) : dl ? downloadsHtml(u) : settingsHtml(u);
            // Действия (удалить, очистить, сохранить) не оставляем в адресе: обновление их не повторит.
            char tmp[8];
            bool act = qparam(u, "del", tmp, sizeof(tmp)) || qparam(u, "clear", tmp, sizeof(tmp)) || qparam(u, "save", tmp, sizeof(tmp));
            if (act) { scopy(url, base, sizeof(url)); if (hist && hpos >= 0) scopy(hist[hpos].url, base, sizeof(hist[hpos].url)); }
            if (h) { navigateHtml(ld, act ? base : u, h, vwCss()); heap::kfree(h); }
        } else navigate(ld, u, nullptr, vwCss());
        updateButtons();
        invalidate();
    }

    static bool strncmpSame(const char* a, const char* b, int n) {
        int i = 0;
        for (; i < n; ++i) if (a[i] != b[i]) return true;
        return !(b[i] == 0 || b[i] == '#');
    }

    void post(const char* action, const char* data) {
        pushHist(action);
        scopy(url, action, sizeof(url));
        addr->setText(action);
        focusCtl = nullptr;
        loadT0 = wm::nowMs();
        navigate(ld, action, data, vwCss());
        updateButtons();
    }

    void pushHist(const char* u) {
        if (!hist) return;
        if (hpos >= 0 && hpos < hn && !strcmp(hist[hpos].url, u)) return;
        if (hpos >= 0 && hpos < hn) hist[hpos].sy = sy;
        hn = hpos + 1;
        if (hn >= HIST) { for (int i = 1; i < hn; ++i) hist[i - 1] = hist[i]; --hn; }
        scopy(hist[hn].url, u, sizeof(hist[hn].url));
        hist[hn].sy = 0;
        hpos = hn++;
    }

    void go(int d) {
        if (!hist) return;
        int np = hpos + d;
        if (np < 0 || np >= hn) return;
        if (hpos >= 0) hist[hpos].sy = sy;
        hpos = np;
        restoreY = hist[np].sy;
        open(hist[np].url, false);
        restoreY = hist[np].sy;
        updateButtons();
    }

    void reloadOrStop() {
        if (loading(ld)) { stopLoading(); return; }
        restoreY = sy;
        open(url, false);
    }

    void stopLoading() {
        ld->done = ld->want;
        updateButtons();
        invalidate();
    }

    void updateButtons() {
        bBack->enabled = hpos > 0;
        bFwd->enabled = hpos >= 0 && hpos < hn - 1;
        scopy(bReload->icon, loading(ld) ? "x" : "rotate-cw", 32);
        bStar->checked = findMark(url) >= 0;
        bBack->invalidate(); bFwd->invalidate(); bReload->invalidate(); bStar->invalidate();
    }

    void bookmark() {
        if (startsCi(url, "about:")) return;
        bool had = findMark(url) >= 0;
        toggleMark(url, page && page->title[0] ? page->title : url);
        notify(had ? "Закладка убрана" : "Закладка добавлена", page && page->title[0] ? page->title : url, "star");
        updateButtons();
    }

    void setZoom(int z) {
        zoom = iclamp(z, 30, 300);
        setCfgInt("browser.zoom", zoom);
        needLayout = true;
        invalidate();
    }
    void zoomStep(int d) {
        static const int Z[] = { 30, 50, 67, 80, 90, 100, 110, 125, 150, 175, 200, 250, 300 };
        if (d == 0) { setZoom(100); return; }
        int i = 0; while (i < 12 && Z[i] < zoom) ++i;
        if (d > 0) { while (i < 12 && Z[i] <= zoom) ++i; setZoom(Z[i]); }
        else { while (i > 0 && Z[i] >= zoom) --i; setZoom(Z[i]); }
    }

    void menu() {
        Point p = toScreen(bMenu->r.x, bMenu->r.bottom() + 4);
        char zl[48];
        scopy(zl, "Масштаб: ", 48);
        char n[8]; int z = zoom, k = 0; char t[8]; do { t[k++] = (char)('0' + z % 10); z /= 10; } while (z); int j = 0; while (k) n[j++] = t[--k]; n[j] = 0;
        scat(zl, n, 48); scat(zl, "%", 48);
        MenuItem items[] = {
            { "Новая вкладка", "plus", "Ctrl+T", 9, false, false },
            { "Новое окно", "app-window", "Ctrl+N", 1, false, false },
            { split ? "Одна вкладка" : "Две вкладки рядом", "columns-2", nullptr, 10, false, false },
            { nullptr, nullptr, nullptr, 0, false, false },
            { "Крупнее", "zoom-in", "Ctrl++", 2, false, false },
            { "Мельче", "zoom-out", "Ctrl+-", 3, false, false },
            { zl, "scaling", "Ctrl+0", 4, false, false },
            { nullptr, nullptr, nullptr, 0, false, false },
            { "Найти на странице", "search", "Ctrl+F", 5, false, false },
            { "Журнал", "history", "Ctrl+H", 6, false, false },
            { "Загрузки", "download", "Ctrl+J", 11, false, false },
            { "Настройки браузера", "settings", nullptr, 12, false, false },
            { "Сохранить страницу", "save", "Ctrl+S", 7, !page || !page->root, false },
            { "Копировать адрес", "copy", nullptr, 8, false, false },
        };
        Browser* self = this;
        showMenu(this, p.x - 200, p.y, items, sizeof(items) / sizeof(items[0]), [self](int id) { self->menuPick(id); }, 240);
    }

    void menuPick(int id) {
        switch (id) {
            case 1: launch("browser", HOME); break;
            case 2: zoomStep(1); break;
            case 3: zoomStep(-1); break;
            case 4: zoomStep(0); break;
            case 5: toggleFind(true); break;
            case 6: open("about:history", true); break;
            case 7: savePage(); break;
            case 8: clipboard::set(url, (int)strlen(url)); break;
            case 9: newTab(HOME, false); break;
            case 10: toggleSplit(); break;
            case 11: open("about:downloads", true); break;
            case 12: open("about:settings", true); break;
        }
    }

    void savePage() {
        if (!page) return;

        int cap = 1 << 20;
        char* buf = static_cast<char*>(allocBytes((u64)cap));
        if (!buf) return;
        int k = 0;
        int lastY = -100000;
        for (int i = 0; i < lay.n && k < cap - 600; ++i) {
            const Item& it = lay.items[i];
            if (it.kind != IT_TEXT) continue;
            if (it.y > lastY + 2) { if (k) buf[k++] = '\n'; }
            else if (k && buf[k - 1] != '\n') buf[k++] = ' ';
            lastY = it.y;
            int l = imin(it.len, cap - 600 - k);
            memcpy(buf + k, it.text, (usize)l); k += l;
        }
        fs::Node* dir = userDir("Загрузки");
        char nm[160];
        scopy(nm, page->title[0] ? page->title : "страница", 100);
        for (char* p = nm; *p; ++p) if (*p == '/' || *p == '\\' || *p == ':') *p = '_';
        char fn[200];
        fs::uniqueName(dir, nm, ".txt", fn, sizeof(fn));
        if (dir && writeAll(dir, fn, buf, k)) notify("Страница сохранена", fn, "save", N_OK);
        freeBytes(buf);
    }

    void onTimer() override {
        Form::onTimer();
        for (int i = 0; i < ntab; ++i) if (i != cur) { bool vis = split && i == peer; withTab(i, [this, vis]() { tick(false, vis); }); }
        tick(true, true);
        tickSaves();
        if (pendingOpen[0]) { char u[2048]; scopy(u, pendingOpen, sizeof(u)); pendingOpen[0] = 0; newTab(u, false); }
    }

    void tick(bool active, bool visible) {
        if (Page* p = takeResult(ld)) {
            if (p->download) { saveDownload(p, active); pageRelease(p); }
            else if (httpFallback && p->error[0] && startsCi(url, "https://")) {
                // Адрес набрали без схемы и по HTTPS не открылось - пробуем HTTP.
                httpFallback = false;
                pageRelease(p);
                char u2[2048]; scopy(u2, "http://", sizeof(u2)); scat(u2, url + 8, sizeof(u2));
                open(u2, false);
                return;
            } else {
                httpFallback = false;
                pageRelease(page);
                page = p;
                scopy(url, p->url[0] ? p->url : url, sizeof(url));
                if (anchor[0]) { scat(url, "#", sizeof(url)); scat(url, anchor, sizeof(url)); }
                if (active && !startsCi(url, "about:home")) addr->setText(url);
                if (hpos >= 0 && hist) scopy(hist[hpos].url, url, sizeof(hist[hpos].url));
                scopy(ptitle, p->title[0] ? p->title : (startsCi(url, "about:") ? "Новая вкладка" : url), sizeof(ptitle));
                if (active) setTitle(ptitle);
                secure = startsCi(url, "https://");
                if (active) scopy(addr->icon, secure ? "lock-keyhole" : "globe", 32);
                seenImg = p->imgVersion;
                focusCtl = nullptr; hoverLink = nullptr;
                needLayout = true;
                if (restoreY == -1) sy = 0;
                if (anchor[0] && restoreY < 0) restoreY = -2;
                sx = 0;
                findItem = -1;
                if (p->refresh[0] && p->refreshSec >= 0 && p->refreshSec <= 30 && strcmp(p->refresh, url)) {
                    refreshAt = wm::nowMs() + (u64)p->refreshSec * 1000;
                    scopy(refreshUrl, p->refresh, sizeof(refreshUrl));
                }
                if (!p->error[0]) addHistory(url, p->title);
            }
            if (active) updateButtons();
            invalidate();
        }
        if (page && js::active(page)) scriptTick(active);
        if (page && page->imgVersion != seenImg) {
            u64 now = wm::nowMs();
            if (now - lastImgLayout > 350 || !ld->current) {
                seenImg = page->imgVersion;
                lastImgLayout = now;
                if (lay.needImages) needLayout = true;
                invalidate();
            }
        }
        if (refreshAt && wm::nowMs() >= refreshAt) { refreshAt = 0; open(refreshUrl, true); }
        bool l = loading(ld);
        if (l && active) invalidate(Rect(0, TAB_H + TOOL_H - 3, clientW(), 3));
        if (l != wasLoading) { wasLoading = l; if (active) updateButtons(); invalidate(Rect(0, 0, clientW(), TAB_H)); if (visible) invalidate(); }
        if (active && focusCtl && focused()) invalidate(ctlRect());
        (void)visible;
    }

    // Ctrl+Shift+D: крупные залитые блоки страницы в журнал ядра. Нужен, чтобы понять,
    // чей фон лёг поверх текста: на карте и в QEMU мышью элементы не потрогать.
    void dumpBoxes() {
        constexpr int MIN_AREA = 8000;
        int shown = 0;
        klog::f("браузер: блоки %s, ширина %d\n", url, lay.width);
        for (int i = 0; i < lay.n && shown < 60; ++i) {
            const Item& it = lay.items[i];
            if (it.kind != IT_BOX || !(it.bg >> 24) || it.w * it.h < MIN_AREA || !it.node) continue;
            const Node* n = it.node;
            int under = 0;
            for (int k = 0; k < i; ++k) {
                const Item& t = lay.items[k];
                if (t.kind == IT_TEXT && t.layer <= it.layer && t.x < it.x + it.w && t.x + t.w > it.x && t.y < it.y + it.h && t.y + t.h > it.y) ++under;
            }
            const Style* st = n->style;
            klog::f("  #%d %s id=%s cls=%s %s xywh %d %d %d %d слой %u фон %08x поз %d disp %d текста под ним %d\n", i, tagName(n->tag), n->id ? n->id : "-",
                    n->nclasses ? n->classes[0] : "-", n->nclasses > 1 ? n->classes[1] : "", it.x, it.y, it.w, it.h, it.layer, it.bg,
                    st ? st->position : -1, st ? st->display : -1, under);
            ++shown;
        }
        notify("Браузер", "Блоки страницы записаны в журнал ядра (dmesg).", "search", N_INFO);
    }

    void saveImage(const char* u) {
        int slot = -1;
        for (int i = 0; i < MAX_SAVES; ++i) if (!saves[i]) { slot = i; break; }
        if (slot < 0) { notify("Браузер", "Уже сохраняются четыре файла, подождите.", "download", N_WARN); return; }
        Loader* l = loaderNew();
        if (!l) return;
        l->saveOnly = true;
        saves[slot] = l;
        navigate(l, u, nullptr, clientW());
        notify("Сохраняю картинку", "Положу в папку \"Загрузки\"", "download", N_INFO);
    }

    void tickSaves() {
        for (Loader*& l : saves) {
            if (!l) continue;
            Page* p = takeResult(l);
            if (!p) continue;
            if (p->download) writeDownload(p);
            else notify("Картинка не сохранилась", p->error[0] ? p->error : "сервер не отдал файл", "download", N_ERROR);
            pageRelease(p);
            loaderClose(l);
            l = nullptr;
        }
    }

    bool writeDownload(Page* p) {
        fs::Node* dir = userDir("Загрузки");
        if (!dir) return false;
        char fn[200];
        fs::downloadName(dir, p->fileName, fn, sizeof(fn));
        if (!writeAll(dir, fn, reinterpret_cast<const char*>(p->raw), (int)p->rawLen)) {
            notify("Не удалось сохранить файл", fn, "download", N_ERROR);
            return false;
        }
        char full[512]; fs::pathOf(dir, full, sizeof(full)); scat(full, "/", sizeof(full)); scat(full, fn, sizeof(full));
        addDownload(full, p->url);
        char msg[256]; scopy(msg, fn, sizeof(msg)); scat(msg, " - в папке \"Загрузки\"", sizeof(msg));
        notify("Файл скачан", msg, "download", N_OK);
        return true;
    }

    void saveDownload(Page* p, bool active) {
        writeDownload(p);
        if (page) { scopy(url, page->url, sizeof(url)); if (active) addr->setText(url); }
        if (hpos > 0 && hist) { --hpos; hn = hpos + 1; }
    }

    void relayout() {
        if (!page) return;
        Rect v = view();
        int w = imax(v.w - 12, 100);
        LayoutOpts o;
        o.width = w;
        o.zoom = zoom;
        o.anchor = anchor[0] ? anchor : nullptr;

        int oldH = lay.height;
        layoutPage(lay, page, o);
        if (js::active(page)) {
            js::geometryBegin();
            for (int i = 0; i < lay.n; ++i) if (lay.items[i].node) js::geometryAdd(lay.items[i].node, lay.items[i].x, lay.items[i].y, lay.items[i].w, lay.items[i].h);
        }
        selA = selB = TPos{};
        layW = w;
        needLayout = false;
        if (restoreY == -2) { sy = lay.anchorY >= 0 ? lay.anchorY : 0; restoreY = -1; }
        else if (restoreY >= 0) { sy = restoreY; if (!loading(ld) && !lay.needImages) restoreY = -1; }
        else if (oldH > 0 && lay.height != oldH && sy > 0 && false) sy = (int)((i64)sy * lay.height / oldH);
        clampScroll();
    }

    void clampScroll() {
        Rect v = view();
        sb.content = lay.height; sb.view = v.h; sb.pos = sy;
        sb.clamp();
        sy = sb.pos;
        int mx = imax(lay.width - (v.w - 12), 0);
        sx = iclamp(sx, 0, mx);
    }

    void paintTabs(Painter& p) {
        const Theme& t = theme();
        const Fonts& F = fonts();
        int w = clientW();
        p.fill(Rect(0, 0, w, TAB_H), t.sidebar);
        p.fill(Rect(0, TAB_H - 1, w, 1), t.divider);
        int avail = w - 16 - 40;
        int tw = ntab ? imin(220, avail / ntab) : 220;
        int x = 8;
        for (int i = 0; i < ntab; ++i) {
            Rect r(x, 5, tw - 4, TAB_H - 5);
            tabR[i] = r;
            bool act = i == cur;
            bool shown = split && i == peer;
            const char* tt = act ? ptitle : tabs[i].ptitle;
            bool ld_ = act ? loading(ld) : loading(tabs[i].ld);
            if (act || shown) {
                p.fillRound(Rect(r.x, r.y, r.w, r.h + 8), RADIUS_S, t.window);
                p.strokeRound(Rect(r.x, r.y, r.w, r.h + 8), RADIUS_S, act ? 2 : 1, act ? t.ink : t.border);
                p.fill(Rect(r.x + 2, TAB_H - 1, r.w - 4, 3), t.window);
            } else if (i == tabHover) p.fillRound(r.inset(0, 2), RADIUS_S, t.hover);
            p.icon(ld_ ? "rotate-cw" : "globe", 14, r.x + 10, r.y + (r.h - 14) / 2, t.textDim);
            tabX[i] = Rect(r.right() - 24, r.y + (r.h - 18) / 2, 18, 18);
            p.textIn(Rect(r.x + 30, r.y, r.w - 58, r.h), tt[0] ? tt : "Новая вкладка", F.small, act ? t.text : t.textDim, AL_LEFT | AL_VCENTER | AL_ELLIPSIS);
            if (act || i == tabHover || tw > 120) p.iconCentered("x", 12, tabX[i], t.textDim);
            x += tw;
        }
        tabPlus = Rect(x + 2, 6, 28, TAB_H - 10);
        p.iconCentered("plus", 16, tabPlus, t.textDim);
    }

    void paintPane(Painter& p, bool isActive) {
        const Theme& t = theme();
        Rect v = view();
        if (needLayout) relayout();
        Painter::State st = p.save();
        p.clipRect(v);
        p.fill(v, lay.bg);
        if (page) paintPage(p, v);
        else if (!loading(ld)) p.textIn(v, "Пусто", fonts().body, t.textDim, AL_CENTER | AL_VCENTER);
        sb.track = Rect(v.right() - 12, v.y, 12, v.h);
        sb.content = lay.height; sb.view = v.h; sb.pos = sy;
        sb.paint(p);
        char msg[600]; msg[0] = 0;
        if (status[0]) scopy(msg, status, sizeof(msg));
        else if (loading(ld)) {
            int ph = ld->phase;
            scopy(msg, ph == 2 ? "Загружаю стили…" : ph == 3 ? "Разбираю страницу…" : "Загружаю…", sizeof(msg));
            u64 got = ld->got;
            if (got && ph == 1) { char sz[32]; sizeText(got, sz); scat(msg, " ", sizeof(msg)); scat(msg, sz, sizeof(msg)); }
        } else if (page && page->nimg) {
            int left = 0; for (int i = 0; i < page->nimg; ++i) if (page->imgs[i].state <= IMG_LOADING) ++left;
            if (left) { scopy(msg, "Картинки: осталось ", sizeof(msg)); char n[12]; int k = 0, x = left; char tt[12]; do { tt[k++] = (char)('0' + x % 10); x /= 10; } while (x); int j = 0; while (k) n[j++] = tt[--k]; n[j] = 0; scat(msg, n, sizeof(msg)); }
        }
        if (msg[0]) {
            const Face* f = fonts().small;
            int tw = imin(textWidth(f, msg) + 20, v.w - 40);
            Rect r(v.x + 6, v.bottom() - 30, tw, 24);
            p.fillRound(r, 6, withAlpha(t.window, 240));
            p.strokeRound(r, 6, 1, t.border);
            p.textIn(r.inset(10, 0), msg, f, t.textDim, AL_LEFT | AL_VCENTER | AL_ELLIPSIS);
        }
        if (split && isActive) p.fill(Rect(v.x, v.y, v.w, 3), t.accent);
        p.restore(st);
    }

    void paintContent(Painter& p) override {
        const Theme& t = theme();
        paintTabs(p);
        p.fill(Rect(0, TAB_H, clientW(), TOOL_H), t.window);
        p.fill(Rect(0, TAB_H + TOOL_H - 1, clientW(), 1), t.divider);
        if (findOpen) { p.fill(Rect(0, TAB_H + TOOL_H, clientW(), 48), t.sidebar); p.fill(Rect(0, TAB_H + TOOL_H + 47, clientW(), 1), t.divider); }
        paintPane(p, true);
        if (split && peer >= 0 && peer < ntab) {
            Rect l = paneRect(false), r = paneRect(true);
            p.fill(Rect(l.right(), l.y, r.x - l.right(), l.h), t.ink);
            withTab(peer, [&]() { paintPane(p, false); });
        }
        if (loading(ld)) {
            int w = clientW();
            u64 tot = ld->total, got = ld->got;
            int fw;
            if (tot) fw = (int)((i64)w * (i64)(got > tot ? tot : got) / (i64)tot);
            else { u64 ms = wm::nowMs() - loadT0; fw = (int)((ms / 8) % (u64)w); }
            p.fill(Rect(0, TAB_H + TOOL_H - 3, imax(fw, 30), 3), t.accent);
        }
    }

    Rect ctlRect() {
        if (!focusCtl) return Rect();
        Rect v = view();
        for (int i = 0; i < lay.n; ++i) if (lay.items[i].kind == IT_CONTROL && lay.items[i].node == focusCtl) {
            const Item& it = lay.items[i];
            return Rect(v.x + it.x - sx - 2, v.y + it.y - sy - 2, it.w + 4, it.h + 4);
        }
        return Rect();
    }

    void paintPage(Painter& p, Rect v) {
        int ox = v.x - sx, oy = v.y - sy;
        PaintOpts o;
        o.hoverLink = hoverLink;
        o.focusCtl = focusCtl;
        o.caret = caret;
        o.caretOn = focused() && (wm::nowMs() / 530) % 2 == 0;
        o.accent = theme().accent;
        paintLayout(p, lay, page, ox, oy, sy - 40, sy + v.h + 40, o);

        if (hasSel()) {
            TPos a, b; selRange(a, b);
            Color hc = withAlpha(theme().accent, 90);
            for (int i = a.item; i <= b.item && i < lay.n; ++i) {
                const Item& it = lay.items[i];
                if (it.kind != IT_TEXT || it.y > sy + v.h + 40 || it.y + it.h < sy - 40) continue;
                int o0 = i == a.item ? a.off : 0, o1 = i == b.item ? b.off : it.len;
                if (o1 <= o0) continue;
                int x0 = caretX(it.face, it.text, it.len, o0), x1 = caretX(it.face, it.text, it.len, o1);
                p.fill(Rect(ox + it.x + x0, oy + it.y, x1 - x0, it.h), hc);
            }
        }

        if (findOpen && findItem >= 0 && findItem < lay.n) {
            const Item& it = lay.items[findItem];
            int a = caretX(it.face, it.text, it.len, findOff);
            int b = caretX(it.face, it.text, it.len, imin(findOff + (int)strlen(fFind->value()), it.len));
            p.fillRound(Rect(ox + it.x + a - 2, oy + it.y - 1, b - a + 4, it.h + 2), 3, rgba(0xFFC93C, 150));
        }
    }

    void findNext(bool restart) {
        const char* q = fFind->value();
        if (!q[0]) { findItem = -1; findInfo->setText(""); invalidate(); return; }
        int start = restart || findItem < 0 ? 0 : findItem;
        int off = restart || findItem < 0 ? 0 : findOff + 1;
        for (int pass = 0; pass < 2; ++pass) {
            for (int i = start; i < lay.n; ++i) {
                const Item& it = lay.items[i];
                if (it.kind != IT_TEXT) { off = 0; continue; }
                int f = findCi(it.text, it.len, q, off);
                off = 0;
                if (f >= 0) {
                    findItem = i; findOff = f;
                    Rect v = view();
                    if (it.y < sy + 20 || it.y + it.h > sy + v.h - 40) { sy = it.y - v.h / 3; clampScroll(); }
                    findInfo->setText("");
                    invalidate();
                    return;
                }
            }
            start = 0; off = 0;
        }
        findItem = -1;
        findInfo->setText("Не найдено");
        invalidate();
    }

    bool hasSel() const {
        return selA.item >= 0 && selB.item >= 0 && (selA.item != selB.item || selA.off != selB.off);
    }
    void selRange(TPos& a, TPos& b) const {
        bool sw = selB.item < selA.item || (selB.item == selA.item && selB.off < selA.off);
        a = sw ? selB : selA; b = sw ? selA : selB;
    }

    TPos textAt(int mx, int my) {
        Rect v = view();
        int x = mx - v.x + sx, y = my - v.y + sy;
        TPos best; i64 bestD = -1;
        for (int i = 0; i < lay.n; ++i) {
            const Item& it = lay.items[i];
            if (it.kind != IT_TEXT || !it.len) continue;
            int dy = y < it.y ? it.y - y : (y > it.y + it.h ? y - it.y - it.h : 0);
            int dx = x < it.x ? it.x - x : (x > it.x + it.w ? x - it.x - it.w : 0);
            i64 d = (i64)dy * 100000 + dx;
            if (bestD < 0 || d < bestD) {
                bestD = d; best.item = i;
                best.off = x <= it.x ? 0 : x >= it.x + it.w ? it.len : ui::hitTest(it.face, it.text, it.len, x - it.x);
                if (!d) break;
            }
        }
        return best;
    }
    static bool wordCh(u8 c) { return c >= 0x80 || (c >= '0' && c <= '9') || ((c | 32) >= 'a' && (c | 32) <= 'z') || c == '_' || c == '-'; }
    void selectWord(TPos p) {
        if (p.item < 0) return;
        const Item& it = lay.items[p.item];
        int a = p.off, b = p.off;
        while (a > 0 && wordCh((u8)it.text[a - 1])) --a;
        while (b < it.len && wordCh((u8)it.text[b])) ++b;
        selA = TPos{ p.item, a }; selB = TPos{ p.item, b };
    }
    void selectAllText() {
        int f = -1, l = -1;
        for (int i = 0; i < lay.n; ++i) if (lay.items[i].kind == IT_TEXT) { if (f < 0) f = i; l = i; }
        if (f < 0) return;
        selA = TPos{ f, 0 }; selB = TPos{ l, lay.items[l].len };
        invalidate();
    }
    void copySel() {
        if (!hasSel()) return;
        TPos a, b; selRange(a, b);
        int cap = 256 * 1024;
        char* buf = static_cast<char*>(allocBytes((u64)cap));
        if (!buf) return;
        int k = 0;
        const Item* prev = nullptr;
        bool bullet = false;
        for (int i = a.item; i <= b.item && i < lay.n && k < cap - 8; ++i) {
            const Item& it = lay.items[i];
            if (it.kind == IT_BULLET || it.kind == IT_BOX) { bullet = bullet || it.kind == IT_BULLET; continue; }
            if (it.kind != IT_TEXT) continue;
            int o0 = i == a.item ? a.off : 0, o1 = i == b.item ? b.off : it.len;
            if (o1 <= o0) continue;
            if (prev) {
                int gap = it.y - (prev->y + prev->h);
                bool newLine = it.y > prev->y + prev->h / 2;
                if (newLine && (bullet || gap > prev->h / 2 || it.x > prev->x + prev->w + 40)) buf[k++] = '\n';
                else if ((newLine || it.x > prev->x + prev->w + 1) && buf[k - 1] != ' ') buf[k++] = ' ';
            }
            bullet = false;
            int n = imin(o1 - o0, cap - 8 - k);
            memcpy(buf + k, it.text + o0, (usize)n); k += n;
            prev = &it;
        }
        clipboard::set(buf, k);
        freeBytes(buf);
    }

    int hitItem(int mx, int my) {
        Rect v = view();
        int x = mx - v.x + sx, y = my - v.y + sy;
        for (int i = lay.n - 1; i >= 0; --i) {
            const Item& it = lay.items[i];
            if (it.kind != IT_TEXT && it.kind != IT_IMAGE && it.kind != IT_CONTROL) continue;
            if (x >= it.x && x < it.x + it.w && y >= it.y - 1 && y < it.y + it.h + 1) return i;
        }
        return -1;
    }

    void linkUrl(Node* a, char* out, int cap) {
        const char* href = a->attr("href");
        if (!href) { out[0] = 0; return; }
        resolveRef(page ? page->base : url, href, out, cap);
    }

    // Самый глубокий узел под курсором (для событий скриптов).
    Node* targetAt(int mx, int my) {
        int i = hitItem(mx, my);
        if (i >= 0 && lay.items[i].node) return lay.items[i].node;
        Rect v = view();
        int x = mx - v.x + sx, y = my - v.y + sy;
        Node* best = nullptr;
        for (int k = 0; k < lay.n; ++k) {
            const Item& it = lay.items[k];
            if (it.kind == IT_BOX && it.node && x >= it.x && x < it.x + it.w && y >= it.y && y < it.y + it.h) best = it.node;
        }
        return best ? best : (i >= 0 ? lay.items[i].link : nullptr);
    }

    void stateChanged() {
        if (page && cssStateful(page->styles)) restyle(); else invalidate();
    }

    void restyle() {
        if (!page || !page->styles) return;
        computeStyles(page->styles, page->root);
        needLayout = true;
        invalidate();
    }

    char pendingOpen[2048] = {};

    void applyResult(js::TickResult& r, bool active) {
        if (r.changed) restyle();
        if (r.titleChanged && page) {
            scopy(ptitle, page->title[0] ? page->title : url, sizeof(ptitle));
            if (active) setTitle(ptitle);
            invalidate(Rect(0, 0, clientW(), TAB_H));
        }
        if (r.scrollTo >= 0) { sy = r.scrollTo; clampScroll(); invalidate(); }
        if (r.pushUrl[0]) {
            scopy(url, r.pushUrl, sizeof(url));
            if (active) addr->setText(url);
            if (hist && hpos >= 0) scopy(hist[hpos].url, url, sizeof(hist[hpos].url));
        }
        if (r.alert[0]) notify(page && page->title[0] ? page->title : "Страница", r.alert, "app-browser", N_INFO);
        if (r.focus && (r.focus->tag == T_INPUT || r.focus->tag == T_TEXTAREA || r.focus->tag == T_SELECT)) {
            focusCtl = r.focus; ensureValue(page, focusCtl); caret = focusCtl->valueLen; invalidate();
        }
        if (r.submit) {
            Node* c = r.submit;
            if (c->tag == T_FORM) {
                Node* found = nullptr;
                for (Node* k = c->first; k && !found; k = k->next) if (k->isElement()) found = k;
                c = found;
            }
            if (c) submit(c, nullptr, true);
        }
        if (r.open[0]) scopy(pendingOpen, r.open, sizeof(pendingOpen));
        if (r.nav[0]) open(r.nav, !r.navReplace);
    }

    void scriptTick(bool active) {
        Rect v = view();
        js::setViewport(page, v.w - 12, v.h, sy);
        static js::TickResult r;
        r = js::TickResult();
        js::tick(page, r);
        applyResult(r, active);
    }

    void applyScriptChanges() { if (page && js::active(page)) scriptTick(true); }

    int cursorAt(int x, int y) override {
        int c = Form::cursorAt(x, y);
        if (!view().contains(x, y) || sb.track.contains(x, y)) return c;
        int i = hitItem(x, y);
        if (i >= 0) {
            const Item& it = lay.items[i];
            if (it.link) return CUR_HAND;
            if (it.kind == IT_CONTROL) return isTextInput(it.node) ? CUR_TEXT : CUR_HAND;
        }
        return CUR_ARROW;
    }

    void tabMouse(const MouseEvent& e) {
        if (e.type == MOUSE_MOVE || e.type == MOUSE_LEAVE) {
            int h = -1;
            if (e.type == MOUSE_MOVE) for (int i = 0; i < ntab; ++i) if (tabR[i].contains(e.x, e.y)) h = i;
            if (h != tabHover) { tabHover = h; invalidate(Rect(0, 0, clientW(), TAB_H)); }
            return;
        }
        if (e.type != MOUSE_DOWN) return;
        if (tabPlus.contains(e.x, e.y)) { newTab(HOME, false); return; }
        int hit = -1;
        for (int i = 0; i < ntab; ++i) if (tabR[i].contains(e.x, e.y)) hit = i;
        if (hit < 0) { if (e.clicks == 2 && e.button == BTN_LEFT) newTab(HOME, false); return; }
        if (e.button == BTN_MIDDLE || (e.button == BTN_LEFT && tabX[hit].contains(e.x, e.y))) { closeTab(hit); return; }
        if (e.button == BTN_LEFT) { selectTab(hit); return; }
        if (e.button == BTN_RIGHT) {
            MenuItem items[] = {
                { "Новая вкладка", "plus", "Ctrl+T", 1, false, false },
                { "Дублировать", "copy", nullptr, 2, false, false },
                { split ? "Одна вкладка" : "Две вкладки рядом", "columns-2", nullptr, 3, false, false },
                { nullptr, nullptr, nullptr, 0, false, false },
                { "Закрыть", "x", "Ctrl+W", 4, false, false },
                { "Закрыть остальные", "x", nullptr, 5, ntab < 2, false },
            };
            Point sp = toScreen(e.x, e.y);
            Browser* self = this;
            showMenu(this, sp.x, sp.y, items, 6, [self, hit](int id) {
                if (id == 1) self->newTab(HOME, false);
                else if (id == 2) { char u[2048]; scopy(u, hit == self->cur ? self->url : self->tabs[hit].url, sizeof(u)); self->newTab(u, false); }
                else if (id == 3) { self->selectTab(hit); self->toggleSplit(); }
                else if (id == 4) self->closeTab(hit);
                else if (id == 5) { self->selectTab(hit); while (self->ntab > 1) self->closeTab(self->cur == 0 ? 1 : 0); }
            }, 240);
        }
    }

    void onMouseContent(const MouseEvent& e) override {
        if (e.y < TAB_H && !selecting) { tabMouse(e); return; }
        if (tabHover >= 0) { tabHover = -1; invalidate(Rect(0, 0, clientW(), TAB_H)); }
        if (split && peer >= 0 && (e.type == MOUSE_DOWN || e.type == MOUSE_WHEEL) && !paneRect(rightSide).contains(e.x, e.y) && paneRect(!rightSide).contains(e.x, e.y))
            selectTab(peer);
        Rect v = view();
        if (sb.mouse(e)) { sy = sb.pos; invalidate(); return; }
        if (e.type == MOUSE_WHEEL) {
            if (e.mods & M_CTRL) { zoomStep(e.wheel > 0 ? 1 : -1); return; }
            int step = 90 * imax(zoom, 50) / 100;
            if (e.mods & M_SHIFT) sx -= e.wheel * step;
            else sy -= e.wheel * step;
            clampScroll();
            if (status[0]) status[0] = 0;
            invalidate();
            return;
        }
        if (e.type == MOUSE_LEAVE) { if (hoverLink || status[0]) { hoverLink = nullptr; status[0] = 0; invalidate(); } return; }
        int i = v.contains(e.x, e.y) ? hitItem(e.x, e.y) : -1;
        Node* link = i >= 0 ? lay.items[i].link : nullptr;
        if (e.type == MOUSE_MOVE && selecting && (e.buttons & BTN_LEFT)) {
            if (iabs(e.x - pressX) + iabs(e.y - pressY) > 4) selMoved = true;
            if (selMoved) {
                selB = textAt(e.x, e.y);

                if (e.y > v.bottom() - 20) { sy += 24; clampScroll(); }
                else if (e.y < v.y + 20) { sy -= 24; clampScroll(); }
                invalidate();
            }
            return;
        }
        if (e.type == MOUSE_UP && e.button == BTN_LEFT) {
            bool wasSel = selecting;
            selecting = false;
            Node* pl = pressLink;
            pressLink = nullptr;
            if (wasSel && !selMoved) {
                Node* target = js::active(page) ? targetAt(e.x, e.y) : nullptr;
                Rect vv = view();
                bool prevented = target && js::click(page, target, e.x - vv.x, e.y - vv.y, e.button, e.mods);
                if (target) applyScriptChanges();
                // Ссылку, которую скрипт убрал из документа, не открываем (как в HTML).
                if (!prevented && pl && pl == link && inDocument(pl)) {
                    char u[2048]; linkUrl(pl, u, sizeof(u));
                    followLink(u, (e.mods & M_CTRL) != 0);
                }
            }
            return;
        }
        if (!v.contains(e.x, e.y)) return;
        if (e.type == MOUSE_MOVE) {
            if (link != hoverLink) {
                hoverLink = link;
                if (link) linkUrl(link, status, sizeof(status));
                else status[0] = 0;
                invalidate();
            }
            return;
        }
        if (e.type != MOUSE_DOWN) return;
        if (e.button == BTN_RIGHT) { contextMenu(e, link, i); return; }
        if (e.button == BTN_MIDDLE && link) { char u[2048]; linkUrl(link, u, sizeof(u)); newTab(u, true); return; }
        if (e.button != BTN_LEFT) return;
        setFocus(nullptr);
        if (i >= 0 && lay.items[i].kind == IT_CONTROL) {
            Node* cn = lay.items[i].node;
            if (js::active(page)) {
                bool prevented = js::click(page, cn, e.x - v.x, e.y - v.y, e.button, e.mods);
                applyScriptChanges();
                if (prevented || !page) return;
                if (i >= lay.n || lay.items[i].node != cn) return;
            }
            clickControl(cn, e, lay.items[i]);
            if (js::active(page) && cn->tag == T_INPUT && (!strcmp(inputType(cn), "checkbox") || !strcmp(inputType(cn), "radio"))) {
                js::fire(page, cn, "input"); js::fire(page, cn, "change"); applyScriptChanges();
            }
            return;
        }
        if (focusCtl) { focusCtl = nullptr; invalidate(); }

        selecting = true; selMoved = false;
        pressLink = link;
        pressX = e.x; pressY = e.y;
        TPos at = textAt(e.x, e.y);
        if (e.clicks >= 2 && !link) { selectWord(at); selecting = false; invalidate(); return; }
        if (e.mods & M_SHIFT && selA.item >= 0) { selB = at; selMoved = true; invalidate(); return; }
        selA = selB = at;
        invalidate();
    }

    bool inDocument(Node* n) {
        for (int depth = 0; n && depth < 400; n = n->parent, ++depth) if (page && n == page->root) return true;
        return false;
    }

    void followLink(const char* u, bool newWin) {
        if (startsCi(u, "javascript:")) {
            if (page && js::active(page)) { js::runUrl(page, u + 11); applyScriptChanges(); return; }
            notify("Ындекс", "Эта ссылка работает только через JavaScript.", "info");
            return;
        }
        if (startsCi(u, "mailto:")) { notify("Почта", u + 7, "mail"); return; }
        if (startsCi(u, "tel:")) return;
        if (newWin) { newTab(u, true); return; }
        if (startsCi(u, "open:")) { openPath(u + 5); return; }
        if (startsCi(u, "show:")) { launch("files", u + 5); return; }
        open(u, true);
    }

    void contextMenu(const MouseEvent& e, Node* link, int item) {
        static char linkU[2048];
        static char imgU[2048];
        linkU[0] = imgU[0] = 0;
        if (link) linkUrl(link, linkU, sizeof(linkU));
        if (item >= 0 && lay.items[item].kind == IT_IMAGE && page && lay.items[item].img >= 0) scopy(imgU, page->imgs[lay.items[item].img].url, sizeof(imgU));
        MenuItem items[] = {
            { "Назад", "arrow-left", "Alt+←", 1, hpos <= 0, false },
            { "Вперёд", "arrow-right", "Alt+→", 2, !(hpos >= 0 && hpos < hn - 1), false },
            { "Обновить", "rotate-cw", "F5", 3, false, false },
            { nullptr, nullptr, nullptr, 0, false, false },
            { "Открыть в новой вкладке", "plus", nullptr, 10, !link, false },
            { "Открыть в новом окне", "external-link", nullptr, 4, !link, false },
            { "Копировать адрес ссылки", "link", nullptr, 5, !link, false },
            { "Открыть картинку", "image", nullptr, 6, !imgU[0], false },
            { "Сохранить картинку", "download", nullptr, 12, !imgU[0], false },
            { "Копировать адрес картинки", "link", nullptr, 13, !imgU[0], false },
            { nullptr, nullptr, nullptr, 0, false, false },
            { "Копировать", "copy", "Ctrl+C", 8, !hasSel(), false },
            { "Выделить всё", "text-cursor-input", "Ctrl+A", 9, false, false },
            { "Найти на странице", "search", "Ctrl+F", 7, false, false },
        };
        Point p = toScreen(e.x, e.y);
        Browser* self = this;
        showMenu(this, p.x, p.y, items, (int)(sizeof(items) / sizeof(items[0])), [self](int id) {
            switch (id) {
                case 1: self->go(-1); break;
                case 2: self->go(1); break;
                case 3: self->reloadOrStop(); break;
                case 4: launch("browser", linkU); break;
                case 10: self->newTab(linkU, true); break;
                case 5: clipboard::set(linkU, (int)strlen(linkU)); break;
                case 6: self->open(imgU, true); break;
                case 12: self->saveImage(imgU); break;
                case 13: clipboard::set(imgU, (int)strlen(imgU)); break;
                case 7: self->toggleFind(true); break;
                case 8: self->copySel(); break;
                case 9: self->selectAllText(); break;
            }
        }, 250);
    }

    void clickControl(Node* n, const MouseEvent& e, const Item& it) {
        const char* type = inputType(n);
        if (n->hasAttr("disabled")) return;
        if (n->tag == T_INPUT && !strcmp(type, "checkbox")) { n->checked = !n->checked; focusCtl = n; stateChanged(); return; }
        if (n->tag == T_INPUT && !strcmp(type, "radio")) {
            const char* nm = n->attr("name");
            Node* form = formOf(n);
            if (nm) uncheckRadios(form ? form : page->root, nm);
            n->checked = true; focusCtl = n; stateChanged();
            return;
        }
        if (n->tag == T_SELECT) { focusCtl = n; selectMenu(n, it); return; }
        bool button = n->tag == T_BUTTON || (n->tag == T_INPUT && (!strcmp(type, "submit") || !strcmp(type, "image") || !strcmp(type, "button") || !strcmp(type, "reset")));
        if (button) {
            const char* bt = n->tag == T_BUTTON ? (n->attr("type") ? n->attr("type") : "submit") : type;
            if (!strcmp(bt, "reset")) { resetForm(n); return; }
            if (!strcmp(bt, "submit") || !strcmp(bt, "image")) submit(n, n);
            return;
        }
        if (isTextInput(n)) {
            focusCtl = n;
            ensureValue(page, n);

            Rect v = view();
            int lx = e.x - (v.x + it.x - sx) - imax(it.h / 4, 6);
            const Face* f = it.face ? it.face : fonts().body;
            if (n->tag == T_TEXTAREA) caret = n->valueLen;
            else if (!strcmp(type, "password")) caret = n->valueLen;
            else caret = lx <= 0 ? 0 : ui::hitTest(f, n->value, n->valueLen, lx);
            invalidate();
        }
    }

    void uncheckRadios(Node* root, const char* name) {
        for (Node* k = root->first; k; k = k->next) {
            if (k->tag == T_INPUT && !strcmp(inputType(k), "radio") && k->attr("name") && !strcmp(k->attr("name"), name)) k->checked = false;
            uncheckRadios(k, name);
        }
    }

    void resetForm(Node* n) {
        Node* form = formOf(n);
        if (!form) return;
        resetRec(form);
        invalidate();
    }
    void resetRec(Node* e) {
        for (Node* k = e->first; k; k = k->next) {
            if (k->value || k->tag == T_SELECT) {
                if (k->tag == T_TEXTAREA || k->tag == T_INPUT) { k->value = nullptr; k->valueLen = 0; }
                else if (k->tag == T_SELECT) k->value = nullptr;
                ensureValue(page, k);
            }
            resetRec(k);
        }
    }

    void selectMenu(Node* n, const Item& it) {
        static MenuItem items[40];
        static char labels[40][64];
        static Node* sel;
        sel = n;
        int cnt = 0, idx = 0;
        auto addOpt = [&](Node* o) {
            if (cnt >= 40) return;
            collectText(o, labels[cnt], 64);
            items[cnt] = { labels[cnt], nullptr, nullptr, idx, o->hasAttr("disabled"), idx == n->selIndex };
            ++cnt; ++idx;
        };
        for (Node* o = n->first; o; o = o->next) {
            if (o->tag == T_OPTION) addOpt(o);
            else if (o->tag == T_OPTGROUP) for (Node* q = o->first; q; q = q->next) if (q->tag == T_OPTION) addOpt(q);
        }
        if (!cnt) return;
        Rect v = view();
        Point p = toScreen(v.x + it.x - sx, v.y + it.y - sy + it.h + 2);
        Browser* self = this;
        showMenu(this, p.x, p.y, items, cnt, [self](int id) { sel->selIndex = id; self->invalidate(); }, imax(it.w, 160));
    }

    void submit(Node* control, Node* submitter, bool fromScript = false) {
        if (!page) return;
        if (!fromScript && js::active(page)) {
            Node* form = control->tag == T_FORM ? control : formOf(control);
            if (form && js::fire(page, form, "submit")) { applyScriptChanges(); return; }
        }
        char action[2048];
        int cap = 32 * 1024;
        char* data = static_cast<char*>(allocBytes((u64)cap));
        if (!data) return;
        bool isPost;
        if (formData(page, control, submitter, action, sizeof(action), data, cap, isPost)) {
            if (isPost) post(action, data);
            else open(action, true);
        }
        freeBytes(data);
    }

    bool editKey(const KeyEvent& e) {
        Node* n = focusCtl;
        const char* type = inputType(n);
        if (n->tag == T_INPUT && (!strcmp(type, "checkbox") || !strcmp(type, "radio"))) {
            if (e.cp == ' ' || e.key == K_ENTER) { MouseEvent me{}; Item it{}; clickControl(n, me, it); return true; }
            return false;
        }
        if (n->tag == T_SELECT) {
            if (e.key == K_UP && n->selIndex > 0) { --n->selIndex; invalidate(); return true; }
            if (e.key == K_DOWN) { ++n->selIndex; int cnt = 0; for (Node* o = n->first; o; o = o->next) if (o->tag == T_OPTION) ++cnt; else if (o->tag == T_OPTGROUP) for (Node* q = o->first; q; q = q->next) if (q->tag == T_OPTION) ++cnt; if (n->selIndex >= cnt) n->selIndex = cnt - 1; invalidate(); return true; }
            return false;
        }
        if (!isTextInput(n) || !n->value) {
            if (e.key == K_ENTER || e.cp == ' ') { submit(n, n); return true; }
            return false;
        }
        bool ta = n->tag == T_TEXTAREA;
        bool ctrl = e.mods & M_CTRL;
        switch (e.key) {
            case K_LEFT: if (caret > 0) caret = ui::utf8Prev(n->value, caret); invalidate(); return true;
            case K_RIGHT: if (caret < n->valueLen) caret = ui::utf8Next(n->value, n->valueLen, caret); invalidate(); return true;
            case K_HOME: caret = 0; invalidate(); return true;
            case K_END: caret = n->valueLen; invalidate(); return true;
            case K_BACKSPACE:
                if (caret > 0) { int p = ui::utf8Prev(n->value, caret); memmove(n->value + p, n->value + caret, (usize)(n->valueLen - caret + 1)); n->valueLen -= caret - p; caret = p; invalidate(); }
                return true;
            case K_DELETE:
                if (caret < n->valueLen) { int q = ui::utf8Next(n->value, n->valueLen, caret); memmove(n->value + caret, n->value + q, (usize)(n->valueLen - q + 1)); n->valueLen -= q - caret; invalidate(); }
                return true;
            case K_ENTER:
                if (ta) { insertText("\n"); return true; }
                submit(n, nullptr);
                return true;
            case K_ESC: focusCtl = nullptr; invalidate(); return true;
            default: break;
        }
        if (ctrl && (e.key == 'v' || e.key == 'V')) { const char* c = clipboard::get(); if (c) insertText(c); return true; }
        if (ctrl && (e.key == 'a' || e.key == 'A')) { caret = n->valueLen; return true; }
        if (ctrl && (e.key == 'c' || e.key == 'C')) { clipboard::set(n->value, n->valueLen); return true; }
        if (e.cp >= 32 && !ctrl) { char u[5]; int l = ui::utf8Encode(e.cp, u); u[l] = 0; insertText(u); return true; }
        return false;
    }

    void insertText(const char* s) {
        Node* n = focusCtl;
        int l = (int)strlen(s);
        if (n->tag != T_TEXTAREA) { int k = 0; char tmp[1024]; for (int i = 0; i < l && k < 1023; ++i) if (s[i] != '\n' && s[i] != '\r') tmp[k++] = s[i]; tmp[k] = 0; s = tmp; l = k;
            if (n->valueLen + l >= n->valueCap) return;
            memmove(n->value + caret + l, n->value + caret, (usize)(n->valueLen - caret + 1));
            memcpy(n->value + caret, s, (usize)l);
            n->valueLen += l; caret += l;
            invalidate();
            return;
        }
        if (n->valueLen + l >= n->valueCap) return;
        memmove(n->value + caret + l, n->value + caret, (usize)(n->valueLen - caret + 1));
        memcpy(n->value + caret, s, (usize)l);
        n->valueLen += l; caret += l;
        invalidate();
    }

    void nextControl(bool back) {
        int cur = -1;
        int idx[512]; int n = 0;
        for (int i = 0; i < lay.n && n < 512; ++i) if (lay.items[i].kind == IT_CONTROL) { if (lay.items[i].node == focusCtl) cur = n; idx[n++] = i; }
        if (!n) return;
        int nx = cur < 0 ? (back ? n - 1 : 0) : (cur + (back ? n - 1 : 1)) % n;
        focusCtl = lay.items[idx[nx]].node;
        ensureValue(page, focusCtl);
        caret = focusCtl->valueLen;
        const Item& it = lay.items[idx[nx]];
        Rect v = view();
        if (it.y < sy || it.y + it.h > sy + v.h) { sy = it.y - v.h / 3; clampScroll(); }
        invalidate();
    }

    static void keyName(const KeyEvent& e, char* out, int cap, int& code) {
        out[0] = 0; code = 0;
        switch (e.key) {
            case K_ENTER: scopy(out, "Enter", cap); code = 13; return;
            case K_BACKSPACE: scopy(out, "Backspace", cap); code = 8; return;
            case K_TAB: scopy(out, "Tab", cap); code = 9; return;
            case K_ESC: scopy(out, "Escape", cap); code = 27; return;
            case K_LEFT: scopy(out, "ArrowLeft", cap); code = 37; return;
            case K_UP: scopy(out, "ArrowUp", cap); code = 38; return;
            case K_RIGHT: scopy(out, "ArrowRight", cap); code = 39; return;
            case K_DOWN: scopy(out, "ArrowDown", cap); code = 40; return;
            case K_DELETE: scopy(out, "Delete", cap); code = 46; return;
            case K_HOME: scopy(out, "Home", cap); code = 36; return;
            case K_END: scopy(out, "End", cap); code = 35; return;
            case K_PGUP: scopy(out, "PageUp", cap); code = 33; return;
            case K_PGDN: scopy(out, "PageDown", cap); code = 34; return;
            default: break;
        }
        if (e.cp >= 32) {
            int l = ui::utf8Encode(e.cp, out); out[l] = 0;
            u32 c = e.cp;
            if (c >= 'a' && c <= 'z') c -= 32;
            code = c < 128 ? (int)c : 0;
        }
    }

    bool onKeyContent(const KeyEvent& e) override {
        if (!e.down) return false;
        bool ctrl = e.mods & M_CTRL, alt = e.mods & M_ALT, shift = e.mods & M_SHIFT;
        if (ctrl) {
            switch (e.key) {
                case 'l': case 'L': setFocus(addr); addr->selectAll(); return true;
                case 'c': case 'C': if (!focusCtl) { copySel(); return true; } break;
                case 'a': case 'A': if (!focusCtl) { selectAllText(); return true; } break;
                case 'r': case 'R': reloadOrStop(); return true;
                case 'd': case 'D': if (shift) { dumpBoxes(); return true; } bookmark(); return true;
                case 'f': case 'F': toggleFind(true); return true;
                case 'n': case 'N': launch("browser", HOME); return true;
                case 't': case 'T': newTab(HOME, false); return true;
                case 'h': case 'H': open("about:history", true); return true;
                case 'j': case 'J': open("about:downloads", true); return true;
                case 's': case 'S': savePage(); return true;
                case '=': case '+': zoomStep(1); return true;
                case '-': case '_': zoomStep(-1); return true;
                case '0': zoomStep(0); return true;
                case 'w': case 'W': closeTab(cur); return true;
                default: break;
            }
        }
        if (ctrl && e.key == K_TAB && ntab > 1) { selectTab((cur + (shift ? ntab - 1 : 1)) % ntab); return true; }
        if (ctrl && e.key >= '1' && e.key <= '9') { int i = e.key == '9' ? ntab - 1 : e.key - '1'; if (i < ntab) selectTab(i); return true; }
        if (e.key == K_F5) { reloadOrStop(); return true; }
        if (e.key == K_F6) { setFocus(addr); addr->selectAll(); return true; }
        if (alt && e.key == K_LEFT) { go(-1); return true; }
        if (alt && e.key == K_RIGHT) { go(1); return true; }
        if (e.key == K_ESC && findOpen) { toggleFind(false); return true; }
        if (e.key == K_ESC && loading(ld)) { stopLoading(); return true; }
        if (e.key == K_TAB && focusCtl) { nextControl(shift); return true; }
        if (e.key == K_TAB && !focus_ && page) { nextControl(shift); if (focusCtl) return true; }
        if (js::active(page)) {
            char kn[16]; int code = 0;
            keyName(e, kn, sizeof(kn), code);
            if (kn[0] && js::key(page, focusCtl, "keydown", kn, code, e.mods)) { applyScriptChanges(); return true; }
        }
        if (focusCtl) {
            int before = focusCtl->valueLen;
            const char* bv = focusCtl->value;
            bool done = editKey(e);
            if (done && js::active(page) && focusCtl && (focusCtl->valueLen != before || focusCtl->value != bv) ) { js::fire(page, focusCtl, "input"); applyScriptChanges(); }
            if (done) return true;
        }
        Rect v = view();
        int line = 48 * imax(zoom, 50) / 100;
        switch (e.key) {
            case K_UP: sy -= line; break;
            case K_DOWN: sy += line; break;
            case K_LEFT: sx -= line; break;
            case K_RIGHT: sx += line; break;
            case K_PGUP: sy -= v.h - 60; break;
            case K_PGDN: sy += v.h - 60; break;
            case K_HOME: sy = 0; break;
            case K_END: sy = lay.height; break;
            case K_BACKSPACE: go(shift ? 1 : -1); return true;
            default:
                if (e.cp == ' ') { sy += shift ? -(v.h - 60) : v.h - 60; break; }
                return false;
        }
        clampScroll();
        invalidate();
        return true;
    }
};
}

Window* launchBrowser(const char* arg) {
    // Настоящий WebKit (слой Linux), если корень с ним на месте. Окно появится чуть позже,
    // когда программа его попросит. Свои файлы (/путь) он открывает тоже: папка с сайтом,
    // скриптами, стилями и картинками работает как с сервера. Классический остаётся
    // запасным: корня нет, WebKit не запустился или browser.webkit=0.
    if (cfgInt("browser.webkit", 1) && launchWebKit(arg)) return nullptr;
    return launchClassicBrowser(arg);
}

// Свой Ындекс без WebKit: лёгкий, работает и без корня Linux.
Window* launchClassicBrowser(const char* arg) {
    char u[2048];
    if (arg && *arg) {
        if (arg[0] == '/') { scopy(u, "file://", sizeof(u)); scat(u, arg, sizeof(u)); }
        else scopy(u, arg, sizeof(u));
    } else u[0] = 0;
    Browser* b = new Browser(u);
    b->centerOn(nullptr);
    static int cascade = 0;
    b->moveTo(b->frame.x + (cascade % 5) * 32, b->frame.y + (cascade % 5) * 28);
    ++cascade;
    wm::add(b);
    return b;
}

// ---- Ындекс на WebKit ----
// WebKit не знает наших about:, поэтому те же страницы он берёт по схеме yvak:// из файла
// /dev/yvak/page/<страница>. Ссылки внутри переписываются на yvak://, остальное как есть.
namespace {
char* rewriteForWebKit(char* h) {
    static const char* const FROM[] = { "about:home", "about:history", "about:downloads", "about:settings", "yvak:browser-logo" };
    static const char* const TO[] = { "yvak://home", "yvak://history", "yvak://downloads", "yvak://settings", "yvak://logo" };
    u64 n = strlen(h), extra = 0;
    for (u64 i = 0; i < n; ++i)
        for (int k = 0; k < 5; ++k) if (startsCi(h + i, FROM[k])) extra += strlen(TO[k]);
    char* out = static_cast<char*>(heap::kmalloc(n + extra + 1));
    if (!out) return h;
    u64 o = 0;
    for (u64 i = 0; i < n;) {
        int hit = -1;
        for (int k = 0; k < 5 && hit < 0; ++k) if (startsCi(h + i, FROM[k])) hit = k;
        if (hit < 0) { out[o++] = h[i++]; continue; }
        for (const char* t = TO[hit]; *t;) out[o++] = *t++;
        i += strlen(FROM[hit]);
    }
    out[o] = 0;
    heap::kfree(h);
    return out;
}

// Строка внутри JSON на странице: "<" тоже прячем, чтобы заголовок сайта не закрыл <script>.
void jsonStr(char* h, int cap, const char* s) {
    int k = (int)strlen(h);
    if (k < cap - 16) h[k++] = '"';
    for (; *s && k < cap - 16; ++s) {
        u8 c = (u8)*s;
        if (c < 0x20) { h[k++] = ' '; continue; }
        if (c == '<') { memcpy(h + k, "\\u003c", 6); k += 6; continue; }
        if (c == '"' || c == '\\') h[k++] = '\\';
        h[k++] = (char)c;
    }
    h[k++] = '"';
    h[k] = 0;
}

void jsonMarks(char* h, int cap, const char* name, const Mark* m, int n) {
    scat(h, name, cap); scat(h, "[", cap);
    for (int i = 0; i < n; ++i) {
        scat(h, i ? ",{\"u\":" : "{\"u\":", cap); jsonStr(h, cap, m[i].url);
        scat(h, ",\"t\":", cap); jsonStr(h, cap, m[i].title); scat(h, "}", cap);
    }
    scat(h, "]", cap);
}

// Ключ знает только наша страница: иначе любой сайт мог бы картинкой с адресом
// yvak://home?mark=... дописать закладку.
const char* homeKey() {
    static char key[33];
    if (!key[0]) {
        u8 b[16];
        net::tls::randomBytes(b, sizeof(b));
        for (int i = 0; i < 16; ++i) { key[i * 2] = "0123456789abcdef"[b[i] >> 4]; key[i * 2 + 1] = "0123456789abcdef"[b[i] & 15]; }
        key[32] = 0;
    }
    return key;
}

const HomeScene& homeScene() {
    const char* saved = cfg("browser.homeScene", "");
    if (!saved[0]) saved = profile::is(profile::AURORA) ? "aurora" : profile::is(profile::ZEN) ? "zen" : "shop";
    for (const HomeScene& s : HOME_SCENES) if (!strcmp(saved, s.id)) return s;
    return HOME_SCENES[0];
}

void homeApply(const char* req) {
    char k[40], v[512], title[128];
    if (!qparam(req, "k", k, sizeof(k)) || strcmp(k, homeKey())) return;
    if (qparam(req, "scene", v, sizeof(v)))
        for (const HomeScene& s : HOME_SCENES) if (!strcmp(v, s.id)) setCfg("browser.homeScene", s.id);
    if (qint(req, "acc", -1) >= 0) setCfgInt("browser.homeAccent", iclamp(qint(req, "acc", 0), 0, NHOME_ACC - 1));
    if (qint(req, "engine", -1) >= 0) setCfgInt("browser.engine", iclamp(qint(req, "engine", 0), 0, NENGINES - 1));
    if (qint(req, "anim", -1) >= 0) setCfgInt("browser.homeAnim", qint(req, "anim", 1) ? 1 : 0);
    if (qint(req, "recent", -1) >= 0) setCfgInt("browser.homeRecent", qint(req, "recent", 1) ? 1 : 0);
    if (qparam(req, "unmark", v, sizeof(v)) && findMark(v) >= 0) toggleMark(v, nullptr);
    if (qparam(req, "mark", v, sizeof(v)) && (startsCi(v, "http://") || startsCi(v, "https://")) && findMark(v) < 0) {
        qparam(req, "title", title, sizeof(title));
        toggleMark(v, title);
    }
}

// Главная для WebKit: готовая страница kernel/assets/browser-home.html и данные к ней.
char* webHome(const char* req, u64& len) {
    constexpr int DATA = 96 * 1024, HIST_N = 40, MARK_N = 40;
    static constexpr char HOLE[] = "/*DATA*/{}";
    homeApply(req);
    const char* page = reinterpret_cast<const char*>(yvak_browser_home_start);
    u64 size = (u64)(yvak_browser_home_end - yvak_browser_home_start), at = 0;
    while (at + sizeof(HOLE) - 1 <= size && strncmp(page + at, HOLE, sizeof(HOLE) - 1)) ++at;
    if (at + sizeof(HOLE) - 1 > size) return nullptr;
    char* h = static_cast<char*>(heap::kmalloc(size + DATA));
    if (!h) return nullptr;
    char* d = h + at;
    d[0] = 0;
    char n[12];
    auto num = [&](const char* name, int v) { scat(d, name, DATA); numStr(v, n); scat(d, n, DATA); };
    num("{\"en\":", ui::locale::english ? 1 : 0);
    num(",\"online\":", net::online() ? 1 : 0);
    num(",\"acc\":", iclamp(cfgInt("browser.homeAccent", 0), 0, NHOME_ACC - 1));
    num(",\"anim\":", cfgInt("browser.homeAnim", 1) ? 1 : 0);
    num(",\"recent\":", cfgInt("browser.homeRecent", 1) ? 1 : 0);
    num(",\"engine\":", iclamp(cfgInt("browser.engine", 0), 0, NENGINES - 1));
    scat(d, ",\"key\":", DATA); jsonStr(d, DATA, homeKey());
    scat(d, ",\"scene\":", DATA); jsonStr(d, DATA, homeScene().id);
    scat(d, ",\"engines\":[", DATA);
    for (int i = 0; i < NENGINES; ++i) {
        scat(d, i ? ",{\"n\":" : "{\"n\":", DATA); jsonStr(d, DATA, ENGINES[i].name);
        scat(d, ",\"a\":", DATA); jsonStr(d, DATA, ENGINES[i].action);
        scat(d, ",\"p\":", DATA); jsonStr(d, DATA, ENGINES[i].param); scat(d, "}", DATA);
    }
    scat(d, "]", DATA);
    loadMarks();
    jsonMarks(d, DATA, ",\"marks\":", g_marks, g_nmarks < MARK_N ? g_nmarks : MARK_N);
    Mark* m = static_cast<Mark*>(allocBytes(sizeof(Mark) * HIST_N));
    jsonMarks(d, DATA, ",\"hist\":", m, m ? loadList("history.txt", m, HIST_N) : 0);
    if (m) freeBytes(m);
    scat(d, "}", DATA);
    u64 used = at + strlen(d), rest = at + sizeof(HOLE) - 1;
    memcpy(h, page, at);
    memcpy(h + used, page + rest, size - rest);
    len = used + size - rest;
    return h;
}

// Обои стола как BMP: сжимать нечем и незачем, это та же машина.
char* wallBmp(u64& len) {
    constexpr int MAX_W = 1600, HEAD = 54;
    const Surface* w = wallpaperSurface();
    if (!w || !w->px || w->w < 1 || w->h < 1) return nullptr;
    int dw = w->w < MAX_W ? w->w : MAX_W, dh = (int)((i64)w->h * dw / w->w);
    u64 size = HEAD + (u64)dw * dh * 4;
    u8* b = static_cast<u8*>(heap::kmalloc(size));
    if (!b) return nullptr;
    memset(b, 0, HEAD);
    auto put = [&](int at, u32 v) { for (int i = 0; i < 4; ++i) b[at + i] = (u8)(v >> (8 * i)); };
    b[0] = 'B'; b[1] = 'M';
    put(2, (u32)size); put(10, HEAD); put(14, 40); put(18, (u32)dw); put(22, (u32)dh);
    b[26] = 1; b[28] = 32;
    for (int y = 0; y < dh; ++y) {
        const u32* src = w->px + (i64)((i64)y * w->h / dh) * w->stride;
        u32* out = reinterpret_cast<u32*>(b + HEAD + (u64)(dh - 1 - y) * dw * 4);
        for (int x = 0; x < dw; ++x) { u32 c = src[(i64)x * w->w / dw] | 0xFF000000u; memcpy(out + x, &c, 4); }
    }
    len = size;
    return reinterpret_cast<char*>(b);
}

u32 hexColor(const char* s) {
    u32 v = 0;
    for (int i = 1; i <= 6 && s[i]; ++i) {
        char c = s[i];
        v = v * 16 + (u32)(c >= 'a' ? c - 'a' + 10 : c >= 'A' ? c - 'A' + 10 : c - '0');
    }
    return 0xFF000000u | v;
}
}

char* homeWallpaper(u64& len) { return wallBmp(len); }

char* browserPage(const char* req, u64& len) {
    if (startsCi(req, "logo-wall")) return wallBmp(len);
    if (startsCi(req, "logo")) {
        u64 size = (u64)(yvak_browser_logo_end - yvak_browser_logo_start);
        char* b = static_cast<char*>(heap::kmalloc(size));
        if (!b) return nullptr;
        memcpy(b, yvak_browser_logo_start, size);
        len = size;
        return b;
    }
    char u[640] = "about:";
    scat(u, req, sizeof(u));
    char* h = nullptr;
    if (startsCi(req, "home") || startsCi(req, "newtab")) return webHome(u, len);
    if (startsCi(req, "history")) h = historyHtml(u);
    else if (startsCi(req, "downloads")) h = downloadsHtml(u);
    else if (startsCi(req, "settings")) h = settingsHtml(u);
    if (!h) return nullptr;
    h = rewriteForWebKit(h);
    len = strlen(h);
    return h;
}

void browserRemember(const char* url, const char* title) {
    if (startsCi(url, "http://") || startsCi(url, "https://")) addHistory(url, title);
}
bool browserMarked(const char* url) { return findMark(url) >= 0; }
void browserToggleMark(const char* url, const char* title) { toggleMark(url, title); }

void browserHomeUrl(char* out, int cap) {
    const char* h = cfg("browser.home", "");
    scopy(out, *h ? h : "yvak://home", cap);
}

BrowserPalette browserPalette() {
    const HomeScene& b = homeScene();
    const HomeAcc& a = HOME_ACC[iclamp(cfgInt("browser.homeAccent", 0), 0, NHOME_ACC - 1)];
    return { hexColor(b.bg), hexColor(b.card), hexColor(b.line), hexColor(b.text), hexColor(b.dim), hexColor(a.color), hexColor(a.on) };
}
}
