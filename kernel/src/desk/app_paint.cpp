// ЫвакОС - Рисование: растровый редактор.

#include "applist.hpp"
#include "fileutil.hpp"
#include "../drivers/keyboard.hpp"
#include "../ui/image.hpp"
#include "../ui/dialogs.hpp"
#include "../lib/string.h"

namespace yvak::desk {
namespace {
void scopy(char* d, const char* s, int cap) { int i = 0; if (s) for (; s[i] && i < cap - 1; ++i) d[i] = s[i]; d[i] = 0; }

enum Tool { T_BRUSH, T_PENCIL, T_ERASER, T_FILL, T_PICK, T_LINE, T_RECT, T_ELLIPSE, T_SELECT, T_COUNT };
const char* const TOOL_ICON[T_COUNT] = { "paintbrush", "pencil", "eraser", "paint-bucket", "pipette", "minus", "square", "circle", "square-dashed" };
const char* const TOOL_NAME[T_COUNT] = { "Кисть (B)", "Карандаш (P)", "Ластик (E)", "Заливка (G)", "Пипетка (I)", "Линия (L)", "Прямоугольник (R)", "Эллипс (O)", "Выделение (S)" };
const char TOOL_KEY[T_COUNT] = { 'b', 'p', 'e', 'g', 'i', 'l', 'r', 'o', 's' };

const u32 PALETTE[] = {
    0x161B26, 0x4A5265, 0x8A8F9C, 0xC9CCD3, 0xFFFFFF, 0xFBF7EE,
    0xE04A33, 0xF5A45D, 0xF2B229, 0x9ED9B8, 0x22AFC4, 0x3D6FE0,
    0x24334D, 0x8E5BD9, 0xF4A9BE, 0x7A4A2A,
};
constexpr int NPAL = sizeof(PALETTE) / sizeof(PALETTE[0]);
constexpr int MAX_UNDO = 16;

inline u32 opaque(u32 rgbv) { return 0xFF000000u | rgbv; }

class Paint : public Form {
public:
    Surface canvas;
    Surface undo[MAX_UNDO];
    int nundo = 0, undoPos = 0;
    char path[256];
    bool modified = false, closing = false;
    int tool = T_BRUSH;
    u32 fg = 0x161B26, bg = 0xFFFFFF;
    int size = 6;
    bool fillShapes = false;
    float zoom = 1;
    int offX = 0, offY = 0;

    bool drawing = false, panning = false;
    int lastX = 0, lastY = 0;
    int startX = 0, startY = 0;
    int curX = 0, curY = 0;
    int panSX = 0, panSY = 0, panOX = 0, panOY = 0;
    bool hoverIn = false;

    bool hasSel = false;
    Rect sel;
    Surface floating;
    bool floatOn = false;
    int floatX = 0, floatY = 0;
    bool movingSel = false;
    int moveDX = 0, moveDY = 0;
    Surface clip;
    Fn<void()> after;

    Button* tb[T_COUNT];
    Button *bNew, *bOpen, *bSave, *bUndo, *bRedo, *bFill, *bZoomFit;
    Slider* sz;
    static constexpr int TOOL_W = 64, TOP_H = 60, BOT_H = 64;
    Rect palR[NPAL];
    Rect fgR, bgR;

    Paint() : Form("Рисование", 1260, 820) {
        minW = 760; minH = 500;
        path[0] = 0;
        Paint* self = this;
        for (int i = 0; i < T_COUNT; ++i) {
            tb[i] = add(new Button("", BTN_ICON, TOOL_ICON[i]));
            tb[i]->iconSize = 20;
            int ti = i;
            tb[i]->onClick = [self, ti]() { self->setTool(ti); };
        }
        bNew = add(new Button("", BTN_ICON, "file-plus"));
        bNew->onClick = [self]() { self->askSave([self]() { self->newCanvas(1280, 800); }); };
        bOpen = add(new Button("", BTN_ICON, "folder-open"));
        bOpen->onClick = [self]() { self->askSave([self]() { fileDialog(self, FD_OPEN, "Открыть картинку", self->picDir(), nullptr, [self](const char* p) { self->load(p); }); }); };
        bSave = add(new Button("", BTN_ICON, "save"));
        bSave->onClick = [self]() { self->save(false, nullptr); };
        bUndo = add(new Button("", BTN_ICON, "rotate-ccw"));
        bUndo->onClick = [self]() { self->doUndo(); };
        bRedo = add(new Button("", BTN_ICON, "refresh-cw"));
        bRedo->onClick = [self]() { self->doRedo(); };
        bFill = add(new Button("Залитые фигуры", BTN_SECONDARY, "square"));
        bFill->onClick = [self]() { self->fillShapes = !self->fillShapes; self->bFill->checked = self->fillShapes; self->bFill->invalidate(); };
        bZoomFit = add(new Button("100%", BTN_SECONDARY));
        bZoomFit->onClick = [self]() { if (self->zoom != 1) self->zoom = 1; else self->fitZoom(); self->offX = self->offY = 0; self->syncZoom(); self->invalidate(); };
        sz = add(new Slider(1, 64, size));
        sz->onChange = [self]() { self->size = self->sz->value; self->invalidate(Rect(0, 0, self->clientW(), TOP_H)); };
        newCanvas(1280, 800);
        setTool(T_BRUSH);
        layout();
        fitZoom();
        syncZoom();
    }

