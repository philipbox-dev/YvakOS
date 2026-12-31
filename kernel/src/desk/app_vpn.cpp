// ЫвакОС - окно VPN: переключатель, подписки (ссылку вставить и добавить), серверы с
// задержкой и выбор сервера. Вся работа в службе vpn/vpn.hpp, окно только показывает.
#include "applist.hpp"
#include "fileutil.hpp"
#include "../ui/widgets.hpp"
#include "../vpn/vpn.hpp"
#include "../lib/string.h"

namespace yvak::desk {
namespace {
using namespace yvak::ui;

void copyz(char* d, const char* s, int cap) { int i = 0; for (; s[i] && i < cap - 1; ++i) d[i] = s[i]; d[i] = 0; }

struct Line {
    char b[200];
    int n = 0;
    Line() { b[0] = 0; }
    Line& s(const char* t) { while (t && *t && n < 199) b[n++] = *t++; b[n] = 0; return *this; }
    Line& u(u64 v) {
        char t[24]; int k = 0;
        do { t[k++] = (char)('0' + v % 10); v /= 10; } while (v);
        while (k && n < 199) b[n++] = t[--k];
        b[n] = 0;
        return *this;
    }
};

// Задержка тремя столбиками, как уровень сети в телефоне: видно и без чтения чисел.
constexpr int GOOD_MS = 150, FAIR_MS = 350;
Color delayColor(int ms) {
    const Theme& t = theme();
    return ms < 0 ? t.textFaint : ms == 0 ? t.danger : ms < GOOD_MS ? t.success : ms < FAIR_MS ? t.warning : t.danger;
}
void paintBars(Painter& p, int x, int bottom, int ms) {
    int level = ms <= 0 ? 0 : ms < GOOD_MS ? 3 : ms < FAIR_MS ? 2 : 1;
    for (int i = 0; i < 3; ++i) {
        int h = 6 + i * 5;
        p.fillRound(Rect(x + i * 7, bottom - h, 5, h), 2, i < level ? delayColor(ms) : withAlpha(theme().textFaint, 80));
    }
}

void paintSubRow(Painter& p, int i, Rect r, bool sel) {
    const Theme& t = theme();
    const Fonts& F = fonts();
    vpn::SubInfo s;
    if (!vpn::subAt(i, s)) return;
    Color main = t.text, dim = t.textDim;
    if (sel) p.fillRound(r.inset(4), RADIUS_S, t.selected);
    p.iconCentered("shield", 22, Rect(r.x + 8, r.y, 40, r.h), t.accent);
    Line count;
    count.u((u64)s.servers);
    p.textIn(Rect(r.right() - 60, r.y + 9, 46, 22), count.b, F.bodySemi, main, AL_RIGHT | AL_VCENTER);
    p.textIn(Rect(r.x + 54, r.y + 9, r.w - 120, 22), s.name, F.bodySemi, main, AL_LEFT | AL_VCENTER | AL_ELLIPSIS);
    p.textIn(Rect(r.x + 54, r.y + 32, r.w - 68, 20), s.status, F.small, dim, AL_LEFT | AL_VCENTER | AL_ELLIPSIS);
    if (s.traffic[0]) p.textIn(Rect(r.x + 54, r.y + 51, r.w - 68, 20), s.traffic, F.small, dim, AL_LEFT | AL_VCENTER | AL_ELLIPSIS);
}

void paintServerRow(Painter& p, int i, Rect r, bool sel) {
    const Theme& t = theme();
    const Fonts& F = fonts();
    char name[128], now[128];
    const char* kind = "";
    int d = -1;
    if (!vpn::serverAt(i, name, sizeof name, &kind, d)) return;
    bool manual = false;
    vpn::current(now, sizeof now, manual);
    bool active = now[0] && !strcmp(name, now);
    Color main = t.text, dim = t.textDim;
    if (sel) p.fillRound(r.inset(3), RADIUS_S, t.selected);
    if (active) p.iconCentered("check", 18, Rect(r.x + 8, r.y, 32, r.h), t.success);
    p.textIn(Rect(r.x + 44, r.y + 7, r.w - 190, 22), name, active ? F.bodySemi : F.body, main, AL_LEFT | AL_VCENTER | AL_ELLIPSIS);
    p.textIn(Rect(r.x + 44, r.y + 29, r.w - 190, 18), kind, F.small, dim, AL_LEFT | AL_VCENTER);
    Line ms;
    if (d > 0) ms.u((u64)d).s(" мс");
    else ms.s(d == 0 ? "не отвечает" : "");
    p.textIn(Rect(r.right() - 146, r.y, 100, r.h), ms.b, F.small, dim, AL_RIGHT | AL_VCENTER);
    paintBars(p, r.right() - 36, r.y + r.h / 2 + 8, d);
}

class VpnWindow : public Form {
public:
    Switch* power;
    TextField* url;
    Button *bAdd, *bRefresh, *bRemove, *bAuto, *bTest;
    ListView *subs, *servers;
    u64 seen = 0;
    static constexpr int PAD = 24, GAP = 20, HERO_H = 116, HEAD_H = 44, FIELD_H = 42, FOOT_H = 40, SUB_MAX_W = 420;

