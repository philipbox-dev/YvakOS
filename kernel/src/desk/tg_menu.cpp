// ЫвакОС - всплывающие окна Телеграма: меню сообщения с полосой реакций, панель
// эмодзи, выбор чата для пересылки, боковое меню. Настройки переехали в tg_settings.cpp.
#include "applist.hpp"
#include "api.hpp"
#include "tg_app.hpp"
#include "../drivers/keyboard.hpp"
#include "../drivers/rtc.hpp"
#include "../ui/dialogs.hpp"
#include "../lib/string.h"

namespace yvak::desk {
using namespace tg;
namespace {
constexpr u32 POPUP_FLAGS = WF_POPUP | WF_TOPMOST | WF_TRANSIENT | WF_NOTASKBAR | WF_MENU;
constexpr u64 READ_DATE_TOKEN = 0x7E0;

const char* const QUICK[] = { "❤", "😁", "👍", "👌", "🤩", "😭", "🤝" };

// Список стандартных реакций Телеграма: чужое сервер всё равно отвергнет.
const char* const REACTIONS[] = {
    "👍", "👎", "❤", "🔥", "🥰", "👏", "😁", "🤔", "🤯", "😱", "🤬", "😢", "🎉", "🤩", "🤮", "💩",
    "🙏", "👌", "🕊", "🤡", "🥱", "🥴", "😍", "🐳", "❤‍🔥", "🌚", "🌭", "💯", "🤣", "⚡", "🍌", "🏆",
    "💔", "🤨", "😐", "🍓", "🍾", "💋", "🖕", "😈", "😴", "😭", "🤓", "👻", "👨‍💻", "👀", "🎃", "🙈",
    "😇", "😨", "🤝", "✍", "🤗", "🫡", "🎅", "🎄", "☃", "💅", "🤪", "🗿", "🆒", "💘", "🙉", "🦄",
    "😘", "💊", "🙊", "😎", "👾", "🤷‍♂", "🤷", "🤷‍♀", "😡",
};

const char* const SMILES[] = {
    "😀", "😃", "😄", "😁", "😆", "😅", "😂", "🤣", "😊", "😇", "🙂", "🙃", "😉", "😌", "😍", "🥰",
    "😘", "😗", "😋", "😛", "😜", "🤪", "😝", "🤑", "🤗", "🤭", "🤫", "🤔", "🤐", "🤨", "😐", "😑",
    "😶", "😏", "😒", "🙄", "😬", "😔", "😪", "😴", "😷", "🤒", "🤕", "🤢", "🤮", "🥵", "🥶", "🥴",
    "😵", "🤯", "🤠", "🥳", "😎", "🤓", "😕", "😟", "🙁", "😮", "😲", "😳", "🥺", "😦", "😧", "😨",
    "😰", "😥", "😢", "😭", "😱", "😖", "😣", "😞", "😓", "😩", "😫", "🥱", "😤", "😡", "😠", "🤬",
    "👍", "👎", "👌", "✌", "🤞", "🤝", "🙏", "👏", "💪", "🔥", "❤", "💔", "🎉", "💯", "⭐", "✅",
};

template <int N> constexpr int count(const char* const (&)[N]) { return N; }

void fullDate(int t, char* out, int cap) {
    static const char* const MONTHS[] = { "янв", "фев", "мар", "апр", "мая", "июн", "июл", "авг", "сен", "окт", "ноя", "дек" };
    rtc::DateTime d = tgLocal(t);
    int n = 0;
    if (d.day >= 10) out[n++] = (char)('0' + d.day / 10);
    out[n++] = (char)('0' + d.day % 10);
    out[n++] = ' ';
    for (const char* m = MONTHS[(d.month - 1) % 12]; *m && n < cap - 8; ++m) out[n++] = *m;
    out[n++] = ',';
    out[n++] = ' ';
    tgTime(t, out + n);
}

void place(Window* w, int x, int y, int width, int height, Window* owner) {
    Rect wa = wm::outputArea(x, y);
    if (x + width > wa.right() - 4) x = wa.right() - 4 - width;
    if (y + height > wa.bottom() - 4) y = imax(wa.y + 4, y - height);
    w->owner = owner;
    w->frame = Rect(imax(wa.x + 4, x), imax(wa.y + 4, y), width, height);
    w->radius = 12;
}

class EmojiPanel : public Window {
public:
    static constexpr int CELL = 38, COLS = 8, PAD = 8;
    const char* const* list;
    int n, hover = -1;
    Fn<void(const char*)> pick;

