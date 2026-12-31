// ЫвакОС - правка снимка (см. photo_edit.hpp). Считает photo_adjust.hpp: на экране уменьшенная
// копия, полный размер один раз при сохранении и не в потоке интерфейса.
#include "photo_edit.hpp"
#include "applist.hpp"
#include "bgjob.hpp"
#include "fileutil.hpp"
#include "photo_adjust.hpp"
#include "photo_loader.hpp"
#include "../drivers/keyboard.hpp"
#include "../lib/new.hpp"
#include "../lib/string.h"
#include "../ui/dialogs.hpp"
#include "../ui/image.hpp"
#include "../ui/locale.hpp"

namespace yvak::desk {
namespace {
using namespace yvak::ui;
using namespace yvak::desk::photo;

constexpr int PANEL_W = 268, TOOL_H = 60, PAD = 28, HANDLE = 14, UNDO_MAX = 60;
constexpr int JPEG_QUALITY = 92;
constexpr int NSLIDERS = 6;
const char* const SLIDER_NAMES[NSLIDERS] = { "Яркость", "Контраст", "Тени", "Насыщенность", "Теплота", "Резкость" };

int g_saves = 0;
char g_savedPath[512] = "";

void scopy(char* d, const char* s, int cap) { int i = 0; if (s) for (; s[i] && i < cap - 1; ++i) d[i] = s[i]; d[i] = 0; }
bool isJpeg(const char* n) { return hasExt(n, ".jpg") || hasExt(n, ".jpeg") || hasExt(n, ".JPG") || hasExt(n, ".JPEG"); }
bool isPng(const char* n) { return hasExt(n, ".png") || hasExt(n, ".PNG"); }

// Полный размер: повернуть, обрезать, покрасить, сжать, записать под временным именем.
struct SaveJob : BgJob {
    Surface src;                     // своя, освобождаем сами
    Params p;
    bool jpeg = true, ok = false;
    char dir[400] = "", name[160] = "";

    ~SaveJob() override { src.release(); }
    void run() override {
        Pixels s{ src.px, src.w, src.h, src.stride };
        Frame c = p.crop.w ? p.crop : fullFrame(p, src.w, src.h);
        Surface a, b;
        if (!a.alloc(c.w, c.h)) return;
        geometry(s, p, c, a.px, a.stride);
        if (!plain(p) && b.alloc(c.w, c.h)) {
            color({ a.px, a.w, a.h, a.stride }, p, Tone(p), b.px, b.stride, 0, c.h);
            Surface t = a; a = b; b = t;
        } else if (!plain(p)) { a.release(); return; }
        b.release();
        u64 n = 0;
        u8* out = jpeg ? encodeJpeg(a, JPEG_QUALITY, n) : encodePng(a, n);
        a.release();
        if (!out) return;
        fs::Node* d = fs::resolve(dir, nullptr);
        ok = d && writeAll(d, name, reinterpret_cast<const char*>(out), (int)n);
        freeBytes(out);
    }
};

class PhotoEdit : public Form {
public:
    char path[512] = "";
    Surface img;                     // снимок как есть
    Surface base, shown;             // для экрана: повёрнутый и уменьшенный, затем с цветом
    u64 key = 0;
    bool bad = false, cropping = false, compare = false, dirtyBase = true, dirtyColor = true;
    Params p, undo[UNDO_MAX], redo[UNDO_MAX], before;
    int nundo = 0, nredo = 0;
    bool sliding = false;
    Frame crop;                      // пока тянут рамку
    int ratio = 0;                   // 0 - свободно
    int grab = -1;                   // 0-7 ручки, 8 вся рамка
    int gx = 0, gy = 0;
    Frame grabFrom;
    SaveJob* job = nullptr;
    bool replace = false;
    int px = 1;
    Button *bCrop, *bLeft, *bRight, *bFlipH, *bFlipV, *bUndo, *bRedo, *bCompare, *bCopy, *bSave, *bRatio, *bDone, *bCancel, *bAuto, *bGray, *bReset;
    Slider* sl[NSLIDERS];

