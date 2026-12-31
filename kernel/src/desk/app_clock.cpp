// ЫвакОС - Часы: время, будильники, таймер, секундомер.
#include "applist.hpp"
#include "fileutil.hpp"
#include "tasksdata.hpp"
#include "../drivers/keyboard.hpp"
#include "../drivers/rtc.hpp"
#include "../audio/audio.hpp"
#include "../ui/dialogs.hpp"
#include "../lib/string.h"

namespace yvak::desk {
namespace {
void scopy(char* d, const char* s, int cap) { int i = 0; if (s) for (; s[i] && i < cap - 1; ++i) d[i] = s[i]; d[i] = 0; }

struct Alarm { int minute; u8 days; bool on; char label[48]; int lastFiredDay; };
constexpr int MAX_AL = 16;
Alarm g_al[MAX_AL];
int g_nal = 0;
bool g_alLoaded = false;

u64 g_timerEnd = 0, g_timerLeft = 0, g_timerTotal = 0;
bool g_timerRun = false;
u64 g_swStart = 0, g_swAcc = 0;
bool g_swRun = false;
u64 g_laps[32]; int g_nlaps = 0;

void loadAlarms() {
    g_alLoaded = true;
    g_nal = 0;
    fs::Node* f = fs::find(appDataDir("часы"), "будильники.txt");
    if (f && !f->data && f->ext) fs::load(f);
    if (!f || !f->data) return;
    const char* p = f->data; const char* e = p + f->size;
    while (p < e && g_nal < MAX_AL) {
        const char* le = p; while (le < e && *le != '\n') ++le;
        Alarm& a = g_al[g_nal];
        int v[3] = { 0, 0, 0 }, k = 0;
        const char* q = p;
        while (q < le && k < 3) { if (*q == '|') { ++k; ++q; continue; } if (*q >= '0' && *q <= '9') v[k] = v[k] * 10 + (*q - '0'); ++q; }
        a.minute = v[0]; a.days = (u8)v[1]; a.on = v[2] != 0;
        int lk = 0; while (q < le && lk < 47) a.label[lk++] = *q++;
        a.label[lk] = 0;
        a.lastFiredDay = -1;
        if (le > p) ++g_nal;
        p = le + 1;
    }
}

void saveAlarms() {
    char buf[MAX_AL * 80]; int n = 0;
    auto num = [&](int v) { char t[8]; int q = 0; do { t[q++] = (char)('0' + v % 10); v /= 10; } while (v); while (q) buf[n++] = t[--q]; };
    for (int i = 0; i < g_nal; ++i) {
        num(g_al[i].minute); buf[n++] = '|'; num(g_al[i].days); buf[n++] = '|'; buf[n++] = g_al[i].on ? '1' : '0'; buf[n++] = '|';
        for (const char* c = g_al[i].label; *c; ++c) buf[n++] = (*c == '\n' || *c == '|') ? ' ' : *c;
        buf[n++] = '\n';
    }
    writeAll(appDataDir("часы"), "будильники.txt", buf, n);
}

void fmtMs(u64 ms, char* out, bool cent) {
    u64 s = ms / 1000;
    int k = 0;
    u64 h = s / 3600, m = s / 60 % 60, ss = s % 60;
    if (h) { if (h >= 10) out[k++] = (char)('0' + h / 10 % 10); out[k++] = (char)('0' + h % 10); out[k++] = ':'; }
    out[k++] = (char)('0' + m / 10); out[k++] = (char)('0' + m % 10); out[k++] = ':';
    out[k++] = (char)('0' + ss / 10); out[k++] = (char)('0' + ss % 10);
    if (cent) { u64 c = ms / 10 % 100; out[k++] = ','; out[k++] = (char)('0' + c / 10); out[k++] = (char)('0' + c % 10); }
    out[k] = 0;
}

void hm(int minute, char* out) {
    out[0] = (char)('0' + minute / 600); out[1] = (char)('0' + minute / 60 % 10); out[2] = ':';
    out[3] = (char)('0' + minute % 60 / 10); out[4] = (char)('0' + minute % 10); out[5] = 0;
}

class Clock : public Form {
public:
    Segmented* tabs;
    int tab = 0;

