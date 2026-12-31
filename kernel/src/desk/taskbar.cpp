// ЫвакОС - панель задач.
#include "../drivers/layouts.hpp"
#include "../ui/bevel.hpp"
#include "../ui/skin.hpp"
#include "edition.hpp"
#include "applist.hpp"
#include "connect.hpp"
#include "../framebuffer.hpp"
#include "../net/net.hpp"
#include "../net/wifi.hpp"
#include "../vpn/vpn.hpp"
#include "../net/bt/service.hpp"
#include "../drivers/keyboard.hpp"
#include "../drivers/rtc.hpp"
#include "../audio/audio.hpp"
#include "../drivers/hda.hpp"
#include "../acpi/acpi.hpp"
#include "battery_view.hpp"
#include "../lib/string.h"
#include "start_button.hpp"

namespace yvak::desk {
namespace {
// Порядок значков трея слева направо: буквы l (раскладка), n (сеть), v (громкость),
// b (уведомления) в настройке bar.trayorder. Чего нет в строке, встаёт в конец.
constexpr u32 TRAY_BITS[4] = { TRAY_LAYOUT, TRAY_NET, TRAY_VOL, TRAY_BELL };
constexpr char TRAY_LETTERS[5] = "lnvb";

int trayOrder(u32* out) {
    const char* s = cfg("bar.trayorder", "lnvb");
    int n = 0;
    for (int i = 0; s[i] && n < 4; ++i)
        for (int k = 0; k < 4; ++k) {
            if (s[i] != TRAY_LETTERS[k]) continue;
            bool dup = false;
            for (int j = 0; j < n; ++j) dup |= out[j] == TRAY_BITS[k];
            if (!dup) out[n++] = TRAY_BITS[k];
        }
    for (int k = 0; k < 4 && n < 4; ++k) {
        bool have = false;
        for (int j = 0; j < n; ++j) have |= out[j] == TRAY_BITS[k];
        if (!have) out[n++] = TRAY_BITS[k];
    }
    return n;
}

void moveTray(u32 bit, int dir) {
    u32 o[4]; int n = trayOrder(o);
    for (int i = 0; i < n; ++i) {
        if (o[i] != bit) continue;
        int j = i + dir;
        if (j < 0 || j >= n) return;
        u32 t = o[i]; o[i] = o[j]; o[j] = t;
        break;
    }
    char s[5]; int k = 0;
    for (int i = 0; i < n; ++i) for (int b = 0; b < 4; ++b) if (o[i] == TRAY_BITS[b]) s[k++] = TRAY_LETTERS[b];
    s[k] = 0;
    setCfg("bar.trayorder", s);
    taskbarChanged();
}

constexpr int SLOT_GAP = 4;
constexpr int VOLUME_STEP = 5;
constexpr int MAX_ITEMS = 32;

struct Item {
    int app;
    char icon[32];
    char title[96];
    Window* wins[8];
    int nw;
    Rect r;
};

bool eq(const char* a, const char* b) { while (*a && *a == *b) { ++a; ++b; } return *a == *b; }
void scopy(char* d, const char* s, int cap) { int i = 0; if (s) for (; s[i] && i < cap - 1; ++i) d[i] = s[i]; d[i] = 0; }
int appIndex(const char* id) { for (int i = 0; i < appCount(); ++i) if (eq(appAt(i)->id, id)) return i; return -1; }

u64 g_extraKeys[32]; int g_nextra = 0;
u64 itemKey(int app, Window* w) { return app >= 0 ? (u64)(app + 1) : (u64)w; }

// Панель на каждый экран: ноль стоит на основном, остальные по порядку. Настройки своей
// панели лежат в bar2.*, bar3.* и дальше.
constexpr int MAX_BARS = fb::MAX_OUTPUTS;
BarLook g_look;
BarLook g_looks[MAX_BARS];
int g_pillLen[MAX_BARS] = {};       // длина пилюли по содержимому, её считает панель
Rect barFrame(int slot);

// Динамик и дуги по громкости: до трети одна, до двух третей две, выше три. Погасшие дуги
// видны бледно, без звука вместо них крестик. Какой выход играет, видно во всплывашке.
void paintSpeaker(Painter& p, Rect r, const Theme& t) {
    float x = (float)r.x + (float)r.w / 2 - 10, cy = (float)r.y + (float)r.h / 2;
    p.fillRound(Rect((int)x, (int)cy - 3, 5, 6), 1, t.text);
    float cone[8] = { x + 3, cy - 3, x + 8.5f, cy - 7.5f, x + 8.5f, cy + 7.5f, x + 3, cy + 3 };
    p.polygon(cone, 4, t.text);
    int v = audio::muted() ? 0 : audio::volume();
    if (!v) {
        p.line(x + 12.5f, cy - 3.5f, x + 19.5f, cy + 3.5f, 1.8f, t.text);
        p.line(x + 19.5f, cy - 3.5f, x + 12.5f, cy + 3.5f, 1.8f, t.text);
        return;
    }
    int lit = v <= 33 ? 1 : v <= 66 ? 2 : 3;
    for (int i = 0; i < 3; ++i) {
        float rad = 4.2f + 3.6f * (float)i, px = 0, py = 0;
        Color c = i < lit ? t.text : withAlpha(t.text, 60);
        for (int k = -4; k <= 4; ++k) {
            float a = (float)k * 0.2f, qx = x + 8 + rad * cosf_(a), qy = cy + rad * sinf_(a);
            if (k > -4) p.line(px, py, qx, qy, 1.7f, c);
            px = qx; py = qy;
        }
    }
}

class Taskbar : public Window {
public:
    Item items[MAX_ITEMS];
    int n = 0;
    int hover = -1;
    int hoverTray = -1;
    u64 netVer = 0;
    int pressItem = -1;

    bool dragging = false;
    int dragIdx = -1, dragX = 0, grabOff = 0, dragTarget = -1;
    int pressX = 0;
    int slotW = 48;
    int listStart = 0;
    int dropApp = -1;
    Rect startR, clockR, bellR, tgR, volR, layR, netR, batR, deskR, recR, eyeR, phoneR;
    Rect vpnR;
    u64 vpnVer = 0;
    Rect btR;                                  // Bluetooth: виден, пока адаптер есть и включён
    bool btOn = false;
    u32 btVer = 0;
    static constexpr u8 PHONE_BITS = connect::SCREEN_OUT | connect::SOUND_OUT | connect::SCREEN_IN | connect::SOUND_IN;
    u8 phoneSeen = 0;
    bool desksOn = false;      // показан ли номер рабочего стола
    static bool wantDesks() { return wm::workspaceCount() > 1 && cfgInt("bar.desks", 1); }
    int lastMinute = -1;

    int slot;
    const BarLook& look() const { return slot ? g_looks[slot] : g_look; }
    bool pill() const { return look().style >= BAR_PILL; }
    bool liquid() const { return look().style == BAR_LIQUID; }

    // Капля жидкого стекла: голова бежит к значку под мышью быстро, хвост догоняет
    // медленнее. Пока они рядом, это одна капля, на большом расстоянии перемычка
    // истончается и рвётся, хвост тает и догоняет голову уже отдельной каплей.
    struct Liquid {
        float head = 0, tail = 0, vh = 0, vt = 0, alpha = 0;
        bool placed = false;
        u64 last = 0;
        int rx = 0, ry = 0;
        u64 rippleT = 0;
    } liq;
    static constexpr int FAST_TICK = 16, SLOW_TICK = 1000, RIPPLE_MS = 480;
    int naturalLen = 0;     // сколько панели нужно по содержимому (для пилюли)

    explicit Taskbar(int slot_) : Window("Панель задач", wm::screenW(), taskbarHeight(), WF_POPUP | WF_SHELL | WF_NOFOCUS | WF_NOTASKBAR | WF_NOSHADOW), slot(slot_) {
        frame = barFrame(slot);
        radius = 0;
        setTimer(1000);
    }