    explicit PhotoEdit(fs::Node* f) : Form("Правка фото", 1180, 760) {
        placeKey = "Правка фото";
        minW = 900; minH = 520;
        PhotoEdit* self = this;
        fs::pathOf(f, path, sizeof(path));
        auto tool = [&](const char* icon, const char* text, ButtonKind k, Fn<void()> fn) { Button* b = add(new Button(text, k, icon)); b->onClick = fn; return b; };
        bCrop = tool("crop", "Обрезать", BTN_SECONDARY, [self]() { self->startCrop(); });
        bLeft = tool("rotate-ccw", "", BTN_ICON, [self]() { self->geometryStep([](Params& q, int w, int h) { turn(q, w, h, false); }); });
        bRight = tool("rotate-cw", "", BTN_ICON, [self]() { self->geometryStep([](Params& q, int w, int h) { turn(q, w, h, true); }); });
        bFlipH = tool("flip-horizontal-2", "", BTN_ICON, [self]() { self->geometryStep([](Params& q, int w, int h) { mirror(q, w, h, false); }); });
        bFlipV = tool("flip-vertical-2", "", BTN_ICON, [self]() { self->geometryStep([](Params& q, int w, int h) { mirror(q, w, h, true); }); });
        bUndo = tool("undo-2", "", BTN_ICON, [self]() { self->stepBack(); });
        bRedo = tool("redo-2", "", BTN_ICON, [self]() { self->stepForward(); });
        bCompare = tool("eye", "Было", BTN_SECONDARY, [self]() { self->compare = !self->compare; self->bCompare->checked = self->compare; self->dirtyColor = true; self->invalidate(); });
        bCopy = tool("copy-plus", "Сохранить копию", BTN_SECONDARY, [self]() { self->save(false); });
        bSave = tool("save", "Сохранить", BTN_PRIMARY, [self]() { self->save(true); });
        bRatio = tool("scaling", "Свободно", BTN_SECONDARY, [self]() { self->ratioMenu(); });
        bCancel = tool("x", "Отмена", BTN_SECONDARY, [self]() { self->endCrop(false); });
        bDone = tool("check", "Готово", BTN_PRIMARY, [self]() { self->endCrop(true); });
        bAuto = tool("sparkles", "Само", BTN_SECONDARY, [self]() { self->autoFix(); });
        bGray = tool("contrast", "Ч/Б", BTN_SECONDARY, [self]() { self->push(); self->p.sat = self->p.sat == -100 ? 0 : -100; self->changed(false); });
        bReset = tool("rotate-ccw", "Сбросить всё", BTN_SECONDARY, [self]() { self->push(); self->p = Params(); self->changed(true); });
        for (int i = 0; i < NSLIDERS; ++i) {
            sl[i] = add(new Slider(i == NSLIDERS - 1 ? 0 : -100, 100, 0));
            sl[i]->onChange = [self]() { self->slid(); };
        }
        key = photoload::request(this, f, photoload::P_VIEW, 1600, 1200, 1, true);
        if (!key) bad = true;
        setTimer(20);
        sync();
        layout();
    }
    ~PhotoEdit() override {
        photoload::cancelAll(this);
        img.release(); base.release(); shown.release();
        bgRelease(job);
    }
    bool sessionItem(int i, char* out, int cap) override { if (i) return false; scopy(out, path, cap); return true; }

    bool ready() const { return img.px && !job; }
    int* value(int i) { int* v[] = { &p.light, &p.contrast, &p.shadows, &p.sat, &p.warm, &p.sharp }; return v[i]; }

    // Кнопки и ползунки показывают то, что в p.
    void sync() {
        bool ok = ready();
        for (int i = 0; i < NSLIDERS; ++i) { sl[i]->value = *value(i); sl[i]->enabled = ok && !cropping; }
        Button* edit[] = { bCrop, bLeft, bRight, bFlipH, bFlipV, bCompare, bAuto, bGray };
        for (Button* b : edit) { b->visible = b == bAuto || b == bGray || !cropping; b->enabled = ok && !cropping; }
        bool touched = !(p == Params());
        bUndo->visible = bRedo->visible = bCopy->visible = bSave->visible = !cropping;
        bUndo->enabled = ok && nundo; bRedo->enabled = ok && nredo;
        bReset->enabled = ok && !cropping && touched;
        bCopy->enabled = ok && touched;
        const char* n = path;
        for (const char* c = path; *c; ++c) if (*c == '/') n = c + 1;
        bSave->enabled = ok && touched && (isJpeg(n) || isPng(n));
        bRatio->visible = bCancel->visible = bDone->visible = cropping;
        bGray->checked = p.sat == -100;
        invalidate();
    }
    void changed(bool geom) { dirtyBase = dirtyBase || geom; dirtyColor = true; compare = false; bCompare->checked = false; sync(); }

