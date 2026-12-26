// ЫвакОС - Доска: интерактивная доска для урока по мотивам OpenBoard. Обычное окно,
// открывается развёрнутым; снизу панель с инструментами, цветами, толщиной, масштабом, фоном и страницами.
// Каждое касание рисует своё: два человека двумя стилусами пишут одновременно.
// Палец в инструменте "Рука" двигает доску. Ничего не сохраняется: доска на урок.
#include "applist.hpp"
#include "board_model.hpp"
#include "board_ink.hpp"
#include "../lib/string.h"
#include "../drivers/touch.hpp"
#include "../drivers/keyboard.hpp"
#include "../lib/new.hpp"

namespace yvak::desk {
namespace {
using namespace yvak::ui;
using namespace board;

constexpr int BAR_H = 76, BTN = 52, SW = 38, GAPG = 18;
constexpr int MAX_PAGES = 30;
constexpr int MAX_TOUCH = 12;
constexpr float MIN_STEP = 2.f;     // точки штриха не чаще, чем через 2 точки экрана
constexpr float STRING = 2.0f;      // длина ниточки стабилизатора, в точках экрана
constexpr int ZOOMS[] = { 25, 33, 50, 67, 80, 100, 125, 150, 200, 300, 400 };
constexpr int NZOOM = sizeof(ZOOMS) / sizeof(ZOOMS[0]);
constexpr u32 COLORS[] = { 0xFF1A1E29, 0xFF2F5BC4, 0xFFD63B26, 0xFF2F8A4E, 0xFFF2B229, 0xFF8E44AD, 0xFFFFFFFF, 0xFF8A8F99 };
constexpr int NCOL = sizeof(COLORS) / sizeof(COLORS[0]);
constexpr int WIDTHS[] = { 2, 4, 7, 12, 20 };
constexpr int NWID = sizeof(WIDTHS) / sizeof(WIDTHS[0]);
constexpr int CELLS[] = { 20, 30, 40, 60, 80 };
constexpr int NCELL = sizeof(CELLS) / sizeof(CELLS[0]);

enum Bg : u8 { BG_GRID, BG_LINES, BG_DOTS, BG_PLAIN };
enum Board3 : u8 { B_WHITE, B_DARK, B_GREEN };
constexpr const char* BG_NAMES[] = { "Клетка", "Линейка", "Точки", "Чисто" };
constexpr const char* BOARD_NAMES[] = { "Белая", "Тёмная", "Зелёная" };
constexpr u32 BOARD_COL[] = { 0xFFFCFCF8, 0xFF1F2430, 0xFF2D5A3D };
constexpr u32 GRID_COL[] = { 0xFFD3DAE6, 0xFF38404F, 0xFF4A7558 };
constexpr u32 GRID_MAJOR[] = { 0xFFAFBBCF, 0xFF4E586B, 0xFF5F8C6D };

struct ToolBtn { Tool tool; const char* icon; const char* name; };
constexpr ToolBtn TOOLS[] = {
    { T_PEN, "pencil", "Ручка" }, { T_MARKER, "highlighter", "Маркер" }, { T_LINE, nullptr, "Линия" },
    { T_ARROW, "move-up-right", "Стрелка" }, { T_RECT, "square", "Прямоугольник" }, { T_ELLIPSE, "circle", "Эллипс" },
    { T_ERASER, "eraser", "Ластик" }, { T_MOVE, "hand", "Рука" }, { T_LASER, nullptr, "Указка" },
};
constexpr int NTOOLS = sizeof(TOOLS) / sizeof(TOOLS[0]);

// Что лежит на панели: по прямоугольнику на каждую кнопку.
enum BtnKind : u8 { K_TOOL, K_COLOR, K_WIDTH, K_UNDO, K_REDO, K_ZOUT, K_ZOOM, K_ZIN, K_BG, K_PREV, K_PAGE, K_NEXT, K_ADD, K_CLEAR, K_EXIT };
struct Hit { BtnKind k; int arg; Rect r; };

struct Touching {
    bool used = false;
    u32 key = 0;            // (рамка << 8) | номер касания; 0xFFFF - мышь
    int stroke = -1;
    bool inBar = false, panning = false;
    int sx = 0, sy = 0, lx = 0, ly = 0;     // начало и последняя точка на экране
    Action* erase = nullptr;
    u8* mask = nullptr;     // покрытие штриха, который сейчас ведут (размером с запас)
    float fx = 0, fy = 0;   // точка на ниточке: идёт за пальцем, но не за дрожью
};

struct Laser { int x, y; u64 t; };
constexpr int LASER_N = 48;

class Board : public Window {
public:
    Page* pages[MAX_PAGES] = {};
    int npages = 0, cur = 0;
    Tool tool = T_PEN;
    int color = 0, width = 1;
    int bg = BG_GRID, board = B_WHITE, cell = 2;
    bool bgMenu = false;
    u64 clearArmed = 0;
    Surface cache;
    bool cacheDirty = true;
    u8* scratch = nullptr;  // общая маска для перерисовки, после каждого штриха чистится
    int maskW = 0, maskH = 0;
    Hit hits[64];
    int nhits = 0;
    Touching tch[MAX_TOUCH];
    Laser laser[LASER_N];
    int nlaser = 0;
    char toast[80] = "";
    u64 toastAt = 0;

