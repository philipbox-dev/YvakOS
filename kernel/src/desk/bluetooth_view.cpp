// ЫвакОС - Bluetooth на панели задач: что подключено, что играет, интернет и сообщения телефона.
// И новости оттуда: уведомление о СМС, название песни на экранчик наушников.
#include "applist.hpp"
#include "now_playing.hpp"
#include "player.hpp"
#include "../apps/shell.hpp"
#include "../audio/audio.hpp"
#include "../lib/string.h"
#include "../net/bt/service.hpp"
#include "../ui/locale.hpp"
#include "../ui/widgets.hpp"

namespace yvak::desk {
namespace {
using namespace yvak::ui;
namespace bts = net::bt::service;
namespace rc = net::bt::avrcp;
using net::bt::Step; using net::bt::Ask; using net::bt::What;
using Box = net::bt::Messages::State;

void cp(char* d, const char* s, int cap) { int i = 0; for (; s[i] && i < cap - 1; ++i) d[i] = s[i]; while (i > 0 && ((u8)s[i] & 0xC0) == 0x80) --i; d[i] = 0; }
void cat(char* d, const char* s, int cap) { int n = 0; while (d[n]) ++n; cp(d + n, s, cap - n); }
bool busy(Step s) { return s == Step::CONNECTING || s == Step::SECURING || s == Step::ASKING || s == Step::OPENING; }

class BluetoothFly : public Form {
    static constexpr int W = 400, TOP = 66, MUSIC_H = 126, ROW_H = 60, CHIP_H = 44, FOOT = 60, ROWS = 5;
    bts::View v;
    bts::Media m;
    u32 seen = 0;
    int out = -1;
    Switch* power;
    Button* all;
    Rect row[ROWS], net[ROWS], sms[ROWS], key[3], swap;

