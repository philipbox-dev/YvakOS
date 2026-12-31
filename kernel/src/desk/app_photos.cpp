// ЫвакОС - Фото: галерея по папкам и просмотрщик (PNG, BMP, QOI, YKT2).

#include "printing.hpp"
#include "applist.hpp"
#include "../ui/locale.hpp"
#include "../fs/paths.hpp"
#include "fileutil.hpp"
#include "photo_edit.hpp"
#include "photo_loader.hpp"
#include "../drivers/keyboard.hpp"
#include "../ui/image.hpp"
#include "../ui/dialogs.hpp"
#include "../lib/string.h"

namespace yvak::desk {
namespace {
void scopy(char* d, const char* s, int cap) { int i = 0; if (s) for (; s[i] && i < cap - 1; ++i) d[i] = s[i]; d[i] = 0; }

constexpr int MAX_ITEMS = 256;
constexpr int THUMB_W = 216, THUMB_H = 144;

bool imgExt(const char* n) {
    return hasExt(n, ".png") || hasExt(n, ".jpg") || hasExt(n, ".jpeg") || hasExt(n, ".bmp") || hasExt(n, ".qoi") || hasExt(n, ".gif") ||
           hasExt(n, ".PNG") || hasExt(n, ".JPG") || hasExt(n, ".JPEG") || hasExt(n, ".BMP");
}

bool isImg(fs::Node* n) {
    if (!n || n->isDir) return false;
    if (n->data) return isImageData((const u8*)n->data, n->size);
    return n->ext && imgExt(n->name);
}

struct Source { const char* name; const char* icon; char path[96]; };

bool rotate90(const Surface& s, Surface& out) {
    if (!out.alloc(s.h, s.w)) return false;
    for (int y = 0; y < s.h; ++y) {
        const u32* r = s.row(y);
        for (int x = 0; x < s.w; ++x) out.row(x)[s.h - 1 - y] = r[x];
    }
    return true;
}

class Photos : public Form {
public:

    NavList* nav;
    Source src[8];
    int nsrc = 0;
    fs::Node* dir = nullptr;
    fs::Node* items[MAX_ITEMS];
    int nitems = 0;
    Surface thumbs[MAX_ITEMS];
    u64 thumbKey[MAX_ITEMS];      // просьба к загрузчику
    bool thumbDone[MAX_ITEMS];    // ответ пришёл, даже если неудачный
    u64 sizes[MAX_ITEMS];
    u64 idleAfter = 0;
    int px = 1;                   // пикселей на точку у экрана, где окно рисовалось последний раз
    bool viewer = false;

    int gScroll = 0, gHover = -1;
    static constexpr int CANVAS_PAD = 28, GAP = 18, NAV_W = 236, TOOL_H = 60, STRIP_H = 96;

    int cur = -1;
    Surface img;
    Surface fitCache;
    u64 viewKey = 0;              // ждём снимок cur; до него на экране остаётся прошлый
    u64 viewSince = 0;
    bool labelShown = false;
    // Следующий снимок в ту сторону, куда листают, разобран заранее.
    int spare = -1, dir_ = 1;
    u64 spareKey = 0;
    Surface spareImg, spareFit;
    static constexpr u64 WAIT_LABEL_MS = 350;
    static constexpr int IDLE_TICK_MS = 60, BUSY_TICK_MS = 15;
    int rot = 0;
    bool fit = true;
    float zoom = 1;
    float panX = 0, panY = 0;
    bool dragging = false;
    int dragX = 0, dragY = 0;
    float dragPX = 0, dragPY = 0;
    bool badImage = false;
    Button *bBack, *bPrev, *bNext, *bZoomOut, *bZoomIn, *bFit, *bRot, *bWall, *bLock, *bDel, *bEdit, *bTune, *bPrint;
    int edits = photoEditCount(nullptr);

