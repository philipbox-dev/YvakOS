// ЫвакОС - погода (см. weather.hpp). Данные Open-Meteo, https://open-meteo.com.
#include "weather.hpp"
#include "applist.hpp"
#include "bgjob.hpp"
#include "fileutil.hpp"
#include "widgets_ext.hpp"
#include "../drivers/rtc.hpp"
#include "../lib/new.hpp"
#include "../lib/string.h"
#include "../net/http.hpp"
#include "../ui/locale.hpp"
#include "../web/page.hpp"

namespace yvak::desk::weather {
namespace {
constexpr u64 REFRESH_S = 30 * 60, RETRY_S = 60;
constexpr int MAX_REPLY = 256 * 1024;
constexpr const char* STORE_DIR = "Погода";
constexpr const char* STORE_FILE = "прогноз.json";

struct Fetch : BgJob {
    char url[900] = "";
    char* body = nullptr;
    int len = 0;
    ~Fetch() override { freeBytes(body); }
    void run() override {
        net::http::Response* r = new net::http::Response();
        if (!r) return;
        net::http::Options o;
        o.maxBody = MAX_REPLY;
        if (net::http::get(url, *r, o) && r->status == 200 && r->len > 0 && r->len < (u64)MAX_REPLY) {
            body = static_cast<char*>(allocBytes(r->len));
            if (body) { memcpy(body, r->body, r->len); len = (int)r->len; }
        }
        net::http::free(*r);
        delete r;
    }
};

Place g_place;
Report g_report;
Place g_found[MAX_PLACES];
int g_nfound = 0;
u64 g_loadedAt = 0, g_triedAt = 0;
bool g_started = false;
const char* g_problem = "";
Fetch* g_get = nullptr;
Fetch* g_seek = nullptr;

void scopy(char* d, const char* s, int cap) { int i = 0; for (; s[i] && i < cap - 1; ++i) d[i] = s[i]; d[i] = 0; }
void cat(char* d, const char* s, int cap) { int n = (int)strlen(d); scopy(d + n, s, cap - n); }

void start() {
    if (g_started) return;
    g_started = true;
    scopy(g_place.name, cfg("weather.name"), sizeof(g_place.name));
    scopy(g_place.region, cfg("weather.region"), sizeof(g_place.region));
    scopy(g_place.lat, cfg("weather.lat"), sizeof(g_place.lat));
    scopy(g_place.lon, cfg("weather.lon"), sizeof(g_place.lon));
    if (!chosen()) return;
    fs::Node* f = fs::find(appDataDir(STORE_DIR), STORE_FILE);
    int n = 0;
    char* b = f ? readAll(f, &n) : nullptr;
    if (!b) return;
    g_report = parseReport(b, n);
    if (g_report.ok) g_loadedAt = f->mtime;
    freeBytes(b);
}

Fetch* fetch(const char* url) {
    Fetch* f = new Fetch();
    if (!f) return nullptr;
    scopy(f->url, url, sizeof(f->url));
    if (bgStart(f)) return f;
    delete f;
    return nullptr;
}
void drop(Fetch*& f) { if (f) { f->stop = true; bgRelease(f); f = nullptr; } }
}

const Place& place() { start(); return g_place; }
bool chosen() { return g_place.name[0] && g_place.lat[0] && g_place.lon[0]; }
const Report& report() { start(); return g_report; }
u64 loadedAt() { return g_loadedAt; }
bool loading() { return g_get != nullptr; }
const char* problem() { return g_problem; }

void choose(const Place& p) {
    start();
    drop(g_get);
    g_place = p;
    setCfg("weather.name", p.name); setCfg("weather.region", p.region);
    setCfg("weather.lat", p.lat); setCfg("weather.lon", p.lon);
    g_report = Report();
    g_loadedAt = 0; g_problem = "";
    tick(true);
}

bool tick(bool now) {
    start();
    if (!chosen()) return false;
    if (g_get && g_get->finished()) {
        Report r = g_get->body ? parseReport(g_get->body, g_get->len) : Report();
        if (r.ok) {
            g_report = r;
            g_loadedAt = rtc::epoch();
            g_problem = "";
            writeAll(appDataDir(STORE_DIR), STORE_FILE, g_get->body, g_get->len);
        } else g_problem = "Прогноз не загрузился, попробую ещё раз";
        drop(g_get);
        return true;
    }
    u64 t = rtc::epoch();
    // Часы могли перевести назад: тогда прогноз "из будущего" тоже обновляем.
    bool stale = !g_loadedAt || t < g_loadedAt || t - g_loadedAt > REFRESH_S;
    bool rested = t < g_triedAt || t - g_triedAt > RETRY_S;
    if (g_get || !(now || (stale && rested))) return false;
    g_triedAt = t;
    char u[900] = "https://api.open-meteo.com/v1/forecast?latitude=";
    cat(u, g_place.lat, sizeof(u)); cat(u, "&longitude=", sizeof(u)); cat(u, g_place.lon, sizeof(u));
    cat(u, "&timezone=auto&wind_speed_unit=ms&forecast_days=7&forecast_hours=24"
           "&current=temperature_2m,apparent_temperature,relative_humidity_2m,is_day,weather_code,wind_speed_10m,wind_direction_10m,surface_pressure"
           "&hourly=temperature_2m,weather_code,is_day,precipitation_probability"
           "&daily=weather_code,temperature_2m_max,temperature_2m_min,sunrise,sunset,precipitation_probability_max", sizeof(u));
    g_get = fetch(u);
    return true;
}

void search(const char* name) {
    drop(g_seek);
    g_nfound = 0;
    char u[900] = "https://geocoding-api.open-meteo.com/v1/search?count=8&name=", enc[600];
    web::urlEncode(name, enc, sizeof(enc), false);
    cat(u, enc, sizeof(u));
    cat(u, ui::locale::english ? "&language=en" : "&language=ru", sizeof(u));
    g_seek = fetch(u);
}
bool searching() {
    if (!g_seek) return false;
    if (!g_seek->finished()) return true;
    g_nfound = g_seek->body ? parsePlaces(g_seek->body, g_seek->len, g_found, MAX_PLACES) : -1;
    drop(g_seek);
    return false;
}
int found(const Place** list) { *list = g_found; return g_nfound; }

void tempText(int t, char* out) {
    int k = 0;
    if (t) out[k++] = t < 0 ? '-' : '+';
    numToText(t < 0 ? -t : t, out + k);
    cat(out, "°", 12);
}
}