    // Раскладка считается вдоль панели, а куда это "вдоль" смотрит, решают mk()
    // и along(): так боковая панель не потребовала второй копии всего кода.
    bool vert() const { return look().pos >= 2; }
    Rect mk(int m, int c, int ml, int cl) const { return vert() ? Rect(c, m, cl, ml) : Rect(m, c, ml, cl); }
    int along(int x, int y) const { return vert() ? y : x; }

    Color background() const override { return theme().taskbar; }

    void rebuild() {
        n = 0;
        for (int i = 0; i < pinnedCount() && n < MAX_ITEMS; ++i) {
            int a = appIndex(pinnedAt(i));
            if (a < 0) continue;
            Item& it = items[n++];
            it.app = a; it.nw = 0;
            scopy(it.icon, appAt(a)->icon, 32);
            scopy(it.title, appAt(a)->name, 96);
        }
        for (int i = 0; i < wm::count(); ++i) {
            Window* w = wm::at(i);
            if (w->dead || (w->flags & (WF_NOTASKBAR | WF_POPUP | WF_SHELL)) || !wm::onWorkspace(w)) continue;
            Item* it = nullptr;
            if (w->appId >= 0) for (int k = 0; k < n; ++k) if (items[k].app == w->appId) { it = &items[k]; break; }
            if (!it) {
                if (n >= MAX_ITEMS) continue;
                it = &items[n++];
                it->app = w->appId; it->nw = 0;
                scopy(it->icon, w->icon[0] ? w->icon : "app-program", 32);
                scopy(it->title, w->appId >= 0 ? appAt(w->appId)->name : w->title, 96);
            }
            if (it->nw < 8) it->wins[it->nw++] = w;
        }

        int firstExtra = 0; while (firstExtra < n && items[firstExtra].app >= 0 && isPinned(appAt(items[firstExtra].app)->id)) ++firstExtra;
        auto rank = [](const Item& it) { u64 k = itemKey(it.app, it.nw ? it.wins[0] : nullptr); for (int i = 0; i < g_nextra; ++i) if (g_extraKeys[i] == k) return i; return 1000; };
        for (int i = firstExtra + 1; i < n; ++i) {
            Item x = items[i]; int j = i - 1;
            while (j >= firstExtra && rank(items[j]) > rank(x)) { items[j + 1] = items[j]; --j; }
            items[j + 1] = x;
        }
        layout();
        fitPill();
        invalidate();
    }

    // Пилюля длиной ровно по содержимому: новое окно на панели её удлиняет.
    void fitPill() {
        if (!pill() || naturalLen <= 0 || naturalLen == g_pillLen[slot]) return;
        g_pillLen[slot] = naturalLen;
        setFrame(barFrame(slot));
        layout();
    }

    void layout() {
        int mainLen = vert() ? frame.h : frame.w;
        int cross = vert() ? frame.w : frame.h;
        int b = iclamp(cross - 12, 28, 52);      // кнопка приложения
        int sb = iclamp(cross - 16, 26, 48);     // значки в углу
        slotW = b + SLOT_GAP;
        int sw = startButtonWidth(sb, vert());
        startR = mk(12, (cross - sb) / 2, sw, sb);
        int first = 12 + sw + 16;
        if (theme().skin) {
            // Шар и мазок крупнее обычной кнопки: почти во всю толщину панели.
            int orb = iclamp(cross - 2, 28, 56);
            startR = mk(8, (cross - orb) / 2, orb, orb);
            first = 8 + orb + 10;
        }

        int rm = mainLen - 12;
        int cl = vert() ? (look().date ? 46 : 28) : (look().seconds ? 124 : (cross >= 56 ? 104 : 92));
        clockR = mk(rm - cl, 4, cl, cross - 8); rm -= cl + 8;
        auto tray = [&](Rect& r, u32 bit, int len, int thick) {
            r = Rect();
            if (!(look().tray & bit)) return;
            r = mk(rm - len, (cross - thick) / 2, len, thick);
            rm -= len + 6;
        };
        // Батарея у часов, только если она есть (ноутбук и поднялся ACPI).
        batR = Rect();
        acpi::Battery bat;
        if (acpi::battery(bat)) {
            int len = vert() || !cfgInt("bat.percent", 1) ? sb : 66;
            batR = mk(rm - len, (cross - sb) / 2, len, sb);
            rm -= len + 6;
        }
        vpnR = Rect();
        if (vpn::enabled()) { vpnR = mk(rm - sb, (cross - sb) / 2, sb, sb); rm -= sb + 6; }
        btR = Rect();
        if (btOn) { btR = mk(rm - sb, (cross - sb) / 2, sb, sb); rm -= sb + 6; }
        tgR = Rect();
        if (telegramInTray()) { tgR = mk(rm - sb, (cross - sb) / 2, sb, sb); rm -= sb + 6; }
        // Раскладываю справа налево, поэтому порядок идёт с конца.
        u32 order[4]; int no = trayOrder(order);
        for (int i = no - 1; i >= 0; --i) {
            switch (order[i]) {
                case TRAY_BELL: tray(bellR, TRAY_BELL, sb, sb); break;
                case TRAY_VOL: tray(volR, TRAY_VOL, sb, sb); break;
                case TRAY_NET: tray(netR, TRAY_NET, sb, sb); break;
                default:
                    if (vert()) tray(layR, TRAY_LAYOUT, 30, imin(48, cross - 8));
                    else tray(layR, TRAY_LAYOUT, 48, 30);
            }
        }

        deskR = Rect();
        desksOn = wantDesks();
        if (desksOn) { deskR = mk(rm - 34, (cross - 30) / 2, 34, 30); rm -= 34 + 6; }

        recR = Rect();
        if (recActive()) { int len = vert() ? sb : 74; recR = mk(rm - len, (cross - 30) / 2, len, 30); rm -= len + 6; }
        eyeR = Rect();
        if (connect::watching(true) || connect::watching(false)) { eyeR = mk(rm - sb, (cross - 30) / 2, sb, 30); rm -= sb + 6; }
        phoneR = Rect();
        if (connect::busy() & PHONE_BITS) { phoneR = mk(rm - sb, (cross - 30) / 2, sb, 30); rm -= sb + 6; }

        naturalLen = first + n * slotW + 16 + (mainLen - rm);
        if (look().center && !pill()) first = imax(first, (mainLen - n * slotW) / 2);
        listStart = first;
        int off = (cross - b) / 2;
        if (!dragging) { for (int i = 0; i < n; ++i) items[i].r = mk(first + i * slotW, off, b, b); return; }
        int slot = 0;
        for (int i = 0; i < n; ++i) {
            if (i == dragIdx) continue;
            if (slot == dragTarget) ++slot;
            items[i].r = mk(first + slot * slotW, off, b, b);
            ++slot;
        }
        items[dragIdx].r = mk(dragX - grabOff, off - 4, b, b);
    }

    void onResize() override { layout(); }

    // Корпус батареи с заливкой по заряду, молния при зарядке, рядом процент.
    void paintBattery(Painter& p, Rect r, bool hot) {
        const Theme& t = theme();
        acpi::Battery b;
        if (!acpi::battery(b)) return;
        if (hot) { p.fillRound(r, RADIUS_S, t.hover); p.strokeRound(r, RADIUS_S, 2, t.ink); }
        int pct = b.percent < 0 ? 0 : b.percent;
        bool plugged = b.charging || acpi::acPower() == 1;
        Color c = b.charging ? t.success : (!plugged && pct <= 15) ? t.danger : t.text;
        int bw = 24, bh = 13;
        bool centered = vert() || !cfgInt("bat.percent", 1);
        int bx = centered ? r.x + (r.w - bw - 3) / 2 : r.x + 6, by = r.y + (r.h - bh) / 2;
        Rect body(bx, by, bw, bh);
        p.strokeRound(body, 3, 1.6f, t.text);
        p.fillRound(Rect(bx + bw + 1, by + 4, 2, bh - 8), 1, t.text);
        int inner = (bw - 6) * pct / 100;
        if (inner > 0) p.fillRound(Rect(bx + 3, by + 3, inner, bh - 6), 1.5f, c);
        if (plugged) {
            float cx = bx + bw / 2.0f, cy = by + bh / 2.0f;
            const float bolt[] = { cx + 1.5f, cy - 6, cx - 3.5f, cy + 1, cx - 0.5f, cy + 1, cx - 1.5f, cy + 6,
                                   cx + 3.5f, cy - 1, cx + 0.5f, cy - 1 };
            p.polygon(bolt, 6, t.ink);
        }
        if (vert() || !cfgInt("bat.percent", 1)) return;
        char txt[8]; int k = 0;
        if (b.percent < 0) txt[k++] = '?';
        else { if (pct >= 100) txt[k++] = '1'; if (pct >= 10) txt[k++] = (char)('0' + (pct / 10) % 10); txt[k++] = (char)('0' + pct % 10); }
        txt[k++] = '%'; txt[k] = 0;
        p.textIn(Rect(bx + bw + 5, r.y, r.right() - bx - bw - 5, r.h), txt, fonts().small, t.text, AL_LEFT | AL_VCENTER);
    }