    ~Paint() override {
        canvas.release(); floating.release(); clip.release();
        for (int i = 0; i < nundo; ++i) undo[i].release();
    }

    const char* picDir() { static char b[200]; fs::Node* d = userDir("Картинки"); if (!d) return nullptr; fs::pathOf(d, b, sizeof(b)); return b; }

    void newCanvas(int w, int h) {
        commitFloat();
        canvas.release();
        if (!canvas.alloc(w, h)) return;
        Painter p(canvas);
        p.fill(canvas.rect(), opaque(bg));
        for (int i = 0; i < nundo; ++i) undo[i].release();
        nundo = undoPos = 0;
        hasSel = false;
        path[0] = 0; modified = false;
        updateTitle();
        fitZoom(); syncZoom();
        invalidate();
    }

    void snapshot() {
        for (int i = undoPos; i < nundo; ++i) undo[i].release();
        nundo = undoPos;
        if (nundo == MAX_UNDO) {
            undo[0].release();
            for (int i = 1; i < MAX_UNDO; ++i) undo[i - 1] = undo[i];
            undo[MAX_UNDO - 1] = Surface();
            --nundo;
        }
        Surface& s = undo[nundo];
        if (!s.alloc(canvas.w, canvas.h)) return;
        memcpy(s.px, canvas.px, (u64)canvas.w * canvas.h * 4);
        ++nundo; undoPos = nundo;
        modified = true;
        updateTitle();
    }

    void swapWith(Surface& s) {
        Surface tmp;
        if (!tmp.alloc(canvas.w, canvas.h)) return;
        memcpy(tmp.px, canvas.px, (u64)canvas.w * canvas.h * 4);
        if (s.w != canvas.w || s.h != canvas.h) { canvas.release(); canvas.alloc(s.w, s.h); }
        memcpy(canvas.px, s.px, (u64)s.w * s.h * 4);
        s.release();
        s = tmp;
    }

    void doUndo() {
        commitFloat();
        if (undoPos == 0) return;
        --undoPos;
        swapWith(undo[undoPos]);
        hasSel = false; modified = true; updateTitle();
        invalidate();
    }
    void doRedo() {
        if (undoPos >= nundo) return;
        swapWith(undo[undoPos]);
        ++undoPos;
        modified = true; updateTitle();
        invalidate();
    }

    const char* fileName() {
        if (!path[0]) return "Без названия.png";
        const char* s = path; for (const char* c = path; *c; ++c) if (*c == '/') s = c + 1;
        return s;
    }
    void updateTitle() {
        char t[200]; int k = 0;
        if (modified) { t[k++] = (char)0xE2; t[k++] = (char)0x97; t[k++] = (char)0x8F; t[k++] = ' '; }
        for (const char* c = fileName(); *c && k < 150; ++c) t[k++] = *c;
        for (const char* c = " - Рисование"; *c; ++c) t[k++] = *c;
        t[k] = 0;
        setTitle(t);
    }

    void load(const char* p) {
        fs::Node* f = fs::resolve(p, nullptr);
        Surface img;
        if (!f || f->isDir || !decodeImage((const u8*)f->data, f->size, img)) {
            messageBox(this, "Не открылось", "Не открывается. Подходят PNG, BMP и QOI.", "ОК", DLG_ERROR, nullptr);
            return;
        }
        commitFloat();
        canvas.release();
        canvas = img;

        for (int i = 0; i < canvas.w * canvas.h; ++i) canvas.px[i] = over(opaque(bg), canvas.px[i]);
        for (int i = 0; i < nundo; ++i) undo[i].release();
        nundo = undoPos = 0;
        hasSel = false;
        fs::pathOf(f, path, sizeof(path));
        modified = false;
        updateTitle();
        addRecent(path);
        fitZoom(); offX = offY = 0; syncZoom();
        invalidate();
    }

