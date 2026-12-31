#include "newyear.hpp"
#include "../drivers/layouts.hpp"
#include "settings_keys.hpp"
#include "dnd_time.hpp"
#include "applist.hpp"
#include "../vpn/vpn.hpp"
#include "../drivers/backlight.hpp"
#include "../ui/locale.hpp"
// ЫвакОС - уведомления и всплывающие панели трея (громкость, календарь, центр

#include "applist.hpp"
#include "../ui/dialogs.hpp"
#include "../drivers/keyboard.hpp"
#include "../audio/audio.hpp"
#include "../audio/mixer.hpp"
#include "../drivers/rtc.hpp"
#include "../lib/string.h"
#include "../net/net.hpp"
#include "../net/wifi.hpp"

namespace yvak::desk {
namespace {
void scopy(char* d, const char* s, int cap) {
    int i = 0;
    if (s) for (; s[i] && i < cap - 1; ++i) d[i] = s[i];
    // Не влезло - отрезаю по целой букве: половина кириллической рисуется квадратом.
    if (s && s[i]) while (i > 0 && ((u8)s[i] & 0xC0) == 0x80) --i;
    d[i] = 0;
}

struct Note { char title[96]; char text[320]; char icon[32]; int kind; u64 epoch; };
constexpr int HIST = 30;
constexpr u64 OSD_MS = 1200;
Note g_hist[HIST];
int g_nh = 0;

bool alive(Window* w) {
    if (!w) return false;
    for (int i = 0; i < wm::count(); ++i) if (wm::at(i) == w && !w->dead) return true;
    return false;
}

Color kindColor(int k) {
    const Theme& t = theme();
    return k == N_OK ? t.success : k == N_WARN ? t.warning : k == N_ERROR ? t.danger : t.accent;
}

class Toast : public Window {
public:
    Note n;
    u64 until;
    bool hot = false;
    char button[40] = "";
    Fn<void()> action;
    Rect btnR;
    Toast(const Note& note, const char* btn = nullptr) : Window("", 380, 96, WF_POPUP | WF_TOPMOST | WF_NOFOCUS | WF_NOTASKBAR | WF_NOTIFY) {
        n = note;
        if (btn) scopy(button, btn, sizeof(button));
        until = wm::nowMs() + (cfgInt("notify.long", 0) ? 15000 : 6000);
        int th = measureWrap(380 - 80, n.text, fonts().small) + 52 + (button[0] ? 44 : 0);
        frame = Rect(0, 0, 380, imax(80, imin(th, 224)));
        setTimer(200);
    }
    void paint(Painter& p) override {
        const Theme& t = theme();
        const Fonts& F = fonts();

        p.fillRound4(Rect(0, 0, 10, frame.h), (float)radius, 0, 0, (float)radius, kindColor(n.kind));
        p.fill(Rect(10, 0, 2, frame.h), t.ink);
        const char* ic = n.icon[0] ? n.icon : "app-welcome";
        p.icon(ic, 32, 24, 16, t.text);
        p.textIn(Rect(68, 12, frame.w - 110, 22), n.title, F.bold, t.text, AL_LEFT | AL_VCENTER | AL_ELLIPSIS);
        p.textWrap(Rect(68, 36, frame.w - 84, frame.h - 44), n.text, F.small, t.textDim);
        if (hot) p.icon("x", 16, frame.w - 30, 14, t.textDim);
        if (button[0]) {
            btnR = Rect(68, frame.h - 44, textWidth(F.bold, button) + 28, 34);
            p.fillRound(btnR, RADIUS_S, t.window);
            p.strokeRound(btnR, RADIUS_S, 2, t.ink);
            p.textIn(btnR, button, F.bold, t.text, AL_CENTER | AL_VCENTER);
        }
    }
    void onMouse(const MouseEvent& e) override {
        if (e.type == MOUSE_MOVE && !hot) { hot = true; invalidate(); until = wm::nowMs() + 6000; }
        if (e.type == MOUSE_LEAVE) { hot = false; invalidate(); }
        if (e.type == MOUSE_UP) {
            Fn<void()> a = action;
            bool hit = button[0] && btnR.contains(e.x, e.y);
            destroy();
            if (hit && a) a();
        }
    }
    void onTimer() override { if (!hot && wm::nowMs() > until) destroy(); }
};

Toast* g_toasts[4];

// Громкость кнопками на корпусе: панелька внизу экрана, сама гаснет.
class VolOsd : public Window {
public:
    u64 until = 0;
    VolOsd() : Window("", 320, 92, WF_POPUP | WF_TOPMOST | WF_NOFOCUS | WF_NOTASKBAR) {
        setTimer(150);
    }
    void paint(Painter& p) override {
        const Theme& t = theme();
        const Fonts& F = fonts();
        Rect r(0, 0, frame.w, frame.h);
        p.fillRound(r, (float)radius, t.card);
        p.strokeRound(r, (float)radius, 2, t.ink);
        int v = audio::volume();
        bool m = audio::muted() || v == 0;
        p.icon(m ? "volume-x" : v < 50 ? "volume-1" : "volume-2", 28, 22, 20);
        char b[32]; int k = 0;
        if (m) scopy(b, "без звука", sizeof(b));
        else {
            if (v >= 100) b[k++] = '1';
            if (v >= 10) b[k++] = (char)('0' + v / 10 % 10);
            b[k++] = (char)('0' + v % 10);
            b[k++] = ' '; b[k++] = '%'; b[k] = 0;
        }
        p.text(68, 16, b, F.bold, t.text);
        Rect bar(68, 50, frame.w - 92, 16);
        p.fillRound(bar, 8, t.window);
        p.strokeRound(bar, 8, 2, t.ink);
        int w = m ? 0 : (bar.w - 6) * imin(v, volumeCap()) / volumeCap();
        if (w > 0) p.fillRound(Rect(bar.x + 3, bar.y + 3, w, bar.h - 6), 5, v > 100 ? t.warning : t.accent);
    }
    void onTimer() override { if (wm::nowMs() > until) destroy(); }
};

VolOsd* g_vol = nullptr;

// Плашка раскладки посреди экрана, как в Плазме: глазами видно, не глядя в угол.
class LayoutOsd : public Window {
public:
    u64 until;
    LayoutOsd() : Window("", 420, 84, WF_POPUP | WF_TOPMOST | WF_NOFOCUS | WF_NOTASKBAR) {
        until = wm::nowMs() + OSD_MS;
        Rect wa = wm::workArea();
        moveTo(wa.x + (wa.w - frame.w) / 2, wa.y + wa.h * 3 / 4);
        setTimer(150);
    }
    void paint(Painter& p) override {
        const Theme& t = theme();
        Rect r(0, 0, frame.w, frame.h);
        p.fillRound(r, (float)radius, t.card);
        p.strokeRound(r, (float)radius, 2, t.ink);
        p.textIn(r.inset(12), keyboard::layout().name, fonts().title, t.text, AL_CENTER | AL_VCENTER);
    }
    void onTimer() override { if (wm::nowMs() > until) destroy(); }
};
LayoutOsd* g_layoutOsd = nullptr;

void layoutToasts() {
    bool top = taskbarTop();
    Rect wa = wm::workArea();
    int y = top ? wa.y + 16 : wa.bottom() - 16;
    for (int i = 0; i < 4; ++i) {
        Toast* t = g_toasts[i];
        if (!alive(t)) { g_toasts[i] = nullptr; continue; }
        if (!top) y -= t->frame.h;
        t->moveTo(wa.right() - t->frame.w - 20, y);
        y += top ? t->frame.h + 14 : -14;
    }
}

class Flyout : public Form {
public:
    Flyout(const char* t, int w, int h) : Form(t, w, h, WF_POPUP | WF_TOPMOST | WF_TRANSIENT | WF_NOTASKBAR) {
        frame = panelPopup(w, h, true);
        owner = taskbarWindow();
        radius = RADIUS_L;
    }
    void onEscape() override { destroy(); }
};

// Окно громкости как в Plasma: вкладка "Устройства" (выход, вход, "Громче 100%") и
// вкладка "Приложения" (системные звуки и плееры). Плееры у нас пишут в один поток
// микшера, поэтому в "Приложениях" у них одна общая строка.
// Потоки программ в микшере (не плеер и не системные звуки): строки во вкладке "Приложения".
constexpr int MAX_APP_ROWS = 4, APP_ROW_H = 70;
int appStreams(audio::mixer::Info* out) {
    audio::mixer::Info all[audio::mixer::MAX_STREAMS];
    int n = audio::mixer::list(all, audio::mixer::MAX_STREAMS), k = 0;
    for (int i = 0; i < n && k < MAX_APP_ROWS; ++i)
        if (!all[i].sample && strcmp(all[i].name, "плеер")) out[k++] = all[i];
    return k;
}
int appRowsNow() { audio::mixer::Info tmp[MAX_APP_ROWS]; return appStreams(tmp); }

class VolumeFly : public Flyout {
public:
    static constexpr int W = 400, BASE_H = 360;
    int H;
    Segmented* tabs;
    Slider *outSl, *streamSl;
    Switch *boost, *events;
    Rect outCard, inCard, sysCard, playCard;
    audio::mixer::Info apps[MAX_APP_ROWS];
    Slider* appSl[MAX_APP_ROWS] = {};
    int nApps = 0;

