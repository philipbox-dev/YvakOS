// ЫвакОС - обзор рабочих столов (Win+W или номер стола на панели). Сверху все столы, ниже
// окна выбранного. Окно можно взять мышью и бросить на другой стол.
#include "applist.hpp"
#include "edition.hpp"
#include "overview_layout.hpp"
#include "../drivers/keyboard.hpp"
#include "../lib/string.h"

namespace yvak::desk {
namespace {
constexpr int MAX_WINS = 48, MAX_DESKS = 9;
constexpr int GAP = 28, CAPTION = 40, SIDE = 48, TOP = 28, LABEL_H = 30, LIMIT = 90;
class Overview;
Overview* g_view = nullptr;          // обнуляет сам обзор: адрес закрытого окна тут же занимают
constexpr int OPEN_MS = 220, TICK_MS = 12, IDLE_MS = 250, DRAG_FROM = 6;

float ease(float t) { t = fclamp(t, 0, 1); return 1 - (1 - t) * (1 - t) * (1 - t); }
bool inOverview(const Window* w) { return !w->dead && !(w->flags & (WF_NOTASKBAR | WF_POPUP | WF_SHELL | WF_DESKTOP)); }

class Overview : public Window {
public:
    Overview() : Window("", 100, 100, WF_POPUP | WF_TOPMOST | WF_NOTASKBAR | WF_NOSHADOW) {
        Point c = wm::cursorPos();
        frame = wm::outputArea(c.x, c.y);
        output_ = wm::outputIndex(c.x, c.y);
        radius = 0; solidBg = true;
        desk_ = wm::workspace();
        collect();
        t0_ = wm::nowMs();
        setTimer(wm::animMs(OPEN_MS) ? TICK_MS : IDLE_MS);
    }
    ~Overview() override { if (g_view == this) g_view = nullptr; for (int i = 0; i < n_; ++i) card_[i].tex.release(); }

    bool onKey(const KeyEvent& e) override {
        using namespace keyboard;
        if (!e.down) return false;
        bool ctrl = e.mods & M_CTRL;
        if (e.key == K_ESC) { destroy(); return true; }
        if (e.key == K_ENTER || e.key == K_SPACE) { if (sel_ >= 0) openWindow(sel_); else openDesk(desk_); return true; }
        if (e.key == K_DELETE && sel_ >= 0) { card_[sel_].win->close(); return true; }
        if (e.key == K_PGUP || (ctrl && e.key == K_LEFT)) { showDesk(desk_ - 1); return true; }
        if (e.key == K_PGDN || (ctrl && e.key == K_RIGHT)) { showDesk(desk_ + 1); return true; }
        if (e.key == K_LEFT || e.key == K_UP) { pick(-1); return true; }
        if (e.key == K_RIGHT || e.key == K_DOWN || e.key == K_TAB) { pick(e.mods & M_SHIFT ? -1 : 1); return true; }
        if (e.key >= '1' && e.key <= '9') { if (e.key - '1' < wm::workspaceCount()) openDesk(e.key - '1'); return true; }
        return true;
    }