    void save(bool as, Fn<void()> then) {
        commitFloat();
        if (!path[0] || as) {
            Paint* self = this;
            after = then;
            fileDialog(this, FD_SAVE, "Сохранить рисунок", picDir(), fileName(), [self](const char* p) {
                scopy(self->path, p, sizeof(self->path));
                if (!hasExt(self->path, ".png") && !hasExt(self->path, ".qoi")) {
                    int l = (int)strlen(self->path);
                    if (l < 250) scopy(self->path + l, ".png", 5);
                }
                self->save(false, self->after);
            });
            return;
        }
        u64 n = 0;
        u8* data = hasExt(path, ".qoi") ? encodeQoi(canvas, n) : encodePng(canvas, n);
        if (!data) { messageBox(this, "Не сохранилось", "Не хватило памяти на сжатие.", "ОК", DLG_ERROR, nullptr); return; }
        fs::Node* f = fs::resolve(path, nullptr);
        if (!f) f = fs::writePath(path, "", 0);
        bool ok = f && !f->isDir && fs::write(f, (const char*)data, n, false);
        freeBytes(data);
        if (!ok) { messageBox(this, "Не сохранилось", "Не удалось записать файл.", "ОК", DLG_ERROR, nullptr); return; }
        modified = false;
        updateTitle();
        addRecent(path);
        notify("Рисование", "Рисунок сохранён.", "app-paint", N_OK);
        if (then) then();
    }

    void askSave(Fn<void()> then) {
        if (!modified) { if (then) then(); return; }
        Paint* self = this;
        after = then;
        messageBox(this, "Рисование", "Сохранить изменения в рисунке?", "Сохранить|Не сохранять|Отмена", DLG_QUESTION, [self](int r) {
            if (r == 0) self->save(false, self->after);
            else if (r == 1) { self->modified = false; if (self->after) self->after(); }
        });
    }

    bool onCloseRequest() override {
        if (!modified || closing) return true;
        Paint* self = this;
        askSave([self]() { self->closing = true; self->close(); });
        return false;
    }

    Rect area() const { return Rect(TOOL_W, TOP_H, clientW() - TOOL_W, clientH() - TOP_H - BOT_H); }
    Rect canvasRect() const {
        Rect a = area();
        int w = (int)(canvas.w * zoom), h = (int)(canvas.h * zoom);
        return Rect(a.x + (a.w - w) / 2 + offX, a.y + (a.h - h) / 2 + offY, w, h);
    }
    void fitZoom() {
        Rect a = area().inset(30);
        if (!canvas.w || a.w <= 0) return;
        float zx = (float)a.w / canvas.w, zy = (float)a.h / canvas.h;
        zoom = zx < zy ? zx : zy;
        if (zoom > 1) zoom = 1;
    }
    void syncZoom() {
        char b[16]; int k = 0, v = (int)(zoom * 100 + 0.5f); char tt[8]; int q = 0; do { tt[q++] = (char)('0' + v % 10); v /= 10; } while (v); while (q) b[k++] = tt[--q]; b[k++] = '%'; b[k] = 0;
        bZoomFit->setText(b);
    }
    void toCanvas(int x, int y, int& cx, int& cy) const {
        Rect r = canvasRect();
        cx = ifloor((x - r.x) / zoom); cy = ifloor((y - r.y) / zoom);
    }
    Rect toScreen(Rect c) const {
        Rect r = canvasRect();
        int x0 = r.x + (int)(c.x * zoom), y0 = r.y + (int)(c.y * zoom);
        int x1 = r.x + (int)((c.x + c.w) * zoom + 0.999f), y1 = r.y + (int)((c.y + c.h) * zoom + 0.999f);
        return Rect(x0, y0, x1 - x0, y1 - y0);
    }
    void invalCanvas(Rect c) { invalidate(toScreen(c).inset(-4).intersect(area())); }

    void setTool(int t) {
        if (t != T_SELECT) { commitFloat(); hasSel = false; }
        tool = t;
        for (int i = 0; i < T_COUNT; ++i) { tb[i]->checked = i == t; tb[i]->invalidate(); }
        invalidate();
    }

    u32 drawColor() const { return tool == T_ERASER ? bg : fg; }

