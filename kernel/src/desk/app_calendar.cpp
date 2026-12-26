// ЫвакОС - Календарь.
#include "applist.hpp"
#include "tasksdata.hpp"
#include "../drivers/keyboard.hpp"
#include "../drivers/rtc.hpp"
#include "../ui/dialogs.hpp"
#include "../lib/string.h"

namespace yvak::desk {
namespace {
using namespace data;

void scopy(char* d, const char* s, int cap) { int i = 0; if (s) for (; s[i] && i < cap - 1; ++i) d[i] = s[i]; d[i] = 0; }

const u32 EVC[6] = { 0xE04A33, 0x3D6FE0, 0x2CA96B, 0xF2B229, 0x8E67E8, 0x22AFC4 };

void upperFirst(const char* s, char* out, int cap) {
    u32 cp; int n = utf8Decode(s, -1, cp);
    if (cp >= 0x430 && cp <= 0x44F) cp -= 32;
    int k = utf8Encode(cp, out);
    scopy(out + k, s + n, cap - k);
}

class Calendar : public Form {
public:
    int year, month;
    int selDay;
    Button *bPrev, *bNext, *bToday;
    TextField* fTitle;
    TextField* fTime;
    Dropdown* fDur;
    TextField* fPlace;
    Button* bAdd;
    int color = 0;
    Rect colorR[6];
    Rect cellR[42];
    int cellDay[42];
    int hoverCell = -1;

    u32 agendaIds[32]; Rect agendaDel[32]; int nag = 0;

    Calendar() : Form("Календарь", 1180, 720) {
        minW = 860; minH = 560;
        rtc::DateTime d = rtc::local();
        year = d.year; month = d.month;
        selDay = today();
        Calendar* self = this;
        bPrev = add(new Button("", BTN_SECONDARY, "chevron-left"));
        bNext = add(new Button("", BTN_SECONDARY, "chevron-right"));
        bToday = add(new Button("Сегодня", BTN_SECONDARY));
        bPrev->onClick = [self]() { self->shift(-1); };
        bNext->onClick = [self]() { self->shift(1); };
        bToday->onClick = [self]() { rtc::DateTime n = rtc::local(); self->year = n.year; self->month = n.month; self->selDay = today(); self->invalidate(); };
        fTitle = add(new TextField("Что за событие?"));
        fTime = add(new TextField("ЧЧ:ММ (пусто - весь день)"));
        fDur = add(new Dropdown());
        fDur->add("15 минут"); fDur->add("30 минут"); fDur->add("1 час"); fDur->add("1,5 часа"); fDur->add("2 часа"); fDur->add("3 часа");
        fDur->selected = 2;
        fPlace = add(new TextField("Где (необязательно)"));
        bAdd = add(new Button("Добавить событие", BTN_PRIMARY, "plus"));
        bAdd->onClick = [self]() { self->addEventNow(); };
        fTitle->onEnter = [self]() { self->addEventNow(); };
        setTimer(30000);
        layout();
        setFocus(fTitle);
    }

    void shift(int d) {
        month += d;
        if (month < 1) { month = 12; --year; }
        if (month > 12) { month = 1; ++year; }
        invalidate();
    }

    int panelW() const { return 380; }

    void layout() override {
        int w = clientW();
        int gx = w - panelW();
        bToday->r = Rect(gx - 24 - 110, 22, 110, 40);
        bNext->r = Rect(gx - 24 - 110 - 12 - 40, 22, 40, 40);
        bPrev->r = Rect(gx - 24 - 110 - 12 - 40 - 8 - 40, 22, 40, 40);
        int px = gx + 22, pw = panelW() - 44;
        int fy = clientH() - 290;
        fTitle->r = Rect(px, fy + 34, pw, 42);
        fTime->r = Rect(px, fy + 86, pw / 2 - 6, 42);
        fDur->r = Rect(px + pw / 2 + 6, fy + 86, pw / 2 - 6, 42);
        fPlace->r = Rect(px, fy + 138, pw, 42);
        bAdd->r = Rect(px, fy + 236, pw, 42);
        invalidate();
    }

