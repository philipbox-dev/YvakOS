// ЫвакОС - батарея на экране: строка состояния, график заряда, панель у значка
// в панели задач (как у громкости) и то же самое в разделе настроек "Батарея".
#include "../ui/locale.hpp"
#include "battery_view.hpp"
#include "applist.hpp"
#include "../acpi/acpi.hpp"

namespace yvak::desk {
namespace {
int put(char* o, int k, int cap, const char* s) { s = ui::locale::part(s); while (*s && k < cap - 1) o[k++] = *s++; o[k] = 0; return k; }
int putNum(char* o, int k, int cap, int v) {
    char d[12]; int q = 0;
    if (v < 0) v = 0;
    do { d[q++] = (char)('0' + v % 10); v /= 10; } while (v && q < 11);
    while (q && k < cap - 1) o[k++] = d[--q];
    o[k] = 0;
    return k;
}
}

void batteryStatusText(const acpi::Battery& b, char* out, int cap) {
    int k = 0;
    out[0] = 0;
    if (b.charging) k = put(out, k, cap, "Заряжается");
    else if (acpi::acPower() == 1) k = put(out, k, cap, b.percent >= 98 ? "Заряжена, от сети" : "От сети, не заряжается");
    else if (b.minutesLeft > 0) {
        k = put(out, k, cap, "Осталось ");
        if (b.minutesLeft >= 60) { k = putNum(out, k, cap, b.minutesLeft / 60); k = put(out, k, cap, " ч "); }
        k = putNum(out, k, cap, b.minutesLeft % 60);
        k = put(out, k, cap, " мин");
    } else k = put(out, k, cap, "От батареи");
}

int batteryWear(const acpi::Battery& b) {
    if (!b.designCap || !b.fullCap || b.fullCap >= b.designCap || b.fullCap == 0xFFFFFFFF) return 0;
    return 100 - (int)((u64)b.fullCap * 100 / b.designCap);
}

// Крупный процент, состояние и полоса заряда. Возвращает занятую высоту.
int paintBatteryHeader(Painter& p, Rect r, const acpi::Battery& b) {
    const Theme& t = theme();
    const Fonts& F = fonts();
    char pct[8]; int k = putNum(pct, 0, 8, b.percent < 0 ? 0 : b.percent); put(pct, k, 8, "%");
    p.text(r.x, r.y, b.percent < 0 ? "?" : pct, F.title, t.text);
    char st[64];
    batteryStatusText(b, st, sizeof st);
    p.textIn(Rect(r.x + 110, r.y + 2, r.w - 110, 30), st, F.body, b.charging ? t.success : t.textDim, AL_RIGHT | AL_VCENTER);
    Rect bar(r.x, r.y + 46, r.w, 12);
    p.fillRound(bar, 6, t.hover);
    int pc = b.percent < 0 ? 0 : b.percent;
    Color c = b.charging ? t.success : (pc <= 15 && acpi::acPower() != 1) ? t.danger : t.accent;
    if (pc > 0) p.fillRound(Rect(bar.x, bar.y, bar.w * pc / 100 < 12 ? 12 : bar.w * pc / 100, bar.h), 6, c);
    return 66;
}

// График за последние часы: линия заряда, под ней заливка; зарядка зелёным.
void paintBatteryGraph(Painter& p, Rect r) {
    const Theme& t = theme();
    const Fonts& F = fonts();
    static u8 h[acpi::HISTORY_MAX];
    int n = acpi::batteryHistory(h, acpi::HISTORY_MAX);
    p.fillRound(r, RADIUS_S, t.hover);
    Rect g(r.x + 40, r.y + 10, r.w - 52, r.h - 34);
    for (int lv = 0; lv <= 100; lv += 50) {
        int y = g.bottom() - g.h * lv / 100;
        p.fill(Rect(g.x, y, g.w, 1), withAlpha(t.textDim, 70));
        char l[8]; int k = putNum(l, 0, 8, lv); put(l, k, 8, "%");
        p.textIn(Rect(r.x + 4, y - 8, 32, 16), l, F.caption, t.textDim, AL_RIGHT | AL_VCENTER);
    }
    if (n < 2) {
        p.textIn(g, "График появится через пару минут", F.small, t.textDim, AL_CENTER | AL_VCENTER);
        return;
    }
    // Шкала времени: от первой точки до "сейчас", подпись в часах или минутах.
    int minutes = (n - 1) * acpi::HISTORY_STEP_SEC / 60;
    char left[24]; int k = put(left, 0, 24, "-");
    if (minutes >= 120) { k = putNum(left, k, 24, minutes / 60); put(left, k, 24, " ч"); }
    else { k = putNum(left, k, 24, minutes); put(left, k, 24, " мин"); }
    p.textIn(Rect(g.x, g.bottom() + 4, 80, 18), left, F.caption, t.textDim, AL_LEFT | AL_VCENTER);
    p.textIn(Rect(g.right() - 80, g.bottom() + 4, 80, 18), "сейчас", F.caption, t.textDim, AL_RIGHT | AL_VCENTER);
    float step = (float)g.w / (float)(n - 1);
    for (int i = 0; i + 1 < n; ++i) {
        int p0 = h[i] & 0x7F, p1 = h[i + 1] & 0x7F;
        bool chg = h[i + 1] & acpi::HISTORY_CHARGING;
        float x0 = g.x + i * step, x1 = g.x + (i + 1) * step;
        float y0 = g.bottom() - g.h * p0 / 100.0f, y1 = g.bottom() - g.h * p1 / 100.0f;
        Color c = chg ? t.success : t.accent;
        const float area[] = { x0, y0, x1, y1, x1, (float)g.bottom(), x0, (float)g.bottom() };
        p.polygon(area, 4, withAlpha(c, 60));
        p.line(x0, y0, x1, y1, 2, c);
    }
}

void paintBatteryDetails(Painter& p, Rect r, const acpi::Battery& b) {
    const Theme& t = theme();
    const Fonts& F = fonts();
    const char* unit = b.milliWatts ? " мВт·ч" : " мА·ч";
    struct Line { const char* k; char v[48]; } rows[5];
    int n = 0;
    auto add = [&](const char* key) -> char* { rows[n].k = key; rows[n].v[0] = 0; return rows[n++].v; };
    if (b.model[0]) put(add("Модель"), 0, 48, b.model);
    if (b.fullCap && b.fullCap != 0xFFFFFFFF) {
        char* v = add("Ёмкость");
        int k = putNum(v, 0, 48, (int)b.fullCap); k = put(v, k, 48, " из "); k = putNum(v, k, 48, (int)b.designCap); put(v, k, 48, unit);
    }
    { char* v = add("Износ"); int k = putNum(v, 0, 48, batteryWear(b)); put(v, k, 48, "%"); }
    if (b.rate && b.rate != 0xFFFFFFFF && b.milliWatts) {
        char* v = add(b.charging ? "Мощность заряда" : "Расход");
        int k = putNum(v, 0, 48, (int)(b.rate / 1000)); k = put(v, k, 48, ","); k = putNum(v, k, 48, (int)(b.rate % 1000 / 100)); put(v, k, 48, " Вт");
    }
    if (b.voltage && b.voltage != 0xFFFFFFFF) {
        char* v = add("Напряжение");
        int k = putNum(v, 0, 48, (int)(b.voltage / 1000)); k = put(v, k, 48, ","); k = putNum(v, k, 48, (int)(b.voltage % 1000 / 100)); put(v, k, 48, " В");
    }
    for (int i = 0; i < n; ++i) {
        int y = r.y + i * 26;
        p.textIn(Rect(r.x, y, r.w / 2, 24), rows[i].k, F.small, t.textDim, AL_LEFT | AL_VCENTER);
        p.textIn(Rect(r.x + r.w / 2, y, r.w / 2, 24), rows[i].v, F.small, t.text, AL_RIGHT | AL_VCENTER | AL_ELLIPSIS);
    }
}

int batteryDetailsHeight(const acpi::Battery& b) {
    int n = 1;
    if (b.model[0]) ++n;
    if (b.fullCap && b.fullCap != 0xFFFFFFFF) ++n;
    if (b.rate && b.rate != 0xFFFFFFFF && b.milliWatts) ++n;
    if (b.voltage && b.voltage != 0xFFFFFFFF) ++n;
    return n * 26;
}

namespace {
// Панель у значка батареи, как у громкости и сети: состояние, график, подробности.
class BatteryFly : public Form {
public:
    static constexpr int W = 400, H = 500;
    Button* settings;
    BatteryFly() : Form("Батарея", W, H, WF_POPUP | WF_TOPMOST | WF_TRANSIENT | WF_NOTASKBAR) {
        frame = panelPopup(W, H, true);
        frame.x -= 60;
        owner = taskbarWindow();
        radius = RADIUS_L;
        settings = add(new Button("Настройки батареи", BTN_SECONDARY, "settings"));
        settings->r = Rect(16, H - 56, W - 32, 40);
        settings->onClick = [this]() { destroy(); if (launchSettings) launchSettings("battery"); };
        setTimer(5000);
    }
    void onEscape() override { destroy(); }
    void onTimer() override { invalidate(); }
    void paintContent(Painter& p) override {
        const Theme& t = theme();
        const Fonts& F = fonts();
        acpi::Battery b;
        acpi::battery(b);
        p.text(20, 16, "Батарея", F.sub, t.text);
        p.fill(Rect(0, 52, frame.w, 2), t.ink);
        int y = 66;
        y += paintBatteryHeader(p, Rect(20, y, W - 40, 60), b) + 6;
        paintBatteryGraph(p, Rect(16, y, W - 32, 150));
        y += 160;
        paintBatteryDetails(p, Rect(20, y, W - 40, 140), b);
    }
};
Window* g_batFly = nullptr;
bool alive(Window* w) {
    if (!w) return false;
    for (int i = 0; i < wm::count(); ++i) if (wm::at(i) == w && !w->dead) return true;
    return false;
}
}

void quickBattery() {
    if (alive(g_batFly)) { g_batFly->destroy(); g_batFly = nullptr; return; }
    g_batFly = new BatteryFly();
    wm::add(g_batFly, true);
}
}