    TextField* aTime;
    TextField* aLabel;
    Button* aAdd;
    Switch* aSw[MAX_AL];
    Rect aDel[MAX_AL];
    Rect aDay[MAX_AL][7];

    Button *tStart, *tReset;
    Button* tPreset[6];
    TextField* tCustom;

    Button *sStart, *sLap, *sReset;

    Clock() : Form("Часы", 860, 620) {
        minW = 640; minH = 500;
        if (!g_alLoaded) loadAlarms();
        Clock* self = this;
        tabs = add(new Segmented());
        tabs->add("Часы"); tabs->add("Будильник"); tabs->add("Таймер"); tabs->add("Секундомер");
        tabs->onChange = [self](int i) { self->tab = i; self->sync(); };
        aTime = add(new TextField("07:30"));
        aLabel = add(new TextField("Подпись (необязательно)"));
        aAdd = add(new Button("Добавить", BTN_PRIMARY, "plus"));
        aAdd->onClick = [self]() { self->addAlarm(); };
        aTime->onEnter = [self]() { self->addAlarm(); };
        for (int i = 0; i < MAX_AL; ++i) {
            aSw[i] = add(new Switch(false));
            aSw[i]->tag = i;
            Switch* sw = aSw[i];
            sw->onChange = [sw]() { g_al[sw->tag].on = sw->on; saveAlarms(); };
        }
        tStart = add(new Button("Старт", BTN_PRIMARY, "play"));
        tReset = add(new Button("Сброс", BTN_SECONDARY, "rotate-ccw"));
        tStart->onClick = [self]() { self->timerToggle(); };
        tReset->onClick = [self]() { g_timerRun = false; g_timerLeft = g_timerTotal; self->sync(); };
        static const char* PL[6] = { "1 мин", "3 мин", "5 мин", "10 мин", "25 мин", "1 час" };
        static const int PV[6] = { 60, 180, 300, 600, 1500, 3600 };
        for (int i = 0; i < 6; ++i) {
            tPreset[i] = add(new Button(PL[i], BTN_SECONDARY));
            int v = PV[i];
            tPreset[i]->onClick = [self, v]() { g_timerRun = false; g_timerTotal = g_timerLeft = (u64)v * 1000; self->sync(); };
        }
        tCustom = add(new TextField("свои минуты + Enter"));
        tCustom->onEnter = [self]() {
            int v = 0; for (const char* s = self->tCustom->value(); *s; ++s) if (*s >= '0' && *s <= '9') v = v * 10 + (*s - '0');
            if (v > 0 && v < 1440) { g_timerRun = false; g_timerTotal = g_timerLeft = (u64)v * 60000; self->tCustom->setText(""); self->sync(); }
        };
        sStart = add(new Button("Старт", BTN_PRIMARY, "play"));
        sLap = add(new Button("Круг", BTN_SECONDARY, "flag"));
        sReset = add(new Button("Сброс", BTN_SECONDARY, "rotate-ccw"));
        sStart->onClick = [self]() { self->swToggle(); };
        sLap->onClick = [self]() { if (g_swRun && g_nlaps < 32) { g_laps[g_nlaps++] = self->swNow(); self->invalidate(); } };
        sReset->onClick = [self]() { g_swRun = false; g_swAcc = 0; g_nlaps = 0; self->sync(); };
        if (!g_timerTotal) g_timerTotal = g_timerLeft = 300000;
        setTimer(50);
        sync();
    }

    u64 swNow() const { return g_swAcc + (g_swRun ? wm::nowMs() - g_swStart : 0); }
    u64 timerLeftNow() const { if (!g_timerRun) return g_timerLeft; u64 n = wm::nowMs(); return g_timerEnd > n ? g_timerEnd - n : 0; }

