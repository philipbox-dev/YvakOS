// ЫвакОС - окна с "холстами": программы кольца 3 и графика YScript.
#include "applist.hpp"
#include "../drivers/keyboard.hpp"
#include "../apps/process.hpp"
#include "../lang/script.hpp"
#include "../lang/host.hpp"
#include "../font.hpp"
#include "../framebuffer.hpp"
#include "../lib/string.h"

namespace yvak::desk {
int scriptSink();

namespace {
void drawCanvas(Painter& p, const u32* px, int w, int h, Rect area) {
    if (!px) return;
    Surface s;
    s.px = const_cast<u32*>(px); s.w = w; s.h = h; s.stride = w;
    int dw = area.w, dh = area.w * h / w;
    if (dh > area.h) { dh = area.h; dw = area.h * w / h; }
    Rect d(area.x + (area.w - dw) / 2, area.y + (area.h - dh) / 2, dw, dh);

    p.fill(d, rgb(0x000000));
    Painter::State st = p.save();
    p.clipRect(d);
    Surface& dst = p.surface();
    // Пишем сразу в пиксели поверхности, поэтому и считать надо в них.
    int k = dst.scale;
    Rect clip = p.clipLocal();
    clip = Rect(clip.x * k, clip.y * k, clip.w * k, clip.h * k);
    d = Rect(d.x * k, d.y * k, d.w * k, d.h * k);
    i64 sx = ((i64)w << 16) / imax(1, d.w), sy = ((i64)h << 16) / imax(1, d.h);
    // Холст меньше окна (3D-игры, старые программы): растягиваем со сглаживанием,
    // иначе точки становятся кирпичами. Совпадает с окном - копия точка в точку.
    if (d.w > w || d.h > h) {
        for (int y = imax(d.y, clip.y); y < imin(d.bottom(), clip.bottom()); ++y) {
            i64 fy = (i64)(y - d.y) * sy + (sy >> 1) - 32768;
            if (fy < 0) fy = 0;
            int y0 = (int)(fy >> 16), y1 = y0 + 1 < h ? y0 + 1 : h - 1;
            u32 wy = (u32)((fy >> 8) & 255);
            const u32* r0 = px + (i64)y0 * w;
            const u32* r1 = px + (i64)y1 * w;
            u32* drow = dst.row(y + p.originY());
            for (int x = imax(d.x, clip.x); x < imin(d.right(), clip.right()); ++x) {
                i64 fx = (i64)(x - d.x) * sx + (sx >> 1) - 32768;
                if (fx < 0) fx = 0;
                int x0 = (int)(fx >> 16), x1 = x0 + 1 < w ? x0 + 1 : w - 1;
                u32 wx = (u32)((fx >> 8) & 255);
                u32 a = r0[x0], b = r0[x1], c = r1[x0], e = r1[x1], out = 0;
                for (int sh = 0; sh < 24; sh += 8) {
                    u32 top = ((a >> sh) & 255) * (256 - wx) + ((b >> sh) & 255) * wx;
                    u32 bot = ((c >> sh) & 255) * (256 - wx) + ((e >> sh) & 255) * wx;
                    out |= (((top * (256 - wy) + bot * wy) >> 16) & 255) << sh;
                }
                drow[x + p.originX()] = out | 0xFF000000u;
            }
        }
        p.restore(st);
        return;
    }
    for (int y = imax(d.y, clip.y); y < imin(d.bottom(), clip.bottom()); ++y) {
        int ry = (int)(((y - d.y) * sy) >> 16);
        if (ry >= h) ry = h - 1;
        const u32* srow = px + (i64)ry * w;
        u32* drow = dst.row(y + p.originY());
        for (int x = imax(d.x, clip.x); x < imin(d.right(), clip.right()); ++x) {
            int rx = (int)(((x - d.x) * sx) >> 16);
            if (rx >= w) rx = w - 1;
            drow[x + p.originX()] = srow[rx] | 0xFF000000u;
        }
    }
    p.restore(st);
}

class ProcWin : public Window {
public:
    int slot;
    Rect area;
    int lastW = process::CW, lastH = process::CH;   // окно создано под холст по умолчанию
    u32 lockBtn = 0;
    bool locked = false;        // мышь у этого окна
    bool sized = false;         // окно уже подстроилось под холст программы
    ProcWin(int s) : Window(programTitle(process::slotName(s)), process::CW, process::CH, WF_NORMAL) {
        solidBg = true;
        slot = s;
        setIcon(programIcon(process::slotName(s)));
        minW = 320; minH = 240;
        setTimer(16);
        area = Rect(0, 0, process::CW, process::CH);
    }
    Color background() const override { return rgb(0x000000); }
    void paint(Painter& p) override {
        area = Rect(0, 0, clientW(), clientH());
        if (!process::slotRunning(slot)) {
            p.textIn(area, "Программа завершилась", fonts().sub, rgb(0xEDE6D6), AL_CENTER | AL_VCENTER);
            return;
        }
        process::CanvasView c(slot);
        if (c) drawCanvas(p, c->px, c->w, c->h, area);
    }
    void toCanvas(int x, int y, int& cx, int& cy) {
        process::CanvasView c(slot);
        int cw = c ? c->w : process::CW, ch = c ? c->h : process::CH;
        int dw = area.w, dh = area.w * ch / cw;
        if (dh > area.h) { dh = area.h; dw = area.h * cw / ch; }
        int ox = (area.w - dw) / 2, oy = (area.h - dh) / 2;
        cx = (x - ox) * cw / imax(1, dw);
        cy = (y - oy) * ch / imax(1, dh);
    }
    void onMouse(const MouseEvent& e) override {
        if (!process::slotRunning(slot)) return;
        int cx, cy; toCanvas(e.x, e.y, cx, cy);
        // code: кнопки битами, 1 левая, 2 правая. Старые программы смотрят только на 1.
        u32 btn = ((e.buttons & BTN_LEFT) ? 1u : 0u) | ((e.buttons & BTN_RIGHT) ? 2u : 0u);
        if (e.type == MOUSE_MOVE || e.type == MOUSE_DOWN || e.type == MOUSE_UP)
            process::postEvent(slot, { 2, btn, cx, cy });
        if (e.type == MOUSE_DOWN && e.button == BTN_LEFT) process::postEvent(slot, { 3, 0, cx, cy });
        if (e.type == MOUSE_DOWN && e.button == BTN_RIGHT) process::postEvent(slot, { 3, 2, cx, cy });
        if (e.type == MOUSE_WHEEL) process::postEvent(slot, { process::EV_WHEEL, 0, e.wheel, 0 });
    }
    void onMouseMoved(int dx, int dy, int buttons, int dz) override {
        if (!process::slotRunning(slot)) return;
        u32 btn = ((buttons & BTN_LEFT) ? 1u : 0u) | ((buttons & BTN_RIGHT) ? 2u : 0u);
        process::CanvasView c(slot);
        int cx = (c ? c->w : process::CW) / 2, cy = (c ? c->h : process::CH) / 2;
        if (dx || dy) process::postEvent(slot, { process::EV_MOVE, btn, dx, dy });
        if (btn & ~lockBtn & 1) process::postEvent(slot, { 3, 0, cx, cy });
        if (btn & ~lockBtn & 2) process::postEvent(slot, { 3, 2, cx, cy });
        if (dz) process::postEvent(slot, { process::EV_WHEEL, 0, dz, 0 });
        lockBtn = btn;
    }
    // Программа просит мышь, окно её берёт, когда оно в фокусе. Снял человек - говорим программе.
    void mouseTurn() {
        bool want = process::mouseWanted(slot), have = wm::mouseLock() == this;
        if (want && !have && locked) { locked = false; process::mouseLost(slot); }
        else if (want && !have) { if (wm::focused() == this) { lockBtn = 0; wm::lockMouse(this); locked = true; } else process::mouseLost(slot); }
        else if (!want && have) wm::lockMouse(nullptr);
        if (!want) locked = false;
    }
    bool onKey(const KeyEvent& e) override {
        if (!process::slotRunning(slot)) return false;
        // Отпускание тоже шлём: без него в игре нельзя держать стрелку, а у текста
        // при отпускании код символа не тот, поэтому берём по коду клавиши.
        // x - физическая клавиша (буква латиницей в нижнем регистре или код стрелки): она одна
        // и та же при нажатии и отпускании, в любой раскладке и с Shift.
        u32 code = keyboard::legacyCode({ e.cp, e.key, e.mods, 1 });
        u32 phys = keyboard::legacyCode({ 0, e.key, 0, 1 });
        if (!phys) phys = e.key;
        if (!e.down) {
            process::postEvent(slot, { process::EV_KEYUP, code ? code : phys, (int)phys, 0 });
            return false;   // отпускание нужно и системе: по отпусканию Win открывается Пуск
        }
        if (code || phys) process::postEvent(slot, { 1, code ? code : phys, (int)phys, 0 });
        return true;
    }
    void onTimer() override {
        // Холст сменил размер: окно подстраивается один раз, дальше его тянет человек.
        process::CanvasView c(slot);
        int k = surf.scale > 0 ? surf.scale : 1;
        // Программа сама рисует в размер окна (yg_frame): подгонять окно не надо.
        // И когда форма та же, а точек меньше: 3D-игра убавила подробность ради скорости.
        bool follows = c && c->w == clientW() * k && c->h == clientH() * k;
        bool sameShape = c && sized && iabs(c->w * clientH() - c->h * clientW()) <= (clientW() + clientH()) * 4;
        if (sameShape) follows = true;
        if (c && (c->w != lastW || c->h != lastH) && !follows) {
            lastW = c->w; lastH = c->h;
            sized = true;
            if (!maximized) {
                int fit = 1; while (c->w / fit > 1600 || c->h / fit > 960) ++fit;
                Rect cr = clientRect();
                setFrame(Rect(frame.x, frame.y, frame.w - cr.w + c->w / fit, frame.h - cr.h + c->h / fit));
            }
        }
        if (follows) { lastW = c->w; lastH = c->h; }
        // Размер в настоящих точках: на экране с масштабом 2 программа рисует вдвое крупнее.
        process::reportWindowSize(slot, clientW() * k, clientH() * k);
        mouseTurn();
        char t[64];
        if (process::takeTitle(slot, t, sizeof(t))) setTitle(t);
        if (process::slotRunning(slot) ? process::takeDirty(slot) : false) invalidate();
        if (!process::slotRunning(slot) && !dead) { destroy(); }
    }
    bool onCloseRequest() override {
        if (process::slotRunning(slot)) process::kill(slot);
        return true;
    }
};

u32* g_cv = nullptr;
int g_cw = 0, g_ch = 0;
bool g_dirty = false;

class ScriptWin : public Window {
public:
    ScriptWin(const char* t, int w, int h) : Window(t, w, h, WF_NORMAL) {
        solidBg = true;
        setIcon("app-script");
        minW = 200; minH = 150;
        setTimer(16);
    }
    Color background() const override { return rgb(0x000000); }
    void paint(Painter& p) override {
        if (!g_cv) { p.textIn(Rect(0, 0, clientW(), clientH()), "Окно Ыскрипта пусто", fonts().sub, rgb(0xEDE6D6), AL_CENTER | AL_VCENTER); return; }
        drawCanvas(p, g_cv, g_cw, g_ch, Rect(0, 0, clientW(), clientH()));
    }
    void onTimer() override { if (g_dirty) { g_dirty = false; invalidate(); } }
    bool onKey(const KeyEvent& e) override {
        if (!e.down) return false;
        // Esc останавливает программу и убирает её окно, иначе оно висело бы с последним кадром.
        if (e.key == keyboard::K_ESC && lang::active()) { lang::stop(); close(); return true; }
        if (lang::active()) lang::postEvent(1, (int)keyboard::legacyCode({ e.cp, e.key, e.mods, 1 }), 0);
        return true;
    }
    void onMouse(const MouseEvent& e) override {
        if (!lang::active() || !g_cv) return;
        int cx = e.x * g_cw / imax(1, clientW()), cy = e.y * g_ch / imax(1, clientH());
        if (e.type == MOUSE_MOVE) lang::postEvent(2, cx, cy);
        if (e.type == MOUSE_DOWN) lang::postEvent(3, cx, cy);
    }
    bool onCloseRequest() override {
        if (lang::active()) { lang::postEvent(4, 0, 0); lang::stop(); }
        return true;
    }
};
ScriptWin* g_sw = nullptr;

bool alive(Window* w) {
    if (!w) return false;
    for (int i = 0; i < wm::count(); ++i) if (wm::at(i) == w && !w->dead) return true;
    return false;
}

void sPix(int x, int y, u32 rgbv) {
    if (!g_cv || x < 0 || y < 0 || x >= g_cw || y >= g_ch) return;
    g_cv[y * g_cw + x] = rgbv & 0xFFFFFF;
}
}

static ProcWin* g_pw[process::MAX] = {};

// Окно на слот одно: два окна делили бы между собой флаг нового кадра,
// и видимое так и стояло бы на первом.
Window* openProcessWindow(int slot) {
    if (slot < 0 || slot >= process::MAX) return nullptr;
    if (alive(g_pw[slot])) { wm::focus(g_pw[slot]); return g_pw[slot]; }
    ProcWin* w = new ProcWin(slot);
    g_pw[slot] = w;
    w->centerOn(nullptr);
    wm::add(w, true);
    return w;
}

Window* scriptWindow() { return alive(g_sw) ? g_sw : nullptr; }

void scriptWindowOpen(const char* title, int w, int h) {
    w = iclamp(w, 16, 1600); h = iclamp(h, 16, 1200);
    if (g_cv) freeBytes(g_cv);
    g_cv = (u32*)allocBytes((u64)w * h * 4);
    g_cw = w; g_ch = h;
    if (g_cv) for (int i = 0; i < w * h; ++i) g_cv[i] = 0x101828;
    if (alive(g_sw)) { g_sw->setTitle(title); g_sw->setClientSize(w, h); wm::focus(g_sw); }
    else {
        g_sw = new ScriptWin(title, w, h);
        g_sw->centerOn(nullptr);
        wm::add(g_sw, true);
    }
    g_dirty = true;
}
}

