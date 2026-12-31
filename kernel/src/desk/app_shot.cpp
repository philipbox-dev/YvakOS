// ЫвакОС - снимки экрана по образцу Spectacle: область, весь экран, окно, задержка,
// курсор, рамка и тень окна, простые пометки поверх снимка.
//
// Снимок делается сразу, а всё остальное работает уже с этой копией. Поэтому экран
// на время выбора области застывает, и выбирать можно хоть меню, хоть подсказку.
// Формат PNG: QOI, который писался раньше, не понимал никто, кроме нас самих.
#include "../ui/locale.hpp"
#include "../audio/audio.hpp"
#include "applist.hpp"
#include "fileutil.hpp"
#include "tg_app.hpp"
#include "../drivers/keyboard.hpp"
#include "../drivers/rtc.hpp"
#include "../fs/ramfs.hpp"
#include "../lib/string.h"
#include "../ui/image.hpp"
#include "../ui/widgets.hpp"
#include "../ui/wm.hpp"

namespace yvak::desk {
void stampName(const char* prefix, char* name, int cap) {
    rtc::DateTime d = rtc::local();
    int k = 0;
    for (const char* c = prefix; *c && k < cap - 18; ++c) name[k++] = *c;
    auto two = [&](int v) { name[k++] = (char)('0' + v / 10 % 10); name[k++] = (char)('0' + v % 10); };
    two(d.year % 100); name[k++] = '-'; two(d.month); name[k++] = '-'; two(d.day);
    name[k++] = ' '; two(d.hour); name[k++] = '.'; two(d.minute); name[k++] = '.'; two(d.second);
    name[k] = 0;
}

namespace {
using keyboard::K_ENTER;
using keyboard::K_ESC;

enum Tool { T_CROP, T_PEN, T_MARKER, T_LINE, T_ARROW, T_RECT, T_ELLIPSE, T_MOSAIC, T_COUNT };
constexpr int MAX_SHAPES = 128, MAX_POINTS = 1024;
constexpr int HANDLE = 7, BAR_H = 44, SHADOW_PAD = 24, MOSAIC_CELL = 12, WAIT_HIDE_MS = 250;
constexpr Color CROP_LINE = rgb(0x22AFC4), DIM = rgba(0x101420, 150), PANEL = rgb(0xFBF7EE), PANEL_INK = rgb(0x161B26);
const Color PALETTE[5] = { rgb(0xE04A33), rgb(0xF2B229), rgb(0x3DBE7E), rgb(0x3D6FE0), rgb(0x161B26) };

void scopy(char* d, const char* s, int cap) { int i = 0; for (; s[i] && i < cap - 1; ++i) d[i] = s[i]; d[i] = 0; }
void scat(char* d, const char* s, int cap) { s = ui::locale::part(s); int n = (int)strlen(d); scopy(d + n, s, cap - n); }
void itos(int v, char* out) {
    char t[12];
    int n = 0;
    do { t[n++] = (char)('0' + v % 10); v /= 10; } while (v);
    for (int i = 0; i < n; ++i) out[i] = t[n - 1 - i];
    out[n] = 0;
}

struct Options {
    bool pointer = true, frame = true, shadow = true;
    int delay = 0;
};
Options g_opt;

struct Shape {
    u8 tool;
    Color color;
    int width;
    int x0, y0, x1, y1;
    int npts;
    i16* pts;        // только у пера и маркера
};

Rect normal(int x0, int y0, int x1, int y1) {
    return Rect(imin(x0, x1), imin(y0, y1), iabs(x1 - x0), iabs(y1 - y0));
}

void drawShape(Painter& p, const Surface& base, const Shape& s) {
    Rect r = normal(s.x0, s.y0, s.x1, s.y1);
    float w = (float)s.width;
    switch (s.tool) {
        case T_PEN: case T_MARKER: {
            Color c = s.tool == T_MARKER ? withAlpha(s.color, 110) : s.color;
            float mw = s.tool == T_MARKER ? w * 3 : w;
            for (int i = 1; i < s.npts; ++i)
                p.line(s.pts[(i - 1) * 2], s.pts[(i - 1) * 2 + 1], s.pts[i * 2], s.pts[i * 2 + 1], mw, c);
            break;
        }
        case T_LINE: p.line((float)s.x0, (float)s.y0, (float)s.x1, (float)s.y1, w, s.color); break;
        case T_ARROW: {
            p.line((float)s.x0, (float)s.y0, (float)s.x1, (float)s.y1, w, s.color);
            float dx = (float)(s.x1 - s.x0), dy = (float)(s.y1 - s.y0);
            float len = sqrtf_(dx * dx + dy * dy);
            if (len < 2) break;
            dx /= len; dy /= len;
            float h = 10 + w * 2;
            float tip[6] = { (float)s.x1 + dx * 2, (float)s.y1 + dy * 2,
                             (float)s.x1 - dx * h - dy * h * 0.5f, (float)s.y1 - dy * h + dx * h * 0.5f,
                             (float)s.x1 - dx * h + dy * h * 0.5f, (float)s.y1 - dy * h - dx * h * 0.5f };
            p.polygon(tip, 3, s.color);
            break;
        }
        case T_RECT: p.strokeRound(r, 2, w, s.color); break;
        case T_ELLIPSE: {
            // Круга со сжатием в рисовании нет, собираем овал из отрезков.
            constexpr int STEPS = 96;
            float cx = r.x + r.w / 2.0f, cy = r.y + r.h / 2.0f, rx = r.w / 2.0f, ry = r.h / 2.0f;
            float px = cx + rx, py = cy;
            for (int i = 1; i <= STEPS; ++i) {
                float a = 6.2831853f * (float)i / STEPS;
                float nx = cx + rx * cosf_(a), ny = cy + ry * sinf_(a);
                p.line(px, py, nx, ny, w, s.color);
                px = nx; py = ny;
            }
            break;
        }
        case T_MOSAIC:
            for (int y = r.y; y < r.bottom(); y += MOSAIC_CELL)
                for (int x = r.x; x < r.right(); x += MOSAIC_CELL) {
                    int sx = iclamp(x + MOSAIC_CELL / 2, 0, base.w - 1), sy = iclamp(y + MOSAIC_CELL / 2, 0, base.h - 1);
                    p.fill(Rect(x, y, imin(MOSAIC_CELL, r.right() - x), imin(MOSAIC_CELL, r.bottom() - y)), base.row(sy)[sx] | 0xFF000000u);
                }
            break;
        default: break;
    }
}

void shotName(char* name, int cap) { stampName("Снимок ", name, cap); }

fs::Node* shotsDir() {
    fs::Node* pics = userDir("Картинки");
    fs::Node* dir = pics ? fs::find(pics, "Снимки экрана") : nullptr;
    return dir || !pics ? dir : fs::mkdir(pics, "Снимки экрана");
}

bool writePng(const Surface& s, fs::Node* dir, const char* file) {
    u64 n = 0;
    u8* png = encodePng(s, n);
    if (!png) return false;
    bool ok = writeAll(dir, file, (const char*)png, (int)n);
    freeBytes(png);
    return ok;
}

void saveAuto(const Surface& s) {
    fs::Node* dir = shotsDir();
    char name[64], file[80];
    shotName(name, sizeof(name));
    if (!dir) return;
    fs::uniqueName(dir, name, ".png", file, sizeof(file));
    if (writePng(s, dir, file)) notify("Снимок экрана", file, "image", N_OK);
    else notify("Снимок экрана", "Не удалось сохранить снимок.", "image", N_WARN);
}

void saveAs(Window* owner, const Surface& s) {
    char name[64], file[80], path[220];
    shotName(name, sizeof(name));
    scopy(file, name, sizeof(file)); scat(file, ".png", sizeof(file));
    fs::Node* dir = shotsDir();
    path[0] = 0;
    if (dir) fs::pathOf(dir, path, sizeof(path));
    Surface copy;
    if (!copy.alloc(s.w, s.h)) return;
    for (int y = 0; y < s.h; ++y) memcpy(copy.row(y), s.row(y), (u64)s.w * 4);
    fileDialog(owner, FD_SAVE, "Сохранить снимок", path, file, [copy](const char* to) mutable {
        if (to && to[0]) {
            u64 n = 0;
            u8* png = encodePng(copy, n);
            if (png) { fs::writePath(to, (const char*)png, n); freeBytes(png); }
        }
        copy.release();
    });
}

void copyToClipboard(const Surface& s) {
    Surface c;
    if (!c.alloc(s.w, s.h)) return;
    for (int y = 0; y < s.h; ++y) memcpy(c.row(y), s.row(y), (u64)s.w * 4);
    clipboard::setImage(c);
    notify("Снимок экрана", "Скопирован в буфер обмена.", "image", N_OK);
}

void showResult(Surface& s);

// Выбор области и пометки поверх застывшего экрана.
class ShotOverlay : public Window {
public:
    // base переходит окну. pick: выбираем не область, а окно целиком.
    ShotOverlay(Surface base, Rect start, bool pick)
        : Window("Снимок экрана", wm::screenW(), wm::screenH(), WF_POPUP | WF_TOPMOST | WF_NOSHADOW | WF_NOTASKBAR),
          base_(base), sel_(start), pick_(pick) {
        radius = 0;
        hasSel_ = start.w > 0;
    }
    ~ShotOverlay() override {
        for (int i = 0; i < nShapes_; ++i) if (shapes_[i].pts) freeBytes(shapes_[i].pts);
        for (int i = 0; i < nRedo_; ++i) if (redo_[i].pts) freeBytes(redo_[i].pts);
        base_.release();
        lit_.release();
        dim_.release();
    }