    VpnWindow() : Form("VPN", 1080, 720) {
        minW = 820; minH = 520;
        setIcon("app-settings");
        VpnWindow* self = this;
        power = add(new Switch(vpn::enabled()));
        power->onChange = [self]() { vpn::setEnabled(self->power->on); self->invalidate(); };
        url = add(new TextField("Ссылка на подписку"));
        url->onEnter = [self]() { self->addSub(); };
        bAdd = add(new Button("Добавить", BTN_PRIMARY));
        bAdd->onClick = [self]() { self->addSub(); };
        bRefresh = add(new Button("Обновить все", BTN_SECONDARY, "refresh-cw"));
        bRefresh->onClick = []() { vpn::refresh(); };
        bRemove = add(new Button("Удалить", BTN_SECONDARY, "trash-2"));
        bRemove->onClick = [self]() {
            if (self->subs->selected < 0) return;
            vpn::removeSub(self->subs->selected);
            self->subs->reset();
            self->syncButtons();
        };
        bAuto = add(new Button("Самый быстрый", BTN_SECONDARY));
        bAuto->onClick = []() { vpn::select(nullptr); };
        bTest = add(new Button("Проверить", BTN_SECONDARY, "activity"));
        bTest->onClick = []() { vpn::testDelays(); };

        subs = add(new ListView());
        subs->rowH = 78;
        copyz(subs->emptyText, "Подписок пока нет", 96);
        copyz(subs->emptyIcon, "shield", 32);
        copyz(subs->emptySub, "Вставьте ссылку в поле выше", 128);
        subs->count = []() { return vpn::subCount(); };
        subs->paintRow = [](Painter& p, int i, Rect r, bool sel, bool) { paintSubRow(p, i, r, sel); };
        subs->onSelect = [self](int) { self->syncButtons(); };

        servers = add(new ListView());
        servers->rowH = 54;
        copyz(servers->emptyText, "Серверов пока нет", 96);
        copyz(servers->emptyIcon, "globe", 32);
        copyz(servers->emptySub, "Они появятся, когда скачается подписка", 128);
        servers->count = []() { return vpn::serverCount(); };
        servers->paintRow = [](Painter& p, int i, Rect r, bool sel, bool) { paintServerRow(p, i, r, sel); };
        servers->onActivate = [](int i) {
            char name[128]; const char* kind; int d;
            if (vpn::serverAt(i, name, sizeof name, &kind, d)) vpn::select(name);
        };
        servers->onSelect = servers->onActivate;
        setTimer(500);
        syncButtons();
    }

    void addSub() {
        if (!url->length()) return;
        if (vpn::addSub(url->value(), nullptr)) url->setText("");
        invalidate();
    }

    // Кнопки, которым не с чем работать, только сбивают.
    void syncButtons() {
        bRemove->visible = subs->selected >= 0 && subs->selected < vpn::subCount();
        bRefresh->visible = vpn::subCount() > 0;
        bAuto->visible = bTest->visible = vpn::serverCount() > 0;
        layout();
        invalidate();
    }

    int subsW() const { return imin(SUB_MAX_W, (clientW() - PAD * 2 - GAP) * 2 / 5); }
    int bodyY() const { return PAD + HERO_H + GAP; }
    int serversX() const { return PAD + subsW() + GAP; }