    void onMouse(const MouseEvent& e) override {
        mx_ = e.x; my_ = e.y;
        if (e.type == MOUSE_WHEEL) { showDesk(desk_ + (e.wheel < 0 ? 1 : -1)); return; }
        int d = deskAt(e.x, e.y), w = windowAt(e.x, e.y);
        if (e.type == MOUSE_MOVE) {
            if (press_ >= 0 && !drag_ && (e.buttons & BTN_LEFT) && (e.x - px_ > DRAG_FROM || px_ - e.x > DRAG_FROM || e.y - py_ > DRAG_FROM || py_ - e.y > DRAG_FROM)) drag_ = true;
            if (d != hotDesk_ || w != hotWin_ || drag_) { hotDesk_ = d; hotWin_ = w; invalidate(); }
            return;
        }
        if (e.type == MOUSE_DOWN && e.button == BTN_LEFT) { press_ = w; px_ = e.x; py_ = e.y; return; }
        if (e.type == MOUSE_UP && e.button == BTN_MIDDLE && w >= 0) { card_[w].win->close(); return; }
        if (e.type != MOUSE_UP || e.button != BTN_LEFT) return;
        int was = press_;
        bool dragged = drag_;
        press_ = -1; drag_ = false;
        invalidate();
        if (dragged) {
            if (d >= 0 && was >= 0 && wm::alive(card_[was].win)) { wm::moveToWorkspace(card_[was].win, d); collect(); }
            else if (plusR().contains(e.x, e.y) && addDesk()) { wm::moveToWorkspace(card_[was].win, wm::workspaceCount() - 1); collect(); }
            return;
        }
        if (d >= 0 && wm::workspaceCount() > 1 && closeR(d).contains(e.x, e.y)) { dropDesk(d); return; }
        if (d >= 0) { openDesk(d); return; }
        if (plusR().contains(e.x, e.y)) { addDesk(); return; }
        if (was >= 0 && was == w) {
            if (closeWinR(place_[w]).contains(e.x, e.y)) card_[w].win->close();
            else openWindow(w);
            return;
        }
        if (w < 0 && was < 0) destroy();
    }

    void onTimer() override {
        bool moving = wm::nowMs() - t0_ < (u64)wm::animMs(OPEN_MS);
        if (!moving && timerMs != IDLE_MS) setTimer(IDLE_MS);
        // Окна могли закрыться, пока на них смотрят: программа сама или крестиком отсюда.
        bool stale = wm::workspaceCount() != desks_;
        int live = 0;
        for (int i = 0; i < wm::count(); ++i) if (inOverview(wm::at(i))) ++live;
        for (int i = 0; i < n_ && !stale; ++i) stale = !wm::alive(card_[i].win);
        if (stale || (live != n_ && live <= MAX_WINS)) collect();
        if (moving || drag_) invalidate();
    }

    void paint(Painter& p) override {
        const Theme& t = theme();
        const Fonts& F = fonts();
        Rect all(0, 0, frame.w, frame.h);
        wm::paintWallpaper(p, output_, all);
        p.fill(all, rgba(0x0B0D14, 176));
        for (int d = 0; d < desks_; ++d) paintDesk(p, d);
        if (desks_ < MAX_DESKS) {
            Rect r = plusR();
            bool hot = r.contains(mx_, my_);
            p.fillRound(r, RADIUS_S, rgba(0xFFFFFF, hot ? 60 : 26));
            p.strokeRound(r, RADIUS_S, 2, rgba(0xFFFFFF, 120));
            p.iconCentered("plus", 24, r, rgb(0xFFFFFF));
        }
        float k = wm::animMs(OPEN_MS) ? ease((float)(wm::nowMs() - t0_) / wm::animMs(OPEN_MS)) : 1;
        for (int i = 0; i < n_; ++i) if (onDesk(i) && !(drag_ && i == press_)) paintWindow(p, i, k);
        if (!count_) p.textIn(Rect(0, areaTop(), frame.w, frame.h - areaTop()), "На этом столе пусто", F.title, rgba(0xFFFFFF, 170), AL_CENTER | AL_VCENTER);
        if (drag_ && press_ >= 0) {
            const Surface& s = card_[press_].tex;
            Rect from = place_[press_];
            int w = imin(from.w, 300), h = from.w ? from.h * w / from.w : 0;
            Rect r(mx_ - w / 2, my_ - h / 2, w, h);
            p.shadow(r, 6, 18, rgba(0x000000, 140), 4);
            if (s.px) p.blitScaled(s, r);
            p.strokeRound(r, 4, 3, t.accent);
        }
    }

private:
    struct Card { Window* win = nullptr; Surface tex; };
    Card card_[MAX_WINS];
    Rect place_[MAX_WINS];
    int n_ = 0, count_ = 0, desk_ = 0, desks_ = 1, output_ = 0;
    int sel_ = -1, hotDesk_ = -1, hotWin_ = -1, press_ = -1, px_ = 0, py_ = 0, mx_ = -1, my_ = -1;
    bool drag_ = false;
    u64 t0_ = 0;