    Board() : Window("Доска", 1200, 760, WF_NORMAL) {
        minW = 900; minH = 500;
        setIcon("app-board");
        bg = iclamp(cfgInt("board.bg", BG_GRID), 0, 3);
        board = iclamp(cfgInt("board.color", B_WHITE), 0, 2);
        cell = iclamp(cfgInt("board.cell", 2), 0, NCELL - 1);
        if (board != B_WHITE) color = 6;
        addPage();
        touch::wantContacts();
        touch::Contact junk;
        while (touch::pollContact(junk)) {}
        wm::setTouchGrab(this);
        setTimer(10);
    }
    ~Board() override {
        if (wm::touchGrab() == this) wm::setTouchGrab(nullptr);
        for (auto& t : tch) { delete t.erase; freeBytes(t.mask); }
        freeBytes(scratch);
        for (int i = 0; i < npages; ++i) delete pages[i];
        cache.release();
    }

    Page& pg() { return *pages[cur]; }
    void addPage() {
        if (npages >= MAX_PAGES) { say("Больше 30 страниц не помещается"); return; }
        Page* p = new Page();
        if (!p) return;
        pages[npages] = p;
        cur = npages++;
        cacheDirty = true;
    }
    void say(const char* s) { int i = 0; for (; s[i] && i < 79; ++i) toast[i] = s[i]; toast[i] = 0; toastAt = wm::nowMs(); invalidate(); }

    int canvasH() const { return clientH() - BAR_H; }
    int scaleK() const { return surf.scale > 0 ? surf.scale : 1; }

    // Мир (1/16 точки) <-> экран окна (логические точки).
    Pt toWorld(int x, int y) {
        const Page& p = pg();
        return Pt{ p.viewX + (i32)((i64)x * SUB * 100 / p.zoom), p.viewY + (i32)((i64)y * SUB * 100 / p.zoom) };
    }
    Pt toWorldF(float x, float y) {
        const Page& p = pg();
        return Pt{ p.viewX + (i32)(x * SUB * 100 / p.zoom), p.viewY + (i32)(y * SUB * 100 / p.zoom) };
    }
    float sxOf(i32 wx) { const Page& p = pg(); return (float)(wx - p.viewX) * (float)p.zoom / (100.f * SUB); }
    float syOf(i32 wy) { const Page& p = pg(); return (float)(wy - p.viewY) * (float)p.zoom / (100.f * SUB); }

    // ---------- рисование ----------
    void drawBackground(Painter& p) {
        int W = clientW(), H = canvasH();
        p.fill(Rect(0, 0, W, H), BOARD_COL[board]);
        if (bg == BG_PLAIN) return;
        const Page& pp = pg();
        i32 step = CELLS[cell] * SUB;
        float px = (float)CELLS[cell] * pp.zoom / 100;
        if (px < 6) return;                                    // слишком мелко: сетка была бы кашей
        i64 fx = pp.viewX / step - (pp.viewX < 0 ? 1 : 0), fy = pp.viewY / step - (pp.viewY < 0 ? 1 : 0);
        for (i64 gy = fy;; ++gy) {
            float y = syOf((i32)(gy * step));
            if (y > H) break;
            bool major = gy % 5 == 0;
            if (bg == BG_GRID || bg == BG_LINES) p.fill(Rect(0, (int)y, W, 1), major && bg == BG_GRID ? GRID_MAJOR[board] : GRID_COL[board]);
            if (bg == BG_DOTS)
                for (i64 gx = fx;; ++gx) {
                    float x = sxOf((i32)(gx * step));
                    if (x > W) break;
                    p.fillCircle(x, y, 1.6f, GRID_MAJOR[board]);
                }
        }
        if (bg == BG_GRID)
            for (i64 gx = fx;; ++gx) {
                float x = sxOf((i32)(gx * step));
                if (x > W) break;
                p.fill(Rect((int)x, 0, 1, H), gx % 5 == 0 ? GRID_MAJOR[board] : GRID_COL[board]);
            }
    }

    static u32 withAlpha(u32 c, u32 a) { return (c & 0x00FFFFFFu) | (a << 24); }
    // Маркер непрозрачный, но светлый: цвет, смешанный с доской. Полупрозрачные куски
    // темнели бы на стыках, а так маркер лежит под чернилами, как текстовыделитель.
    u32 markerColor(u32 c) {
        u32 b = BOARD_COL[board], out = 0xFF000000u;
        for (int sh = 0; sh < 24; sh += 8) {
            u32 x = (c >> sh) & 0xFF, y = (b >> sh) & 0xFF;
            out |= ((x * 40 + y * 60) / 100) << sh;
        }
        return out;
    }

    // ---------- чернила в запас (cache) ----------
    float widthPx(const Stroke& s) { float w = (float)s.width * pg().zoom / 100 / SUB; return w < 1 ? 1 : w; }
    ink::P2 pix(Pt q) { float k = (float)scaleK(); return ink::P2{ sxOf(q.x) * k, syOf(q.y) * k }; }
    u32 inkColor(const Stroke& s) { return s.tool == T_MARKER ? markerColor(s.color) : s.color; }