    void stamp(int x0, int y0, int x1, int y1) {
        Painter p(canvas);
        if (hasSel) p.clipRect(sel);
        Color c = opaque(drawColor());
        if (tool == T_PENCIL) {
            int w = imax(1, size / 4);
            int dx = iabs(x1 - x0), sx = x0 < x1 ? 1 : -1, dy = -iabs(y1 - y0), sy = y0 < y1 ? 1 : -1, err = dx + dy;
            int x = x0, y = y0;
            for (;;) {
                p.fill(Rect(x - w / 2, y - w / 2, w, w), c);
                if (x == x1 && y == y1) break;
                int e2 = 2 * err;
                if (e2 >= dy) { err += dy; x += sx; }
                if (e2 <= dx) { err += dx; y += sy; }
            }
        } else {
            float r = size / 2.0f;
            if (x0 == x1 && y0 == y1) p.fillCircle(x0 + 0.5f, y0 + 0.5f, r < 0.7f ? 0.7f : r, c);
            else p.line(x0 + 0.5f, y0 + 0.5f, x1 + 0.5f, y1 + 0.5f, (float)size, c);

            p.fillCircle(x1 + 0.5f, y1 + 0.5f, r < 0.7f ? 0.7f : r, c);
        }
        int pad = size + 2;
        invalCanvas(Rect(imin(x0, x1) - pad, imin(y0, y1) - pad, iabs(x1 - x0) + 2 * pad, iabs(y1 - y0) + 2 * pad));
    }

    void ellipsePath(float* xy, int n, float cx, float cy, float rx, float ry) {
        for (int i = 0; i < n; ++i) {
            float a = 6.2831853f * i / n;
            xy[2 * i] = cx + rx * cosf_(a); xy[2 * i + 1] = cy + ry * sinf_(a);
        }
    }

    void drawShape(Painter& p, int tl, int x0, int y0, int x1, int y1, Color c, float wdt) {
        if (tl == T_LINE) { p.line(x0 + 0.5f, y0 + 0.5f, x1 + 0.5f, y1 + 0.5f, wdt, c); return; }
        int ax = imin(x0, x1), ay = imin(y0, y1), bx = imax(x0, x1), by = imax(y0, y1);
        if (tl == T_RECT) {
            if (fillShapes) { p.fill(Rect(ax, ay, bx - ax + 1, by - ay + 1), c); return; }
            int w = imax(1, (int)wdt);
            p.fill(Rect(ax, ay, bx - ax + 1, w), c);
            p.fill(Rect(ax, by - w + 1, bx - ax + 1, w), c);
            p.fill(Rect(ax, ay, w, by - ay + 1), c);
            p.fill(Rect(bx - w + 1, ay, w, by - ay + 1), c);
            return;
        }

        float cx = (ax + bx + 1) / 2.0f, cy = (ay + by + 1) / 2.0f, rx = (bx - ax + 1) / 2.0f, ry = (by - ay + 1) / 2.0f;
        constexpr int N = 96;
        float xy[N * 2];
        if (fillShapes) { ellipsePath(xy, N, cx, cy, rx, ry); p.polygon(xy, N, c); return; }
        ellipsePath(xy, N, cx, cy, rx - wdt / 2, ry - wdt / 2);
        for (int i = 0; i < N; ++i) {
            int j = (i + 1) % N;
            p.line(xy[2 * i], xy[2 * i + 1], xy[2 * j], xy[2 * j + 1], wdt, c);
        }
    }

    void floodFill(int sx, int sy) {
        if (sx < 0 || sy < 0 || sx >= canvas.w || sy >= canvas.h) return;
        u32 target = canvas.row(sy)[sx], repl = opaque(fg);
        if (target == repl) return;
        Rect lim = hasSel ? sel.intersect(canvas.rect()) : canvas.rect();
        if (!lim.contains(sx, sy)) return;
        snapshot();
        struct Seg { int x, y; };
        int cap = 1 << 16;
        Seg* st = (Seg*)allocBytes(sizeof(Seg) * (u64)cap);
        if (!st) return;
        int n = 0;
        st[n++] = { sx, sy };
        while (n) {
            Seg s = st[--n];
            u32* row = canvas.row(s.y);
            if (row[s.x] != target) continue;
            int l = s.x, r = s.x;
            while (l > lim.x && row[l - 1] == target) --l;
            while (r < lim.right() - 1 && row[r + 1] == target) ++r;
            for (int x = l; x <= r; ++x) row[x] = repl;
            for (int d = -1; d <= 1; d += 2) {
                int ny = s.y + d;
                if (ny < lim.y || ny >= lim.bottom()) continue;
                u32* nr = canvas.row(ny);
                bool in = false;
                for (int x = l; x <= r; ++x) {
                    bool t = nr[x] == target;
                    if (t && !in && n < cap) st[n++] = { x, ny };
                    in = t;
                }
            }
        }
        freeBytes(st);
        invalidate(area());
    }

    void liftSelection() {
        if (!hasSel || floatOn) return;
        Rect s = sel.intersect(canvas.rect());
        if (s.empty()) return;
        snapshot();
        floating.release();
        if (!floating.alloc(s.w, s.h)) return;
        for (int y = 0; y < s.h; ++y) {
            memcpy(floating.row(y), canvas.row(s.y + y) + s.x, (u64)s.w * 4);
            u32* r = canvas.row(s.y + y);
            for (int x = 0; x < s.w; ++x) r[s.x + x] = opaque(bg);
        }
        floatOn = true; floatX = s.x; floatY = s.y; sel = s;
    }