    int shown() const { int n = 0; while (n < v.n && n < ROWS && v.item[n].known) ++n; return n; }
    bool chips(const bts::Item& x) const { return x.step == Step::READY && (x.canNet || x.canSms); }
    int height() const {
        int h = TOP + FOOT + (m.up ? MUSIC_H + 10 : 0);
        const int n = shown();
        if (!n) return h + 70;
        for (int i = 0; i < n; ++i) h += ROW_H + 8 + (chips(v.item[i]) ? CHIP_H : 0);
        return h;
    }
    void take() {
        seen = bts::version(); out = audio::output();
        bts::view(v); bts::media(m);
        power->on = v.present && v.on;
        const int h = height();
        if (h != frame.h) { const Rect f = panelPopup(W, h, true); setFrame(f); }
        all->setRect(Rect(14, frame.h - 52, W - 28, 38));
        invalidate();
    }
    void cardBox(Painter& p, Rect r, bool on) const {
        const Theme& t = theme();
        p.fillRound(r, RADIUS_S, on ? t.selected : t.card);
        p.strokeRound(r, RADIUS_S, 2, t.ink);
    }
    void chip(Painter& p, Rect r, const char* icon, const char* text, bool on) const {
        const Theme& t = theme();
        p.fillRound(r, r.h / 2, on ? t.accent : t.window);
        p.strokeRound(r, r.h / 2, 2, t.ink);
        p.iconCentered(icon, 16, Rect(r.x + 10, r.y, 20, r.h), on ? t.onAccent : t.text);
        p.textIn(Rect(r.x + 36, r.y, r.w - 44, r.h), text, fonts().small, on ? t.onAccent : t.text, AL_LEFT | AL_VCENTER | AL_ELLIPSIS);
    }
    int paintMusic(Painter& p, int y) {
        const Theme& t = theme();
        const Fonts& F = fonts();
        Rect c(14, y, W - 28, MUSIC_H);
        cardBox(p, c, m.playing);
        p.iconCentered(m.receive ? "smartphone" : "headphones", 26, Rect(c.x + 8, c.y + 8, 44, 44), m.playing ? t.accent : t.textDim);
        const bool here = m.receive || audio::output() == audio::OUT_BT;
        p.textIn(Rect(c.x + 56, c.y + 8, c.w - 68, 22), m.name[0] ? m.name : "Устройство", F.bold, t.text, AL_LEFT | AL_VCENTER | AL_ELLIPSIS);
        const char* st = m.receive ? (m.playing ? "Звук идёт с телефона сюда" : "Музыка телефона может играть здесь")
                                   : !here ? "Подключены, звук идёт через компьютер" : m.playing ? "Звук компьютера идёт в наушники" : "Наушники ждут звука";
        p.textIn(Rect(c.x + 56, c.y + 30, c.w - 68, 20), st, F.small, t.textDim, AL_LEFT | AL_VCENTER | AL_ELLIPSIS);
        if (!m.receive) {
            swap = Rect(c.x + 14, c.y + 70, c.w - 28, 40);
            p.fillRound(swap, RADIUS_S, t.window); p.strokeRound(swap, RADIUS_S, 2, t.ink);
            p.textIn(swap, here ? "Играть через компьютер" : "Играть в наушниках", F.small, t.text, AL_CENTER | AL_VCENTER);
            return y + MUSIC_H + 10;
        }
        const int tw = c.w - 28 - (m.controls ? 140 : 0);
        p.textIn(Rect(c.x + 14, c.y + 62, tw, 24), m.title[0] ? m.title : "Название телефон не сообщил", m.title[0] ? F.bodySemi : F.small, m.title[0] ? t.text : t.textDim, AL_LEFT | AL_VCENTER | AL_ELLIPSIS);
        p.textIn(Rect(c.x + 14, c.y + 88, tw, 20), m.artist, F.small, t.textDim, AL_LEFT | AL_VCENTER | AL_ELLIPSIS);
        for (int i = 0; i < 3 && m.controls; ++i) {
            key[i] = Rect(c.right() - 138 + i * 42, c.y + 68, 38, 38);
            p.fillRound(key[i], 19, i == 1 ? t.accent : t.window); p.strokeRound(key[i], 19, 2, t.ink);
            p.iconCentered(i == 0 ? "skip-back" : i == 2 ? "skip-forward" : m.playing ? "pause" : "play", 18, key[i], i == 1 ? t.onAccent : t.text);
        }
        return y + MUSIC_H + 10;
    }
    int paintDevice(Painter& p, int i, int y) {
        const Theme& t = theme();
        const Fonts& F = fonts();
        const bts::Item& x = v.item[i];
        const bool up = x.step == Step::READY, more = chips(x);
        Rect c(14, y, W - 28, ROW_H + (more ? CHIP_H : 0));
        cardBox(p, c, up);
        row[i] = Rect(c.x, c.y, c.w, ROW_H);
        p.iconCentered(bts::whatIcon(x.what), 24, Rect(c.x + 8, c.y, 44, ROW_H), up ? t.success : t.textDim);
        p.textIn(Rect(c.x + 56, c.y + 8, c.w - 176, 24), x.name[0] ? x.name : "Без имени", F.bold, t.text, AL_LEFT | AL_VCENTER | AL_ELLIPSIS);
        p.textIn(Rect(c.x + 56, c.y + 32, c.w - 176, 20), bts::stepName(x.step, true), F.small, up ? t.success : t.textDim, AL_LEFT | AL_VCENTER | AL_ELLIPSIS);
        p.textIn(Rect(c.right() - 122, c.y, 110, ROW_H), busy(x.step) ? "" : up ? "Отключить" : "Подключить", F.small, t.accent, AL_RIGHT | AL_VCENTER);
        if (more) {
            const int w = (c.w - 28 - 8) / 2;
            if (x.canNet) { net[i] = Rect(c.x + 14, c.y + ROW_H - 2, w, 34); chip(p, net[i], "globe", x.netUp ? "Интернет идёт" : x.net ? "Нет ответа" : "Интернет", x.net); }
            if (x.canSms) { sms[i] = Rect(c.x + 14 + (x.canNet ? w + 8 : 0), c.y + ROW_H - 2, w, 34); chip(p, sms[i], "message-square", "Сообщения", x.sms && x.mine); }
        }
        return y + c.h + 8;
    }

public:
    BluetoothFly() : Form("Bluetooth", W, 300, WF_POPUP | WF_TOPMOST | WF_TRANSIENT | WF_NOTASKBAR) {
        frame = panelPopup(W, 300, true);
        owner = taskbarWindow();
        radius = RADIUS_L;
        power = add(new Switch(false));
        power->r = Rect(W - 14 - 56, 12, 56, 30);
        power->onChange = [this]() { bts::setOn(power->on); take(); };
        all = add(new Button("Найти новое, все устройства", BTN_SECONDARY, "bluetooth"));
        all->onClick = [this]() { destroy(); launch("bluetooth"); };
        take();
        setTimer(150);
    }
    void onEscape() override { destroy(); }
    void onTimer() override { Form::onTimer(); if (bts::version() != seen || audio::output() != out) take(); }
    void paintContent(Painter& p) override {
        const Theme& t = theme();
        const Fonts& F = fonts();
        for (int i = 0; i < ROWS; ++i) row[i] = net[i] = sms[i] = Rect();
        for (Rect& k : key) k = Rect();
        swap = Rect();
        p.text(20, 16, "Bluetooth", F.sub, t.text);
        p.fill(Rect(0, 52, W, 2), t.ink);
        int y = TOP;
        if (m.up) y = paintMusic(p, y);
        const int n = shown();
        for (int i = 0; i < n; ++i) y = paintDevice(p, i, y);
        if (!n) p.textWrap(Rect(20, y, W - 40, 60), v.on ? "Знакомых устройств пока нет. Включите сопряжение на наушниках или телефоне и нажмите кнопку ниже." : "Bluetooth выключен.", F.small, t.textDim, 19);
    }
    void onMouseContent(const MouseEvent& e) override {
        if (e.type != MOUSE_DOWN || e.button != BTN_LEFT) return;
        if (swap.contains(e.x, e.y)) { audio::setOutput(audio::output() == audio::OUT_BT ? audio::OUT_HDA : audio::OUT_BT); take(); return; }
        const u8 K[3] = { rc::PREV, m.playing ? rc::PAUSE : rc::PLAY, rc::NEXT };
        for (int i = 0; i < 3; ++i) if (key[i].contains(e.x, e.y)) { bts::press(K[i]); return; }
        for (int i = 0; i < ROWS && i < v.n; ++i) {
            const bts::Item& x = v.item[i];
            if (net[i].contains(e.x, e.y)) { bts::setNet(x.a, !x.net); take(); return; }
            if (sms[i].contains(e.x, e.y)) { if (!x.sms || !x.mine) bts::setSms(x.a, true); destroy(); launch("sms"); return; }
            if (!row[i].contains(e.x, e.y) || busy(x.step)) continue;
            if (x.step == Step::READY) bts::disconnect(x.a); else bts::connect(x.a);
            take();
            return;
        }
    }
};

Window* g_fly = nullptr;
bool alive(Window* w) {
    for (int i = 0; w && i < wm::count(); ++i) if (wm::at(i) == w && !w->dead) return true;
    return false;
}

// --- сообщения телефона ---------------------------------------------------

class SmsWindow : public Form {
    static constexpr int PAD = 20, HEAD = 58, SIDE = 320, FIELD = 44;
    bts::Inbox b;
    bts::View v;
    u32 seen = 0;
    char chosen_[24] = {};
    ListView* list;
    Button *bOn, *bSend;
    TextField *to, *text;
    bool wasSending = false;