    VolumeFly() : Flyout("Звук", W, BASE_H + appRowsNow() * APP_ROW_H), H(BASE_H + appRowsNow() * APP_ROW_H) {
        frame.x -= 150;
        VolumeFly* self = this;
        tabs = add(new Segmented());
        tabs->add("Устройства"); tabs->add("Приложения");
        tabs->r = Rect(16, 14, W - 32, 38);
        tabs->onChange = [self](int) { self->showTab(); };
        outSl = add(new Slider(0, volumeCap(), audio::volume()));
        outSl->onChange = [self]() {
            audio::setVolume(self->outSl->value);
            if (self->outSl->value) audio::setMuted(false);
            saveVolume(); self->invalidate(); taskbarChanged();
        };
        boost = add(new Switch(cfgInt("sound.boost", 0) != 0));
        boost->onChange = [self]() { self->setBoost(self->boost->on); };
        events = add(new Switch(audio::eventsOn()));
        events->onChange = [self]() { audio::setEventsOn(self->events->on); setCfgInt("snd.events", self->events->on ? 1 : 0); };
        streamSl = add(new Slider(0, 100, audio::streamVolume()));
        streamSl->onChange = [self]() { audio::streamSetVolume(self->streamSl->value); setCfgInt("audias.vol", self->streamSl->value); self->invalidate(); };
        outCard = Rect(14, 66, W - 28, 150);
        inCard = Rect(14, 228, W - 28, 76);
        sysCard = Rect(14, 66, W - 28, 76);
        playCard = Rect(14, 154, W - 28, 110);
        outSl->r = Rect(outCard.x + 48, outCard.y + 52, outCard.w - 64, 36);
        boost->r = Rect(outCard.right() - 64, outCard.y + 102, 52, 36);
        events->r = Rect(sysCard.right() - 64, sysCard.y + 20, 52, 36);
        streamSl->r = Rect(playCard.x + 48, playCard.y + 58, playCard.w - 64, 36);
        nApps = appStreams(apps);
        for (int i = 0; i < nApps; ++i) {
            int vol = apps[i].volume * 100 / audio::mixer::UNITY;
            Slider* sl = add(new Slider(0, 100, vol > 100 ? 100 : vol));
            int id = apps[i].id;
            sl->onChange = [self, sl, id]() { audio::mixer::setVolume(id, sl->value * audio::mixer::UNITY / 100); self->invalidate(); };
            sl->r = Rect(appCard(i).x + 48, appCard(i).y + 26, appCard(i).w - 112, 32);
            appSl[i] = sl;
        }
        showTab();
        setFocus(outSl);
    }

    void showTab() {
        bool dev = tabs->selected == 0;
        outSl->visible = boost->visible = dev;
        events->visible = streamSl->visible = !dev;
        for (int i = 0; i < nApps; ++i) appSl[i]->visible = !dev;
        invalidate();
    }