    void push() {
        if (nundo == UNDO_MAX) { for (int i = 1; i < nundo; ++i) undo[i - 1] = undo[i]; --nundo; }
        undo[nundo++] = p;
        nredo = 0;
    }
    void stepBack() { if (!ready() || cropping || !nundo) return; redo[nredo++] = p; p = undo[--nundo]; changed(true); }
    void stepForward() { if (!ready() || cropping || !nredo) return; undo[nundo++] = p; p = redo[--nredo]; changed(true); }

    template <typename F> void geometryStep(F f) { if (!ready() || cropping) return; push(); f(p, img.w, img.h); changed(true); }

    // Одно движение ползунка - одна отмена, сколько бы промежуточных значений ни пришло.
    void slid() {
        if (!ready()) return;
        if (!sliding) { push(); sliding = true; }
        for (int i = 0; i < NSLIDERS; ++i) *value(i) = sl[i]->value;
        slidAt = wm::nowMs();
        changed(false);
    }
    u64 slidAt = 0;

    void autoFix() {
        if (!ready() || !base.px) return;
        push();
        autoColor({ base.px, base.w, base.h, base.stride }, p);
        changed(false);
    }

    Frame whole() const { return fullFrame(p, img.w, img.h); }
    void startCrop() {
        if (!ready()) return;
        cropping = true;
        crop = p.crop.w ? p.crop : whole();
        ratio = 0; bRatio->setText("Свободно");
        changed(true);
        layout();
    }
    void endCrop(bool keep) {
        if (!cropping) return;
        cropping = false;
        grab = -1;
        Frame w = whole();
        if (keep) { push(); p.crop = crop.w == w.w && crop.h == w.h ? Frame() : crop; }
        changed(true);
        layout();
    }
    static constexpr int RATIOS[6][2] = { { 0, 0 }, { 1, 1 }, { 4, 3 }, { 3, 2 }, { 16, 9 }, { 9, 16 } };
    void ratioMenu() {
        static const char* const NAMES[] = { "Свободно", "1:1", "4:3", "3:2", "16:9", "9:16" };
        MenuItem m[6];
        for (int i = 0; i < 6; ++i) m[i] = { NAMES[i], nullptr, nullptr, i, false, i == ratio };
        Point at = toScreen(bRatio->r.x, bRatio->r.bottom() + 4);
        PhotoEdit* self = this;
        showMenu(this, at.x, at.y, m, 6, [self](int i) {
            if (i < 0 || i > 5) return;
            self->ratio = i;
            self->bRatio->setText(NAMES[i]);
            if (i) self->crop = clampFrame(withRatio(self->whole(), RATIOS[i][0], RATIOS[i][1]), self->whole().w, self->whole().h);
            self->invalidate();
        }, 130);
    }

    void save(bool over) {
        if (!ready()) return;
        fs::Node* f = fs::resolve(path, nullptr);
        if (!f || !f->parent) { notify("Правка фото", "Исходного файла уже нет.", "app-photos", N_WARN); return; }
        SaveJob* j = new SaveJob();
        if (!j || !j->src.alloc(img.w, img.h)) { delete j; notify("Правка фото", "Не хватает памяти.", "app-photos", N_WARN); return; }
        for (int y = 0; y < img.h; ++y) memcpy(j->src.row(y), img.row(y), (u64)img.w * 4);
        j->p = p;
        j->jpeg = isJpeg(f->name);
        fs::pathOf(f->parent, j->dir, sizeof(j->dir));
        char stem[120];
        scopy(stem, f->name, sizeof(stem) - 24);
        for (int i = (int)strlen(stem); i-- > 0;) if (stem[i] == '.') { stem[i] = 0; break; }
        scopy(stem + strlen(stem), locale::part(" (правка)"), 24);
        fs::uniqueName(f->parent, stem, j->jpeg ? ".jpg" : ".png", j->name, sizeof(j->name));
        replace = over;
        if (!bgStart(j)) { delete j; notify("Правка фото", "Не получилось начать сохранение.", "app-photos", N_WARN); return; }
        job = j;
        sync();
    }
    // Старый файл уходит в Корзину, новый занимает его имя: передумать можно всегда.
    void saved() {
        SaveJob* j = job;
        job = nullptr;
        bool ok = j->ok;
        char out[512];
        scopy(out, j->dir, sizeof(out));
        int n = (int)strlen(out);
        out[n++] = '/';
        scopy(out + n, j->name, (int)sizeof(out) - n);
        bgRelease(j);
        if (!ok) { notify("Правка фото", "Не получилось сохранить: проверьте место на диске.", "app-photos", N_WARN); sync(); return; }
        const char* said = "Копия сохранена рядом с исходным снимком.";
        if (replace) {
            fs::Node *old = fs::resolve(path, nullptr), *now = fs::resolve(out, nullptr);
            char name[200];
            scopy(name, old ? old->name : "", sizeof(name));
            if (old && now && moveToTrash(old) && fs::rename(now, name)) { scopy(out, path, sizeof(out)); said = "Снимок сохранён, прежний лежит в Корзине."; }
            else said = "Заменить прежний файл не вышло, правка сохранена копией.";
        }
        ++g_saves;
        scopy(g_savedPath, out, sizeof(g_savedPath));
        notify("Правка фото", said, "app-photos", N_OK);
        close();
    }
    bool onCloseRequest() override { return !job; }