    bool ensureMasks() {
        if (!cache.px) return false;
        if (scratch && maskW == cache.w && maskH == cache.h) return true;
        u64 n = (u64)cache.w * cache.h;
        freeBytes(scratch);
        scratch = static_cast<u8*>(allocBytes(n));
        if (scratch) memset(scratch, 0, n);
        for (auto& t : tch) if (t.mask) {
            freeBytes(t.mask);
            t.mask = static_cast<u8*>(allocBytes(n));
            if (t.mask) memset(t.mask, 0, n);
        }
        maskW = cache.w; maskH = cache.h;
        return scratch != nullptr;
    }
    ink::Target target(u8* m) {
        ink::Target t;
        t.px = cache.px; t.stride = cache.stride; t.mask = m; t.mstride = cache.w;
        t.cx1 = cache.w; t.cy1 = cache.h;
        return t;
    }
    // Рамка штриха в пикселях запаса, с запасом на толщину.
    Rect pixBounds(const Stroke& s) {
        float k = (float)scaleK(), pad = widthPx(s) * k / 2 + 3;
        int x0 = (int)(sxOf(s.x0) * k - pad), y0 = (int)(syOf(s.y0) * k - pad);
        int x1 = (int)(sxOf(s.x1) * k + pad) + 1, y1 = (int)(syOf(s.y1) * k + pad) + 1;
        if (x0 < 0) x0 = 0;
        if (y0 < 0) y0 = 0;
        if (x1 > cache.w) x1 = cache.w;
        if (y1 > cache.h) y1 = cache.h;
        return Rect(x0, y0, x1 > x0 ? x1 - x0 : 0, y1 > y0 ? y1 - y0 : 0);
    }
    void clearMask(u8* m, Rect r) {
        for (int y = r.y; y < r.y + r.h; ++y) memset(m + (i64)y * cache.w + r.x, 0, (u64)r.w);
    }
    // Штрих целиком в запас через маску m (она должна быть чистой там, где штрих).
    void inkStroke(const Stroke& s, u8* m) {
        ink::Target t = target(m);
        float r = widthPx(s) * scaleK() / 2;
        u32 c = inkColor(s);
        auto cap = [&](ink::P2 a, ink::P2 b) { ink::capsule(t, a, b, r, c); };
        if (s.freehand()) {
            auto pt = [&](int i) { return pix(s.pts[i]); };
            ink::whole(pt, s.pts.n, cap);
            return;
        }
        if (s.pts.n < 2) return;
        ink::P2 a = pix(s.pts[0]), b = pix(s.pts[1]);
        switch (s.tool) {
            case T_LINE: cap(a, b); break;
            case T_ARROW: {
                cap(a, b);
                Painter p(cache);
                float w = widthPx(s);
                float x0 = sxOf(s.pts[0].x), y0 = syOf(s.pts[0].y), x1 = sxOf(s.pts[1].x), y1 = syOf(s.pts[1].y);
                arrowHead(p, x0, y0, x1, y1, w, s.color);
                break;
            }
            case T_RECT: {
                ink::P2 c1{ b.x, a.y }, c2{ a.x, b.y };
                cap(a, c1); cap(c1, b); cap(b, c2); cap(c2, a);
                break;
            }
            case T_ELLIPSE: {
                float cx = (a.x + b.x) / 2, cy = (a.y + b.y) / 2;
                float rx = (b.x > a.x ? b.x - a.x : a.x - b.x) / 2, ry = (b.y > a.y ? b.y - a.y : a.y - b.y) / 2;
                float co = 0.99619470f, sn = 0.08715574f, ux = 1, uy = 0;
                ink::P2 prev{ cx + rx, cy };
                for (int i = 1; i <= 72; ++i) {
                    float nx = ux * co - uy * sn, ny = ux * sn + uy * co;
                    ux = nx; uy = ny;
                    ink::P2 q{ cx + rx * ux, cy + ry * uy };
                    cap(prev, q);
                    prev = q;
                }
                break;
            }
            default: break;
        }
    }

    void arrowHead(Painter& p, float x0, float y0, float x1, float y1, float w, u32 color) {
        float dx = x1 - x0, dy = y1 - y0, len = dx * dx + dy * dy;
        if (len < 1) return;
        float l = __builtin_sqrtf(len);
        float ux = dx / l, uy = dy / l, head = 14 + w * 2.5f;
        float tri[6] = { x1 + ux * w, y1 + uy * w,
                         x1 - ux * head - uy * head * 0.5f, y1 - uy * head + ux * head * 0.5f,
                         x1 - ux * head + uy * head * 0.5f, y1 - uy * head - ux * head * 0.5f };
        p.polygon(tri, 3, color);
    }

    void drawShape(Painter& p, const Stroke& s) {
        float w = (float)s.width * pg().zoom / 100 / SUB;
        if (w < 1) w = 1;
        float x0 = sxOf(s.pts[0].x), y0 = syOf(s.pts[0].y), x1 = sxOf(s.pts[1].x), y1 = syOf(s.pts[1].y);
        switch (s.tool) {
            case T_LINE: p.line(x0, y0, x1, y1, w, s.color); break;
            case T_ARROW: p.line(x0, y0, x1, y1, w, s.color); arrowHead(p, x0, y0, x1, y1, w, s.color); break;
            case T_RECT: {
                float l = x0 < x1 ? x0 : x1, r = x0 < x1 ? x1 : x0, t = y0 < y1 ? y0 : y1, b = y0 < y1 ? y1 : y0;
                p.line(l, t, r, t, w, s.color); p.line(r, t, r, b, w, s.color);
                p.line(r, b, l, b, w, s.color); p.line(l, b, l, t, w, s.color);
                break;
            }
            case T_ELLIPSE: {
                float cx = (x0 + x1) / 2, cy = (y0 + y1) / 2, rx = (x1 > x0 ? x1 - x0 : x0 - x1) / 2, ry = (y1 > y0 ? y1 - y0 : y0 - y1) / 2;
                // Ломаная из 72 точек: синус и косинус через поворот, без таблиц.
                float c = 0.99619470f, sn = 0.08715574f, ux = 1, uy = 0;
                float px = cx + rx, py = cy;
                for (int i = 1; i <= 72; ++i) {
                    float nx = ux * c - uy * sn, ny = ux * sn + uy * c;
                    ux = nx; uy = ny;
                    float qx = cx + rx * ux, qy = cy + ry * uy;
                    p.line(px, py, qx, qy, w, s.color);
                    px = qx; py = qy;
                }
                break;
            }
            default: break;
        }
    }