    // Выключили "Громче 100%" на 140%: громкость опускается до 100, иначе ползунок
    // показал бы больше, чем умеет.
    void setBoost(bool on) {
        setCfgInt("sound.boost", on ? 1 : 0);
        if (!on && audio::volume() > 100) { audio::setVolume(100); saveVolume(); }
        outSl->maxV = volumeCap();
        outSl->value = audio::volume();
        taskbarChanged();
        invalidate();
    }

    static void pct(char* b, int v) {
        int k = 0;
        if (v >= 100) b[k++] = (char)('0' + v / 100);
        if (v >= 10) b[k++] = (char)('0' + v / 10 % 10);
        b[k++] = (char)('0' + v % 10); b[k++] = '%'; b[k] = 0;
    }

    void cardBox(Painter& p, Rect r) {
        const Theme& t = theme();
        p.fillRound(r, RADIUS_S, t.card);
        p.strokeRound(r, RADIUS_S, 2, t.ink);
    }

    void paintContent(Painter& p) override {
        const Theme& t = theme();
        const Fonts& F = fonts();
        char b[8];
        if (tabs->selected == 0) {
            cardBox(p, outCard);
            p.icon("volume-2", 18, outCard.x + 14, outCard.y + 16, t.text);
            p.textIn(Rect(outCard.x + 44, outCard.y + 10, outCard.w - 120, 30), audio::ready() ? audio::deviceName() : "Звуковая карта не найдена", F.bold, audio::ready() ? t.text : t.danger, AL_LEFT | AL_VCENTER | AL_ELLIPSIS);
            pct(b, audio::volume());
            p.textIn(Rect(outCard.right() - 80, outCard.y + 10, 66, 30), b, F.bold, audio::volume() > 100 ? t.warning : t.text, AL_RIGHT | AL_VCENTER);
            Rect mr = muteR();
            if (audio::muted()) p.fillRound(mr, RADIUS_S, t.selected);
            p.iconCentered(audio::muted() ? "volume-x" : "volume-1", 18, mr, audio::muted() ? t.danger : t.text);
            p.text(outCard.x + 14, outCard.y + 110, "Громче 100%", F.body, t.text);
            cardBox(p, inCard);
            p.icon("mic-vocal", 18, inCard.x + 14, inCard.y + 16, t.textDim);
            p.text(inCard.x + 44, inCard.y + 12, "Вход: микрофон", F.bold, t.textDim);
            p.text(inCard.x + 44, inCard.y + 40, "Запись звука пока не поддерживается.", F.small, t.textDim);
        } else {
            cardBox(p, sysCard);
            p.icon("bell", 18, sysCard.x + 14, sysCard.y + 16, t.text);
            p.text(sysCard.x + 44, sysCard.y + 12, "Системные звуки", F.bold, t.text);
            p.text(sysCard.x + 44, sysCard.y + 40, "Вход, уведомления, ошибки", F.small, t.textDim);
            cardBox(p, playCard);
            p.icon("music", 18, playCard.x + 14, playCard.y + 16, t.text);
            p.text(playCard.x + 44, playCard.y + 12, "Музыка и видео", F.bold, t.text);
            // Поток микшера открыт всегда; играет он, только когда в нём что-то есть.
            const char* st = audio::streamPaused() ? "на паузе" : audio::streamQueued() ? "играет" : "тишина";
            p.text(playCard.x + 44, playCard.y + 34, st, F.small, t.textDim);
            pct(b, audio::streamVolume());
            p.textIn(Rect(playCard.right() - 80, playCard.y + 10, 66, 30), b, F.bold, t.text, AL_RIGHT | AL_VCENTER);
            for (int i = 0; i < nApps; ++i) {
                Rect r = appCard(i);
                cardBox(p, r);
                p.icon("app-window", 18, r.x + 14, r.y + 8, t.text);
                char nm[64]; scopy(nm, apps[i].name, sizeof(nm));
                p.textIn(Rect(r.x + 44, r.y + 2, r.w - 170, 26), nm, F.bold, t.text, AL_LEFT | AL_VCENTER | AL_ELLIPSIS);
                p.textIn(Rect(r.right() - 130, r.y + 2, 116, 26), audio::mixer::categoryName(apps[i].cat), F.small, t.textDim, AL_RIGHT | AL_VCENTER);
                pct(b, appSl[i]->value);
                p.textIn(Rect(r.right() - 60, r.y + 26, 48, 32), b, F.small, t.text, AL_RIGHT | AL_VCENTER);
            }
        }
        Rect setR(14, H - 50, W - 28, 38);
        p.fillRound(setR, RADIUS_S, t.window);
        p.strokeRound(setR, RADIUS_S, 2, t.ink);
        p.icon("settings", 16, setR.x + 14, setR.y + 11, t.text);
        p.textIn(Rect(setR.x + 40, setR.y, setR.w - 50, setR.h), "Настройки звука", F.small, t.text, AL_LEFT | AL_VCENTER);
    }

    Rect appCard(int i) const { return Rect(14, playCard.bottom() + 10 + i * APP_ROW_H, W - 28, APP_ROW_H - 8); }

    // Значок динамика у ползунка: щелчок выключает и включает звук.
    Rect muteR() const { return Rect(outCard.x + 8, outCard.y + 52, 34, 36); }