    Photos() : Form("Фото", 1180, 760) {
        minW = 640; minH = 420;
        for (int i = 0; i < MAX_ITEMS; ++i) { thumbKey[i] = 0; thumbDone[i] = false; sizes[i] = 0; }
        Photos* self = this;
        nav = add(new NavList());
        nav->itemH = 40;
        {
            char p[96];
            fs::Node* h = userDir("Картинки");
            fs::pathOf(h, p, sizeof(p));
            int l = (int)strlen(p);
            scopy(p + l, "/Снимки экрана", 96 - l);
            addSource("Снимки экрана", "monitor", p);
            p[l] = 0;
            addSource("Картинки", "image", p);
            h = userDir("Загрузки");
            if (h) { fs::pathOf(h, p, sizeof(p)); addSource("Загрузки", "download", p); }
        }
        addSource("Обои", "layout-grid", paths::BACKGROUNDS);
        addSource("Примеры", "folder", paths::PICTURES);
        addSource("Аватары", "user", paths::FACES);
        for (int i = 0; i < nsrc; ++i) nav->add(src[i].name, src[i].icon);
        nav->onSelect = [self](int i) { self->openDir(fs::resolve(self->src[i].path, nullptr)); self->showGallery(); };

        auto tb = [&](const char* icon, const char* text, ButtonKind k = BTN_ICON) { Button* b = add(new Button(text, k, icon)); return b; };
        bBack = tb("arrow-left", "Галерея", BTN_SECONDARY);
        bBack->onClick = [self]() { self->showGallery(); };
        bPrev = tb("chevron-left", "");
        bPrev->onClick = [self]() { self->step(-1); };
        bNext = tb("chevron-right", "");
        bNext->onClick = [self]() { self->step(1); };
        bZoomOut = tb("minus", "");
        bZoomOut->onClick = [self]() { self->zoomBy(1 / 1.25f, -1, -1); };
        bZoomIn = tb("plus", "");
        bZoomIn->onClick = [self]() { self->zoomBy(1.25f, -1, -1); };
        bFit = tb("square", "Вписать", BTN_SECONDARY);
        bFit->onClick = [self]() { if (!self->ready()) return; self->fit = !self->fit; if (!self->fit) { self->zoom = 1; self->panX = self->panY = 0; } self->updateFitBtn(); self->invalidate(); };
        bRot = tb("rotate-ccw", "");
        bRot->onClick = [self]() { self->rotate(); };
        bWall = tb("monitor", "На обои", BTN_SECONDARY);
        bWall->onClick = [self]() { self->toWallpaper(); };
        bLock = tb("lock", "", BTN_SECONDARY);
        bLock->onClick = [self]() { self->toLockScreen(); };
        bTune = tb("sliders-horizontal", "Правка", BTN_SECONDARY);
        bTune->onClick = [self]() { if (self->cur >= 0 && !self->badImage) { char p[256]; fs::pathOf(self->items[self->cur], p, sizeof(p)); launch("photoedit", p); } };
        bPrint = tb("printer", "", BTN_SECONDARY);
        bPrint->onClick = [self]() { self->print(); };
        bEdit = tb("paintbrush", "", BTN_SECONDARY);
        bEdit->onClick = [self]() { if (self->cur >= 0) { char p[256]; fs::pathOf(self->items[self->cur], p, sizeof(p)); launch("paint", p); } };
        bDel = tb("trash-2", "");
        bDel->onClick = [self]() { self->removeCur(); };
        setTimer(BUSY_TICK_MS);
        if (nsrc) openDir(fs::resolve(src[0].path, nullptr));
        showGallery();
        layout();
    }

    ~Photos() override { clearItems(); img.release(); fitCache.release(); }

    void addSource(const char* name, const char* icon, const char* path) {
        if (nsrc >= 8) return;
        fs::Node* d = fs::resolve(path, nullptr);
        if (!d || !d->isDir) return;
        src[nsrc].name = name; src[nsrc].icon = icon; scopy(src[nsrc].path, path, 96);
        ++nsrc;
    }

    void clearItems() {
        photoload::cancelAll(this);
        dropSpare();
        viewKey = 0;
        for (int i = 0; i < nitems; ++i) { thumbs[i].release(); thumbKey[i] = 0; thumbDone[i] = false; }
        nitems = 0;
    }