namespace yvak::desk {
using namespace yvak::ui;

void weatherWidgetTick(void*) { weather::tick(); }

void weatherPaint(Painter& p, Rect r, void*) {
    const Theme& t = theme();
    const Fonts& F = fonts();
    const weather::Report& w = weather::report();
    int x = r.x + 18;
    if (!weather::chosen() || !w.ok) {
        p.iconCentered("cloud-sun", 40, Rect(r.x, r.y + 24, r.w, 44), t.textFaint);
        const char* s = !weather::chosen() ? "Выбрать город" : weather::loading() ? "Загружаю прогноз" : "Нет прогноза";
        p.textIn(Rect(r.x, r.y + 76, r.w, 24), s, F.bodySemi, t.text, AL_CENTER | AL_VCENTER);
        return;
    }
    char a[16];
    p.textIn(Rect(x, r.y + 12, r.w - 36, 20), weather::place().name, F.small, t.textDim, AL_LEFT | AL_VCENTER | AL_ELLIPSIS);
    weather::tempText(w.temp, a);
    p.textIn(Rect(x, r.y + 34, 150, 56), a, F.display, t.text);
    p.icon(weather::codeIcon(w.code, w.day), 48, r.right() - 66, r.y + 30, t.accent);
    p.textIn(Rect(r.right() - 178, r.y + 80, 160, 18), weather::codeText(w.code), F.caption, t.textDim, AL_RIGHT | AL_VCENTER | AL_ELLIPSIS);
    int n = imin(4, w.ndays - 1), cw = (r.w - 36) / 4, y = r.y + r.h - 62;
    for (int i = 0; i < n; ++i) {
        const weather::Day& d = w.days[i + 1];
        Rect c(x + i * cw, y, cw, 52);
        p.textIn(Rect(c.x, c.y, c.w, 14), rtc::weekdayShort(d.weekday), F.caption, t.textDim, AL_CENTER | AL_VCENTER);
        p.iconCentered(weather::codeIcon(d.code, true), 18, Rect(c.x, c.y + 14, c.w, 20), t.text);
        weather::tempText(d.high, a);
        p.textIn(Rect(c.x, c.y + 34, c.w, 16), a, F.small, t.text, AL_CENTER | AL_VCENTER);
    }
}
bool weatherClick(Rect, int, int, void*) { launch("weather"); return true; }

namespace {
class WeatherWin : public Form {
public:
    TextField* what;
    ListView* list;
    Button *bCity, *bRefresh;
    bool picking = false, waiting = false;