    bool isActive(const Item& it) const {
        Window* a = wm::active();
        for (int k = 0; k < it.nw; ++k) if (it.wins[k] == a) return true;
        return false;
    }

    void paintBox(Painter& p, Rect r, bool hot, bool pressed, Color fill) {
        const Theme& t = theme();
        // 95-й: активная кнопка окна вдавлена, как и положено.
        if (t.bevel) { (void)fill; (void)hot; bevel::button(p, r, mix(t.window, rgb(0xFFFFFF), 60), true, t); return; }
        if (pressed) { r = r.offset(2, 2); }
        else p.fillRound(r.offset(3, 3), RADIUS_S, t.hardShadow);
        p.fillRound(r, RADIUS_S, fill);
        p.strokeRound(r, RADIUS_S, 2, t.ink);
        (void)hot;
    }

    // Куда тянется капля: к значку под мышью, иначе к активному окну, иначе никуда.
    int liquidTarget() const {
        if (hover >= 0 && hover < n) return hover;
        for (int i = 0; i < n; ++i) if (isActive(items[i])) return i;
        return -1;
    }
    float centerAlong(const Rect& r) const { return vert() ? r.y + r.h / 2.0f : r.x + r.w / 2.0f; }

    // Шаг пружин. true - капля ещё движется, нужен быстрый таймер.
    bool stepLiquid() {
        u64 now = wm::nowMs();
        float dt = liq.last ? (float)(now - liq.last) / 1000.0f : 0.016f;
        liq.last = now;
        if (dt > 0.05f) dt = 0.05f;
        int tgt = liquidTarget();
        float goal = tgt >= 0 ? centerAlong(items[tgt].r) : liq.head;
        if (tgt >= 0 && !liq.placed) { liq.head = liq.tail = goal; liq.vh = liq.vt = 0; liq.placed = true; }
        // Голова чуть пружинит и проскакивает, хвост вязкий.
        auto spring = [dt](float& x, float& v, float to, float k, float damp) {
            for (int s = 0; s < 4; ++s) {
                float h = dt / 4;
                float a = k * (to - x) - damp * v;
                v += a * h;
                x += v * h;
            }
        };
        spring(liq.head, liq.vh, goal, 520, 30);
        spring(liq.tail, liq.vt, liq.head, 150, 22);
        float want = tgt >= 0 ? 1.0f : 0.0f;
        float da = dt * 6;
        liq.alpha = liq.alpha < want ? fminf_(want, liq.alpha + da) : fmaxf_(want, liq.alpha - da);
        if (liq.alpha <= 0) liq.placed = false;
        bool moving = fabsf_(liq.head - goal) > 0.3f || fabsf_(liq.vh) > 2 || fabsf_(liq.tail - liq.head) > 0.3f || fabsf_(liq.vt) > 2;
        bool fading = liq.alpha != want;
        bool ripple = liq.rippleT && now - liq.rippleT < RIPPLE_MS;
        return moving || fading || ripple;
    }

    void kickLiquid() {
        if (!liquid()) return;
        if (timerMs != FAST_TICK) { liq.last = 0; setTimer(FAST_TICK); }
    }

    void paintLiquid(Painter& p) {
        const Theme& t = theme();
        if (!n) return;
        // Цель сменилась без мыши (открылось окно, панель стала длиннее): капле пора плыть.
        int tgt = liquidTarget();
        if (tgt >= 0 && (fabsf_(centerAlong(items[tgt].r) - liq.head) > 0.5f || fabsf_(liq.tail - liq.head) > 0.5f || liq.alpha < 1)) kickLiquid();
        if (tgt < 0 && liq.alpha > 0) kickLiquid();
        int b = items[0].r.w < items[0].r.h ? items[0].r.w : items[0].r.h;
        float r = b / 2.0f;
        float cc = vert() ? items[0].r.x + items[0].r.w / 2.0f : items[0].r.y + items[0].r.h / 2.0f;
        auto at = [&](float along, float& x, float& y) { if (vert()) { x = cc; y = along; } else { x = along; y = cc; } };
        u32 a = (u32)iclamp((int)(liq.alpha * 255), 0, 255);
        if (a) {
            Color body = withAlpha(mix(t.accent, t.taskbar, 60), a * 150 / 255);
            Color rim = withAlpha(rgb(0xFFFFFF), a * 70 / 255);
            float d = fabsf_(liq.head - liq.tail);
            float neck = fclamp(1 - d / (b * 2.4f), 0, 1);
            float lo = fminf_(liq.head, liq.tail), hi = fmaxf_(liq.head, liq.tail);
            // Перемычка худеет, пока не порвётся: объём будто перетекает в голову.
            if (neck > 0) {
                float th = 2 * r * (0.3f + 0.7f * neck);
                Rect br = vert() ? Rect(iround(cc - th / 2), iround(lo), iround(th), iround(hi - lo))
                                 : Rect(iround(lo), iround(cc - th / 2), iround(hi - lo), iround(th));
                p.fillRound(br, th / 2, body);
            }
            float hx, hy, tx, ty;
            at(liq.head, hx, hy);
            at(liq.tail, tx, ty);
            float tr = r * (0.45f + 0.55f * neck);
            p.fillCircle(tx, ty, tr, body);
            // Голова сплющивается по ходу движения: скорость растягивает её вдоль панели.
            float stretch = fclamp(fabsf_(liq.vh) / 2500.0f, 0, 0.35f);
            float len = r * (1 + stretch), th = r * (1 - stretch * 0.6f);
            Rect hr = vert() ? Rect(iround(hx - th), iround(hy - len), iround(2 * th), iround(2 * len))
                             : Rect(iround(hx - len), iround(hy - th), iround(2 * len), iround(2 * th));
            p.fillRound(hr, fminf_(len, th), body);
            p.strokeRound(hr, fminf_(len, th), 1.5f, rim);
            // Блик сверху: стекло ловит свет.
            Rect gl = Rect(hr.x + hr.w / 5, hr.y + 3, hr.w * 3 / 5, imax(4, hr.h / 4));
            p.fillRoundGradientV(gl, gl.h / 2.0f, withAlpha(rgb(0xFFFFFF), a * 120 / 255), withAlpha(rgb(0xFFFFFF), 0));
        }
        u64 now = wm::nowMs();
        if (liq.rippleT && now - liq.rippleT < RIPPLE_MS) {
            float k = (float)(now - liq.rippleT) / RIPPLE_MS;
            float rr = 6 + k * b * 1.4f;
            u32 ra = (u32)iclamp((int)((1 - k) * 160), 0, 255);
            p.strokeCircle((float)liq.rx, (float)liq.ry, rr, 2.0f, withAlpha(rgb(0xFFFFFF), ra));
            p.strokeCircle((float)liq.rx, (float)liq.ry, rr * 0.6f, 1.5f, withAlpha(t.accent, ra));
        }
    }