    void openDir(fs::Node* d) {
        clearItems();
        dir = d;
        gHover = -1;
        gScroll = 0;
        if (!d || !d->isDir) { invalidate(); return; }
        fs::list(d);
        for (fs::Node* c = d->firstChild; c && nitems < MAX_ITEMS; c = c->nextSibling)
            if (isImg(c)) items[nitems++] = c;

        for (int i = 1; i < nitems; ++i) {
            fs::Node* x = items[i]; int j = i - 1;
            while (j >= 0 && items[j]->mtime < x->mtime) { items[j + 1] = items[j]; --j; }
            items[j + 1] = x;
        }

        for (int i = 0; i < nitems; ++i) sizes[i] = fs::sizeOf(items[i]);

        char p[256]; fs::pathOf(d, p, sizeof(p));
        nav->selected = -1;
        for (int i = 0; i < nsrc; ++i) if (strcmp(src[i].path, p) == 0) nav->selected = i;
        invalidate();
    }

    void showGallery() {
        viewer = false;
        dragging = false;
        nav->visible = true;
        Button* vb[] = { bBack, bPrev, bNext, bZoomOut, bZoomIn, bFit, bRot, bWall, bLock, bDel, bEdit, bTune, bPrint };
        for (Button* b : vb) b->visible = false;
        setTitle(dir ? dir->name : "Фото");
        layout();
        invalidate();
    }

    int onDragOver(int, int, const DragData& d) override {
        fs::Node* f = d.count ? fs::lookup(d.paths[0], nullptr) : nullptr;
        return f && (f->isDir || isImg(f)) ? DROP_OPEN : DROP_NONE;
    }
    void onDrop(int, int, const DragData& d, int) override {
        fs::Node* f = fs::lookup(d.paths[0], nullptr);
        if (!f) return;
        if (f->isDir) { openDir(f); showGallery(); return; }
        openDir(f->parent);
        for (int i = 0; i < nitems; ++i) if (items[i] == f) showImage(i);
        requestFocus();
    }

    void print() {
        if (cur < 0 || badImage) return;
        int n = 0;
        char* d = readAll(items[cur], &n);
        Surface full;                                      // на экране уменьшенная, на бумагу нужна вся
        if (d && decodeImage((const u8*)d, (u64)n, full)) printImage(this, full, items[cur]->name);
        else notify("Печать", "Картинка не открылась.", "app-docs", N_WARN);
        full.release();
        freeBytes(d);
    }

    void dropSpare() {
        photoload::cancel(this, spareKey);
        spareImg.release(); spareFit.release();
        spare = -1; spareKey = 0;
    }

    u64 askView(int i) {
        Rect c = canvas().inset(CANVAS_PAD);
        return photoload::request(this, items[i], photoload::P_VIEW, imax(1, c.w), imax(1, c.h), px, true);
    }

    void showImage(int i) {
        if (i < 0 || i >= nitems) return;
        cur = i;
        viewer = true;
        dragging = false;
        nav->visible = false;
        Button* vb[] = { bBack, bPrev, bNext, bZoomOut, bZoomIn, bFit, bRot, bWall, bLock, bDel, bEdit, bTune, bPrint };
        for (Button* b : vb) b->visible = true;
        photoload::cancel(this, viewKey);
        viewKey = 0;
        if (spare == i && spareImg.px) {
            setView(spareImg, spareFit);
            spareImg = Surface(); spareFit = Surface();
            spare = -1;
        } else {
            if (spare == i && spareKey) {       // уже в работе, просто дождаться
                viewKey = spareKey;
                spare = -1; spareKey = 0;
            } else {
                dropSpare();
                viewKey = askView(i);
            }
            viewSince = wm::nowMs();
            if (!viewKey) setBad();
        }
        idleAfter = wm::nowMs() + 120;
        setTimer(BUSY_TICK_MS);
        setTitle(items[i]->name);
        updateFitBtn();
        layout();
        invalidate();
    }

    void setView(const Surface& full, const Surface& small) {
        img.release(); fitCache.release();
        img = full;
        fitCache = small;
        rot = 0; fit = true; zoom = 1; panX = panY = 0;
        badImage = false;
        updateFitBtn();
        if (cur >= 0 && !thumbs[cur].px && thumbs[cur].alloc(THUMB_W * px, THUMB_H * px)) {
            thumbs[cur].scale = px;
            scaleInto(fitCache.px ? fitCache : img, thumbs[cur], true);
            photoload::cancel(this, thumbKey[cur]);
            thumbDone[cur] = true;
        }
    }

    void setBad() { img.release(); fitCache.release(); badImage = true; }

