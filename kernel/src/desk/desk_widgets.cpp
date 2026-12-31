// ЫвакОС - рисование встроенных виджетов рабочего стола (см. desk_widgets.hpp).
#include "../ui/locale.hpp"
#include "desk_widgets.hpp"
#include "applist.hpp"
#include "now_playing.hpp"
#include "player.hpp"
#include "../drivers/rtc.hpp"
#include "../mem/meminfo.hpp"
#include "../cpu/pit.hpp"
#include "../net/net.hpp"
#include "../net/wifi.hpp"
#include "../lib/string.h"

namespace yvak::desk {
namespace {
void scopy(char* d, const char* s, int cap) { int i = 0; if (s) for (; s[i] && i < cap - 1; ++i) d[i] = s[i]; d[i] = 0; }
void scat(char* d, const char* s, int cap) { s = ui::locale::part(s); int n = (int)strlen(d); scopy(d + n, s, cap - n); }
void numStr(u64 v, char* out) { char b[24]; int i = 0; do { b[i++] = (char)('0' + v % 10); v /= 10; } while (v); int k = 0; while (i) out[k++] = b[--i]; out[k] = 0; }
}

namespace {
// Вид виджета, который рисуется прямо сейчас: рамка и тень спрашивают его.
const LookPart* g_part = nullptr;
const WidgetLook* g_look = nullptr;
bool partFlag(int v, bool def) { return v < 0 ? def : v != 0; }
bool drawFrame() { return !g_part || partFlag(g_part->frame, true); }
bool drawShadow() { return !g_part || partFlag(g_part->shadow, true); }
}

namespace {
constexpr Color GOLD = 0xFFC9A227u, GOLD_DARK = 0xFF7A5C12u;

// Форма виджета: у листа два угла круглые, два почти острые.
struct Shape { float tl, tr, br, bl; };
Shape shapeOf(int style) {
    float r = (float)RADIUS_L;
    switch (style) {
        case WS_BRUTAL: return { 0, 0, 0, 0 };
        case WS_BAROQUE: return { 4, 4, 4, 4 };
        case WS_LEAF: return { r * 2.2f, 4, r * 2.2f, 4 };
        default: return { r, r, r, r };
    }
}

// Завиток в углу барочной рамки: ромб и две дуги-усика.
void baroqueCorner(Painter& p, float x, float y, float sx, float sy) {
    float d[8] = { x, y - 6, x + 6, y, x, y + 6, x - 6, y };
    p.polygon(d, 4, GOLD);
    p.strokeCircle(x + sx * 12, y, 5, 1.5f, GOLD);
    p.strokeCircle(x, y + sy * 12, 5, 1.5f, GOLD);
}
}

int widgetStyle() { return iclamp(cfgInt("widget.style", WS_CARD), 0, WS_COUNT - 1); }

void widgetFrame(Painter& p, const DeskWidget& w, Color head) {
    const Theme& t = theme();
    const Fonts& F = fonts();
    const WidgetInfo* wi = winfo(w.kind);
    int style = widgetStyle();
    Shape s = shapeOf(style);
    Rect r = w.r;
    Color body = t.card;
    // У стеклянных тем карточка - полупрозрачный белый: с альфой 150 он становился молочным,
    // и светлые часы на нём пропадали. Тёмной теме стекло делаем из цвета окна.
    if (style == WS_GLASS) body = withAlpha(t.dark ? t.window : t.card, 150);
    if (style == WS_OUTLINE) body = withAlpha(t.card, 60);
    if (drawShadow()) {
        if (style == WS_BRUTAL) p.fill(r.offset(10, 10), t.ink);
        else if (style == WS_GLASS) p.shadow(r, s.tl, 18, withAlpha(rgb(0x000000), 90), 6);
        else if (style != WS_OUTLINE) p.fillRound4(r.offset(6, 6), s.tl, s.tr, s.br, s.bl, t.hardShadow);
    }
    p.fillRound4(r, s.tl, s.tr, s.br, s.bl, body);
    if (style == WS_GLASS)
        p.fillRoundGradientV(Rect(r.x, r.y, r.w, r.h / 2), s.tl, withAlpha(rgb(0xFFFFFF), 40), withAlpha(rgb(0xFFFFFF), 0));
    if (head) {
        Rect hr(r.x, r.y, r.w, 38);
        p.fillRound4(hr, s.tl, s.tr, 0, 0, head);
        p.hline(hr.x, hr.bottom(), hr.w, style == WS_BAROQUE ? GOLD : t.ink);
    }
    if (drawFrame()) {
        switch (style) {
            case WS_GLASS: p.strokeRound(r, s.tl, 1.5f, withAlpha(rgb(0xFFFFFF), 110)); break;
            case WS_OUTLINE: p.strokeRound(r, s.tl, 2.0f, t.accent); break;
            case WS_BRUTAL: p.strokeRound(r, 0, 4.0f, t.ink); break;
            case WS_BAROQUE:
                p.strokeRound(r, s.tl, 3.0f, GOLD);
                p.strokeRound(r.inset(6), 2, 1.0f, GOLD_DARK);
                baroqueCorner(p, (float)r.x + 6, (float)r.y + 6, 1, 1);
                baroqueCorner(p, (float)r.right() - 6, (float)r.y + 6, -1, 1);
                baroqueCorner(p, (float)r.x + 6, (float)r.bottom() - 6, 1, -1);
                baroqueCorner(p, (float)r.right() - 6, (float)r.bottom() - 6, -1, -1);
                break;
            case WS_LEAF:
                // Рамка по тем же углам, что и заливка: два острых, два круглых.
                p.strokeRound4(r, s.tl, s.tr, s.br, s.bl, 2.0f, mix(t.accent, t.ink, 90));
                break;
            default: p.strokeRound(r, RADIUS_L, 2.5f, t.ink);
        }
    }
    Color hc = head ? rgb(0x161B26) : t.textDim;
    if (!w.ext) {
        p.icon(wi->icon, 16, w.r.x + 16, w.r.y + 12, hc);
        p.text(w.r.x + 40, w.r.y + 11, wi->name, F.bold, hc);
    }
}

// Время по настройкам виджета: 12 или 24 часа, с секундами или без.
void clockText(const rtc::DateTime& d, char* tm) {
    int h = d.hour;
    if (g_look && g_look->hours12 == 1) { h %= 12; if (!h) h = 12; }
    int k = 0;
    tm[k++] = (char)('0' + h / 10); tm[k++] = (char)('0' + h % 10); tm[k++] = ':';
    tm[k++] = (char)('0' + d.minute / 10); tm[k++] = (char)('0' + d.minute % 10);
    if (g_look && g_look->seconds == 1) { tm[k++] = ':'; tm[k++] = (char)('0' + d.second / 10); tm[k++] = (char)('0' + d.second % 10); }
    tm[k] = 0;
}

void paintClock(Painter& p, const DeskWidget& w) {
    const Theme& t = theme();
    const Fonts& F = fonts();
    Rect r = w.r;
    widgetFrame(p, w, 0);
    rtc::DateTime d = rtc::local();
    char tm[12];
    clockText(d, tm);
    // Маленькому только время, крупнее появляются дата и день недели.
    bool withDate = g_look && g_look->date >= 0 ? g_look->date == 1 : r.h >= 130;
    Rect timeR(r.x + 16, r.y + (withDate ? 26 : 8), r.w - 32, withDate ? r.h - 74 : r.h - 16);
    // С секундами строка на треть длиннее: кегль ужимается по ширине, а не обрезается.
    int size = iclamp(r.h * 2 / 5, 30, 110);
    const Face* face = font(size, 800);
    while (size > 18 && textWidth(face, tm) > timeR.w) face = font(size -= 4, 800);
    p.textIn(timeR, tm, face, t.text, withDate ? AL_LEFT | AL_VCENTER : AL_CENTER | AL_VCENTER);
    if (!withDate) return;
    char dt[64]; char nb[8]; numStr((u64)d.day, nb);
    scopy(dt, rtc::weekdayName(d.weekday), sizeof(dt)); scat(dt, ", ", sizeof(dt));
    scat(dt, nb, sizeof(dt)); scat(dt, " ", sizeof(dt)); scat(dt, rtc::monthName(d.month), sizeof(dt));
    p.textIn(Rect(r.x + 18, r.bottom() - 50, r.w - 36, 24), dt, F.bodyMed, t.textDim, AL_LEFT | AL_VCENTER | AL_ELLIPSIS);
}

void paintCalendar(Painter& p, const DeskWidget& w) {
    const Theme& t = theme();
    const Fonts& F = fonts();
    Rect r = w.r;
    widgetFrame(p, w, 0);
    rtc::DateTime d = rtc::local();
    if (r.h < 210 || r.w < 200) {
        // На сетку места нет: листок с сегодняшним числом.
        char day[4], top[32];
        numStr((u64)d.day, day);
        scopy(top, rtc::weekdayName(d.weekday), sizeof(top));
        p.textIn(Rect(r.x + 8, r.y + 10, r.w - 16, 22), top, F.small, t.textDim, AL_CENTER | AL_VCENTER | AL_ELLIPSIS);
        p.textIn(Rect(r.x, r.y + 30, r.w, r.h - 62), day, font(imin(r.h / 2, 72), 800), t.accent, AL_CENTER | AL_VCENTER);
        p.textIn(Rect(r.x + 8, r.bottom() - 30, r.w - 16, 22), rtc::monthNameNom(d.month), F.small, t.text, AL_CENTER | AL_VCENTER | AL_ELLIPSIS);
        return;
    }
    char hd[48], yb[8]; numStr((u64)d.year, yb);
    scopy(hd, rtc::monthNameNom(d.month), sizeof(hd));
    if (hd[0] >= 'a' && hd[0] <= 'z') hd[0] -= 32;
    if ((u8)hd[0] == 0xD0 || (u8)hd[0] == 0xD1) {
        u8 a = (u8)hd[0], b = (u8)hd[1];
        if (a == 0xD0 && b >= 0xB0 && b <= 0xBF) hd[1] = (char)(b - 0x20);
        else if (a == 0xD1 && b >= 0x80 && b <= 0x8F) { hd[0] = (char)0xD0; hd[1] = (char)(b + 0x20); }
    }
    scat(hd, " ", sizeof(hd)); scat(hd, yb, sizeof(hd));
    p.textIn(Rect(r.x + 120, r.y + 8, r.w - 136, 24), hd, F.bodySemi, t.text, AL_RIGHT | AL_VCENTER | AL_ELLIPSIS);
    int cw = (r.w - 24) / 7, x0 = r.x + 12 + (r.w - 24 - cw * 7) / 2, y0 = r.y + 48;
    static const int ORDER[7] = { 1, 2, 3, 4, 5, 6, 0 };
    for (int k = 0; k < 7; ++k)
        p.textIn(Rect(x0 + k * cw, y0, cw, 20), rtc::weekdayShort(ORDER[k]), F.caption, k >= 5 ? t.danger : t.textDim, AL_CENTER | AL_VCENTER);
    int first = (rtc::weekdayOf(d.year, d.month, 1) + 6) % 7;
    int days = rtc::daysInMonth(d.year, d.month);
    int rh = imax(22, (r.h - 48 - 24 - 8) / 6);
    for (int day = 1; day <= days; ++day) {
        int cell = first + day - 1;
        Rect cr(x0 + (cell % 7) * cw, y0 + 24 + (cell / 7) * rh, cw, rh);
        char nb[4]; numStr((u64)day, nb);
        bool today = day == d.day;
        if (today) {
            float cx = cr.x + cr.w / 2.0f, cy = cr.y + cr.h / 2.0f;
            p.fillCircle(cx, cy, 13, t.accent);
            p.strokeCircle(cx, cy, 13, 1.5f, t.ink);
        }
        p.textIn(cr, nb, today ? F.bold : F.small, today ? t.onAccent : (cell % 7 >= 5 ? t.danger : t.text), AL_CENTER | AL_VCENTER);
    }
}

void paintNote(Painter& p, const DeskWidget& w) { widgetFrame(p, w, rgb(0xF2B229)); }

void bar(Painter& p, Rect r, int pct, Color c) {
    const Theme& t = theme();
    p.fillRound(r, r.h / 2.0f, t.hover);
    int fw = r.w * iclamp(pct, 0, 100) / 100;
    if (fw > 0) p.fillRound(Rect(r.x, r.y, imax(fw, r.h), r.h), r.h / 2.0f, c);
    p.strokeRound(r, r.h / 2.0f, 1.5f, t.ink);
}

void paintSystem(Painter& p, const DeskWidget& w) {
    const Theme& t = theme();
    const Fonts& F = fonts();
    Rect r = w.r;
    widgetFrame(p, w, 0);
    int x = r.x + 18, tw = r.w - 36, y = r.y + 46;
    u64 used = meminfo::used() >> 20, total = imax(1, (int)(meminfo::total() >> 20));
    char l[96], a[16], b[16];
    numStr(used, a); numStr((u64)total, b);
    scopy(l, "Память: ", sizeof(l)); scat(l, a, sizeof(l)); scat(l, " из ", sizeof(l)); scat(l, b, sizeof(l)); scat(l, " МиБ", sizeof(l));
    p.text(x, y, l, F.small, t.text);
    bar(p, Rect(x, y + 22, tw, 10), (int)(used * 100 / (u64)total), t.accent);
    u64 hz = pit::hz() ? pit::hz() : 100;
    u64 sec = pit::ticks() / hz;
    numStr(sec / 3600, a); numStr(sec / 60 % 60, b);
    scopy(l, "Работает: ", sizeof(l)); scat(l, a, sizeof(l)); scat(l, " ч ", sizeof(l)); scat(l, b, sizeof(l)); scat(l, " мин", sizeof(l));
    if (r.h < 130) return;
    p.text(x, y + 46, l, F.small, t.text);
    if (r.h < 150) return;

    net::Netif* pr = net::primary();
    if (pr) {
        char ip[20]; net::ipStr(pr->ip, ip);
        scopy(l, pr->kind == 1 || pr->kind == net::NIF_BT ? "Модем" : pr->kind == 2 ? "Wi-Fi" : "Кабель", sizeof(l));
        scat(l, ": ", sizeof(l)); scat(l, ip, sizeof(l));
    } else if (net::wifi::state() == net::wifi::ST_CONNECTED) {
        scopy(l, "Wi-Fi: ", sizeof(l)); scat(l, net::wifi::connectedSsid(), sizeof(l));
    } else scopy(l, net::ifCount() ? "Сеть: нет связи" : "Сеть: нет карт", sizeof(l));
    p.icon(pr ? "wifi" : "wifi-off", 16, x, y + 72, pr ? t.success : t.textFaint);
    p.textIn(Rect(x + 24, y + 70, tw - 24, 20), l, F.small, t.text, AL_LEFT | AL_VCENTER | AL_ELLIPSIS);
    if (r.h < 172) return;
    p.textIn(Rect(x, y + 96, tw, 20), fs::unsaved() ? "Сохраняю на диск…" : (fs::mounted() ? "Всё сохранено на диск" : "Диск не подключён - только память"),
             F.caption, t.textDim, AL_LEFT | AL_VCENTER | AL_ELLIPSIS);
}

// Музыка в трёх видах по размеру, как в Plasma: узкий - только кнопка и название,
// полоса - строка с ходом, большой - пластинка, ход и кнопки перемотки.
int playerMode(const DeskWidget& w) { return w.r.w < 200 ? PM_ICON : w.r.h >= 200 ? PM_BIG : PM_STRIP; }

int stripHead(const DeskWidget& w) { return w.r.h < 120 ? 10 : 38; }      // под заголовком карточки
constexpr int SKIP_W = 270;                      // уже - в полосе остаётся одна кнопка

Rect widgetPlayBtn(const DeskWidget& w) {
    Rect r = w.r;
    switch (playerMode(w)) {
        case PM_ICON: return Rect(r.x + (r.w - 52) / 2, r.y + imax(10, (r.h - 52) / 2 - 12), 52, 52);
        case PM_BIG: return Rect(r.x + (r.w - 52) / 2, r.bottom() - 70, 52, 52);
        default: {
            const int head = stripHead(w), side = 42;
            return Rect(r.right() - (r.w >= SKIP_W ? 84 : 58), r.y + head + (r.h - head - 10 - side) / 2, side, side);
        }
    }
}

Rect widgetSkipBtn(const DeskWidget& w, int dir) {
    Rect b = widgetPlayBtn(w);
    if (playerMode(w) == PM_STRIP && w.r.w >= SKIP_W) return Rect(dir < 0 ? b.x - 32 : b.right() + 6, b.y + 3, 28, 36);
    if (playerMode(w) != PM_BIG) return Rect();
    return Rect(dir < 0 ? b.x - 64 : b.right() + 20, b.y + 6, 44, 40);
}

void paintPlayer(Painter& p, const DeskWidget& w) {
    const Theme& t = theme();
    const Fonts& F = fonts();
    Rect r = w.r;
    widgetFrame(p, w, 0);
    bool act = player::active();
    const NowPlaying& now = nowPlaying();
    const char* title = act && now.title[0] ? now.title : "Ничего не играет";
    const char* sub = !act ? "Открыть Audias" : now.artist[0] ? now.artist : player::format();
    u64 dur = player::durMs();
    int pct = dur ? (int)(player::posMs() * 100 / dur) : 0;
    int mode = playerMode(w);
    Rect b = widgetPlayBtn(w);
    int rad = b.w / 2;
    if (mode == PM_ICON) {
        p.textIn(Rect(r.x + 8, b.bottom() + 8, r.w - 16, 20), title, F.small, t.text, AL_CENTER | AL_VCENTER | AL_ELLIPSIS);
    } else if (mode == PM_BIG) {
        // Обложка, а без неё пластинка: круг цвета акцента.
        int disc = imin(r.w - 40, r.h - 190);
        if (disc >= 48 && now.art.px) {
            Rect art(r.x + (r.w - disc) / 2, r.y + 24, disc, disc);
            p.fillRound(art.offset(3, 3), RADIUS, t.hardShadow);
            p.blitScaledRound(now.art, art, RADIUS);
            p.strokeRound(art, RADIUS, 2, t.ink);
        } else if (disc >= 48) {
            float cx = r.x + r.w / 2.0f, cy = r.y + 24 + disc / 2.0f;
            p.fillCircle(cx + 3, cy + 3, disc / 2.0f, t.hardShadow);
            p.fillCircle(cx, cy, disc / 2.0f, mix(t.accent, rgb(0x161B26), act ? 60 : 140));
            p.strokeCircle(cx, cy, disc / 2.0f, 2, t.ink);
            p.fillCircle(cx, cy, disc / 6.0f, t.card);
            p.iconCentered("music", imin(32, disc / 4), Rect((int)cx - disc / 6, (int)cy - disc / 6, disc / 3, disc / 3), t.text);
        }
        int ty = b.y - 92;
        p.textIn(Rect(r.x + 18, ty, r.w - 36, 24), title, F.bodySemi, t.text, AL_CENTER | AL_VCENTER | AL_ELLIPSIS);
        p.textIn(Rect(r.x + 18, ty + 24, r.w - 36, 20), sub, F.caption, t.textDim, AL_CENTER | AL_VCENTER | AL_ELLIPSIS);
        bar(p, Rect(r.x + 18, ty + 54, r.w - 36, 8), act ? pct : 0, t.accent);
    } else {
        int left = r.x + 14, right = (r.w >= SKIP_W ? widgetSkipBtn(w, -1).x : b.x) - 4;
        const int head = stripHead(w), body = r.h - head - 10, side = imin(body - 4, 64);
        if (side >= 40 && right - left - side >= 90) {
            Rect art(left, r.y + head + (body - side) / 2, side, side);
            if (now.art.px) p.blitScaledRound(now.art, art, RADIUS_S);
            else { p.fillRound(art, RADIUS_S, act ? t.accent : t.hover); p.iconCentered("disc-3", side / 2, art, act ? t.onAccent : t.textDim); }
            p.strokeRound(art, RADIUS_S, 2, t.ink);
            left = art.right() + 10;
        }
        const int tw = right - left, top = head + imax(0, (body - 62) / 2);
        p.textIn(Rect(left, r.y + top, tw, 24), title, F.bodySemi, t.text, AL_LEFT | AL_VCENTER | AL_ELLIPSIS);
        p.textIn(Rect(left, r.y + top + 24, tw, 20), sub, F.caption, t.textDim, AL_LEFT | AL_VCENTER | AL_ELLIPSIS);
        bar(p, Rect(left, r.y + top + 54, tw, 8), act ? pct : 0, t.accent);
    }
    for (int d = -1; d <= 1; d += 2) {
        Rect s = widgetSkipBtn(w, d);
        if (!s.empty()) p.iconCentered(d < 0 ? "skip-back" : "skip-forward", 20, s, player::stepper() ? t.text : t.textFaint);
    }
    p.fillCircle(b.x + rad + 3.0f, b.y + rad + 3.0f, (float)rad, t.hardShadow);
    p.fillCircle(b.x + (float)rad, b.y + (float)rad, (float)rad, t.accent);
    p.strokeCircle(b.x + (float)rad, b.y + (float)rad, (float)rad, 2, t.ink);
    p.iconCentered(act && !player::paused() ? "pause" : "play", 20, b, t.onAccent);
}

// Большие часы и круглые рисуются без карточки: поверх обоев остаются
// только цифры и стрелки, крестик показывается при наведении.
void paintExt(Painter& p, const DeskWidget& w) {
    if (!w.ext) return;
    if (!w.ext->bare) widgetFrame(p, w, 0);
    Painter::State st = p.save();
    p.clipRect(w.r);
    w.ext->paint(p, w.r, w.st);
    p.restore(st);
}

void paintBigClock(Painter& p, const DeskWidget& w) {
    const Theme& t = theme();
    Rect r = w.r;
    rtc::DateTime d = rtc::local();
    char tm[12];
    clockText(d, tm);
    // 96 - самый крупный жирный размер в наборе: на 120 подбирается
    // тонкое начертание, и цифры выглядят бледно.
    const Face* big = font(96, 800);
    if (drawShadow()) p.textIn(Rect(r.x + 5, r.y + 5, r.w, 150), tm, big, t.hardShadow, AL_CENTER | AL_VCENTER);
    p.textIn(Rect(r.x, r.y, r.w, 150), tm, big, t.ink, AL_CENTER | AL_VCENTER);
    char dt[64]; char nb[8]; numStr((u64)d.day, nb);
    scopy(dt, rtc::weekdayName(d.weekday), sizeof(dt)); scat(dt, ", ", sizeof(dt));
    scat(dt, nb, sizeof(dt)); scat(dt, " ", sizeof(dt)); scat(dt, rtc::monthName(d.month), sizeof(dt));
    if (!g_look || g_look->date != 0) p.textIn(Rect(r.x, r.y + 150, r.w, 40), dt, font(28, 700), t.ink, AL_CENTER | AL_VCENTER);
}

void paintRoundClock(Painter& p, const DeskWidget& w) {
    const Theme& t = theme();
    Rect r = w.r;
    rtc::DateTime d = rtc::local();
    float cx = r.x + r.w / 2.0f, cy = r.y + r.h / 2.0f;
    float rad = (r.w < r.h ? r.w : r.h) / 2.0f - 10;
    if (drawShadow()) p.fillCircle(cx + 6, cy + 6, rad, t.hardShadow);
    p.fillCircle(cx, cy, rad, t.card);
    if (drawFrame()) p.strokeCircle(cx, cy, rad, 3, t.ink);
    for (int k = 0; k < 12; ++k) {
        float a = 6.2831853f * k / 12 - 1.5707963f;
        float c = cosf_(a), sn = sinf_(a);
        p.line(cx + c * (rad - 16), cy + sn * (rad - 16), cx + c * (rad - 6), cy + sn * (rad - 6), k % 3 ? 2.0f : 4.0f, t.ink);
    }
    auto hand = [&](float turns, float len, float wdt, Color col) {
        float a = 6.2831853f * turns - 1.5707963f;
        p.line(cx, cy, cx + cosf_(a) * len, cy + sinf_(a) * len, wdt, col);
    };
    hand((d.hour % 12 + d.minute / 60.0f) / 12.0f, rad * 0.52f, 7, t.ink);
    hand((d.minute + d.second / 60.0f) / 60.0f, rad * 0.75f, 5, t.ink);
    if (!g_look || g_look->seconds != 0) hand(d.second / 60.0f, rad * 0.82f, 2.5f, t.accent);
    p.fillCircle(cx, cy, 6, t.ink);
}

namespace {
void paintKind(Painter& p, const DeskWidget& w) {
    switch (w.kind) {
        case WK_CLOCK: paintClock(p, w); break;
        case WK_CALENDAR: paintCalendar(p, w); break;
        case WK_NOTE: paintNote(p, w); break;
        case WK_SYSTEM: paintSystem(p, w); break;
        case WK_PLAYER: paintPlayer(p, w); break;
        case WK_BIG: paintBigClock(p, w); break;
        case WK_ROUND: paintRoundClock(p, w); break;
        default: paintExt(p, w); break;
    }
}
}

bool widgetWantsSeconds(const DeskWidget& w) {
    return (w.kind == WK_CLOCK || w.kind == WK_BIG) && widgetLook(w.id).seconds == 1;
}

// Цвета виджета подменяют тему только на время его рисования: сами виджеты по-прежнему
// берут theme(), и переписывать каждый не пришлось.
void paintDeskWidget(Painter& p, const DeskWidget& w) {
    const WidgetLook& look = widgetLook(w.id);
    const LookPart& part = activePart(look, todayYmd());
    g_look = &look;
    g_part = &part;
    if (part.any()) {
        static Theme local;
        local = theme();
        applyLook(local, part);
        pushThemeOverride(&local);
        paintKind(p, w);
        popThemeOverride();
    } else {
        paintKind(p, w);
    }
    g_look = nullptr;
    g_part = nullptr;
}
}