    bool record = false;     // выбираем область для записи экрана, а не для снимка

    // Раньше тут каждый кадр шёл весь снимок и четыре полупрозрачные заливки поверх всего
    // экрана, а кадр просился на любое движение мыши. На 4K это и была просадка: теперь
    // затемнённая копия готовится один раз, а перерисовывается только то, что сдвинулось.
    void paint(Painter& p) override {
        bool fast = bakeLayers();
        const Surface& lit = nShapes_ && fast ? lit_ : base_;
        Rect s = sel_;
        bool sel = hasSel_ && s.w > 0;
        if (fast) {
            p.blit(dim_, 0, 0);
            if (sel) p.blitPart(lit, s, s.x, s.y);
            if (drawing_ && sel) {
                Painter::State st = p.save();
                p.clipRect(s);
                drawShape(p, base_, cur_);
                p.restore(st);
            }
        } else {
            // Памяти на копии не нашлось: рисую по-старому, медленно, но верно.
            p.blit(base_, 0, 0);
            for (int i = 0; i < nShapes_; ++i) drawShape(p, base_, shapes_[i]);
            if (drawing_) drawShape(p, base_, cur_);
            if (!sel) p.fill(rect(), DIM);
            else {
                p.fill(Rect(0, 0, clientW(), s.y), DIM);
                p.fill(Rect(0, s.bottom(), clientW(), clientH() - s.bottom()), DIM);
                p.fill(Rect(0, s.y, s.x, s.h), DIM);
                p.fill(Rect(s.right(), s.y, clientW() - s.right(), s.h), DIM);
            }
        }
        if (sel) {
            p.strokeRound(s.inset(-1), 0, 2, CROP_LINE);
            if (tool_ == T_CROP) for (int i = 0; i < 8; ++i) {
                Point h = handle(i);
                p.fillCircle((float)h.x, (float)h.y, HANDLE, CROP_LINE);
            }
            paintTools(p);
            paintActions(p);
        } else {
            Rect m = monitor();
            Rect hint(m.x + m.w / 2 - 300, m.y + m.h / 2 - 44, 600, 88);
            p.fillRound(hint, 14, PANEL);
            p.textIn(hint, record ? "Обведите, что записывать. Enter пишет весь экран, Esc отменяет." : pick_ ? "Нажмите на окно. Esc отменяет." : "Обведите область мышью. Enter снимает весь экран, Esc отменяет.",
                     fonts().bodySemi, PANEL_INK, AL_CENTER | AL_VCENTER);
        }
    }