    void layout() override {
        int W = clientW(), H = clientH(), y = bodyY(), left = subsW(), rx = serversX(), rw = W - rx - PAD;
        power->setRect(Rect(W - PAD - 24 - 64, PAD + (HERO_H - 36) / 2, 64, 36));
        url->setRect(Rect(PAD, y + HEAD_H, left - 120, FIELD_H));
        bAdd->setRect(Rect(PAD + left - 112, y + HEAD_H, 112, FIELD_H));
        int listY = y + HEAD_H + FIELD_H + 12, footY = H - PAD - FOOT_H;
        subs->setRect(Rect(PAD, listY, left, (bRefresh->visible ? footY - 12 : H - PAD) - listY));
        bRefresh->setRect(Rect(PAD, footY, 160, FOOT_H));
        bRemove->setRect(Rect(PAD + left - 120, footY, 120, FOOT_H));
        servers->setRect(Rect(rx, y + HEAD_H, rw, H - PAD - y - HEAD_H));
        bTest->setRect(Rect(W - PAD - 140, y - 2, 140, 38));
        bAuto->setRect(Rect(W - PAD - 140 - 8 - 160, y - 2, 160, 38));
    }

    void paintHero(Painter& p) {
        const Theme& t = theme();
        const Fonts& F = fonts();
        vpn::State st = vpn::state();
        bool on = st == vpn::ST_ON;
        Color c = on ? t.success : st == vpn::ST_STARTING ? t.warning : st == vpn::ST_FAILED ? t.danger : t.textFaint;
        const char* head = on ? "VPN включён" : st == vpn::ST_STARTING ? "Подключаюсь" : st == vpn::ST_FAILED ? "Не подключается" : "VPN выключен";
        Rect r(PAD, PAD, clientW() - PAD * 2, HERO_H);
        p.fillRound(r, RADIUS, t.card);
        p.strokeRound(r, RADIUS, t.borderPx, on ? c : t.divider);
        float cy = r.y + r.h / 2.f;
        p.fillCircle(r.x + 58.f, cy, 34.f, withAlpha(c, 45));
        p.iconCentered(on ? "shield-check" : "shield", 34, Rect(r.x + 24, r.y, 68, r.h), c);
        int x = r.x + 112, w = r.w - 112 - 120;
        p.textIn(Rect(x, r.y + 24, w, 34), head, F.title, t.text, AL_LEFT | AL_VCENTER | AL_ELLIPSIS);
        p.textIn(Rect(x, r.y + 62, w, 26), st == vpn::ST_OFF ? "Сеть работает напрямую" : vpn::stateText(), F.body, t.textDim, AL_LEFT | AL_VCENTER | AL_ELLIPSIS);
    }

    void paintContent(Painter& p) override {
        const Theme& t = theme();
        const Fonts& F = fonts();
        paintHero(p);
        const ListView* const lists[] = { subs, servers };
        for (const ListView* l : lists) {
            p.fillRound(l->r, RADIUS, t.card);
            p.strokeRound(l->r, RADIUS, t.borderPx, t.divider);
        }
        int y = bodyY(), rx = serversX();
        p.textIn(Rect(PAD, y, subsW(), 34), "Подписки", F.sub, t.text, AL_LEFT | AL_VCENTER);
        p.textIn(Rect(rx, y, 120, 34), "Серверы", F.sub, t.text, AL_LEFT | AL_VCENTER);
        if (!vpn::serverCount()) return;
        char now[128]; bool manual = false;
        vpn::current(now, sizeof now, manual);
        int x = rx + 110, room = bAuto->r.x - x - 12;
        if (room > 60) p.textIn(Rect(x, y + 2, room, 34), manual ? "выбран вручную" : "выбирается сам", F.small, t.textDim, AL_LEFT | AL_VCENTER | AL_ELLIPSIS);
    }

    void onTimer() override {
        Form::onTimer();
        if (power->on != vpn::enabled()) { power->on = vpn::enabled(); power->invalidate(); }
        u64 v = vpn::version();
        if (v != seen) { seen = v; syncButtons(); subs->invalidate(); servers->invalidate(); }
    }
};
}

Window* launchVpn(const char*) {
    VpnWindow* w = new VpnWindow();
    w->centerOn(nullptr);
    wm::add(w, true);
    return w;
}
}