    // Хвост штриха, который ведут: от середины последнего отрезка до самой точки. В запас
    // он попадёт, когда придёт следующая точка или палец поднимут, а пока рисуется сверху.
    void drawTail(Painter& p, const Stroke& s) {
        if (!s.pts.n) return;
        float w = widthPx(s);
        u32 c = inkColor(s);
        float bx = sxOf(s.pts[s.pts.n - 1].x), by = syOf(s.pts[s.pts.n - 1].y);
        if (s.pts.n == 1) { p.fillCircle(bx, by, w / 2, c); return; }
        float ax = (sxOf(s.pts[s.pts.n - 2].x) + bx) / 2, ay = (syOf(s.pts[s.pts.n - 2].y) + by) / 2;
        p.line(ax, ay, bx, by, w, c);
        if (w > 2.5f) p.fillCircle(bx, by, w / 2, c);
    }

    bool onScreen(const Stroke& s) {
        float x0 = sxOf(s.x0), x1 = sxOf(s.x1), y0 = syOf(s.y0), y1 = syOf(s.y1);
        return x1 > -50 && y1 > -50 && x0 < clientW() + 50 && y0 < canvasH() + 50;
    }

    void rebuild() {
        int k = scaleK();
        int W = clientW() * k, H = canvasH() * k;
        if (W <= 0 || H <= 0) return;
        if (cache.w != W || cache.h != H) { cache.release(); if (!cache.alloc(W, H)) return; }
        cache.scale = k;
        ensureMasks();
        Painter p(cache);
        drawBackground(p);
        Page& pp = pg();
        // Два прохода: сначала маркер, потом всё остальное поверх.
        for (int pass = 0; pass < 2; ++pass)
        for (int i = 0; i < pp.strokes.n; ++i) {
            const Stroke& s = *pp.strokes[i];
            if (!s.alive || (s.tool == T_MARKER) != (pass == 0)) continue;
            // Фигура в работе рисуется поверх, не в запас: она ещё тянется. Штрих в работе
            // идёт через свою маску, чтобы дальше дорисовываться без швов.
            Touching* own = nullptr;
            bool live = false;
            for (auto& t : tch) if (t.used && t.stroke == i) { if (s.freehand()) own = &t; else live = true; }
            if (live || !onScreen(s)) continue;
            if (own && own->mask) {
                memset(own->mask, 0, (u64)cache.w * cache.h);
                inkStroke(s, own->mask);
            } else if (scratch) {
                inkStroke(s, scratch);
                clearMask(scratch, pixBounds(s));
            }
        }
        cacheDirty = false;
    }

    void paint(Painter& p) override {
        if (cacheDirty || !cache.px) rebuild();
        if (cache.px) p.blitPixels(cache, 0, 0);
        // Фигуры, которые сейчас тянут, и указка.
        for (auto& t : tch) {
            if (!t.used || t.stroke < 0 || t.stroke >= pg().strokes.n) continue;
            const Stroke& s = *pg().strokes[t.stroke];
            if (s.freehand()) drawTail(p, s);
            else if (s.pts.n >= 2) drawShape(p, s);
        }
        u64 now = wm::nowMs();
        for (int i = 0; i < nlaser; ++i) {
            u64 age = now - laser[i].t;
            if (age > 700) continue;
            u32 a = (u32)(255 - age * 255 / 700);
            p.fillCircle((float)laser[i].x, (float)laser[i].y, 4 + 6.f * a / 255, withAlpha(0xFFFF2020, a));
        }
        paintBar(p);
        if (toast[0] && now - toastAt < 2500) {
            const Fonts& F = fonts();
            int tw = 420;
            Rect r((clientW() - tw) / 2, canvasH() - 64, tw, 44);
            p.fillRound(r, 10, 0xE01A1E29);
            p.textIn(r, toast, F.body, 0xFFFFFFFF, AL_CENTER | AL_VCENTER);
        }
    }

    // ---------- панель ----------
    void addHit(BtnKind k, int arg, Rect r) { if (nhits < 64) hits[nhits++] = Hit{ k, arg, r }; }