    // У старых тем панель тёмная при светлых окнах: текст панели свой, и вся панель
    // рисуется в теме, где обычный текст заменён им.
    void paint(Painter& p) override {
        const Theme& base = theme();
        if (base.barText == base.text && !base.skin) { paintBar(p); return; }
        static Theme local;
        local = base;
        // На стеклянной панели подсветка тоже стеклянная, а не цвета окна.
        if (base.skin) { local.hover = rgba(base.skin == SKIN_AERO ? 0xBFEFFF : 0x47665A, base.skin == SKIN_AERO ? 60 : 30); local.ink = rgba(0xFFFFFF, 110); }
        local.text = base.barText;
        local.textDim = mix(base.barText, base.taskbar, base.skin == SKIN_ZEN ? 36 : 90);
        local.textFaint = mix(base.barText, base.taskbar, 140);
        pushThemeOverride(&local);
        paintBar(p);
        popThemeOverride();
    }

    void paintBar(Painter& p) {
        const Theme& t = theme();
        const Fonts& F = fonts();
        if (t.skin) skin::bar(p, frame.w, frame.h, (float)radius);
        else if (liquid()) {
            // Жидкое стекло: светлая кромка сверху и мягкий отсвет по верхней половине.
            p.fillRoundGradientV(Rect(0, 0, frame.w, frame.h / 2), (float)radius, withAlpha(rgb(0xFFFFFF), 46), withAlpha(rgb(0xFFFFFF), 0));
            p.strokeRound(Rect(0, 0, frame.w, frame.h), (float)radius, 1.5f, withAlpha(rgb(0xFFFFFF), 90));
        }
        else if (frame.h && radius > 0) p.strokeRound(Rect(0, 0, frame.w, frame.h), (float)radius, 2, t.ink);
        else if (t.bevel) {
            // Панель 95-го: выпуклая полоса, светлая кромка со стороны экрана.
            bevel::raised(p, Rect(0, 0, frame.w, frame.h), t);
        }
        else if (look().pos == 0) p.fill(Rect(0, 0, frame.w, t.borderPx), t.ink);
        else if (look().pos == 1) p.fill(Rect(0, frame.h - t.borderPx, frame.w, t.borderPx), t.ink);
        else if (look().pos == 2) p.fill(Rect(frame.w - t.borderPx, 0, t.borderPx, frame.h), t.ink);
        else p.fill(Rect(0, 0, t.borderPx, frame.h), t.ink);
        bool so = startOpen();
        Rect sr = startR;
        if (pill() || t.skin) { /* у пилюли без жёстких теней */ }
        else if (t.bevel) { /* у 95-го объём рисует сама кнопка */ }
        else if (so) sr = sr.offset(3, 3); else p.fillRound(startR.offset(3, 3), RADIUS_S, t.hardShadow);

        if (t.skin == SKIN_AERO) paintAeroOrb(p, sr, hoverTray == 4, so);
        else if (t.skin == SKIN_ZEN) paintZenEnso(p, sr, hoverTray == 4, so);
        else paintStartButton(p, sr, hoverTray == 4, vert());
        if (liquid()) paintLiquid(p);

        for (int ii = 0; ii <= n; ++ii) {
            int i = ii < n ? ii : dragIdx;
            if (ii < n && dragging && i == dragIdx) continue;
            if (ii == n && !dragging) break;
            if (i < 0 || i >= n) break;
            Item& it = items[i];
            if (dragging && i == dragIdx) { p.fillRound(it.r.offset(4, 4), RADIUS_S, t.hardShadow); p.fillRound(it.r, RADIUS_S, t.card); p.strokeRound(it.r, RADIUS_S, 2, t.ink); }
            if (i == dropApp) { p.fillRound(it.r, RADIUS_S, mix(t.taskbar, t.accent, 90)); p.strokeRound(it.r, RADIUS_S, 3, t.accent); }
            bool act = isActive(it);
            bool run = it.nw > 0;
            Rect r = it.r;
            if (t.skin) skin::barItem(p, r, act, run, it.nw > 1, hover == i, pressItem == i);
            else if (liquid()) { /* подсветку рисует капля */ }
            else if (pill()) {
                if (act || hover == i) p.fillRound(r, r.w / 2.0f, act ? mix(t.taskbar, t.accent, 90) : t.hover);
            }
            else if (act) paintBox(p, r, hover == i, pressItem == i, mix(t.taskbar, t.accent, 80));
            else if (hover == i) { p.fillRound(r, RADIUS_S, t.hover); p.strokeRound(r, RADIUS_S, 2, t.ink); }
            Rect ir = (act && pressItem == i && !pill()) ? r.offset(2, 2) : r;
            int isz = imin(28, r.w - 8);
            p.icon(it.icon, isz, ir.x + (r.w - isz) / 2, ir.y + (r.h - isz) / 2);
            if (run && !t.skin) {
                int w = it.nw > 1 ? 18 : 10;
                Rect dot = vert() ? Rect(look().pos == 2 ? r.right() + 1 : r.x - 5, r.y + (r.h - w) / 2, 4, w)
                                  : Rect(r.x + (r.w - w) / 2, look().pos == 1 ? r.y - 5 : r.bottom() + 1, w, 4);
                p.fillRound(dot, 2, act ? t.accent : t.ink);
            }
        }

        if (!layR.empty()) {
            if (hoverTray == 3) { p.fillRound(layR, RADIUS_S, t.hover); }
            p.strokeRound(layR, RADIUS_S, 2, t.ink);
            p.textIn(layR, keyboard::layout().code, F.bold, t.text, AL_CENTER | AL_VCENTER);
        }

        if (!eyeR.empty()) {
            // Телефон смотрит камеру или слушает микрофон. Убрать значок нельзя, щелчок открывает Connect.
            p.fillRound(eyeR, RADIUS_S, hoverTray == 10 ? mix(t.danger, t.ink, 40) : t.danger);
            p.strokeRound(eyeR, RADIUS_S, 2, t.ink);
            p.iconCentered(connect::watching(true) ? "video" : "mic-vocal", 18, eyeR, rgb(0xFFFFFF));
        }

        if (!phoneR.empty()) {
            // Экран или звук идёт между телефоном и компьютером, что именно - в окне Connect.
            const u8 b = connect::busy();
            p.fillRound(phoneR, RADIUS_S, hoverTray == 13 ? mix(t.accent, t.ink, 40) : t.accent);
            p.strokeRound(phoneR, RADIUS_S, 2, t.ink);
            p.iconCentered(connect::busyIcon(b & connect::SCREEN_OUT ? connect::SCREEN_OUT : b & connect::SCREEN_IN ? connect::SCREEN_IN : connect::SOUND_OUT), 18, phoneR, t.onAccent);
        }

        if (!recR.empty()) {
            // Идёт запись экрана: сколько уже, щелчок останавливает.
            p.fillRound(recR, RADIUS_S, hoverTray == 9 ? mix(t.danger, t.ink, 40) : t.danger);
            p.strokeRound(recR, RADIUS_S, 2, t.ink);
            int s = recSeconds();
            char tm[12]; int k = 0;
            int m = imin(s / 60, 999);
            if (m >= 100) tm[k++] = (char)('0' + m / 100);
            if (m >= 10) tm[k++] = (char)('0' + m / 10 % 10);
            tm[k++] = (char)('0' + m % 10); tm[k++] = ':';
            tm[k++] = (char)('0' + s % 60 / 10); tm[k++] = (char)('0' + s % 10); tm[k] = 0;
            Color ink = rgb(0xFFFFFF);
            if (vert()) p.fillRound(Rect(recR.x + recR.w / 2 - 6, recR.y + 9, 12, 12), 2, ink);
            else {
                p.fillRound(Rect(recR.x + 10, recR.y + 10, 10, 10), 2, ink);
                p.textIn(Rect(recR.x + 24, recR.y, recR.w - 28, recR.h), tm, F.bold, ink, AL_CENTER | AL_VCENTER);
            }
        }

        if (!deskR.empty()) {
            // Номер стола, под ним по точке на стол: видно, сколько их и где мы.
            if (hoverTray == 8) { p.fillRound(deskR, RADIUS_S, t.hover); p.strokeRound(deskR, RADIUS_S, 2, t.ink); }
            char num[2] = { (char)('1' + wm::workspace()), 0 };
            p.textIn(Rect(deskR.x, deskR.y, deskR.w, deskR.h - 8), num, F.bold, t.text, AL_CENTER | AL_VCENTER);
            int nd = wm::workspaceCount(), step = nd > 6 ? 3 : 5, dot = step - 2, x = deskR.x + (deskR.w - nd * step + 2) / 2;
            for (int i = 0; i < nd; ++i) p.fill(Rect(x + i * step, deskR.bottom() - 8, dot, 3), i == wm::workspace() ? t.accent : t.textFaint);
        }

        if (!netR.empty()) {
            bool dim = false;
            const char* nic = netIcon(dim);
            if (hoverTray == 5) { p.fillRound(netR, RADIUS_S, t.hover); p.strokeRound(netR, RADIUS_S, 2, t.ink); }
            p.iconCentered(nic, 20, netR, dim ? t.textDim : t.text);
        }

        if (!vpnR.empty()) {
            const vpn::State st = vpn::state();
            if (hoverTray == 11) { p.fillRound(vpnR, RADIUS_S, t.hover); p.strokeRound(vpnR, RADIUS_S, 2, t.ink); }
            p.iconCentered(st == vpn::ST_FAILED ? "shield-alert" : "globe-lock", 20, vpnR, st == vpn::ST_ON ? t.success : st == vpn::ST_FAILED ? t.danger : t.textDim);
        }

        if (!btR.empty()) {
            if (hoverTray == 12) { p.fillRound(btR, RADIUS_S, t.hover); p.strokeRound(btR, RADIUS_S, 2, t.ink); }
            p.iconCentered("bluetooth", 20, btR, net::bt::service::connected() ? t.accent : t.textDim);
        }

        if (hoverTray == 2) { p.fillRound(volR, RADIUS_S, t.hover); p.strokeRound(volR, RADIUS_S, 2, t.ink); }
        if (!volR.empty()) paintSpeaker(p, volR, t);

        if (!batR.empty()) paintBattery(p, batR, hoverTray == 7);

        if (!tgR.empty()) {
            if (hoverTray == 6) { p.fillRound(tgR, RADIUS_S, t.hover); p.strokeRound(tgR, RADIUS_S, 2, t.ink); }
            p.icon("app-telegram", 22, tgR.x + (tgR.w - 22) / 2, tgR.y + (tgR.h - 22) / 2);
            int unread = telegramUnread();
            if (unread > 0) {
                char num[8];
                { int v = imin(unread, 99), k = 0; if (v >= 10) num[k++] = (char)(0x30 + v / 10); num[k++] = (char)(0x30 + v % 10); num[k] = 0; }
                int w = imax(16, textWidth(F.small, num) + 8);
                Rect dot(tgR.right() - w + 4, tgR.y - 2, w, 16);
                p.fillRound(dot, 8, t.danger);
                p.textIn(dot, num, F.small, rgb(0xFFFFFF), AL_CENTER | AL_VCENTER);
            }
        }

        if (hoverTray == 1) { p.fillRound(bellR, RADIUS_S, t.hover); p.strokeRound(bellR, RADIUS_S, 2, t.ink); }
        if (!bellR.empty()) p.iconCentered(dndActive() ? "bell-off" : "bell", 20, bellR, t.text);
        int nc = bellR.empty() ? 0 : notifyCount();
        if (nc > 0) {
            char b[4]; b[0] = (char)('0' + (nc > 9 ? 9 : nc)); b[1] = nc > 9 ? '+' : 0; b[2] = 0;
            Rect br(bellR.right() - 16, bellR.y + 2, 16, 16);
            p.fillCircle(br.x + 8.0f, br.y + 8.0f, 8, t.accent);
            p.strokeCircle(br.x + 8.0f, br.y + 8.0f, 8, 1.5f, t.ink);
            p.textIn(br, b, font(11, BOLD), t.onAccent, AL_CENTER | AL_VCENTER);
        }

        rtc::DateTime d = rtc::local();
        char tm[12]; int tk = 0;
        auto two = [&](int v) { tm[tk++] = (char)('0' + v / 10); tm[tk++] = (char)('0' + v % 10); };
        two(d.hour); tm[tk++] = ':'; two(d.minute);
        if (look().seconds && !vert()) { tm[tk++] = ':'; two(d.second); }
        tm[tk] = 0;
        char dt[32]; int k = 0;
        if (d.day >= 10) dt[k++] = (char)('0' + d.day / 10);
        dt[k++] = (char)('0' + d.day % 10);
        dt[k++] = vert() ? '.' : ' ';
        if (vert()) { dt[k++] = (char)('0' + d.month / 10); dt[k++] = (char)('0' + d.month % 10); }
        else { const char* mn = rtc::monthName(d.month); for (int i = 0; mn[i] && k < 20; ++i) dt[k++] = mn[i]; }
        dt[k] = 0;
        if (hoverTray == 0) { p.fillRound(clockR, RADIUS_S, t.hover); p.strokeRound(clockR, RADIUS_S, 2, t.ink); }
        int al = vert() ? AL_CENTER : AL_RIGHT;
        int rw = vert() ? clockR.w : clockR.w - 10;
        if (look().date) {
            p.textIn(Rect(clockR.x, clockR.y + 2, rw, clockR.h / 2), tm, F.bold, t.text, al | AL_VCENTER);
            p.textIn(Rect(clockR.x, clockR.y + clockR.h / 2, rw, clockR.h / 2 - 2), dt, F.caption, t.textDim, al | AL_VCENTER);
        } else p.textIn(Rect(clockR.x, clockR.y, rw, clockR.h), tm, F.bold, t.text, al | AL_VCENTER);
        lastMinute = d.minute;
    }

