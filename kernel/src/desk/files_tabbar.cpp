// ЫвакОС - полоса вкладок Файлов и Терминала (см. files_tabbar.hpp).
#include "files_tabbar.hpp"
#include "../ui/skin.hpp"

namespace yvak::desk {
namespace {
constexpr int MAX_W = 230, MIN_W = 104, PIN_W = 44, GAP = 3, PAD = 6, CLOSE = 22, PLUS = 34, TOOL = 34;
constexpr int DRAG_START = 6, TEAR = 48;
}

Color tabTint(int i) {
    static const u32 C[TAB_TINTS] = { 0, 0xE5533D, 0xF2A93B, 0x4FB477, 0x3FA7D6, 0x7C6FDB, 0xD765A3 };
    return i > 0 && i < TAB_TINTS ? rgb(C[i]) : 0;
}

int TabBar::view(Rect strip) const { return imax(60, strip.w - PAD * 2 - PLUS - ntools * TOOL); }

int TabBar::width(Rect strip, const FileTabs& t, int i) const {
    if (t.tab[i].pinned) return PIN_W;
    int pins = t.pinnedCount(), rest = imax(1, t.n - pins);
    return iclamp((view(strip) - pins * (PIN_W + GAP)) / rest - GAP, MIN_W, MAX_W);
}

int TabBar::target(Rect strip, const FileTabs& t, int i) const {
    int x = 0;
    for (int k = 0; k < i; ++k) x += width(strip, t, k) + GAP;
    return x;
}

// Полоса поменялась (открыли, закрыли, растянули окно): вкладки сразу на местах,
// активная видна целиком. Плавно едут только соседи перетаскиваемой.
void TabBar::sync(Rect strip, const FileTabs& t) {
    if (t.n != n_ || strip.w != w_) {
        if (t.n != n_) { down_ = -1; lifted_ = tearing_ = false; }
        n_ = t.n; w_ = strip.w; cur_ = -1;
        for (int i = 0; i < t.n; ++i) pos_[i] = (float)target(strip, t, i);
        moving_ = false;
    }
    int total = target(strip, t, t.n), v = view(strip);
    if (cur_ != t.cur && t.cur >= 0) {
        cur_ = t.cur;
        int x = target(strip, t, cur_), w = width(strip, t, cur_);
        if (x < scroll_) scroll_ = x;
        if (x + w > scroll_ + v) scroll_ = x + w - v;
    }
    scroll_ = iclamp(scroll_, 0, imax(0, total - v));
}

Rect TabBar::rect(Rect strip, const FileTabs& t, int i) const {
    int x = strip.x + PAD + (int)pos_[i] - scroll_;
    if (lifted_ && i == down_) x = iclamp(dragX_ - grab_, strip.x + 2, strip.x + PAD + view(strip) - 20);
    return Rect(x, strip.y + 5, width(strip, t, i), strip.h - 5);
}

Rect TabBar::closeRect(Rect r) const { return Rect(r.right() - CLOSE - 7, r.y + (r.h - CLOSE) / 2, CLOSE, CLOSE); }

Rect TabBar::plusRect(Rect strip, const FileTabs& t) const {
    int x = imin(target(strip, t, t.n) - scroll_, view(strip));
    return Rect(strip.x + PAD + x + 1, strip.y + 7, PLUS - 4, strip.h - 12);
}

Rect TabBar::toolRect(Rect strip, int i) const {
    return Rect(strip.right() - 4 - (ntools - i) * TOOL, strip.y + 6, TOOL - 3, strip.h - 11);
}

void TabBar::paintTab(Painter& p, Rect r, const FileTabs& t, int i, bool lifted) {
    const Theme& th = theme();
    const Fonts& F = fonts();
    const FileTab& tab = t.tab[i];
    bool act = i == t.cur, hov = i == hover_ && !lifted_;
    Color fg = custom ? front : th.text, page = custom ? back : th.window;
    Color dim = mix(page, fg, custom ? 165 : 180);
    Color mark = tab.tint ? tabTint(tab.tint) : custom ? this->mark : th.accent;
    constexpr float R = 9;

    if (lifted) p.shadow(r.offset(0, 2), R, 14, rgba(0x000000, 90), 3);
    if (act || lifted) {
        p.fillRound4(r, R, R, 0, 0, page);
        // У активной вкладки свет сверху и цветная черта: видно её и боковым зрением.
        if (!custom && th.skin == SKIN_AERO)
            p.gradientV(Rect(r.x + 1, r.y + 6, r.w - 2, r.h / 2), withAlpha(th.accent, th.dark ? 60 : 38), withAlpha(th.accent, 0));
        p.strokeRound4(Rect(r.x, r.y, r.w, r.h + 6), R, R, 0, 0, 1, withAlpha(fg, custom ? 46 : 70));
        p.fillRound(Rect(r.x + 10, r.y + 1, r.w - 20, 3), 1.5f, mark);
    } else {
        if (hov || i == dropTab) p.fillRound4(r.inset(0, 2), R, R, 5, 5, withAlpha(i == dropTab ? th.accent : fg, i == dropTab ? 90 : 26));
        else if (i + 1 != t.cur && i + 1 < t.n) p.vline(r.right() + 1, r.y + 10, r.h - 20, withAlpha(fg, 40));
        if (tab.tint) p.fillRound(Rect(r.x + 14, r.bottom() - 6, r.w - 28, 3), 1.5f, withAlpha(mark, 190));
    }

    Rect ic(r.x + (tab.pinned ? (r.w - 16) / 2 : 12), r.y + (r.h - 16) / 2, 16, 16);
    if (busy && act) {
        // Команда идёт: бегущая дуга вместо значка.
        float a = (float)(wm::nowMs() % 900) / 900.0f * 6.2832f;
        p.strokeCircle(ic.x + 8.0f, ic.y + 8.0f, 6.5f, 2, withAlpha(fg, 50));
        p.arc(ic.x + 8.0f, ic.y + 8.0f, 6.5f, 2.2f, a, a + 1.9f, mark);
    } else p.icon(icon ? icon(i) : "folder", 16, ic.x, ic.y, act ? mark : dim);
    if (tab.pinned) return;

    bool cross = act || hov;
    char name[64];
    label(i, name, sizeof name);
    Rect tx(r.x + 36, r.y, r.w - 36 - (cross ? CLOSE + 10 : 10), r.h);
    p.textIn(tx, name, act ? F.bodyMed : F.body, act ? fg : dim, AL_LEFT | AL_VCENTER | AL_ELLIPSIS);
    if (!cross) return;
    Rect c = closeRect(r);
    bool hot = hov && hot_ == 1;
    if (hot) p.fillRound(c, 7, withAlpha(th.danger, 210));
    p.iconCentered("x", 14, c, hot ? rgb(0xFFFFFF) : dim);
}

void TabBar::paint(Painter& p, Rect strip, const FileTabs& t) {
    sync(strip, t);
    const Theme& th = theme();
    Color fg = custom ? front : th.text, page = custom ? back : th.window;
    Color base = custom ? mix(back, front, 26) : th.sidebar;
    Painter::State all = p.save();
    p.clipRect(strip);
    p.fill(strip, base);
    p.fill(Rect(strip.x, strip.bottom() - 1, strip.w, 1), withAlpha(fg, custom ? 46 : 70));

    Painter::State st = p.save();
    p.clipRect(Rect(strip.x, strip.y, PAD + view(strip) + 1, strip.h));
    for (int pass = 0; pass < 2; ++pass)        // активная поверх соседей
        for (int i = 0; i < t.n; ++i) {
            if ((i == t.cur) != (pass == 1) || (lifted_ && i == down_)) continue;
            Rect r = rect(strip, t, i);
            if (r.right() < strip.x || r.x > strip.right()) continue;
            paintTab(p, r, t, i, false);
        }
    if (lifted_ && t.valid(down_)) {
        Rect r = rect(strip, t, down_);
        if (tearing_) p.setAlpha(150);
        paintTab(p, r, t, down_, true);
        p.setAlpha(255);
    }
    p.restore(st);
    // Полоса длиннее окна: у края лёгкая тень, там есть ещё вкладки.
    if (scroll_ > 0) p.gradientH(Rect(strip.x, strip.y, 18, strip.h - 1), base, withAlpha(base, 0));
    if (target(strip, t, t.n) - scroll_ > view(strip) + GAP)
        p.gradientH(Rect(strip.x + PAD + view(strip) - 18, strip.y, 18, strip.h - 1), withAlpha(base, 0), base);

    auto button = [&](Rect r, const char* ic, bool hot, bool on) {
        if (hot || on) p.fillRound(r, 7, withAlpha(on ? th.accent : fg, on ? 80 : 30));
        p.iconCentered(ic, 16, r, mix(page, fg, hot || on ? 255 : 175));
    };
    button(plusRect(strip, t), "plus", hot_ == 2, false);
    for (int i = 0; i < ntools; ++i) button(toolRect(strip, i), tools[i].icon, hot_ == 3 + i, tools[i].on);
    p.restore(all);
}

int TabBar::tabAt(Rect strip, const FileTabs& t, int x, int y) {
    sync(strip, t);
    if (!strip.contains(x, y) || x > strip.x + PAD + view(strip)) return -1;
    for (int i = 0; i < t.n; ++i) if (rect(strip, t, i).contains(x, y)) return i;
    return -1;
}

bool TabBar::tick(Rect strip, const FileTabs& t) {
    if (!moving_) return false;
    moving_ = false;
    for (int i = 0; i < t.n; ++i) {
        float to = (float)target(strip, t, i), d = to - pos_[i];
        if (d > -0.7f && d < 0.7f) { pos_[i] = to; continue; }
        pos_[i] += d * 0.3f;
        moving_ = true;
    }
    return moving_;
}

TabEvent TabBar::mouse(const MouseEvent& e, Rect strip, FileTabs& t) {
    sync(strip, t);
    bool inside = strip.contains(e.x, e.y);
    if (down_ >= 0 && e.type == MOUSE_MOVE) {
        if (!(e.buttons & BTN_LEFT)) { down_ = -1; lifted_ = tearing_ = false; return { TAB_USED, -1 }; }
        int dx = e.x - downX_;
        dragX_ = e.x;
        tearing_ = canDetach && t.n > 1 && (e.y > strip.bottom() + TEAR || e.y < strip.y - TEAR);
        if (!lifted_ && (dx > DRAG_START || dx < -DRAG_START || tearing_)) lifted_ = true;
        if (!lifted_) return { TAB_USED, -1 };
        // Меняется местами с соседом, когда середина перешла за середину соседа.
        int mid = e.x - grab_ + width(strip, t, down_) / 2 - strip.x - PAD + scroll_;
        for (int dir = -1; dir <= 1; dir += 2) {
            int k = down_ + dir;
            if (!t.valid(k) || t.tab[k].pinned != t.tab[down_].pinned) continue;
            int c = target(strip, t, k) + width(strip, t, k) / 2;
            if (dir < 0 ? mid >= c : mid <= c) continue;
            float a = pos_[down_]; pos_[down_] = pos_[k]; pos_[k] = a;
            down_ = t.move(down_, k);
            cur_ = t.cur;
            moving_ = true;
            break;
        }
        return { TAB_USED, -1 };
    }
    if (e.type == MOUSE_UP && down_ >= 0) {
        int i = down_;
        bool tear = tearing_;
        if (lifted_) { pos_[i] = (float)(dragX_ - grab_ - strip.x - PAD + scroll_); moving_ = true; }
        down_ = -1; lifted_ = tearing_ = false;
        return { tear ? TAB_DETACH : TAB_USED, i };
    }
    if (e.type == MOUSE_MOVE || e.type == MOUSE_LEAVE) {
        int hv = -1, hot = 0;
        if (e.type == MOUSE_MOVE && inside) {
            hv = tabAt(strip, t, e.x, e.y);
            if (hv >= 0 && !t.tab[hv].pinned && closeRect(rect(strip, t, hv)).contains(e.x, e.y)) hot = 1;
            if (hv < 0 && plusRect(strip, t).contains(e.x, e.y)) hot = 2;
            for (int i = 0; i < ntools; ++i) if (toolRect(strip, i).contains(e.x, e.y)) { hot = 3 + i; hv = -1; }
        }
        bool changed = hv != hover_ || hot != hot_;
        hover_ = hv; hot_ = hot;
        return { changed || inside ? TAB_USED : TAB_NONE, -1 };
    }
    if (!inside) return {};
    if (e.type == MOUSE_WHEEL) {
        int over = target(strip, t, t.n) - view(strip);
        if (over > 0) { scroll_ = iclamp(scroll_ - e.wheel * 60, 0, over); return { TAB_USED, -1 }; }
        int to = iclamp(t.cur - (e.wheel > 0 ? 1 : -1), 0, t.n - 1);
        return { to != t.cur ? TAB_SWITCH : TAB_USED, to };
    }
    if (e.type != MOUSE_DOWN) return { TAB_USED, -1 };
    for (int i = 0; i < ntools; ++i)
        if (toolRect(strip, i).contains(e.x, e.y)) return { e.button == BTN_LEFT ? TAB_TOOL : TAB_USED, tools[i].id };
    int i = tabAt(strip, t, e.x, e.y);
    if (i < 0) {
        bool plus = e.button == BTN_LEFT && (plusRect(strip, t).contains(e.x, e.y) || e.clicks == 2);
        return { plus ? TAB_NEW : TAB_USED, -1 };
    }
    if (e.button == BTN_MIDDLE) return { t.tab[i].pinned ? TAB_USED : TAB_CLOSE, i };
    if (e.button == BTN_RIGHT) return { TAB_MENU, i };
    Rect r = rect(strip, t, i);
    if (!t.tab[i].pinned && (i == t.cur || i == hover_) && closeRect(r).contains(e.x, e.y)) return { TAB_CLOSE, i };
    down_ = i; downX_ = e.x; dragX_ = e.x; grab_ = e.x - r.x;
    return { TAB_SWITCH, i };
}
}