    void onTimer() override {
        Form::onTimer();
        photoload::Done d;
        while (photoload::take(this, d)) {
            if (d.key != key) { d.full.release(); d.small.release(); continue; }
            key = 0;
            d.small.release();
            if (d.ok) { img = d.full; dirtyBase = true; } else bad = true;
            sync();
        }
        if (sliding && wm::nowMs() - slidAt > 700) sliding = false;
        if (job && job->finished()) saved();
    }
    void onResize() override { Form::onResize(); dirtyBase = true; }

    void layout() override {
        int W = clientW(), y = 12, h = 36, x = 16;
        auto place = [&](Button* b, int w) { b->setRect(Rect(x, y, w, h)); x += w + 8; };
        if (cropping) { place(bRatio, 130); place(bCancel, 110); place(bDone, 110); }
        else {
            place(bCrop, 120); x += 8;
            place(bLeft, 36); place(bRight, 36); place(bFlipH, 36); place(bFlipV, 36); x += 8;
            place(bUndo, 36); place(bRedo, 36); x += 8;
            place(bCompare, 90);
            bSave->setRect(Rect(W - 16 - 130, y, 130, h));
            bCopy->setRect(Rect(W - 16 - 130 - 8 - 180, y, 180, h));
        }
        int sx = W - PANEL_W + 20, sw = PANEL_W - 40;
        for (int i = 0; i < NSLIDERS; ++i) sl[i]->setRect(Rect(sx, TOOL_H + 40 + i * 58, sw, 24));
        int by = TOOL_H + 24 + NSLIDERS * 58;
        bAuto->setRect(Rect(sx, by, (sw - 8) / 2, h));
        bGray->setRect(Rect(sx + (sw + 8) / 2, by, (sw - 8) / 2, h));
        bReset->setRect(Rect(sx, by + 44, sw, h));
    }

    Rect canvas() const { return Rect(0, TOOL_H, clientW() - PANEL_W, clientH() - TOOL_H); }
    Frame seen() const { return cropping || !p.crop.w ? whole() : p.crop; }
    Rect picture() const {
        Rect c = canvas().inset(PAD);
        Frame f = seen();
        float s = photoload::fitScale(f.w, f.h, c.w, c.h);
        int w = photoload::scaled(f.w, s), h = photoload::scaled(f.h, s);
        return Rect(c.x + (c.w - w) / 2, c.y + (c.h - h) / 2, w, h);
    }

    void refresh() {
        Rect r = picture();
        Pixels s{ img.px, img.w, img.h, img.stride };
        if (dirtyBase || !base.px || base.w != r.w * px || base.h != r.h * px) {
            Frame f = seen();
            Surface cut;
            base.release();
            if (!cut.alloc(f.w, f.h)) return;
            geometry(s, p, f, cut.px, cut.stride);
            if (cut.w == r.w * px && cut.h == r.h * px) base = cut;
            else { if (base.alloc(r.w * px, r.h * px)) scaleInto(cut, base, false); cut.release(); }
            base.scale = px;
            dirtyBase = false; dirtyColor = true;
        }
        if (!base.px || !dirtyColor) return;
        if (shown.w != base.w || shown.h != base.h) { shown.release(); if (!shown.alloc(base.w, base.h)) return; }
        shown.scale = px;
        Params q = compare ? Params() : p;
        color({ base.px, base.w, base.h, base.stride }, q, Tone(q), shown.px, shown.stride, 0, base.h);
        dirtyColor = false;
    }