    int itemAt(int x, int y) const {
        for (int i = 0; i < n; ++i) if (items[i].r.inset(-2).contains(x, y)) return i;
        return -1;
    }
    int trayAt(int x, int y) const {
        if (clockR.contains(x, y)) return 0;
        if (bellR.contains(x, y)) return 1;
        if (volR.contains(x, y)) return 2;
        if (layR.contains(x, y)) return 3;
        if (netR.contains(x, y)) return 5;
        if (tgR.contains(x, y)) return 6;
        if (batR.contains(x, y)) return 7;
        if (deskR.contains(x, y)) return 8;
        if (recR.contains(x, y)) return 9;
        if (eyeR.contains(x, y)) return 10;
        if (phoneR.contains(x, y)) return 13;
        if (vpnR.contains(x, y)) return 11;
        if (btR.contains(x, y)) return 12;
        if (startR.inset(-4).contains(x, y)) return 4;
        return -1;
    }

    void activate(Item& it) {
        if (it.nw == 0) {
            if (it.app >= 0) launch(appAt(it.app)->id);
            return;
        }
        if (it.nw == 1) {
            Window* w = it.wins[0];
            if (w == wm::active() && !w->minimized) wm::minimize(w);
            else { wm::restore(w); wm::focus(w); }
            return;
        }

        int cur = -1;
        for (int k = 0; k < it.nw; ++k) if (it.wins[k] == wm::active()) cur = k;
        Window* w = it.wins[(cur + 1) % it.nw];
        wm::restore(w); wm::focus(w);
    }