    void onMouse(const MouseEvent& e) override {
        if (!hasSel_) {
            Rect m = monitorNow();
            if (m.x != mon_.x || m.y != mon_.y || m.w != mon_.w || m.h != mon_.h) { mon_ = m; invalidate(); }
        }
        if (e.type == MOUSE_MOVE && !down_) {
            int b = buttonAt(e.x, e.y), t = toolAt(e.x, e.y);
            if (b != hoverBtn_ || t != hoverTool_) { hoverBtn_ = b; hoverTool_ = t; dirtyBars(); }
        }
        if (pick_ && e.type == MOUSE_DOWN) { pickWindow(e.x, e.y); return; }
        if (e.type == MOUSE_DOWN && e.button == BTN_LEFT) {
            int t = toolAt(e.x, e.y);
            if (t >= 0) { tool_ = t; return; }
            if (t == -2 || colorAt(e.x, e.y)) return;
            int b = buttonAt(e.x, e.y);
            if (b >= 0) { action(b); return; }
            down_ = true;
            if (tool_ == T_CROP) beginCrop(e.x, e.y);
            else beginShape(e.x, e.y);
            return;
        }
        if (e.type == MOUSE_MOVE && down_) {
            if (tool_ == T_CROP) {
                dirtySelection();
                moveCrop(e.x, e.y);
                dirtySelection();
            } else {
                Rect before = shapeBox(cur_);
                moveShape(e.x, e.y);
                invalidate(before.unite(shapeBox(cur_)));
            }
            return;
        }
        if (e.type == MOUSE_UP && down_) {
            down_ = false;
            if (tool_ != T_CROP) endShape();
            invalidate();
        }
    }

    bool onKey(const KeyEvent& e) override {
        if (!e.down) return false;
        if (e.key == K_ESC) { close(); return true; }
        if (e.key == K_ENTER) { if (!hasSel_) { sel_ = rect(); hasSel_ = true; } accept(); return true; }
        if ((e.mods & keyboard::M_CTRL) && e.key == 'z') { undo(); return true; }
        return false;
    }

private:
    Surface base_;
    Rect sel_;
    bool pick_, hasSel_ = false, down_ = false, drawing_ = false;
    int tool_ = T_CROP, color_ = 0, width_ = 4, hoverBtn_ = -1, hoverTool_ = -1;
    int mode_ = 0, ax_ = 0, ay_ = 0;    // что тянем: 0 новая область, 1-8 ручка, 9 вся область
    Rect grab_;
    Shape shapes_[MAX_SHAPES], redo_[MAX_SHAPES], cur_{};
    int nShapes_ = 0, nRedo_ = 0;

    Rect rect() const { return Rect(0, 0, clientW(), clientH()); }