    void commitFloat() {
        if (!floatOn) return;
        Painter p(canvas);
        p.blit(floating, floatX, floatY);
        floating.release();
        floatOn = false;
        sel = Rect(floatX, floatY, sel.w, sel.h);
        invalidate(area());
    }

    void copySel() {
        if (!hasSel) return;
        Rect s = sel.intersect(canvas.rect());
        if (s.empty()) return;
        clip.release();
        if (!clip.alloc(s.w, s.h)) return;
        if (floatOn) memcpy(clip.px, floating.px, (u64)s.w * s.h * 4);
        else for (int y = 0; y < s.h; ++y) memcpy(clip.row(y), canvas.row(s.y + y) + s.x, (u64)s.w * 4);
        Surface shared;
        if (shared.alloc(clip.w, clip.h)) {
            memcpy(shared.px, clip.px, (u64)clip.w * clip.h * 4);
            clipboard::setImage(shared);
        }
    }

    void deleteSel() {
        if (!hasSel) return;
        if (floatOn) { floating.release(); floatOn = false; }
        else {
            snapshot();
            Painter p(canvas);
            p.fill(sel, opaque(bg));
        }
        hasSel = false;
        invalidate(area());
    }

    void paste() {
        // Общий буфер новее своего: туда могла попасть картинка из другого приложения.
        if (const Surface* shared = clipboard::image()) {
            clip.release();
            if (clip.alloc(shared->w, shared->h))
                for (int y = 0; y < shared->h; ++y) memcpy(clip.row(y), shared->row(y), (u64)shared->w * 4);
        }
        if (!clip.px) return;
        commitFloat();
        snapshot();
        setTool(T_SELECT);
        floating.release();
        if (!floating.alloc(clip.w, clip.h)) return;
        memcpy(floating.px, clip.px, (u64)clip.w * clip.h * 4);

        int vx, vy; Rect a = area(); toCanvas(a.x + 20, a.y + 20, vx, vy);
        floatX = imax(0, vx); floatY = imax(0, vy);
        floatOn = true; hasSel = true;
        sel = Rect(floatX, floatY, clip.w, clip.h);
        invalidate(area());
    }

    void layout() override {
        int W = clientW(), H = clientH();
        for (int i = 0; i < T_COUNT; ++i) tb[i]->setRect(Rect(10, TOP_H + 12 + i * 52, 44, 44));
        bNew->setRect(Rect(14, 12, 36, 36));
        bOpen->setRect(Rect(56, 12, 36, 36));
        bSave->setRect(Rect(98, 12, 36, 36));
        bUndo->setRect(Rect(152, 12, 36, 36));
        bRedo->setRect(Rect(194, 12, 36, 36));
        sz->setRect(Rect(330, 18, 200, 24));
        bFill->setRect(Rect(600, 12, 190, 36));
        bZoomFit->setRect(Rect(W - 16 - 90, 12, 90, 36));

        int py = H - BOT_H + 14, x = TOOL_W + 120;
        for (int i = 0; i < NPAL; ++i) { palR[i] = Rect(x, py, 36, 36); x += 44; }
        fgR = Rect(TOOL_W + 22, py - 4, 40, 40);
        bgR = Rect(TOOL_W + 48, py + 10, 34, 34);
    }