    Rect cropRect() const {
        Rect r = picture();
        Frame w = whole();
        auto X = [&](int v) { return r.x + (int)((i64)v * r.w / w.w); };
        auto Y = [&](int v) { return r.y + (int)((i64)v * r.h / w.h); };
        return Rect(X(crop.x), Y(crop.y), X(crop.x + crop.w) - X(crop.x), Y(crop.y + crop.h) - Y(crop.y));
    }
    static Point handle(Rect c, int i) {
        static constexpr int HX[] = { 0, 1, 2, 2, 2, 1, 0, 0 }, HY[] = { 0, 0, 0, 1, 2, 2, 2, 1 };
        return Point{ c.x + c.w * HX[i] / 2, c.y + c.h * HY[i] / 2 };
    }

    void paintContent(Painter& pt) override {
        const Theme& t = theme();
        const Fonts& F = fonts();
        px = pt.surface().scale;
        int W = clientW();
        pt.fill(Rect(0, 0, W, clientH()), t.window);
        Rect c = canvas();
        pt.fill(c, t.dark ? rgb(0x161D2B) : rgb(0xEFE6D3));
        pt.fill(Rect(0, TOOL_H - t.borderPx, W, t.borderPx), t.ink);
        pt.fill(Rect(c.right(), TOOL_H, t.borderPx, c.h), t.ink);
        for (int i = 0; i < NSLIDERS; ++i) {
            Rect l(sl[i]->r.x, sl[i]->r.y - 22, sl[i]->r.w, 20);
            char v[8]; int k = 0, a = *value(i);
            if (a) v[k++] = a < 0 ? '-' : '+';
            if (a < 0) a = -a;
            if (a >= 100) v[k++] = '1';
            if (a >= 10) v[k++] = (char)('0' + a / 10 % 10);
            v[k++] = (char)('0' + a % 10); v[k] = 0;
            pt.textIn(l, SLIDER_NAMES[i], F.small, t.text);
            pt.textIn(l, v, F.small, t.textDim, AL_RIGHT | AL_VCENTER);
        }
        if (!img.px) {
            pt.textIn(c, bad ? "Не удалось открыть картинку" : "Открываю снимок", F.sub, t.textDim, AL_CENTER | AL_VCENTER);
            return;
        }
        refresh();
        Rect r = picture();
        pt.fill(r.offset(8, 8), t.hardShadow);
        if (shown.px) pt.blit(shown, r.x, r.y);
        pt.strokeRound(r.inset(-2), 0, 2, t.ink);
        if (cropping) paintCrop(pt, r);
        if (job) {
            Rect b(c.x + c.w / 2 - 90, c.y + c.h / 2 - 22, 180, 44);
            pt.fillRound(b, 8, rgba(0x000000, 190));
            pt.textIn(b, "Сохраняю", F.sub, rgb(0xFFFFFF), AL_CENTER | AL_VCENTER);
        }
    }
    void paintCrop(Painter& pt, Rect r) {
        Rect k = cropRect();
        Color shade = rgba(0x000000, 140), white = rgb(0xFFFFFF);
        pt.fill(Rect(r.x, r.y, r.w, k.y - r.y), shade);
        pt.fill(Rect(r.x, k.bottom(), r.w, r.bottom() - k.bottom()), shade);
        pt.fill(Rect(r.x, k.y, k.x - r.x, k.h), shade);
        pt.fill(Rect(k.right(), k.y, r.right() - k.right(), k.h), shade);
        for (int i = 1; i < 3; ++i) {
            pt.fill(Rect(k.x + k.w * i / 3, k.y, 1, k.h), rgba(0xFFFFFF, 110));
            pt.fill(Rect(k.x, k.y + k.h * i / 3, k.w, 1), rgba(0xFFFFFF, 110));
        }
        pt.strokeRound(k, 0, 2, white);
        for (int i = 0; i < 8; ++i) {
            Point h = handle(k, i);
            Rect b(h.x - HANDLE / 2, h.y - HANDLE / 2, HANDLE, HANDLE);
            pt.fillRound(b, 3, white);
            pt.strokeRound(b, 3, 2, theme().ink);
        }
        char s[32]; int n = 0;
        auto num = [&](int v) { char q[12]; int m = 0; do { q[m++] = (char)('0' + v % 10); v /= 10; } while (v); while (m) s[n++] = q[--m]; };
        num(crop.w); s[n++] = ' '; s[n++] = 'x'; s[n++] = ' '; num(crop.h); s[n] = 0;
        pt.textIn(Rect(bDone->r.right() + 16, 12, 200, 36), s, fonts().body, theme().textDim);
    }