    // Слои для быстрой отрисовки: lit_ это снимок с готовыми пометками, dim_ он же под
    // затемнением. Пересобираются только когда меняется число пометок, то есть редко.
    Surface lit_, dim_;
    int bakedShapes_ = -1;
    bool layersFailed_ = false;

    bool bakeLayers() {
        if (layersFailed_) return false;
        if (bakedShapes_ == nShapes_ && dim_.px) return true;
        const Surface* src = &base_;
        if (nShapes_) {
            if (!lit_.px && !lit_.alloc(base_.w, base_.h)) { layersFailed_ = true; return false; }
            lit_.scale = base_.scale;
            for (int y = 0; y < base_.h; ++y) memcpy(lit_.row(y), base_.row(y), (u64)base_.w * 4);
            Painter lp(lit_);
            for (int i = 0; i < nShapes_; ++i) drawShape(lp, base_, shapes_[i]);
            src = &lit_;
        }
        if (!dim_.px && !dim_.alloc(base_.w, base_.h)) { layersFailed_ = true; return false; }
        dim_.scale = base_.scale;
        darken(*src, dim_);
        bakedShapes_ = nShapes_;
        return true;
    }

    // То же, что заливка DIM поверх, только один раз и сразу в копию.
    static void darken(const Surface& from, Surface& to) {
        constexpr u32 A = 150, KEEP = 255 - A, R = 0x10 * A, G = 0x14 * A, B = 0x20 * A;
        for (int y = 0; y < from.h; ++y) {
            const u32* s = from.row(y);
            u32* d = to.row(y);
            for (int x = 0; x < from.w; ++x) {
                u32 c = s[x];
                u32 r = (((c >> 16) & 0xFF) * KEEP + R) / 255, g = (((c >> 8) & 0xFF) * KEEP + G) / 255, b = ((c & 0xFF) * KEEP + B) / 255;
                d[x] = 0xFF000000u | r << 16 | g << 8 | b;
            }
        }
    }

    void dirtyBars() {
        if (!hasSel_ || sel_.w <= 0) return;
        invalidate(toolsRect().inset(-2));
        invalidate(actionsRect().inset(-2));
    }
    void dirtySelection() {
        invalidate(sel_.inset(-(HANDLE + 4)));
        dirtyBars();
        if (!hasSel_ || sel_.w <= 0) { Rect m = monitor(); invalidate(Rect(m.x + m.w / 2 - 302, m.y + m.h / 2 - 46, 604, 92)); }
    }
    static Rect shapeBox(const Shape& s) {
        Rect r = normal(s.x0, s.y0, s.x1, s.y1);
        for (int i = 0; s.pts && i < s.npts; ++i) r = r.unite(Rect(s.pts[i * 2], s.pts[i * 2 + 1], 1, 1));
        int pad = s.width * 3 + 24;     // толщина маркера и наконечник стрелки
        return r.inset(-pad);
    }

    Point handle(int i) const {
        static const int X[8] = { 0, 1, 2, 2, 2, 1, 0, 0 }, Y[8] = { 0, 0, 0, 1, 2, 2, 2, 1 };
        return Point{ sel_.x + sel_.w * X[i] / 2, sel_.y + sel_.h * Y[i] / 2 };
    }

    // Монитор под курсором в координатах окна. Окно снимка накрывает все экраны сразу,
    // и раньше панели вставали по центру этой общей области: на двух мониторах это шов
    // между ними или кусок 4K, которого на втором экране просто нет.
    Rect monitorNow() const {
        Rect m = wm::pointerArea();
        Point o = toScreen(0, 0);
        return Rect(m.x - o.x, m.y - o.y, m.w, m.h);
    }
    // Монитор запоминается, пока выделения нет: потом панели не прыгают за курсором.
    Rect monitor() const { return mon_.empty() ? monitorNow() : mon_; }
    Rect mon_;
    // Видимая на этом мониторе часть выделения: к ней и прижимаются панели.
    Rect anchor() const {
        Rect m = monitor(), a = sel_.intersect(m);
        return a.empty() ? m : a;
    }
    Rect toolsRect() const {
        Rect m = monitor(), a = anchor();
        int w = (T_COUNT + 2 + 5) * 40 + 20;
        int y = a.y - BAR_H - 12;
        if (y < m.y + 8) y = imin(a.y + 8, m.bottom() - BAR_H * 2 - 24);
        return Rect(iclamp(a.x + (a.w - w) / 2, m.x + 8, m.right() - w - 8), y, w, BAR_H);
    }
    Rect toolBtn(int i) const { Rect r = toolsRect(); return Rect(r.x + 10 + i * 40, r.y + 4, 36, 36); }

