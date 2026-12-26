// ЫвакОС - левая колонка Телеграма: разделы из облака и список чатов. Состав раздела
// считается здесь: сервер присылает правила, а не перечень чатов.
#include "tg_app.hpp"
#include "../lib/string.h"

namespace yvak::desk {
using namespace tg;
namespace {
constexpr int NORMAL_ROW = 64, COMPACT_ROW = 50, NORMAL_AVATAR = 48, COMPACT_AVATAR = 36, RAIL_ITEM = 66, MAX_QUERY = 63, MENU_W = 52;

u32 lowerCp(u32 c) {
    if (c >= 'A' && c <= 'Z') return c + 32;
    if (c >= 0x410 && c <= 0x42F) return c + 32;
    return c;
}

bool containsNoCase(const char* hay, const char* nd) {
    int hl = (int)strlen(hay), nl = (int)strlen(nd);
    for (int i = 0; i < hl; i = utf8Next(hay, hl, i)) {
        int a = i, b = 0;
        while (b < nl && a < hl) {
            u32 ca, cb;
            int na = utf8Decode(hay + a, hl - a, ca), nb = utf8Decode(nd + b, nl - b, cb);
            if (lowerCp(ca) != lowerCp(cb)) break;
            a += na;
            b += nb;
        }
        if (b >= nl) return true;
    }
    return false;
}

bool listed(const PeerKey* a, int n, PeerKey p) {
    for (int i = 0; i < n; ++i) if (a[i] == p) return true;
    return false;
}

bool inFolder(const Folder& f, const DialogInfo& d) {
    if (listed(f.exc, f.nexc, d.peer)) return false;
    if (listed(f.pin, f.npin, d.peer) || listed(f.inc, f.ninc, d.peer)) return true;
    if (f.excludeMuted && tgMuted(d)) return false;
    if (f.excludeRead && !d.unread) return false;
    if (f.excludeArchived && d.folder == 1) return false;
    if (d.channel) return f.broadcasts;
    if (d.group) return f.groups;
    if (d.bot) return f.bots;
    return d.contact || d.self ? f.contacts : f.nonContacts;
}

void copyCut(char* d, const char* s, int cap) {
    int i = 0;
    for (; s[i] && i < cap - 1; ++i) d[i] = s[i];
    d[i] = 0;
}
}

bool tgNameMatches(const char* name, const char* query) { return containsNoCase(name, query); }

int ChatList::width() const { return (g_tg.folders && g_tg.folders->n ? RAIL_W : 0) + LIST_W; }

int ChatList::unreadIn(int folder) const {
    int sum = 0;
    for (int i = 0; i < g_tg.n; ++i) {
        const DialogInfo& d = g_tg.list[i].d;
        if (!d.unread || tgMuted(d)) continue;
        if (folder < 0 ? d.folder == 0 : inFolder(g_tg.folders->items[folder], d)) sum += d.unread;
    }
    return sum;
}

void ChatList::rebuild(const char* query) {
    bool same = !g_tg.listDirty && builtFolder_ == (archive_ ? -9 : folder_) && !strcmp(lastQuery_, query);
    if (same) return;
    g_tg.listDirty = false;
    builtFolder_ = archive_ ? -9 : folder_;
    copyCut(lastQuery_, query, MAX_QUERY + 1);
    searching_ = query[0] != 0;
    nshown_ = 0;
    hasArchive_ = false;
    const Folder* f = folder_ >= 0 && g_tg.folders && folder_ < g_tg.folders->n ? &g_tg.folders->items[folder_] : nullptr;
    if (f && !searching_) {
        // Закреплённые в разделе идут в порядке, который задал человек.
        for (int i = 0; i < f->npin; ++i) {
            TgDialog* d = tgFind(f->pin[i]);
            if (d) shown_[nshown_++] = (int)(d - g_tg.list);
        }
    }
    for (int i = 0; i < g_tg.n && nshown_ < TG_MAX_DIALOGS; ++i) {
        const DialogInfo& d = g_tg.list[i].d;
        if (d.folder == 1) hasArchive_ = true;
        if (searching_) { if (containsNoCase(d.name, query)) shown_[nshown_++] = i; continue; }
        if (f) {
            if (listed(f->pin, f->npin, d.peer) || !inFolder(*f, d)) continue;
            // В основном списке закреплённые стоят первыми, а здесь это не повод.
            int at = nshown_;
            while (at > f->npin && g_tg.list[shown_[at - 1]].d.date < d.date) { shown_[at] = shown_[at - 1]; --at; }
            shown_[at] = i;
            ++nshown_;
        } else if (d.folder == (archive_ ? 1 : 0)) {
            shown_[nshown_++] = i;
        }
    }
    railUnread_[0] = unreadIn(-1);
    if (g_tg.folders) for (int i = 0; i < g_tg.folders->n; ++i) railUnread_[i + 1] = unreadIn(i);
}

void ChatList::paintRail(Painter& p, Rect r) {
    const Theme& t = theme();
    const Fonts& F = fonts();
    p.fill(r, mix(t.sidebar, t.text, 12));
    p.iconCentered("menu", 24, Rect(r.x, r.y, r.w, TOP_H), t.textDim);
    int n = g_tg.folders->n + 1;
    for (int i = 0; i < n; ++i) {
        // Запись с индексом allPos в ленте разделов - это "Все чаты".
        int shift = i - (i > g_tg.folders->allPos ? 1 : 0);
        bool isAll = i == g_tg.folders->allPos;
        int fi = isAll ? -1 : shift;
        Rect c(r.x, r.y + TOP_H + i * RAIL_ITEM, r.w, RAIL_ITEM);
        bool sel = !archive_ && folder_ == fi;
        if (sel) p.fill(c, t.selected);
        else if (railHover_ == i) p.fill(c, t.hover);
        Color fg = sel ? t.accent : t.textDim;
        p.iconCentered(isAll ? "message-circle" : "folder", 24, Rect(c.x, c.y + 8, c.w, 28), fg);
        p.textIn(Rect(c.x + 3, c.y + 38, c.w - 6, 20), isAll ? "Все чаты" : g_tg.folders->items[fi].title, F.caption, fg, AL_CENTER | AL_VCENTER | AL_ELLIPSIS);
        int un = railUnread_[isAll ? 0 : fi + 1];
        if (un) {
            char s[12];
            int k = 0;
            int v = un > 9999 ? 9999 : un;
            char tmp[8];
            int m = 0;
            do { tmp[m++] = (char)('0' + v % 10); v /= 10; } while (v);
            while (m) s[k++] = tmp[--m];
            s[k] = 0;
            int bw = imax(18, textWidth(F.caption, s) + 10);
            Rect b(c.right() - bw - 8, c.y + 4, bw, 18);
            p.fillRound(b, 9, t.accent);
            p.textIn(b, s, F.caption, t.onAccent, AL_CENTER | AL_VCENTER);
        }
    }
}

namespace {
bool compactList() { return cfgInt("tg.compact", 0) != 0; }
int rowH() { return compactList() ? COMPACT_ROW : NORMAL_ROW; }
int avatarSide() { return compactList() ? COMPACT_AVATAR : NORMAL_AVATAR; }
int avatarInset() { return (rowH() - avatarSide()) / 2; }
int textLeft() { return 10 + avatarSide() + 12; }
}

void ChatList::paintArchive(Painter& p, Rect r, bool hov) {
    const Theme& t = theme();
    const Fonts& F = fonts();
    if (hov) p.fill(r, t.hover);
    Rect a(r.x + 10, r.y + avatarInset(), avatarSide(), avatarSide());
    p.fillCircle(a.x + a.w / 2.0f, a.y + a.h / 2.0f, a.w / 2.0f, mix(t.sidebar, t.text, 60));
    p.iconCentered("archive", 24, a, t.text);
    p.textIn(Rect(r.x + textLeft(), r.y + rowH() / 2 - 21, r.w - 82, 22), "Архив", F.bodySemi, t.text, AL_LEFT | AL_VCENTER);
    p.textIn(Rect(r.x + textLeft(), r.y + rowH() / 2 + 2, r.w - 82, 20), "Скрытые чаты", F.small, t.textDim, AL_LEFT | AL_VCENTER);
}

void ChatList::paintRow(Painter& p, const TgDialog& dlg, Rect r, bool sel, bool hov) {
    const Theme& t = theme();
    const Fonts& F = fonts();
    const DialogInfo& d = dlg.d;
    Color main = sel ? t.onAccent : t.text, dim = sel ? t.onAccent : t.textDim, link = sel ? t.onAccent : t.accent;
    if (sel) p.fill(r, t.accent);
    else if (hov) p.fill(r, t.hover);
    Rect a(r.x + 10, r.y + avatarInset(), avatarSide(), avatarSide());
    if (d.self) {
        p.fillCircle(a.x + a.w / 2.0f, a.y + a.h / 2.0f, a.w / 2.0f, tgPeerColor(3));
        p.iconCentered("bookmark", 24, a, rgb(0xFFFFFF));
    } else {
        tgAvatar(p, d.peer, d.photo, d.name, a);
    }
    if (d.status == US_ONLINE) {
        p.fillCircle(a.right() - 6.0f, a.bottom() - 6.0f, 8, sel ? t.accent : t.sidebar);
        p.fillCircle(a.right() - 6.0f, a.bottom() - 6.0f, 5.5f, t.success);
    }
    int tx = r.x + textLeft(), right = r.right() - 10, y1 = r.y + rowH() / 2 - 22, y2 = r.y + rowH() / 2 + 2;
    char date[12] = "";
    if (d.date) tgDateShort(d.date, date, sizeof(date));
    int dw = textWidth(F.small, date);
    p.textIn(Rect(right - dw, y1, dw, 22), date, F.small, dim, AL_RIGHT | AL_VCENTER);
    int nameEnd = right - dw - 6;
    if (d.out && !d.channel && !d.self && d.topId) {
        bool read = d.topId <= d.readOutbox;
        p.icon(read ? "check-check" : "check", 16, nameEnd - 16, y1 + 3, link);
        nameEnd -= 20;
    }
    int nx = tx;
    if (d.group || d.channel) {
        p.icon(d.channel ? "megaphone" : "users", 16, nx, y1 + 3, main);
        nx += 20;
    }
    p.textIn(Rect(nx, y1, nameEnd - nx, 22), d.self ? "Избранное" : d.name, F.bodySemi, main, AL_LEFT | AL_VCENTER | AL_ELLIPSIS);

    int textEnd = right;
    if (d.unread) {
        char u[12];
        int v = d.unread, m = 0, k = 0;
        char tmp[10];
        do { tmp[m++] = (char)('0' + v % 10); v /= 10; } while (v);
        while (m) u[k++] = tmp[--m];
        u[k] = 0;
        int bw = imax(22, textWidth(F.small, u) + 12);
        Rect b(right - bw, y2, bw, 22);
        Color bg = sel ? t.onAccent : tgMuted(d) ? t.textFaint : t.accent;
        p.fillRound(b, 11, bg);
        p.textIn(b, u, F.small, sel ? t.accent : t.onAccent, AL_CENTER | AL_VCENTER);
        textEnd = b.x - 6;
    } else if (d.pinned) {
        p.icon("pin", 16, right - 16, y2 + 3, dim);
        textEnd = right - 22;
    }
    int x = tx;
    if (d.previewFrom[0]) {
        char who[NAME_LEN + 2];
        copyCut(who, d.previewFrom, NAME_LEN);
        int k = (int)strlen(who);
        who[k++] = ':'; who[k++] = ' '; who[k] = 0;
        int w = imin(textWidth(F.small, who), (textEnd - tx) / 2);
        p.textIn(Rect(x, y2, w, 22), who, F.small, link, AL_LEFT | AL_VCENTER | AL_ELLIPSIS);
        x += w;
    }
    p.textIn(Rect(x, y2, textEnd - x, 22), d.preview, F.small, d.previewMedia ? link : dim, AL_LEFT | AL_VCENTER | AL_ELLIPSIS);
}

void ChatList::paint(Painter& p, Rect r, const char* query) {
    const Theme& t = theme();
    rebuild(query);
    bool rail = g_tg.folders && g_tg.folders->n;
    if (rail) paintRail(p, Rect(r.x, r.y, RAIL_W, r.h));
    Rect l(r.x + (rail ? RAIL_W : 0), r.y, LIST_W, r.h);
    p.fill(l, t.sidebar);
    if (!rail) p.iconCentered("menu", 24, Rect(l.x, l.y, MENU_W, TOP_H), t.textDim);
    Painter::State st = p.save();
    p.clipRect(Rect(l.x, l.y + TOP_H, l.w, l.h - TOP_H));
    int base = l.y + TOP_H - scroll_;
    if (archiveRow()) {
        paintArchive(p, Rect(l.x, base, l.w, rowH()), hover_ == -2);
        base += rowH();
    }
    for (int i = 0; i < nshown_; ++i) {
        Rect row(l.x, base + i * rowH(), l.w, rowH());
        if (row.bottom() < l.y + TOP_H || row.y > r.bottom()) continue;
        const TgDialog& d = g_tg.list[shown_[i]];
        paintRow(p, d, row, d.d.peer == g_tg.open, i == hover_);
    }
    p.restore(st);
    p.fill(Rect(l.right() - 1, r.y, 1, r.h), t.divider);
}

int ChatList::railAt(int y) const {
    if (!g_tg.folders || y < TOP_H) return -1;
    int i = (y - TOP_H) / RAIL_ITEM;
    return i <= g_tg.folders->n ? i : -1;
}

PeerKey ChatList::at(int y, Rect r) {
    int yy = y - r.y - TOP_H + scroll_ - (archiveRow() ? rowH() : 0);
    if (yy < 0) return {};
    int i = yy / rowH();
    return i < nshown_ ? g_tg.list[shown_[i]].d.peer : PeerKey{};
}

PeerKey ChatList::mouse(const MouseEvent& e, Rect r, const char* query, bool& redraw, bool& openDrawer) {
    rebuild(query);
    bool rail = g_tg.folders && g_tg.folders->n;
    int railW = rail ? RAIL_W : 0;
    if (rail && e.x < railW) {
        int h = e.type == MOUSE_LEAVE ? -2 : railAt(e.y - r.y);
        if (h != railHover_) { railHover_ = h; redraw = true; }
        if (hover_ != -1) { hover_ = -1; redraw = true; }
        if (e.type != MOUSE_DOWN || e.button != BTN_LEFT) return {};
        if (e.y - r.y < TOP_H) { openDrawer = true; return {}; }
        if (h < 0) return {};
        int all = g_tg.folders->allPos;
        folder_ = h == all ? -1 : h - (h > all ? 1 : 0);
        archive_ = false;
        scroll_ = 0;
        redraw = true;
        return {};
    }
    if (!rail && e.type == MOUSE_DOWN && e.button == BTN_LEFT && e.y - r.y < TOP_H && e.x - r.x < MENU_W) { openDrawer = true; return {}; }
    int yy = e.y - r.y - TOP_H + scroll_;
    int h = yy >= 0 && e.type != MOUSE_LEAVE ? yy / rowH() : -1;
    if (archiveRow()) h = h == 0 ? -2 : h > 0 ? h - 1 : -1;
    if (h >= nshown_) h = -1;
    if (h != hover_) { hover_ = h; redraw = true; }
    if (railHover_ != -2) { railHover_ = -2; redraw = true; }
    if (e.type == MOUSE_DOWN && e.button == BTN_LEFT) {
        if (h == -2) { archive_ = true; scroll_ = 0; redraw = true; return {}; }
        if (h >= 0) return g_tg.list[shown_[h]].d.peer;
    }
    return {};
}

void ChatList::wheel(int dy, Rect r, const char* query) {
    rebuild(query);
    int extra = archiveRow() ? rowH() : 0;
    int maxS = imax(0, nshown_ * rowH() + extra - (r.h - TOP_H));
    scroll_ = iclamp(scroll_ - dy, 0, maxS);
}
}