    // Пока грузится новый снимок, на экране прошлый: крутить и увеличивать его незачем.
    bool ready() const { return !viewKey && img.px; }

    void step(int d) {
        if (!nitems) return;
        dir_ = d;
        showImage((cur + d + nitems) % nitems);
    }

    void updateFitBtn() { bFit->setText(fit ? "100%" : "Вписать"); }

    Rect canvas() const { return Rect(0, TOOL_H, clientW(), clientH() - TOOL_H - (nitems > 1 ? STRIP_H : 0)); }

    float fitScale() const {
        Rect c = canvas().inset(CANVAS_PAD);
        return photoload::fitScale(img.w, img.h, c.w, c.h);
    }
    float scale() const { return fit ? fitScale() : zoom; }

    void zoomBy(float k, int mx, int my) {
        if (!ready()) return;
        float s0 = scale();
        float s1 = s0 * k;
        if (s1 < 0.05f) s1 = 0.05f;
        if (s1 > 16) s1 = 16;
        Rect c = canvas();

        if (mx >= 0) {
            float cx = c.x + c.w / 2.0f + panX, cy = c.y + c.h / 2.0f + panY;
            float ux = (mx - cx) / s0, uy = (my - cy) / s0;
            panX = mx - c.x - c.w / 2.0f - ux * s1;
            panY = my - c.y - c.h / 2.0f - uy * s1;
        } else { panX *= s1 / s0; panY *= s1 / s0; }
        fit = false; zoom = s1;
        updateFitBtn();
        invalidate();
    }

    void rotate() {
        if (!ready()) return;
        Surface r;
        if (!rotate90(img, r)) return;
        img.release();
        img = r;
        fitCache.release();
        rot = (rot + 90) % 360;
        invalidate();
    }

    void toWallpaper() {
        if (cur < 0) return;
        if (setWallpaperFile(items[cur])) notify("Обои", "Картинка поставлена на рабочий стол.", "app-photos", N_OK);
        else notify("Обои", "Не получилось: не хватило места или файл повреждён.", "app-photos", N_WARN);
    }

    // Экран блокировки берёт картинку прямо отсюда, копия не нужна.
    void toLockScreen() {
        if (cur < 0 || badImage || viewKey) return;
        char path[256];
        fs::pathOf(items[cur], path, sizeof(path));
        setCfg("lock.image", path);
        setCfgInt("lock.bg", 2);
        notify("Экран блокировки", "Картинка поставлена на экран блокировки.", "lock", N_OK);
    }

    void removeCur() {
        if (cur < 0) return;
        Photos* self = this;
        messageBox(this, "Удалить картинку?", "Она уйдёт в корзину.", "Удалить|Отмена", DLG_QUESTION, [self](int b) {
            if (b != 0 || self->cur < 0) return;
            moveToTrash(self->items[self->cur]);
            int keep = self->cur;
            self->openDir(self->dir);
            if (!self->nitems) { self->showGallery(); return; }
            self->showImage(keep < self->nitems ? keep : self->nitems - 1);
        });
    }

    void layout() override {
        int W = clientW();
        nav->setRect(Rect(12, 16, NAV_W - 24, clientH() - 32));
        if (!viewer) return;
        int y = 12, h = 36;
        bBack->setRect(Rect(16, y, 130, h));
        int x = W - 16;
        auto place = [&](Button* b, int w) { x -= w; b->setRect(Rect(x, y, w, h)); x -= 8; };
        place(bDel, 36);
        place(bLock, 36);
        place(bWall, 120);
        place(bEdit, 36);
        place(bPrint, 36);
        place(bTune, 110);
        place(bRot, 36);
        x -= 10;
        place(bFit, 100);
        place(bZoomIn, 36);
        place(bZoomOut, 36);
        x -= 10;
        place(bNext, 36);
        place(bPrev, 36);
    }

    void paintContent(Painter& p) override {
        px = p.surface().scale;
        if (viewer) paintViewer(p);
        else paintGallery(p);
    }