    void paintTools(Painter& p) {
        static const char* const ICONS[T_COUNT] = { "crop", "pen-line", "highlighter", "minus", "move-up-right", "square", "circle", "layout-grid" };
        Rect r = toolsRect();
        p.fillRound(r, 12, PANEL);
        for (int i = 0; i < T_COUNT; ++i) {
            Rect b = toolBtn(i);
            if (i == tool_) p.fillRound(b, 8, CROP_LINE);
            else if (i == hoverTool_) p.fillRound(b, 8, withAlpha(PANEL_INK, 30));
            p.iconCentered(ICONS[i], 20, b, PANEL_INK);
        }
        Rect u = toolBtn(T_COUNT), v = toolBtn(T_COUNT + 1);
        p.iconCentered("undo-2", 20, u, nShapes_ ? PANEL_INK : withAlpha(PANEL_INK, 70));
        p.iconCentered("redo-2", 20, v, nRedo_ ? PANEL_INK : withAlpha(PANEL_INK, 70));
        for (int i = 0; i < 5; ++i) {
            Rect c = toolBtn(T_COUNT + 2 + i);
            p.fillCircle(c.x + 18.0f, c.y + 18.0f, i == color_ ? 13.0f : 10.0f, PALETTE[i]);
        }
    }

    static constexpr int NBTN = 5;
    Rect actionsRect() const {
        Rect m = monitor(), a = anchor();
        int w = 640;
        int y = a.bottom() + 12;
        if (y + BAR_H > m.bottom() - 8) y = imax(a.bottom() - BAR_H - 12, m.y + 8);
        return Rect(iclamp(a.x + (a.w - w) / 2, m.x + 8, m.right() - w - 8), y, w, BAR_H);
    }
    Rect actionBtn(int i) const {
        static const int X[NBTN] = { 104, 214, 318, 428, 536 }, W[NBTN] = { 104, 98, 104, 104, 96 };
        Rect r = actionsRect();
        return Rect(r.x + X[i], r.y + 5, W[i], 34);
    }

    void paintActions(Painter& p) {
        static const char* const NAMES[NBTN] = { "Принять", "Отмена", "Сохранить", "Сохр. как", "Копия" };
        static const char* const ICONS[NBTN] = { "check", "x", "save", "save-all", "copy" };
        Rect r = actionsRect();
        p.fillRound(r, 12, PANEL);
        char size[32];
        tgvSize(sel_.w, sel_.h, size);
        p.textIn(Rect(r.x + 12, r.y, 90, r.h), size, fonts().bodySemi, PANEL_INK, AL_LEFT | AL_VCENTER);
        for (int i = 0; i < NBTN; ++i) {
            Rect b = actionBtn(i);
            if (i == hoverBtn_) p.fillRound(b, 8, withAlpha(PANEL_INK, 30));
            p.icon(ICONS[i], 16, b.x + 8, b.y + 9, PANEL_INK);
            p.textIn(Rect(b.x + 28, b.y, b.w - 28, b.h), NAMES[i], fonts().body, PANEL_INK, AL_LEFT | AL_VCENTER);
        }
    }

    static void tgvSize(int w, int h, char* out) {
        itos(w, out);
        scat(out, "×", 32);
        char t[12];
        itos(h, t);
        scat(out, t, 32);
    }

    int toolAt(int x, int y) const {
        if (!hasSel_ || sel_.w <= 0 || !toolsRect().contains(x, y)) return -1;
        for (int i = 0; i < T_COUNT; ++i) if (toolBtn(i).contains(x, y)) return i;
        return -2;
    }
    bool colorAt(int x, int y) {
        if (!hasSel_ || sel_.w <= 0 || !toolsRect().contains(x, y)) return false;
        if (toolBtn(T_COUNT).contains(x, y)) { undo(); return true; }
        if (toolBtn(T_COUNT + 1).contains(x, y)) { redoStep(); return true; }
        for (int i = 0; i < 5; ++i) if (toolBtn(T_COUNT + 2 + i).contains(x, y)) { color_ = i; invalidate(); return true; }
        return true;
    }
    int buttonAt(int x, int y) const {
        if (!hasSel_ || sel_.w <= 0) return -1;
        for (int i = 0; i < NBTN; ++i) if (actionBtn(i).contains(x, y)) return i;
        return -1;
    }

    void beginCrop(int x, int y) {
        ax_ = x; ay_ = y; grab_ = sel_; mode_ = 0;
        if (hasSel_ && sel_.w > 0) {
            for (int i = 0; i < 8; ++i) {
                Point h = handle(i);
                if (iabs(h.x - x) <= HANDLE + 4 && iabs(h.y - y) <= HANDLE + 4) { mode_ = i + 1; return; }
            }
            if (sel_.contains(x, y)) { mode_ = 9; return; }
        }
        hasSel_ = true;
        sel_ = Rect(x, y, 0, 0);
    }

    void moveCrop(int x, int y) {
        if (mode_ == 0) { sel_ = normal(ax_, ay_, x, y); return; }
        int dx = x - ax_, dy = y - ay_;
        if (mode_ == 9) {
            sel_ = Rect(iclamp(grab_.x + dx, 0, clientW() - grab_.w), iclamp(grab_.y + dy, 0, clientH() - grab_.h), grab_.w, grab_.h);
            return;
        }
        int x0 = grab_.x, y0 = grab_.y, x1 = grab_.right(), y1 = grab_.bottom();
        int m = mode_ - 1;
        if (m == 0 || m == 6 || m == 7) x0 += dx;
        if (m == 2 || m == 3 || m == 4) x1 += dx;
        if (m == 0 || m == 1 || m == 2) y0 += dy;
        if (m == 4 || m == 5 || m == 6) y1 += dy;
        sel_ = normal(x0, y0, x1, y1);
    }