    void timerToggle() {
        if (g_timerRun) { g_timerLeft = timerLeftNow(); g_timerRun = false; }
        else { if (!g_timerLeft) g_timerLeft = g_timerTotal; g_timerEnd = wm::nowMs() + g_timerLeft; g_timerRun = true; }
        sync();
    }
    void swToggle() {
        if (g_swRun) { g_swAcc = swNow(); g_swRun = false; }
        else { g_swStart = wm::nowMs(); g_swRun = true; }
        sync();
    }

    void addAlarm() {
        const char* s = aTime->value();
        int h = 0, m = 0; bool sec = false, any = false;
        for (; *s; ++s) { if (*s >= '0' && *s <= '9') { any = true; if (sec) m = m * 10 + (*s - '0'); else h = h * 10 + (*s - '0'); } else sec = true; }
        if (!any || h > 23 || m > 59) { messageBox(this, "Будильник", "Время в виде ЧЧ:ММ, например 07:30.", "ОК", DLG_WARN, nullptr); return; }
        if (g_nal >= MAX_AL) return;
        Alarm& a = g_al[g_nal++];
        a.minute = h * 60 + m; a.days = 0x7F; a.on = true; a.lastFiredDay = -1;
        scopy(a.label, aLabel->value(), 48);
        saveAlarms();
        aTime->setText(""); aLabel->setText("");
        sync();
    }

    void sync() {
        aTime->visible = aLabel->visible = aAdd->visible = tab == 1;
        for (int i = 0; i < MAX_AL; ++i) { aSw[i]->visible = tab == 1 && i < g_nal; if (i < g_nal) aSw[i]->on = g_al[i].on; }
        tStart->visible = tReset->visible = tCustom->visible = tab == 2;
        for (int i = 0; i < 6; ++i) tPreset[i]->visible = tab == 2;
        sStart->visible = sLap->visible = sReset->visible = tab == 3;
        tStart->setText(g_timerRun ? "Пауза" : "Старт"); scopy(tStart->icon, g_timerRun ? "pause" : "play", 32);
        sStart->setText(g_swRun ? "Пауза" : "Старт"); scopy(sStart->icon, g_swRun ? "pause" : "play", 32);
        layout();
    }

    void layout() override {
        int w = clientW(), h = clientH();
        tabs->r = Rect((w - 560) / 2, 18, 560, 42);
        aTime->r = Rect(28, 84, 120, 44);
        aLabel->r = Rect(160, 84, w - 160 - 28 - 150, 44);
        aAdd->r = Rect(w - 28 - 138, 84, 138, 44);
        for (int i = 0; i < g_nal; ++i) aSw[i]->r = Rect(w - 28 - 60, 150 + i * 76 + 20, 52, 36);
        int bx = w / 2;
        tStart->r = Rect(bx - 150, h - 80, 140, 46);
        tReset->r = Rect(bx + 10, h - 80, 140, 46);
        for (int i = 0; i < 6; ++i) tPreset[i]->r = Rect(28, 90 + i * 52, 120, 42);
        tCustom->r = Rect(28, 90 + 6 * 52 + 8, 170, 42);
        sStart->r = Rect(bx - 220, h - 80, 140, 46);
        sLap->r = Rect(bx - 70, h - 80, 140, 46);
        sReset->r = Rect(bx + 80, h - 80, 140, 46);
        invalidate();
    }

    void onTimer() override {
        Form::onTimer();
        if (tab == 0 || (tab == 2 && g_timerRun) || (tab == 3 && g_swRun)) invalidate();
        static int slow = 0;
        if (tab == 1 && ++slow % 20 == 0) invalidate();
    }

