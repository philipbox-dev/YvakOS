// ЫвакОС - зима: настройки и календарь, ёлка на столе (см. winter_desk.hpp).
#include "winter_desk.hpp"
#include "applist.hpp"
#include "widgets_ext.hpp"
#include "../audio/audio.hpp"
#include "../drivers/rtc.hpp"
#include "../ui/winter.hpp"
#include "../ui/winter_sim.hpp"
#include "../ui/locale.hpp"

namespace yvak::desk {
namespace {
void sound(int what) {
    if (!cfgInt("winter.sound", 1)) return;
    audio::play(what ? audio::SND_CLICK : audio::SND_FX_BOOM);
}
// Среднее по последним 10 мс того, что сейчас играет.
float soundLevel() {
    constexpr int N = 480;
    i16 s[N];
    audio::streamScope(s, N);
    i64 sum = 0;
    for (i16 v : s) sum += v < 0 ? -v : v;
    return (float)sum / (N * 32768.0f);
}
void numText(int v, char* out) { char d[12]; int n = 0, k = 0; do { d[n++] = (char)('0' + v % 10); v /= 10; } while (v); while (n) out[k++] = d[--n]; out[k] = 0; }

int daysToNewYear(const rtc::DateTime& d) {
    rtc::DateTime ny = { d.year + 1, 1, 1, 0, 0, 0, 0 }, today = { d.year, d.month, d.day, 0, 0, 0, 0 };
    return (int)((rtc::toEpoch(ny) - rtc::toEpoch(today)) / 86400);
}
void celebrate(int year) {
    char text[12];
    numText(year, text);
    ui::winter::fireworks(75000, text);
}
}

bool winterNow() { return ui::winter::season(cfgInt("winter.mode", 0), rtc::local().month); }

void applyWinter() {
    ui::winter::Config c;
    c.on = winterNow();
    c.density = iclamp(cfgInt("winter.density", 45), 0, 100);
    c.look = iclamp(cfgInt("winter.look", 0), 0, 2);
    c.wind = iclamp(cfgInt("winter.wind", 1), 0, 3);
    c.drifts = cfgInt("winter.drifts", 1) != 0;
    c.depth = iclamp(cfgInt("winter.depth", 1), 0, 2);
    c.snowballs = cfgInt("winter.balls", 1) != 0;
    c.garland = iclamp(cfgInt("winter.garland", 1), 0, 4);
    // В режиме правки сверху стоят его кнопки, гирлянда их закрывала.
    if (desktopEditing() && (c.garland == ui::winter::GAR_TOP || c.garland == ui::winter::GAR_ALL)) c.garland = ui::winter::GAR_NONE;
    c.palette = iclamp(cfgInt("winter.palette", 0), 0, ui::winter::PAL_COUNT - 1);
    c.mode = iclamp(cfgInt("winter.led", 0), 0, ui::winter::LED_MODES - 1);
    c.speed = iclamp(cfgInt("winter.ledSpeed", 50), 0, 100);
    c.cat = cfgInt("winter.cat", 1) != 0;
    c.dance = cfgInt("winter.dance", 1) != 0;
    ui::winter::setSoundHook(sound);
    ui::winter::setLevelHook(soundLevel);
    ui::winter::configure(c);
}

void winterTick() {
    static u64 last = 0, since = 0;
    static int month = 0;
    u64 now = wm::nowMs();
    if (now - last < 500 || sessionActive()) return;
    last = now;
    if (!since) since = now;
    rtc::DateTime d = rtc::local();
    if (d.month != month) { if (month) applyWinter(); month = d.month; }
    if (d.month == 1 && d.day == 1 && d.hour == 0 && d.minute < 5 && cfgInt("winter.fire", 1) && cfgInt("winter.greeted", 0) != d.year) {
        setCfgInt("winter.greeted", d.year);
        celebrate(d.year);
        notify("С Новым годом!", "Пусть всё собирается с первого раза.", "sparkles", N_OK);
    }
    // Один раз за жизнь профиля: иначе о зиме никто не узнает.
    if (now - since > 45000 && !cfgInt("winter.told", 0) && !cfgInt("winter.mode", 0) && ui::winter::season(1, d.month)) {
        setCfgInt("winter.told", 1);
        notify("За окном зима", "Снег, сугробы на окнах и гирлянды включаются в Настройках, раздел Зима.", "snowflake", N_INFO);
    }
}

void winterAction(const char* what) {
    if (what[0] == 'c') ui::winter::callCat();
    else celebrate(rtc::local().year + (rtc::local().month > 6 ? 1 : 0));
}

// --- ёлка ---

void treeTick(void* st) {
    TreeState& s = *static_cast<TreeState*>(st);
    u64 now = wm::nowMs();
    if (s.last) s.t += (float)imin((int)(now - s.last), 200) / 1000.0f;
    s.last = now;
}
bool treeClick(Rect, int, int, void* st) {
    TreeState& s = *static_cast<TreeState*>(st);
    s.mode = (s.mode + 1) % ui::winter::LED_MODES;
    return true;
}
void treePaint(Painter& p, Rect r, void* st) {
    static const TreeState idle{};
    const TreeState& s = st ? *static_cast<const TreeState*>(st) : idle;
    using namespace ui::winter;
    float h = (float)r.h - 44, u = h / 240, cx = (float)r.x + (float)r.w / 2, top = (float)r.y + 22 * u, base = (float)r.y + h - 8 * u;
    p.fillRound(Rect((int)(cx - 60 * u), (int)(base - 5 * u), (int)(120 * u), (int)(12 * u)), 6 * u, rgba(0x0A1420, 60));
    p.fillRound(Rect((int)(cx - 8 * u), (int)(base - 26 * u), (int)(16 * u), (int)(26 * u)), 2, rgb(0x6B4630));
    // Четыре яруса хвои снизу вверх: каждый из зубцов, левая сторона светлее, на краях снег.
    constexpr int TIERS = 4, TEETH = 7;
    for (int t = 0; t < TIERS; ++t) {
        float f = (float)t / TIERS, yb = base - 22 * u - f * 165 * u, half = (78 - f * 50) * u, yt = yb - (72 - f * 14) * u;
        float xy[2 * (TEETH * 2 + 2)];
        int n = 0;
        xy[n++] = cx; xy[n++] = yt;
        for (int i = 0; i <= TEETH * 2; ++i) {
            float q = 1 - (float)i / TEETH, bow = (1 - q * q) * 9 * u;
            xy[n++] = cx + half * q; xy[n++] = yb + bow - (i % 2 ? 8 * u : 0) - (q * q) * 5 * u;
        }
        p.polygon(xy, n / 2, rgb(t % 2 ? 0x1F6B4A : 0x1A5E40));
        float lit[6] = { cx, yt, cx - half * 0.9f, yb - 6 * u, cx - half * 0.25f, yb - 2 * u };
        p.polygon(lit, 3, rgba(0x55B07F, 62));
        for (int i = 0; i <= TEETH; i += 1) {
            float q = 1 - 2 * (float)i / TEETH;
            p.fillRound(Rect((int)(cx + half * q * 0.96f - 6 * u), (int)(yb + (1 - q * q) * 9 * u - q * q * 5 * u - 7 * u), (int)(12 * u), (int)(5 * u)), 2.5f * u, rgba(0xF4F9FF, 225));
        }
    }
    int bulb = 0;
    for (int t = 0; t < 7; ++t) {
        float f = ((float)t + 0.6f) / 7, y = top + 14 * u + f * (base - top - 52 * u), half = (10 + 54 * f) * u;
        int n = 2 + t;
        for (int i = 0; i < n; ++i, ++bulb) {
            float q = n > 1 ? 2 * (float)i / (float)(n - 1) - 1 : 0, x = cx + q * half, yy = y + (1 - q * q) * 7 * u;
            float l = led(s.mode, bulb, s.t);
            u32 c = ledColor(PAL_COLOR, s.mode, bulb, s.t, theme().accent);
            for (int g = 3; g > 0; --g) p.fillCircle(x, yy, (float)g * 3.4f * u, withAlpha(rgb(c), (u32)(l * 34)));
            p.fillCircle(x, yy, 3.4f * u, rgb(c));
            p.fillCircle(x - u, yy - u, 1.4f * u, withAlpha(rgb(0xFFFFFF), (u32)(80 + l * 170)));
        }
    }
    float star[20], glow = 0.6f + 0.4f * sinf_(s.t * 1.8f);
    for (int i = 0; i < 10; ++i) { float a = (float)i * TAU / 20 * 2 - TAU / 4, q = (i % 2 ? 5.5f : 13) * u; star[2 * i] = cx + cosf_(a) * q; star[2 * i + 1] = top + sinf_(a) * q; }
    p.fillCircle(cx, top, 22 * u, rgba(0xFFD76A, (u32)(glow * 55)));
    p.polygon(star, 10, rgb(0xFFCB45));

    rtc::DateTime d = rtc::local();
    int left = daysToNewYear(d);
    char line[64], num[12]; int k = 0;
    static const char* const DAYS[] = { " день до Нового года", " дня до Нового года", " дней до Нового года" };
    if (d.month == 1 && d.day <= 8) { for (const char* c = ui::locale::tr("С Новым годом!"); *c; ++c) line[k++] = *c; }
    else {
        numText(left, num);
        for (const char* c = num; *c; ++c) line[k++] = *c;
        int form = left % 100 / 10 == 1 ? 2 : left % 10 == 1 ? 0 : left % 10 >= 2 && left % 10 <= 4 ? 1 : 2;
        for (const char* c = ui::locale::tr(DAYS[form]); *c && k < 62; ++c) line[k++] = *c;
    }
    line[k] = 0;
    Rect cap(r.x + 6, r.bottom() - 34, r.w - 12, 26);
    p.fillRound(cap, 13, rgba(0x0E1B2C, 150));
    p.textIn(cap, line, fonts().small, rgb(0xF4F8FF), AL_CENTER | AL_VCENTER | AL_ELLIPSIS);
}
}