    void beginShape(int x, int y) {
        if (nShapes_ >= MAX_SHAPES) return;
        cur_ = Shape{ (u8)tool_, PALETTE[color_], width_, x, y, x, y, 0, nullptr };
        if (tool_ == T_PEN || tool_ == T_MARKER) {
            cur_.pts = (i16*)allocBytes(sizeof(i16) * 2 * MAX_POINTS);
            if (!cur_.pts) return;
            cur_.pts[0] = (i16)x; cur_.pts[1] = (i16)y;
            cur_.npts = 1;
        }
        drawing_ = true;
    }

    void moveShape(int x, int y) {
        if (!drawing_) return;
        cur_.x1 = x; cur_.y1 = y;
        if (cur_.pts && cur_.npts < MAX_POINTS) {
            cur_.pts[cur_.npts * 2] = (i16)x;
            cur_.pts[cur_.npts * 2 + 1] = (i16)y;
            ++cur_.npts;
        }
    }

    void endShape() {
        if (!drawing_) return;
        drawing_ = false;
        shapes_[nShapes_++] = cur_;
        for (int i = 0; i < nRedo_; ++i) if (redo_[i].pts) freeBytes(redo_[i].pts);
        nRedo_ = 0;
    }

    void undo() { if (nShapes_) { redo_[nRedo_++] = shapes_[--nShapes_]; invalidate(); } }
    void redoStep() { if (nRedo_) { shapes_[nShapes_++] = redo_[--nRedo_]; invalidate(); } }

    bool bake(Surface& out) {
        Rect s(imax(sel_.x, 0), imax(sel_.y, 0), 0, 0);
        s.w = imin(sel_.right(), base_.w) - s.x;
        s.h = imin(sel_.bottom(), base_.h) - s.y;
        if (s.w <= 0 || s.h <= 0) return false;
        Surface full;
        if (!full.alloc(base_.w, base_.h)) return false;
        for (int y = 0; y < base_.h; ++y) memcpy(full.row(y), base_.row(y), (u64)base_.w * 4);
        {
            Painter p(full);
            for (int i = 0; i < nShapes_; ++i) drawShape(p, base_, shapes_[i]);
        }
        bool ok = out.alloc(s.w, s.h);
        if (ok) for (int y = 0; y < s.h; ++y) memcpy(out.row(y), full.row(s.y + y) + s.x, (u64)s.w * 4);
        full.release();
        return ok;
    }

    void accept() {
        if (record) { Rect r = sel_; close(); recStart(r); return; }
        Surface s;
        if (bake(s)) showResult(s);
        close();
    }

    void action(int b) {
        Surface s;
        if (b == 0) { accept(); return; }
        if (b == 1) { close(); return; }
        if (!bake(s)) return;
        if (b == 2) saveAuto(s);
        else if (b == 3) saveAs(nullptr, s);
        else copyToClipboard(s);
        s.release();
        close();
    }

    void pickWindow(int x, int y) {
        for (int i = wm::count() - 1; i >= 0; --i) {
            Window* w = wm::at(i);
            if (w == this || w->dead || !w->visible || w->minimized || (w->flags & (WF_SHELL | WF_DESKTOP))) continue;
            if (!w->frame.contains(x, y)) continue;
            sel_ = windowRect(w);
            hasSel_ = true;
            accept();
            return;
        }
    }

public:
    static Rect windowRect(Window* w) {
        Rect r = w->frame;
        if (!g_opt.frame) {
            Point o = w->toScreen(0, 0);
            r = Rect(o.x, o.y, w->clientW(), w->clientH());
        } else if (g_opt.shadow) r = r.inset(-SHADOW_PAD);
        return Rect(imax(r.x, 0), imax(r.y, 0), imin(r.right(), wm::screenW()) - imax(r.x, 0), imin(r.bottom(), wm::screenH()) - imax(r.y, 0));
    }
};

// Окно с готовым снимком.
class ShotWin : public Window {
public:
    ShotWin() : Window("Снимок экрана", 980, 640, WF_DECOR | WF_RESIZE) { setIcon("image"); }
    ~ShotWin() override { img_.release(); if (g_shotWin == this) g_shotWin = nullptr; }
    static ShotWin* g_shotWin;

    void take(Surface& s) { img_.release(); img_ = s; invalidate(); }

