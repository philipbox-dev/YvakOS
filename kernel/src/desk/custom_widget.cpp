// ЫвакОС - свои виджеты: реестр файлов, отрисовка элементов, щелчок по кнопке.
#include "custom_widget.hpp"
#include "applist.hpp"
#include "fileutil.hpp"
#include "../drivers/hwinfo.hpp"
#include "../drivers/rtc.hpp"
#include "../mem/pmm.hpp"
#include "../audio/audio.hpp"
#include "../ui/image.hpp"
#include "../lib/string.h"
#include "../mem/meminfo.hpp"

namespace yvak::desk {
namespace {
constexpr const char* USER_DIR = "Виджеты";
constexpr int FILE_CAP = 160;

struct Slot {
    char path[FILE_CAP];
    char name[yw::NAME_CAP];
    bool live;
};
Slot g_slot[MAX_CUSTOM];
ExtWidget g_ext[MAX_CUSTOM];
bool g_scanned = false;
u32 g_gen = 1;

struct CustomState {
    int slot;
    u32 gen;
    yw::Doc* doc;
    YwImages* imgs;
};

void scopy(char* d, const char* s, int cap) { int i = 0; if (s) for (; s[i] && i < cap - 1; ++i) d[i] = s[i]; d[i] = 0; }

void slotKey(char* out, int i) {
    scopy(out, "cwidget.", 16);
    int k = 8;
    if (i >= 10) out[k++] = (char)('0' + i / 10);
    out[k++] = (char)('0' + i % 10);
    out[k] = 0;
}

bool loadDoc(const char* path, yw::Doc& d) {
    fs::Node* f = fs::resolve(path, nullptr);
    if (!f || f->isDir) return false;
    int len = 0;
    char* data = readAll(f, &len);
    if (!data) return false;
    bool ok = yw::parse(data, len, d);
    freeBytes(data);
    return ok;
}

void customPaint(Painter& p, Rect r, void* st);
bool customClick(Rect r, int x, int y, void* st);

void fillExt(int i, const yw::Doc& d) {
    ExtWidget& e = g_ext[i];
    e.info.kind = WK_CUSTOM_FIRST + i;
    e.info.name = g_slot[i].name;
    e.info.icon = "blocks";
    e.info.w = d.w;
    e.info.h = d.h;
    e.desc = "Свой виджет из Конструктора";
    e.tickMs = 1000;
    e.bare = !d.card;
    e.stateSize = sizeof(CustomState);
    e.init = nullptr;
    e.tick = nullptr;
    e.paint = customPaint;
    e.click = customClick;
}

// Слоты из настроек, потом новые файлы из папки в свободные места.
void scan() {
    g_scanned = true;
    auto* doc = new yw::Doc;
    if (!doc) return;
    for (int i = 0; i < MAX_CUSTOM; ++i) {
        char key[16];
        slotKey(key, i);
        scopy(g_slot[i].path, cfg(key, ""), FILE_CAP);
        g_slot[i].live = false;
    }
    if (fs::Node* dir = userDir(USER_DIR)) {
        fs::list(dir);
        for (fs::Node* c = dir->firstChild; c; c = c->nextSibling) {
            if (c->isDir || !hasExt(c->name, ".ywidget")) continue;
            char path[FILE_CAP];
            fs::pathOf(c, path, sizeof(path));
            int at = -1;
            for (int i = 0; i < MAX_CUSTOM && at < 0; ++i) if (!strcmp(g_slot[i].path, path)) at = i;
            for (int i = 0; i < MAX_CUSTOM && at < 0; ++i) if (!g_slot[i].path[0]) {
                at = i;
                scopy(g_slot[i].path, path, FILE_CAP);
                char key[16];
                slotKey(key, i);
                setCfg(key, path);
            }
        }
    }
    for (int i = 0; i < MAX_CUSTOM; ++i) {
        if (!g_slot[i].path[0] || !loadDoc(g_slot[i].path, *doc)) continue;
        g_slot[i].live = true;
        scopy(g_slot[i].name, doc->name[0] ? doc->name : "Свой виджет", yw::NAME_CAP);
        fillExt(i, *doc);
    }
    delete doc;
}

void ensure() { if (!g_scanned) scan(); }

void customPaint(Painter& p, Rect r, void* st) {
    auto* cs = static_cast<CustomState*>(st);
    const Theme& t = theme();
    if (!cs) return;
    if (!cs->doc || cs->gen != g_gen) {
        if (!cs->doc) cs->doc = new yw::Doc;
        if (!cs->imgs) cs->imgs = new YwImages;
        if (cs->imgs) cs->imgs->release();
        cs->gen = g_gen;
        if (cs->doc && !(cs->slot >= 0 && cs->slot < MAX_CUSTOM && loadDoc(g_slot[cs->slot].path, *cs->doc))) {
            delete cs->doc;
            cs->doc = nullptr;
        }
    }
    if (!cs->doc || !cs->imgs) {
        p.textIn(r, "Файл виджета не найден", fonts().small, t.textDim, AL_CENTER | AL_VCENTER);
        return;
    }
    ywPaint(p, r, *cs->doc, *cs->imgs, false);
}

bool customClick(Rect r, int x, int y, void* st) {
    auto* cs = static_cast<CustomState*>(st);
    return cs && cs->doc && ywClick(r, x, y, *cs->doc);
}

Color orTheme(u32 c, Color def) { return c ? (Color)c : def; }

int alignFlag(int a) { return a == yw::A_CENTER ? AL_CENTER : a == yw::A_RIGHT ? AL_RIGHT : AL_LEFT; }
}

void YwImages::release() {
    for (int i = 0; i < N; ++i) { img[i].release(); path[i][0] = 0; failed[i] = false; }
}

const Surface* YwImages::get(const char* p) {
    if (!p || !p[0]) return nullptr;
    int freeAt = -1;
    for (int i = 0; i < N; ++i) {
        if (path[i][0] && !strcmp(path[i], p)) return failed[i] ? nullptr : &img[i];
        if (!path[i][0] && freeAt < 0) freeAt = i;
    }
    if (freeAt < 0) { freeAt = 0; img[0].release(); }
    scopy(path[freeAt], p, yw::ARG_CAP);
    failed[freeAt] = true;
    fs::Node* f = fs::resolve(p, nullptr);
    if (!f || f->isDir) return nullptr;
    int len = 0;
    char* data = readAll(f, &len);
    if (!data) return nullptr;
    bool ok = decodeImage((const u8*)data, (u64)len, img[freeAt]);
    freeBytes(data);
    failed[freeAt] = !ok;
    return ok ? &img[freeAt] : nullptr;
}

void customWidgetsScan() { scan(); }

int customWidgetCount() {
    ensure();
    int n = 0;
    for (const Slot& s : g_slot) n += s.live;
    return n;
}

const ExtWidget* customWidgetAt(int i) {
    ensure();
    for (int k = 0; k < MAX_CUSTOM; ++k) {
        if (!g_slot[k].live) continue;
        if (i-- == 0) return &g_ext[k];
    }
    return nullptr;
}

const ExtWidget* customWidgetByKind(int kind) {
    ensure();
    int i = kind - WK_CUSTOM_FIRST;
    return i >= 0 && i < MAX_CUSTOM && g_slot[i].live ? &g_ext[i] : nullptr;
}

void customWidgetsChanged() {
    ++g_gen;
    scan();
    desktopRepaint();
}

int customKindForPath(const char* path) {
    scan();
    for (int i = 0; i < MAX_CUSTOM; ++i) if (g_slot[i].live && !strcmp(g_slot[i].path, path)) return WK_CUSTOM_FIRST + i;
    return -1;
}

void customStateInit(void* st, int kind) {
    auto* cs = static_cast<CustomState*>(st);
    if (!cs) return;
    cs->slot = kind - WK_CUSTOM_FIRST;
    cs->gen = 0;
    cs->doc = nullptr;
    cs->imgs = nullptr;
}

void customStateRelease(void* st) {
    auto* cs = static_cast<CustomState*>(st);
    if (!cs) return;
    if (cs->imgs) { cs->imgs->release(); delete cs->imgs; }
    delete cs->doc;
    cs->doc = nullptr;
    cs->imgs = nullptr;
}

void ywValues(yw::Values& v) {
    rtc::DateTime d = rtc::local();
    v.hour = d.hour; v.minute = d.minute; v.second = d.second;
    v.day = d.day; v.month = d.month; v.year = d.year; v.weekday = d.weekday;
    v.weekdayName = rtc::weekdayName(d.weekday);
    v.monthName = rtc::monthName(d.month);
    v.cpu = hw::loadNow();
    v.mem = meminfo::usedPct();
    const fs::Stats& s = diskStats();
    v.disk = s.persistCap ? (int)(s.persistBytes * 100 / s.persistCap) : 0;
    v.volume = audio::volume();
    v.user = userName();
}

Rect ywElemRect(Rect r, const yw::Doc& d, int i) {
    const yw::Elem& e = d.e[i];
    int dw = imax(1, d.w), dh = imax(1, d.h);
    return Rect(r.x + e.x * r.w / dw, r.y + e.y * r.h / dh, imax(1, e.w * r.w / dw), imax(1, e.h * r.h / dh));
}

void ywPaint(Painter& p, Rect r, const yw::Doc& d, YwImages& imgs, bool editor) {
    const Theme& t = theme();
    yw::Values v;
    ywValues(v);
    if (d.bg) p.fillRound(r, (float)RADIUS_L, d.bg);
    // Растяжение: шрифт берёт меньшее из двух, чтобы текст не вылез из рамки.
    int scaleK = imin(r.w * 1000 / imax(1, d.w), r.h * 1000 / imax(1, d.h));
    char text[256];
    for (int i = 0; i < d.n; ++i) {
        const yw::Elem& e = d.e[i];
        Rect er = ywElemRect(r, d, i);
        int size = imax(8, e.size * scaleK / 1000);
        switch (e.type) {
            case yw::T_TEXT:
                yw::expand(e.text, v, text, sizeof(text));
                p.textIn(er, text, font(size, e.bold ? BOLD : REGULAR), orTheme(e.color, t.text), alignFlag(e.align) | AL_VCENTER | AL_ELLIPSIS);
                break;
            case yw::T_RECT:
                p.fillRound(er, (float)imin(e.radius, imin(er.w, er.h) / 2), orTheme(e.color, t.accentSoft));
                if (e.bg) p.strokeRound(er, (float)imin(e.radius, imin(er.w, er.h) / 2), 2, e.bg);
                break;
            case yw::T_CIRCLE:
                p.fillCircle(er.x + er.w / 2.0f, er.y + er.h / 2.0f, imin(er.w, er.h) / 2.0f, orTheme(e.color, t.accent));
                if (e.bg) p.strokeCircle(er.x + er.w / 2.0f, er.y + er.h / 2.0f, imin(er.w, er.h) / 2.0f, 2, e.bg);
                break;
            case yw::T_IMAGE: {
                const Surface* img = imgs.get(e.arg);
                if (img) p.blitScaledRound(*img, er, (float)imin(e.radius, imin(er.w, er.h) / 2));
                else if (editor) {
                    p.fillRound(er, 6, t.hover);
                    p.iconCentered("image", imin(32, imin(er.w, er.h) - 4), er, t.textDim);
                }
                break;
            }
            case yw::T_BAR: {
                int val = yw::sourceValue(e.source, v);
                float rad = (float)imin(e.radius, er.h / 2);
                p.fillRound(er, rad, orTheme(e.bg, t.hover));
                int fw = er.w * val / 1000;
                if (fw > 0) p.fillRound(Rect(er.x, er.y, imax(fw, er.h), er.h), rad, orTheme(e.color, t.accent));
                break;
            }
            case yw::T_RING: {
                int val = yw::sourceValue(e.source, v);
                float cx = er.x + er.w / 2.0f, cy = er.y + er.h / 2.0f;
                float th = fmaxf_(3, imin(er.w, er.h) / 9.0f);
                float rad = imin(er.w, er.h) / 2.0f - th / 2;
                p.strokeCircle(cx, cy, rad, th, orTheme(e.bg, t.hover));
                const float START = -1.5707963f, TWO_PI = 6.2831853f;
                if (val > 0) p.arc(cx, cy, rad, th, START, START + TWO_PI * val / 1000.0f, orTheme(e.color, t.accent));
                if (e.text[0]) {
                    yw::expand(e.text, v, text, sizeof(text));
                    p.textIn(er, text, font(imax(10, (int)(rad * 0.55f)), BOLD), t.text, AL_CENTER | AL_VCENTER);
                }
                break;
            }
            case yw::T_ICON:
                p.iconCentered(e.arg[0] ? e.arg : "star", imin(size, imin(er.w, er.h)), er, orTheme(e.color, t.text));
                break;
            case yw::T_BUTTON: {
                float rad = (float)imin(e.radius, er.h / 2);
                p.fillRound(er, rad, orTheme(e.color, t.accent));
                yw::expand(e.text, v, text, sizeof(text));
                p.textIn(er, text, font(size, BOLD), orTheme(e.bg, t.onAccent), AL_CENTER | AL_VCENTER | AL_ELLIPSIS);
                break;
            }
            default: break;
        }
    }
}

bool ywClick(Rect r, int x, int y, const yw::Doc& d) {
    for (int i = d.n - 1; i >= 0; --i) {
        if (d.e[i].type != yw::T_BUTTON || !ywElemRect(r, d, i).contains(x, y)) continue;
        if (d.e[i].arg[0]) launch(d.e[i].arg);
        return true;
    }
    return false;
}
}