    int hit(int x, int y) const {
        if (!cropping) return -1;
        Rect k = cropRect();
        for (int i = 0; i < 8; i += 2) { Point h = handle(k, i); if (iabs(x - h.x) <= HANDLE && iabs(y - h.y) <= HANDLE) return i; }
        for (int i = 1; i < 8; i += 2) {
            bool side = i == 3 || i == 7;
            Point h = handle(k, i);
            if (side ? iabs(x - h.x) <= HANDLE / 2 + 2 && y > k.y && y < k.bottom() : iabs(y - h.y) <= HANDLE / 2 + 2 && x > k.x && x < k.right()) return i;
        }
        return k.contains(x, y) ? 8 : -1;
    }
    int cursorAt(int x, int y) override { return hit(x, y) == 8 ? CUR_MOVE : hit(x, y) >= 0 ? CUR_HAND : Form::cursorAt(x, y); }

    void onMouseContent(const MouseEvent& e) override {
        if (!cropping) return;
        if (e.type == MOUSE_DOWN && e.button == BTN_LEFT) { grab = hit(e.x, e.y); gx = e.x; gy = e.y; grabFrom = crop; return; }
        if (e.type == MOUSE_UP) { grab = -1; return; }
        if (e.type == MOUSE_MOVE && grab >= 0) drag(e.x - gx, e.y - gy);
    }
    void drag(int mx, int my) {
        Rect r = picture();
        Frame w = whole(), f = grabFrom;
        int dx = (int)((i64)mx * w.w / imax(1, r.w)), dy = (int)((i64)my * w.h / imax(1, r.h));
        if (grab == 8) { f.x += dx; f.y += dy; crop = clampFrame(f, w.w, w.h); invalidate(); return; }
        bool L = grab == 0 || grab == 6 || grab == 7, R = grab >= 2 && grab <= 4, T = grab <= 2, B = grab >= 4 && grab <= 6;
        int least = imin(16, imin(w.w, w.h));
        int x0 = f.x, y0 = f.y, x1 = f.x + f.w, y1 = f.y + f.h;
        if (L) x0 = iclamp(x0 + dx, 0, x1 - least);
        if (R) x1 = iclamp(x1 + dx, x0 + least, w.w);
        if (T) y0 = iclamp(y0 + dy, 0, y1 - least);
        if (B) y1 = iclamp(y1 + dy, y0 + least, w.h);
        f = { x0, y0, x1 - x0, y1 - y0 };
        if (ratio) {
            // Отношение держим, противоположный край стоит на месте.
            Frame k = withRatio(f, RATIOS[ratio][0], RATIOS[ratio][1]);
            k.x = L ? x1 - k.w : R ? x0 : k.x;
            k.y = T ? y1 - k.h : B ? y0 : k.y;
            f = k;
        }
        crop = clampFrame(f, w.w, w.h);
        invalidate();
    }

    bool onKeyContent(const KeyEvent& e) override {
        if (!e.down) return false;
        using namespace keyboard;
        if (cropping) {
            if (e.key == K_ENTER) { endCrop(true); return true; }
            if (e.key == K_ESC) { endCrop(false); return true; }
            return false;
        }
        bool ctrl = e.mods & M_CTRL;
        if (ctrl && e.key == 'z') { if (e.mods & M_SHIFT) stepForward(); else stepBack(); return true; }
        if (ctrl && e.key == 'y') { stepForward(); return true; }
        if (ctrl && e.key == 's') { if (bSave->enabled) save(true); return true; }
        return false;
    }
};
}

int photoEditCount(const char** path) { if (path) *path = g_savedPath; return g_saves; }

Window* openPhotoEdit(fs::Node* f) {
    if (!f || f->isDir) return nullptr;
    PhotoEdit* w = new PhotoEdit(f);
    w->centerOn(nullptr);
    wm::add(w, true);
    return w;
}
Window* launchPhotoEdit(const char* arg) { return arg && arg[0] ? openPhotoEdit(fs::resolve(arg, nullptr)) : launchPhotos(nullptr); }
}
