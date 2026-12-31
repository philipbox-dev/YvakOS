// ЫвакОС - окно Bluetooth: включить, найти, подключить, ответить на вопрос с цифрами.
// Вся работа в net/bt/service.hpp, окно только показывает и передаёт нажатия.
#include "applist.hpp"
#include "../ui/widgets.hpp"
#include "../net/bt/service.hpp"
#include "../lib/string.h"

namespace yvak::desk {
namespace {
using namespace yvak::ui;
namespace bts = net::bt::service;
using net::bt::Ask; using net::bt::Step;

void copyz(char* d, const char* s, int cap) { int i = 0; for (; s[i] && i < cap - 1; ++i) d[i] = s[i]; d[i] = 0; }
bool busy(Step s) { return s == Step::CONNECTING || s == Step::SECURING || s == Step::ASKING || s == Step::OPENING; }

class BluetoothWindow : public Form {
    static constexpr int PAD = 24, GAP = 20, HERO_H = 116, ASK_H = 172, HEAD_H = 44, FOOT_H = 40, CODE = 6;
    bts::View v;                                   // снимок службы, рисуем только из него
    u32 seen = 0;
    bool searched = false;
    Switch* power;
    Button *bSearch, *bLink, *bForget, *bYes, *bNo;
    TextField* code;
    ListView* list;

    const bts::Item* chosen() const { return list->selected >= 0 && list->selected < v.n ? &v.item[list->selected] : nullptr; }
    bool asking() const { return v.ask.kind != Ask::NONE; }
    int  topH() const { return asking() ? ASK_H : HERO_H; }

    void paintRow(Painter& p, int i, Rect r, bool sel) const {
        if (i >= v.n) return;
        const Theme& t = theme();
        const Fonts& F = fonts();
        const bts::Item& x = v.item[i];
        const bool up = x.step == Step::READY;
        const Color main = t.text, dim = t.textDim;
        if (sel) p.fillRound(r.inset(4), RADIUS_S, t.selected);
        p.iconCentered(bts::whatIcon(x.what), 24, Rect(r.x + 10, r.y, 44, r.h), up ? t.success : t.textDim);
        p.textIn(Rect(r.x + 64, r.y + 9, r.w - 230, 24), x.name[0] ? x.name : "Без имени", up ? F.bodySemi : F.body, main, AL_LEFT | AL_VCENTER | AL_ELLIPSIS);
        p.textIn(Rect(r.x + 64, r.y + 34, r.w - 230, 20), bts::whatName(x.what), F.small, dim, AL_LEFT | AL_VCENTER);
        const char* st = bts::stepName(x.step, x.known);
        p.textIn(Rect(r.right() - 160, r.y, 144, r.h), st[0] ? st : "новое", F.small, up ? t.success : t.textDim, AL_RIGHT | AL_VCENTER);
    }

    void press() {
        const bts::Item* x = chosen();
        if (!x || busy(x->step)) return;
        if (x->step == Step::READY) bts::disconnect(x->a); else bts::connect(x->a);
    }
    void reply(bool yes) {
        u32 n = 0;
        if (yes && v.ask.kind == Ask::ENTER) {
            if (code->length() != CODE) return;
            for (const char* s = code->value(); *s; ++s) { if (*s < '0' || *s > '9') return; n = n * 10 + (u32)(*s - '0'); }
        }
        code->setText("");
        bts::answer(yes, n);
    }