namespace yvak::host {
using namespace yvak::desk;
bool winOpen(const char* title, int w, int h) { scriptWindowOpen(title && title[0] ? title : "Ыскрипт", w, h); return true; }
void winClear(u32 c) { if (g_cv) for (int i = 0; i < g_cw * g_ch; ++i) g_cv[i] = c & 0xFFFFFF; g_dirty = true; }
void winRect(int x, int y, int w, int h, u32 c) {
    for (int j = imax(0, y); j < imin(g_ch, y + h); ++j)
        for (int i = imax(0, x); i < imin(g_cw, x + w); ++i) g_cv[j * g_cw + i] = c & 0xFFFFFF;
    g_dirty = true;
}
void winPixel(int x, int y, u32 c) { sPix(x, y, c); g_dirty = true; }
void winLine(int x0, int y0, int x1, int y1, u32 c) {
    int dx = x1 - x0, dy = y1 - y0, ax = dx < 0 ? -dx : dx, ay = dy < 0 ? -dy : dy;
    int sx = dx < 0 ? -1 : 1, sy = dy < 0 ? -1 : 1, err = (ax > ay ? ax : -ay) / 2;
    for (int guard = 0; guard < 10000; ++guard) {
        sPix(x0, y0, c);
        if (x0 == x1 && y0 == y1) break;
        int e2 = err;
        if (e2 > -ax) { err -= ay; x0 += sx; }
        if (e2 < ay) { err += ax; y0 += sy; }
    }
    g_dirty = true;
}
void winText(int x, int y, const char* s, u32 c) {
    if (!g_cv) return;

    Surface surf; surf.px = g_cv; surf.w = g_cw; surf.h = g_ch; surf.stride = g_cw;
    for (int i = 0; i < g_cw * g_ch; ++i) g_cv[i] |= 0xFF000000u;
    Painter p(surf);
    p.text(x, y, s, fonts().body, rgb(c));
    for (int i = 0; i < g_cw * g_ch; ++i) g_cv[i] &= 0xFFFFFF;
    g_dirty = true;
}
void winFlush() { g_dirty = true; }
bool winPoll(int&, int&, int&) { return false; }
}