    EmojiPanel(const char* const* l, int cnt, Fn<void(const char*)> onPick) : Window("", 100, 100, POPUP_FLAGS), list(l), n(cnt), pick(onPick) {}
    int rows() const { return (n + COLS - 1) / COLS; }
    int width() const { return COLS * CELL + PAD * 2; }
    int height() const { return rows() * CELL + PAD * 2; }
    Rect cell(int i) const { return Rect(PAD + i % COLS * CELL, PAD + i / COLS * CELL, CELL, CELL); }
    int at(int x, int y) const {
        if (x < PAD || y < PAD) return -1;
        int c = (x - PAD) / CELL, r = (y - PAD) / CELL, i = r * COLS + c;
        return c < COLS && i < n ? i : -1;
    }
    void paint(Painter& p) override {
        for (int i = 0; i < n; ++i) {
            Rect c = cell(i);
            if (i == hover) p.fillRound(c, 8, theme().hover);
            p.textIn(c, list[i], fonts().sub, theme().text, AL_CENTER | AL_VCENTER);
        }
    }
    void onMouse(const MouseEvent& e) override {
        int h = e.type == MOUSE_LEAVE ? -1 : at(e.x, e.y);
        if (h != hover) { hover = h; invalidate(); }
        if (e.type != MOUSE_UP || h < 0) return;
        Fn<void(const char*)> cb = pick;
        const char* s = list[h];
        destroy();
        cb(s);
    }
    bool onKey(const KeyEvent& e) override {
        if (e.down && e.key == keyboard::K_ESC) destroy();
        return true;
    }
};

void openPanel(Window* owner, int x, int y, const char* const* list, int n, Fn<void(const char*)> pick) {
    EmojiPanel* w = new EmojiPanel(list, n, pick);
    place(w, x, y, w->width(), w->height(), owner);
    wm::add(w, true);
}

class MsgMenu;
MsgMenu* g_menu = nullptr;

class MsgMenu : public Window {
public:
    static constexpr int W = 262, STRIP_H = 46, ITEM_H = 34, PAD = 7, CELL = 31, FOOT_LINE = 20;
    struct Item { const char* text; const char* icon; int action; };
    Item items[10];
    int n = 0, msg = 0, hover = -1, hoverStrip = -1;
    PeerKey chat;
    char when[32] = "", readAt[48] = "";

    MsgMenu() : Window("", W, 100, POPUP_FLAGS) { g_menu = this; }
    ~MsgMenu() override { if (g_menu == this) g_menu = nullptr; }

    int itemsY() const { return STRIP_H + 2; }
    int footY() const { return itemsY() + n * ITEM_H + 4; }
    int fullH(bool twoLines) const { return footY() + FOOT_LINE * (twoLines ? 2 : 1) + PAD; }