    // Список меняется под рукой: выбранным остаётся устройство, а не номер строки.
    void refresh() {
        const bool had = chosen() != nullptr, asked = asking();
        const net::bt::Addr was = had ? chosen()->a : net::bt::Addr();
        bts::view(v);
        int k = -1;
        for (int i = 0; had && i < v.n; ++i) if (net::bt::same(v.item[i].a, was)) k = i;
        list->selected = k;
        if (v.ready && !searched) { searched = true; if (!v.n) bts::search(true); }
        copyz(list->emptyText, !v.present ? "Адаптера нет" : !v.on ? "Bluetooth выключен" : v.searching ? "Ищу устройства" : "Устройств пока нет", 96);
        copyz(list->emptySub, !v.present ? "На ноутбуке проверьте переключатель радио и BIOS" : !v.on ? "" : "Включите на устройстве режим сопряжения", 128);
        power->on = v.present && v.on;
        power->visible = v.present && !asking();
        const bts::Item* x = chosen();
        bSearch->visible = v.ready;
        bSearch->setText(v.searching ? "Остановить" : "Искать");
        bLink->visible = x && !busy(x->step);
        if (x) bLink->setText(x->step == Step::READY ? "Отключить" : "Подключить");
        bForget->visible = x && x->known;
        bYes->visible = v.ask.kind == Ask::CONFIRM || v.ask.kind == Ask::ENTER;
        bYes->setText(v.ask.kind == Ask::ENTER ? "Готово" : "Совпадают");
        bNo->visible = asking();
        bNo->setText(v.ask.kind == Ask::CONFIRM ? "Не совпадают" : "Отмена");
        code->visible = v.ask.kind == Ask::ENTER;
        if (code->visible && !asked) setFocus(code);
        layout();
        invalidate();
    }

    void paintAsk(Painter& p, Rect r) const {
        const Theme& t = theme();
        const Fonts& F = fonts();
        const char* say = v.ask.kind == Ask::CONFIRM ? "На устройстве те же цифры?" : v.ask.kind == Ask::SHOW ? "Наберите эти цифры на устройстве и нажмите Enter" : "Введите цифры, которые показывает устройство";
        p.textIn(Rect(r.x + 24, r.y + 14, r.w - 48, 26), v.askName[0] ? v.askName : "Устройство", F.bodySemi, t.text, AL_LEFT | AL_VCENTER | AL_ELLIPSIS);
        p.textIn(Rect(r.x + 24, r.y + 40, r.w - 48, 24), say, F.body, t.textDim, AL_LEFT | AL_VCENTER | AL_ELLIPSIS);
        if (v.ask.kind == Ask::ENTER) return;
        char d[CODE + 2];
        u32 n = v.ask.digits;
        for (int i = CODE; i >= 0; --i) { if (i == CODE / 2) { d[i] = ' '; continue; } d[i] = (char)('0' + n % 10); n /= 10; }
        d[CODE + 1] = 0;
        p.textIn(Rect(r.x + 24, r.y + 74, 320, 80), d, font(56, BOLD), t.text, AL_LEFT | AL_VCENTER);
    }
    void paintHero(Painter& p, Rect r) const {
        const Theme& t = theme();
        const Fonts& F = fonts();
        int up = 0; const char* who = "";
        for (int i = 0; i < v.n; ++i) if (v.item[i].step == Step::READY) { ++up; who = v.item[i].name; }
        const bool run = v.present && v.on;
        const Color c = v.error[0] ? t.warning : up ? t.success : run && v.ready ? t.accent : t.textFaint;
        p.fillCircle(r.x + 58.f, r.y + r.h / 2.f, 34.f, withAlpha(c, 45));
        p.iconCentered("bluetooth", 34, Rect(r.x + 24, r.y, 68, r.h), c);
        const char* head = !v.present ? "Bluetooth не найден" : !v.on ? "Bluetooth выключен" : !v.ready ? "Адаптер запускается" : "Bluetooth включён";
        const char* sub = !run ? "Наушники, телефон, клавиатура, мышь" : v.error[0] ? v.error : !v.ready ? v.state : up == 1 && who[0] ? who : up ? "Устройства подключены" : "Ничего не подключено";
        const int x = r.x + 112, w = r.w - 112 - 120;
        p.textIn(Rect(x, r.y + 24, w, 34), head, F.title, t.text, AL_LEFT | AL_VCENTER | AL_ELLIPSIS);
        p.textIn(Rect(x, r.y + 62, w, 26), sub, F.body, t.textDim, AL_LEFT | AL_VCENTER | AL_ELLIPSIS);
    }

public:
    BluetoothWindow() : Form("Bluetooth", 760, 640) {
        minW = 620; minH = 460;
        setIcon("app-settings");
        BluetoothWindow* self = this;
        power = add(new Switch(false));
        power->onChange = [self]() { bts::setOn(self->power->on); self->refresh(); };
        bSearch = add(new Button("Искать", BTN_SECONDARY, "search"));
        bSearch->onClick = [self]() { bts::search(!self->v.searching); };
        bLink = add(new Button("Подключить", BTN_PRIMARY));
        bLink->onClick = [self]() { self->press(); };
        bForget = add(new Button("Забыть", BTN_SECONDARY, "trash-2"));
        bForget->onClick = [self]() { if (const bts::Item* x = self->chosen()) bts::forget(x->a); };
        code = add(new TextField("6 цифр"));
        code->onEnter = [self]() { self->reply(true); };
        bYes = add(new Button("Совпадают", BTN_PRIMARY));
        bYes->onClick = [self]() { self->reply(true); };
        bNo = add(new Button("Отмена", BTN_SECONDARY));
        bNo->onClick = [self]() { self->reply(false); };
        list = add(new ListView());
        list->rowH = 64;
        copyz(list->emptyIcon, "bluetooth", 32);
        list->count = [self]() { return self->v.n; };
        list->paintRow = [self](Painter& p, int i, Rect r, bool sel, bool) { self->paintRow(p, i, r, sel); };
        list->onSelect = [self](int) { self->refresh(); };
        list->onActivate = [self](int) { self->press(); };
        setTimer(150);
        refresh();
    }
    ~BluetoothWindow() override { if (v.searching) bts::search(false); }

