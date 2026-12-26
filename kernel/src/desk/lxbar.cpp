// ЫвакОС - панель Ындекса на WebKit. Гамма та же, что у главной страницы (фон, карточка,
// чернила, акцент из "Оформления"), и тот же приём: толстая рамка чернилами и тень
// чернилами со сдвигом вправо-вниз. Раньше тут были три стрелки и голая строка адреса,
// а браузер вроде как Ындекс.
#include "lxbar.hpp"
#include "applist.hpp"
#include "../lib/string.h"

namespace yvak::desk::lxbar {
namespace {
using namespace yvak::ui;

constexpr int LOGO = 28, BTN = 34, GAP = 4, PAD = 8, SHADOW = 3;
constexpr int TAB_MAX_W = 220, TAB_MIN_W = 90, TAB_GAP = 6, CLOSE = 18;

int tabWidth(const Model& m, int width) {
    int avail = width - (PAD + LOGO + 12) - (BTN + PAD);
    int n = m.count > 0 ? m.count : 1;
    int w = (avail - TAB_GAP * n) / n;
    return w > TAB_MAX_W ? TAB_MAX_W : w < TAB_MIN_W ? TAB_MIN_W : w;
}

Rect logoRect() { return Rect(PAD, (TABS_H - LOGO) / 2 + 1, LOGO, LOGO); }
Rect tabRect(const Model& m, int width, int i) {
    int tw = tabWidth(m, width), x0 = PAD + LOGO + 12;
    return Rect(x0 + i * (tw + TAB_GAP), 7, tw, TABS_H - 7);
}
Rect tabCloseRect(const Rect& t) { return Rect(t.right() - CLOSE - 8, t.y + (t.h - CLOSE) / 2, CLOSE, CLOSE); }
Rect newTabRect(const Model& m, int width) {
    Rect last = tabRect(m, width, m.count > 0 ? m.count - 1 : 0);
    int x = m.count > 0 ? last.right() + TAB_GAP : last.x;
    return Rect(x, (TABS_H - 28) / 2 + 2, 28, 28);
}
// Кнопки панели: назад, вперёд, обновить, домой слева; меню справа.
Rect toolBtn(int i) { return Rect(PAD + i * (BTN + GAP), TABS_H + (TOOL_H - BTN) / 2, BTN, BTN); }
Rect menuRect(int width) { return Rect(width - PAD - BTN, TABS_H + (TOOL_H - BTN) / 2, BTN, BTN); }
Rect starRect(int width) { Rect u = urlRect(width); return Rect(u.right() - 30, u.y + (u.h - 24) / 2, 24, 24); }

// Карточка в стиле главной: тень чернилами со сдвигом, заливка, рамка.
void chunky(Painter& p, Rect r, float radius, Color fill, Color ink, int shadow) {
    if (shadow) p.fillRound(r.offset(shadow, shadow), radius, ink);
    p.fillRound(r, radius, fill);
    p.strokeRound(r, radius, 2, ink);
}

bool startsWith(const char* s, const char* p) { while (*p) if (*s++ != *p++) return false; return true; }

// В строке адреса без "https://": хозяин сайта виден сразу, а схему показывает замок.
const char* shownUrl(const char* u) {
    if (startsWith(u, "https://")) return u + 8;
    if (startsWith(u, "http://")) return u + 7;
    return u;
}

void paintTabs(Painter& p, const Model& m, int width, const BrowserPalette& c) {
    Rect l = logoRect();
    chunky(p, l, 8, c.accent, c.ink, 2);
    p.textIn(l, "Ы", font(17, BOLD), c.onAccent, AL_CENTER | AL_VCENTER);
    const Face* f = font(13, MEDIUM);
    for (int i = 0; i < (m.count > 0 ? m.count : 1); ++i) {
        Rect t = tabRect(m, width, i);
        bool act = i == m.active, hov = m.hover == H_TAB + i * 2 || m.hover == H_TAB + i * 2 + 1;
        if (act) {
            // Активная вкладка сливается с панелью под ней: снизу без рамки.
            Rect body(t.x, t.y, t.w, t.h + 4);
            p.fillRound4(body.offset(SHADOW, 0), 10, 10, 0, 0, c.ink);
            p.fillRound4(body, 10, 10, 0, 0, c.card);
            p.strokeRound(Rect(t.x, t.y, t.w, t.h + 12), 10, 2, c.ink);
            p.fill(Rect(t.x + 2, t.bottom(), t.w - 4 + SHADOW, 12), c.card);
        } else if (hov) {
            p.fillRound(t.inset(0, 3), 9, withAlpha(c.card, 150));
        }
        const Tab* tab = m.count > 0 ? &m.tabs[i] : nullptr;
        const char* title = tab && tab->title[0] ? tab->title : "Новая вкладка";
        bool loading = tab && (tab->flags & YW_TAB_LOADING);
        p.icon(loading ? "rotate-cw" : "globe", 14, t.x + 10, t.y + (t.h - 14) / 2, loading ? c.accent : act ? c.text : c.dim);
        int closeW = act || hov ? CLOSE + 10 : 4;
        p.textIn(Rect(t.x + 30, t.y, t.w - 34 - closeW, t.h), title, f, act ? c.text : c.dim, AL_LEFT | AL_VCENTER | AL_ELLIPSIS);
        if (act || hov) {
            Rect x = tabCloseRect(t);
            if (m.hover == H_TAB + i * 2 + 1) p.fillRound(x, 5, withAlpha(c.ink, 40));
            p.iconCentered("x", 12, x, c.text);
        }
    }
    Rect plus = newTabRect(m, width);
    if (m.hover == H_NEWTAB) chunky(p, plus, 8, c.card, c.ink, 0);
    p.iconCentered("plus", 16, plus, c.text);
}

void paintTools(Painter& p, const Model& m, int width, const BrowserPalette& c) {
    Rect bar(0, TABS_H, width, TOOL_H);
    p.fill(bar, c.card);
    p.fill(Rect(0, HEIGHT - 2, width, 2), c.ink);
    static const char* const ICON[4] = { "arrow-left", "arrow-right", "rotate-cw", "house" };
    bool on[4] = { (m.state & YW_ST_BACK) != 0, (m.state & YW_ST_FORWARD) != 0, true, true };
    for (int i = 0; i < 4; ++i) {
        Rect r = toolBtn(i);
        if (m.hover == H_BACK + i && on[i]) chunky(p, r, 9, c.bg, c.ink, 0);
        const char* ic = i == 2 && (m.state & YW_ST_LOADING) ? "x" : ICON[i];
        p.iconCentered(ic, 18, r, on[i] ? c.text : withAlpha(c.dim, 140));
    }
    Rect mr = menuRect(width);
    if (m.hover == H_MENU) chunky(p, mr, 9, c.bg, c.ink, 0);
    p.iconCentered("ellipsis-vertical", 18, mr, c.text);

    Rect u = urlRect(width);
    chunky(p, u, 11, m.editing ? c.card : c.bg, c.ink, m.editing ? SHADOW : 2);
    const char* url = m.url ? m.url : "";
    bool secure = startsWith(url, "https://"), local = startsWith(url, "yvak://") || !*url;
    p.icon(m.editing || local ? "search" : secure ? "lock" : "globe", 15, u.x + 12, u.y + (u.h - 15) / 2,
           secure && !m.editing ? c.accent : c.dim);
    const Face* uf = font(14);
    Rect tr(u.x + 36, u.y, u.w - 36 - 40, u.h);
    if (m.editing) {
        int tw = textWidth(uf, m.edit);
        if (m.editFresh && *m.edit) p.fillRound(Rect(tr.x - 2, u.y + 7, tw + 4 < tr.w ? tw + 4 : tr.w, u.h - 14), 4, withAlpha(c.accent, 70));
        p.textIn(tr, m.edit, uf, c.text, AL_LEFT | AL_VCENTER | AL_ELLIPSIS);
        // Курсор в конце текста: и после щелчка (всё выделено), и в пустой строке.
        int cx = tr.x + (tw < tr.w - 2 ? tw + (m.editFresh && *m.edit ? 3 : 0) : tr.w - 2);
        if (m.caret) p.fill(Rect(cx, u.y + 9, 2, u.h - 18), c.accent);
    } else if (local) {
        p.textIn(tr, "Адрес или поиск", uf, c.dim, AL_LEFT | AL_VCENTER);
    } else {
        p.textIn(tr, shownUrl(url), uf, c.text, AL_LEFT | AL_VCENTER | AL_ELLIPSIS);
    }
    if (!local && !m.editing) {
        Rect s = starRect(width);
        if (m.hover == H_STAR) p.fillRound(s.inset(-3, -3), 6, withAlpha(c.ink, 30));
        p.iconCentered(m.marked ? "star" : "star", 16, s, m.marked ? c.accent : c.dim);
        if (m.marked) p.fillCircle((float)s.right() - 3, (float)s.y + 4, 3, c.accent);
    }
    if ((m.state & YW_ST_LOADING) && m.progress < 1000) {
        int w = width * (int)(m.progress < 60 ? 60 : m.progress) / 1000;
        p.fill(Rect(0, HEIGHT - 4, w, 4), c.accent);
    }
}
}

Rect urlRect(int width) {
    int x = toolBtn(4).x + 6, right = menuRect(width).x - 10;
    return Rect(x, TABS_H + (TOOL_H - 34) / 2, right - x, 34);
}

int hit(const Model& m, int width, int x, int y) {
    if (y < 0 || y >= HEIGHT) return H_NONE;
    if (y < TABS_H) {
        if (logoRect().contains(x, y)) return H_LOGO;
        for (int i = 0; i < (m.count > 0 ? m.count : 1); ++i) {
            Rect t = tabRect(m, width, i);
            if (!t.contains(x, y)) continue;
            return tabCloseRect(t).contains(x, y) ? H_TAB + i * 2 + 1 : H_TAB + i * 2;
        }
        return newTabRect(m, width).contains(x, y) ? H_NEWTAB : H_NONE;
    }
    for (int i = 0; i < 4; ++i) if (toolBtn(i).contains(x, y)) return H_BACK + i;
    if (menuRect(width).contains(x, y)) return H_MENU;
    if (!m.editing && starRect(width).contains(x, y)) return H_STAR;
    if (urlRect(width).contains(x, y)) return H_URL;
    return H_NONE;
}

void paint(Painter& p, const Model& m, int width) {
    BrowserPalette c = browserPalette();
    p.fill(Rect(0, 0, width, TABS_H), c.bg);
    // Панель поверх вкладок: низ активной вкладки уходит под неё и не режет строку адреса.
    paintTabs(p, m, width, c);
    paintTools(p, m, width, c);
}
}