    void onMouseContent(const MouseEvent& e) override {
        if (e.type != MOUSE_DOWN || e.button != BTN_LEFT) return;
        if (Rect(14, H - 50, W - 28, 38).contains(e.x, e.y)) { close(); launch("settings", "sound"); return; }
        if (tabs->selected == 0 && muteR().contains(e.x, e.y)) {
            audio::setMuted(!audio::muted());
            saveVolume(); invalidate(); taskbarChanged();
        }
    }
};

class WifiPassDlg : public Form {
public:
    char ssid[33];
    TextField* f;
    CheckBox* show;
    Button *ok, *cancel;
    Label* msg;
    bool waiting = false;
    WifiPassDlg(const char* s) : Form("Подключение к Wi-Fi", 440, 262, WF_DIALOG) {
        scopy(ssid, s, sizeof(ssid));
        f = add(new TextField("Пароль сети"));
        f->password = true;
        scopy(f->icon, "lock-keyhole", 32);
        f->r = Rect(24, 78, 392, 44);
        show = add(new CheckBox("Показать пароль"));
        show->r = Rect(24, 130, 200, 30);
        msg = add(new Label("", fonts().small));
        msg->role = 4;
        msg->r = Rect(24, 162, 392, 22);
        ok = add(new Button("Подключиться", BTN_PRIMARY, "wifi"));
        ok->r = Rect(236, 204, 180, 42);
        cancel = add(new Button("Отмена", BTN_SECONDARY));
        cancel->r = Rect(116, 204, 110, 42);
        WifiPassDlg* self = this;
        show->onChange = [self]() { self->f->password = !self->show->on; self->f->invalidate(); };
        ok->onClick = [self]() { self->onAccept(); };
        cancel->onClick = [self]() { self->close(); };
        f->onEnter = [self]() { self->onAccept(); };
        setFocus(f);
    }
    void paintContent(Painter& p) override {
        const Theme& t = theme();
        p.icon("wifi", 24, 24, 22, t.text);
        p.textIn(Rect(60, 16, 360, 26), ssid, fonts().sub, t.text, AL_LEFT | AL_VCENTER | AL_ELLIPSIS);
        p.text(60, 44, "Сеть защищена паролем (WPA2)", fonts().small, t.textDim);
    }
    void onAccept() override {
        if (waiting) return;
        if (f->length() < 8) { msg->role = 4; msg->setText("нужно от 8 символов"); return; }
        if (!net::wifi::connect(ssid, f->value())) { msg->role = 4; msg->setText(net::wifi::lastError()); return; }

        waiting = true;
        ok->enabled = false;
        msg->role = 1; msg->setText("подключаюсь…");
        setTimer(250);
        invalidate();
    }
    void onTimer() override {
        Form::onTimer();
        if (!waiting) return;
        int st = net::wifi::state();
        if (st == net::wifi::ST_CONNECTING) return;
        waiting = false;
        ok->enabled = true;
        if (st == net::wifi::ST_CONNECTED && !strcmp(net::wifi::connectedSsid(), ssid)) {
            notify("Wi-Fi", net::wifi::stateText(), "wifi", N_OK);
            close();
            return;
        }
        const char* e = net::wifi::lastError();
        msg->role = 4; msg->setText(e && e[0] ? e : "не подключилось");
        f->selectAll();
        setFocus(f);
        invalidate();
    }
    void onEscape() override { close(); }
};

class NetFly : public Flyout {
public:
    u64 ver = 0, wver = 0;
    Rect renewR[6];
    Rect setR, wifiTog, wifiScan;
    Rect apR[6];
    char apSsid[6][33];
    int nWired = 0;
    static int wiredCount() { int n = 0; for (int i = 0; i < net::ifCount(); ++i) if (net::ifAt(i)->kind != 2) ++n; return n; }
    static int heightFor() {
        int n = wiredCount();
        int h = 76 + n * 92 + 48;
        if (net::wifi::available()) h += 64 + 6 * 46 + 8;
        else if (!n) h += 92;
        return h;
    }
    NetFly() : Flyout("Сеть", 400, heightFor()) {
        frame.x -= 100;
        nWired = wiredCount();
        setTimer(400);
        if (net::wifi::available() && net::wifi::radioOn() && net::wifi::apCount() == 0) net::wifi::scan();
    }
    void paintContent(Painter& p) override {
        const Theme& t = theme();
        const Fonts& F = fonts();
        ver = net::version();
        wver = net::wifi::version();
        p.text(20, 16, "Сеть", F.sub, t.text);
        net::Netif* pr = net::primary();
        p.textIn(Rect(frame.w - 200, 16, 180, 24), pr ? "подключено" : "не подключено", F.bold, pr ? t.success : t.textDim, AL_RIGHT | AL_VCENTER);
        p.fill(Rect(0, 52, frame.w, 2), t.ink);
        int y = 66;
        setR = Rect(14, frame.h - 54, frame.w - 28, 40);
        p.fillRound(setR, RADIUS_S, t.window);
        p.strokeRound(setR, RADIUS_S, 2, t.ink);
        p.icon("settings", 16, setR.x + 14, setR.y + 12, t.text);
        p.textIn(Rect(setR.x + 40, setR.y, setR.w - 50, setR.h), "Настройки сети", F.small, t.text, AL_LEFT | AL_VCENTER);
        if (!nWired && !net::wifi::available()) {
            p.icon("wifi-off", 24, 20, y + 6, t.textDim);
            p.textWrap(Rect(60, y, frame.w - 80, 80), "Нет подключений. Подойдёт кабель или телефон по USB в режиме модема.", F.small, t.textDim, 19);
            return;
        }
        int ci = 0;
        for (int i = 0; i < net::ifCount() && ci < 6; ++i) {
            net::Netif* n = net::ifAt(i);
            if (n->kind == 2) continue;
            const char* ic = n->kind == 1 || n->kind == net::NIF_BT ? "smartphone" : "ethernet-port";
            Rect card(14, y, frame.w - 28, 80);
            p.fillRound(card, RADIUS_S, n == pr ? t.selected : t.card);
            p.strokeRound(card, RADIUS_S, 2, t.ink);
            p.icon(ic, 24, card.x + 14, card.y + 14, n->link ? t.text : t.textDim);
            char head[96]; int k = 0;
            const char* kn = n->kind == net::NIF_BT ? "Bluetooth" : n->kind == 1 ? "USB-модем" : "Ethernet";
            for (const char* c = kn; *c; ++c) head[k++] = *c;
            head[k++] = ' '; head[k++] = '(';
            for (const char* c = n->name; *c; ++c) head[k++] = *c;
            head[k++] = ')'; head[k] = 0;
            p.text(card.x + 52, card.y + 10, head, F.bold, t.text);
            p.textIn(Rect(card.x + 52, card.y + 30, card.w - 160, 18), n->desc, F.caption, t.textDim, AL_LEFT | AL_VCENTER | AL_ELLIPSIS);
            char st[64];
            if (!n->link) scopy(st, n->kind == 1 ? "телефон не отвечает" : "кабель не подключён", sizeof(st));
            else if (!n->configured) scopy(st, "получаю адрес...", sizeof(st));
            else { net::ipStr(n->ip, st); }
            p.text(card.x + 52, card.y + 52, st, F.small, n->configured ? t.text : t.textDim);
            renewR[ci] = Rect(card.right() - 104, card.y + 22, 92, 34);
            p.fillRound(renewR[ci], RADIUS_S, t.window);
            p.strokeRound(renewR[ci], RADIUS_S, 2, t.ink);
            p.textIn(renewR[ci], "Обновить", F.small, t.text, AL_CENTER | AL_VCENTER);
            y += 92;
            ++ci;
        }
        if (!net::wifi::available()) return;

        bool on = net::wifi::radioOn();
        p.icon(on ? "wifi" : "wifi-off", 20, 20, y + 10, t.text);
        p.text(50, y + 4, "Wi-Fi", F.bold, t.text);
        p.textIn(Rect(50, y + 24, 230, 18), net::wifi::stateText(), F.caption, t.textDim, AL_LEFT | AL_VCENTER | AL_ELLIPSIS);

        wifiTog = Rect(frame.w - 74, y + 8, 52, 28);
        p.fillRound(wifiTog, 14, on ? t.accent : t.window);
        p.strokeRound(wifiTog, 14, 2, t.ink);
        p.fillCircle(on ? wifiTog.right() - 14.f : wifiTog.x + 14.f, wifiTog.y + 14.f, 9, on ? t.onAccent : t.ink);
        wifiScan = Rect(frame.w - 74 - 44, y + 6, 34, 32);
        if (on) p.iconCentered("refresh-cw", 16, wifiScan, net::wifi::state() == net::wifi::ST_SCANNING ? t.accent : t.text);
        y += 52;
        const char* err = net::wifi::lastError();
        int n = on ? net::wifi::apCount() : 0;
        for (int i = 0; i < 6; ++i) { apR[i] = Rect(); apSsid[i][0] = 0; }
        if (on && !n) p.text(24, y + 10, net::wifi::state() == net::wifi::ST_SCANNING ? "ищу сети…" : "сетей не найдено", F.small, t.textDim);
        const char* cur = net::wifi::connectedSsid();
        for (int i = 0; i < n && i < 6; ++i) {
            net::wifi::Ap ap;
            if (!net::wifi::apAt(i, ap)) break;
            Rect r(14, y + i * 46, frame.w - 28, 42);
            apR[i] = r;
            scopy(apSsid[i], ap.ssid, 33);
            bool isCur = cur[0] && !strcmp(cur, ap.ssid);
            p.fillRound(r, RADIUS_S, isCur ? t.selected : t.card);
            p.strokeRound(r, RADIUS_S, 1.5f, isCur ? t.ink : t.border);
            const char* ic = ap.rssi > -60 ? "wifi" : ap.rssi > -70 ? "wifi-high" : ap.rssi > -80 ? "wifi-low" : "wifi-zero";
            p.icon(ic, 18, r.x + 12, r.y + 12, t.text);
            p.textIn(Rect(r.x + 40, r.y, r.w - 140, r.h), ap.ssid[0] ? ap.ssid : "(скрытая сеть)", isCur ? F.bold : F.small, t.text, AL_LEFT | AL_VCENTER | AL_ELLIPSIS);
            if (ap.secure) p.icon("lock", 14, r.right() - 26, r.y + 14, t.textDim);
            const char* tag = isCur ? "подключено" : net::wifi::known(ap.ssid) ? "сохранена" : "";
            p.textIn(Rect(r.right() - 120, r.y, 88, r.h), tag, F.caption, isCur ? t.success : t.textDim, AL_RIGHT | AL_VCENTER);
        }
        if (err[0] && net::wifi::state() == net::wifi::ST_FAILED)
            p.textIn(Rect(20, setR.y - 26, frame.w - 40, 20), err, F.caption, t.danger, AL_LEFT | AL_VCENTER | AL_ELLIPSIS);
    }
    void onMouseContent(const MouseEvent& e) override {
        if (e.type != MOUSE_DOWN || e.button != BTN_LEFT) return;
        if (setR.contains(e.x, e.y)) { close(); launch("settings", "network"); return; }
        int ci = 0;
        for (int i = 0; i < net::ifCount() && ci < 6; ++i) {
            if (net::ifAt(i)->kind == 2) continue;
            if (renewR[ci].contains(e.x, e.y)) { net::renew(net::ifAt(i)); invalidate(); return; }
            ++ci;
        }
        if (!net::wifi::available()) return;
        if (wifiTog.contains(e.x, e.y)) { net::wifi::setRadio(!net::wifi::radioOn()); if (net::wifi::radioOn()) net::wifi::scan(); invalidate(); return; }
        if (wifiScan.contains(e.x, e.y)) { net::wifi::scan(); invalidate(); return; }
        for (int i = 0; i < 6; ++i) {
            if (!apR[i].contains(e.x, e.y) || !apSsid[i][0]) continue;
            const char* cur = net::wifi::connectedSsid();
            if (cur[0] && !strcmp(cur, apSsid[i])) {
                static char name[33];
                scopy(name, apSsid[i], 33);
                messageBox(nullptr, "Wi-Fi", "Отключиться от этой сети?", "Отключить|Забыть пароль|Отмена", DLG_QUESTION, [](int r) {
                    if (r == 0) net::wifi::disconnect();
                    else if (r == 1) { net::wifi::disconnect(); net::wifi::forget(name); }
                });
                return;
            }
            net::wifi::Ap ap;
            bool secure = true;
            for (int k = 0; k < net::wifi::apCount(); ++k) if (net::wifi::apAt(k, ap) && !strcmp(ap.ssid, apSsid[i])) { secure = ap.secure; break; }

            static char lastTry[33];
            bool retry = net::wifi::state() == net::wifi::ST_FAILED && !strcmp(lastTry, apSsid[i]);
            if (!secure || (net::wifi::known(apSsid[i]) && !retry)) {
                scopy(lastTry, apSsid[i], sizeof(lastTry));
                net::wifi::connect(apSsid[i], nullptr);
                invalidate();
                return;
            }
            WifiPassDlg* d = new WifiPassDlg(apSsid[i]);
            d->centerOn(nullptr);
            wm::add(d, true);
            destroy();
            return;
        }
    }
    void onTimer() override { Form::onTimer(); if (net::version() != ver || net::wifi::version() != wver) invalidate(); }
};

class CalendarFly : public Flyout {
public:
    int y, m;
    Rect prevR, nextR;
    CalendarFly() : Flyout("Календарь", 360, 420) {
        rtc::DateTime d = rtc::local();
        y = d.year; m = d.month;
    }
    void paintContent(Painter& p) override {
        const Theme& t = theme();
        const Fonts& F = fonts();
        rtc::DateTime now = rtc::local();
        char big[64]; int k = 0;
        const char* wd = rtc::weekdayName(now.weekday);

        u32 cp; int nb = utf8Decode(wd, -1, cp);
        char up[4]; int un = utf8Encode(cp >= 0x430 && cp <= 0x44F ? cp - 32 : cp, up);
        for (int i = 0; i < un; ++i) big[k++] = up[i];
        for (int i = nb; wd[i]; ++i) big[k++] = wd[i];
        big[k++] = ','; big[k++] = ' ';
        if (now.day >= 10) big[k++] = (char)('0' + now.day / 10);
        big[k++] = (char)('0' + now.day % 10); big[k++] = ' ';
        for (const char* c = rtc::monthName(now.month); *c; ++c) big[k++] = *c;
        big[k] = 0;
        char tm[8] = { (char)('0' + now.hour / 10), (char)('0' + now.hour % 10), ':', (char)('0' + now.minute / 10), (char)('0' + now.minute % 10), 0 };
        p.text(20, 14, tm, F.header, t.text);
        p.text(20, 52, big, F.body, t.textDim);
        p.fill(Rect(0, 84, frame.w, 2), t.ink);

        char mh[40]; k = 0;
        const char* mn = rtc::monthNameNom(m);
        nb = utf8Decode(mn, -1, cp);
        un = utf8Encode(cp >= 0x430 && cp <= 0x44F ? cp - 32 : cp, up);
        for (int i = 0; i < un; ++i) mh[k++] = up[i];
        for (int i = nb; mn[i]; ++i) mh[k++] = mn[i];
        mh[k++] = ' ';
        int yy = y; char yb[6]; int yk = 0; while (yy) { yb[yk++] = (char)('0' + yy % 10); yy /= 10; }
        while (yk) mh[k++] = yb[--yk];
        mh[k] = 0;
        p.text(20, 98, mh, F.sub, t.text);
        prevR = Rect(frame.w - 84, 96, 30, 28); nextR = Rect(frame.w - 46, 96, 30, 28);
        p.strokeRound(prevR, 6, 2, t.ink); p.iconCentered("chevron-left", 16, prevR, t.text);
        p.strokeRound(nextR, 6, 2, t.ink); p.iconCentered("chevron-right", 16, nextR, t.text);
        static const char* WD[] = { "Пн", "Вт", "Ср", "Чт", "Пт", "Сб", "Вс" };
        int cw = (frame.w - 32) / 7;
        for (int i = 0; i < 7; ++i) p.textIn(Rect(16 + i * cw, 136, cw, 22), WD[i], F.caption, i >= 5 ? t.accent : t.textDim, AL_CENTER | AL_VCENTER);
        int first = (rtc::weekdayOf(y, m, 1) + 6) % 7;
        int days = rtc::daysInMonth(y, m);
        for (int d = 1; d <= days; ++d) {
            int cell = first + d - 1;
            Rect r(16 + (cell % 7) * cw + 3, 162 + (cell / 7) * 40, cw - 6, 36);
            bool today = d == now.day && m == now.month && y == now.year;
            char ds[3] = { (char)(d >= 10 ? '0' + d / 10 : '0' + d), (char)(d >= 10 ? '0' + d % 10 : 0), 0 };
            if (today) {
                p.fillRound(r.offset(2, 2), 6, t.hardShadow);
                p.fillRound(r, 6, t.accent);
                p.strokeRound(r, 6, 2, t.ink);
            }
            p.textIn(r, ds, today ? F.bold : F.body, today ? t.onAccent : ((cell % 7) >= 5 ? t.accent : t.text), AL_CENTER | AL_VCENTER);
        }
    }
    void onMouseContent(const MouseEvent& e) override {
        if (e.type != MOUSE_DOWN || e.button != BTN_LEFT) {
            if (e.type == MOUSE_WHEEL) { m += e.wheel > 0 ? -1 : 1; norm(); invalidate(); }
            return;
        }
        if (prevR.contains(e.x, e.y)) { --m; norm(); invalidate(); }
        else if (nextR.contains(e.x, e.y)) { ++m; norm(); invalidate(); }
        else if (e.y > 140) { destroy(); launch("calendar"); }
    }
    void norm() { if (m < 1) { m = 12; --y; } if (m > 12) { m = 1; ++y; } }
};

// Уведомления и быстрые переключатели одним окном (Win+A или колокольчик).
class NotesFly : public Flyout {
public:
    NotesFly() : Flyout("Уведомления", WIN_W, WIN_H) {
        int h = imin(WIN_H, wm::workArea().h - 24);
        if (h < frame.h) frame = panelPopup(WIN_W, h, true);
        NotesFly* self = this;
        clear_ = add(new Button("Очистить", BTN_SECONDARY));
        clear_->r = Rect(frame.w - 126, listTop() - 44, 110, 34);
        clear_->onClick = [self]() { clearNotifications(); self->invalidate(); };
        // Яркость подсветкой, а где её нет (монитор, а не ноутбук) - затемнением картинки.
        bright_ = add(new Slider(10, 100, backlight::available() ? iclamp(backlight::get(), 10, 100) : 100 - iclamp(cfgInt("display.dim", 0), 0, 90)));
        bright_->r = Rect(60, slidersTop(), frame.w - 80, 32);
        bright_->onChange = [self]() {
            int v = self->bright_->value;
            if (backlight::available()) { setCfgInt("display.backlight", v); backlight::set(v); }
            else { setCfgInt("display.dim", 100 - v); applyDisplayPrefs(); }
        };
        vol_ = add(new Slider(0, volumeCap(), audio::volume()));
        vol_->r = Rect(60, slidersTop() + 40, frame.w - 80, 32);
        vol_->onChange = [self]() { audio::setMuted(false); audio::setVolume(self->vol_->value); saveVolume(); };
        setTimer(500);
    }