    void context(int i, int sx, int sy) {
        Item& it = items[i];
        MenuItem mi[12];
        int k = 0;
        for (int w = 0; w < it.nw && k < 8; ++w) mi[k++] = { it.wins[w]->title, it.wins[w]->icon, nullptr, 100 + w, false, it.wins[w] == wm::active() };
        if (k) mi[k++] = { nullptr, nullptr, nullptr, 0, false, false };
        if (it.app >= 0) {
            mi[k++] = { appAt(it.app)->single && it.nw ? "Показать" : "Новое окно", "plus", nullptr, 1, false, false };
            bool pin = isPinned(appAt(it.app)->id);
            mi[k++] = { pin ? "Открепить от панели" : "Закрепить на панели", pin ? "x" : "star", nullptr, 2, false, false };
        }
        if (it.nw) mi[k++] = { it.nw > 1 ? "Закрыть все окна" : "Закрыть окно", "x", nullptr, 3, false, false };
        Taskbar* self = this;
        int idx = i;
        showMenu(this, sx, look().pos == 0 ? sy - (k * 34 + 20) : sy, mi, k, [self, idx](int id) {
            if (idx >= self->n) return;
            Item& it2 = self->items[idx];
            if (id >= 100 && id - 100 < it2.nw) { Window* w = it2.wins[id - 100]; wm::restore(w); wm::focus(w); }
            else if (id == 1 && it2.app >= 0) launch(appAt(it2.app)->id);
            else if (id == 2 && it2.app >= 0) setPinned(appAt(it2.app)->id, !isPinned(appAt(it2.app)->id));
            else if (id == 3) for (int w = 0; w < it2.nw; ++w) it2.wins[w]->close();
        }, 220);
    }

    void onMouse(const MouseEvent& e) override {
        int h = itemAt(e.x, e.y), tr = trayAt(e.x, e.y);
        if (e.type == MOUSE_LEAVE) { h = -1; tr = -1; }
        if (h != hover || tr != hoverTray) { hover = h; hoverTray = tr; invalidate(); kickLiquid(); }
        if (e.type == MOUSE_WHEEL && tr == 8) {
            wm::setWorkspace(iclamp(wm::workspace() + (e.wheel < 0 ? 1 : -1), 0, wm::workspaceCount() - 1));
            invalidate();
            return;
        }
        if (e.type == MOUSE_WHEEL && tr == 2) {
            changeVolume(e.wheel > 0 ? VOLUME_STEP : -VOLUME_STEP);
            invalidate();
            return;
        }
        if (e.type == MOUSE_MOVE && pressItem >= 0 && (e.buttons & BTN_LEFT)) {
            int m = along(e.x, e.y);
            if (!dragging && (m - pressX > 6 || pressX - m > 6)) {
                dragging = true; dragIdx = pressItem; grabOff = pressX - along(items[pressItem].r.x, items[pressItem].r.y); dragTarget = pressItem;
            }
            if (dragging) {
                dragX = m;
                dragTarget = iclamp((m - grabOff - listStart + slotW / 2) / slotW, 0, n - 1);
                layout(); invalidate();
            }
            return;
        }
        if (e.type == MOUSE_UP && e.button == BTN_LEFT && dragging) {
            dropReorder();
            pressItem = -1;
            return;
        }
        if (e.type == MOUSE_DOWN && e.button == BTN_LEFT) {
            if (liquid()) { liq.rx = e.x; liq.ry = e.y; liq.rippleT = wm::nowMs(); kickLiquid(); }
            pressItem = h;
            pressX = along(e.x, e.y);
            if (tr == 4) startMenuToggle();
            else if (tr == 6) telegramTrayClick();
            else if (tr == 7) quickBattery();
            else if (tr == 8) overviewToggle();
            else if (tr == 9) recStop();
            else if (tr == 10 || tr == 13) launch("connect");
            else if (tr == 11) launch("vpn");
            else if (tr == 12) quickBluetooth();
            else if (tr == 3) keyboard::toggleLayout();
            else if (tr == 2) quickVolume();
            else if (tr == 5) quickNetwork();
            else if (tr == 1) quickNotifications();
            else if (tr == 0) quickCalendar();
            invalidate();
        } else if (e.type == MOUSE_UP && e.button == BTN_LEFT) {
            if (pressItem >= 0 && pressItem == h) { audio::play(audio::SND_CLICK); activate(items[h]); }
            pressItem = -1;
            invalidate();
        } else if (e.type == MOUSE_DOWN && e.button == BTN_RIGHT) {
            Point sp = toScreen(e.x, e.y);
            if (tr == 6) {
                static const MenuItem tm[] = {
                    { "Открыть Ывакграм", "app-telegram", nullptr, 1, false, false },
                    { nullptr, nullptr, nullptr, 0, false, false },
                    { "Закрыть", "x", nullptr, 2, false, false },
                };
                showMenu(this, sp.x, look().pos == 0 ? sp.y - 110 : sp.y, tm, 3, [](int id) {
                    if (id == 1) launch("telegram");
                    else if (id == 2) telegramQuit();
                });
            } else if (tr == 11) {
                static const MenuItem vm[] = {
                    { "Открыть VPN", "globe-lock", nullptr, 1, false, false },
                    { "Выключить VPN", "x", nullptr, 2, false, false },
                };
                showMenu(this, sp.x, look().pos == 0 ? sp.y - 80 : sp.y, vm, 2, [](int id) {
                    if (id == 1) launch("vpn");
                    else if (id == 2) vpn::setEnabled(false);
                });
            } else if (tr == 8) {
                static const MenuItem dm[] = {
                    { "Обзор рабочих столов", "layout-grid", "Win+W", 1, false, false },
                    { "Скрыть значок", "eye-off", nullptr, 2, false, false },
                };
                showMenu(this, sp.x, look().pos == 0 ? sp.y - 80 : sp.y, dm, 2, [](int id) {
                    if (id == 1) overviewToggle();
                    else if (id == 2) setCfgInt("bar.desks", 0);
                });
            } else if (tr == 1 || tr == 2 || tr == 3 || tr == 5) trayMenu(tr, sp);
            else if (h >= 0) context(h, sp.x, sp.y);
            else {
                static const MenuItem mi[] = {
                    { "Диспетчер задач", "activity", "Ctrl+Shift+Esc", 1, false, false },
                    { "Показать рабочий стол", "monitor", "Win+D", 2, false, false },
                    { nullptr, nullptr, nullptr, 0, false, false },
                    { "Настройки панели", "settings", nullptr, 3, false, false },
                };
                showMenu(this, sp.x, look().pos == 0 ? sp.y - 150 : sp.y, mi, 4, [](int id) {
                    if (id == 1) launch("taskmgr");
                    else if (id == 2) wm::showDesktop();
                    else if (id == 3) launch("settings", "taskbar");
                });
            }
        }
    }

    // Меню значка трея: подвинуть, спрятать, открыть настройки панели.
    void trayMenu(int tr, Point sp) {
        u32 bit = tr == 1 ? TRAY_BELL : tr == 2 ? TRAY_VOL : tr == 3 ? TRAY_LAYOUT : TRAY_NET;
        bool v = vert();
        const MenuItem mi[] = {
            { v ? "Сдвинуть вверх" : "Сдвинуть влево", v ? "chevron-up" : "chevron-left", nullptr, 1, false, false },
            { v ? "Сдвинуть вниз" : "Сдвинуть вправо", v ? "chevron-down" : "chevron-right", nullptr, 2, false, false },
            { "Скрыть значок", "eye-off", nullptr, 3, false, false },
            { nullptr, nullptr, nullptr, 0, false, false },
            { "Настройки панели", "settings", nullptr, 4, false, false },
        };
        int n = sizeof(mi) / sizeof(mi[0]);
        showMenu(this, sp.x, look().pos == 0 ? sp.y - n * 36 : sp.y, mi, n, [bit](int id) {
            if (id == 1) moveTray(bit, -1);
            else if (id == 2) moveTray(bit, 1);
            else if (id == 3) { BarLook l = taskbarLook(); l.tray &= ~bit; setTaskbarLook(l); }
            else if (id == 4) launch("settings", "taskbar");
        });
    }