    WeatherWin() : Form("Погода", 820, 600) {
        placeKey = "Погода";
        minW = 640; minH = 520;
        WeatherWin* self = this;
        weather::place();
        bCity = add(new Button("Город", BTN_SECONDARY, "search"));
        bCity->onClick = [self]() { self->pick(!self->picking); };
        bRefresh = add(new Button("", BTN_ICON, "refresh-cw"));
        bRefresh->onClick = [self]() { weather::tick(true); self->invalidate(); };
        what = add(new TextField("Название города"));
        what->onEnter = [self]() { self->go(); };
        list = add(new ListView());
        list->rowH = 52;
        list->count = []() { const weather::Place* l; int n = weather::found(&l); return n > 0 ? n : 0; };
        list->paintRow = [](Painter& p, int i, Rect r, bool sel, bool hov) {
            const weather::Place* l;
            if (i >= weather::found(&l)) return;
            const Theme& t = theme();
            if (sel || hov) p.fillRound(r.inset(2), 6, sel ? t.accentSoft : t.hover);
            p.textIn(Rect(r.x + 14, r.y + 6, r.w - 28, 20), l[i].name, fonts().bodySemi, t.text, AL_LEFT | AL_VCENTER | AL_ELLIPSIS);
            p.textIn(Rect(r.x + 14, r.y + 27, r.w - 28, 18), l[i].region, fonts().small, t.textDim, AL_LEFT | AL_VCENTER | AL_ELLIPSIS);
        };
        auto take = [self](int i) {
            const weather::Place* l;
            if (i < 0 || i >= weather::found(&l)) return;
            weather::choose(l[i]);
            self->pick(false);
        };
        list->onActivate = take;
        list->onSelect = take;
        scopy(list->emptyText, "Введите город и нажмите Enter", sizeof(list->emptyText));
        setTimer(150);
        pick(!weather::chosen());
    }
    static void scopy(char* d, const char* s, int cap) { int i = 0; for (; s[i] && i < cap - 1; ++i) d[i] = s[i]; d[i] = 0; }

    void pick(bool on) {
        picking = on;
        what->visible = list->visible = on;
        bRefresh->visible = !on;
        bCity->visible = !on || weather::chosen();
        bCity->setText(on ? "Назад" : "Город");
        if (on) { setFocus(what); what->selectAll(); }
        layout();
        invalidate();
    }
    void go() {
        if (!what->length()) return;
        weather::search(what->value());
        waiting = true;
        list->reset();
        scopy(list->emptyText, "Ищу", sizeof(list->emptyText));
    }
    void layout() override {
        int W = clientW();
        bCity->setRect(Rect(W - 16 - 110, 14, 110, 36));
        bRefresh->setRect(Rect(W - 16 - 110 - 44, 14, 36, 36));
        what->setRect(Rect(16, 14, W - 32 - (bCity->visible ? 118 : 0), 36));
        list->setRect(Rect(16, 64, W - 32, clientH() - 80));
    }
    void onTimer() override {
        Form::onTimer();
        if (waiting && !weather::searching()) {
            waiting = false;
            const weather::Place* l;
            int n = weather::found(&l);
            scopy(list->emptyText, n < 0 ? "Не получилось спросить: проверьте интернет" : "Такого города нет", sizeof(list->emptyText));
            invalidate();
        }
        if (weather::tick()) invalidate();
    }

