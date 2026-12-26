// ЫвакОС - путь "крошками" (см. files_crumbs.hpp).
#include "files_crumbs.hpp"
#include "../drivers/keyboard.hpp"
#include "../ui/bevel.hpp"
#include "../ui/locale.hpp"
#include "../ui/skin.hpp"

namespace yvak::desk {
namespace {
constexpr int LEFT = 36, PADX = 7, CHEV = 18, RIGHT = 26, MORE = 26;
void scopy(char* d, const char* s, int cap) { int i = 0; if (s) for (; s[i] && i < cap - 1; ++i) d[i] = s[i]; d[i] = 0; }
}

const char* CrumbBar::nameOf(const fs::Node* n) { return n == fs::root() ? ui::locale::tr("Диск") : n->name; }

void CrumbBar::set(fs::Node* dir, const char* ic) {
    scopy(icon_, ic, sizeof icon_);
    plain_[0] = 0;
    fs::Node* up[MAX]; int k = 0;
    for (fs::Node* d = dir; d && k < MAX; d = d->parent) up[k++] = d;
    n_ = 0;
    while (k) parts_[n_++] = { up[--k], 0, 0, 0 };
    hover_ = -1;
    invalidate();
}

void CrumbBar::setPlain(const char* text, const char* ic) {
    n_ = 0; hover_ = -1;
    scopy(plain_, text, sizeof plain_);
    scopy(icon_, ic, sizeof icon_);
    invalidate();
}

// Не влезает - сворачиваем начало пути: конец важнее, он говорит, где мы.
void CrumbBar::place() {
    const Fonts& F = fonts();
    int room = r.w - LEFT - RIGHT, total = 0;
    for (int i = 0; i < n_; ++i) {
        parts_[i].w = imin(textWidth(i == n_ - 1 ? F.bold : F.bodyMed, nameOf(parts_[i].node), -1) + PADX * 2, imax(60, room - 60));
        total += parts_[i].w + CHEV;
    }
    first_ = 0;
    while (first_ < n_ - 1 && total + (first_ ? MORE : 0) > room) total -= parts_[first_++].w + CHEV;
    int x = r.x + LEFT + (first_ ? MORE : 0);
    for (int i = first_; i < n_; ++i) {
        parts_[i].x = x;
        parts_[i].chev = x + parts_[i].w;
        x += parts_[i].w + CHEV;
    }
}

// Номер папки, -2 для "...", -1 мимо.
int CrumbBar::hit(int x, int y, bool* chev) {
    if (chev) *chev = false;
    if (!r.contains(x, y) || !n_) return -1;
    place();
    if (first_ && x >= r.x + LEFT && x < r.x + LEFT + MORE) return -2;
    for (int i = first_; i < n_; ++i) {
        if (x >= parts_[i].x && x < parts_[i].chev) return i;
        if (x >= parts_[i].chev && x < parts_[i].chev + CHEV) { if (chev) *chev = true; return i; }
    }
    return -1;
}

fs::Node* CrumbBar::folderAt(int x, int y) {
    bool chev;
    int i = visible ? hit(x, y, &chev) : -1;
    return i >= 0 && !chev ? parts_[i].node : nullptr;
}

void CrumbBar::paint(Painter& p) {
    const Theme& t = theme();
    const Fonts& F = fonts();
    if (t.bevel) { p.fill(r, t.card); bevel::sunken(p, r, t); }
    else if (t.skin) skin::field(p, r, { hovered, false, false, false, true });
    else {
        p.fillRound(r, RADIUS_S, t.dark ? t.card : rgb(0xFFFFFF));
        p.strokeRound(r, RADIUS_S, 2, hovered ? t.ink : withAlpha(t.ink, 170));
    }
    p.icon(icon_, 16, r.x + 12, r.y + (r.h - 16) / 2, t.accent);
    if (hovered) p.icon("pencil", 14, r.right() - 23, r.y + (r.h - 14) / 2, t.textFaint);
    if (!n_) { p.textIn(Rect(r.x + LEFT, r.y, r.w - LEFT - 10, r.h), plain_, F.bold, t.text, AL_LEFT | AL_VCENTER | AL_ELLIPSIS); return; }
    place();
    auto plate = [&](int x, int w, bool target) {
        p.fillRound(Rect(x, r.y + 6, w, r.h - 12), 6, target ? withAlpha(t.accent, 110) : withAlpha(t.accent, 45));
    };
    Painter::State st = p.save();
    p.clipRect(r.inset(2, 2));
    if (first_) {
        if (hover_ == -2) plate(r.x + LEFT, MORE - 2, false);
        p.textIn(Rect(r.x + LEFT, r.y, MORE - 2, r.h), "…", F.bold, t.textDim, AL_CENTER | AL_VCENTER);
    }
    for (int i = first_; i < n_; ++i) {
        const Part& c = parts_[i];
        bool last = i == n_ - 1, hov = i == hover_;
        if (hov && !hotChev_) plate(c.x, c.w, false);
        if (drop && drop == c.node) plate(c.x, c.w, true);
        if (hov && hotChev_) plate(c.chev, CHEV, false);
        p.textIn(Rect(c.x + PADX, r.y, c.w - PADX * 2 + 2, r.h), nameOf(c.node), last ? F.bold : F.bodyMed,
                 last || hov ? t.text : t.textDim, AL_LEFT | AL_VCENTER | AL_ELLIPSIS);
        p.icon("chevron-right", 14, c.chev + 2, r.y + (r.h - 14) / 2, hov && hotChev_ ? t.text : t.textFaint);
    }
    p.restore(st);
}

namespace {
constexpr int MENU_MAX = 24;
struct MenuList {
    fs::Node* node[MENU_MAX];
    MenuItem item[MENU_MAX];
    int n = 0;
    void add(fs::Node* d, const char* name, const char* icon, bool checked) {
        if (n >= MENU_MAX) return;
        node[n] = d;
        item[n] = { name, icon, nullptr, n + 1, false, checked };
        ++n;
    }
};
MenuList g_menu;    // одно меню на экране за раз
}

// Папки внутри выбранной: через них быстро перейти в соседнюю ветку.
void CrumbBar::siblings(int i) {
    fs::Node* d = parts_[i].node;
    if (!fs::permits(d, fs::UID_USER, fs::M_R | fs::M_X)) return;
    fs::list(d);
    g_menu.n = 0;
    fs::Node* open = i + 1 < n_ ? parts_[i + 1].node : nullptr;
    for (fs::Node* c = d->firstChild; c; c = c->nextSibling)
        if (c->isDir && c->name[0] != '.' && !(c->flags & fs::NF_HIDDEN)) g_menu.add(c, c->name, "folder", c == open);
    if (!g_menu.n) return;
    CrumbBar* self = this;
    Point sp = form->toScreen(parts_[i].chev, r.bottom() + 2);
    showMenu(form, sp.x, sp.y, g_menu.item, g_menu.n, [self](int id) {
        if (id >= 1 && id <= g_menu.n && !fs::gone(g_menu.node[id - 1])) self->onGo(g_menu.node[id - 1], false);
    });
}

void CrumbBar::hidden() {
    g_menu.n = 0;
    for (int i = first_ - 1; i >= 0; --i) g_menu.add(parts_[i].node, nameOf(parts_[i].node), "folder", false);
    CrumbBar* self = this;
    Point sp = form->toScreen(r.x + LEFT, r.bottom() + 2);
    showMenu(form, sp.x, sp.y, g_menu.item, g_menu.n, [self](int id) {
        if (id >= 1 && id <= g_menu.n && !fs::gone(g_menu.node[id - 1])) self->onGo(g_menu.node[id - 1], false);
    });
}

void CrumbBar::onMouse(const MouseEvent& e) {
    if (e.type == MOUSE_MOVE || e.type == MOUSE_LEAVE) {
        bool chev = false;
        int h = e.type == MOUSE_LEAVE ? -1 : hit(e.x, e.y, &chev);
        if (h != hover_ || chev != hotChev_) { hover_ = h; hotChev_ = chev; invalidate(); }
        return;
    }
    if (e.type != MOUSE_DOWN) return;
    bool chev;
    int i = hit(e.x, e.y, &chev);
    if (i == -2) { hidden(); return; }
    if (i < 0) { if (e.button == BTN_LEFT && onEdit) onEdit(); return; }
    if (e.button == BTN_RIGHT) { if (onContext) onContext(parts_[i].node, e.x, e.y); return; }
    if (chev) { if (e.button == BTN_LEFT) siblings(i); return; }
    if (onGo) onGo(parts_[i].node, e.button == BTN_MIDDLE || (keyboard::mods() & keyboard::M_CTRL));
}
}