    void dropReorder() {
        Item moved = items[dragIdx];
        for (int i = dragIdx; i + 1 < n; ++i) items[i] = items[i + 1];
        for (int i = n - 1; i > dragTarget; --i) items[i] = items[i - 1];
        items[dragTarget] = moved;
        dragging = false; dragIdx = -1;
        const char* ids[32]; int k = 0;
        g_nextra = 0;
        for (int i = 0; i < n; ++i) {
            bool pinned = items[i].app >= 0 && isPinned(appAt(items[i].app)->id);
            if (pinned) ids[k++] = appAt(items[i].app)->id;
            else if (g_nextra < 32) g_extraKeys[g_nextra++] = itemKey(items[i].app, items[i].nw ? items[i].wins[0] : nullptr);
        }
        setPinnedOrder(ids, k);
        rebuild();
    }

    int onDragOver(int x, int y, const DragData& d) override {
        int h = itemAt(x, y);
        int app = h >= 0 && items[h].app >= 0 && d.count ? h : -1;
        if (app != dropApp) { dropApp = app; invalidate(); }
        return app >= 0 ? DROP_OPEN : DROP_NONE;
    }
    void onDragLeave() override { if (dropApp >= 0) { dropApp = -1; invalidate(); } }
    void onDrop(int x, int y, const DragData& d, int) override {
        int h = itemAt(x, y);
        onDragLeave();
        if (h < 0 || items[h].app < 0) return;
        const char* id = appAt(items[h].app)->id;
        for (int k = 0; k < d.count; ++k) {
            if (eq(id, "audias") && audiasOpenFile(d.paths[k])) { launch("audias"); continue; }
            launch(id, d.paths[k]);
            if (appAt(items[h].app)->single) break;
        }
    }

    void onTimer() override {
        if (desksOn != wantDesks()) { layout(); fitPill(); invalidate(); }
        if (liquid()) {
            bool more = stepLiquid();
            invalidate();
            if (!more && timerMs == FAST_TICK) setTimer(SLOW_TICK);
            if (more) return;          // часы проверю на медленном такте
        }
        rtc::DateTime d = rtc::local();
        if (d.minute != lastMinute || (look().seconds && !vert())) invalidate();
        if (keyboard::consumeLayoutChange()) invalidate();
        if (eyeR.empty() == (connect::watching(true) || connect::watching(false))) { layout(); fitPill(); invalidate(); }
        if (!eyeR.empty()) invalidate();
        if (const u8 b = connect::busy() & PHONE_BITS; b != phoneSeen) { phoneSeen = b; layout(); fitPill(); invalidate(); }
        if (vpnR.empty() == vpn::enabled()) { layout(); fitPill(); invalidate(); }
        if (net::bt::service::usable() != btOn) { btOn = !btOn; layout(); fitPill(); invalidate(); }
        if (net::bt::service::version() != btVer) { btVer = net::bt::service::version(); invalidate(); }
        if (vpn::version() != vpnVer) { vpnVer = vpn::version(); invalidate(); }
        if (net::version() != netVer) { netVer = net::version(); invalidate(); }
    }