    void paintContent(Painter& p) override {
        const Theme& t = theme();
        const Fonts& F = fonts();
        int W = clientW(), H = clientH();

        p.fill(Rect(0, TOP_H - t.borderPx, W, t.borderPx), t.ink);
        p.fill(Rect(0, TOP_H, TOOL_W, H - TOP_H), t.sidebar);
        p.fill(Rect(TOOL_W - t.borderPx, TOP_H, t.borderPx, H - TOP_H), t.ink);
        p.fill(Rect(TOOL_W, H - BOT_H, W - TOOL_W, BOT_H), t.sidebar);
        p.fill(Rect(TOOL_W, H - BOT_H, W - TOOL_W, t.borderPx), t.ink);

        char sb[32]; int k = 0; for (const char* c = "Толщина "; *c; ++c) sb[k++] = *c;
        { int v = size; char tt[4]; int q = 0; do { tt[q++] = (char)('0' + v % 10); v /= 10; } while (v); while (q) sb[k++] = tt[--q]; }
        sb[k] = 0;
        p.text(250, 22, sb, F.small, t.textDim);
        p.textIn(Rect(800, 12, W - 800 - 120, 36), TOOL_NAME[tool], F.bold, t.textDim, AL_RIGHT | AL_VCENTER);

        Rect a = area();
        Painter::State st = p.save();
        p.clipRect(a);
        p.fill(a, t.dark ? rgb(0x161D2B) : rgb(0xE6DCC8));
        Rect cr = canvasRect();
        p.fill(cr.offset(8, 8), t.hardShadow);
        if (zoom == 1) p.blit(canvas, cr.x, cr.y);
        else p.blitScaled(canvas, cr, zoom < 1);
        if (floatOn) {
            Rect fr = toScreen(Rect(floatX, floatY, floating.w, floating.h));
            if (zoom == 1) p.blit(floating, fr.x, fr.y); else p.blitScaled(floating, fr, zoom < 1);
        }
        p.strokeRound(cr.inset(-2), 0, 2, t.ink);

        if (drawing && (tool == T_LINE || tool == T_RECT || tool == T_ELLIPSE)) {
            Painter::State s2 = p.save();
            p.clipRect(cr);

            Rect r0 = toScreen(Rect(startX, startY, 1, 1)), r1 = toScreen(Rect(curX, curY, 1, 1));
            drawShape(p, tool, r0.x + r0.w / 2, r0.y + r0.h / 2, r1.x + r1.w / 2, r1.y + r1.h / 2, opaque(fg), imax(1, (int)(size * zoom)));
            p.restore(s2);
        }

        if (hasSel || (drawing && tool == T_SELECT && !movingSel)) {
            Rect s = hasSel ? (floatOn ? Rect(floatX, floatY, sel.w, sel.h) : sel) : Rect(imin(startX, curX), imin(startY, curY), iabs(curX - startX) + 1, iabs(curY - startY) + 1);
            Rect sr = toScreen(s);
            int ph = (int)(wm::nowMs() / 120) % 8;
            auto dash = [&](int x0, int y0, int len, bool horiz) {
                for (int i = -ph; i < len; i += 8) {
                    int a0 = imax(0, i), a1 = imin(len, i + 4);
                    if (a1 <= a0) continue;
                    if (horiz) { p.fill(Rect(x0 + a0, y0, a1 - a0, 2), t.ink); }
                    else p.fill(Rect(x0, y0 + a0, 2, a1 - a0), t.ink);
                }
            };
            p.fill(Rect(sr.x, sr.y, sr.w, 2), rgb(0xFFFFFF)); p.fill(Rect(sr.x, sr.bottom() - 2, sr.w, 2), rgb(0xFFFFFF));
            p.fill(Rect(sr.x, sr.y, 2, sr.h), rgb(0xFFFFFF)); p.fill(Rect(sr.right() - 2, sr.y, 2, sr.h), rgb(0xFFFFFF));
            dash(sr.x, sr.y, sr.w, true); dash(sr.x, sr.bottom() - 2, sr.w, true);
            dash(sr.x, sr.y, sr.h, false); dash(sr.right() - 2, sr.y, sr.h, false);
        }

        if (hoverIn && !panning && (tool == T_BRUSH || tool == T_ERASER || tool == T_PENCIL)) {
            Rect c = toScreen(Rect(curX, curY, 1, 1));
            float r = tool == T_PENCIL ? imax(1, size / 4) * zoom / 2 : size * zoom / 2;
            if (r < 2) r = 2;
            p.strokeCircle(c.x + c.w / 2.0f, c.y + c.h / 2.0f, r, 1.5f, rgb(0xFFFFFF));
            p.strokeCircle(c.x + c.w / 2.0f, c.y + c.h / 2.0f, r + 1.5f, 1.5f, t.ink);
        }
        p.restore(st);

        p.fillRound(bgR.offset(3, 3), 6, t.hardShadow);
        p.fillRound(bgR, 6, opaque(bg)); p.strokeRound(bgR, 6, 2, t.ink);
        p.fillRound(fgR.offset(3, 3), 6, t.hardShadow);
        p.fillRound(fgR, 6, opaque(fg)); p.strokeRound(fgR, 6, 2, t.ink);
        for (int i = 0; i < NPAL; ++i) {
            bool on = PALETTE[i] == fg;
            Rect r = palR[i];
            p.fillRound(r.offset(on ? 4 : 3, on ? 4 : 3), 6, t.hardShadow);
            p.fillRound(r, 6, opaque(PALETTE[i]));
            p.strokeRound(r, 6, on ? 3.0f : 2.0f, t.ink);
        }

        char info[64]; k = 0;
        auto num = [&](int v) { if (v < 0) { info[k++] = '-'; v = -v; } char tt[8]; int q = 0; do { tt[q++] = (char)('0' + v % 10); v /= 10; } while (v); while (q) info[k++] = tt[--q]; };
        num(canvas.w); info[k++] = ' '; info[k++] = (char)0xC3; info[k++] = (char)0x97; info[k++] = ' '; num(canvas.h);
        if (hoverIn) { for (const char* c = "   "; *c; ++c) info[k++] = *c; num(curX); info[k++] = ','; info[k++] = ' '; num(curY); }
        info[k] = 0;
        p.textIn(Rect(W - 260, H - BOT_H + 8, 244, BOT_H - 8), info, F.small, t.textDim, AL_RIGHT | AL_VCENTER);
    }