    void layoutBar() {
        nhits = 0;
        int y = canvasH() + (BAR_H - BTN) / 2, x = 16;
        for (int i = 0; i < NTOOLS; ++i) { addHit(K_TOOL, i, Rect(x, y, BTN, BTN)); x += BTN + 4; }
        x += GAPG;
        for (int i = 0; i < NCOL; ++i) { addHit(K_COLOR, i, Rect(x, y + (BTN - SW) / 2, SW, SW)); x += SW + 6; }
        x += GAPG;
        for (int i = 0; i < NWID; ++i) { addHit(K_WIDTH, i, Rect(x, y + (BTN - SW) / 2, SW, SW)); x += SW + 4; }
        x += GAPG;
        addHit(K_UNDO, 0, Rect(x, y, BTN, BTN)); x += BTN + 4;
        addHit(K_REDO, 0, Rect(x, y, BTN, BTN)); x += BTN + GAPG;
        addHit(K_ZOUT, 0, Rect(x, y, BTN, BTN)); x += BTN;
        addHit(K_ZOOM, 0, Rect(x, y, 64, BTN)); x += 64;
        addHit(K_ZIN, 0, Rect(x, y, BTN, BTN)); x += BTN + GAPG;
        addHit(K_BG, 0, Rect(x, y, BTN, BTN)); x += BTN + GAPG;
        // Справа: страницы, очистить, выйти.
        int rx = clientW() - 16 - BTN;
        addHit(K_CLEAR, 0, Rect(rx, y, BTN, BTN)); rx -= BTN + GAPG;
        addHit(K_ADD, 0, Rect(rx, y, BTN, BTN)); rx -= BTN + 4;
        addHit(K_NEXT, 0, Rect(rx, y, BTN, BTN)); rx -= 64;
        addHit(K_PAGE, 0, Rect(rx, y, 64, BTN)); rx -= BTN;
        addHit(K_PREV, 0, Rect(rx, y, BTN, BTN));
        if (bgMenu) {
            Rect m = bgMenuRect();
            int bx = m.x + 16, by = m.y + 40;
            for (int i = 0; i < 4; ++i) addHit(K_BG, 10 + i, Rect(bx + i * 104, by, 96, 44));
            by += 84;
            for (int i = 0; i < 3; ++i) addHit(K_BG, 20 + i, Rect(bx + i * 104, by, 96, 44));
            by += 84;
            for (int i = 0; i < NCELL; ++i) addHit(K_BG, 30 + i, Rect(bx + i * 80, by, 72, 44));
        }
    }

    Rect bgMenuRect() {
        for (int i = 0; i < nhits; ++i) if (hits[i].k == K_BG && hits[i].arg == 0) {
            int w = 448, h = 270;
            int x = iclamp(hits[i].r.x - w / 2, 8, clientW() - w - 8);
            return Rect(x, canvasH() - h - 10, w, h);
        }
        return Rect(0, 0, 0, 0);
    }

    void paintButton(Painter& p, Rect r, bool on, const char* icon, Color ink) {
        p.fillRound(r, 10, on ? 0xFFE04A33 : 0xFFF3F1EA);
        if (on) ink = 0xFFFFFFFF;
        if (icon) p.iconCentered(icon, 26, r, ink);
    }

    void paintBar(Painter& p) {
        const Fonts& F = fonts();
        int W = clientW(), y0 = canvasH();
        p.fill(Rect(0, y0, W, BAR_H), 0xFFFBF7EE);
        p.fill(Rect(0, y0, W, 2), 0xFF1A1E29);
        layoutBar();
        Color ink = 0xFF1A1E29;
        for (int i = 0; i < nhits; ++i) {
            const Hit& h = hits[i];
            Rect r = h.r;
            switch (h.k) {
                case K_TOOL: {
                    const ToolBtn& tb = TOOLS[h.arg];
                    bool on = tool == tb.tool;
                    paintButton(p, r, on, tb.icon, ink);
                    Color c = on ? 0xFFFFFFFF : ink;
                    if (tb.tool == T_LINE) p.line(r.x + 15.f, r.bottom() - 15.f, r.right() - 15.f, r.y + 15.f, 3, c);
                    if (tb.tool == T_LASER) { p.fillCircle(r.x + r.w / 2.f, r.y + r.h / 2.f, 8, 0xFFFF2020); p.strokeCircle(r.x + r.w / 2.f, r.y + r.h / 2.f, 13, 2, c); }
                    break;
                }
                case K_COLOR: {
                    float cx = r.x + r.w / 2.f, cy = r.y + r.h / 2.f;
                    if (h.arg == color) p.strokeCircle(cx, cy, r.w / 2.f, 3, 0xFFE04A33);
                    p.fillCircle(cx, cy, r.w / 2.f - 5, COLORS[h.arg]);
                    p.strokeCircle(cx, cy, r.w / 2.f - 5, 1, 0xFF8A8F99);
                    break;
                }
                case K_WIDTH: {
                    float cx = r.x + r.w / 2.f, cy = r.y + r.h / 2.f;
                    if (h.arg == width) p.fillRound(r, 8, 0xFFE8E2D4);
                    float d = (float)WIDTHS[h.arg]; if (d > 22) d = 22; if (d < 3) d = 3;
                    p.fillCircle(cx, cy, d / 2, COLORS[color] == 0xFFFFFFFF ? 0xFF8A8F99 : COLORS[color]);
                    break;
                }
                case K_UNDO: paintButton(p, r, false, "undo-2", pg().canUndo() ? ink : 0xFFB8BCC6); break;
                case K_REDO: paintButton(p, r, false, "redo-2", pg().canRedo() ? ink : 0xFFB8BCC6); break;
                case K_ZOUT: paintButton(p, r, false, "zoom-out", ink); break;
                case K_ZIN: paintButton(p, r, false, "zoom-in", ink); break;
                case K_ZOOM: {
                    char z[8]; int v = pg().zoom, k = 0;
                    if (v >= 100) z[k++] = (char)('0' + v / 100);
                    if (v >= 10) z[k++] = (char)('0' + v / 10 % 10);
                    z[k++] = (char)('0' + v % 10); z[k++] = '%'; z[k] = 0;
                    p.textIn(r, z, F.bodySemi, ink, AL_CENTER | AL_VCENTER);
                    break;
                }
                case K_BG: if (h.arg == 0) paintButton(p, r, bgMenu, "grid-2x2", ink); break;
                case K_PREV: paintButton(p, r, false, "chevron-left", cur > 0 ? ink : 0xFFB8BCC6); break;
                case K_NEXT: paintButton(p, r, false, "chevron-right", cur + 1 < npages ? ink : 0xFFB8BCC6); break;
                case K_ADD: paintButton(p, r, false, "file-plus", ink); break;
                case K_PAGE: {
                    char s[12]; int k = 0, a = cur + 1, b = npages;
                    if (a >= 10) s[k++] = (char)('0' + a / 10); s[k++] = (char)('0' + a % 10); s[k++] = '/';
                    if (b >= 10) s[k++] = (char)('0' + b / 10); s[k++] = (char)('0' + b % 10); s[k] = 0;
                    p.textIn(r, s, F.bodySemi, ink, AL_CENTER | AL_VCENTER);
                    break;
                }
                case K_CLEAR: paintButton(p, r, clearArmed && wm::nowMs() - clearArmed < 3000, "trash-2", ink); break;
                case K_EXIT: paintButton(p, r, false, "x", ink); break;
            }
        }
        if (bgMenu) paintBgMenu(p);
    }