    void paintContent(Painter& p) override {
        const Theme& t = theme();
        const Fonts& F = fonts();
        int W = clientW(), H = clientH();
        p.fill(Rect(0, 0, W, H), t.window);
        if (picking) return;
        const weather::Report& w = weather::report();
        const weather::Place& at = weather::place();
        p.textIn(Rect(24, 14, W - 220, 24), at.name, F.title, t.text, AL_LEFT | AL_VCENTER | AL_ELLIPSIS);
        p.textIn(Rect(24, 40, W - 220, 18), at.region, F.small, t.textDim, AL_LEFT | AL_VCENTER | AL_ELLIPSIS);
        if (!w.ok) {
            const char* s = weather::problem()[0] ? weather::problem() : "Загружаю прогноз";
            paintEmptyState(p, Rect(0, 60, W, H - 60), "cloud-sun", s, "");
            return;
        }
        now(p, w, Rect(24, 72, W - 48, 128));
        hours(p, w, Rect(24, 212, W - 48, 120));
        days(p, w, Rect(24, 344, W - 48, H - 344 - 34));
        char s[96] = "";
        const char* from = weather::problem()[0] ? weather::problem() : "Данные Open-Meteo.com";
        for (const char* c = locale::tr(from); *c && strlen(s) < 90; ++c) { int n = (int)strlen(s); s[n] = *c; s[n + 1] = 0; }
        p.textIn(Rect(24, H - 28, W - 48, 18), s, F.caption, t.textFaint);
    }