    const net::bt::Sms* chosen() const { for (int i = 0; i < b.n; ++i) if (!strcmp(b.sms[i].handle, chosen_)) return &b.sms[i]; return nullptr; }
    const bts::Item* phone() const { for (int i = 0; i < v.n; ++i) if (v.item[i].known && v.item[i].step == Step::READY && v.item[i].canSms) return &v.item[i]; return nullptr; }
    // 20261231T235900 -> 31.12 23:59
    static void when(const char* w, char* o) {
        for (int i = 0; i < 13; ++i) if (!w[i]) { o[0] = 0; return; }
        const char d[] = { w[6], w[7], '.', w[4], w[5], ' ', w[9], w[10], ':', w[11], w[12], 0 };
        memcpy(o, d, sizeof(d));
    }
    static const char* who(const net::bt::Sms& s) { return s.name[0] ? s.name : s.number[0] ? s.number : "Без номера"; }

    void refresh() {
        seen = bts::version();
        bts::view(v); bts::inbox(b);
        const bool ready = b.any && b.state == Box::READY;
        const bts::Item* x = phone();
        list->visible = ready; to->visible = text->visible = bSend->visible = ready;
        bSend->enabled = ready && !b.sending;
        bOn->visible = !ready && x && x->mine && (!x->sms || b.state == Box::REFUSED || b.state == Box::OFF);
        list->selected = -1;
        for (int i = 0; i < b.n; ++i) if (!strcmp(b.sms[i].handle, chosen_)) list->selected = i;
        if (wasSending && !b.sending) {
            if (b.sent == 2) { text->setText(""); notify("Сообщение ушло", to->value(), "send", N_OK); }
            else notify("Сообщение не ушло", "Телефон отказался его отправить.", "send", N_WARN);
        }
        wasSending = b.sending;
        layout();
        invalidate();
    }
    void pick(int i) {
        if (i < 0 || i >= b.n) return;
        cp(chosen_, b.sms[i].handle, sizeof(chosen_));
        to->setText(b.sms[i].number);
        bts::openSms(chosen_);
        invalidate();
    }
    void send() {
        char num[32]; int k = 0;
        for (const char* c = to->value(); *c && k < 31; ++c) if (*c != ' ' && *c != '-' && *c != '(' && *c != ')') num[k++] = *c;
        num[k] = 0;
        if (!num[0]) { setFocus(to); return; }
        if (!text->length()) { setFocus(text); return; }
        if (!bts::sendSms(num, text->value())) notify("Сообщение не отправить", "Проверьте номер: только цифры и плюс впереди.", "send", N_WARN);
        refresh();
    }
    void paintRow(Painter& p, int i, Rect r, bool sel, bool hov) const {
        if (i >= b.n) return;
        const Theme& t = theme();
        const Fonts& F = fonts();
        const net::bt::Sms& s = b.sms[i];
        if (sel || hov) p.fillRound(r.inset(2), 6, sel ? t.accentSoft : t.hover);
        char d[16]; when(s.when, d);
        if (!s.read) p.fillCircle(r.x + 12.f, r.y + 20.f, 5.f, t.accent);
        p.textIn(Rect(r.x + 24, r.y + 8, r.w - 120, 24), who(s), s.read ? F.body : F.bold, t.text, AL_LEFT | AL_VCENTER | AL_ELLIPSIS);
        p.textIn(Rect(r.right() - 100, r.y + 8, 90, 24), d, F.caption, t.textDim, AL_RIGHT | AL_VCENTER);
        char one[160]; cp(one, s.text, sizeof(one));
        for (char* c = one; *c; ++c) if (*c == '\n') *c = ' ';
        p.textIn(Rect(r.x + 24, r.y + 32, r.w - 34, 20), one, F.small, t.textDim, AL_LEFT | AL_VCENTER | AL_ELLIPSIS);
    }

public:
    SmsWindow() : Form("Сообщения телефона", 900, 600) {
        setIcon("app-connect");
        minW = 700; minH = 400;
        SmsWindow* self = this;
        list = add(new ListView());
        list->rowH = 60;
        cp(list->emptyIcon, "message-square", 32); cp(list->emptyText, "Сообщений нет", 96);
        list->count = [self]() { return self->b.n; };
        list->paintRow = [self](Painter& p, int i, Rect r, bool sel, bool hov) { self->paintRow(p, i, r, sel, hov); };
        list->onSelect = [self](int i) { self->pick(i); };
        bOn = add(new Button("Показывать сообщения", BTN_PRIMARY, "message-square"));
        bOn->onClick = [self]() { if (const bts::Item* x = self->phone()) bts::setSms(x->a, true); self->refresh(); };
        to = add(new TextField("Кому: номер"));
        text = add(new TextField("Текст сообщения"));
        text->onEnter = [self]() { self->send(); };
        bSend = add(new Button("Отправить", BTN_PRIMARY, "send"));
        bSend->onClick = [self]() { self->send(); };
        refresh();
        setTimer(200);
    }
    void onTimer() override { Form::onTimer(); if (bts::version() != seen) refresh(); }
    void layout() override {
        const int W = clientW(), H = clientH(), x = SIDE + PAD;
        list->setRect(Rect(8, HEAD, SIDE - 16, H - HEAD - 8));
        bOn->setRect(Rect((W - 260) / 2, H / 2 + 60, 260, 42));
        to->setRect(Rect(x, H - PAD - FIELD * 2 - 10, 260, FIELD));
        text->setRect(Rect(x, H - PAD - FIELD, W - x - PAD - 160, FIELD));
        bSend->setRect(Rect(W - PAD - 150, H - PAD - FIELD, 150, FIELD));
    }
    void paintContent(Painter& p) override {
        const Theme& t = theme();
        const Fonts& F = fonts();
        const int W = clientW(), H = clientH();
        if (!list->visible) {
            const bts::Item* x = phone();
            const bool wait = b.any && (b.state == Box::OPENING || b.state == Box::WAITING);
            const char* head = !x ? "Телефон не подключён" : !x->mine ? "Это чужой телефон" : wait ? "Разрешите доступ на телефоне" : b.any && b.state == Box::REFUSED ? "Телефон не дал доступ" : "Сообщения выключены";
            const char* sub = !x ? "Подключите его в окне Bluetooth. iPhone сообщения показывать разрешает в своих настройках, Android спросит сам."
                            : !x->mine ? "Сообщения видит только тот, кто подключал телефон. Если это вы, забудьте телефон и подключите его заново."
                            : wait ? "На экране телефона появился вопрос о доступе к сообщениям." : "Телефон спросит разрешение один раз. Переписка на компьютере не сохраняется: отключился телефон, и её здесь нет.";
            p.iconCentered("message-square", 64, Rect(0, H / 2 - 130, W, 70), t.accent);
            p.textIn(Rect(PAD, H / 2 - 50, W - PAD * 2, 34), head, F.title, t.text, AL_CENTER | AL_VCENTER | AL_ELLIPSIS);
            p.textWrap(Rect((W - 520) / 2, H / 2 - 6, 520, 60), sub, F.small, t.textDim, 20);
            return;
        }
        p.fill(Rect(0, 0, SIDE, H), t.sidebar);
        p.fill(Rect(SIDE, 0, t.borderPx, H), t.ink);
        p.textIn(Rect(16, 10, SIDE - 32, 36), b.name[0] ? b.name : "Телефон", F.sub, t.text, AL_LEFT | AL_VCENTER | AL_ELLIPSIS);
        const int x = SIDE + PAD, w = W - x - PAD;
        const net::bt::Sms* s = chosen();
        if (!s) { p.textIn(Rect(x, 0, w, H - 120), "Выберите сообщение слева или напишите новое", F.body, t.textDim, AL_CENTER | AL_VCENTER); return; }
        char d[16]; when(s->when, d);
        p.textIn(Rect(x, 14, w - 120, 30), who(*s), F.sub, t.text, AL_LEFT | AL_VCENTER | AL_ELLIPSIS);
        p.textIn(Rect(x + w - 120, 14, 120, 30), d, F.small, t.textDim, AL_RIGHT | AL_VCENTER);
        p.textIn(Rect(x, 44, w, 20), s->name[0] ? s->number : "", F.small, t.textDim, AL_LEFT | AL_VCENTER);
        Rect card(x, 76, w, H - PAD - FIELD * 2 - 24 - 76);
        p.fillRound(card, RADIUS, t.card); p.strokeRound(card, RADIUS, t.borderPx, t.divider);
        p.textWrap(card.inset(16), s->text, F.body, t.text, 24);
    }
};
}

Window* launchSms(const char*) { SmsWindow* w = new SmsWindow(); w->centerOn(nullptr); wm::add(w, true); return w; }

void quickBluetooth() {
    if (alive(g_fly)) { g_fly->destroy(); g_fly = nullptr; return; }
    g_fly = new BluetoothFly();
    wm::add(g_fly, true);
}

void bluetoothTick() {
    static u64 next = 0;
    if (wm::nowMs() < next || !bts::present()) return;
    next = wm::nowMs() + 400;
    if (!locked()) bts::setUser(shell::userLogin());
    // Что играет у нас: наушники с экранчиком показывают название.
    static int gen = -1; static bool was = false;
    const bool on = player::active() && !player::paused();
    const int g = player::gen() + nowPlayingGen();
    if (g != gen || on != was) {
        gen = g; was = on;
        const NowPlaying& now = nowPlaying();
        char t[200]; cp(t, now.artist, sizeof(t));
        if (t[0] && now.title[0]) cat(t, " - ", sizeof(t));
        cat(t, now.title, sizeof(t));
        bts::setOurs(t, on);
    }
    static u32 seen = 0, fresh = 0;
    if (bts::version() == seen) return;
    seen = bts::version();
    static bts::Inbox b;
    bts::inbox(b);
    if (!b.any) { fresh = 0; return; }
    if (b.fresh <= fresh) { fresh = b.fresh; return; }
    fresh = b.fresh;
    // На запертом экране ни имени, ни текста: их увидит кто угодно.
    int i = 0; while (i < b.n && b.sms[i].read) ++i;
    const bool show = !locked() && i < b.n;
    notify(show ? (b.sms[i].name[0] ? b.sms[i].name : b.sms[i].number) : "Новое сообщение", show ? b.sms[i].text : "Пришло на телефон", "message-square", N_INFO);
}
}