    int gCols() const { int w = clientW() - NAV_W - 24; return imax(1, (w + GAP) / (THUMB_W + GAP)); }
    Rect gCell(int i) const {
        int cols = gCols();
        int gw = clientW() - NAV_W - 24;
        int x0 = NAV_W + 12 + (gw - (cols * (THUMB_W + GAP) - GAP)) / 2;
        return Rect(x0 + (i % cols) * (THUMB_W + GAP), 92 + (i / cols) * (THUMB_H + 46 + GAP) - gScroll, THUMB_W, THUMB_H);
    }
    int gContentH() const { int cols = gCols(); return 92 + (nitems + cols - 1) / cols * (THUMB_H + 46 + GAP) + 20; }
    void gClamp() { int m = gContentH() - clientH(); gScroll = iclamp(gScroll, 0, imax(0, m)); }

    void paintGallery(Painter& p) {
        const Theme& t = theme();
        const Fonts& F = fonts();
        int W = clientW(), H = clientH();
        p.fill(Rect(0, 0, NAV_W, H), t.sidebar);
        p.fill(Rect(NAV_W, 0, t.borderPx, H), t.ink);
        Painter::State st = p.save();
        p.clipRect(Rect(NAV_W + 2, 0, W - NAV_W - 2, H));
        int x = NAV_W + 32;
        p.text(x, 22 - gScroll, nav->selected >= 0 && nsrc ? src[nav->selected].name : dir ? dir->name : "Фото", F.headerBold, t.text);
        char cnt[48]; int k = 0; int v = nitems; char tt[8]; int q = 0; do { tt[q++] = (char)('0' + v % 10); v /= 10; } while (v); while (q) cnt[k++] = tt[--q];
        const char* word = nitems % 10 == 1 && nitems % 100 != 11 ? " картинка" : (nitems % 10 >= 2 && nitems % 10 <= 4 && (nitems % 100 < 10 || nitems % 100 >= 20)) ? " картинки" : " картинок";
        if (ui::locale::english) word = nitems == 1 ? " picture" : " pictures";
        for (const char* c = word; *c; ++c) cnt[k++] = *c;
        cnt[k] = 0;
        p.text(x + 2, 64 - gScroll, cnt, F.small, t.textDim);
        if (!nitems) {
            p.iconCentered("image", 40, Rect(NAV_W, H / 2 - 60, W - NAV_W, 48), t.textFaint);
            p.textIn(Rect(NAV_W, H / 2, W - NAV_W, 24), "Здесь пока нет картинок", F.sub, t.textDim, AL_CENTER | AL_VCENTER);
            p.textIn(Rect(NAV_W, H / 2 + 28, W - NAV_W, 22), "Снимки экрана (PrtSc) сохраняются сюда", F.small, t.textFaint, AL_CENTER | AL_VCENTER);
        }
        for (int i = 0; i < nitems; ++i) {
            Rect r = gCell(i);
            Rect full(r.x, r.y, r.w, r.h + 46);
            if (!p.visible(full.inset(-8))) continue;
            bool hov = i == gHover;
            int sh = hov ? 7 : 5;
            p.fillRound(r.offset(sh, sh), RADIUS_S, t.hardShadow);
            if (thumbs[i].px) p.blitScaledRound(thumbs[i], r, RADIUS_S);
            else {
                p.fillRound(r, RADIUS_S, t.card);
                p.iconCentered("image", 28, r, t.textFaint);
            }
            p.strokeRound(r, RADIUS_S, hov ? 3.0f : 2.0f, t.ink);
            p.textIn(Rect(r.x + 2, r.bottom() + 8, r.w - 4, 20), items[i]->name, F.bodySemi, t.text, AL_LEFT | AL_VCENTER | AL_ELLIPSIS);
            char sz[24]; sizeText(sizes[i], sz);
            p.textIn(Rect(r.x + 2, r.bottom() + 26, r.w - 4, 18), sz, F.caption, t.textFaint, AL_LEFT | AL_VCENTER);
        }
        p.restore(st);
    }

    Rect imageRect(float s) const {
        Rect c = canvas();
        int w = photoload::scaled(img.w, s), h = photoload::scaled(img.h, s);
        float cx = c.x + c.w / 2.0f + (fit ? 0 : panX), cy = c.y + c.h / 2.0f + (fit ? 0 : panY);
        return Rect((int)(cx - w / 2.0f), (int)(cy - h / 2.0f), w, h);
    }