    void paint(Painter& p) override {
        const Theme& t = theme();
        const Fonts& F = fonts();
        int cnt = count(QUICK);
        for (int i = 0; i <= cnt; ++i) {
            Rect c(PAD + i * CELL, 8, CELL, CELL);
            if (i == hoverStrip) p.fillRound(c, 8, t.hover);
            if (i < cnt) p.textIn(c, QUICK[i], F.sub, t.text, AL_CENTER | AL_VCENTER);
            else p.iconCentered("chevron-down", 20, c, t.textDim);
        }
        p.fill(Rect(0, STRIP_H, frame.w, 1), t.divider);
        for (int i = 0; i < n; ++i) {
            Rect row(PAD, itemsY() + i * ITEM_H, clientW() - PAD * 2, ITEM_H);
            bool danger = items[i].action == TA_DELETE, hv = i == hover;
            if (hv) p.fillRound(row, 6, t.hover);
            Color fg = danger ? t.danger : t.text;
            p.icon(items[i].icon, 18, row.x + 10, row.y + 8, fg);
            p.textIn(Rect(row.x + 40, row.y, row.w - 44, row.h), items[i].text, F.body, fg, AL_LEFT | AL_VCENTER);
        }
        int y = footY();
        p.fill(Rect(0, y, frame.w, 1), t.divider);
        p.icon("clock", 14, PAD + 12, y + 7, t.textDim);
        p.textIn(Rect(PAD + 40, y + 3, W - 60, FOOT_LINE), when, F.small, t.textDim, AL_LEFT | AL_VCENTER);
        if (readAt[0]) {
            p.icon("check-check", 14, PAD + 12, y + FOOT_LINE + 6, t.textDim);
            p.textIn(Rect(PAD + 40, y + FOOT_LINE + 3, W - 60, FOOT_LINE), readAt, F.small, t.textDim, AL_LEFT | AL_VCENTER);
        }
    }
    void onMouse(const MouseEvent& e) override {
        int strip = -1, item = -1;
        if (e.type != MOUSE_LEAVE) {
            if (e.y < STRIP_H && e.x >= PAD) strip = (e.x - PAD) / CELL;
            if (strip > count(QUICK)) strip = -1;
            if (e.y >= itemsY() && e.y < footY() - 4) item = (e.y - itemsY()) / ITEM_H;
        }
        if (strip != hoverStrip || item != hover) { hoverStrip = strip; hover = item; invalidate(); }
        if (e.type != MOUSE_UP) return;
        if (strip >= 0) { pickStrip(strip); return; }
        if (item >= 0) {
            int action = items[item].action, id = msg;
            destroy();
            tgMessageAction(action, id);
        }
    }
    void pickStrip(int i) {
        PeerKey p = chat;
        int id = msg;
        if (i < count(QUICK)) {
            const char* e = QUICK[i];
            destroy();
            react(p, id, e);
            return;
        }
        // Вся сетка реакций в меню не влезает, для неё своё окно на том же месте.
        Window* o = owner;
        int x = frame.x, y = frame.y;
        destroy();
        openPanel(o, x, y, REACTIONS, count(REACTIONS), [p, id](const char* e) { react(p, id, e); });
    }
    bool onKey(const KeyEvent& e) override {
        if (e.down && e.key == keyboard::K_ESC) destroy();
        return true;
    }
};

class ForwardWin : public Form {
public:
    static constexpr int W = 420, H = 560, TOP = 62, ROW = 56, MAX_IDS = 100;
    PeerKey from;
    int ids[MAX_IDS], nids = 0, hover = -1, scroll = 0, nshown = 0;
    int shown[TG_MAX_DIALOGS];
    TextField* search;

    ForwardWin(PeerKey p, const int* src, int n) : Form("Переслать", W, H), from(p) {
        setIcon("app-telegram");
        nids = imin(n, (int)MAX_IDS);
        for (int i = 0; i < nids; ++i) ids[i] = src[i];
        search = add(new TextField("Кому переслать"));
        ForwardWin* self = this;
        search->onChange = [self]() { self->scroll = 0; self->filter(); self->invalidate(); };
        filter();
        layout();
        setFocus(search);
    }
    void filter() {
        nshown = 0;
        for (int i = 0; i < g_tg.n; ++i) {
            const DialogInfo& d = g_tg.list[i].d;
            if (d.readOnly || (search->length() && !tgNameMatches(d.name, search->value()))) continue;
            shown[nshown++] = i;
        }
    }
    void layout() override { search->r = Rect(12, 12, clientW() - 24, 38); }
    void paintContent(Painter& p) override {
        const Theme& t = theme();
        filter();      // пока окно открыто, новые сообщения пересортировывают чаты
        Painter::State st = p.save();
        p.clipRect(Rect(0, TOP, clientW(), clientH() - TOP));
        for (int i = 0; i < nshown; ++i) {
            Rect r(0, TOP + i * ROW - scroll, clientW(), ROW);
            if (r.bottom() < TOP || r.y > clientH()) continue;
            const DialogInfo& d = g_tg.list[shown[i]].d;
            if (i == hover) p.fill(r, t.hover);
            tgAvatar(p, d.peer, d.photo, d.name, Rect(r.x + 14, r.y + 8, 40, 40));
            p.textIn(Rect(r.x + 66, r.y, r.w - 80, r.h), d.self ? "Избранное" : d.name, fonts().bodyMed, t.text, AL_LEFT | AL_VCENTER | AL_ELLIPSIS);
        }
        p.restore(st);
    }
    void onMouseContent(const MouseEvent& e) override {
        filter();
        int h = e.y >= TOP && e.type != MOUSE_LEAVE ? (e.y - TOP + scroll) / ROW : -1;
        if (h >= nshown) h = -1;
        if (h != hover) { hover = h; invalidate(); }
        if (e.type == MOUSE_WHEEL) {
            scroll = iclamp(scroll - e.wheel * 80, 0, imax(0, nshown * ROW - (clientH() - TOP)));
            invalidate();
        } else if (e.type == MOUSE_DOWN && e.button == BTN_LEFT && h >= 0) {
            forwardMessages(from, ids, nids, g_tg.list[shown[h]].d.peer);
            destroy();
        }
    }
    void onEscape() override { destroy(); }
};

class Drawer;
void drawerPick(Window* owner, int id);

class Drawer : public Window {
public:
    static constexpr int W = 300, HEAD = 132, ITEM_H = 46;
    enum { D_SAVED, D_SETTINGS, D_NIGHT, D_LOGOUT, D_COUNT };
    int hover = -1;