    void paint(Painter& p) override {
        const Theme& t = theme();
        int w = clientW(), h = clientH();
        p.fill(Rect(0, 0, w, h), mix(t.window, t.text, 18));
        p.fill(Rect(0, 0, w, TOP), t.window);
        p.fill(Rect(0, TOP, w, 2), t.ink);
        for (int i = 0; i < NBTN; ++i) button(p, i);
        if (!img_.px) { p.textIn(Rect(0, TOP, w, h - TOP), "Снимка пока нет", fonts().body, t.textDim, AL_CENTER | AL_VCENTER); return; }
        Rect area(16, TOP + 18, w - 32, h - TOP - 36);
        float k = fminf_((float)area.w / (float)img_.w, (float)area.h / (float)img_.h);
        if (k > 1) k = 1;
        int iw = imax(1, (int)((float)img_.w * k)), ih = imax(1, (int)((float)img_.h * k));
        Rect r(area.x + (area.w - iw) / 2, area.y + (area.h - ih) / 2, iw, ih);
        p.shadow(r, 2, 14, withAlpha(rgb(0x000000), 90), 4);
        p.blitScaled(img_, r, true);
    }

    void onMouse(const MouseEvent& e) override {
        if (e.type == MOUSE_MOVE) { int b = at(e.x, e.y); if (b != hover_) { hover_ = b; invalidate(); } }
        if (e.type != MOUSE_DOWN || e.button != BTN_LEFT) return;
        switch (at(e.x, e.y)) {
            case 0: if (img_.px) saveAuto(img_); break;
            case 1: if (img_.px) saveAs(this, img_); break;
            case 2: if (img_.px) copyToClipboard(img_); break;
            case 3: edit(); break;
            case 4: if (img_.px) toTelegram(); break;
            case 5: newMenu(); break;
            case 6: optionsMenu(); break;
            default: break;
        }
    }

    void onTimer() override {
        if (!waitMode_) return;
        int mode = waitMode_ - 1;
        waitMode_ = 0;
        setTimer(0);
        shotCapture(mode);
    }

    // Окно снимка убираем с экрана, а настоящий кадр ждём по таймеру: сразу после
    // сворачивания оно ещё нарисовано в заднем буфере.
    void later(int mode) {
        waitMode_ = mode + 1;
        wm::minimize(this);
        setTimer(WAIT_HIDE_MS + g_opt.delay * 1000);
    }

private:
    static constexpr int TOP = 60, NBTN = 7;
    Surface img_;
    int hover_ = -1, waitMode_ = 0;

    Rect btn(int i) const {
        static const int X[NBTN] = { 12, 138, 280, 396, 524, 0, 0 }, W[NBTN] = { 118, 134, 108, 120, 112, 170, 118 };
        if (i == 6) return Rect(clientW() - 130, 10, W[i], 40);
        if (i == 5) return Rect(clientW() - 306, 10, W[i], 40);
        return Rect(X[i], 10, W[i], 40);
    }
    int at(int x, int y) const { for (int i = 0; i < NBTN; ++i) if (btn(i).contains(x, y)) return i; return -1; }

    void button(Painter& p, int i) {
        static const char* const NAMES[NBTN] = { "Сохранить", "Сохранить как", "Копировать", "Пометить", "В Ывакграм", "Новый снимок", "Настройки" };
        static const char* const ICONS[NBTN] = { "save", "save-all", "copy", "pen-line", "send", "camera", "sliders-horizontal" };
        const Theme& t = theme();
        Rect b = btn(i);
        if (i == hover_) p.fillRound(b, 8, t.hover);
        p.icon(ICONS[i], 18, b.x + 10, b.y + 11, t.text);
        p.textIn(Rect(b.x + 34, b.y, b.w - 36, b.h), NAMES[i], fonts().bodyMed, t.text, AL_LEFT | AL_VCENTER);
    }

    void edit() {
        if (!img_.px) return;
        Surface s;
        if (!s.alloc(wm::screenW(), wm::screenH())) return;
        s.clear(0xFF101420u);
        for (int y = 0; y < imin(img_.h, s.h); ++y) memcpy(s.row(y), img_.row(y), (u64)imin(img_.w, s.w) * 4);
        ShotOverlay* o = new ShotOverlay(s, Rect(0, 0, imin(img_.w, s.w), imin(img_.h, s.h)), false);
        o->moveTo(0, 0);
        wm::add(o, true);
    }

    void toTelegram() {
        if (!g_tg.open.kind) { notify("Снимок экрана", "Сначала откройте чат в Телеграме.", "image", N_WARN); return; }
        tgSendSurface(g_tg.open, img_);
    }

    void newMenu() {
        const MenuItem mi[] = {
            { "Прямоугольная область", "crop", "Print", 1, false, false },
            { "Весь экран", "monitor", "Shift+Print", 2, false, false },
            { "Активное окно", "app-window", "Win+Print", 3, false, false },
            { "Выбрать окно", "mouse-pointer", nullptr, 4, false, false },
            { nullptr, nullptr, nullptr, 0, false, false },
            { recActive() ? "Остановить запись" : "Записать экран", "film", "Win+Alt+R", 10, false, false },
            { "Записать область", "crop", nullptr, 11, recActive(), false },
        };
        Point sp = toScreen(btn(5).x, btn(5).bottom() + 4);
        ShotWin* self = this;
        showMenu(this, sp.x, sp.y, mi, 7, [self](int id) {
            if (id == 10) { if (!recActive()) wm::minimize(self); recToggle(); }
            else if (id == 11) self->later(SHOT_RECORD);
            else if (id) self->later(id - 1);
        }, 280);
    }