    void paintChecker(Painter& p, Rect r) {
        const Theme& t = theme();
        Color a = t.dark ? rgb(0x2A3346) : rgb(0xFFFFFF), b = t.dark ? rgb(0x232B3B) : rgb(0xECE6DA);
        Rect v = r.intersect(p.clipLocal());
        int cs = 12;
        for (int y = v.y - ((v.y - r.y) % cs); y < v.bottom(); y += cs)
            for (int x = v.x - ((v.x - r.x) % cs); x < v.right(); x += cs)
                p.fill(Rect(x, y, cs, cs).intersect(r), (((x - r.x) / cs + (y - r.y) / cs) & 1) ? b : a);
    }

    void paintViewer(Painter& p) {
        const Theme& t = theme();
        const Fonts& F = fonts();
        int W = clientW();

        p.fill(Rect(0, TOOL_H - t.borderPx, W, t.borderPx), t.ink);
        Rect c = canvas();
        p.fill(c, t.dark ? rgb(0x161D2B) : rgb(0xEFE6D3));

        char info[96]; int k = 0;
        auto num = [&](int v) { char tt[12]; int q = 0; do { tt[q++] = (char)('0' + v % 10); v /= 10; } while (v); while (q) info[k++] = tt[--q]; };
        if (ready()) { num(img.w); info[k++] = ' '; info[k++] = (char)0xC3; info[k++] = (char)0x97; info[k++] = ' '; num(img.h); for (const char* s = "   "; *s; ++s) info[k++] = *s; num((int)(scale() * 100 + 0.5f)); info[k++] = '%'; }
        for (const char* s = "   "; *s; ++s) info[k++] = *s;
        num(cur + 1); for (const char* s = ui::locale::english ? " of " : " из "; *s; ++s) info[k++] = *s; num(nitems);
        info[k] = 0;
        p.textIn(Rect(160, 12, bPrev->r.x - 170, 36), info, F.small, t.textDim, AL_LEFT | AL_VCENTER | AL_ELLIPSIS);
        if (viewKey && (!img.px || wm::nowMs() - viewSince >= WAIT_LABEL_MS)) {
            p.textIn(c, "Открываю снимок", F.sub, t.textDim, AL_CENTER | AL_VCENTER);
        } else if (badImage || !img.px) {
            p.iconCentered("file-image", 40, Rect(c.x, c.y + c.h / 2 - 50, c.w, 48), t.textFaint);
            p.textIn(Rect(c.x, c.y + c.h / 2 + 6, c.w, 24), "Не удалось открыть картинку", F.sub, t.textDim, AL_CENTER | AL_VCENTER);
        } else {
            Painter::State st = p.save();
            p.clipRect(c);
            float s = scale();
            Rect r = imageRect(s);

            p.fill(r.offset(8, 8), t.hardShadow);
            paintChecker(p, r);
            if (s < 0.999f) {
                if (fitCache.w != r.w * px || fitCache.h != r.h * px || !fitCache.px) {
                    fitCache.release();
                    if (fitCache.alloc(r.w * px, r.h * px)) { fitCache.scale = px; scaleInto(img, fitCache, false); }
                }
                if (fitCache.px) p.blit(fitCache, r.x, r.y);
                else p.blitScaled(img, r, false);
            } else if (s > 1.001f) p.blitScaled(img, r, s < 3);
            else p.blit(img, r.x, r.y);
            p.strokeRound(r.inset(-2), 0, 2, t.ink);
            p.restore(st);
        }

        if (nitems > 1) {
            int sy = c.bottom();
            p.fill(Rect(0, sy, W, STRIP_H), t.sidebar);
            p.fill(Rect(0, sy, W, t.borderPx), t.ink);
            int tw = 96, th = 64, gap = 10;
            int vis = (W - 32) / (tw + gap);
            int first = iclamp(cur - vis / 2, 0, imax(0, nitems - vis));
            int x0 = (W - imin(vis, nitems) * (tw + gap) + gap) / 2;
            for (int i = first; i < nitems && i < first + vis; ++i) {
                Rect r(x0 + (i - first) * (tw + gap), sy + (STRIP_H - th) / 2 + 1, tw, th);
                if (i == cur) p.fillRound(r.offset(4, 4), 6, t.hardShadow);
                if (thumbs[i].px) p.blitScaledRound(thumbs[i], r, 6);
                else p.fillRound(r, 6, t.card);
                p.strokeRound(r, 6, i == cur ? 3.0f : 1.5f, i == cur ? t.accent : t.ink);
            }
        }
    }