    Drawer() : Window("", W, 100, POPUP_FLAGS) {}
    Color background() const override { return theme().sidebar; }
    int at(int y) const {
        if (y < HEAD) return -1;
        int i = (y - HEAD) / ITEM_H;
        return i < D_COUNT ? i : -1;
    }
    void paint(Painter& p) override {
        const Theme& t = theme();
        const Fonts& F = fonts();
        const Profile& me = g_tg.profile;
        tgAvatar(p, me.self, me.photo, me.name, Rect(20, 18, 56, 56));
        p.textIn(Rect(20, 80, W - 40, 22), me.name, F.bodySemi, t.text, AL_LEFT | AL_VCENTER | AL_ELLIPSIS);
        p.textIn(Rect(20, 102, W - 40, 18), me.phone, F.small, t.textDim, AL_LEFT | AL_VCENTER | AL_ELLIPSIS);
        p.fill(Rect(0, HEAD - 1, W, 1), t.divider);
        static const char* const TEXT[] = { "Избранное", "Настройки", "Ночной режим", "Выйти" };
        static const char* const ICON[] = { "bookmark", "settings", "moon", "log-out" };
        for (int i = 0; i < D_COUNT; ++i) {
            Rect r(0, HEAD + i * ITEM_H, W, ITEM_H);
            if (i == hover) p.fill(r, t.hover);
            Color fg = i == D_LOGOUT ? t.danger : t.text;
            p.iconCentered(ICON[i], 20, Rect(20, r.y, 24, r.h), fg);
            p.textIn(Rect(62, r.y, W - 120, r.h), TEXT[i], F.body, fg, AL_LEFT | AL_VCENTER);
            if (i == D_NIGHT) {
                bool on = deskapi::dark();
                Rect sw(W - 58, r.y + 14, 38, 18);
                p.fillRound(sw, 9, on ? t.accent : t.textFaint);
                p.fillCircle(sw.x + (on ? 29.0f : 9.0f), sw.y + 9.0f, 7, rgb(0xFFFFFF));
            }
        }
    }
    void onMouse(const MouseEvent& e) override {
        int h = e.type == MOUSE_LEAVE ? -1 : at(e.y);
        if (h != hover) { hover = h; invalidate(); }
        if (e.type != MOUSE_UP || h < 0) return;
        if (h == D_NIGHT) {
            // Шторка на месте: так сразу видно, что тема сменилась.
            deskapi::setDark(!deskapi::dark());
            invalidate();
            return;
        }
        Window* o = owner;
        destroy();
        drawerPick(o, h);
    }
    bool onKey(const KeyEvent& e) override {
        if (e.down && e.key == keyboard::K_ESC) destroy();
        return true;
    }
};

int g_pendingDelete[ForwardWin::MAX_IDS];
int g_pendingN = 0;
PeerKey g_pendingPeer;

void drawerPick(Window* owner, int id) {
    if (id == Drawer::D_SAVED) { if (g_tg.profile.self.kind) tgOpenChat(g_tg.profile.self); }
    else if (id == Drawer::D_SETTINGS) tgSettings(owner);
    else if (id == Drawer::D_LOGOUT) {
        messageBox(owner, "Ывакграм", "Выйти из аккаунта на этом компьютере?", "Выйти|Отмена", DLG_QUESTION, [](int r) { if (r == 0) logout(); });
    }
}
}

void tgMenuReadDate(u64 token, int date) {
    if (token != READ_DATE_TOKEN || !g_menu || !date) return;
    char t[32];
    fullDate(date, t, sizeof(t));
    int n = 0;
    for (const char* s = "Прочитано "; *s; ++s) g_menu->readAt[n++] = *s;
    for (int i = 0; t[i] && n < 46; ++i) g_menu->readAt[n++] = t[i];
    g_menu->readAt[n] = 0;
    g_menu->invalidate();
}

void tgMessageMenu(Window* owner, int x, int y, const Msg* m, bool canPin, bool canEdit, bool canDelete, const char*) {
    MsgMenu* w = new MsgMenu();
    w->msg = m->id;
    w->chat = m->chat;
    auto item = [w](const char* text, const char* icon, int action) { w->items[w->n++] = { text, icon, action }; };
    item("Ответить", "reply", TA_REPLY);
    if (canEdit) item("Изменить", "pencil", TA_EDIT);
    if (canPin) { if (m->pinned) item("Открепить", "pin-off", TA_UNPIN); else item("Закрепить", "pin", TA_PIN); }
    if (m->media && m->file.kind && m->media != M_STICKER) item("Сохранить как", "image-down", TA_SAVE);
    if (m->text && m->text[0]) item("Копировать текст", "copy", TA_COPY);
    if (m->media == M_PHOTO || m->media == M_STICKER) item("Копировать изображение", "image", TA_COPY_IMAGE);
    item("Переслать", "forward", TA_FORWARD);
    if (canDelete) item("Удалить", "trash-2", TA_DELETE);
    item("Выбрать", "circle-check", TA_SELECT);
    fullDate(m->date, w->when, sizeof(w->when));
    const DialogInfo* d = tgInfo(m->chat);
    bool privateChat = d && !d->group && !d->channel && !d->self;
    bool wasRead = m->out && privateChat && m->id <= d->readOutbox;
    if (wasRead) askReadDate(READ_DATE_TOKEN, m->chat, m->id);
    place(w, x, y, MsgMenu::W, w->fullH(wasRead), owner);
    wm::add(w, true);
}

void tgChatMenu(Window* owner, int x, int y, PeerKey p) {
    const DialogInfo* d = tgInfo(p);
    if (!d) return;
    enum { C_PIN, C_MUTE, C_READ };
    bool muted = tgMuted(*d), unread = d->unread > 0, pinned = d->pinned;
    MenuItem items[3];
    items[0] = { pinned ? "Открепить" : "Закрепить", pinned ? "pin-off" : "pin", nullptr, C_PIN, false, false };
    items[1] = { muted ? "Включить уведомления" : "Отключить уведомления", muted ? "bell" : "bell-off", nullptr, C_MUTE, false, false };
    items[2] = { "Пометить прочитанным", "check-check", nullptr, C_READ, !unread, false };
    showMenu(owner, x, y, items, 3, [p, muted, pinned](int id) {
        if (id == C_PIN) setDialogPin(p, !pinned);
        else if (id == C_MUTE) setMute(p, !muted);
        else if (TgDialog* c = tgFind(p)) { markRead(p, c->d.topId); c->d.unread = 0; g_tg.listDirty = true; tgRepaint(); }
    }, 240);
}

void tgForwardPicker(Window* owner, PeerKey from, const int* ids, int n) {
    ForwardWin* w = new ForwardWin(from, ids, n);
    w->owner = owner;
    w->centerOn(owner);
    wm::add(w, true);
}

void tgEmojiPanel(Window* owner, int right, int bottom, Fn<void(const char*)> pick) {
    EmojiPanel* w = new EmojiPanel(SMILES, count(SMILES), pick);
    place(w, right - w->width(), bottom - w->height(), w->width(), w->height(), owner);
    wm::add(w, true);
}

void tgDrawer(Window* owner) {
    Drawer* w = new Drawer();
    Point o = owner->toScreen(0, 0);
    w->owner = owner;
    w->frame = Rect(o.x, o.y, Drawer::W, owner->clientH());
    wm::add(w, true);
}


void tgDeleteAsk(Window* owner, PeerKey p, const int* ids, int n, bool everyoneChoice) {
    g_pendingN = imin(n, (int)ForwardWin::MAX_IDS);
    g_pendingPeer = p;
    for (int i = 0; i < g_pendingN; ++i) g_pendingDelete[i] = ids[i];
    auto done = [everyoneChoice](int r) {
        if (everyoneChoice ? r > 1 : r > 0) return;
        deleteMessages(g_pendingPeer, g_pendingDelete, g_pendingN, !everyoneChoice || r == 0);
        g_tg.view.removeIds(g_pendingDelete, g_pendingN);
        g_tg.view.clearSelection();
        tgRepaint();
    };
    if (everyoneChoice) messageBox(owner, "Удаление", "Удалить сообщение?", "У всех|Только у меня|Отмена", DLG_QUESTION, done);
    else messageBox(owner, "Удаление", "Удалить сообщение у всех?", "Удалить|Отмена", DLG_QUESTION, done);
}
}