    bool onDesk(int i) const { return card_[i].win->workspace == desk_; }
    int deskW() const { return imin(260, (frame.w - 2 * SIDE - 60) / imax(4, desks_ + 1) - 16); }
    int deskH() const { return deskW() * frame.h / imax(1, frame.w); }
    int stripX() const { return (frame.w - desks_ * (deskW() + 16) - (desks_ < MAX_DESKS ? 60 : 0)) / 2; }
    Rect deskR(int d) const { return Rect(stripX() + d * (deskW() + 16), TOP, deskW(), deskH()); }
    Rect plusR() const { return desks_ < MAX_DESKS ? Rect(stripX() + desks_ * (deskW() + 16), TOP, 56, deskH()) : Rect(); }
    Rect closeR(int d) const { Rect r = deskR(d); return Rect(r.right() - 28, r.y + 4, 24, 24); }
    static Rect closeWinR(Rect r) { return Rect(r.right() - 34, r.y + 6, 28, 28); }
    int areaTop() const { return TOP + deskH() + LABEL_H + 24; }
    int deskAt(int x, int y) const { for (int d = 0; d < desks_; ++d) if (deskR(d).contains(x, y)) return d; return -1; }
    int windowAt(int x, int y) const { for (int i = n_ - 1; i >= 0; --i) if (onDesk(i) && place_[i].contains(x, y)) return i; return -1; }

    // Снять картинки со всех окон и разложить окна выбранного стола.
    void collect() {
        Window* keep = sel_ >= 0 && sel_ < n_ ? card_[sel_].win : wm::active();
        for (int i = 0; i < n_; ++i) card_[i].tex.release();
        n_ = 0;
        press_ = hotWin_ = -1; drag_ = false;
        desks_ = wm::workspaceCount();
        desk_ = iclamp(desk_, 0, desks_ - 1);
        for (int i = 0; i < wm::count() && n_ < MAX_WINS; ++i) {
            Window* w = wm::at(i);
            if (!inOverview(w)) continue;
            card_[n_].win = w;
            windowThumb(w, card_[n_].tex, frame.w * 6 / 10, frame.h * 6 / 10);
            ++n_;
        }
        arrange();
        sel_ = -1;
        for (int i = 0; i < n_; ++i) if (card_[i].win == keep && onDesk(i)) sel_ = i;
        invalidate();
    }
    void arrange() {
        overview::Box src[MAX_WINS], out[MAX_WINS];
        int idx[MAX_WINS];
        count_ = 0;
        for (int i = 0; i < n_; ++i) if (onDesk(i)) { idx[count_] = i; src[count_++] = { 0, 0, card_[i].win->frame.w, card_[i].win->frame.h }; }
        overview::Box area{ SIDE, areaTop(), frame.w - 2 * SIDE, frame.h - areaTop() - GAP };
        overview::arrange(src, count_, area, GAP, CAPTION, LIMIT, out);
        for (int i = 0; i < count_; ++i) place_[idx[i]] = Rect(out[i].x, out[i].y, out[i].w, out[i].h);
    }

    void pick(int dir) {
        if (!count_) return;
        int i = sel_ < 0 ? (dir > 0 ? -1 : 0) : sel_;
        do i = (i + dir + n_) % n_; while (!onDesk(i));
        sel_ = i;
        invalidate();
    }
    void showDesk(int d) {
        d = iclamp(d, 0, desks_ - 1);
        if (d == desk_) return;
        desk_ = d; sel_ = -1;
        t0_ = 0;                              // окна уже разложены, лететь им неоткуда
        arrange();
        invalidate();
    }
    void openDesk(int d) { wm::setWorkspace(d); destroy(); }
    void openWindow(int i) {
        Window* w = card_[i].win;
        if (!wm::alive(w)) { collect(); return; }
        wm::setWorkspace(w->workspace);
        destroy();
        wm::restore(w);
        wm::focus(w);
    }
    bool addDesk() {
        if (desks_ >= MAX_DESKS) return false;
        setCfgInt("wm.desktops", desks_ + 1);
        wm::setWorkspaceCount(desks_ + 1);
        collect();
        return true;
    }
    void dropDesk(int d) {
        wm::dropWorkspace(d);
        setCfgInt("wm.desktops", wm::workspaceCount());
        if (desk_ > d || desk_ >= wm::workspaceCount()) --desk_;
        collect();
    }