    void paintBgMenu(Painter& p) {
        const Fonts& F = fonts();
        Rect m = bgMenuRect();
        p.fillRound(m.offset(5, 5), 12, 0x40000000);
        p.fillRound(m, 12, 0xFFFBF7EE);
        p.strokeRound(m, 12, 2, 0xFF1A1E29);
        p.text(m.x + 16, m.y + 12, "Фон", F.bodySemi, 0xFF1A1E29);
        p.text(m.x + 16, m.y + 96, "Доска", F.bodySemi, 0xFF1A1E29);
        p.text(m.x + 16, m.y + 180, "Размер клетки", F.bodySemi, 0xFF1A1E29);
        for (int i = 0; i < nhits; ++i) {
            const Hit& h = hits[i];
            if (h.k != K_BG || h.arg < 10) continue;
            bool on = (h.arg / 10 == 1 && h.arg % 10 == bg) || (h.arg / 10 == 2 && h.arg % 10 == board) || (h.arg / 10 == 3 && h.arg % 10 == cell);
            p.fillRound(h.r, 8, on ? 0xFFE04A33 : 0xFFEDE8DC);
            const char* label = h.arg / 10 == 1 ? BG_NAMES[h.arg % 10] : h.arg / 10 == 2 ? BOARD_NAMES[h.arg % 10] : nullptr;
            char num[8];
            if (!label) { int v = CELLS[h.arg % 10], k = 0; if (v >= 10) num[k++] = (char)('0' + v / 10); num[k++] = (char)('0' + v % 10); num[k] = 0; label = num; }
            p.textIn(h.r, label, F.body, on ? 0xFFFFFFFF : 0xFF1A1E29, AL_CENTER | AL_VCENTER);
        }
    }

    void setZoom(int z, int fx, int fy) {
        Page& p = pg();
        Pt before = toWorld(fx, fy);
        p.zoom = z;
        Pt after = toWorld(fx, fy);
        p.viewX += before.x - after.x; p.viewY += before.y - after.y;
        cacheDirty = true; invalidate();
    }
    void zoomStep(int dir, int fx, int fy) {
        int i = 0; while (i < NZOOM && ZOOMS[i] < pg().zoom) ++i;
        i = iclamp(i + dir, 0, NZOOM - 1);
        setZoom(ZOOMS[i], fx, fy);
    }

    void barTap(int x, int y) {
        layoutBar();
        // Меню фона: щелчок мимо закрывает.
        if (bgMenu && !bgMenuRect().contains(x, y)) {
            bool onBtn = false;
            for (int i = 0; i < nhits; ++i) if (hits[i].k == K_BG && hits[i].arg == 0 && hits[i].r.contains(x, y)) onBtn = true;
            if (!onBtn) { bgMenu = false; invalidate(); return; }
        }
        for (int i = nhits - 1; i >= 0; --i) {
            const Hit& h = hits[i];
            if (!h.r.inset(-3, -6).contains(x, y)) continue;
            switch (h.k) {
                case K_TOOL: tool = TOOLS[h.arg].tool; break;
                case K_COLOR: color = h.arg; if (tool == T_ERASER || tool == T_MOVE || tool == T_LASER) tool = T_PEN; break;
                case K_WIDTH: width = h.arg; if (tool == T_MOVE || tool == T_LASER) tool = T_PEN; break;
                case K_UNDO: pg().undoOne(); cacheDirty = true; break;
                case K_REDO: pg().redoOne(); cacheDirty = true; break;
                case K_ZOUT: zoomStep(-1, clientW() / 2, canvasH() / 2); break;
                case K_ZIN: zoomStep(1, clientW() / 2, canvasH() / 2); break;
                case K_ZOOM: setZoom(100, clientW() / 2, canvasH() / 2); break;
                case K_BG:
                    if (h.arg == 0) bgMenu = !bgMenu;
                    else if (h.arg < 20) { bg = h.arg - 10; setCfgInt("board.bg", bg); cacheDirty = true; }
                    else if (h.arg < 30) {
                        board = h.arg - 20; setCfgInt("board.color", board);
                        // Мел на тёмной доске белый, на белой - чёрный.
                        if (board != B_WHITE && color == 0) color = 6;
                        if (board == B_WHITE && color == 6) color = 0;
                        cacheDirty = true;
                    } else { cell = h.arg - 30; setCfgInt("board.cell", cell); cacheDirty = true; }
                    break;
                case K_PREV: if (cur > 0) { --cur; cacheDirty = true; } break;
                case K_NEXT: if (cur + 1 < npages) { ++cur; cacheDirty = true; } break;
                case K_PAGE: break;
                case K_ADD: addPage(); break;
                case K_CLEAR:
                    if (clearArmed && wm::nowMs() - clearArmed < 3000) { pg().clearAll(); clearArmed = 0; cacheDirty = true; say("Страница очищена. Отменить: стрелка назад"); }
                    else { clearArmed = wm::nowMs(); say("Нажмите ещё раз, чтобы очистить страницу"); }
                    break;
                case K_EXIT: close(); return;
            }
            invalidate();
            return;
        }
    }