    void optionsMenu() {
        MenuItem mi[] = {
            { "Показывать курсор", nullptr, nullptr, 1, false, g_opt.pointer },
            { "Рамка и заголовок окна", nullptr, nullptr, 2, false, g_opt.frame },
            { "Тень окна", nullptr, nullptr, 3, !g_opt.frame, g_opt.shadow && g_opt.frame },
            { nullptr, nullptr, nullptr, 0, false, false },
            { "Без задержки", nullptr, nullptr, 10, false, g_opt.delay == 0 },
            { "Задержка 1 с", nullptr, nullptr, 11, false, g_opt.delay == 1 },
            { "Задержка 3 с", nullptr, nullptr, 13, false, g_opt.delay == 3 },
            { "Задержка 5 с", nullptr, nullptr, 15, false, g_opt.delay == 5 },
            { nullptr, nullptr, nullptr, 0, false, false },
            { "Запись: звук системы", nullptr, nullptr, 20, false, cfgInt("rec.sound", 1) != 0 },
            { "Запись: микрофон", nullptr, nullptr, 21, false, cfgInt("rec.mic", 0) != 0 },
            { "Запись: 60 кадров в секунду", nullptr, nullptr, 22, false, cfgInt("rec.fps", 30) == 60 },
        };
        Point sp = toScreen(btn(6).x - 170, btn(6).bottom() + 4);
        showMenu(this, sp.x, sp.y, mi, 12, [](int id) {
            if (id == 1) g_opt.pointer = !g_opt.pointer;
            else if (id == 2) g_opt.frame = !g_opt.frame;
            else if (id == 3) g_opt.shadow = !g_opt.shadow;
            else if (id == 20) setCfgInt("rec.sound", !cfgInt("rec.sound", 1));
            else if (id == 21) setCfgInt("rec.mic", !cfgInt("rec.mic", 0));
            else if (id == 22) setCfgInt("rec.fps", cfgInt("rec.fps", 30) == 60 ? 30 : 60);
            else if (id >= 10) g_opt.delay = id - 10;
        }, 280);
    }
};
ShotWin* ShotWin::g_shotWin = nullptr;

void showResult(Surface& s) {
    if (!ShotWin::g_shotWin) {
        ShotWin::g_shotWin = new ShotWin();
        ShotWin::g_shotWin->centerOn(nullptr);
        wm::add(ShotWin::g_shotWin, true);
    } else {
        wm::restore(ShotWin::g_shotWin);
        ShotWin::g_shotWin->requestFocus();
    }
    ShotWin::g_shotWin->take(s);
}
}

// Курсор живёт в заднем буфере, поэтому без него надо дождаться кадра.
static int g_pendingShot = -1, g_pendingFrames = 0;

static void captureNow(int mode);

void shotCapture(int mode) {
    if (g_opt.pointer) { captureNow(mode); return; }
    g_pendingShot = mode;
    g_pendingFrames = 2;
    wm::setCursorHidden(true);
}

void shotPump() {
    if (g_pendingShot < 0 || --g_pendingFrames > 0) return;
    int mode = g_pendingShot;
    g_pendingShot = -1;
    captureNow(mode);
    wm::setCursorHidden(false);
}

static void captureNow(int mode) {
    Window* active = wm::active();
    Surface s;
    if (!wm::screenshot(s)) { notify("Снимок экрана", "Не хватило памяти на снимок.", "image", N_WARN); return; }
    audio::play(audio::SND_SHOT);
    if (mode == SHOT_FULL) { showResult(s); return; }
    Rect start;
    if (mode == SHOT_WINDOW && active && !(active->flags & (WF_SHELL | WF_DESKTOP))) {
        Rect r = ShotOverlay::windowRect(active);
        Surface cut;
        if (cut.alloc(r.w, r.h)) {
            for (int y = 0; y < r.h; ++y) memcpy(cut.row(y), s.row(r.y + y) + r.x, (u64)r.w * 4);
            s.release();
            showResult(cut);
            return;
        }
    }
    ShotOverlay* o = new ShotOverlay(s, start, mode == SHOT_PICK);
    o->record = mode == SHOT_RECORD;
    o->moveTo(0, 0);
    wm::add(o, true);
}

void screenshot() { shotCapture(SHOT_REGION); }

Window* launchShot(const char*) {
    if (!ShotWin::g_shotWin) {
        ShotWin::g_shotWin = new ShotWin();
        ShotWin::g_shotWin->centerOn(nullptr);
        wm::add(ShotWin::g_shotWin, true);
    } else ShotWin::g_shotWin->requestFocus();
    return ShotWin::g_shotWin;
}
}