    static void card(Painter& p, Rect r) {
        const Theme& t = theme();
        p.fillRound(r, 10, t.card);
        p.strokeRound(r, 10, 1.5f, t.ink);
    }
    void now(Painter& p, const weather::Report& w, Rect r) {
        const Theme& t = theme();
        const Fonts& F = fonts();
        card(p, r);
        p.icon(weather::codeIcon(w.code, w.day), 64, r.x + 24, r.y + 32, t.accent);
        char a[16];
        weather::tempText(w.temp, a);
        p.textIn(Rect(r.x + 112, r.y + 18, 220, 56), a, F.display, t.text);
        p.textIn(Rect(r.x + 112, r.y + 82, 240, 24), weather::codeText(w.code), F.sub, t.text, AL_LEFT | AL_VCENTER | AL_ELLIPSIS);
        char v[4][64] = {};
        auto put = [](char* d, const char* s) { int n = (int)strlen(d); for (int i = 0; s[i] && n < 63; ++i) d[n++] = s[i]; d[n] = 0; };
        weather::tempText(w.feels, v[0]);
        numToText(w.wind, v[1]); put(v[1], locale::part(" м/с, ")); put(v[1], locale::tr(weather::windName(w.windFrom)));
        numToText(w.humidity, v[2]); put(v[2], "%");
        numToText(w.mmHg, v[3]); put(v[3], locale::part(" мм рт. ст."));
        static const char* const NAME[] = { "Ощущается", "Ветер", "Влажность", "Давление" };
        static const char* const ICON[] = { "thermometer", "wind", "droplets", "gauge" };
        int x = r.x + r.w / 2 + 10;
        for (int i = 0; i < 4; ++i) {
            int y = r.y + 12 + i * 27;
            p.icon(ICON[i], 16, x, y + 4, t.textDim);
            p.textIn(Rect(x + 26, y, 100, 24), NAME[i], F.small, t.textDim);
            p.textIn(Rect(x + 126, y, r.right() - x - 136, 24), v[i], F.small, t.text, AL_LEFT | AL_VCENTER | AL_ELLIPSIS);
        }
    }
    void hours(Painter& p, const weather::Report& w, Rect r) {
        const Theme& t = theme();
        const Fonts& F = fonts();
        card(p, r);
        int n = iclamp((r.w - 16) / 60, 1, imax(1, w.nhours)), cw = (r.w - 16) / n;
        for (int i = 0; i < n && i < w.nhours; ++i) {
            const weather::Hour& h = w.hours[i];
            Rect c(r.x + 8 + i * cw, r.y + 8, cw, r.h - 16);
            char a[16];
            numToText(h.hour, a); int k = (int)strlen(a); a[k++] = ':'; a[k++] = '0'; a[k++] = '0'; a[k] = 0;
            p.textIn(Rect(c.x, c.y, c.w, 18), i ? a : "Сейчас", F.caption, t.textDim, AL_CENTER | AL_VCENTER);
            p.iconCentered(weather::codeIcon(h.code, h.day), 24, Rect(c.x, c.y + 22, c.w, 28), t.text);
            weather::tempText(h.temp, a);
            p.textIn(Rect(c.x, c.y + 54, c.w, 22), a, F.bodySemi, t.text, AL_CENTER | AL_VCENTER);
            if (h.rain >= 10) { numToText(h.rain, a); k = (int)strlen(a); a[k++] = '%'; a[k] = 0; p.textIn(Rect(c.x, c.y + 80, c.w, 18), a, F.caption, t.accent, AL_CENTER | AL_VCENTER); }
        }
    }
    void days(Painter& p, const weather::Report& w, Rect r) {
        const Theme& t = theme();
        const Fonts& F = fonts();
        card(p, r);
        if (!w.ndays) return;
        int lo = 100, hi = -100, rh = (r.h - 12) / w.ndays;
        for (int i = 0; i < w.ndays; ++i) { lo = imin(lo, w.days[i].low); hi = imax(hi, w.days[i].high); }
        for (int i = 0; i < w.ndays; ++i) {
            const weather::Day& d = w.days[i];
            Rect c(r.x + 16, r.y + 6 + i * rh, r.w - 32, rh);
            char a[16], b[16];
            numToText(d.day, b);
            p.textIn(Rect(c.x, c.y, 70, c.h), i ? rtc::weekdayShort(d.weekday) : "Сегодня", F.bodySemi, d.weekday == 0 || d.weekday == 6 ? t.accent : t.text);
            p.textIn(Rect(c.x + 74, c.y, 30, c.h), b, F.small, t.textDim, AL_RIGHT | AL_VCENTER);
            p.iconCentered(weather::codeIcon(d.code, true), 20, Rect(c.x + 118, c.y, 28, c.h), t.text);
            p.textIn(Rect(c.x + 156, c.y, imax(60, c.w - 480), c.h), weather::codeText(d.code), F.small, t.textDim, AL_LEFT | AL_VCENTER | AL_ELLIPSIS);
            int bx = c.right() - 220, bw = 150, span = imax(1, hi - lo);
            weather::tempText(d.low, a); weather::tempText(d.high, b);
            p.textIn(Rect(bx - 56, c.y, 46, c.h), a, F.small, t.textDim, AL_RIGHT | AL_VCENTER);
            p.textIn(Rect(bx + bw + 10, c.y, 50, c.h), b, F.bodySemi, t.text);
            Rect bar(bx, c.y + c.h / 2 - 4, bw, 8);
            p.fillRound(bar, 4, t.hover);
            int x0 = bw * (d.low - lo) / span, x1 = bw * (d.high - lo) / span;
            p.fillRound(Rect(bar.x + imin(x0, bw - 8), bar.y, imax(8, x1 - x0), 8), 4, t.accent);
        }
    }
};
}

Window* launchWeather(const char*) {
    WeatherWin* w = new WeatherWin();
    w->centerOn(nullptr);
    wm::add(w, true);
    return w;
}
}