    // ---------- касания и мышь ----------
    Touching* slot(u32 key, bool create) {
        for (auto& t : tch) if (t.used && t.key == key) return &t;
        if (!create) return nullptr;
        for (auto& t : tch) if (!t.used) { t = Touching{}; t.used = true; t.key = key; return &t; }
        return nullptr;
    }

    i32 penWidth() const { return WIDTHS[width] * SUB * (tool == T_MARKER ? 3 : 1); }
    i32 eraserR() { return (WIDTHS[width] * 3 + 12) * SUB * 100 / pg().zoom; }

    void down(u32 key, int x, int y) {
        Touching* t = slot(key, true);
        if (!t) return;
        t->sx = t->lx = x; t->sy = t->ly = y;
        t->fx = (float)x; t->fy = (float)y;
        if (y >= canvasH() || (bgMenu && bgMenuRect().contains(x, y))) { t->inBar = true; return; }
        if (bgMenu) { bgMenu = false; invalidate(); }
        Pt w = toWorld(x, y);
        switch (tool) {
            case T_MOVE: t->panning = true; break;
            case T_LASER: addLaser(x, y); break;
            case T_ERASER: eraseAt(*t, w); break;
            default: {
                u32 c = COLORS[color];
                t->stroke = pg().begin(tool, c, penWidth(), w);
                if (t->stroke >= 0 && pg().strokes[t->stroke]->freehand() && ensureMasks()) {
                    u64 n = (u64)cache.w * cache.h;
                    t->mask = static_cast<u8*>(allocBytes(n));
                    if (t->mask) memset(t->mask, 0, n);
                }
                invalidate(Rect(x - 40, y - 40, 80, 80));
            }
        }
    }

    void move(u32 key, int x, int y) {
        Touching* t = slot(key, false);
        if (!t || t->inBar) return;
        int px = t->lx, py = t->ly;
        t->lx = x; t->ly = y;
        if (t->panning) {
            Page& p = pg();
            p.viewX -= (i32)((i64)(x - px) * SUB * 100 / p.zoom);
            p.viewY -= (i32)((i64)(y - py) * SUB * 100 / p.zoom);
            cacheDirty = true; invalidate();
            return;
        }
        if (tool == T_LASER) { addLaser(x, y); return; }
        Pt w = toWorld(x, y);
        if (tool == T_ERASER) { eraseAt(*t, w); return; }
        if (t->stroke < 0) return;
        Stroke& s = *pg().strokes[t->stroke];
        if (s.freehand()) {
            // Стабилизатор "ниточка": точка штриха подтягивается к пальцу, только когда
            // тот ушёл дальше длины нитки. Дрожь в пиксель не доходит до линии вовсе.
            float dx = (float)x - t->fx, dy = (float)y - t->fy, d2 = dx * dx + dy * dy;
            if (d2 <= STRING * STRING) return;
            float d = __builtin_sqrtf(d2), k = (d - STRING) / d;
            t->fx += dx * k; t->fy += dy * k;
            w = toWorldF(t->fx, t->fy);
            // Точки ближе двух точек экрана не берём: мышь и рамка дрожат на пиксель,
            // и кривая через такие точки шла бы зубцами.
            Pt last = s.pts[s.pts.n - 1];
            float ddx = sxOf(w.x) - sxOf(last.x), ddy = syOf(w.y) - syOf(last.y);
            if (ddx * ddx + ddy * ddy < MIN_STEP * MIN_STEP) return;
        }
        if (!pg().extend(t->stroke, w)) return;
        if (!s.freehand()) { invalidate(Rect(0, 0, clientW(), canvasH())); return; }
        if (cacheDirty || !cache.px || !t->mask) { invalidate(); return; }   // перерисовка нарисует всё
        int j = s.pts.n - 1;
        ink::Target tg = target(t->mask);
        float r = widthPx(s) * scaleK() / 2;
        u32 c = inkColor(s);
        auto pt = [&](int i) { return pix(s.pts[i]); };
        ink::piece(pt, j, [&](ink::P2 a, ink::P2 b) { ink::capsule(tg, a, b, r, c); });
        // Перерисовать кусок и оба хвоста, старый и новый.
        float x0 = 1e9f, y0 = 1e9f, x1 = -1e9f, y1 = -1e9f;
        for (int i = j - 2 < 0 ? 0 : j - 2; i <= j; ++i) {
            float px = sxOf(s.pts[i].x), py = syOf(s.pts[i].y);
            if (px < x0) x0 = px;
            if (px > x1) x1 = px;
            if (py < y0) y0 = py;
            if (py > y1) y1 = py;
        }
        int pad = (int)widthPx(s) + 4;
        invalidate(Rect((int)x0 - pad, (int)y0 - pad, (int)(x1 - x0) + 2 * pad + 1, (int)(y1 - y0) + 2 * pad + 1));
    }