    void addEventNow() {
        if (!fTitle->length()) { setFocus(fTitle); return; }
        int start = -1;
        const char* s = fTime->value();
        if (s[0]) {
            int h = 0, m = 0; bool sec = false;
            for (; *s; ++s) { if (*s >= '0' && *s <= '9') { if (sec) m = m * 10 + (*s - '0'); else h = h * 10 + (*s - '0'); } else sec = true; }
            if (h > 23 || m > 59) { messageBox(this, "Время", "Время в виде ЧЧ:ММ, например 09:30.", "ОК", DLG_WARN, nullptr); return; }
            start = h * 60 + m;
        }
        static const int DUR[6] = { 15, 30, 60, 90, 120, 180 };
        Event* e = addEvent(selDay, start, DUR[fDur->selected], fTitle->value());
        if (!e) { messageBox(this, "Календарь", "Слишком много событий.", "ОК", DLG_WARN, nullptr); return; }
        e->color = color;
        scopy(e->place, fPlace->value(), sizeof(e->place));
        save();
        fTitle->setText(""); fTime->setText(""); fPlace->setText("");
        invalidate();
    }

    void paintContent(Painter& p) override {
        const Theme& t = theme();
        const Fonts& F = fonts();
        int w = clientW(), h = clientH();
        int gx = w - panelW();

        char mh[48]; upperFirst(rtc::monthNameNom(month), mh, 32);
        int l = (int)strlen(mh); mh[l++] = ' ';
        int yy = year; char yb[6]; int q = 0; do { yb[q++] = (char)('0' + yy % 10); yy /= 10; } while (yy); while (q) mh[l++] = yb[--q];
        mh[l] = 0;
        p.text(28, 22, mh, F.headerBold, t.text);

        static const char* WD[] = { "Пн", "Вт", "Ср", "Чт", "Пт", "Сб", "Вс" };
        Rect grid(24, 84, gx - 48, h - 84 - 24);
        int cw = grid.w / 7, chh = (grid.h - 30) / 6;
        for (int i = 0; i < 7; ++i) p.textIn(Rect(grid.x + i * cw, grid.y, cw, 26), WD[i], F.bold, i >= 5 ? t.accent : t.textDim, AL_CENTER | AL_VCENTER);
        int first = (rtc::weekdayOf(year, month, 1) + 6) % 7;
        int d1 = dayOf(year, month, 1);
        int td = today();
        for (int c = 0; c < 42; ++c) {
            int day = d1 - first + c;
            int y2, m2, dd; dayDate(day, y2, m2, dd);
            Rect r(grid.x + (c % 7) * cw + 3, grid.y + 30 + (c / 7) * chh + 3, cw - 6, chh - 6);
            cellR[c] = r; cellDay[c] = day;
            bool inMonth = m2 == month;
            bool isSel = day == selDay, isToday = day == td;
            if (isSel) p.fillRound(r.offset(4, 4), RADIUS_S, t.hardShadow);
            p.fillRound(r, RADIUS_S, isSel ? mix(t.card, t.accent, 50) : (c == hoverCell ? t.hover : (inMonth ? t.card : t.window)));
            p.strokeRound(r, RADIUS_S, 2, inMonth || isSel ? t.ink : withAlpha(t.ink, 50));
            char ds[4] = { (char)(dd >= 10 ? '0' + dd / 10 : '0' + dd), (char)(dd >= 10 ? '0' + dd % 10 : 0), 0, 0 };
            if (isToday) {
                Rect b(r.x + 8, r.y + 8, 30, 26);
                p.fillRound(b, 6, t.accent);
                p.strokeRound(b, 6, 2, t.ink);
                p.textIn(b, ds, F.bold, t.onAccent, AL_CENTER | AL_VCENTER);
            } else p.text(r.x + 12, r.y + 10, ds, inMonth ? F.bold : F.body, inMonth ? ((c % 7) >= 5 ? t.accent : t.text) : t.textFaint);

            int ey = r.y + 40, shown = 0, total = 0;
            for (int i = 0; i < eventCount(); ++i) {
                Event* e = event(i);
                if (e->day != day) continue;
                ++total;
                if (ey + 20 > r.bottom() - 4) continue;
                Rect eb(r.x + 6, ey, r.w - 12, 20);
                p.fillRound(eb, 4, rgb(EVC[e->color % 6]));
                char lab[140]; int k = 0;
                if (e->start >= 0) { lab[k++] = (char)('0' + e->start / 600); lab[k++] = (char)('0' + e->start / 60 % 10); lab[k++] = ':'; lab[k++] = (char)('0' + e->start % 60 / 10); lab[k++] = (char)('0' + e->start % 10); lab[k++] = ' '; }
                for (const char* s = e->title; *s && k < 130; ++s) lab[k++] = *s;
                lab[k] = 0;
                p.textIn(Rect(eb.x + 6, eb.y, eb.w - 10, eb.h), lab, F.caption, rgb(0xFFFFFF), AL_LEFT | AL_VCENTER | AL_ELLIPSIS);
                ey += 23; ++shown;
            }
            int dueN = 0;
            for (int i = 0; i < taskCount(); ++i) if (task(i)->due == day && !task(i)->done) ++dueN;
            if (total > shown || dueN) {
                char more[40]; int k = 0;
                if (total > shown) { more[k++] = '+'; int v = total - shown; char tt[6]; int qq = 0; do { tt[qq++] = (char)('0' + v % 10); v /= 10; } while (v); while (qq) more[k++] = tt[--qq]; more[k++] = ' '; }
                if (dueN) { const char* s = "задач: "; for (; *s; ++s) more[k++] = *s; int v = dueN; char tt[6]; int qq = 0; do { tt[qq++] = (char)('0' + v % 10); v /= 10; } while (v); while (qq) more[k++] = tt[--qq]; }
                more[k] = 0;
                p.textIn(Rect(r.x + 8, r.bottom() - 22, r.w - 16, 20), more, F.caption, t.textDim, AL_LEFT | AL_VCENTER | AL_ELLIPSIS);
            }
        }

        p.fill(Rect(gx, 0, 2, h), t.ink);
        p.fill(Rect(gx + 2, 0, panelW() - 2, h), t.sidebar);
        int sy, sm, sd; dayDate(selDay, sy, sm, sd);
        char title[64]; int k = 0;
        const char* wd = rtc::weekdayName(rtc::weekdayOf(sy, sm, sd));
        char wu[40]; upperFirst(wd, wu, 40);
        for (const char* c = wu; *c; ++c) title[k++] = *c;
        title[k] = 0;
        p.text(gx + 22, 22, title, F.title, t.text);
        k = 0;
        if (sd >= 10) title[k++] = (char)('0' + sd / 10);
        title[k++] = (char)('0' + sd % 10); title[k++] = ' ';
        for (const char* c = rtc::monthName(sm); *c; ++c) title[k++] = *c;
        title[k] = 0;
        p.text(gx + 22, 52, title, F.body, t.textDim);

        int ay = 92;
        nag = 0;

        int idx[64]; int n = 0;
        for (int i = 0; i < eventCount() && n < 64; ++i) if (event(i)->day == selDay) idx[n++] = i;
        for (int a = 1; a < n; ++a) { int x = idx[a], b = a - 1; while (b >= 0 && event(idx[b])->start > event(x)->start) { idx[b + 1] = idx[b]; --b; } idx[b + 1] = x; }
        int limit = clientH() - 290 - 20;
        if (!n) p.textWrap(Rect(gx + 22, ay, panelW() - 44, 60), "Событий нет.", F.small, t.textDim, 20), ay += 50;
        for (int a = 0; a < n && ay + 56 < limit; ++a) {
            Event* e = event(idx[a]);
            Rect r(gx + 18, ay, panelW() - 36, 56);
            p.fillRound(r.offset(3, 3), RADIUS_S, t.hardShadow);
            p.fillRound(r, RADIUS_S, t.card);
            p.strokeRound(r, RADIUS_S, 2, t.ink);
            p.fillRound4(Rect(r.x, r.y, 10, r.h), RADIUS_S, 0, 0, RADIUS_S, rgb(EVC[e->color % 6]));
            char tm[24]; int q2 = 0;
            if (e->start < 0) scopy(tm, "весь день", 24);
            else {
                int s2 = e->start, e2 = e->start + e->dur;
                tm[q2++] = (char)('0' + s2 / 600); tm[q2++] = (char)('0' + s2 / 60 % 10); tm[q2++] = ':'; tm[q2++] = (char)('0' + s2 % 60 / 10); tm[q2++] = (char)('0' + s2 % 10);
                tm[q2++] = (char)0xE2; tm[q2++] = (char)0x80; tm[q2++] = (char)0x93;
                e2 %= 1440;
                tm[q2++] = (char)('0' + e2 / 600); tm[q2++] = (char)('0' + e2 / 60 % 10); tm[q2++] = ':'; tm[q2++] = (char)('0' + e2 % 60 / 10); tm[q2++] = (char)('0' + e2 % 10);
                tm[q2] = 0;
            }
            p.textIn(Rect(r.x + 22, r.y + 6, r.w - 70, 22), e->title, F.bold, t.text, AL_LEFT | AL_VCENTER | AL_ELLIPSIS);
            char sub[120]; scopy(sub, tm, 120);
            if (e->place[0]) { int l2 = (int)strlen(sub); scopy(sub + l2, "  ·  ", 120 - l2); l2 = (int)strlen(sub); scopy(sub + l2, e->place, 120 - l2); }
            p.textIn(Rect(r.x + 22, r.y + 28, r.w - 70, 20), sub, F.caption, t.textDim, AL_LEFT | AL_VCENTER | AL_ELLIPSIS);
            Rect del(r.right() - 40, r.y + 12, 30, 30);
            p.iconCentered("trash-2", 16, del, t.textDim);
            if (nag < 32) { agendaIds[nag] = e->id; agendaDel[nag] = del; ++nag; }
            ay += 66;
        }

        for (int i = 0; i < taskCount() && ay + 30 < limit; ++i) {
            Task* tk = task(i);
            if (tk->due != selDay || tk->done) continue;
            p.icon("circle-check", 16, gx + 24, ay + 6, t.accent);
            p.textIn(Rect(gx + 48, ay, panelW() - 70, 28), tk->title, F.body, t.text, AL_LEFT | AL_VCENTER | AL_ELLIPSIS);
            ay += 30;
        }

        int fy = clientH() - 290;
        p.fill(Rect(gx + 2, fy, panelW() - 2, 2), t.ink);
        p.text(gx + 22, fy + 10, "Новое событие", F.sub, t.text);
        for (int i = 0; i < 6; ++i) {
            Rect r(gx + 22 + i * 46, fy + 190, 34, 34);
            colorR[i] = r;
            if (i == color) p.fillRound(r.offset(3, 3), 6, t.hardShadow);
            p.fillRound(r, 6, rgb(EVC[i]));
            p.strokeRound(r, 6, 2, t.ink);
            if (i == color) p.iconCentered("check", 18, r, rgb(0xFFFFFF));
        }
    }