    void onTimer() override { Form::onTimer(); invalidate(Rect(0, 0, frame.w, slidersTop())); }

    void onMouseContent(const MouseEvent& e) override {
        int h = -1;
        for (int i = 0; i < TILES; ++i) if (tile(i).contains(e.x, e.y)) h = i;
        if (h != hover_) { hover_ = h; invalidate(); }
        if (e.type == MOUSE_WHEEL) { scroll_ = imax(0, scroll_ - e.wheel); invalidate(); return; }
        if (e.type != MOUSE_DOWN || h < 0) return;
        if (e.button == BTN_LEFT) press(h);
        else if (e.button == BTN_RIGHT) { const char* page = info(h).page; destroy(); launch(h == T_VPN ? "vpn" : "settings", h == T_VPN ? nullptr : page); }
    }

    void paintContent(Painter& p) override {
        const Theme& t = theme();
        const Fonts& F = fonts();
        for (int i = 0; i < TILES; ++i) {
            Tile q = info(i);
            Rect r = tile(i);
            p.fillRound(r.offset(2, 2), RADIUS_S, t.hardShadow);
            p.fillRound(r, RADIUS_S, q.on ? t.accent : hover_ == i ? t.hover : t.card);
            p.strokeRound(r, RADIUS_S, 2, t.ink);
            Color c = q.on ? t.onAccent : q.can ? t.text : t.textFaint;
            p.iconCentered(q.icon, 24, Rect(r.x, r.y + 8, r.w, 28), c);
            p.textIn(Rect(r.x + 4, r.y + 38, r.w - 8, 22), q.name, F.small, c, AL_CENTER | AL_VCENTER | AL_ELLIPSIS);
        }
        p.iconCentered("sun", 20, Rect(20, slidersTop(), 32, 32), t.text);
        p.iconCentered(audio::muted() ? "volume-x" : "volume-2", 20, Rect(20, slidersTop() + 40, 32, 32), t.text);
        int top = listTop();
        p.text(20, top - 38, "Уведомления", F.sub, t.text);
        p.fill(Rect(0, top, frame.w, 2), t.ink);
        if (!g_nh) {
            p.iconCentered(dndActive() ? "bell-off" : "bell", 32, Rect(0, top + 50, frame.w, 40), t.textFaint);
            p.textIn(Rect(0, top + 96, frame.w, 24), "Новых уведомлений нет", F.body, t.textDim, AL_CENTER | AL_VCENTER);
            return;
        }
        Painter::State st = p.save();
        p.clipRect(Rect(0, top + 2, frame.w, frame.h - top - 2));
        scroll_ = iclamp(scroll_, 0, g_nh - 1);
        int y = top + 14;
        for (int i = g_nh - 1 - scroll_; i >= 0 && y < frame.h; --i) y = note(p, g_hist[i], y);
        p.restore(st);
    }

private:
    static constexpr int WIN_W = 420, WIN_H = 680, TILES = 6, TILE_H = 66;
    enum { T_WIFI, T_VPN, T_NIGHT, T_DND, T_LENS, T_CONTRAST };
    struct Tile { const char* name; const char* icon; bool on; bool can; const char* page; };
    Button* clear_;
    Slider *bright_, *vol_;
    int hover_ = -1, scroll_ = 0;