    int stripHit(int x, int y) {
        if (!viewer || nitems <= 1) return -1;
        Rect c = canvas();
        int W = clientW();
        if (y < c.bottom() || y > c.bottom() + STRIP_H) return -1;
        int tw = 96, gap = 10;
        int vis = (W - 32) / (tw + gap);
        int first = iclamp(cur - vis / 2, 0, imax(0, nitems - vis));
        int x0 = (W - imin(vis, nitems) * (tw + gap) + gap) / 2;
        if (x < x0) return -1;
        int i = first + (x - x0) / (tw + gap);
        return i < nitems && i < first + vis ? i : -1;
    }

    void onMouseContent(const MouseEvent& e) override {
        if (e.type == MOUSE_WHEEL) idleAfter = wm::nowMs() + 160;
        if (!viewer) {
            if (e.type == MOUSE_WHEEL) { gScroll -= e.wheel * 80; gClamp(); invalidate(); return; }
            int hit = -1;
            for (int i = 0; i < nitems; ++i) { Rect r = gCell(i); if (Rect(r.x, r.y, r.w, r.h + 46).contains(e.x, e.y) && e.x > NAV_W) { hit = i; break; } }
            if (e.type == MOUSE_MOVE || e.type == MOUSE_LEAVE) { if (e.type == MOUSE_LEAVE) hit = -1; if (hit != gHover) {
                if (gHover >= 0) invalidate(gCell(gHover).inset(-10));
                gHover = hit;
                if (hit >= 0) invalidate(gCell(hit).inset(-10));
            } return; }
            if (e.type == MOUSE_DOWN && e.button == BTN_LEFT && hit >= 0) showImage(hit);
            return;
        }
        if (e.type == MOUSE_WHEEL) {
            if (canvas().contains(e.x, e.y)) zoomBy(e.wheel > 0 ? 1.2f : 1 / 1.2f, e.x, e.y);
            return;
        }
        if (e.type == MOUSE_DOWN && e.button == BTN_LEFT) {
            int si = stripHit(e.x, e.y);
            if (si >= 0) { showImage(si); return; }
            if (!canvas().contains(e.x, e.y)) return;
            if (!ready()) return;
            if (e.clicks >= 2) { fit = !fit; if (!fit) { zoom = 1; panX = panY = 0; } updateFitBtn(); invalidate(); return; }
            if (fit) { panX = panY = 0; zoom = fitScale(); }
            dragging = true; dragX = e.x; dragY = e.y; dragPX = panX; dragPY = panY;
            return;
        }
        if (e.type == MOUSE_MOVE && dragging) {
            if (fit && (e.x != dragX || e.y != dragY)) { fit = false; updateFitBtn(); }
            panX = dragPX + (e.x - dragX); panY = dragPY + (e.y - dragY);
            invalidate();
            return;
        }
        if (e.type == MOUSE_UP) dragging = false;
    }

    int cursorAt(int x, int y) override {
        if (viewer && canvas().contains(x, y) && !fit) return CUR_MOVE;
        if (!viewer && x > NAV_W) for (int i = 0; i < nitems; ++i) if (gCell(i).contains(x, y)) return CUR_HAND;
        return Form::cursorAt(x, y);
    }

    bool onKeyContent(const KeyEvent& e) override {
        if (!e.down) return false;
        using namespace keyboard;
        if (!viewer) {
            if (e.key == K_ENTER && nitems) { showImage(imax(0, gHover)); return true; }
            return false;
        }
        if ((e.mods & M_CTRL) && e.key == 'p') { print(); return true; }
        switch (e.key) {
            case K_LEFT: step(-1); return true;
            case K_RIGHT: case ' ': step(1); return true;
            case K_ESC: case K_BACKSPACE: showGallery(); return true;
            case K_DELETE: removeCur(); return true;
            case '+': case '=': zoomBy(1.25f, -1, -1); return true;
            case '-': zoomBy(1 / 1.25f, -1, -1); return true;
            case '0': if (!ready()) return true; fit = true; updateFitBtn(); invalidate(); return true;
            case '1': if (!ready()) return true; fit = false; zoom = 1; panX = panY = 0; updateFitBtn(); invalidate(); return true;
            case 'r': rotate(); return true;
            case 'e': bTune->onClick(); return true;
            case K_F11: wm::toggleMaximize(this); return true;
            default: return false;
        }
    }