    void paintContent(Painter& p) override {
        const Theme& t = theme();
        const Fonts& F = fonts();
        int w = clientW(), h = clientH();
        if (tab == 0) {
            rtc::DateTime d = rtc::local();
            char tm[12]; hm(d.hour * 60 + d.minute, tm);
            char sec[4] = { ':', (char)('0' + d.second / 10), (char)('0' + d.second % 10), 0 };
            const Face* big = font(96, 800);
            int tw = textWidth(big, tm) + textWidth(F.header, sec);

            int avail = h - 150 - 90;
            float R = (float)imin(150, avail / 2 - 10);
            bool analog = w >= 820 && R >= 80;
            int leftW = analog ? (int)(2 * R) + 80 : 0;
            int x = analog ? 28 + leftW + (w - 28 - leftW - tw) / 2 : (w - tw) / 2;
            int y = analog ? 90 + avail / 2 - 110 : 120;
            if (analog) {
                float cx = 28 + 40 + R, cy = 90 + avail / 2.0f;
                p.fillCircle(cx + 8, cy + 8, R, t.hardShadow);
                p.fillCircle(cx, cy, R, t.card);
                p.strokeCircle(cx, cy, R - 1.5f, 3, t.ink);
                for (int i = 0; i < 60; ++i) {
                    float a = 6.2831853f * i / 60;
                    float sx = sinf_(a), sy = -cosf_(a);
                    bool hour = i % 5 == 0;
                    float r0 = R - (hour ? 22 : 12), r1 = R - 8;
                    p.line(cx + sx * r0, cy + sy * r0, cx + sx * r1, cy + sy * r1, hour ? 4.0f : 1.5f, hour ? t.ink : t.textFaint);
                }
                float hh = (float)(d.hour % 12) + d.minute / 60.0f, mm = d.minute + d.second / 60.0f;
                auto hand = [&](float frac, float len, float wdt, Color c, float tail) {
                    float a = 6.2831853f * frac, sx = sinf_(a), sy = -cosf_(a);
                    p.line(cx - sx * tail, cy - sy * tail, cx + sx * len, cy + sy * len, wdt, c);
                };
                hand(hh / 12, R * 0.52f, 9, t.ink, 14);
                hand(mm / 60, R * 0.76f, 6, t.ink, 18);
                hand(d.second / 60.0f, R * 0.84f, 2.5f, t.accent, 26);
                p.fillCircle(cx, cy, 9, t.accent);
                p.strokeCircle(cx, cy, 8, 2.5f, t.ink);
            }
            Rect card(x - 50, y - 20, tw + 100, 170);
            p.fillRound(card.offset(8, 8), RADIUS, t.hardShadow);
            p.fillRound(card, RADIUS, t.card);
            p.strokeRound(card, RADIUS, 3, t.ink);
            int ex = p.text(x, y, tm, big, t.text);
            p.text(ex + 4, y + 56, sec, F.header, t.accent);
            char dt[64]; int k = 0;
            for (const char* c = rtc::weekdayName(d.weekday); *c; ++c) dt[k++] = *c;
            dt[k++] = ','; dt[k++] = ' ';
            if (d.day >= 10) dt[k++] = (char)('0' + d.day / 10);
            dt[k++] = (char)('0' + d.day % 10); dt[k++] = ' ';
            for (const char* c = rtc::monthName(d.month); *c; ++c) dt[k++] = *c;
            dt[k++] = ' ';
            int yy = d.year; char yb[6]; int q = 0; do { yb[q++] = (char)('0' + yy % 10); yy /= 10; } while (yy); while (q) dt[k++] = yb[--q];
            dt[k] = 0;
            p.textIn(Rect(card.x - 60, card.bottom() + 22, card.w + 120, 30), dt, F.sub, t.textDim, AL_CENTER | AL_VCENTER);

            struct City { const char* name; int tz; };
            static const City C[4] = { { "Москва", 180 }, { "Лондон", 0 }, { "Нью-Йорк", -300 }, { "Токио", 540 } };
            int cw = (w - 56 - 36) / 4;
            u64 utc = rtc::epoch();
            for (int i = 0; i < 4; ++i) {
                Rect r(28 + i * (cw + 12), h - 150, cw, 110);
                p.fillRound(r.offset(4, 4), RADIUS_S, t.hardShadow);
                p.fillRound(r, RADIUS_S, t.card);
                p.strokeRound(r, RADIUS_S, 2, t.ink);
                i64 v = (i64)utc + (i64)C[i].tz * 60 + (i64)(rtc::tzOffset() == 0 ? 0 : 0);

                if (rtc::tzOffset() == 0) v -= 180 * 60;
                rtc::DateTime cd = rtc::fromEpoch(v < 0 ? 0 : (u64)v);
                char ct[8]; hm(cd.hour * 60 + cd.minute, ct);
                p.text(r.x + 18, r.y + 14, C[i].name, F.bold, t.textDim);
                p.text(r.x + 18, r.y + 42, ct, font(40, 800), t.text);
            }
        } else if (tab == 1) {
            if (!g_nal) p.textIn(Rect(0, 200, w, 40), "Будильников пока нет.", F.body, t.textDim, AL_CENTER | AL_VCENTER);
            static const char* DN[7] = { "Пн", "Вт", "Ср", "Чт", "Пт", "Сб", "Вс" };
            for (int i = 0; i < g_nal; ++i) {
                Rect r(28, 150 + i * 76, w - 56, 66);
                if (r.bottom() > h) break;
                p.fillRound(r.offset(4, 4), RADIUS_S, t.hardShadow);
                p.fillRound(r, RADIUS_S, g_al[i].on ? t.card : t.window);
                p.strokeRound(r, RADIUS_S, 2, t.ink);
                char tm[8]; hm(g_al[i].minute, tm);
                p.text(r.x + 18, r.y + 8, tm, font(40, 800), g_al[i].on ? t.text : t.textFaint);
                p.textIn(Rect(r.x + 160, r.y + 6, 260, 24), g_al[i].label[0] ? g_al[i].label : "Будильник", F.bold, t.text, AL_LEFT | AL_VCENTER | AL_ELLIPSIS);
                for (int dd = 0; dd < 7; ++dd) {
                    Rect dr(r.x + 160 + dd * 38, r.y + 34, 32, 24);
                    aDay[i][dd] = dr;
                    bool on = g_al[i].days & (1 << dd);
                    p.fillRound(dr, 5, on ? t.accent : t.window);
                    p.strokeRound(dr, 5, 1.5f, t.ink);
                    p.textIn(dr, DN[dd], F.caption, on ? t.onAccent : t.textDim, AL_CENTER | AL_VCENTER);
                }
                aDel[i] = Rect(r.right() - 140, r.y + 16, 34, 34);
                p.iconCentered("trash-2", 18, aDel[i], t.textDim);
            }
        } else if (tab == 2) {
            u64 left = timerLeftNow();
            float frac = g_timerTotal ? (float)left / (float)g_timerTotal : 0;
            float cx = w / 2.0f + 80, cy = 300, rr = 170;
            p.fillCircle(cx + 8, cy + 8, rr + 14, t.hardShadow);
            p.fillCircle(cx, cy, rr + 14, t.card);
            p.strokeCircle(cx, cy, rr + 12, 3, t.ink);
            p.strokeCircle(cx, cy, rr - 6, 14, t.dark ? rgb(0x2C3850) : rgb(0xF0E6D2));
            if (frac > 0) p.arc(cx, cy, rr - 6, 14, 0, frac * 6.2831853f, t.accent);
            char tm[16]; fmtMs(left + 999, tm, false);
            p.textIn(Rect((int)(cx - rr), (int)cy - 50, (int)(2 * rr), 70), tm, font(56, 800), t.text, AL_CENTER | AL_VCENTER);
            char tot[16]; fmtMs(g_timerTotal, tot, false);
            char lab[40] = "из "; int l = (int)strlen(lab); scopy(lab + l, tot, 40 - l);
            p.textIn(Rect((int)(cx - rr), (int)cy + 24, (int)(2 * rr), 30), lab, F.body, t.textDim, AL_CENTER | AL_VCENTER);
            p.text(28, 62, "Быстрый выбор", F.bold, t.textDim);
        } else {
            u64 now = swNow();
            char tm[20]; fmtMs(now, tm, true);
            Rect card((w - 520) / 2, 96, 520, 150);
            p.fillRound(card.offset(8, 8), RADIUS, t.hardShadow);
            p.fillRound(card, RADIUS, t.card);
            p.strokeRound(card, RADIUS, 3, t.ink);
            p.textIn(card, tm, font(96, 800), t.text, AL_CENTER | AL_VCENTER);
            int y = 280;
            for (int i = g_nlaps - 1; i >= 0 && y < h - 100; --i) {
                u64 lapT = g_laps[i] - (i ? g_laps[i - 1] : 0);
                char a[20], b[20], n[16] = "Круг ";
                fmtMs(lapT, a, true); fmtMs(g_laps[i], b, true);
                int l = (int)strlen(n); int v = i + 1; char tt[4]; int q = 0; do { tt[q++] = (char)('0' + v % 10); v /= 10; } while (v); while (q) n[l++] = tt[--q]; n[l] = 0;
                p.text(card.x + 10, y, n, F.bold, t.text);
                p.textIn(Rect(card.x + 160, y, 160, 24), a, F.body, t.text, AL_RIGHT | AL_VCENTER);
                p.textIn(Rect(card.x + 340, y, 170, 24), b, F.body, t.textDim, AL_RIGHT | AL_VCENTER);
                p.fill(Rect(card.x, y + 30, card.w, 1), t.divider);
                y += 36;
            }
        }
    }