    int slidersTop() const { return 16 + 2 * (TILE_H + 12) + 4; }
    int listTop() const { return slidersTop() + 80 + 54; }
    Rect tile(int i) const {
        int w = (frame.w - 32 - 2 * 12) / 3;
        return Rect(16 + (i % 3) * (w + 12), 16 + (i / 3) * (TILE_H + 12), w, TILE_H);
    }
    static Tile info(int i) {
        switch (i) {
            case T_WIFI: { bool on = net::wifi::available() && net::wifi::radioOn(); return { "Wi-Fi", on ? "wifi" : "wifi-off", on, net::wifi::available(), "network" }; }
            case T_VPN: return { "VPN", "globe-lock", vpn::enabled(), vpn::subCount() > 0, nullptr };
            case T_NIGHT: return { "Ночной свет", "moon", cfgInt("display.night", 0) != 0, true, "display" };
            case T_DND: return { "Не беспокоить", "bell-off", dndActive(), true, "access" };
            case T_LENS: return { "Лупа", "zoom-in", magnifierOn(), true, "access" };
            default: return { "Контраст", "eye", highContrast(), true, "access" };
        }
    }
    void press(int i) {
        Tile q = info(i);
        if (!q.can) {
            if (i == T_VPN) { destroy(); launch("vpn"); }
            return;
        }
        switch (i) {
            case T_WIFI: net::wifi::setRadio(!q.on); break;
            case T_VPN: vpn::setEnabled(!q.on); break;
            case T_NIGHT: setCfgInt("display.night", !q.on); applyDisplayPrefs(); break;
            // Включено часами или полным экраном: выключать надо их, а не ручной режим.
            case T_DND:
                if (q.on && !cfgInt("notify.dnd", 0)) { destroy(); launch("settings", q.page); return; }
                setCfgInt("notify.dnd", !q.on); taskbarChanged(); break;
            case T_LENS: magnifierSet(!q.on); break;
            default: setCfgInt("a11y.contrast", !q.on); applyContrast(); break;
        }
        invalidate();
    }
    int note(Painter& p, const Note& n, int y) {
        const Theme& t = theme();
        const Fonts& F = fonts();
        int th = measureWrap(frame.w - 100, n.text, F.small);
        Rect r(16, y, frame.w - 32, imax(64, th + 40));
        p.fillRound(r.offset(3, 3), RADIUS_S, t.hardShadow);
        p.fillRound(r, RADIUS_S, t.card);
        p.strokeRound(r, RADIUS_S, 2, t.ink);
        p.fillRound4(Rect(r.x, r.y, 8, r.h), RADIUS_S, 0, 0, RADIUS_S, kindColor(n.kind));
        p.icon(n.icon[0] ? n.icon : "app-welcome", 24, r.x + 18, r.y + 12);
        rtc::DateTime d = rtc::localFromEpoch(n.epoch);
        char tm[8] = { (char)('0' + d.hour / 10), (char)('0' + d.hour % 10), ':', (char)('0' + d.minute / 10), (char)('0' + d.minute % 10), 0 };
        p.textIn(Rect(r.x + 52, r.y + 8, r.w - 110, 20), n.title, F.bold, t.text, AL_LEFT | AL_VCENTER | AL_ELLIPSIS);
        p.textIn(Rect(r.right() - 60, r.y + 8, 50, 20), tm, F.caption, t.textFaint, AL_RIGHT | AL_VCENTER);
        p.textWrap(Rect(r.x + 52, r.y + 30, r.w - 64, r.h - 34), n.text, F.small, t.textDim);
        return r.bottom() + 12;
    }
};

Window* g_fly = nullptr;
int g_flyKind = -1;

template <typename T> void toggleFly(int kind) {
    if (alive(g_fly)) {
        bool same = g_flyKind == kind;
        g_fly->destroy(); g_fly = nullptr;
        if (same) return;
    }
    g_fly = new T();
    g_flyKind = kind;
    wm::add(g_fly, true);
}
}

static bool g_quietNote = false;
// Флешка и корзина звучат своим звуком, а не общим колокольчиком уведомлений.
static int g_noteSound = -1;
void notifySound(int event) { g_noteSound = event; }

void notifyQuiet(const char* title, const char* text, const char* icon) {
    g_quietNote = true;
    notify(title, text, icon);
    g_quietNote = false;
}

static bool g_urgent = false;
void notifyUrgent(const char* title, const char* text, const char* icon, int kind) {
    g_urgent = true;
    notify(title, text, icon, kind);
    g_urgent = false;
}

// Программа на весь экран: видео, игра, показ. Обычное развёрнутое окно панель не закрывает.
static bool fullScreenNow() {
    const Window* w = wm::active();
    if (!w || w->dead || w->minimized || (w->flags & (WF_DESKTOP | WF_SHELL | WF_POPUP))) return false;
    return w->frame == wm::outputArea(w->frame.x + w->frame.w / 2, w->frame.y + w->frame.h / 2);
}
bool dndActive() {
    if (newyearScreen()) return true;
    if (cfgInt("notify.dnd", 0)) return true;
    if (cfgInt("notify.dndFull", 1) && fullScreenNow()) return true;
    if (!cfgInt("notify.dndTime", 0)) return false;
    rtc::DateTime d = rtc::local();
    return dnd::quietAt(d.hour * 60 + d.minute, iclamp(cfgInt("notify.dndFrom", 22), 0, 23), iclamp(cfgInt("notify.dndTo", 8), 0, 23));
}

static const char* g_nextButton = nullptr;
static Fn<void()> g_nextAction;

void notifyAction(const char* title, const char* text, const char* icon, int kind, const char* button, Fn<void()> action) {
    g_nextButton = button;
    g_nextAction = action;
    notify(title, text, icon, kind);
    g_nextButton = nullptr;
    g_nextAction = Fn<void()>();
}

bool textModeOn();
void textModeNote(const char* title, const char* text);

void notify(const char* title, const char* text, const char* icon, int kind) {
    // В текстовом режиме окон нет: уведомление уходит строкой внизу экрана.
    if (textModeOn()) { textModeNote(title, text); return; }
    Note n;
    scopy(n.title, ui::locale::tr(title), sizeof(n.title));
    scopy(n.text, ui::locale::tr(text), sizeof(n.text));
    scopy(n.icon, icon, sizeof(n.icon));
    n.kind = kind;
    n.epoch = rtc::epoch();
    if (g_nh == HIST) { for (int i = 1; i < HIST; ++i) g_hist[i - 1] = g_hist[i]; --g_nh; }
    g_hist[g_nh++] = n;

    if (!cfgInt("notify.popup", 1) || (dndActive() && !g_urgent)) { g_noteSound = -1; taskbarChanged(); return; }
    int slot = -1;
    for (int i = 0; i < 4; ++i) if (!alive(g_toasts[i])) { slot = i; break; }
    if (slot < 0) { g_toasts[0]->destroy(); for (int i = 1; i < 4; ++i) g_toasts[i - 1] = g_toasts[i]; slot = 3; }
    Toast* t = new Toast(n, g_nextButton);
    t->action = g_nextAction;
    g_toasts[slot] = t;

    for (int i = slot; i > 0; --i) g_toasts[i] = g_toasts[i - 1];
    g_toasts[0] = t;
    wm::add(t, false);
    layoutToasts();
    if (g_noteSound >= 0) audio::play((audio::Event)g_noteSound);
    else if (kind == N_ERROR) audio::play(audio::SND_ERROR);
    else if (kind == N_WARN && !g_quietNote) audio::play(audio::SND_WARN);
    else if (!g_quietNote) audio::play(audio::SND_NOTIFY);
    g_noteSound = -1;
    taskbarChanged();
}

void volumeOsd() {
    if (!cfgInt("osd.volume", 1)) return;
    if (!alive(g_vol)) { g_vol = new VolOsd(); wm::add(g_vol, false); }
    g_vol->until = wm::nowMs() + 1400;
    Rect wa = wm::workArea();
    g_vol->moveTo(wa.x + (wa.w - g_vol->frame.w) / 2, taskbarTop() ? wa.y + 60 : wa.bottom() - 130);
    g_vol->invalidate();
    taskbarChanged();
}

int notifyCount() { return g_nh; }
void clearNotifications() { g_nh = 0; taskbarChanged(); }

void notifyInit() {}

void quickVolume() { toggleFly<VolumeFly>(0); }
void quickNetwork() { toggleFly<NetFly>(3); }
void quickCalendar() { toggleFly<CalendarFly>(1); }
void quickNotifications() { toggleFly<NotesFly>(2); }

void notifyTick() {
    layoutToasts();
    layoutPerWindowTick();
    static int last = -1;
    int cur = keyboard::layoutIndex();
    if (last >= 0 && cur != last && cfgInt("osd.layout", 1)) {
        if (alive(g_layoutOsd)) { g_layoutOsd->until = wm::nowMs() + OSD_MS; g_layoutOsd->invalidate(); }
        else { g_layoutOsd = new LayoutOsd(); wm::add(g_layoutOsd, false); }
    }
    last = cur;
}

// Alt+F4 на столе и кнопка питания в Разуме: меню целиком, с выходом и блокировкой.
void powerMenu(int, int, Window*) { logoutScreen(-1); }
}