    void paintDesk(Painter& p, int d) {
        const Theme& t = theme();
        Rect r = deskR(d);
        Painter::State st = p.save();
        p.clipRect(r);
        wm::paintWallpaper(p, output_, r);
        for (int i = 0; i < n_; ++i) {
            const Window* w = card_[i].win;
            if (w->workspace != d || w->minimized || !card_[i].tex.px) continue;
            const Rect& f = w->frame;
            Rect m(r.x + (f.x - frame.x) * r.w / frame.w, r.y + (f.y - frame.y) * r.h / frame.h, imax(2, f.w * r.w / frame.w), imax(2, f.h * r.h / frame.h));
            p.blitScaled(card_[i].tex, m);
        }
        p.restore(st);
        bool on = d == desk_, hot = d == hotDesk_;
        p.strokeRound(r.inset(-2, -2), 4, on ? 4 : hot ? 3 : 2, on ? t.accent : rgba(0xFFFFFF, hot ? 220 : 110));
        char num[2] = { (char)('1' + d), 0 }, name[48];
        const char* head = locale::part("Рабочий стол ");
        int k = 0;
        for (; head[k] && k < 40; ++k) name[k] = head[k];
        name[k++] = num[0]; name[k] = 0;
        p.textIn(Rect(r.x, r.bottom() + 6, r.w, LABEL_H), name, on ? fonts().bold : fonts().body, rgb(0xFFFFFF), AL_CENTER | AL_VCENTER | AL_ELLIPSIS);
        if (hot && desks_ > 1 && !drag_) cross(p, closeR(d));
    }
    void paintWindow(Painter& p, int i, float k) {
        const Theme& t = theme();
        const Window* w = card_[i].win;
        Rect to = place_[i], r = to;
        if (k < 1 && !w->minimized) {
            auto mid = [k](int a, int b) { return a + (int)((b - a) * k); };
            r = Rect(mid(w->frame.x - frame.x, to.x), mid(w->frame.y - frame.y, to.y), mid(w->frame.w, to.w), mid(w->frame.h, to.h));
        }
        p.shadow(r, 5, 16, rgba(0x000000, 120), 3);
        if (card_[i].tex.px) p.blitScaled(card_[i].tex, r);
        else { p.fill(r, t.window); p.iconCentered(w->icon[0] ? w->icon : "app-program", 64, r); }
        bool hot = i == hotWin_ && !drag_;
        if (i == sel_ || hot) p.strokeRound(r.inset(-4, -4), 6, 4, i == sel_ ? t.accent : rgba(0xFFFFFF, 200));
        if (k < 1) return;
        int tw = imin(textWidth(fonts().bodyMed, w->title), imax(60, to.w - 40)), x = to.x + (to.w - tw - 30) / 2;
        p.icon(w->icon[0] ? w->icon : "app-program", 22, x, to.bottom() + 10);
        p.textIn(Rect(x + 30, to.bottom() + 6, tw + 4, 30), w->title, fonts().bodyMed, rgb(0xFFFFFF), AL_LEFT | AL_VCENTER | AL_ELLIPSIS);
        if (hot) cross(p, closeWinR(to));
    }
    void cross(Painter& p, Rect r) {
        bool hot = r.contains(mx_, my_);
        p.fillRound(r, r.w / 2.0f, hot ? theme().danger : rgba(0x0B0D14, 210));
        p.iconCentered("x", 16, r, rgb(0xFFFFFF));
    }
};
}

void overviewToggle() {
    if (g_view) { g_view->destroy(); return; }
    g_view = new Overview();
    wm::add(g_view, true);
}
}