    void up(u32 key, int x, int y) {
        Touching* t = slot(key, false);
        if (!t) return;
        if (t->inBar) {
            if (iabs(x - t->sx) < 30 && iabs(y - t->sy) < 30) barTap(t->sx, t->sy);
        } else if (t->stroke >= 0) {
            Stroke& s = *pg().strokes[t->stroke];
            bool tiny = !s.freehand() && iabs(s.pts[0].x - s.pts[1].x) < 2 * SUB && iabs(s.pts[0].y - s.pts[1].y) < 2 * SUB;
            if (tiny) s.alive = false;            // фигуру тыкнули, а не потянули
            else pg().commit(t->stroke);
            if (s.freehand() && t->mask && !cacheDirty && cache.px) {
                ink::Target tg = target(t->mask);
                float r = widthPx(s) * scaleK() / 2;
                u32 c = inkColor(s);
                auto pt = [&](int i) { return pix(s.pts[i]); };
                ink::tail(pt, s.pts.n, [&](ink::P2 a, ink::P2 b) { ink::capsule(tg, a, b, r, c); });
            }
            if (!s.freehand() || s.tool == T_MARKER) cacheDirty = true;
        } else if (t->erase) {
            pg().finishErase(t->erase);
            t->erase = nullptr;
        }
        freeBytes(t->mask);
        *t = Touching{};
        invalidate();
    }

    void eraseAt(Touching& t, Pt w) {
        if (pg().erase(w, eraserR(), t.erase)) { cacheDirty = true; invalidate(); }
    }

    void addLaser(int x, int y) {
        if (nlaser == LASER_N) { for (int i = 1; i < LASER_N; ++i) laser[i - 1] = laser[i]; --nlaser; }
        laser[nlaser++] = Laser{ x, y, wm::nowMs() };
        invalidate();
    }

    void contactToClient(const touch::Contact& c, int& x, int& y) {
        u16 tx = c.x, ty = c.y;
        touch::apply(tx, ty);
        Point o = toScreen(0, 0);           // clientRect() - от рамки окна, нужно от экрана
        x = (int)((i64)tx * (wm::screenW() - 1) / 65535) - o.x;
        y = (int)((i64)ty * (wm::screenH() - 1) / 65535) - o.y;
    }

    void onTimer() override {
        touch::Contact c;
        int guard = 0;
        while (touch::pollContact(c) && guard++ < 512) {
            u32 key = ((u32)c.dev << 8) | c.id;
            int x, y;
            contactToClient(c, x, y);
            bool known = slot(key, false) != nullptr;
            // Касание началось не на доске (окно было под другим): не наше.
            if (!known && (x < 0 || y < 0 || x >= clientW() || y >= clientH() || !focused())) continue;
            if (c.down) { if (!known) down(key, x, y); else move(key, x, y); }
            else if (known) up(key, x, y);
        }
        if (nlaser) {
            u64 now = wm::nowMs();
            while (nlaser && now - laser[0].t > 700) { for (int i = 1; i < nlaser; ++i) laser[i - 1] = laser[i]; --nlaser; }
            invalidate();
        }
        if (toast[0] && wm::nowMs() - toastAt > 2600) { toast[0] = 0; invalidate(); }
    }

    void onResize() override { cacheDirty = true; invalidate(); }

    void onMouse(const MouseEvent& e) override {
        constexpr u32 MOUSE = 0xFFFF;
        if (e.type == MOUSE_WHEEL) { zoomStep(e.wheel > 0 ? 1 : -1, e.x, e.y); return; }
        if (e.type == MOUSE_DOWN && e.button == BTN_LEFT) down(MOUSE, e.x, e.y);
        else if (e.type == MOUSE_MOVE && (e.buttons & BTN_LEFT)) move(MOUSE, e.x, e.y);
        else if (e.type == MOUSE_UP && e.button == BTN_LEFT) up(MOUSE, e.x, e.y);
    }

    bool onKey(const KeyEvent& e) override {
        if (!e.down) return false;
        bool ctrl = e.mods & keyboard::M_CTRL;
        if (ctrl && (e.key == 'z' || e.key == 0x44F)) { pg().undoOne(); cacheDirty = true; invalidate(); return true; }
        if (ctrl && (e.key == 'y' || e.key == 0x43D)) { pg().redoOne(); cacheDirty = true; invalidate(); return true; }
        if (e.key == keyboard::K_ESC) { if (bgMenu) { bgMenu = false; invalidate(); } else close(); return true; }
        if (e.key == '+' || e.key == '=') { zoomStep(1, clientW() / 2, canvasH() / 2); return true; }
        if (e.key == '-') { zoomStep(-1, clientW() / 2, canvasH() / 2); return true; }
        if (e.key == keyboard::K_PGDN) { if (cur + 1 < npages) ++cur; else addPage(); cacheDirty = true; invalidate(); return true; }
        if (e.key == keyboard::K_PGUP) { if (cur > 0) { --cur; cacheDirty = true; invalidate(); } return true; }
        return false;
    }

    Color background() const override { return (Color)BOARD_COL[board]; }
};
}

Window* launchBoard(const char*) {
    Board* b = new Board();
    b->centerOn(nullptr);
    wm::add(b, true);
    wm::toggleMaximize(b);
    return b;
}
}
