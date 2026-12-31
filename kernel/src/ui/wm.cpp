#include "../ui/locale.hpp"
// ЫвакОС - оконный менеджер и композитор.
#include "wm.hpp"
#include "bevel.hpp"
#include "skin.hpp"
#include "snapzone.hpp"
#include "blit.hpp"
#include "../lib/scale_row.hpp"
#include "backend_cpu.hpp"
#include "closefx.hpp"
#include "trail.hpp"
#include "winter.hpp"
#include "launchfx.hpp"
#include "parallel.hpp"
#include "region.hpp"
#include "damage.hpp"
#include "frameclock.hpp"
#include "magnet.hpp"
#include "../cpu/smp.hpp"
#include "../sched/sched.hpp"
#include "icons.hpp"
#include "../lib/klog.hpp"
#include "theme.hpp"
#include "../framebuffer.hpp"
#include "../drivers/keyboard.hpp"
#include "../power.hpp"
#include "appguard.hpp"
#include "../drivers/mouse.hpp"
#include "../drivers/touch.hpp"
#include "gesture.hpp"
#include "../cpu/pit.hpp"
#include "../lib/string.h"

namespace yvak::ui {
namespace {
constexpr int MAX_WIN = 160;
constexpr int MAX_DAMAGE = 48;
constexpr int BTN_W = 46;
constexpr int GRIP_OUT = 6;
constexpr int GRIP_IN = 3;

Window* g_wins[MAX_WIN];
int g_n = 0;
Window* g_focus = nullptr;
Window* g_active = nullptr;
Window* g_hover = nullptr;
Window* g_capture = nullptr;
int g_captureButton = 0;

Surface g_back;
Surface* g_wall = nullptr;
Surface* g_mica = nullptr;       // подложка темы, см. desk/material.cpp
int g_W = 0, g_H = 0;            // логический размер экрана, в этих точках живут окна
int g_k = 1;                     // пикселей на точку, g_back всегда в настоящих пикселях

bool cursorOnCard();
FrameClock g_clock;
void streamCopy(volatile u32* dst, const u32* src, u64 n);
void halveCopy(volatile u32* dst, const u32* row0, const u32* row1, u64 n);

// Кусок холста одного монитора. Обои и подложка лежат в холстах того же устройства.
struct Target {
    Rect logical;
    int px = 0, py = 0, k = 1;
    Surface back, wall, mica;
    bool hasWall = false, hasMica = false;
    DamageList<MAX_DAMAGE> flipped;     // ушло на экран прошлым кадром, запасному этого не хватает
};
Target g_target[fb::MAX_OUTPUTS];
int g_targets = 0;

Surface viewOf(const Surface& s, const Target& t) {
    Surface v;
    v.px = s.row(t.py) + t.px;
    v.w = t.logical.w * t.k; v.h = t.logical.h * t.k;
    v.stride = s.stride; v.owned = false; v.scale = t.k;
    return v;
}

void rebindLayers() {
    for (int i = 0; i < g_targets; ++i) {
        Target& t = g_target[i];
        t.hasWall = g_wall && g_wall->px && g_wall->w == g_back.w && g_wall->h == g_back.h;
        t.hasMica = g_mica && g_mica->px && g_mica->w == g_back.w && g_mica->h == g_back.h;
        if (t.hasWall) t.wall = viewOf(*g_wall, t);
        if (t.hasMica) t.mica = viewOf(*g_mica, t);
    }
}

int densityAt(int x, int y) {
    for (int i = 0; i < g_targets; ++i) if (g_target[i].logical.contains(x, y)) return g_target[i].k;
    return g_k;
}

void bindBackBuffer() {
    const auto& f = fb::get();
    g_k = fb::uiScale();
    g_back.px = (u32*)f.base; g_back.w = (int)f.width; g_back.h = (int)f.height;
    g_back.stride = (int)(f.pitch / 4); g_back.owned = false; g_back.scale = g_k;
    fb::setRowFunctions(streamCopy, halveCopy);
    fb::setScaleChunk(scale::scaleChunk);
    g_W = fb::logicalWidth(); g_H = fb::logicalHeight();
    g_targets = 0;
    if (!fb::layoutActive()) {
        Target& t = g_target[g_targets++];
        t.logical = Rect(0, 0, g_W, g_H); t.px = t.py = 0; t.k = g_k;
        t.back = g_back;
    }
    for (int i = 0; fb::layoutActive() && i < fb::outputCount(); ++i) {
        const auto& c = fb::output(i)->config;
        if (!c.enabled) continue;
        auto area = fb::outputPixels(i);
        // Повтор экрана: одна колонка холста уходит на оба монитора.
        bool repeated = false;
        for (int k = 0; k < g_targets; ++k) if (g_target[k].px == area.x && g_target[k].k == area.k) repeated = true;
        if (repeated) continue;
        Target& t = g_target[g_targets++];
        t.logical = Rect(c.x, c.y, c.width, c.height);
        t.px = area.x; t.py = area.y; t.k = area.k;
        t.back = viewOf(g_back, t);
    }
    int fastest = 0;
    for (int i = 0; i < fb::outputCount(); ++i) {
        const auto* o = fb::output(i);
        if (o->config.enabled && o->milliHz > fastest) fastest = o->milliHz;
    }
    g_clock.setRefresh((u32)fastest);
    rebindLayers();
}

const Image* g_cursors[CUR_COUNT][2];
constexpr int CURSOR_SIZE = 24;

// Тема и размер курсора из настроек, как в KDE: светлый или тёмный, от 24 до 64 точек.
int g_cursorSize = CURSOR_SIZE;
bool g_cursorDark = false;

void loadCursors() {
    static const char* const NAMES[CUR_COUNT] = { "arrow", "text", "hand", "ew", "ns", "nwse", "nesw", "move" };
    for (int i = 0; i < CUR_COUNT; ++i) {
        char name[32] = "cur-";
        if (g_cursorDark) name[3] = 'd', name[4] = '-';
        int at = g_cursorDark ? 5 : 4;
        for (const char* c = NAMES[i]; *c && at < 31; ++c) name[at++] = *c;
        name[at] = 0;
        for (int k = 1; k <= 2; ++k) g_cursors[i][k - 1] = icons::find(name, g_cursorSize * k);
    }
}

DamageList<MAX_DAMAGE> g_damage;

int g_mx = 0, g_my = 0, g_buttons = 0;
int g_cursorKind = CUR_ARROW, g_cursorOverride = -1;
Rect g_cursorRect;
trail::State g_trail;
char g_launchIcon[32] = {};   // отклик запуска: что прыгает у курсора ("" - ничего)
u64 g_launchStart = 0, g_launchNow = 0;
Rect g_launchRect;            // где иконка нарисована в последнем кадре
u64 g_trailNow = 0;     // время кадра следа: рисуется ровно то, что посчитано в границах
bool g_cursorHidden = false;

DragData g_drag;
bool g_dragOn = false;
Window* g_dragTarget = nullptr;
int g_dragEffect = DROP_NONE;
Rect g_dragRect;
void dragUpdate();
void dragEnd(bool drop);

enum Op { OP_NONE, OP_MOVE, OP_RESIZE };
int g_op = OP_NONE;
Window* g_opWin = nullptr;
int g_opEdges = 0;
int g_opDX = 0, g_opDY = 0;
Rect g_opStart;
int g_opMX = 0, g_opMY = 0;
bool g_opMoved = false;
Rect g_snapPreview;
int g_snapSide = 0;

u64 g_lastClickT = 0;
int g_lastClickX = -100, g_lastClickY = -100, g_lastClickBtn = 0, g_clickCount = 0;

Fn<bool(const KeyEvent&)> g_keyHook;
Fn<void(const MouseEvent&)> g_deskHook;
bool (*g_superClick)(int, int) = nullptr;
Fn<void()> g_changeHook;
bool g_changed = false;

u64 g_lastCompose = 0;
Fn<void(Window*)> g_ruleHook;
int g_frames = 0, g_fps = 0;
// Замер кадра по частям для журнала: сколько ушло на рисование окон и сколько на сборку
// с выводом. Включает экран входа: он тормозил на 4K, а мерить там больше нечем.
constexpr u64 PERF_LOG_MS = 3000;
bool g_perfLog = false;
u64 g_perfPaint = 0, g_perfFlush = 0, g_perfArea = 0, g_perfT = 0;
int g_perfFrames = 0;
u64 g_fpsT = 0;
u64 g_focusSeq = 0;

constexpr int MAX_R = LAYER_MAX_RADIUS;   // в настоящих пикселях: при 200% радиус вдвое больше

int layerOf(const Window* w) {
    // Стол всегда ниже виджетов: были в одном слое, и щелчок по столу поднимал его над
    // виджетом Доски, после чего кнопки виджета переставали нажиматься.
    if (w->flags & WF_DESKTOP) return -2;
    if (w->flags & WF_BELOW) return -1;
    if (w->flags & WF_ABOVEALL) return 3;
    if (w->flags & WF_TOPMOST) return 2;
    if (w->flags & WF_SHELL) return 1;
    return 0;
}

int indexOf(const Window* w) {
    for (int i = 0; i < g_n; ++i) if (g_wins[i] == w) return i;
    return -1;
}

int g_workspace = 0, g_workspaces = 1;
bool g_lowPower = false;
Fn<bool(const char*, Rect&)> g_recall;
Fn<void(const char*, Rect)> g_remember;

bool everywhere(const Window* w) {
    return (w->flags & (WF_DESKTOP | WF_SHELL | WF_POPUP | WF_TRANSIENT | WF_TOPMOST)) != 0;
}
int g_wsFrom = -1, g_wsDir = 1;
u64 g_wsT0 = 0;
bool onCurrent(const Window* w) { return everywhere(w) || w->workspace == g_workspace || w->workspace == g_wsFrom; }

wmpolicy::Kind g_policy = wmpolicy::FLOAT;
wmpolicy::Params g_policyParams;
u32 g_tileSeq = 0;

// В плитку идут только обычные окна приложений: без панелей, всплывашек, диалогов.
bool tileable(const Window* w) {
    if (w->dead || !w->visible || w->minimized || w->maximized || w->floating || w->owner) return false;
    if (!(w->flags & WF_RESIZE) || !(w->flags & WF_DECOR)) return false;
    if (w->flags & (WF_DESKTOP | WF_SHELL | WF_POPUP | WF_TRANSIENT | WF_TOPMOST)) return false;
    return w->workspace == g_workspace;
}

bool shown(const Window* w) {
    return w->visible && onCurrent(w) && (!w->dead || w->animKind == 2) && (!w->minimized || w->animKind == 3);
}

// Запоминаем только обычные окна верхнего уровня: диалог должен стоять у своего хозяина.
bool remembersPlace(const Window* w) {
    return (w->flags & WF_DECOR) && !w->owner && !(w->flags & (WF_POPUP | WF_TRANSIENT | WF_MODAL | WF_SHELL));
}

void refocusFrom(Window* w) {
    Window* best = nullptr;
    for (int j = g_n - 1; j >= 0; --j) {
        Window* c = g_wins[j];
        if (c == w || c->dead || !c->visible || c->minimized || c->animKind == 3 ||
            (c->flags & (WF_NOFOCUS | WF_TRANSIENT | WF_SHELL))) continue;
        if (w->owner == c) { best = c; break; }
        if (!best || c->lastFocusTick > best->lastFocusTick) best = c;
    }
    g_focus = nullptr;
    if (best) wm::focus(best);
}

Fn<void(Window*, int, int)> g_titleHook;

// Рамка вокруг содержимого: у развёрнутого окна только заголовок.
int frameOf(const Window* w) { return (w->flags & WF_DECOR) && !w->maximized ? FRAME_B : 0; }

bool inChain(const Window* a, const Window* b) {
    for (const Window* p = b; p; p = p->owner) if (p == a) return true;
    return false;
}

int shadowOffset(const Window* w) {
    const Theme& t = theme();
    if ((w->flags & WF_NOSHADOW) || w->maximized || g_lowPower) return 0;
    if (w->flags & (WF_POPUP | WF_TRANSIENT)) return 5;
    bool foc = g_focus == w || (g_focus && inChain(w, g_focus));
    return foc ? t.shadowWin : 3;
}

// Где окно сейчас на экране с учётом анимации.
Rect animFrame(const Window* w) {
    if (w->fx) return w->fxBounds;
    return w->warping ? w->warp.bounds : w->frame.offset(w->animDx, w->animDy);
}

// Мягкая тень темы: ширина размытия у этого окна. Неактивное окно лежит ниже, тень уже.
int softOf(const Window* w) {
    const Theme& t = theme();
    if (!t.shadowSoft || (w->flags & (WF_NOSHADOW | WF_DESKTOP)) || w->maximized || g_lowPower) return 0;
    if (w->flags & (WF_POPUP | WF_TRANSIENT)) return t.shadowSoft * 2 / 3;
    bool foc = g_focus == w || (g_focus && inChain(w, g_focus));
    return foc ? t.shadowSoft : t.shadowSoft * 3 / 5;
}

// Прямоугольник тени окна, стоящего в fr. Мягкая уходит вниз на треть размытия.
Rect shadowRect(const Window* w, Rect fr) {
    if (w->warping || w->fx) return Rect();
    if (int s = softOf(w)) return fr.offset(0, s / 3).inset(-s);
    if (theme().shadowSoft) return Rect();
    int so = shadowOffset(w);
    return so > 0 ? fr.offset(so, so) : Rect();
}

Rect footprint(const Window* w) {
    Rect r = animFrame(w);
    if (w->warping || w->fx) return r;
    if (theme().shadowSoft && !(w->flags & WF_NOSHADOW) && !w->maximized) {
        // Беру тень активного окна: при смене фокуса старая шире новой, и её надо стереть.
        int s = theme().shadowSoft;
        r = r.unite(r.offset(0, s / 3).inset(-s));
    } else if (!(w->flags & WF_NOSHADOW) && !w->maximized) {
        r = r.unite(r.offset(8, 8));
    }
    if (w->flags & WF_RESIZE) r = r.inset(-GRIP_OUT);
    return r;
}

void markChanged() { g_changed = true; }

Window* modalChildOf(Window* w) {
    for (int i = g_n - 1; i >= 0; --i) {
        Window* c = g_wins[i];
        if (!c->dead && c->visible && (c->flags & WF_MODAL) && c->owner == w) {
            Window* deeper = modalChildOf(c);
            return deeper ? deeper : c;
        }
    }
    return nullptr;
}

u32 easeOut(u32 t) {
    u32 it = 256 - t;
    return 256 - (it * it * it >> 16);
}

constexpr int CAP = 28, CAP_GAP = 8, CAP_MARGIN = 10;
int captionButtons(const Window* w, Rect* out) {
    const Theme& t = theme();
    if (t.skin == SKIN_AERO) {
        // Три кнопки висят одной плашкой от верхней кромки, крестик шире остальных.
        int x = w->frame.w - (w->maximized ? 2 : 7), h = skin::AERO_CAP_H, m = 4;
        x -= skin::AERO_CLOSE_W; out[2] = Rect(x, 0, skin::AERO_CLOSE_W, h);
        if (!(w->flags & WF_NOMAX) && (w->flags & WF_RESIZE)) { x -= skin::AERO_CAP_W; out[1] = Rect(x, 0, skin::AERO_CAP_W, h); m |= 2; }
        if (!(w->flags & WF_NOMIN)) { x -= skin::AERO_CAP_W; out[0] = Rect(x, 0, skin::AERO_CAP_W, h); m |= 1; }
        return m;
    }
    int cap = imin(CAP, TITLE_H - 8);
    int gap = t.capStyle == CAP_BOX ? CAP_GAP : 4;
    int y = (TITLE_H - cap) / 2;
    int mask = 0;
    if (t.capLeft) {
        int x = CAP_MARGIN;
        out[2] = Rect(x, y, cap, cap); mask |= 4; x += cap + gap;
        if (!(w->flags & WF_NOMIN)) { out[0] = Rect(x, y, cap, cap); mask |= 1; x += cap + gap; }
        if (!(w->flags & WF_NOMAX) && (w->flags & WF_RESIZE)) { out[1] = Rect(x, y, cap, cap); mask |= 2; }
        return mask;
    }
    int x = w->frame.w - CAP_MARGIN;
    x -= cap; out[2] = Rect(x, y, cap, cap); mask |= 4;
    if (!(w->flags & WF_NOMAX) && (w->flags & WF_RESIZE)) { x -= cap + gap; out[1] = Rect(x, y, cap, cap); mask |= 2; }
    if (!(w->flags & WF_NOMIN)) { x -= cap + gap; out[0] = Rect(x, y, cap, cap); mask |= 1; }
    return mask;
}

enum Hit { HT_NONE, HT_CLIENT, HT_TITLE, HT_BTN_MIN, HT_BTN_MAX, HT_BTN_CLOSE, HT_EDGE };

int hitTest(const Window* w, int sx, int sy, int& edges) {
    edges = 0;
    Rect f = w->frame;
    int lx = sx - f.x, ly = sy - f.y;
    bool resizable = (w->flags & WF_RESIZE) && !w->maximized;
    if (resizable) {
        Rect outer = f.inset(-GRIP_OUT);
        if (!outer.contains(sx, sy)) return HT_NONE;
        int side = imax(GRIP_IN, frameOf(w) - 1);
        if (lx < side) edges |= 1;
        if (lx >= f.w - side) edges |= 2;
        if (ly < GRIP_IN) edges |= 4;
        if (ly >= f.h - side) edges |= 8;

        if ((edges & 3) && (ly < 14 || ly >= f.h - 14)) edges |= (ly < 14 ? 4 : 8);
        if ((edges & 12) && (lx < 14 || lx >= f.w - 14)) edges |= (lx < 14 ? 1 : 2);
        if (edges) return HT_EDGE;
    } else if (!f.contains(sx, sy)) return HT_NONE;
    if (w->flags & WF_DECOR) {
        if (ly < TITLE_H) {
            Rect b[3]; int m = captionButtons(w, b);
            int slack = theme().skin == SKIN_AERO ? 0 : -4;
            for (int i = 0; i < 3; ++i) if ((m & (1 << i)) && b[i].inset(slack).contains(lx, ly)) return HT_BTN_MIN + i;
            return HT_TITLE;
        }
    }
    return HT_CLIENT;
}

Window* windowAt(int sx, int sy, int* hitOut = nullptr, int* edgesOut = nullptr) {
    for (int i = g_n - 1; i >= 0; --i) {
        Window* w = g_wins[i];
        if (!w->visible || w->dead || w->minimized || w->animKind == 2 || !onCurrent(w)) continue;
        int e = 0;
        int h = hitTest(w, sx, sy, e);
        if (h != HT_NONE) {
            if (hitOut) *hitOut = h;
            if (edgesOut) *edgesOut = e;
            return w;
        }
    }
    return nullptr;
}

void paintCaptionButton(Painter& p, Window* w, int i, Rect r, bool foc, Color fg) {
    const Theme& t = theme();
    bool hov = w->hoverBtn == i, prs = w->pressBtn == i && hov;
    const char* name = i == 0 ? "minus" : i == 1 ? (w->maximized ? "copy" : "square") : "x";
    Color hot = i == 2 ? t.danger : t.accent;
    Color onHot = i == 2 ? rgb(0xFFFFFF) : t.onAccent;
    if (t.bevel) {
        // Серые выпуклые коробочки 95-го, значок всегда цветом текста окна.
        Rect in = bevel::button(p, r, t.window, prs, t);
        p.iconCentered(name, i == 1 ? 11 : 13, in, t.text);
        return;
    }
    switch (t.capStyle) {
    case CAP_ROUND: {
        float cx = r.x + r.w / 2.0f, cy = r.y + r.h / 2.0f;
        p.fillCircle(cx, cy, 12, hov ? hot : withAlpha(t.text, 26));
        p.iconCentered(name, i == 1 ? 11 : 13, r, hov ? onHot : fg);
        break;
    }
    case CAP_PLAIN:
        if (hov) p.fillRound(r, RADIUS_S, prs ? hot : (i == 2 ? hot : t.hover));
        p.iconCentered(name, i == 1 ? 12 : 15, r, hov && i == 2 ? onHot : fg);
        break;
    case CAP_DOTS: {
        static const u32 DOT[3] = { 0xF4BC3A, 0x3DBE7E, 0xE8513B };
        float cx = r.x + r.w / 2.0f, cy = r.y + r.h / 2.0f;
        Color c = foc || hov ? rgb(DOT[i]) : withAlpha(t.text, 60);
        p.fillCircle(cx, cy, 7, c);
        if (hov) p.iconCentered(name, 9, r, rgb(0x161B26));
        break;
    }
    default: {
        Color border = foc ? t.ink : t.inkSoft;
        Color bg = hov ? hot : t.window, ic = hov ? onHot : fg;
        if (hov && !prs) p.fillRound(r.offset(2, 2), 6, t.hardShadow);
        if (prs) r = r.offset(2, 2);
        p.fillRound(r, 6, bg);
        p.strokeRound(r, 6, 2, border);
        p.iconCentered(name, i == 1 ? 12 : 14, r, ic);
    }
    }
}

void paintDecor(Window* w, Painter& p) {
    const Theme& t = theme();
    const Fonts& F = fonts();
    bool foc = (g_focus == w) || (g_focus && inChain(w, g_focus));
    if (t.skin) {
        skin::Caption c;
        c.mask = captionButtons(w, c.b);
        c.hover = w->hoverBtn; c.press = w->pressBtn;
        c.title = w->title; c.icon = w->icon; c.maximized = w->maximized; c.focused = foc;
        c.w = w->frame.w; c.h = w->frame.h; c.radius = w->maximized ? 0 : w->radius; c.frame = frameOf(w);
        skin::decor(p, c);
        return;
    }

    Rect bar(0, 0, w->frame.w, TITLE_H);
    float rad = w->maximized ? 0.0f : (float)w->radius;
    if (t.bevel) {
        // Под заголовком серое поле окна, сама полоса утоплена в рамку на 4 точки
        // и идёт градиентом. Неактивное окно - серое, как и положено.
        p.fill(bar, t.window);
        Rect strip(4, 4, w->frame.w - 8, TITLE_H - 6);
        Color a = foc ? t.titleActive : t.titlebar;
        p.gradientH(strip, a, mix(a, rgb(0xFFFFFF), foc ? 70 : 50));
    } else {
        p.fillRound4(bar, rad, rad, 0, 0, foc ? t.titleActive : t.titlebar);
        if (t.material == MAT_GLASS) {
            p.fillRound4(Rect(0,0,bar.w,bar.h/2),rad,rad,0,0,rgba(0xFFFFFF, foc ? 48 : 22));
            p.hline((int)rad,1,bar.w-2*(int)rad,rgba(0xFFFFFF,130));
        }
        p.fill(Rect(0, TITLE_H - t.borderPx, w->frame.w, t.borderPx), foc ? t.ink : t.inkSoft);
    }
    Color fg = foc ? t.titleText : mix(t.titleText, t.titlebar, 110);
    Rect b[3]; int m = captionButtons(w, b);
    int left = 14, right = w->frame.w - 10;
    for (int i = 0; i < 3; ++i) if (m & (1 << i)) {
        if (t.capLeft) left = imax(left, b[i].right() + 10);
        else right = imin(right, b[i].x - 10);
    }
    if (t.titleCenter) {
        // Заголовок по центру окна, а не свободного места: иначе он прыгает
        // между окнами с разным набором кнопок.
        int tw = textWidth(F.windowTitle, w->title) + (w->icon[0] ? 28 : 0);
        int x0 = imax(left, (w->frame.w - tw) / 2);
        if (w->icon[0]) { p.icon(w->icon, 20, x0, (TITLE_H - 20) / 2); x0 += 28; }
        p.textIn(Rect(x0, 0, right - x0, TITLE_H), w->title, F.windowTitle, fg, AL_LEFT | AL_VCENTER | AL_ELLIPSIS);
    } else {
        int x = left;
        if (w->icon[0]) { p.icon(w->icon, 20, x, (TITLE_H - 20) / 2); x += 30; }
        p.textIn(Rect(x, 0, right - x, TITLE_H), w->title, F.windowTitle, fg, AL_LEFT | AL_VCENTER | AL_ELLIPSIS);
    }
    for (int i = 0; i < 3; ++i) if (m & (1 << i)) paintCaptionButton(p, w, i, b[i], foc, fg);
}

void repaintArea(Window* w, Rect area);
bool usesMaterial(const Window* w);

// Новая поверхность сначала выделяется рядом, старая отдаётся только после успеха. Раньше
// resize сначала освобождал старую: не хватило памяти на большое окно, и оно оставалось
// в панели задач, а на экране исчезало. Теперь в худшем случае окно рисуется в точках,
// а не в пикселях, или остаётся прежнего размера.
bool fitSurface(Window* w) {
    int k = densityAt(w->frame.x + w->frame.w / 2, w->frame.y + w->frame.h / 2);
    if (w->surf.px && w->surf.scale == k && w->surf.w == w->frame.w * k && w->surf.h == w->frame.h * k) return true;
    Surface fresh;
    if (!fresh.alloc(w->frame.w * k, w->frame.h * k)) {
        if (k == 1 || !fresh.alloc(w->frame.w, w->frame.h)) {
            klog::f("wm: нет памяти на окно %dx%d\n", w->frame.w, w->frame.h);
            return false;
        }
        k = 1;
    }
    fresh.scale = k;
    w->surf.release();
    w->surf = fresh;
    w->dirtyAll = true;
    return true;
}

void repaint(Window* w) {
    if (!fitSurface(w)) return;
    Rect whole(0, 0, w->frame.w, w->frame.h);
    if (w->dirtyAll) {
        w->dirtyAll = false; w->ndirty = 0;
        repaintArea(w, whole);
        return;
    }
    Rect list[Window::MAX_DIRTY];
    int n = w->ndirty;
    for (int i = 0; i < n; ++i) list[i] = w->dirty[i];
    w->ndirty = 0;
    for (int i = 0; i < n; ++i) repaintArea(w, list[i].intersect(whole));
}

void repaintArea(Window* w, Rect area) {
    if (area.empty()) return;
    Painter p(w->surf);
    p.clipRect(area);
    const Theme& t = theme();

    Color bg = w->background();
    bool glass = t.skin && usesMaterial(w);
    u32 v = premul(usesMaterial(w) && !(t.skin && (w->flags & WF_DECOR)) ? fade(bg, t.matAlpha) : bg);
    if (w->flags & WF_TRANSPARENT) v = 0;
    int k = w->surf.scale;
    for (int y = area.y * k; y < area.bottom() * k; ++y) {
        u32* r = w->surf.row(y);
        for (int x = area.x * k; x < area.right() * k; ++x) r[x] = v;
    }
    Rect c = w->clientRect();
    if (t.skin && (w->flags & WF_DECOR)) {
        // У скинов стеклянная только рамка, содержимое плотное: текст на стекле не читается.
        // Без стекла (слабая машина) рамка сплошная, иначе сквозь неё виден прошлый кадр.
        u32 chrome = glass ? 0 : premul(t.sidebar | 0xFF000000u);
        Rect solid = c.intersect(area);
        for (int y = area.y * k; y < area.bottom() * k; ++y) {
            u32* r = w->surf.row(y);
            bool inside = y >= solid.y * k && y < solid.bottom() * k;
            for (int x = area.x * k; x < area.right() * k; ++x)
                if (!inside || x < solid.x * k || x >= solid.right() * k) r[x] = chrome;
        }
    }
    if (w->flags & WF_DECOR) paintDecor(w, p);
    Painter::State st = p.save();
    p.clipRect(c);
    p.translate(c.x, c.y);
    {
        appguard::Scope guard(w);
        if (appguard::oopsArmed(w)) *reinterpret_cast<volatile int*>(8) = 1;   // проверка "oops окно"
        w->paint(p);
    }
    p.restore(st);

    if (!(w->flags & WF_TRANSPARENT)) {
        bool foc = (g_focus == w) || (g_focus && inChain(w, g_focus)) || (w->flags & (WF_POPUP | WF_SHELL));
        float rad = w->maximized ? 0.0f : (float)w->radius;
        bool fullscreen = w->frame.x <= 0 && w->frame.y <= 0 && w->frame.w >= g_W && w->frame.h >= g_H;
        if (t.bevel && (w->flags & (WF_DECOR | WF_POPUP | WF_MENU)) && !fullscreen)
            bevel::raised(p, Rect(0, 0, w->frame.w, w->frame.h), t);
        else if (t.skin) { if (!w->maximized && !fullscreen && !(w->flags & WF_SHELL)) skin::outline(p, w->frame.w, w->frame.h, rad, foc, (w->flags & WF_DECOR) != 0); }
        else if (!w->maximized && !fullscreen && !(w->flags & WF_NOSHADOW && w->flags & WF_SHELL))
            p.strokeRound(Rect(0, 0, w->frame.w, w->frame.h), rad, 2.0f, foc ? t.ink : t.inkSoft);
    }
    wm::damage(area.offset(w->frame.x + w->animDx, w->frame.y + w->animDy));
}

// Какие окна лежат на подложке темы. Рабочий стол и прозрачные окна сами
// решают, что у них видно, а полноэкранным программам подложка только мешает.
bool usesMaterial(const Window* w) {
    if (!g_mica || theme().material == MAT_NONE || g_lowPower) return false;
    if (w->flags & (WF_TRANSPARENT | WF_DESKTOP)) return false;
    if (w->solidBg) return false;
    return (w->flags & (WF_DECOR | WF_POPUP | WF_SHELL)) != 0;
}

bool g_frozen = false;

// Логические точки в пиксели внутри кадра монитора.
inline Rect toPixels(const Target& t, Rect r) {
    return Rect((r.x - t.logical.x) * t.k, (r.y - t.logical.y) * t.k, r.w * t.k, r.h * t.k);
}

// Окно рисует всё своими точками, поэтому строки можно копировать без смешивания.
bool opaqueSurface(const Window* w) {
    return !(w->flags & WF_TRANSPARENT) && !usesMaterial(w) && alphaOf(w->background()) == 255;
}

// Подложка темы (стекло, дерево) готова и совпадает с кадром по размеру.
bool micaReady() { return g_mica && g_mica->px && g_mica->w == g_back.w && g_mica->h == g_back.h; }

// Через окно ничего не видно: что под ним, рисовать незачем. Поверхность меньше окна бывает
// на кадр при изменении размера, и тогда в её пустых полосах остался бы старый кадр.
// Окно со стеклом закрывает нижнее только поверх готовой подложки: без неё полупрозрачный
// фон смешивался с прошлым кадром, и анимация оставляла копии окна лесенкой.
bool hidesBelow(const Window* w) {
    if (w->warping || w->fx || w->opacity != 255 || (w->flags & WF_TRANSPARENT) || !w->surf.px) return false;
    if (w->surf.w < w->frame.w * w->surf.scale || w->surf.h < w->frame.h * w->surf.scale) return false;
    if (usesMaterial(w)) return micaReady();
    return alphaOf(w->background()) == 255;
}

constexpr int MAX_PIECES = 16;
Region<MAX_PIECES> g_visible[par::MAX_SLOTS][MAX_WIN];

// Куда рисовать: кадр монитора, его обои и подложка, без знания об окнах.
LayerTarget layerTarget(const Target& t) {
    LayerTarget lt;
    lt.back = t.back; lt.wall = t.wall; lt.mica = t.mica;
    lt.hasWall = t.hasWall; lt.hasMica = t.hasMica;
    lt.logical = t.logical; lt.k = t.k;
    return lt;
}

struct CpuSink {
    LayerTarget target;
    void operator()(const Layer* l, int n) const { cpu::run(target, l, n); }
};
constexpr int MAX_LAYERS = 256;
LayerList<MAX_LAYERS, CpuSink> g_layers[par::MAX_SLOTS];

// Стекло настоящее, а не заранее размытые обои: под рамкой видно соседние окна.
bool liveGlass(const Window* w) {
    return theme().skin && theme().material == MAT_GLASS && usesMaterial(w) && !w->warping && !w->fx && w->surf.px;
}

// Стеклянные части окна на экране: у обычного окна рамка с заголовком, у панелей и меню всё.
int glassRects(const Window* w, Rect* out) {
    Rect f = animFrame(w);
    if (!(w->flags & WF_DECOR)) { out[0] = f; return 1; }
    int b = frameOf(w), n = 0;
    out[n++] = Rect(f.x, f.y, f.w, TITLE_H);
    if (b) {
        out[n++] = Rect(f.x, f.y + TITLE_H, b, f.h - TITLE_H - b);
        out[n++] = Rect(f.right() - b, f.y + TITLE_H, b, f.h - TITLE_H - b);
        out[n++] = Rect(f.x, f.bottom() - b, f.w, b);
    }
    return n;
}

// Черновики стекла, у каждого ядра свои. Растут по мере надобности и не отдаются.
struct GlassScratch { u32* px = nullptr; u64 cap = 0; };
GlassScratch g_glass[par::MAX_SLOTS];

u32* glassBuffer(int slot, u64 need) {
    GlassScratch& g = g_glass[slot];
    if (g.cap >= need) return g.px;
    if (g.px) freeBytes(g.px);
    g.px = static_cast<u32*>(allocBytes(need * 4));
    g.cap = g.px ? need : 0;
    return g.px;
}

// Тень и окно одним куском. pane - готовое стекло под этим куском, без него окно со стеклом
// ложится на заранее размытые обои.
int windowLayers(Layer* out, const Target& t, Window* w, Rect piece, u32 shadowColor, bool withShadow) {
    Rect fr = animFrame(w);
    int n = 0;
    Rect sh = withShadow ? shadowRect(w, fr) : Rect(), sv = sh.intersect(piece);
    if (!sv.empty()) {
        Layer& l = out[n++];
        l = Layer();
        l.kind = LAYER_SHADOW;
        l.clip = toPixels(t, sv);
        l.radius = imin(w->radius * t.k, MAX_R);
        int s = softOf(w);
        if (s) {
            l.frame = toPixels(t, sh.inset(s));
            l.soft = s * t.k;
            l.color = premul(theme().shadowTint);
            if (hidesBelow(w)) l.hole = toPixels(t, fr.inset(w->radius));
        } else {
            l.frame = toPixels(t, sh);
            l.color = shadowColor;
        }
        if (w->opacity != 255) l.color = scalePx(l.color, w->opacity + (w->opacity >> 7));
    }
    Rect v = fr.intersect(piece);
    if (v.empty()) return n;
    Layer& l = out[n++];
    l = Layer();
    l.clip = toPixels(t, v);
    l.surf = &w->surf;
    l.opacity = w->opacity;
    if (w->fx) {
        l.kind = LAYER_FX;
        l.fx = w->fx;
        l.fxTime = w->fxTime;
        l.frame = toPixels(t, w->frame);
    } else if (w->warping) {
        l.kind = LAYER_WARP;
        l.warp = &w->warp;
    } else {
        l.kind = LAYER_WINDOW;
        l.frame = toPixels(t, fr);
        l.radius = w->maximized ? 0 : imin(w->radius * t.k, MAX_R);
        l.opaque = opaqueSurface(w);
        l.material = usesMaterial(w);
    }
    return n;
}

// Собирает в черновик всё, что лежит под окном ord[at], в пределах want, и размывает.
// Стекло нижних окон рисуется упрощённо, по размытым обоям: стекло сквозь стекло на глаз
// от честного не отличить, а считать его пришлось бы заново на каждое окно в стопке.
bool preparePane(liquid::Pane& pane, const Target& t, const int* ord, int at, Rect wantPx, int slot, u32 shadowColor) {
    Rect monitor(0, 0, t.logical.w * t.k, t.logical.h * t.k);
    pane.area = liquid::paneArea(wantPx, monitor, t.k);
    pane.cell = liquid::CELL * t.k;
    u64 big = (u64)pane.area.w * (u64)pane.area.h, small = (u64)liquid::lowSize(pane.area, t.k);
    u32* mem = glassBuffer(slot, big + 2 * small);
    if (!mem) return false;
    pane.raw.w = monitor.w; pane.raw.h = monitor.h;
    pane.raw.stride = pane.area.w; pane.raw.scale = t.k;
    pane.raw.px = mem - (i64)pane.area.y * pane.area.w - pane.area.x;
    pane.low = mem + big; pane.tmp = pane.low + small;

    LayerTarget lt = layerTarget(t);
    lt.back = pane.raw;
    Rect look(t.logical.x + pane.area.x / t.k, t.logical.y + pane.area.y / t.k,
              (pane.area.w + t.k - 1) / t.k, (pane.area.h + t.k - 1) / t.k);
    look = look.intersect(t.logical);
    int from = 0;
    bool covered = false;
    for (int o = at - 1; o >= 0 && !covered; --o) {
        Window* w = g_wins[ord[o]];
        if (!shown(w) || !hidesBelow(w)) continue;
        if (animFrame(w).inset(w->maximized ? 0 : w->radius).intersect(look) == look) { from = o; covered = true; }
    }
    Layer ls[2];
    if (!covered) {
        ls[0].kind = LAYER_WALL;
        ls[0].clip = pane.area;
        ls[0].color = premul(rgb(0x1A2030));
        cpu::run(lt, ls, 1);
    }
    for (int o = from; o < at; ++o) {
        Window* w = g_wins[ord[o]];
        if (!shown(w) || !w->surf.px) continue;
        cpu::run(lt, ls, windowLayers(ls, t, w, look, shadowColor, true));
    }
    liquid::prepare(pane, skin::glassLook());
    return true;
}

// Стеклянный кусок окна полосами: черновик тогда маленький и не вылетает из кэша.
void composeGlass(Target& t, const int* ord, int at, Rect piece, int slot, u32 shadowColor) {
    constexpr int STRIPE = 96;
    Window* w = g_wins[ord[at]];
    for (int y = piece.y; y < piece.bottom(); y += STRIPE) {
        Rect part(piece.x, y, piece.w, imin(STRIPE, piece.bottom() - y));
        Layer ls[2];
        int n = windowLayers(ls, t, w, part, shadowColor, false);
        if (!n) continue;
        liquid::Pane pane;
        if (w->surf.scale == t.k && preparePane(pane, t, ord, at, ls[0].clip, slot, shadowColor)) {
            ls[0].pane = &pane;
            ls[0].look = &skin::glassLook();
        }
        cpu::run(layerTarget(t), ls, n);
    }
}

void addWindowLayers(LayerList<MAX_LAYERS, CpuSink>& list, Target& t, const int* ord, int at, Rect piece, u32 shadowColor, int slot) {
    Window* w = g_wins[ord[at]];
    Layer ls[2];
    if (!liveGlass(w)) {
        int n = windowLayers(ls, t, w, piece, shadowColor, true);
        for (int i = 0; i < n; ++i) list.add(ls[i]);
        return;
    }
    int n = windowLayers(ls, t, w, piece, shadowColor, true);
    if (n && ls[0].kind == LAYER_SHADOW) list.add(ls[0]);
    if (w->flags & WF_DECOR) {
        Rect solid = w->clientRect().offset(animFrame(w).x, animFrame(w).y).intersect(piece);
        if (!solid.empty()) for (int i = 0, m = windowLayers(ls, t, w, solid, shadowColor, false); i < m; ++i) list.add(ls[i]);
    }
    Rect glass[4];
    int ng = glassRects(w, glass);
    for (int i = 0; i < ng; ++i) {
        Rect g = glass[i].intersect(piece);
        if (g.empty()) continue;
        list.flush();
        composeGlass(t, ord, at, g, slot, shadowColor);
    }
}

// Стекло видит вокруг себя дальше собственного края: если рядом что-то изменилось,
// перерисовать надо и ближнюю полосу стекла.
void spreadGlassDamage() {
    if (!theme().skin || g_lowPower) return;
    DamageList<MAX_DAMAGE> was = g_damage;
    for (int i = 0; i < g_n; ++i) {
        const Window* w = g_wins[i];
        if (!shown(w) || !liveGlass(w)) continue;
        Rect glass[4];
        int n = glassRects(w, glass);
        for (int g = 0; g < n; ++g)
            for (int d = 0; d < was.count; ++d)
                if (was.rects[d].intersect(glass[g]) != glass[g]) g_damage.add(was.rects[d].inset(-liquid::REACH).intersect(glass[g]));
    }
}

// Сверху вниз выясняем, что от каждого окна реально видно, потом снизу вверх складываем
// в список слоёв только эти куски. Рисует список бэкенд.
void composeBase(Target& t, Rect D, int slot) {
    D = D.intersect(t.logical);
    if (D.empty()) return;
    Region<MAX_PIECES> left;
    left.set(D);
    Region<MAX_PIECES>* visible = g_visible[slot];
    // Окно в эффекте закрытия рисуется поверх всех: после закрытия наверх поднимается
    // соседнее окно, и осколки иначе падали бы под него.
    int ord[MAX_WIN], n = 0;
    for (int i = 0; i < g_n; ++i) if (!g_wins[i]->fx) ord[n++] = i;
    for (int i = 0; i < g_n; ++i) if (g_wins[i]->fx) ord[n++] = i;
    for (int o = g_n - 1; o >= 0; --o) {
        int i = ord[o];
        Window* w = g_wins[i];
        visible[i].clear();
        if (!shown(w) || !w->surf.px) continue;
        Rect fr = animFrame(w);
        left.intersectInto(visible[i], fr.unite(shadowRect(w, fr)));
        if (!hidesBelow(w)) continue;
        // Скруглённые углы прозрачны, поэтому вырезаем крест, а не весь прямоугольник.
        int r = w->maximized ? 0 : w->radius + 1;
        if (r > 0) {
            left.subtract(Rect(fr.x, fr.y + r, fr.w, fr.h - 2 * r));
            left.subtract(Rect(fr.x + r, fr.y, fr.w - 2 * r, fr.h));
        } else {
            left.subtract(fr);
        }
    }
    auto& list = g_layers[slot];
    list.sink.target = layerTarget(t);
    list.count = 0;
    u32 wallColor = premul(rgb(0x1A2030));
    for (int i = 0; i < left.count; ++i) {
        Layer l;
        l.kind = LAYER_WALL;
        l.clip = toPixels(t, left.rects[i]);
        l.color = wallColor;
        list.add(l);
    }
    u32 shadowColor = premul(theme().hardShadow);
    for (int o = 0; o < g_n; ++o) {
        int i = ord[o];
        const auto& pieces = visible[i];
        for (int k = 0; k < pieces.count; ++k) addWindowLayers(list, t, ord, o, pieces.rects[k], shadowColor, slot);
    }
    list.flush();
}

void composeOverlays(Target& t, Rect D);

// Полоса кадра меньше этого быстрее соберётся одним ядром: будить помощников дороже.
constexpr i64 PARALLEL_PIXELS = 400000;

struct StripJob { Target* target; Rect area; int pieces; };

Rect stripOf(Rect r, int piece, int pieces) {
    int y0 = r.y + r.h * piece / pieces, y1 = r.y + r.h * (piece + 1) / pieces;
    return Rect(r.x, y0, r.w, y1 - y0);
}

void composeStrip(int piece, int worker, void* context) {
    auto* job = static_cast<StripJob*>(context);
    Rect strip = stripOf(job->area, piece, job->pieces);
    if (!strip.empty()) composeBase(*job->target, strip, worker);
}

void presentTarget(const Target& t, Rect D) {
    Rect px = toPixels(t, D);
    fb::presentRect((u64)(px.x + t.px), (u64)(px.y + t.py), (u64)px.w, (u64)px.h);
}

void presentStrip(int piece, int, void* context) {
    auto* job = static_cast<StripJob*>(context);
    Rect strip = stripOf(job->area, piece, job->pieces);
    if (!strip.empty()) presentTarget(*job->target, strip);
}

void streamCopy(volatile u32* dst, const u32* src, u64 n) { blit::streamRow(dst, src, n); }
void halveCopy(volatile u32* dst, const u32* row0, const u32* row1, u64 n) { blit::halveRow(dst, row0, row1, n); }

void composeWindows(Target& t, Rect D) {
    StripJob job{ &t, D, par::pieces() };
    if ((i64)D.w * D.h * t.k * t.k >= PARALLEL_PIXELS) par::run(composeStrip, &job, job.pieces);
    else composeBase(t, D, 0);
}

void outputRect(Target& t, Rect D) {
    StripJob job{ &t, D, par::pieces() };
    if ((i64)D.w * D.h * t.k * t.k >= PARALLEL_PIXELS) par::run(presentStrip, &job, job.pieces);
    else presentTarget(t, D);
}

// Запасной кадр отстаёт на один переворот: сначала дописываю то, что менялось в прошлый раз.
void flushTarget(Target& t) {
    DamageList<MAX_DAMAGE> now;
    for (int i = 0; i < g_damage.count; ++i) now.add(g_damage.rects[i].intersect(t.logical));
    if (!now.count) return;
    if (fb::flipEnabled()) {
        for (int i = 0; i < t.flipped.count; ++i) outputRect(t, t.flipped.rects[i]);
        t.flipped = now;
    }
    for (int i = 0; i < now.count; ++i) outputRect(t, now.rects[i]);
}

void flushSpecks();

// Разбивка кадра для bench: такты процессора на сборку слоёв и на вывод в видеопамять.
u64 g_tscCompose = 0, g_tscOutput = 0;
inline u64 tsc() { u32 lo, hi; asm volatile("rdtsc" : "=a"(lo), "=d"(hi)); return ((u64)hi << 32) | lo; }

Rect cursorRectAt(int x, int y);

Painter screenPainter(Target& t) {
    Painter p(t.back);
    p.translate(-t.logical.x, -t.logical.y);
    return p;
}

// Зима (winter.hpp): мелкие куски под снежинками идут своим списком, мимо g_damage. Там
// их склеило бы в прямоугольник на весь экран, и каждый кадр собирался бы целиком.
constexpr int MAX_SPECKS = 4096;
Rect g_specks[2][MAX_SPECKS];       // этот кадр и прошлый: запасному кадру нужны оба
int g_nSpecks[2] = { 0, 0 };
int g_speckNow = 0;
bool g_winterFrame = false;

bool insideDamage(const Rect& r) {
    for (int i = 0; i < g_damage.count; ++i) if (r.intersect(g_damage.rects[i]) == r) return true;
    return false;
}

bool g_fpsCounter = false;
constexpr int FPS_W = 64, FPS_H = 30, FPS_MARGIN = 10;
Rect fpsRect(const Target& t) { return Rect(t.logical.right() - FPS_W - FPS_MARGIN, t.logical.y + FPS_MARGIN, FPS_W, FPS_H); }

void takeSpecks() {
    g_speckNow ^= 1;
    int& n = g_nSpecks[g_speckNow];
    n = 0;
    if (!winter::active()) return;
    const Rect* list = nullptr;
    int count = winter::collect(list);
    // Курсор, подсказки и след лежат выше снега: задела снежинка - перерисовать целиком.
    Rect over[5 + fb::MAX_OUTPUTS];
    int m = 0;
    if (!g_cursorHidden && !cursorOnCard()) over[m++] = g_cursorRect;
    if (g_dragOn) over[m++] = g_dragRect;
    if (g_launchIcon[0]) over[m++] = g_launchRect;
    if (!g_snapPreview.empty()) over[m++] = g_snapPreview;
    if (g_trail.style != trail::NONE) over[m++] = g_trail.lastBounds;
    for (int i = 0; g_fpsCounter && i < g_targets; ++i) over[m++] = fpsRect(g_target[i]);
    for (int k = 0; k < m; ++k)
        for (int i = 0; i < count; ++i) if (list[i].intersects(over[k])) { wm::damage(over[k]); break; }
    for (int i = 0; i < count && n < MAX_SPECKS; ++i) if (!insideDamage(list[i])) g_specks[g_speckNow][n++] = list[i];
}

void composeSpecks(Target& t) {
    for (int i = 0; i < g_nSpecks[g_speckNow]; ++i) {
        Rect r = g_specks[g_speckNow][i].intersect(t.logical);
        if (r.empty()) continue;
        composeBase(t, r, 0);
        Painter p = screenPainter(t);
        p.clipRect(r);
        winter::paintFixed(p, r);
    }
}

void flushDamage() {
    if (par::slots() == 1 && smp::count() > 1) par::start();
    u64 t0 = tsc();
    takeSpecks();
    bool snow = winter::active();
    u64 winterCost = tsc() - t0;
    g_winterFrame = false;
    spreadGlassDamage();
    for (int n = 0; n < g_targets; ++n) {
        Target& t = g_target[n];
        for (int i = 0; i < g_damage.count; ++i) {
            Rect D = g_damage.rects[i].intersect(t.logical);
            if (D.empty()) continue;
            composeWindows(t, D);
            if (!snow) { composeOverlays(t, D); continue; }
            Painter p = screenPainter(t);
            p.clipRect(D);
            winter::paintFixed(p, D);
        }
        if (!snow) continue;
        u64 s0 = tsc();
        composeSpecks(t);
        Painter p = screenPainter(t);
        winter::paintFlying(p);
        winterCost += tsc() - s0;
        for (int i = 0; i < g_damage.count; ++i) composeOverlays(t, g_damage.rects[i].intersect(t.logical));
    }
    u64 t1 = tsc();
    for (int n = 0; n < g_targets; ++n) flushTarget(g_target[n]);
    u64 t2 = tsc();
    flushSpecks();
    if (snow) winter::frameCost(winterCost + tsc() - t2, tsc());
    g_damage.clear();
    fb::frameDone();
    g_tscCompose += t1 - t0;
    g_tscOutput += tsc() - t1;
}

void flushSpecks() {
    for (int list = fb::flipEnabled() ? 0 : 1; list < 2; ++list) {
        int which = list ? g_speckNow : g_speckNow ^ 1;
        for (int i = 0; i < g_nSpecks[which]; ++i)
            for (int n = 0; n < g_targets; ++n) {
                Rect r = g_specks[which][i].intersect(g_target[n].logical);
                if (!r.empty()) presentTarget(g_target[n], r);
            }
    }
}

bool g_hwCursorWanted = false;
int g_hwKind = -1, g_hwX = 0, g_hwY = 0;
bool g_hwHidden = false;
constexpr int CURSOR_HOT = 32;   // точка курсора внутри картинки, в логических точках

bool cursorOnCard() {
    if (!g_hwCursorWanted || !fb::cursorOps()) return false;
    int x, y, head;
    for (int i = 0; i < fb::outputCount(); ++i) {
        if (!fb::output(i)->config.enabled) continue;
        if (!fb::outputPoint(i, 0, 0, x, y, head)) return false;
    }
    return true;
}

void uploadCursor(const fb::CursorOps& ops, int kind) {
    Surface s;
    if (!s.alloc(ops.side, ops.side)) return;
    for (int i = 0; i < fb::outputCount(); ++i) {
        int x, y, head;
        if (!fb::outputPoint(i, 0, 0, x, y, head)) continue;
        int k = fb::outputPixels(i).k;
        s.scale = k;
        for (int row = 0; row < s.h; ++row) for (int col = 0; col < s.w; ++col) s.row(row)[col] = 0;
        const Image* img = g_cursors[kind][k > 1 ? 1 : 0] ? g_cursors[kind][k > 1 ? 1 : 0] : g_cursors[CUR_ARROW][k > 1 ? 1 : 0];
        Painter p(s);
        if (img) p.imageAtHotspot(img, CURSOR_HOT, CURSOR_HOT);
        ops.image(head, s.px);
    }
    s.release();
}

// Курсор живёт на канале карты и в кадр не попадает: всё общение с ней здесь, раз за шаг.
void syncCursorOnCard() {
    if (!cursorOnCard()) return;
    const fb::CursorOps& ops = *fb::cursorOps();
    int kind = g_cursorOverride >= 0 ? g_cursorOverride : g_cursorKind;
    if (kind != g_hwKind) { g_hwKind = kind; uploadCursor(ops, kind); }
    if (g_mx == g_hwX && g_my == g_hwY && g_cursorHidden == g_hwHidden) return;
    g_hwX = g_mx; g_hwY = g_my; g_hwHidden = g_cursorHidden;
    for (int i = 0; i < fb::outputCount(); ++i) {
        int x, y, head;
        if (!fb::outputPoint(i, g_mx, g_my, x, y, head)) continue;
        int hot = CURSOR_HOT * fb::outputPixels(i).k;
        if (g_cursorHidden) ops.point(head, -ops.side, -ops.side);
        else ops.point(head, x - hot, y - hot);
    }
}

Window* g_planeWindow = nullptr;
int g_planeHead = -1;
bool g_planesOn = false;

bool planeUnobscured(Window* w, Rect screen) {
    bool above = false;
    for (int i = 0; i < g_n; ++i) {
        if (g_wins[i] == w) { above = true; continue; }
        if (above && shown(g_wins[i]) && footprint(g_wins[i]).intersects(screen)) return false;
    }
    return above;
}

void dropPlane() {
    if (!g_planeWindow) return;
    if (fb::planeOps()) fb::planeOps()->hide(g_planeHead);
    Window* w = g_planeWindow;
    g_planeWindow = nullptr;
    if (!w->dead) w->invalidate();
}

// Окно с плоскостью нельзя просто оставить: всплывшее меню оказалось бы под видео.
void checkPlane() {
    Window* w = g_planeWindow;
    if (!w) return;
    if (w->dead || !shown(w) || w->minimized || w->animKind || !planeUnobscured(w, w->frame)) dropPlane();
}

void composeOverlays(Target& target, Rect D) {
    if (D.empty()) return;
    Painter bp(target.back);
    bp.clipRect(D.offset(-target.logical.x, -target.logical.y));
    bp.translate(-target.logical.x, -target.logical.y);
    const Theme& t = theme();
    if (!g_snapPreview.empty() && g_snapPreview.intersects(D)) {
        Rect r = g_snapPreview.inset(10);
        bp.fillRound(r.offset(6, 6), 12, withAlpha(t.hardShadow, 160));
        bp.fillRound(r, 12, withAlpha(t.accent, 90));
        bp.strokeRound(r, 12, 3, t.ink);
    }

    if (g_dragOn && g_dragRect.intersects(D)) {
        Rect r = g_dragRect;
        const Fonts& F = fonts();
        bp.fillRound(r.offset(4, 4), RADIUS_S, withAlpha(t.hardShadow, 200));
        bp.fillRound(r, RADIUS_S, t.card);
        bp.strokeRound(r, RADIUS_S, 2, t.ink);
        bp.icon(g_drag.icon[0] ? g_drag.icon : "file", 20, r.x + 8, r.y + (r.h - 20) / 2, t.text);
        bp.textIn(Rect(r.x + 34, r.y, r.w - 40 - 26, r.h), g_drag.label, F.bodyMed, t.text, AL_LEFT | AL_VCENTER | AL_ELLIPSIS);

        Rect b(r.right() - 26, r.y + (r.h - 20) / 2, 20, 20);
        Color bc = g_dragEffect == DROP_NONE ? t.danger : g_dragEffect == DROP_COPY ? t.success : t.accent;
        bp.fillRound(b, 10, bc);
        bp.strokeRound(b, 10, 2, t.ink);
        bp.iconCentered(g_dragEffect == DROP_NONE ? "x" : g_dragEffect == DROP_COPY ? "plus" : g_dragEffect == DROP_OPEN ? "arrow-up" : "arrow-right", 14, b, rgb(0x161B26));
    }

    if (g_fpsCounter) {
        Rect r = fpsRect(target);
        if (r.intersects(D)) {
            char text[12];
            int value = g_fps, n = 0;
            char digits[8];
            do { digits[n++] = (char)('0' + value % 10); value /= 10; } while (value && n < 7);
            int k = 0;
            while (n) text[k++] = digits[--n];
            text[k] = 0;
            bp.fillRound(r, 8, rgba(0x10141C, 200));
            bp.textIn(r, text, fonts().bodySemi, rgb(0x7DE38D), AL_CENTER | AL_VCENTER);
        }
    }

    if (g_trail.style != trail::NONE && !g_cursorHidden && g_trail.lastBounds.intersects(D)) {
        auto disc = [](void* ctx, float x, float y, float r, Color c) {
            int ir = imax(1, iround(r));
            static_cast<Painter*>(ctx)->fillRound(Rect(iround(x) - ir, iround(y) - ir, 2 * ir, 2 * ir), ir, c);
        };
        trail::draw(g_trail, g_trailNow, t.accent, disc, &bp);
    }

    if (g_launchIcon[0] && !g_cursorHidden && g_launchRect.intersects(D)) {
        constexpr int SZ = 24;
        bp.icon(g_launchIcon, SZ, g_launchRect.x, g_launchRect.y + launchfx::BOUNCE_H - launchfx::bounce(g_launchNow - g_launchStart));
    }

    if (!g_cursorHidden && !cursorOnCard() && g_cursorRect.intersects(D)) {
        int k = g_cursorOverride >= 0 ? g_cursorOverride : g_cursorKind;
        int size = target.k > 1 ? 1 : 0;
        const Image* img = g_cursors[k][size] ? g_cursors[k][size] : g_cursors[CUR_ARROW][size];
        if (img) bp.imageAtHotspot(img, g_mx, g_my);
        else {
            bp.fill(Rect(g_mx, g_my, 2, 12), rgb(0xFFFFFF));
        }
    }
}

Rect cursorRectAt(int x, int y) { return Rect(x - g_cursorSize, y - g_cursorSize, g_cursorSize * 2 + 16, g_cursorSize * 2 + 16); }

void moveCursor(int x, int y) {
    x = iclamp(x, 0, g_W - 1);
    y = iclamp(y, 0, g_H - 1);
    fb::constrainPointer(x, y);
    if (x == g_mx && y == g_my) return;
    if (!cursorOnCard()) wm::damage(g_cursorRect);
    g_mx = x; g_my = y;
    g_cursorRect = cursorRectAt(x, y);
    if (!cursorOnCard()) wm::damage(g_cursorRect);
    trail::push(g_trail, x, y, wm::nowMs(), theme().accent);
}

// След курсора тает сам: пока он виден, его место перерисовывается каждый кадр.
void tickTrail() {
    if (g_trail.style == trail::NONE) return;
    g_trailNow = wm::nowMs();
    Rect now = trail::bounds(g_trail, g_trailNow);
    if (now.empty() && g_trail.lastBounds.empty()) return;
    wm::damage(g_trail.lastBounds);
    wm::damage(now);
    g_trail.lastBounds = now;
}

// Иконка запуска стоит справа снизу от курсора и прыгает: её место перерисовывается каждый кадр.
// У края экрана (курсор на панели снизу) иконка переходит на другую сторону курсора.
Rect launchRectAt(int x, int y) {
    constexpr int W = 24, H = 24 + launchfx::BOUNCE_H;
    int rx = x + 16 + W <= g_W ? x + 16 : x - 8 - W;
    int ry = y + 14 + H <= g_H ? y + 14 : y - 8 - H;
    return Rect(rx, ry, W, H);
}

void tickLaunch() {
    if (!g_launchIcon[0]) return;
    g_launchNow = wm::nowMs();
    if (g_launchNow - g_launchStart >= launchfx::TIMEOUT_MS) { wm::stopLaunchFeedback(); return; }
    wm::damage(g_launchRect);
    g_launchRect = launchRectAt(g_mx, g_my);
    wm::damage(g_launchRect);
}

void setCursorKind(int k) {
    if (k == g_cursorKind) return;
    g_cursorKind = k;
    wm::damage(g_cursorRect);
}

// Щипок пальцами приходит в окна как Ctrl+колесо: масштаб так понимают все программы.
u8 g_forceMods = 0;

MouseEvent mkEvent(Window* w, int type, int button, int wheel, int clicks) {
    Rect c = w->clientRect();
    MouseEvent e;
    e.type = type;
    e.x = g_mx - w->frame.x - c.x;
    e.y = g_my - w->frame.y - c.y;
    e.button = button;
    e.buttons = g_buttons;
    e.wheel = wheel;
    e.clicks = clicks;
    e.mods = keyboard::mods() | g_forceMods;
    return e;
}

int cursorForEdges(int e) {
    if ((e & 5) == 5 || (e & 10) == 10) return CUR_NWSE;
    if ((e & 6) == 6 || (e & 9) == 9) return CUR_NESW;
    if (e & 3) return CUR_EW;
    if (e & 12) return CUR_NS;
    return CUR_ARROW;
}

void setHoverBtn(Window* w, int b) {
    if (w->hoverBtn == b) return;
    w->hoverBtn = b;
    w->invalidate(Rect(-FRAME_B, -TITLE_H, w->frame.w, TITLE_H));
}

void updateHover() {
    if (g_op != OP_NONE) return;
    int hit = HT_NONE, edges = 0;
    Window* w = g_capture ? g_capture : windowAt(g_mx, g_my, &hit, &edges);
    if (g_capture) hit = HT_CLIENT;
    if (g_hover && g_hover != w) {
        if (!g_hover->dead) {
            setHoverBtn(g_hover, -1);
            { appguard::Scope guard(g_hover); g_hover->onMouse(mkEvent(g_hover, MOUSE_LEAVE, 0, 0, 0)); }
        }
    }
    g_hover = w;
    if (!w) { setCursorKind(CUR_ARROW); return; }

    bool blocked = modalChildOf(w) != nullptr;
    if (hit == HT_BTN_MIN || hit == HT_BTN_MAX || hit == HT_BTN_CLOSE) setHoverBtn(w, blocked ? -1 : hit - HT_BTN_MIN);
    else setHoverBtn(w, -1);
    if (hit == HT_EDGE) { setCursorKind(cursorForEdges(edges)); return; }
    if (hit == HT_CLIENT && !blocked) {
        MouseEvent e = mkEvent(w, MOUSE_MOVE, 0, 0, 0);
        { appguard::Scope guard(w); w->onMouse(e); }
        if (!w->dead) setCursorKind(w->cursorAt(e.x, e.y));
        return;
    }
    setCursorKind(CUR_ARROW);
}

// Окно само сменило указатель (программа Linux), мышь стоит: перечитать вид.
void refreshHoverCursor(Window* w) {
    if (g_op != OP_NONE || g_hover != w || !w || w->dead || modalChildOf(w)) return;
    MouseEvent e = mkEvent(w, MOUSE_MOVE, 0, 0, 0);
    Rect c = w->clientRect();
    if (e.x < 0 || e.y < 0 || e.x >= c.w || e.y >= c.h) return;
    setCursorKind(w->cursorAt(e.x, e.y));
}

void beginOp(Window* w, int op, int edges) {
    g_op = op; g_opWin = w; g_opEdges = edges;
    g_opStart = w->frame;
    g_opMX = g_mx; g_opMY = g_my;
    g_opDX = g_mx - w->frame.x; g_opDY = g_my - w->frame.y;
    g_opMoved = false;
    if (op == OP_RESIZE) g_cursorOverride = cursorForEdges(edges);
}

void setSnapPreview(Rect r, int side) {
    if (r == g_snapPreview && side == g_snapSide) return;
    wm::damage(g_snapPreview);
    g_snapPreview = r; g_snapSide = side;
    wm::damage(g_snapPreview);
}

int sideOfZone(int zone) {
    switch (zone) {
        case SNAP_LEFT: return -1;
        case SNAP_RIGHT: return 1;
        case SNAP_TOP_LEFT: return 2;
        case SNAP_TOP_RIGHT: return 3;
        case SNAP_BOTTOM_LEFT: return 4;
        default: return 5;
    }
}

SnapArea snapAreaAt(const Rect& wa) {
    SnapArea a{ wa.x, wa.y, wa.right(), true, true, true, wa.bottom() };
    const auto* o = fb::output(fb::outputAt(g_mx, g_my));
    if (!o) return a;
    const auto& c = o->config;
    a.outerLeft = fb::outputAt(c.x - 1, g_my) < 0;
    a.outerRight = fb::outputAt(c.x + c.width, g_my) < 0;
    a.outerTop = fb::outputAt(g_mx, c.y - 1) < 0;
    return a;
}

constexpr int MAX_MAGNETS = 32;

// Обычные видимые окна этого стола: панели и меню пазов не дают.
int magnetTargets(const Window* moving, Rect* out) {
    int n = 0;
    for (int i = 0; i < g_n && n < MAX_MAGNETS; ++i) {
        const Window* w = g_wins[i];
        if (w == moving || !shown(w) || w->minimized || w->maximized || !(w->flags & WF_DECOR) || (w->flags & (WF_SHELL | WF_POPUP))) continue;
        out[n++] = w->frame;
    }
    return n;
}

void updateOp() {
    Window* w = g_opWin;
    if (!w || w->dead) { g_op = OP_NONE; return; }
    // Границы берутся с монитора под курсором: окно едет за ним через стык экранов.
    Rect wa = wm::pointerArea();
    if (g_op == OP_MOVE) {
        if (!g_opMoved && (imax(g_mx - g_opMX, g_opMX - g_mx) + imax(g_my - g_opMY, g_opMY - g_my)) < 4) return;
        g_opMoved = true;
        if (w->maximized || w->snapped) {
            Rect r = w->restoreFrame.empty() ? Rect(0, 0, 900, 600) : w->restoreFrame;
            int frac = g_opDX * 1000 / imax(1, w->frame.w);
            w->maximized = false; w->snapped = 0;
            w->radius = RADIUS;
            g_opDX = r.w * frac / 1000;
            g_opDY = imin(g_opDY, TITLE_H / 2);
            w->setFrame(Rect(g_mx - g_opDX, g_my - g_opDY, r.w, r.h));
            { appguard::Scope guard(w); w->onResize(); }
        }
        int nx = g_mx - g_opDX, ny = g_my - g_opDY;
        ny = iclamp(ny, wa.y, wa.bottom() - TITLE_H);
        nx = iclamp(nx, -w->frame.w + 80, g_W - 80);
        Rect others[MAX_MAGNETS];
        int count = magnetTargets(w, others);
        w->setFrame(magnetMove(Rect(nx, ny, w->frame.w, w->frame.h), wa, others, count));

        if ((w->flags & WF_RESIZE) && !(w->flags & WF_NOMAX) && !(w->tiled && g_policy != wmpolicy::FLOAT)) {
            int zone = snapZone(snapAreaAt(wa), g_mx, g_my);
            setSnapPreview(zone == SNAP_NONE ? Rect() : zone == SNAP_TOP ? wa : wm::snapPreviewRect(wa, sideOfZone(zone)), zone);
        }
    } else if (g_op == OP_RESIZE) {
        Rect r = g_opStart;
        int dx = g_mx - g_opMX, dy = g_my - g_opMY;
        int x0 = r.x, y0 = r.y, x1 = r.right(), y1 = r.bottom();
        Rect others[MAX_MAGNETS];
        int count = magnetTargets(w, others);
        if (g_opEdges & 1) x0 = imin(magnetEdgeX(x0 + dx, r, wa, others, count), x1 - w->minW);
        if (g_opEdges & 2) x1 = imax(magnetEdgeX(x1 + dx, r, wa, others, count), x0 + w->minW);
        if (g_opEdges & 4) y0 = iclamp(magnetEdgeY(y0 + dy, r, wa, others, count), wa.y, y1 - w->minH);
        if (g_opEdges & 8) y1 = imax(magnetEdgeY(y1 + dy, r, wa, others, count), y0 + w->minH);
        Rect nr(x0, y0, x1 - x0, y1 - y0);
        if (nr != w->frame) { w->setFrame(nr); { appguard::Scope guard(w); w->onResize(); } }
    }
}

Window* tiledAt(int x, int y, const Window* except) {
    for (int i = g_n - 1; i >= 0; --i) {
        Window* t = g_wins[i];
        if (t != except && t->tiled && tileable(t) && t->frame.contains(x, y)) return t;
    }
    return nullptr;
}

void endOp() {
    Window* w = g_opWin;
    bool inTiles = w && !w->dead && w->tiled && tileable(w) && g_policy != wmpolicy::FLOAT;
    if (inTiles) {
        // Брошенное на другую плитку окно меняется с ней местами, иначе встаёт обратно.
        if (g_op == OP_MOVE && g_opMoved) {
            if (Window* t = tiledAt(g_mx, g_my, w)) { u32 q = t->tileSeq; t->tileSeq = w->tileSeq; w->tileSeq = q; }
        }
        markChanged();
    } else if (w && !w->dead && g_op == OP_MOVE && g_snapSide) {
        // Прилипать надо к экрану под курсором, а середина окна могла остаться на соседнем.
        Rect wa = wm::pointerArea();
        int fw = imin(w->frame.w, wa.w), fh = imin(w->frame.h, wa.h);
        w->setFrame(Rect(iclamp(w->frame.x, wa.x, wa.right() - fw), iclamp(w->frame.y, wa.y, wa.bottom() - fh), fw, fh));
        if (g_snapSide == SNAP_TOP) wm::toggleMaximize(w);
        else wm::snap(w, sideOfZone(g_snapSide));
    }
    setSnapPreview(Rect(), 0);
    g_op = OP_NONE; g_opWin = nullptr;
    g_cursorOverride = -1;
    wm::damage(g_cursorRect);
}

void mouseDown(int button) {
    if (button == BTN_LEFT && g_superClick && (keyboard::mods() & keyboard::M_SUPER) && g_superClick(g_mx, g_my)) return;
    u64 now = wm::nowMs();
    if (button == g_lastClickBtn && now - g_lastClickT < 450 &&
        imax(g_mx - g_lastClickX, g_lastClickX - g_mx) <= 4 && imax(g_my - g_lastClickY, g_lastClickY - g_my) <= 4)
        ++g_clickCount;
    else g_clickCount = 1;
    g_lastClickT = now; g_lastClickX = g_mx; g_lastClickY = g_my; g_lastClickBtn = button;

    int hit = HT_NONE, edges = 0;
    Window* w = windowAt(g_mx, g_my, &hit, &edges);

    // Окна без фокуса (экранная клавиатура) меню и пуск не закрывают: на них печатают
    // в то самое поле поиска, а закрыть клавиатуру - не значит закрыть пуск.
    bool keepTransients = w && (w->flags & WF_NOFOCUS);
    for (int i = g_n - 1; i >= 0 && !keepTransients; --i) {
        Window* t = g_wins[i];
        if (!(t->flags & WF_TRANSIENT) || t->dead || !t->visible) continue;
        // Меню закрывается от любого клика мимо него, в том числе по своему окну.
        if (w && (t->flags & WF_MENU) ? inChain(t, w) : w && (inChain(t, w) || inChain(w, t))) continue;
        t->close();
    }
    if (!w) {
        if (g_deskHook) {
            MouseEvent e; e.type = MOUSE_DOWN; e.x = g_mx; e.y = g_my; e.button = button;
            e.buttons = g_buttons; e.wheel = 0; e.clicks = g_clickCount; e.mods = keyboard::mods();
            g_deskHook(e);
        }
        return;
    }
    Window* modal = modalChildOf(w);
    if (modal) { wm::focus(modal); return; }
    if (!(w->flags & WF_NOFOCUS)) wm::focus(w);
    else wm::raise(w);
    if (button == BTN_RIGHT && hit == HT_TITLE && g_titleHook) { g_titleHook(w, g_mx, g_my); return; }
    if (button == BTN_LEFT) {
        if (hit == HT_EDGE) { beginOp(w, OP_RESIZE, edges); return; }
        if (hit == HT_TITLE) {
            if (g_clickCount == 2 && (w->flags & WF_RESIZE) && !(w->flags & WF_NOMAX)) { wm::toggleMaximize(w); return; }
            beginOp(w, OP_MOVE, 0);
            return;
        }
        if (hit >= HT_BTN_MIN && hit <= HT_BTN_CLOSE) {
            w->pressBtn = hit - HT_BTN_MIN;
            w->invalidate(Rect(-FRAME_B, -TITLE_H, w->frame.w, TITLE_H));
            g_capture = w; g_captureButton = button;
            return;
        }
    }
    if (hit == HT_CLIENT || hit == HT_TITLE) {
        g_capture = w; g_captureButton = button;
        if (hit == HT_CLIENT) { appguard::Scope guard(w); w->onMouse(mkEvent(w, MOUSE_DOWN, button, 0, g_clickCount)); }
    }
}

void mouseUp(int button) {
    if (g_op != OP_NONE && button == BTN_LEFT) { endOp(); updateHover(); return; }
    if (g_dragOn && button == BTN_LEFT) dragEnd(true);
    Window* w = g_capture;
    if (w && button == g_captureButton) {
        g_capture = nullptr;
        if (!w->dead) {
            if (w->pressBtn >= 0) {
                int b = w->pressBtn;
                w->pressBtn = -1;
                w->invalidate(Rect(-FRAME_B, -TITLE_H, w->frame.w, TITLE_H));
                int hit = HT_NONE, e = 0;
                if (windowAt(g_mx, g_my, &hit, &e) == w && hit == HT_BTN_MIN + b) {
                    if (b == 0) wm::minimize(w);
                    else if (b == 1) wm::toggleMaximize(w);
                    else w->close();
                }
            } else {
                { appguard::Scope guard(w); w->onMouse(mkEvent(w, MOUSE_UP, button, 0, g_clickCount)); }
            }
        }
    }
    updateHover();
}

Rect dragRectAt(int x, int y) {
    int w = 40 + textWidth(fonts().bodyMed, g_drag.label) + 34;
    if (w > 300) w = 300;
    return Rect(x + 16, y + 18, w, 34);
}

void dragUpdate() {
    wm::damage(g_dragRect.inset(-6));
    g_dragRect = dragRectAt(g_mx, g_my);
    wm::damage(g_dragRect.inset(-6));
    Window* w = windowAt(g_mx, g_my);
    if (w && modalChildOf(w)) w = nullptr;
    if (w != g_dragTarget) {
        if (g_dragTarget && !g_dragTarget->dead) g_dragTarget->onDragLeave();
        g_dragTarget = w;
    }
    int eff = DROP_NONE;
    if (w) { Rect c = w->clientRect(); eff = w->onDragOver(g_mx - w->frame.x - c.x, g_my - w->frame.y - c.y, g_drag); }
    if (eff != g_dragEffect) { g_dragEffect = eff; wm::damage(g_dragRect.inset(-6)); }
}

void dragEnd(bool drop) {
    Window* w = g_dragTarget;
    int eff = g_dragEffect;
    g_dragOn = false;
    g_dragTarget = nullptr;
    wm::damage(g_dragRect.inset(-6));
    if (w && !w->dead) {
        if (drop && eff != DROP_NONE) { Rect c = w->clientRect(); { appguard::Scope guard(w); w->onDrop(g_mx - w->frame.x - c.x, g_my - w->frame.y - c.y, g_drag, eff); } }
        else w->onDragLeave();
    }
}

void mouseWheel(int dz) {
    Window* w = windowAt(g_mx, g_my);
    if (!w || modalChildOf(w)) return;
    { appguard::Scope guard(w); w->onMouse(mkEvent(w, MOUSE_WHEEL, 0, dz, 0)); }
}

u64 g_lastInputMs = 0;
u32 g_keyPresses = 0;          // нажатия клавиш с загрузки: есть ли у машины живая клавиатура

Window* g_lockWin = nullptr;        // окно, которое захватило мышь (wm::lockMouse)
int g_lockBtn = 0;

// Сначала сравнение с фокусом: окна, которого уже нет, в фокусе не бывает.
bool mouseLocked() {
    if (!g_lockWin) return false;
    if (g_lockWin == g_focus && !g_lockWin->dead && g_op == OP_NONE && !modalChildOf(g_lockWin)) return true;
    wm::lockMouse(nullptr);
    return false;
}
void lockedMouse(int dx, int dy, int b, int dz) {
    g_lastInputMs = wm::nowMs();
    if (!dx && !dy && !dz && b == g_lockBtn) return;
    g_lockBtn = b;
    appguard::Scope guard(g_lockWin);
    g_lockWin->onMouseMoved(dx, dy, b, dz);
}

void dispatchKey(const KeyEvent& e) {
    g_lastInputMs = wm::nowMs();
    if (e.down && e.key == keyboard::K_ESC && mouseLocked()) { wm::lockMouse(nullptr); return; }
    if (g_dragOn && e.down && e.key == keyboard::K_ESC) { dragEnd(false); return; }
    if (g_keyHook && g_keyHook(e)) return;
    if (!g_focus || g_focus->dead) return;
    Window* m = modalChildOf(g_focus);
    Window* kw = m ? m : g_focus;
    appguard::Scope guard(kw);
    kw->onKey(e);
}

void processMouse(int x, int y, int buttons, int dz) {
    g_lastInputMs = wm::nowMs();
    if (x != g_mx || y != g_my) {
        moveCursor(x, y);
        if (g_op != OP_NONE) updateOp();
        else if (g_dragOn) dragUpdate();
        else if (g_capture && !g_capture->dead) {
            if (g_capture->pressBtn >= 0) {
                int hit = HT_NONE, e = 0;
                Window* w = windowAt(g_mx, g_my, &hit, &e);
                setHoverBtn(g_capture, (w == g_capture && hit == HT_BTN_MIN + g_capture->pressBtn) ? g_capture->pressBtn : -1);
            } else {
                MouseEvent e = mkEvent(g_capture, MOUSE_MOVE, 0, 0, 0);
                { appguard::Scope guard(g_capture); g_capture->onMouse(e); }
            }
        } else updateHover();
    }
    int changed = buttons ^ g_buttons;
    for (int b = 1; b <= 4; b <<= 1) {
        if (!(changed & b)) continue;
        if (buttons & b) { g_buttons |= b; mouseDown(b); }
        else { g_buttons &= ~b; mouseUp(b); }
    }
    if (dz) mouseWheel(dz);
}

int wheelPref(int dz) {
    if (!dz) return 0;
    const mouse::Prefs& pr = mouse::prefs();
    if (pr.invert) dz = -dz;
    return dz * iclamp(pr.scroll, 1, 3);
}

// Палец на экране. Нажатие левой кнопки откладывается: если палец стоит на месте дольше
// LONG_PRESS_MS, это правая кнопка (меню), если уехал дальше TOUCH_SLOP, это перенос с
// нажатой левой, а если просто поднялся, это щелчок.
constexpr u64 LONG_PRESS_MS = 600;
constexpr int TOUCH_SLOP = 12;
struct TouchState { bool down = false, pressed = false, done = false; int x0 = 0, y0 = 0; u64 t0 = 0; };
TouchState g_touch;
bool g_touchActive = false;     // последним был палец: wm показывает экранную клавиатуру
u64 g_lastTouchMs = 0;
wm::TextFocusHook g_textFocusHook = nullptr;
Window* g_touchGrab = nullptr;      // окно рисует пальцами само (Доска): мышь из касаний ему не шлём
bool g_grabbed = false;             // текущее касание началось в таком окне
gesture::Tracker g_gest;            // два пальца: прокрутка и щипок
bool g_gestInit = false;
bool g_touchHidCursor = false;      // курсор спрятан пальцем; вернётся от мыши

// На панели курсор посреди экрана только мешает: пока работают пальцем, его не видно.
void touchCursor(bool touching) {
    if (touching == g_touchHidCursor) return;
    g_touchHidCursor = touching;
    wm::setCursorHidden(touching);
}

void gestureInput() {
    if (!touch::present()) return;
    if (!g_gestInit) {
        touch::wantGestureContacts();
        g_gest.scrollStep = imax(24, g_H * 56 / 1080);   // примерно три строки текста, как щелчок колеса
        g_gest.decide = imax(12, g_H * 18 / 1080);
        g_gestInit = true;
    }
    touch::Contact c;
    gesture::Action a[4];
    while (touch::pollGestureContact(c)) {
        u16 cx = c.x, cy = c.y;
        touch::apply(cx, cy);
        int x = (int)((i64)cx * (g_W - 1) / 65535), y = (int)((i64)cy * (g_H - 1) / 65535);
        int n = g_gest.feed(((int)c.dev << 8) | c.id, c.down, x, y, a, 4);
        // В окне, которое рисует пальцами само, два пальца - это два штриха, а не жест.
        if (g_grabbed) continue;
        for (int i = 0; i < n; ++i) {
            TouchState& t = g_touch;
            if (a[i].kind == gesture::Action::CANCEL_TAP) {
                if (t.down && !t.done) {
                    if (t.pressed) processMouse(g_mx, g_my, 0, 0);
                    t.done = true;
                }
            } else if (a[i].kind == gesture::Action::SCROLL) {
                processMouse(a[i].x, a[i].y, 0, a[i].steps);
            } else if (a[i].kind == gesture::Action::ZOOM) {
                g_forceMods = keyboard::M_CTRL;
                processMouse(a[i].x, a[i].y, 0, a[i].steps);
                g_forceMods = 0;
            }
        }
    }
}

void touchInput() {
    touch::Event e;
    while (touch::poll(e)) {
        touch::apply(e.x, e.y);
        int x = (int)((i64)e.x * (g_W - 1) / 65535), y = (int)((i64)e.y * (g_H - 1) / 65535);
        if (e.pointer) {
            int b = (e.buttons & 1 ? BTN_LEFT : 0) | (e.buttons & 2 ? BTN_RIGHT : 0) | (e.buttons & 4 ? BTN_MIDDLE : 0);
            processMouse(x, y, b, wheelPref(-e.wheel));
            continue;
        }
        g_touchActive = true;
        g_lastTouchMs = wm::nowMs();
        touchCursor(true);
        if (e.down && !g_touch.down && !g_grabbed && g_touchGrab) {
            int hit = HT_NONE;
            // Только внутри окна: заголовок с кнопками остаётся обычным, как мышь.
            if (windowAt(x, y, &hit) == g_touchGrab && hit == HT_CLIENT) g_grabbed = true;
        }
        if (g_grabbed) { if (!e.down) g_grabbed = false; continue; }
        TouchState& t = g_touch;
        if (e.down && !t.down) {
            t = TouchState{ true, false, false, x, y, wm::nowMs() };
            processMouse(x, y, 0, 0);
        } else if (e.down) {
            if (t.done) continue;
            if (!t.pressed && imax(iabs(x - t.x0), iabs(y - t.y0)) > TOUCH_SLOP) {
                processMouse(t.x0, t.y0, BTN_LEFT, 0);
                t.pressed = true;
            }
            processMouse(x, y, t.pressed ? BTN_LEFT : 0, 0);
        } else if (t.down) {
            if (!t.done) {
                if (!t.pressed) processMouse(t.x0, t.y0, BTN_LEFT, 0);
                processMouse(t.pressed ? x : t.x0, t.pressed ? y : t.y0, 0, 0);
            }
            t = TouchState{};
        }
    }
    gestureInput();
    TouchState& t = g_touch;
    if (t.down && !t.pressed && !t.done && wm::nowMs() - t.t0 >= LONG_PRESS_MS) {
        processMouse(t.x0, t.y0, BTN_RIGHT, 0);
        processMouse(t.x0, t.y0, 0, 0);
        t.done = true;
    }
}

}

namespace wm {
void setTouchGrab(Window* w) { g_touchGrab = w; if (!w) g_grabbed = false; }
Window* touchGrab() { return g_touchGrab; }
void lockMouse(Window* w) {
    if (w == g_lockWin) return;
    if (w) processMouse(g_mx, g_my, 0, 0);      // кнопку, которой щёлкнули по окну, для стола отпускаем
    g_lockWin = w;
    g_lockBtn = 0;
    setCursorHidden(w != nullptr);
}
Window* mouseLock() { return mouseLocked() ? g_lockWin : nullptr; }
bool touchRecent(u64 ms) { return g_lastTouchMs && wm::nowMs() - g_lastTouchMs < ms; }
void setTextFocusHook(TextFocusHook h) { g_textFocusHook = h; }
void textFocused() { if (g_textFocusHook) g_textFocusHook(); }
void refreshCursor(Window* w) { refreshHoverCursor(w); }
}

namespace {
void pollInput() {
    keyboard::tick();
    power::pollEvents();
    touchInput();

    if (mouse::absolute()) {
        mouse::Abs a;
        while (mouse::pollAbs(a)) {
            int x = (int)((i64)a.x * g_W / 65536);
            int y = (int)((i64)a.y * g_H / 65536);
            int b = (a.left ? BTN_LEFT : 0) | (a.right ? BTN_RIGHT : 0) | (a.middle ? BTN_MIDDLE : 0);
            // Планшет в виртуальной машине шлёт место, а не сдвиг: считаем разницу.
            static int lockX = 0, lockY = 0;
            int mdx = x - lockX, mdy = y - lockY;
            lockX = x; lockY = y;
            if (mouseLocked()) { lockedMouse(mdx, mdy, b, wheelPref(a.dz)); continue; }
            touchCursor(false);
            processMouse(x, y, b, wheelPref(a.dz));
        }
    }
    mouse::Delta d;
    const mouse::Prefs& pr = mouse::prefs();
    static const int SPEED[6] = { 0, 2, 3, 4, 6, 8 };
    while (mouse::poll(d)) {
        if (mouseLocked()) {
            lockedMouse(d.dx, d.dy, (d.left ? BTN_LEFT : 0) | (d.right ? BTN_RIGHT : 0) | (d.middle ? BTN_MIDDLE : 0), wheelPref(d.dz));
            continue;
        }
        touchCursor(false);
        int adx = d.dx < 0 ? -d.dx : d.dx, ady = d.dy < 0 ? -d.dy : d.dy;
        int sp = adx + ady;
        int f = SPEED[iclamp(pr.speed, 1, 5)];
        int b = (d.left ? BTN_LEFT : 0) | (d.right ? BTN_RIGHT : 0) | (d.middle ? BTN_MIDDLE : 0);
        int dz = wheelPref(d.dz);

        static bool midHeld = false, midScrolled = false;
        static int acc = 0;
        if (pr.middleScroll && (d.middle || midHeld)) {
            if (d.middle && !midHeld) { midHeld = true; midScrolled = false; acc = 0; }
            if (d.middle) {
                acc += d.dy;
                while (acc >= 14 || acc <= -14) {
                    int st = acc > 0 ? -1 : 1;
                    acc += st * 14;
                    midScrolled = true;
                    processMouse(g_mx, g_my, b & ~BTN_MIDDLE, wheelPref(st));
                }
                if (dz) processMouse(g_mx, g_my, b & ~BTN_MIDDLE, dz);
                if (d.dx && !midScrolled) {  }
                continue;
            }

            midHeld = false;
            if (!midScrolled) { processMouse(g_mx, g_my, b | BTN_MIDDLE, 0); }
            processMouse(g_mx, g_my, b, dz);
            continue;
        }
        static int remX = 0, remY = 0;
        int gain = f * (16 + (sp > 16 ? 16 : sp) * 2) * (g_W > 1920 ? g_W * 16 / 1920 : 16) / 16;
        int nx = d.dx * gain + remX, ny = d.dy * gain + remY;
        int mx = nx / 64, my = ny / 64;
        remX = nx - mx * 64; remY = ny - my * 64;
        processMouse(g_mx + mx, g_my + my, b, dz);
    }

    keyboard::Event ke;
    while (keyboard::pollEvent(ke)) {
        g_lastInputMs = wm::nowMs();
        if (ke.down) ++g_keyPresses;
        dispatchKey(KeyEvent{ ke.cp, ke.key, ke.mods, ke.down != 0 });
    }
}

// Анимация шагает по кадрам экрана, а не по тому, когда случайно проснулся поток.
u64 frameNowMs(u64 ms) { return g_clock.frameStart(ms * 1000) / 1000; }

using wm::AnimConfig;
using wm::ANIM_GLIDE; using wm::ANIM_FADE; using wm::ANIM_ZOOM; using wm::ANIM_NONE;
using wm::MIN_LAMP; using wm::MIN_ZOOM; using wm::MIN_FADE; using wm::MIN_NONE;
using wm::DESK_SLIDE; using wm::DESK_FADE; using wm::DESK_NONE;
AnimConfig g_anim;
void (*g_closeFxHook)(int) = nullptr;
Fn<bool(Window*, Rect&)> g_minimizeTarget;


constexpr int OPEN_MS = 150, CLOSE_MS = 110, ZOOM_MS = 190, LAMP_MS = 320, STRETCH_MS = 190, DESK_MS = 260;
constexpr int ZOOM_FROM = 210;
constexpr int LAMP_FADE_FROM = 200;   // окно растёт из 82% своего размера

bool isPopup(const Window* w) { return (w->flags & (WF_POPUP | WF_TRANSIENT)) && !(w->flags & WF_NOTIFY); }

int durationOf(const Window* w) {
    if (w->fx) return closefx::durationMs(w->fx->kind);
    if (w->fadeMs && (w->animKind == 1 || w->animKind == 2)) return w->fadeMs < 0 ? 0 : w->fadeMs;
    bool popup = isPopup(w);
    if ((w->animKind == 1 || w->animKind == 2) && (popup ? !g_anim.popupFade && !g_anim.popupSlide : g_anim.open == ANIM_NONE)) return 0;
    if ((w->animKind == 3 || w->animKind == 4) && g_anim.minimize == MIN_NONE) return 0;
    switch (w->animKind) {
        case 1: return isPopup(w) || g_anim.open != ANIM_ZOOM ? OPEN_MS : ZOOM_MS;
        case 2: return isPopup(w) || g_anim.open != ANIM_ZOOM ? CLOSE_MS : ZOOM_MS;
        case 3: case 4: return g_anim.minimize == MIN_LAMP ? LAMP_MS : g_anim.minimize == MIN_ZOOM ? ZOOM_MS : 170;
        case 5: return STRETCH_MS;
        default: return 0;
    }
}

void dropWarp(Window* w) {
    if (w->warp.rows) freeBytes(w->warp.rows);
    w->warp.rows = nullptr;
    w->warp.cap = w->warp.count = 0;
    w->warping = false;
}

bool ensureWarp(Window* w) {
    if (w->warp.rows) return true;
    int cap = g_H + 64;
    w->warp.rows = static_cast<WarpRow*>(allocBytes((u64)cap * sizeof(WarpRow)));
    if (!w->warp.rows) return false;
    w->warp.cap = cap;
    return true;
}

// Значок на панели, куда сворачивается окно. Без него лампа деградирует до растворения.
bool lampTarget(Window* w, Rect& icon) { return g_minimizeTarget && g_minimizeTarget(w, icon) && !icon.empty(); }

// Как выглядит окно в момент t (0..256) своей анимации. Вернёт false, когда анимация не
// деформирует окно и хватает сдвига с прозрачностью.
bool shapeWindow(Window* w, u32 t) {
    u32 e = easeOut(t);
    Rect icon;
    switch (w->animKind) {
        case 1:
            if (isPopup(w) || g_anim.open != ANIM_ZOOM) return false;
            if (!ensureWarp(w)) return false;
            warpBetween(w->warp, w->frame, warpShrunk(w->frame, ZOOM_FROM), w->frame, (int)e);
            return true;
        case 2:
            if (isPopup(w) || g_anim.open != ANIM_ZOOM) return false;
            if (!ensureWarp(w)) return false;
            warpBetween(w->warp, w->frame, w->frame, warpShrunk(w->frame, ZOOM_FROM), (int)e);
            return true;
        case 3: case 4: {
            int k = w->animKind == 3 ? (int)t : 256 - (int)t;
            if (g_anim.minimize == MIN_LAMP && lampTarget(w, icon)) {
                if (!ensureWarp(w)) return false;
                warpLamp(w->warp, w->frame, icon, k);
                return true;
            }
            if (g_anim.minimize != MIN_ZOOM) return false;
            if (!ensureWarp(w)) return false;
            Rect to = lampTarget(w, icon) ? icon : warpShrunk(w->frame, 80);
            warpBetween(w->warp, w->frame, w->frame, to, (int)easeOut((u32)k));
            return true;
        }
        case 5:
            if (!ensureWarp(w)) return false;
            warpBetween(w->warp, w->frame, w->animFrom, w->frame, (int)e);
            return true;
        default:
            return false;
    }
}

void fadeAndSlide(Window* w, u32 t) {
    u32 e = easeOut(t);
    bool popup = isPopup(w), note = (w->flags & WF_NOTIFY) != 0;
    w->animDx = 0;
    if (w->fadeMs && (w->animKind == 1 || w->animKind == 2)) {
        // Вход и выход: только прозрачность, без сдвига, длительность своя.
        w->opacity = w->animKind == 1 ? imin(255, (int)(e * 255 / 256)) : 255 - imin(255, (int)(e * 255 / 256));
        w->animDy = 0;
        return;
    }
    switch (w->animKind) {
        case 1: {
            bool fade = popup ? g_anim.popupFade : g_anim.open != ANIM_NONE;
            bool slide = popup ? g_anim.popupSlide : g_anim.open == ANIM_GLIDE;
            w->opacity = fade ? imin(255, (int)(e * 255 / 256)) : 255;
            w->animDy = slide && !note ? (int)((256 - e) * 14 / 256) : 0;
            if (note && g_anim.notifySlide) w->animDx = (int)((256 - e) * (w->frame.w + 24) / 256);
            break;
        }
        case 2: {
            bool fade = popup ? g_anim.popupFade : g_anim.open != ANIM_NONE;
            bool slide = popup ? g_anim.popupSlide : g_anim.open == ANIM_GLIDE;
            w->opacity = fade ? 255 - imin(255, (int)(t * 255 / 256)) : 255;
            w->animDy = slide && !note ? (int)(t * 8 / 256) : 0;
            if (note && g_anim.notifySlide) w->animDx = (int)(e * (w->frame.w + 24) / 256);
            break;
        }
        case 3: case 4: {
            // Лампа и приближение видны целиком и гаснут только у самого значка.
            int k = w->animKind == 3 ? (int)t : 256 - (int)t;
            if (g_anim.minimize != MIN_FADE) {
                w->opacity = k < LAMP_FADE_FROM ? 255 : 255 - (k - LAMP_FADE_FROM) * 255 / (256 - LAMP_FADE_FROM);
                w->animDy = 0;
                break;
            }
            u32 ek = easeOut((u32)k);
            w->opacity = 255 - imin(255, (int)(ek * 255 / 256));
            w->animDy = (int)(ek * 60 / 256);
            break;
        }
        default:
            w->opacity = 255;
            w->animDy = 0;
    }
}

void finishAnimation(Window* w) {
    int k = w->animKind;
    w->animKind = 0; w->opacity = 255; w->animDy = 0; w->animDx = 0;
    dropWarp(w);
    if (k == 2) w->dead = true;
    if (k == 3) { w->minimized = true; wm::damage(footprint(w)); }
}

void tickWorkspaceSlide(u64 now) {
    if (g_wsFrom < 0) return;
    int dur = wm::animMs(DESK_MS);
    u64 el = now > g_wsT0 ? now - g_wsT0 : 0;
    u32 t = !dur || el >= (u64)dur || g_lowPower ? 256 : (u32)(el * 256 / (u64)dur);
    u32 e = easeOut(t);
    for (int i = 0; i < g_n; ++i) {
        Window* w = g_wins[i];
        if (everywhere(w) || w->animKind) continue;
        bool leaving = w->workspace == g_wsFrom, coming = w->workspace == g_workspace;
        if (!leaving && !coming) continue;
        if (g_anim.desk == DESK_SLIDE) {
            int width = wm::outputArea(w->frame.x + w->frame.w / 2, w->frame.y + w->frame.h / 2).w;
            w->animDx = leaving ? -g_wsDir * (int)(e * (u32)width / 256) : g_wsDir * (int)((256 - e) * (u32)width / 256);
        } else {
            w->opacity = leaving ? 255 - imin(255, (int)(e * 255 / 256)) : imin(255, (int)(e * 255 / 256));
        }
    }
    wm::damageAll();
    if (t < 256) return;
    for (int i = 0; i < g_n; ++i) if (!g_wins[i]->animKind) { g_wins[i]->animDx = 0; g_wins[i]->opacity = 255; }
    g_wsFrom = -1;
}

void tickAnimations() {
    u64 now = frameNowMs(wm::nowMs());
    tickWorkspaceSlide(now);
    for (int i = 0; i < g_n; ++i) {
        Window* w = g_wins[i];
        if (!w->animKind) continue;
        u64 dur = g_lowPower ? 0 : (u64)wm::animMs(durationOf(w));
        u64 el = now > w->animT0 ? now - w->animT0 : 0;
        u32 t = !dur || el >= dur ? 256 : (u32)(el * 256 / dur);
        Rect before = footprint(w);
        if (w->fx) {
            w->opacity = 255; w->animDx = w->animDy = 0;
            w->fxTime = (float)t / 256.0f * (float)closefx::durationMs(w->fx->kind) / 1000.0f;
            w->fxBounds = closefx::bounds(*w->fx, w->fxTime).offset(w->frame.x, w->frame.y);
        } else {
            fadeAndSlide(w, t);
            w->warping = t < 256 && shapeWindow(w, t);
        }
        wm::damage(before);
        wm::damage(footprint(w));
        if (t >= 256) finishAnimation(w);
    }
}

void reap() {
    for (int i = 0; i < g_n;) {
        Window* w = g_wins[i];
        if (!w->dead || w->animKind) { ++i; continue; }
        wm::damage(footprint(w));
        dropWarp(w);
        if (w->fx) { delete w->fx; w->fx = nullptr; }

        for (int j = 0; j < g_n; ++j) if (g_wins[j]->owner == w) { g_wins[j]->owner = nullptr; g_wins[j]->destroy(); }
        for (int j = i; j + 1 < g_n; ++j) g_wins[j] = g_wins[j + 1];
        --g_n;
        if (g_hover == w) g_hover = nullptr;
        if (g_capture == w) g_capture = nullptr;
        if (g_dragTarget == w) g_dragTarget = nullptr;
        if (g_opWin == w) { g_op = OP_NONE; g_opWin = nullptr; }
        if (g_active == w) g_active = nullptr;
        if (g_focus == w) refocusFrom(w);
        delete w;
        markChanged();
    }
}
}

Window::Window(const char* t, int cw, int ch, u32 fl) : flags(fl) {
    title[0] = 0; icon[0] = 0;
    setTitle(t);
    int th = (fl & WF_DECOR) ? TITLE_H : 0, b = frameOf(this);
    frame = Rect(0, 0, cw + 2 * b, ch + th + b);
    restoreFrame = frame;
    radius = RADIUS;
}

Window::~Window() { surf.release(); }

void Window::onPaste() {
    KeyEvent e{ 'v', 'v', keyboard::M_CTRL, true };
    onKey(e);
    if (dead) return;
    e.down = false;
    onKey(e);
}

Color Window::background() const { return (flags & WF_POPUP) ? theme().menu : theme().window; }

void Window::invalidate() { dirtyAll = true; }

void Window::invalidate(Rect r) {
    Rect c = clientRect();
    Rect a = r.offset(c.x, c.y).intersect(Rect(0, 0, frame.w, frame.h));
    if (a.empty() || dirtyAll) return;

    for (int i = 0; i < ndirty; ++i) {
        if (dirty[i].intersects(a)) {
            dirty[i] = dirty[i].unite(a);

            for (int j = ndirty - 1; j >= 0; --j) {
                if (j == i || !dirty[j].intersects(dirty[i])) continue;
                dirty[i] = dirty[i].unite(dirty[j]);
                dirty[j] = dirty[--ndirty];
                if (i == ndirty) i = j;
            }
            return;
        }
    }
    if (ndirty < MAX_DIRTY) { dirty[ndirty++] = a; return; }
    int best = 0; i64 bestCost = -1;
    for (int i = 0; i < ndirty; ++i) {
        Rect u = dirty[i].unite(a);
        i64 cost = (i64)u.w * u.h - (i64)dirty[i].w * dirty[i].h;
        if (bestCost < 0 || cost < bestCost) { bestCost = cost; best = i; }
    }
    dirty[best] = dirty[best].unite(a);
}

// Эффект закрытия: только у обычных окон и не на слабой машине. Стекло бьётся оттуда,
// где стоит курсор (обычно это крестик), остальные идут от верхнего правого угла.
static void startCloseFx(Window* w) {
    int kind = g_anim.closeFx;
    if (kind <= closefx::FX_NONE || kind > closefx::FX_RANDOM || g_lowPower || isPopup(w) || (w->flags & WF_NOTIFY)) return;
    if (!g_anim.speed) return;
    u32 seed = (u32)wm::nowMs() * 2654435761u + (u32)(u64)w;
    if (kind == closefx::FX_RANDOM) kind = 1 + (int)((seed >> 16) % (closefx::FX_COUNT - 1));
    auto* s = new closefx::State;
    if (!s) return;
    Point c = wm::cursorPos();
    float ix = (float)w->frame.w - 24, iy = 16;
    if (w->frame.contains(c)) { ix = (float)(c.x - w->frame.x); iy = (float)(c.y - w->frame.y); }
    closefx::setup(*s, kind, (float)w->frame.w, (float)w->frame.h, w->maximized ? 0.0f : (float)w->radius, ix, iy, seed);
    w->fx = s;
    w->fxTime = 0;
    w->fxBounds = closefx::bounds(*s, 0).offset(w->frame.x, w->frame.y);
    w->opacity = 255;
    if (g_closeFxHook) g_closeFxHook(kind);
}

void Window::close() {
    if (dead || animKind == 2) return;
    if (!onCloseRequest()) return;
    destroy();
}

void Window::destroy() {
    if (dead) return;
    if (remembersPlace(this) && !maximized && !snapped && g_remember) g_remember(placeKey ? placeKey : title, frame);
    dead = true;
    if (visible && !minimized && surf.px && indexOf(this) >= 0) { animKind = 2; animT0 = wm::nowMs(); startCloseFx(this); }
    else animKind = 0;
    for (int j = 0; j < g_n; ++j) if (g_wins[j]->owner == this) g_wins[j]->destroy();
    if (g_focus == this) refocusFrom(this);
    if (g_active == this) g_active = nullptr;
    if (g_capture == this) g_capture = nullptr;
    markChanged();
}

void Window::setTitle(const char* t) {
    t = locale::tr(t);
    int i = 0;
    if (t) for (; t[i] && i < (int)sizeof(title) - 1; ++i) title[i] = t[i];
    title[i] = 0;
    if (flags & WF_DECOR) invalidate(Rect(-FRAME_B, -TITLE_H, frame.w, TITLE_H));
    markChanged();
}

void Window::setIcon(const char* name) {
    int i = 0;
    if (name) for (; name[i] && i < (int)sizeof(icon) - 1; ++i) icon[i] = name[i];
    icon[i] = 0;
    invalidate();
    markChanged();
}

void Window::setTimer(int ms) { timerMs = ms; nextTimer = wm::nowMs() + (u64)ms; }

Rect Window::clientRect() const {
    int th = (flags & WF_DECOR) ? TITLE_H : 0, b = frameOf(this);
    return Rect(b, th, frame.w - 2 * b, frame.h - th - b);
}

Point Window::toScreen(int cx, int cy) const {
    Rect c = clientRect();
    return Point{ frame.x + c.x + cx, frame.y + c.y + cy };
}

void Window::setClientSize(int w, int h) {
    int th = (flags & WF_DECOR) ? TITLE_H : 0, b = frameOf(this);
    setFrame(Rect(frame.x, frame.y, w + 2 * b, h + th + b));
    onResize();
}

void Window::setFrame(Rect r) {
    if (r == frame) return;
    bool sized = r.w != frame.w || r.h != frame.h;
    if (indexOf(this) >= 0 && shown(this)) wm::damage(footprint(this));
    frame = r;
    if (sized) dirtyAll = true;
    if (indexOf(this) >= 0 && shown(this)) wm::damage(footprint(this));
}

void Window::centerOn(const Window* over) {
    // Новое окно открывается на том мониторе, где сейчас работают.
    Rect wa = over ? wm::workAreaFor(over) : wm::pointerArea();
    Rect area = over ? over->frame : wa;
    int x = area.x + (area.w - frame.w) / 2;
    int y = area.y + (area.h - frame.h) / 2;
    x = iclamp(x, wa.x, imax(wa.x, wa.right() - frame.w));
    y = iclamp(y, wa.y, imax(wa.y, wa.bottom() - frame.h));
    moveTo(x, y);
}

void Window::setExclusive(int output, int edge, int size) {
    exclusiveOutput = output;
    exclusiveEdge = edge;
    exclusiveSize = size;
}

void Window::show() {
    if (visible && !minimized) return;
    visible = true;
    if (minimized) { wm::restore(this); return; }
    animKind = 1; animT0 = wm::nowMs(); opacity = 0;
    wm::damage(footprint(this));
    markChanged();
}

void Window::hide() {
    if (!visible) return;
    wm::damage(footprint(this));
    visible = false;
    if (g_focus == this) g_focus = nullptr;
    markChanged();
}

bool Window::focused() const { return g_focus == this; }
void Window::requestFocus() { wm::focus(this); }

namespace wm {
u64 nowMs() {
    u64 hz = pit::hz() ? pit::hz() : 1000;
    return pit::ticks() * 1000 / hz;
}

void init() {
    bindBackBuffer();
    loadCursors();
    g_mx = g_W / 2; g_my = g_H / 2;
    g_cursorRect = cursorRectAt(g_mx, g_my);
    damageAll();
}

int screenW() { return g_W; }
int pixelScale() { return g_k; }
bool mixedDensity() {
    for (int i = 1; i < g_targets; ++i) if (g_target[i].k != g_target[0].k) return true;
    return false;
}
void paintWallpaperIn(Painter& p, const Rect& window) {
    for (int i = 0; i < g_targets; ++i) {
        Target& t = g_target[i];
        if (t.hasWall) p.blitScaled(t.wall, t.logical.offset(-window.x, -window.y), true);
        else p.fill(t.logical.offset(-window.x, -window.y), rgb(0x1A2030));
    }
}
int screenH() { return g_H; }
Rect primaryArea() {
    const auto* o = fb::output(fb::primaryOutput());
    if (!o) return Rect(0, 0, g_W, g_H);
    const auto& c = o->config;
    return Rect(c.x, c.y, c.width, c.height);
}
static bool exclusiveOn(const Window* w, int output) {
    if (w->dead || !w->visible || w->exclusiveSize <= 0) return false;
    return (w->exclusiveOutput < 0 ? fb::primaryOutput() : w->exclusiveOutput) == output;
}

// Рабочая область считается от тех, кто занял край, сколько бы их ни было.
static Rect availableArea(int i) {
    const auto* o = fb::output(i);
    Rect a = o ? Rect(o->config.x, o->config.y, o->config.width, o->config.height) : Rect(0, 0, g_W, g_H);
    for (int k = 0; k < g_n; ++k) {
        const Window* w = g_wins[k];
        if (!exclusiveOn(w, i)) continue;
        int size = w->exclusiveSize;
        if (w->exclusiveEdge == EDGE_TOP) { a.y += size; a.h -= size; }
        else if (w->exclusiveEdge == EDGE_LEFT) { a.x += size; a.w -= size; }
        else if (w->exclusiveEdge == EDGE_RIGHT) a.w -= size;
        else a.h -= size;
    }
    return a;
}
Rect outputWorkArea(int output) { return availableArea(output); }
Rect workArea() { return availableArea(fb::primaryOutput()); }
Rect outputArea(int x, int y) {
    int index = fb::outputAt(x, y);
    const auto* o = fb::output(index >= 0 ? index : fb::primaryOutput());
    if (!o) return Rect(0, 0, g_W, g_H);
    return Rect(o->config.x, o->config.y, o->config.width, o->config.height);
}
Rect pointerArea() {
    int index = fb::outputAt(g_mx, g_my);
    return availableArea(index >= 0 ? index : fb::primaryOutput());
}
Rect workAreaFor(const Window* w) {
    int index = w ? fb::outputAt(w->frame.x+w->frame.w/2, w->frame.y+w->frame.h/2) : -1;
    return availableArea(index >= 0 ? index : fb::primaryOutput());
}
void displayChanged() {
    bindBackBuffer();
    for (int i = 0; i < g_n; ++i) {
        Window* w = g_wins[i];
        if (w->dead) continue;
        if (w->flags & WF_DESKTOP) { if (fb::outputCount() < 2) w->setFrame(Rect(0, 0, g_W, g_H)); }
        else if (!(w->flags & WF_SHELL)) {
            // Монитор вернулся: окно едет обратно, туда, где его оставили.
            if (!w->homeFrame.empty() && fb::outputAt(w->homeFrame.x + w->homeFrame.w / 2, w->homeFrame.y + w->homeFrame.h / 2) >= 0) {
                w->setFrame(w->homeFrame);
                w->homeFrame = Rect();
            } else if (w->homeFrame.empty() && fb::outputAt(w->frame.x + w->frame.w / 2, w->frame.y + w->frame.h / 2) < 0) {
                w->homeFrame = w->frame;
            }
            // Своего монитора нет только у окна с погасшего экрана, его забирает основной.
            Rect wa = workAreaFor(w);
            if (w->maximized) w->setFrame(wa);
            else {
                int ow = imin(w->frame.w, wa.w), oh = imin(w->frame.h, wa.h);
                w->setFrame(Rect(iclamp(w->frame.x, wa.x, wa.right()-ow),
                                 iclamp(w->frame.y, wa.y, wa.bottom()-oh), ow, oh));
            }
        }
        w->invalidate();
    }
    g_mx = iclamp(g_mx, 0, g_W-1); g_my = iclamp(g_my, 0, g_H-1);
    fb::constrainPointer(g_mx, g_my); g_cursorRect = cursorRectAt(g_mx, g_my);
    loadCursors();
    g_snapPreview = {}; g_changed = true; damageAll();
}

// Второе окно той же программы открывалось ровно поверх первого и закрывало его целиком.
constexpr int STEP_ASIDE = 32, STEP_TRIES = 8;
static void stepAside(Window* w) {
    Rect wa = workAreaFor(w);
    for (int t = 0; t < STEP_TRIES; ++t) {
        bool same = false;
        for (int i = 0; i < g_n && !same; ++i) {
            const Window* o = g_wins[i];
            same = o != w && !o->dead && o->visible && !o->minimized && o->workspace == w->workspace && remembersPlace(o) &&
                   o->frame.x == w->frame.x && o->frame.y == w->frame.y;
        }
        if (!same) return;
        int x = w->frame.x + STEP_ASIDE, y = w->frame.y + STEP_ASIDE;
        if (x + w->frame.w > wa.right() || y + w->frame.h > wa.bottom()) return;
        w->frame.x = x; w->frame.y = y;
    }
}

void add(Window* w, bool doFocus) {
    if (g_n >= MAX_WIN) { delete w; return; }
    int L = layerOf(w);
    int pos = g_n;
    while (pos > 0 && layerOf(g_wins[pos - 1]) > L) --pos;
    for (int i = g_n; i > pos; --i) g_wins[i] = g_wins[i - 1];
    g_wins[pos] = w;
    ++g_n;
    w->workspace = w->owner ? w->owner->workspace : g_workspace;
    w->tileSeq = ++g_tileSeq;
    if (remembersPlace(w) && g_recall) {
        Rect saved;
        if (g_recall(w->placeKey ? w->placeKey : w->title, saved) && fb::outputAt(saved.x + saved.w / 2, saved.y + saved.h / 2) >= 0) {
            Rect wa = workAreaFor(w);
            w->frame.x = saved.x; w->frame.y = saved.y;
            if (w->flags & WF_RESIZE) {
                // Сплющенное до полоски окно в таком виде не возвращается: ниже своего
                // предела берётся размер, с которым программа открывается сама.
                int fw = w->frame.w, fh = w->frame.h;
                w->frame.w = imin(saved.w >= w->minW ? saved.w : fw, wa.w);
                w->frame.h = imin(saved.h >= w->minH ? saved.h : fh, wa.h);
                w->frame.x = iclamp(w->frame.x, wa.x, imax(wa.x, wa.right() - w->frame.w));
                w->frame.y = iclamp(w->frame.y, wa.y, imax(wa.y, wa.bottom() - w->frame.h));
            }
        }
    }
    if (remembersPlace(w)) stepAside(w);
    if (remembersPlace(w) && g_ruleHook) g_ruleHook(w);
    // Блокнот ругался на двоичный файл ещё из конструктора, пока сам не стоял на экране,
    // и предупреждение центрировалось по чужому монитору. Догоняю такие диалоги сюда.
    for (int i = 0; i < g_n; ++i) {
        Window* d = g_wins[i];
        if (d == w || d->owner != w || d->dead) continue;
        d->workspace = w->workspace;
        d->centerOn(w);
    }
    w->themeGen = themeGeneration();
    if (w->visible) { w->animKind = 1; w->animT0 = nowMs(); w->opacity = 0; }
    damage(footprint(w));
    if (doFocus && !(w->flags & WF_NOFOCUS)) focus(w);
    for (int i = g_n - 1; i >= 0; --i) {
        Window* d = g_wins[i];
        if (d != w && d->owner == w && !d->dead) { raise(d); if (doFocus) focus(d); break; }
    }
    markChanged();
}

void raise(Window* w) {
    int i = indexOf(w);
    if (i < 0) return;
    int L = layerOf(w);
    int j = i;
    while (j + 1 < g_n && layerOf(g_wins[j + 1]) <= L) { g_wins[j] = g_wins[j + 1]; ++j; }
    g_wins[j] = w;
    if (j != i) damage(footprint(w));

    for (int k = 0; k < g_n; ++k) {
        Window* c = g_wins[k];
        if (c->owner == w && c != w && indexOf(c) < indexOf(w)) raise(c);
    }
}

void focus(Window* w) {
    if (w && (w->dead || indexOf(w) < 0)) return;
    if (w) { Window* m = modalChildOf(w); if (m) w = m; }
    if (w && w->minimized) restore(w);
    if (g_focus == w) { if (w) raise(w); return; }
    Window* old = g_focus;
    g_focus = w;
    if (old && !old->dead) { old->onFocus(false); old->invalidate(); damage(footprint(old)); }

    for (int i = g_n - 1; i >= 0; --i) {
        Window* t = g_wins[i];
        if (!(t->flags & WF_TRANSIENT) || t->dead || t == w) continue;
        if (w && (inChain(t, w) || inChain(w, t))) continue;
        t->close();
    }
    if (w) {
        raise(w);
        w->lastFocusTick = ++g_focusSeq;
        { appguard::Scope guard(w); w->onFocus(true); }
        w->invalidate();
        damage(footprint(w));
        if (!(w->flags & (WF_POPUP | WF_SHELL | WF_TRANSIENT | WF_DESKTOP))) g_active = w;

        else if (w->owner && !(w->owner->flags & (WF_POPUP | WF_SHELL))) g_active = w->owner;
        else if (w->flags & WF_DESKTOP) g_active = nullptr;
    }
    markChanged();
}

Window* focused() { return g_focus; }
Window* active() { return (g_active && !g_active->dead && !g_active->minimized) ? g_active : nullptr; }

void minimize(Window* w) {
    if (!w || w->minimized || (w->flags & WF_NOMIN)) return;
    w->animKind = 3; w->animT0 = nowMs();
    if (g_focus == w || (g_focus && inChain(w, g_focus))) refocusFrom(w);
    if (g_active == w) g_active = nullptr;
    markChanged();
}

void restore(Window* w) {
    if (!w) return;
    if (w->minimized || w->animKind == 3) {
        w->minimized = false;
        w->animKind = 4; w->animT0 = nowMs(); w->opacity = 0;
        damage(footprint(w));
    }
    focus(w);
    markChanged();
}

void toggleMaximize(Window* w) {
    if (!w || !(w->flags & WF_RESIZE) || (w->flags & WF_NOMAX)) return;
    Rect was = w->frame;
    if (w->maximized || w->snapped) {
        w->maximized = false; w->snapped = 0;
        w->radius = RADIUS;
        w->setFrame(w->restoreFrame);
    } else {
        w->restoreFrame = w->frame;
        w->maximized = true;
        w->radius = 0;
        w->setFrame(workAreaFor(w));
    }
    if (g_anim.stretch && !w->animKind && shown(w)) {
        w->animFrom = was;
        w->animKind = 5;
        w->animT0 = nowMs();
        damage(was);
    }
    { appguard::Scope guard(w); w->onResize(); }
    w->invalidate();
    markChanged();
}

// -1 и 1 это половины, 2..5 четверти экрана: слева сверху, справа сверху, слева снизу, справа снизу.
static Rect snapRect(Rect wa, int side) {
    int halfW = wa.w / 2, halfH = wa.h / 2;
    switch (side) {
        case -1: return Rect(wa.x, wa.y, halfW, wa.h);
        case 1:  return Rect(wa.x + halfW, wa.y, wa.w - halfW, wa.h);
        case 2:  return Rect(wa.x, wa.y, halfW, halfH);
        case 3:  return Rect(wa.x + halfW, wa.y, wa.w - halfW, halfH);
        case 4:  return Rect(wa.x, wa.y + halfH, halfW, wa.h - halfH);
        default: return Rect(wa.x + halfW, wa.y + halfH, wa.w - halfW, wa.h - halfH);
    }
}

void snap(Window* w, int side) {
    if (!w || !(w->flags & WF_RESIZE)) return;
    Rect wa = workAreaFor(w);
    if (side == 0) { if (w->maximized || w->snapped) toggleMaximize(w); return; }
    if (!w->maximized && !w->snapped) w->restoreFrame = w->frame;
    w->maximized = false;
    w->snapped = side;
    w->radius = RADIUS;
    w->setFrame(snapRect(wa, side));
    { appguard::Scope guard(w); w->onResize(); }
    w->invalidate();
    markChanged();
}

// Раскладка обычных окон по политике. Зовётся при любом изменении набора окон (шаг wm
// после markChanged), поэтому обязана быть идемпотентной: окна на своих местах не трогаем.
void relayout() {
    if (g_policy == wmpolicy::FLOAT) {
        for (int i = 0; i < g_n; ++i) {
            Window* w = g_wins[i];
            if (!w->tiled) continue;
            w->tiled = false;
            if (w->dead || w->maximized || w->floatFrame.empty()) continue;
            w->setFrame(w->floatFrame);
            { appguard::Scope guard(w); w->onResize(); }
            w->invalidate();
        }
        return;
    }
    bool done[MAX_WIN] = {};
    Window* group[MAX_WIN];
    Rect frames[MAX_WIN];
    for (int i = 0; i < g_n; ++i) {
        if (done[i] || !tileable(g_wins[i])) continue;
        Rect wa = workAreaFor(g_wins[i]);
        int n = 0;
        for (int j = i; j < g_n; ++j) {
            if (done[j] || !tileable(g_wins[j]) || !(workAreaFor(g_wins[j]) == wa)) continue;
            done[j] = true;
            Window* w = g_wins[j];
            int k = n++;
            while (k > 0 && group[k - 1]->tileSeq > w->tileSeq) { group[k] = group[k - 1]; --k; }
            group[k] = w;
        }
        wmpolicy::arrange(g_policy, wa, n, g_policyParams, frames);
        for (int k = 0; k < n; ++k) {
            Window* w = group[k];
            if (!w->tiled) { w->floatFrame = w->snapped ? w->restoreFrame : w->frame; w->tiled = true; }
            w->snapped = 0;
            if (w->frame == frames[k]) continue;
            w->setFrame(frames[k]);
            { appguard::Scope guard(w); w->onResize(); }
            w->invalidate();
        }
    }
}

void setPolicy(wmpolicy::Kind k) {
    if (k >= wmpolicy::KIND_COUNT) k = wmpolicy::FLOAT;
    if (k == g_policy) return;
    g_policy = k;
    relayout();
    markChanged();
    damageAll();
}
wmpolicy::Kind policy() { return g_policy; }
void setPolicyParams(const wmpolicy::Params& p) { g_policyParams = p; relayout(); markChanged(); }
wmpolicy::Params policyParams() { return g_policyParams; }
void cyclePolicy() { setPolicy((wmpolicy::Kind)((g_policy + 1) % wmpolicy::KIND_COUNT)); }

void toggleFloating(Window* w) {
    if (!w || w->dead) return;
    w->floating = !w->floating;
    if (w->floating && w->tiled) {
        w->tiled = false;
        if (!w->floatFrame.empty()) { w->setFrame(w->floatFrame); { appguard::Scope guard(w); w->onResize(); } w->invalidate(); }
        raise(w);
    }
    markChanged();
}

void promote(Window* w) {
    if (!w || !w->tiled) return;
    u32 least = w->tileSeq;
    for (int i = 0; i < g_n; ++i) if (g_wins[i]->tiled && g_wins[i]->tileSeq < least) least = g_wins[i]->tileSeq;
    if (least == w->tileSeq) return;
    for (int i = 0; i < g_n; ++i) if (g_wins[i]->tileSeq == least) g_wins[i]->tileSeq = w->tileSeq;
    w->tileSeq = least;
    markChanged();
}

void closeTransients(Window* except) {
    for (int i = g_n - 1; i >= 0; --i) {
        Window* t = g_wins[i];
        if ((t->flags & WF_TRANSIENT) && t != except && !t->dead) t->close();
    }
}

void showDesktop() {
    bool any = false;
    for (int i = 0; i < g_n; ++i) {
        Window* w = g_wins[i];
        if (!(w->flags & (WF_SHELL | WF_POPUP | WF_DESKTOP)) && !w->minimized && !w->dead && w->visible) { minimize(w); any = true; }
    }
    if (!any) {
        for (int i = 0; i < g_n; ++i) {
            Window* w = g_wins[i];
            if (!(w->flags & (WF_SHELL | WF_POPUP | WF_DESKTOP)) && w->minimized && !w->dead) restore(w);
        }
    }
}

void parkWindows(bool park) {
    for (int i = 0; i < g_n; ++i) {
        Window* w = g_wins[i];
        if ((w->flags & (WF_SHELL | WF_POPUP | WF_DESKTOP)) || w->dead) continue;
        if (park && !w->minimized && w->visible) { w->parked = true; minimize(w); }
        else if (!park && w->parked) { w->parked = false; restore(w); }
    }
}

int count() { return g_n; }
Window* at(int i) { return (i >= 0 && i < g_n) ? g_wins[i] : nullptr; }

void damage(Rect r) { g_damage.add(r.intersect(Rect(0, 0, g_W, g_H))); }

void damageAll() { g_damage.clear(); damage(Rect(0, 0, g_W, g_H)); }

void setLowPower(bool on) {
    if (g_lowPower == on) return;
    g_lowPower = on;
    for (int i = 0; i < g_n; ++i) g_wins[i]->invalidate();
    damageAll();
}
bool lowPower() { return g_lowPower; }

int workspace() { return g_workspace; }
int workspaceCount() { return g_workspaces; }
void setWorkspaceCount(int count) {
    g_workspaces = iclamp(count, 1, 9);
    // Столов стало меньше: окна с убранных иначе остались бы там, куда уже не попасть.
    for (int i = 0; i < g_n; ++i) if (g_wins[i]->workspace >= g_workspaces) g_wins[i]->workspace = g_workspaces - 1;
    if (g_workspace >= g_workspaces) setWorkspace(g_workspaces - 1);
    g_changed = true;
    damageAll();
}
void dropWorkspace(int index) {
    if (g_workspaces < 2 || index < 0 || index >= g_workspaces) return;
    auto shift = [index](int& w) { if (w > index || (w == index && w > 0)) --w; };
    for (int i = 0; i < g_n; ++i) shift(g_wins[i]->workspace);
    g_wsFrom = -1;
    shift(g_workspace);
    setWorkspaceCount(g_workspaces - 1);
}
bool alive(const Window* w) { return w && indexOf(w) >= 0 && !w->dead; }
int outputIndex(int x, int y) { int i = fb::outputAt(x, y); return i >= 0 ? i : fb::primaryOutput(); }
void paintWallpaper(Painter& p, int output, Rect to) {
    if (output >= 0 && output < g_targets && g_target[output].hasWall) p.blitScaled(g_target[output].wall, to, true);
    else p.fill(to, rgb(0x1A2030));
}
bool onWorkspace(const Window* w) { return onCurrent(w); }
void setWorkspace(int index) {
    index = iclamp(index, 0, g_workspaces - 1);
    if (index == g_workspace) return;
    if (g_anim.desk != DESK_NONE && animMs(DESK_MS) > 0) {
        g_wsDir = index > g_workspace ? 1 : -1;
        g_wsFrom = g_workspace;
        g_wsT0 = nowMs();
    }
    g_workspace = index;
    if (g_focus && !onCurrent(g_focus)) refocusFrom(g_focus);
    g_changed = true;
    damageAll();
}
void moveToWorkspace(Window* w, int index) {
    if (!w) return;
    w->workspace = iclamp(index, 0, g_workspaces - 1);
    for (int i = 0; i < g_n; ++i) if (g_wins[i]->owner == w) g_wins[i]->workspace = w->workspace;   // и его диалоги
    if (g_focus == w && !onCurrent(w)) refocusFrom(w);
    g_changed = true;
    damageAll();
}
void moveToNextOutput(Window* w) {
    int count = fb::outputCount();
    if (!w || count < 2) return;
    int from = fb::outputAt(w->frame.x + w->frame.w / 2, w->frame.y + w->frame.h / 2);
    if (from < 0) from = fb::primaryOutput();
    int to = from;
    for (int k = 1; k < count; ++k) {
        int i = (from + k) % count;
        if (fb::output(i)->config.enabled) { to = i; break; }
    }
    if (to == from) return;
    Rect a = availableArea(from), b = availableArea(to);
    if (w->maximized) { w->setFrame(b); { appguard::Scope guard(w); w->onResize(); } }
    else {
        int fw = imin(w->frame.w, b.w), fh = imin(w->frame.h, b.h);
        int x = b.x + (w->frame.x - a.x) * imax(1, b.w - fw) / imax(1, a.w - w->frame.w);
        int y = b.y + (w->frame.y - a.y) * imax(1, b.h - fh) / imax(1, a.h - w->frame.h);
        w->setFrame(Rect(iclamp(x, b.x, b.right() - fw), iclamp(y, b.y, b.bottom() - fh), fw, fh));
        { appguard::Scope guard(w); w->onResize(); }
    }
    w->invalidate();
    g_changed = true;
    damageAll();
}
void setRuleHook(Fn<void(Window*)> apply) { g_ruleHook = apply; }

void setCursorStyle(bool dark, int size) {
    damage(g_cursorRect);
    g_cursorDark = dark;
    g_cursorSize = iclamp(size, 16, 96);
    loadCursors();
    g_cursorRect = cursorRectAt(g_mx, g_my);
    damage(g_cursorRect);
    g_hwKind = -1;
}

u32 keyPresses() { return g_keyPresses; }

u64 idleMs() { u64 now = nowMs(); return now > g_lastInputMs ? now - g_lastInputMs : 0; }

void setAnimConfig(const AnimConfig& c) { g_anim = c; }
void setCloseFxHook(void (*hook)(int)) { g_closeFxHook = hook; }
void setCursorTrail(int style) {
    if (style == g_trail.style) return;
    damage(g_trail.lastBounds);
    trail::setStyle(g_trail, style);
    g_trail.lastBounds = Rect();
}
int cursorTrail() { return g_trail.style; }

void startLaunchFeedback(const char* icon) {
    if (!icon || !*icon) { stopLaunchFeedback(); return; }
    bool same = g_launchIcon[0];
    for (int k = 0; same && (icon[k] || g_launchIcon[k]); ++k) same = icon[k] == g_launchIcon[k];
    if (same) return;          // уже прыгает: зовут каждый кадр, прыжок не сбиваем
    int i = 0;
    for (; icon[i] && i < (int)sizeof(g_launchIcon) - 1; ++i) g_launchIcon[i] = icon[i];
    g_launchIcon[i] = 0;
    g_launchStart = g_launchNow = nowMs();
    damage(g_launchRect);
    g_launchRect = launchRectAt(g_mx, g_my);
    damage(g_launchRect);
}

void stopLaunchFeedback() {
    if (!g_launchIcon[0]) return;
    g_launchIcon[0] = 0;
    damage(g_launchRect);
    g_launchRect = Rect();
}
const AnimConfig& animConfig() { return g_anim; }
void setMinimizeTarget(Fn<bool(Window*, Rect&)> find) { g_minimizeTarget = find; }
int animMs(int base) { return g_anim.speed <= 0 ? 0 : base * g_anim.speed / 100; }

void setVsync(bool on) {
    fb::setFlipEnabled(on);
    for (int i = 0; i < g_targets; ++i) g_target[i].flipped.clear();
    damageAll();
}
bool vsync() { return fb::flipEnabled(); }

void setHardwareCursor(bool on) {
    g_hwCursorWanted = on;
    g_hwKind = -1;
    g_hwX = -1;
    damage(g_cursorRect);
}
bool hardwareCursor() { return cursorOnCard(); }
bool videoPlaneActive() { return g_planeWindow != nullptr; }

void setFpsCounter(bool on) {
    g_fpsCounter = on;
    for (int i = 0; i < g_targets; ++i) damage(fpsRect(g_target[i]));
}

void setVideoPlanes(bool on) {
    g_planesOn = on;
    if (!on) dropPlane();
}

void dropVideo(Window* w) { if (g_planeWindow == w) dropPlane(); }

bool presentVideo(Window* w, const Surface& frame, Rect area) {
    if (!g_planesOn || !fb::planeOps() || !cursorOnCard() || !frame.px || !shown(w) || w->minimized || w->animKind) return false;
    Rect screen(w->toScreen(area.x, area.y).x, w->toScreen(area.x, area.y).y, area.w, area.h);
    int out = fb::outputAt(screen.x, screen.y), head = -1, head2 = -1;
    int x0, y0, x1, y1;
    if (out < 0 || out != fb::outputAt(screen.right() - 1, screen.bottom() - 1) || !planeUnobscured(w, screen)) { dropPlane(); return false; }
    if (!fb::outputPoint(out, screen.x, screen.y, x0, y0, head) || !fb::outputPoint(out, screen.right(), screen.bottom(), x1, y1, head2)) { dropPlane(); return false; }
    if (g_planeWindow && g_planeWindow != w) dropPlane();
    fb::PlaneFrame f{ frame.px, frame.stride, frame.w, frame.h, x0, y0, x1 - x0, y1 - y0 };
    if (!fb::planeOps()->show(head, f)) { dropPlane(); return false; }
    g_planeWindow = w;
    g_planeHead = head;
    return true;
}

void setPlacementHooks(Fn<bool(const char*, Rect&)> recall, Fn<void(const char*, Rect)> remember) {
    g_recall = recall;
    g_remember = remember;
}
Rect snapPreviewRect(Rect wa, int side) { return snapRect(wa, side); }

// Замер: step() пропускает большие кадры чаще раза в 7 мс, и bench считал пустые проходы.
BenchSplit g_benchSplit;

u64 benchFrames(int frames) {
    u64 start = pit::ticks();
    u64 wait = 0;
    g_tscCompose = g_tscOutput = 0;
    fb::resetPresentStats();
    for (int i = 0; i < frames; ++i) {
        u64 w0 = tsc();
        while (!fb::frameReady()) {}
        wait += tsc() - w0;
        damageAll();
        flushDamage();
    }
    g_benchSplit = BenchSplit{ wait, g_tscCompose, g_tscOutput, fb::flipEnabled(), {} };
    for (int i = 0; i < fb::MAX_OUTPUTS; ++i) g_benchSplit.outputs[i] = fb::presentStat(i);
    return pit::ticks() - start;
}
BenchSplit benchSplit() { return g_benchSplit; }

void setBackground(Surface* wall) { g_wall = wall; rebindLayers(); damageAll(); }
void setMaterial(Surface* mat) { g_mica = mat; rebindLayers(); for (int i = 0; i < g_n; ++i) g_wins[i]->invalidate(); damageAll(); }

void setKeyHook(Fn<bool(const KeyEvent&)> hook) { g_keyHook = hook; }
void setTitleMenuHook(Fn<void(Window*, int, int)> hook) { g_titleHook = hook; }
void setSuperClickHook(bool (*hook)(int, int)) { g_superClick = hook; }
void setDesktopHook(Fn<void(const MouseEvent&)> hook) { g_deskHook = hook; }
void setChangeHook(Fn<void()> hook) { g_changeHook = hook; }

Point cursorPos() { return Point{ g_mx, g_my }; }
int mouseButtons() { return g_buttons; }
void beginDrag(const DragData& d) {
    if (g_dragOn) return;
    g_drag = d;
    g_dragOn = true;
    g_dragTarget = nullptr;
    g_dragEffect = DROP_NONE;
    g_dragRect = dragRectAt(g_mx, g_my);
    dragUpdate();
}
bool dragActive() { return g_dragOn; }

void setCursorOverride(int kind) { g_cursorOverride = kind; damage(g_cursorRect); }
u8 heldMods() { return keyboard::mods(); }
int fps() { return g_fps; }
const char* backendName() { return "процессор"; }
void setPerfLog(bool on) { g_perfLog = on; g_perfPaint = g_perfFlush = g_perfArea = 0; g_perfFrames = 0; g_perfT = nowMs(); }
bool inputGrab() { return g_op != OP_NONE; }

bool screenshot(Surface& out) {
    if (!out.alloc(g_W, g_H)) return false;
    out.clear(0xFF000000u);
    // Снимок в логическом размере: обрезка и подписи в программе снимков считают в точках.
    for (int n = 0; n < g_targets; ++n) {
        const Target& t = g_target[n];
        for (int y = 0; y < t.logical.h; ++y) {
            const u32* s = t.back.row(y * t.k);
            u32* d = out.row(t.logical.y + y) + t.logical.x;
            for (int x = 0; x < t.logical.w; ++x) d[x] = s[x * t.k] | 0xFF000000u;
        }
    }
    return true;
}

void pointerInput(int x, int y, int buttons, int wheel) {
    touchCursor(false);
    processMouse(iclamp(x, 0, g_W - 1), iclamp(y, 0, g_H - 1), buttons, wheel);
}
void keyInput(const KeyEvent& e) { dispatchKey(e); }
bool copyRegion(Rect r, Surface& out) {
    for (int n = 0; n < g_targets; ++n) {
        const Target& t = g_target[n];
        if (!t.logical.contains(r.x + r.w / 2, r.y + r.h / 2)) continue;
        r = r.intersect(t.logical);
        int k = t.k, w = r.w * k, h = r.h * k;
        if (w <= 0 || h <= 0) return false;
        if ((!out.px || out.w != w || out.h != h) && !out.alloc(w, h)) return false;
        for (int y = 0; y < h; ++y) {
            const u32* s = t.back.row((r.y - t.logical.y) * k + y) + (r.x - t.logical.x) * k;
            u32* d = out.row(y);
            for (int x = 0; x < w; ++x) d[x] = s[x] | 0xFF000000u;
        }
        return true;
    }
    return false;
}

void setFrozen(bool on) { g_frozen = on; }

void setCursorHidden(bool on) {
    g_cursorHidden = on;
    damage(g_cursorRect);
}

// Сторож стола (lib/stallwatch): шаги цикла, выведенные кадры, есть ли что выводить.
volatile u64 g_beat = 0, g_flushes = 0;
volatile int g_beatThread = -1;
volatile bool g_pendingDamage = false;

u32 flushes() { return (u32)g_flushes; }

void stallProbe(StallProbe& p) {
    p.beat = g_beat; p.flushes = g_flushes; p.thread = g_beatThread; p.damagePending = g_pendingDamage;
    p.frameReady = fb::frameReady();
}

void step() {
    ++g_beat;
    g_beatThread = sched::current();
    // Экран заморожен на время прощальной анимации: иначе она рисует в тот же
    // кадровый буфер, а следующий кадр интерфейса её стирает.
    if (g_frozen) return;
    pollInput();
    syncCursorOnCard();
    checkPlane();
    u64 now = nowMs();

    u32 gen = themeGeneration();
    for (int i = 0; i < g_n; ++i) {
        Window* w = g_wins[i];
        if (w->dead) continue;
        if (w->themeGen != gen) {
            w->themeGen = gen;
            // Скругление и высота заголовка живут в теме. Плоские окна (панель,
            // рабочий стол) остаются плоскими, остальным надо пересчитать клиентскую
            // область: размер рамки не меняется, а заголовок может стать другим.
            if (w->radius > 0) w->radius = (w->flags & WF_POPUP) ? RADIUS_L : RADIUS;
            { appguard::Scope guard(w); w->onResize(); }
            w->onThemeChanged();
            w->invalidate();
        }
        if (w->timerMs > 0 && now >= w->nextTimer) {
            w->nextTimer = now + (u64)w->timerMs;
            { appguard::Scope guard(w); w->onTimer(); }
        }
    }
    tickAnimations();
    tickTrail();
    tickLaunch();
    reap();
    if (g_changed) { g_changed = false; relayout(); if (g_changeHook) g_changeHook(); }

    u64 paintFrom = g_perfLog ? nowMs() : 0;
    for (int i = 0; i < g_n; ++i) {
        Window* w = g_wins[i];
        if (w->dead || !w->visible) continue;
        // Окно переехало на монитор другой плотности: текст должен стать чётким сразу.
        if (w->surf.px && w->surf.scale != densityAt(w->frame.x + w->frame.w / 2, w->frame.y + w->frame.h / 2)) w->dirtyAll = true;
        if (w->dirtyAll || w->ndirty) repaint(w);
    }
    if (g_perfLog) g_perfPaint += nowMs() - paintFrom;
    if (g_perfLog && now - g_perfT >= PERF_LOG_MS) {
        if (g_perfFrames) klog::f("wm: кадров %d за %u мс, рисование окон %u мс, сборка и вывод %u мс на кадр, повреждено %u тыс. точек на кадр\n",
                                  g_perfFrames, (unsigned)(now - g_perfT), (unsigned)(g_perfPaint / (u64)g_perfFrames),
                                  (unsigned)(g_perfFlush / (u64)g_perfFrames), (unsigned)(g_perfArea / (u64)g_perfFrames / 1000));
        g_perfPaint = g_perfFlush = g_perfArea = 0; g_perfFrames = 0; g_perfT = now;
    }
    // Счёт кадров идёт и в простое: без движения на экране честный ноль, а не старое число.
    if (now - g_fpsT >= 1000) {
        g_fps = g_frames; g_frames = 0; g_fpsT = now;
        for (int i = 0; g_fpsCounter && i < g_targets; ++i) damage(fpsRect(g_target[i]));
    }
    if (winter::tick(now)) g_winterFrame = true;
    g_pendingDamage = g_damage.count != 0;
    if (!g_damage.count && !g_winterFrame) return;
    // Карта ещё не показала прошлый кадр. Копим повреждения, это и есть ожидание vsync.
    if (!fb::frameReady()) return;
    if (u64 seen = fb::lastFlipMs()) g_clock.anchor(seen * 1000);

    // Кадр не нужен чаще, чем его покажет самый быстрый монитор. Раньше мелкие куски
    // (курсор, анимации) шли без предела: 990 кадров/с на M4800 и M6400, ноутбуки грелись.
    if (g_clock.sameFrame(now * 1000, g_lastCompose * 1000)) return;
    g_lastCompose = now;
    u64 flushFrom = g_perfLog ? nowMs() : 0;
    if (g_perfLog) g_perfArea += (u64)g_damage.area();
    flushDamage();
    ++g_flushes;
    if (g_perfLog) { g_perfFlush += nowMs() - flushFrom; ++g_perfFrames; }
    ++g_frames;
}
}
}