    void onMouseContent(const MouseEvent& e) override {
        if (tab != 1 || e.type != MOUSE_DOWN || e.button != BTN_LEFT) return;
        for (int i = 0; i < g_nal; ++i) {
            if (aDel[i].contains(e.x, e.y)) {
                for (int j = i; j + 1 < g_nal; ++j) g_al[j] = g_al[j + 1];
                --g_nal; saveAlarms(); sync(); return;
            }
            for (int d = 0; d < 7; ++d) if (aDay[i][d].contains(e.x, e.y)) { g_al[i].days ^= (u8)(1 << d); saveAlarms(); invalidate(); return; }
        }
    }

    bool onKeyContent(const KeyEvent& e) override {
        if (!e.down || e.key != ' ') return false;
        if (tab == 2) { timerToggle(); return true; }
        if (tab == 3) { swToggle(); return true; }
        return false;
    }
};
}

Window* launchClock(const char* arg) {
    Clock* c = new Clock();
    if (arg && arg[0] == 't') { c->tab = 2; c->tabs->selected = 2; c->sync(); }
    c->centerOn(nullptr);
    wm::add(c, true);
    return c;
}

void clockTick() {
    static u64 last = 0;
    u64 now = wm::nowMs();
    if (g_timerRun && now >= g_timerEnd) {
        g_timerRun = false; g_timerLeft = 0;
        notifyUrgent("Таймер", "Время вышло!", "app-clock", N_WARN);
        audio::play(audio::SND_DONE);
    }
    if (now - last < 1000) return;
    last = now;
    if (!g_alLoaded) { if (now < 4000) return; loadAlarms(); }
    rtc::DateTime d = rtc::local();
    int minute = d.hour * 60 + d.minute;
    int dow = (d.weekday + 6) % 7;
    int day = data::today();
    for (int i = 0; i < g_nal; ++i) {
        Alarm& a = g_al[i];
        if (!a.on || a.minute != minute || a.lastFiredDay == day) continue;
        if (a.days && !(a.days & (1 << dow))) continue;
        a.lastFiredDay = day;
        notifyUrgent("Будильник", a.label[0] ? a.label : "Пора!", "app-clock", N_WARN);
        audio::play(audio::SND_START);
    }
}
}