    void layout() override {
        const int W = clientW(), H = clientH(), y = PAD + topH() + GAP, footY = H - PAD - FOOT_H;
        const bool foot = bLink->visible || bForget->visible;
        power->setRect(Rect(W - PAD - 24 - 64, PAD + (HERO_H - 36) / 2, 64, 36));
        const int ay = PAD + ASK_H - 24 - 44;
        bNo->setRect(Rect(W - PAD - 24 - 150, ay, 150, 44));
        bYes->setRect(Rect(W - PAD - 24 - 150 - 12 - 140, ay, 140, 44));
        code->setRect(Rect(PAD + 24, ay, 180, 44));
        bSearch->setRect(Rect(W - PAD - 150, y - 2, 150, 38));
        list->setRect(Rect(PAD, y + HEAD_H, W - PAD * 2, (foot ? footY - 12 : H - PAD) - y - HEAD_H));
        bLink->setRect(Rect(PAD, footY, 150, FOOT_H));
        bForget->setRect(Rect(W - PAD - 130, footY, 130, FOOT_H));
    }

    void paintContent(Painter& p) override {
        const Theme& t = theme();
        const Rect r(PAD, PAD, clientW() - PAD * 2, topH());
        p.fillRound(r, RADIUS, t.card);
        p.strokeRound(r, RADIUS, t.borderPx, asking() ? t.accent : t.divider);
        if (asking()) paintAsk(p, r); else paintHero(p, r);
        p.fillRound(list->r, RADIUS, t.card);
        p.strokeRound(list->r, RADIUS, t.borderPx, t.divider);
        const int y = PAD + topH() + GAP;
        p.textIn(Rect(PAD, y, 160, 34), "Устройства", fonts().sub, t.text, AL_LEFT | AL_VCENTER);
        if (v.searching) p.textIn(Rect(PAD + 170, y + 2, bSearch->r.x - PAD - 180, 34), "идёт поиск", fonts().small, t.textDim, AL_LEFT | AL_VCENTER | AL_ELLIPSIS);
    }

    void onTimer() override {
        Form::onTimer();
        const u32 now = bts::version();
        if (now != seen) { seen = now; refresh(); }
    }
};
}

Window* launchBluetooth(const char*) {
    BluetoothWindow* w = new BluetoothWindow();
    w->centerOn(nullptr);
    wm::add(w, true);
    return w;
}
}