    int cellAt(int x, int y) { for (int c = 0; c < 42; ++c) if (cellR[c].contains(x, y)) return c; return -1; }

    void onMouseContent(const MouseEvent& e) override {
        if (e.type == MOUSE_MOVE || e.type == MOUSE_LEAVE) {
            int hc = e.type == MOUSE_LEAVE ? -1 : cellAt(e.x, e.y);
            if (hc != hoverCell) { hoverCell = hc; invalidate(); }
        } else if (e.type == MOUSE_WHEEL) shift(e.wheel > 0 ? -1 : 1);
        else if (e.type == MOUSE_DOWN && e.button == BTN_LEFT) {
            for (int i = 0; i < 6; ++i) if (colorR[i].contains(e.x, e.y)) { color = i; invalidate(); return; }
            for (int i = 0; i < nag; ++i) if (agendaDel[i].contains(e.x, e.y)) { removeEvent(agendaIds[i]); invalidate(); return; }
            int c = cellAt(e.x, e.y);
            if (c >= 0) {
                selDay = cellDay[c];
                int y2, m2, d2; dayDate(selDay, y2, m2, d2);
                if (m2 != month) { month = m2; year = y2; }
                invalidate();
                if (e.clicks == 2) setFocus(fTitle);
            }
        }
    }

    bool onKeyContent(const KeyEvent& e) override {
        if (!e.down || focusWidget() == fTitle || focusWidget() == fTime || focusWidget() == fPlace) return false;
        using namespace keyboard;
        int d = e.key == K_LEFT ? -1 : e.key == K_RIGHT ? 1 : e.key == K_UP ? -7 : e.key == K_DOWN ? 7 : 0;
        if (d) {
            selDay += d;
            int y2, m2, d2; dayDate(selDay, y2, m2, d2);
            year = y2; month = m2;
            invalidate();
            return true;
        }
        if (e.key == K_PGUP) { shift(-1); return true; }
        if (e.key == K_PGDN) { shift(1); return true; }
        return false;
    }
    void onTimer() override { Form::onTimer(); invalidate(); }
};
}

Window* launchCalendar(const char*) {
    data::load();
    Calendar* c = new Calendar();
    c->centerOn(nullptr);
    wm::add(c, true);
    return c;
}
}