    void onMouseContent(const MouseEvent& e) override {
        Rect a = area();
        int cx, cy; toCanvas(e.x, e.y, cx, cy);
        if (e.type == MOUSE_DOWN) {
            for (int i = 0; i < NPAL; ++i) if (palR[i].contains(e.x, e.y)) {
                if (e.button == BTN_RIGHT) bg = PALETTE[i]; else fg = PALETTE[i];
                invalidate(Rect(TOOL_W, clientH() - BOT_H, clientW() - TOOL_W, BOT_H));
                return;
            }
            if (fgR.contains(e.x, e.y) || bgR.contains(e.x, e.y)) { u32 t = fg; fg = bg; bg = t; invalidate(); return; }
        }
        if (e.type == MOUSE_WHEEL && a.contains(e.x, e.y)) {
            float z0 = zoom, z1 = zoom * (e.wheel > 0 ? 1.25f : 0.8f);
            if (z1 < 0.1f) z1 = 0.1f;
            if (z1 > 32) z1 = 32;
            Rect r = canvasRect();
            float ux = (e.x - r.x) / z0, uy = (e.y - r.y) / z0;
            zoom = z1;
            Rect r2 = canvasRect();
            offX += (int)(e.x - (r2.x + ux * z1));
            offY += (int)(e.y - (r2.y + uy * z1));
            syncZoom();
            invalidate();
            return;
        }
        if (e.type == MOUSE_LEAVE) { if (hoverIn) { hoverIn = false; invalidate(a); } return; }
        if (e.type == MOUSE_MOVE) {
            bool in = a.contains(e.x, e.y);
            if (in != hoverIn || cx != curX || cy != curY) {
                Rect old = toScreen(Rect(curX - size, curY - size, 2 * size + 2, 2 * size + 2));
                hoverIn = in;
                int px = curX, py = curY;
                curX = cx; curY = cy;
                if (panning) {
                    offX = panOX + e.x - panSX; offY = panOY + e.y - panSY;
                    invalidate(a);
                    return;
                }
                if (drawing) {
                    if (tool == T_BRUSH || tool == T_PENCIL || tool == T_ERASER) { stamp(lastX, lastY, cx, cy); lastX = cx; lastY = cy; }
                    else if (tool == T_SELECT && movingSel && floatOn) {
                        Rect before = toScreen(Rect(floatX, floatY, floating.w, floating.h));
                        floatX = cx - moveDX; floatY = cy - moveDY;
                        invalidate(before.inset(-6));
                        invalidate(toScreen(Rect(floatX, floatY, floating.w, floating.h)).inset(-6));
                        return;
                    } else invalidate(a);
                }
                invalidate(old.inset(-4));
                invalidate(toScreen(Rect(cx - size, cy - size, 2 * size + 2, 2 * size + 2)).inset(-4));
                invalidate(Rect(clientW() - 260, clientH() - BOT_H, 260, BOT_H));
                (void)px; (void)py;
            }
            return;
        }
        if (e.type == MOUSE_DOWN && a.contains(e.x, e.y)) {
            if (e.button == BTN_MIDDLE || (e.button == BTN_LEFT && (e.mods & keyboard::M_SHIFT) && tool != T_SELECT) || (e.button == BTN_LEFT && keyHeldSpace)) {
                panning = true; panSX = e.x; panSY = e.y; panOX = offX; panOY = offY;
                return;
            }
            if (e.button == BTN_RIGHT && (tool == T_BRUSH || tool == T_PENCIL)) { u32 t = fg; fg = bg; bg = t; rightSwap = true; }
            else if (e.button != BTN_LEFT) return;
            startX = lastX = curX = cx; startY = lastY = curY = cy;
            switch (tool) {
                case T_BRUSH: case T_PENCIL: case T_ERASER:
                    snapshot(); drawing = true; stamp(cx, cy, cx, cy); break;
                case T_FILL: floodFill(cx, cy); break;
                case T_PICK:
                    if (cx >= 0 && cy >= 0 && cx < canvas.w && cy < canvas.h) { fg = canvas.row(cy)[cx] & 0xFFFFFF; invalidate(); }
                    break;
                case T_SELECT: {
                    Rect cur = floatOn ? Rect(floatX, floatY, floating.w, floating.h) : sel;
                    if (hasSel && cur.contains(cx, cy)) {
                        liftSelection();
                        movingSel = true; moveDX = cx - floatX; moveDY = cy - floatY;
                    } else { commitFloat(); hasSel = false; movingSel = false; }
                    drawing = true;
                    invalidate(a);
                    break;
                }
                default: drawing = true; break;
            }
            return;
        }
        if (e.type == MOUSE_UP) {
            if (panning) { panning = false; return; }
            if (!drawing) return;
            drawing = false;
            if (tool == T_LINE || tool == T_RECT || tool == T_ELLIPSE) {
                snapshot();
                Painter p(canvas);
                if (hasSel) p.clipRect(sel);
                drawShape(p, tool, startX, startY, curX, curY, opaque(fg), (float)size);
                invalidate(a);
            } else if (tool == T_SELECT) {
                if (movingSel) movingSel = false;
                else {
                    Rect s(imin(startX, curX), imin(startY, curY), iabs(curX - startX) + 1, iabs(curY - startY) + 1);
                    s = s.intersect(canvas.rect());
                    hasSel = s.w > 1 && s.h > 1;
                    sel = s;
                }
                invalidate(a);
            }
            if (rightSwap) { u32 t = fg; fg = bg; bg = t; rightSwap = false; invalidate(); }
        }
    }
    bool rightSwap = false;
    bool keyHeldSpace = false;