    bool sessionItem(int i, char* out, int cap) override { if (i || !(viewer && cur >= 0 && !fs::gone(items[cur]))) return false; fs::pathOf(items[cur], out, cap); return true; }
    void onTimer() override {
        Form::onTimer();
        const char* fresh = nullptr;
        if (int n = photoEditCount(&fresh); n != edits) { edits = n; afterEdit(fresh); }
        photoload::Done d;
        while (photoload::take(this, d)) accept(d);
        if (viewKey && wm::nowMs() - viewSince >= WAIT_LABEL_MS && !labelShown) { labelShown = true; invalidate(canvas()); }
        if (!viewKey) labelShown = false;
        bool waiting = false;
        // Во время перетаскивания и быстрого листания лишнего не прошу.
        if (visible && !minimized && !dragging && !viewKey && wm::nowMs() >= idleAfter) { askSpare(); waiting = askThumbs(); }
        setTimer(viewKey || spareKey || waiting || wm::nowMs() < idleAfter ? BUSY_TICK_MS : IDLE_TICK_MS);
    }

    // В этой папке сохранили правку: перечитать и показать её.
    void afterEdit(const char* path) {
        fs::Node* f = fs::resolve(path, nullptr);
        if (!f || !dir || f->parent != dir) return;
        bool was = viewer;
        openDir(dir);
        if (was) for (int i = 0; i < nitems; ++i) if (items[i] == f) { showImage(i); return; }
        if (was) showGallery();
    }

    void accept(photoload::Done& d) {
        if (d.key == viewKey) {
            viewKey = 0;
            if (d.ok) setView(d.full, d.small); else setBad();
            invalidate();
            return;
        }
        if (d.key == spareKey) {
            spareKey = 0;
            spareImg = d.full; spareFit = d.small;
            return;
        }
        for (int i = 0; i < nitems; ++i) {
            if (thumbKey[i] != d.key || thumbDone[i]) continue;
            thumbDone[i] = true;
            if (!d.ok) break;
            thumbs[i] = d.small;
            invalidate(viewer ? Rect(0, canvas().bottom(), clientW(), STRIP_H) : gCell(i));
            return;
        }
        d.full.release(); d.small.release();
    }

    void askSpare() {
        if (!viewer || nitems < 2 || cur < 0 || spare >= 0 || !photoload::roomForSpare()) return;
        int i = (cur + dir_ + nitems) % nitems;
        spareKey = askView(i);
        if (spareKey) spare = i;
    }

    // Просит миниатюры, которые видно, и снимает просьбы с тех, что уже прокрутили.
    bool askThumbs() {
        int vis = imax(0, (clientW() - 32) / 106);
        int first = viewer ? iclamp(cur - vis / 2, 0, imax(0, nitems - vis)) : 0;
        int end = viewer ? imin(first + vis, nitems) : nitems;
        bool waiting = false;
        for (int i = 0; i < nitems; ++i) {
            if (thumbDone[i]) continue;
            Rect cell = gCell(i);
            bool seen = viewer ? i >= first && i < end : cell.bottom() > 0 && cell.y < clientH();
            if (!seen) {
                photoload::cancel(this, thumbKey[i]);
                thumbKey[i] = 0;
                continue;
            }
            if (!thumbKey[i]) thumbKey[i] = photoload::request(this, items[i], photoload::P_COVER, THUMB_W, THUMB_H, px, false);
            waiting = true;
        }
        return waiting;
    }

    void onResize() override { Form::onResize(); fitCache.release(); gClamp(); }
};
}

Window* launchPhotos(const char* arg) {
    Photos* ph = new Photos();
    if (arg && arg[0]) {
        fs::Node* f = fs::resolve(arg, nullptr);
        if (f && !f->isDir) {
            ph->openDir(f->parent);
            for (int i = 0; i < ph->nitems; ++i) if (ph->items[i] == f) ph->showImage(i);
        } else if (f && f->isDir) ph->openDir(f);
    }
    ph->centerOn(nullptr);
    wm::add(ph, true);
    return ph;
}
}