    static const char* netIcon(bool& dim) {
        dim = false;
        net::Netif* p = net::primary();
        auto icon = [](const net::Netif* n) { return n->kind == 1 || n->kind == net::NIF_BT ? "smartphone" : n->kind == 2 ? "wifi" : "ethernet-port"; };
        if (p && p->kind != 2) return icon(p);

        if (net::wifi::state() == net::wifi::ST_CONNECTED) {
            int b = net::wifi::signalBars();
            dim = !p;
            return b >= 3 ? "wifi" : b == 2 ? "wifi-high" : b == 1 ? "wifi-low" : "wifi-zero";
        }
        if (p) return icon(p);
        for (int i = 0; i < net::ifCount(); ++i) if (net::ifAt(i)->link) { dim = true; return icon(net::ifAt(i)); }
        dim = true;
        if (net::wifi::available() && net::wifi::radioOn()) return "wifi-zero";
        for (int i = 0; i < net::ifCount(); ++i) if (net::ifAt(i)->kind == 2) return "wifi-off";
        return net::ifCount() ? "cable" : "wifi-off";
    }
};

Taskbar* g_tb = nullptr;
Taskbar* g_bars[MAX_BARS] = {};
bool g_barShown = true;

// Меню открываются у той панели, по которой щёлкнули.
// N-й включённый экран кроме основного, он и есть панель номер N.
int outputOfSlot(int slot) {
    if (!slot) return fb::primaryOutput();
    int primary = fb::primaryOutput(), seen = 0;
    for (int i = 0; i < fb::outputCount(); ++i) {
        if (i == primary || !fb::output(i)->config.enabled) continue;
        if (++seen == slot) return i;
    }
    return -1;
}

Rect screenOfSlot(int slot) {
    const auto* o = slot ? fb::output(outputOfSlot(slot)) : nullptr;
    return o ? Rect(o->config.x, o->config.y, o->config.width, o->config.height) : wm::primaryArea();
}

int pointerSlot() {
    Point c = wm::cursorPos();
    int under = fb::outputAt(c.x, c.y);
    for (int slot = 1; slot < MAX_BARS; ++slot)
        if (g_bars[slot] && g_bars[slot]->visible && outputOfSlot(slot) == under) return slot;
    return 0;
}
const BarLook& activeLook() { int slot = pointerSlot(); return slot ? g_looks[slot] : g_look; }

// Панель номер N хранит настройки в bar(N+1).*
void barKey(char* out, int slot, const char* tail) {
    int k = 0;
    for (const char* c = "bar"; *c; ++c) out[k++] = *c;
    out[k++] = (char)('0' + slot + 1);
    out[k++] = '.';
    for (; *tail; ++tail) out[k++] = *tail;
    out[k] = 0;
}

constexpr int FLOAT_GAP = 8;
int barGap(const BarLook& l) { return l.floating || l.style >= BAR_PILL ? FLOAT_GAP : 0; }
int barRadius(const BarLook& l) { return l.style >= BAR_PILL ? l.size / 2 : l.floating ? RADIUS_L : 0; }

Rect barFrame(int slot) {
    const BarLook& l = slot ? g_looks[slot] : g_look;
    Rect a = screenOfSlot(slot);
    int h = l.size, gap = barGap(l);
    bool vert = l.pos >= 2;
    int full = (vert ? a.h : a.w) - 2 * gap;
    int len = imax(240, full * iclamp(l.length, 30, 100) / 100);
    if (l.style >= BAR_PILL && g_pillLen[slot] > 0) len = imax(200, g_pillLen[slot]);
    if (len > full) len = full;
    int off = gap + (full - len) / 2;
    switch (l.pos) {
        case 1:  return Rect(a.x + off, a.y + gap, len, h);
        case 2:  return Rect(a.x + gap, a.y + off, h, len);
        case 3:  return Rect(a.right() - gap - h, a.y + off, h, len);
        default: return Rect(a.x + off, a.bottom() - gap - h, len, h);
    }
}
}

void taskbarCreate() {
    g_look.pos = iclamp(cfgInt("bar.pos", 0), 0, 3);
    g_look.size = iclamp(cfgInt("bar.size", TASKBAR_H), 36, 96);
    g_look.hide = cfgInt("bar.hide", 0) != 0;
    g_look.floating = cfgInt("bar.float", 0) != 0;
    g_look.style = iclamp(cfgInt("bar.style", BAR_STRIP), 0, BAR_STYLE_COUNT - 1);
    g_look.center = cfgInt("bar.center", 0) != 0;
    g_look.length = iclamp(cfgInt("bar.length", 100), 30, 100);
    g_look.seconds = cfgInt("bar.seconds", 0) != 0;
    g_look.date = cfgInt("bar.date", 1) != 0;
    g_look.tray = (u32)cfgInt("bar.tray", (int)TRAY_ALL);
    for (int slot = 1; slot < MAX_BARS; ++slot) {
        char key[16];
        g_looks[slot] = g_look;
        barKey(key, slot, "pos");
        g_looks[slot].pos = iclamp(cfgInt(key, g_look.pos), 0, 3);
        barKey(key, slot, "size");
        g_looks[slot].size = iclamp(cfgInt(key, g_look.size), 36, 96);
        g_looks[slot].hide = false;
    }
    g_tb = new Taskbar(0);
    wm::add(g_tb, false);
    applyTaskbarLook();
    g_tb->rebuild();
}

int  taskbarHeight() { return g_look.size; }
bool taskbarTop() { return g_look.pos == 1; }
bool taskbarAutohide() { return g_look.hide; }
int  taskbarPos() { return g_look.pos; }
const BarLook& taskbarLook() { return g_look; }

Rect panelPopup(int w, int h, bool atEnd) {
    const BarLook& l = activeLook();
    Rect a = screenOfSlot(pointerSlot());
    int t = l.size + barGap(l) + 14;
    switch (l.pos) {
        case 1:  return Rect(atEnd ? a.right() - w - 14 : a.x + 12, a.y + t, w, h);
        case 2:  return Rect(a.x + t, atEnd ? a.bottom() - h - 14 : a.y + 12, w, h);
        case 3:  return Rect(a.right() - t - w, atEnd ? a.bottom() - h - 14 : a.y + 12, w, h);
        default: return Rect(atEnd ? a.right() - w - 14 : a.x + 12, a.bottom() - t - h, w, h);
    }
}

static void claimEdge(Taskbar* bar, const BarLook& l, int output, bool on) {
    bar->setExclusive(output, l.pos, on ? l.size + 2 * barGap(l) : 0);
}

// Панель экрана заводится, когда он появился, и прячется, когда его нет.
static void applyExtraBar(int slot) {
    int out = outputOfSlot(slot);
    char key[16];
    barKey(key, slot, "on");
    bool on = out >= 0 && cfgInt(key, 1);
    if (on && !g_bars[slot]) {
        g_bars[slot] = new Taskbar(slot);
        wm::add(g_bars[slot], false);
        g_bars[slot]->rebuild();
    }
    Taskbar* bar = g_bars[slot];
    if (!bar) return;
    claimEdge(bar, g_looks[slot], out, on);
    bar->visible = on;
    if (!on) return;
    bar->frame = Rect();
    bar->setFrame(barFrame(slot));
    bar->radius = barRadius(g_looks[slot]);
    bar->layout();
    bar->fitPill();
    bar->invalidate();
}

bool secondBarOn() { return cfgInt("bar2.on", 1) != 0; }
int  secondBarPos() { return g_looks[1].pos; }
int  secondBarSize() { return g_looks[1].size; }
void setSecondBar(bool on, int pos, int size) {
    g_looks[1].pos = iclamp(pos, 0, 3);
    g_looks[1].size = iclamp(size, 36, 96);
    setCfgInt("bar2.on", on ? 1 : 0);
    setCfgInt("bar2.pos", g_looks[1].pos);
    setCfgInt("bar2.size", g_looks[1].size);
    applyTaskbarLook();
}

void applyTaskbarLook() {
    if (!g_tb) return;
    g_tb->frame = Rect();
    g_tb->setFrame(barFrame(0));
    g_tb->radius = barRadius(g_look);
    for (int slot = 1; slot < MAX_BARS; ++slot) applyExtraBar(slot);
    claimEdge(g_tb, g_look, -1, !g_look.hide);
    g_barShown = !g_look.hide;
    g_tb->visible = g_barShown;
    // Развёрнутые окна подтягиваем под новое рабочее поле, остальным говорим
    // перерисоваться: у рабочего стола значки считаются от края панели.
    for (int i = 0; i < wm::count(); ++i) {
        Window* w = wm::at(i);
        if (w->dead) continue;
        if (w->maximized) { w->setFrame(wm::workAreaFor(w)); w->onResize(); }
        w->invalidate();
    }
    g_tb->layout();
    g_tb->fitPill();
    g_tb->invalidate();
    wm::damageAll();
}

void setTaskbarLook(const BarLook& l) {
    g_look = l;
    g_look.pos = iclamp(l.pos, 0, 3);
    g_look.size = iclamp(l.size, 36, 96);
    g_look.length = iclamp(l.length, 30, 100);
    setCfgInt("bar.pos", g_look.pos);
    setCfgInt("bar.size", g_look.size);
    setCfgInt("bar.hide", g_look.hide ? 1 : 0);
    setCfgInt("bar.float", g_look.floating ? 1 : 0);
    g_look.style = iclamp(l.style, 0, BAR_STYLE_COUNT - 1);
    setCfgInt("bar.style", g_look.style);
    setCfgInt("bar.center", g_look.center ? 1 : 0);
    setCfgInt("bar.length", g_look.length);
    setCfgInt("bar.seconds", g_look.seconds ? 1 : 0);
    setCfgInt("bar.date", g_look.date ? 1 : 0);
    setCfgInt("bar.tray", (int)g_look.tray);
    applyTaskbarLook();
}

// Прячем панель, пока мышь не подошла к краю экрана.
void taskbarTick() {
    if (!g_tb || !g_look.hide) return;
    Point c = wm::cursorPos();
    Rect a = wm::primaryArea();
    bool nearEdge = g_look.pos == 0 ? c.y >= a.bottom() - 3 : g_look.pos == 1 ? c.y <= a.y + 2
                  : g_look.pos == 2 ? c.x <= a.x + 2 : c.x >= a.right() - 3;
    bool over = g_barShown && g_tb->frame.contains(c.x, c.y);
    bool want = nearEdge || over || startOpen();
    if (want == g_barShown) return;
    g_barShown = want;
    g_tb->visible = want;
    g_tb->invalidate();
    wm::damage(g_tb->frame);
}
// Куда сворачивается окно: его кнопка на панели того экрана, где оно стоит.
// Части главной панели на экране, для экскурсии: Пуск, окна, значки в углу, часы.
bool taskbarPart(int part, Rect& out) {
    Taskbar* b = g_tb;
    if (!b || !b->visible) return false;
    Rect r;
    if (part == TB_START) r = b->startR;
    else if (part == TB_CLOCK) r = b->clockR;
    else if (part == TB_TRAY) {
        const Rect* parts[] = { &b->layR, &b->netR, &b->volR, &b->bellR, &b->batR, &b->tgR };
        bool any = false;
        for (const Rect* q : parts) {
            if (q->empty()) continue;
            if (!any) { r = *q; any = true; continue; }
            int x0 = imin(r.x, q->x), y0 = imin(r.y, q->y);
            int x1 = imax(r.right(), q->right()), y1 = imax(r.bottom(), q->bottom());
            r = Rect(x0, y0, x1 - x0, y1 - y0);
        }
        if (!any) return false;
    } else if (part == TB_APPS) {
        if (!b->n) return false;
        r = b->items[0].r;
        Rect last = b->items[b->n - 1].r;
        r = Rect(imin(r.x, last.x), imin(r.y, last.y), imax(r.right(), last.right()) - imin(r.x, last.x), imax(r.bottom(), last.bottom()) - imin(r.y, last.y));
    } else return false;
    if (r.empty()) return false;
    out = r.offset(b->frame.x, b->frame.y);
    return true;
}

bool taskbarIconOf(Window* w, Rect& out) {
    int under = fb::outputAt(w->frame.x + w->frame.w / 2, w->frame.y + w->frame.h / 2);
    for (int pass = 0; pass < 2; ++pass) {
        for (int slot = 0; slot < MAX_BARS; ++slot) {
            Taskbar* bar = slot ? g_bars[slot] : g_tb;
            if (!bar || !bar->visible || (pass == 0 && outputOfSlot(slot) != under)) continue;
            for (int i = 0; i < bar->n; ++i)
                for (int k = 0; k < bar->items[i].nw; ++k)
                    if (bar->items[i].wins[k] == w) { out = bar->items[i].r.offset(bar->frame.x, bar->frame.y); return true; }
        }
    }
    return false;
}

Window* taskbarWindow() { int slot = pointerSlot(); return slot ? g_bars[slot] : g_tb; }

void taskbarRepaint() {
    if (g_tb) g_tb->invalidate();
    for (Taskbar* bar : g_bars) if (bar) bar->invalidate();
}
void taskbarChanged() {
    if (g_tb) g_tb->rebuild();
    for (Taskbar* bar : g_bars) if (bar) bar->rebuild();
}
}