    int cursorAt(int x, int y) override {
        if (area().contains(x, y)) {
            if (panning || keyHeldSpace) return CUR_MOVE;
            if (tool == T_SELECT && hasSel) { int cx, cy; toCanvas(x, y, cx, cy); Rect cur = floatOn ? Rect(floatX, floatY, floating.w, floating.h) : sel; if (cur.contains(cx, cy)) return CUR_MOVE; }
            return CUR_ARROW;
        }
        return Form::cursorAt(x, y);
    }

    bool onKeyContent(const KeyEvent& e) override {
        using namespace keyboard;
        if (e.key == ' ') { keyHeldSpace = e.down; return true; }
        if (!e.down) return false;
        bool ctrl = e.mods & M_CTRL, shift = e.mods & M_SHIFT;
        if (ctrl) {
            switch (e.key) {
                case 'z': if (shift) doRedo(); else doUndo(); return true;
                case 'y': doRedo(); return true;
                case 's': save(shift, nullptr); return true;
                case 'o': bOpen->onClick(); return true;
                case 'n': bNew->onClick(); return true;
                case 'c': copySel(); return true;
                case 'x': copySel(); deleteSel(); return true;
                case 'v': paste(); return true;
                case 'a': commitFloat(); setTool(T_SELECT); hasSel = true; sel = canvas.rect(); invalidate(); return true;
                case '0': fitZoom(); offX = offY = 0; syncZoom(); invalidate(); return true;
                case '1': zoom = 1; offX = offY = 0; syncZoom(); invalidate(); return true;
                default: return false;
            }
        }
        if (e.key == K_DELETE) { deleteSel(); return true; }
        if (e.key == K_ESC) { commitFloat(); hasSel = false; invalidate(); return true; }
        if (e.key == K_ENTER) { commitFloat(); invalidate(); return true; }
        if (e.key == '[') { size = imax(1, size - 1); sz->value = size; invalidate(); return true; }
        if (e.key == ']') { size = imin(64, size + 1); sz->value = size; invalidate(); return true; }
        if (e.key == 'x') { u32 t = fg; fg = bg; bg = t; invalidate(); return true; }
        for (int i = 0; i < T_COUNT; ++i) if (e.key == (u16)TOOL_KEY[i]) { setTool(i); return true; }
        return false;
    }

    void onResize() override { Form::onResize(); }

    void onTimer() override {
        Form::onTimer();
        if (hasSel) {
            Rect s = floatOn ? Rect(floatX, floatY, sel.w, sel.h) : sel;
            Rect sr = toScreen(s);
            invalidate(Rect(sr.x - 2, sr.y - 2, sr.w + 4, 6));
            invalidate(Rect(sr.x - 2, sr.bottom() - 4, sr.w + 4, 6));
            invalidate(Rect(sr.x - 2, sr.y - 2, 6, sr.h + 4));
            invalidate(Rect(sr.right() - 4, sr.y - 2, 6, sr.h + 4));
        }
    }
};
}

Window* launchPaint(const char* arg) {
    Paint* p = new Paint();
    p->setTimer(120);
    if (arg && arg[0]) p->load(arg);
    p->centerOn(nullptr);
    wm::add(p, true);
    return p;
}
}
