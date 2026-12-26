// ЫвакОС - отправка в Телеграм глазами человека: окно подтверждения с поворотом,
// обрезкой и подписью, полоска идущих отправок над полем ввода и отмена крестиком.
// Окно нарисовано по мотивам Plasma: спокойные карточки с тонкой рамкой.
#include "applist.hpp"
#include "fileutil.hpp"
#include "player.hpp"
#include "tg_app.hpp"
#include "tg_view_util.hpp"
#include "../fs/ramfs.hpp"
#include "../lib/string.h"
#include "../ui/dialogs.hpp"
#include "../ui/image.hpp"
#include "../ui/widgets.hpp"
#include "../ui/wm.hpp"

namespace yvak::desk {
using namespace tg;
namespace {
constexpr int MAX_ROWS = 8, MAX_SHOWN = 3, ROW_H = 46, SPIN_R = 13;
constexpr int DLG_W = 620, DLG_H = 700, GAP = 12, TOOL_H = 36, CAPTION_H = 42, CHECK_H = 42, FOOT_H = 60;
constexpr int MIN_CROP = 16;
constexpr u32 MAX_ORIGINAL = 192u << 20;

struct Row {
    bool used;
    u64 token;
    PeerKey to;
    char name[64];
    int doneKb, totalKb;
};
Row g_rows[MAX_ROWS];

Row* rowOf(u64 token) {
    for (Row& r : g_rows) if (r.used && r.token == token) return &r;
    return nullptr;
}

const char* mimeOf(const char* name) {
    return hasExt(name, ".png") ? "image/png" : hasExt(name, ".webp") ? "image/webp" : hasExt(name, ".gif") ? "image/gif" :
           hasExt(name, ".bmp") ? "image/bmp" : "image/jpeg";
}

Surface rotated(const Surface& s, bool clockwise) {
    Surface d;
    if (!d.alloc(s.h, s.w)) return d;
    for (int y = 0; y < s.h; ++y) {
        const u32* src = reinterpret_cast<const u32*>(s.row(y));
        for (int x = 0; x < s.w; ++x) {
            int dx = clockwise ? s.h - 1 - y : y, dy = clockwise ? x : s.w - 1 - x;
            reinterpret_cast<u32*>(d.row(dy))[dx] = src[x];
        }
    }
    return d;
}

Surface cropped(const Surface& s, Rect c) {
    Surface d;
    if (!d.alloc(c.w, c.h)) return d;
    for (int y = 0; y < c.h; ++y)
        memcpy(d.row(y), reinterpret_cast<const u32*>(s.row(c.y + y)) + c.x, (u64)c.w * 4);
    return d;
}

class SendWin;
SendWin* g_dlg = nullptr;

class SendWin : public Form {
public:
    SendWin(PeerKey to, const char* name) : Form("Отправить изображение", DLG_W, DLG_H, WF_DECOR | WF_NOMAX | WF_NOMIN | WF_NOTASKBAR | WF_TRANSIENT), to_(to) {
        tgvCopy(name_, name, sizeof(name_));
        setIcon("image");
        g_dlg = this;
        caption_ = add(new TextField("Подпись"));
        send_ = add(new Button("Отправить", BTN_PRIMARY));
        cancel_ = add(new Button("Отмена"));
        send_->onClick = [this]() { submit(); };
        cancel_->onClick = [this]() { close(); };
        caption_->onEnter = [this]() { submit(); };
        setFocus(caption_);
    }
    ~SendWin() override {
        img_.release();
        first_.release();
        if (bytes_) freeBytes(bytes_);
        if (g_dlg == this) g_dlg = nullptr;
    }

    void waitFor(u64 token, u8* bytes, u32 size) { decodeToken_ = token; bytes_ = bytes; bytes_n_ = size; }
    void setImage(Surface s) { img_ = s; remember(); invalidate(); }
    bool decoded(u64 token, Surface& s, bool ok) {
        if (!decodeToken_ || token != decodeToken_) return false;
        decodeToken_ = 0;
        if (ok) setImage(s);
        else { failed_ = true; invalidate(); }
        return true;
    }

    void layout() override {
        int w = clientW();
        Rect foot = footRect();
        send_->r = Rect(w - GAP * 2 - 130, foot.y + 12, 130, 36);
        cancel_->r = Rect(send_->r.x - GAP - 110, foot.y + 12, 110, 36);
        caption_->r = Rect(GAP * 2, foot.y - CHECK_H - GAP - CAPTION_H - GAP, w - GAP * 4, CAPTION_H);
    }

    void paintContent(Painter& p) override {
        const Theme& t = theme();
        const Fonts& F = fonts();
        p.fill(Rect(0, 0, clientW(), clientH()), t.window);
        for (int i = 0; i < 4; ++i) {
            Rect b = toolRect(i);
            bool on = i == 2 && cropping_;
            p.fillRound(b, 6, on ? withAlpha(t.accent, 50) : hover_ == i ? t.hover : t.card);
            p.strokeRound(b, 6, 1, on ? t.accent : t.divider);
            p.iconCentered(TOOL_ICONS[i], 18, b, on ? t.accent : t.text);
        }
        if (cropping_) p.textIn(Rect(toolRect(3).right() + GAP, GAP, clientW() - toolRect(3).right() - GAP * 3, TOOL_H),
                                "Выделите область и нажмите на рамку ещё раз", F.small, t.textDim, AL_LEFT | AL_VCENTER | AL_ELLIPSIS);
        Rect box = previewBox();
        p.fillRound(box, 6, t.card);
        p.strokeRound(box, 6, 1, t.divider);
        if (img_.px) {
            Rect fit = fitted();
            p.blitScaled(img_, fit);
            if (cropping_) paintCrop(p, fit);
        } else {
            p.textIn(box, failed_ ? "Эту картинку не получилось открыть" : "Открываю", F.body, t.textDim, AL_CENTER | AL_VCENTER);
        }
        Rect c = checkRect();
        p.fillRound(c, 6, t.card);
        p.strokeRound(c, 6, 1, t.divider);
        Rect tick(c.x + 12, c.y + 11, 20, 20);
        p.fillRound(tick, 4, compress_ ? t.accent : t.window);
        p.strokeRound(tick, 4, 1, compress_ ? t.accent : t.divider);
        if (compress_) p.iconCentered("check", 16, tick, rgb(0xFFFFFF));
        p.textIn(Rect(c.x + 44, c.y, c.w - 56, c.h), "Сжать изображение", F.body, t.text, AL_LEFT | AL_VCENTER);
        Rect foot = footRect();
        p.fill(foot, t.sidebar);
        p.fill(Rect(foot.x, foot.y, foot.w, 1), t.divider);
    }

    void onMouseContent(const MouseEvent& e) override {
        int h = -1;
        for (int i = 0; i < 4; ++i) if (toolRect(i).contains(e.x, e.y)) h = i;
        if (h != hover_) { hover_ = h; invalidate(); }
        bool down = e.type == MOUSE_DOWN && e.button == BTN_LEFT;
        if (down && h >= 0) { tool(h); return; }
        if (down && checkRect().contains(e.x, e.y)) { compress_ = !compress_; invalidate(); return; }
        if (!cropping_ || !img_.px) return;
        Rect fit = fitted();
        if (down && fit.contains(e.x, e.y)) { dragging_ = true; ax_ = bx_ = e.x; ay_ = by_ = e.y; invalidate(); return; }
        if (e.type == MOUSE_MOVE && dragging_) {
            bx_ = iclamp(e.x, fit.x, fit.right());
            by_ = iclamp(e.y, fit.y, fit.bottom());
            invalidate();
        }
        if (e.type == MOUSE_UP) dragging_ = false;
    }

    void onEscape() override { close(); }

private:
    static constexpr const char* TOOL_ICONS[4] = { "rotate-ccw", "rotate-cw", "crop", "undo-2" };

    Rect toolRect(int i) const { return Rect(GAP * 2 + i * (TOOL_H + 8), GAP, TOOL_H, TOOL_H); }
    Rect footRect() const { return Rect(0, clientH() - FOOT_H, clientW(), FOOT_H); }
    Rect checkRect() const { Rect f = footRect(); return Rect(GAP * 2, f.y - CHECK_H - GAP, clientW() - GAP * 4, CHECK_H); }
    Rect previewBox() const {
        int top = GAP * 2 + TOOL_H, bottom = caption_->r.y - GAP;
        return Rect(GAP * 2, top, clientW() - GAP * 4, imax(40, bottom - top));
    }
    Rect fitted() const {
        Rect b = previewBox();
        int aw = b.w - 16, ah = b.h - 16;
        if (!img_.w || !img_.h) return b;
        int w = aw, h = (int)((i64)img_.h * aw / img_.w);
        if (h > ah) { h = ah; w = (int)((i64)img_.w * ah / img_.h); }
        return Rect(b.x + (b.w - w) / 2, b.y + (b.h - h) / 2, imax(1, w), imax(1, h));
    }
    Rect selection() const {
        return Rect(imin(ax_, bx_), imin(ay_, by_), iabs(bx_ - ax_), iabs(by_ - ay_));
    }
    void paintCrop(Painter& p, Rect fit) {
        Rect s = selection();
        Color shade = withAlpha(rgb(0x000000), 130);
        if (s.w < 2 || s.h < 2) { p.fill(fit, shade); return; }
        p.fill(Rect(fit.x, fit.y, fit.w, s.y - fit.y), shade);
        p.fill(Rect(fit.x, s.bottom(), fit.w, fit.bottom() - s.bottom()), shade);
        p.fill(Rect(fit.x, s.y, s.x - fit.x, s.h), shade);
        p.fill(Rect(s.right(), s.y, fit.right() - s.right(), s.h), shade);
        p.strokeRound(s, 0, 2, theme().accent);
    }

    void remember() {
        first_.release();
        if (first_.alloc(img_.w, img_.h))
            for (int y = 0; y < img_.h; ++y) memcpy(first_.row(y), img_.row(y), (u64)img_.w * 4);
    }
    void replace(Surface s) {
        if (!s.px) { notify("Ывакграм", "Не хватило памяти на правку.", "app-telegram", N_WARN); return; }
        img_.release();
        img_ = s;
        edited_ = true;
        invalidate();
    }
    void tool(int i) {
        if (!img_.px) return;
        if (i == 0 || i == 1) { cropping_ = false; replace(rotated(img_, i == 1)); return; }
        if (i == 3) {
            cropping_ = false;
            Surface c;
            if (!c.alloc(first_.w, first_.h)) return;
            for (int y = 0; y < c.h; ++y) memcpy(c.row(y), first_.row(y), (u64)c.w * 4);
            replace(c);
            edited_ = false;
            return;
        }
        if (cropping_) applyCrop();
        cropping_ = !cropping_;
        ax_ = bx_ = ay_ = by_ = 0;
        invalidate();
    }
    void applyCrop() {
        Rect fit = fitted(), s = selection();
        if (s.w < MIN_CROP || s.h < MIN_CROP) return;
        Rect c((int)((i64)(s.x - fit.x) * img_.w / fit.w), (int)((i64)(s.y - fit.y) * img_.h / fit.h),
               (int)((i64)s.w * img_.w / fit.w), (int)((i64)s.h * img_.h / fit.h));
        c.w = iclamp(c.w, 1, img_.w - c.x);
        c.h = iclamp(c.h, 1, img_.h - c.y);
        replace(cropped(img_, c));
    }
    void submit() {
        if (!img_.px) return;
        if (cropping_) { applyCrop(); cropping_ = false; }
        u64 token = tgUploadBegin(to_, name_, 0);
        const char* cap = caption_->value();
        if (!compress_ && !edited_ && bytes_) {
            tgUploadSized(token, (int)(bytes_n_ >> 10));
            upload(to_, name_, mimeOf(name_), bytes_, bytes_n_, false, cap, token);
            bytes_ = nullptr;
        } else if (compress_ && !edited_ && bytes_) {
            tgSendEncoded(to_, bytes_, bytes_n_, hasExt(name_, ".jpg") || hasExt(name_, ".jpeg"), cap, token);
            bytes_ = nullptr;
        } else {
            tgSendCopy(to_, img_, cap, token, !compress_);
        }
        close();
    }

    PeerKey to_;
    char name_[64];
    TextField* caption_;
    Button* send_;
    Button* cancel_;
    Surface img_, first_;
    u8* bytes_ = nullptr;
    u32 bytes_n_ = 0;
    u64 decodeToken_ = 0;
    bool compress_ = true, edited_ = false, cropping_ = false, dragging_ = false, failed_ = false;
    int hover_ = -1, ax_ = 0, ay_ = 0, bx_ = 0, by_ = 0;
};

void showDialog(SendWin* w) {
    w->centerOn(tgWindow());
    w->owner = tgWindow();
    w->layout();
    wm::add(w, true);
}
}

u64 tgUploadBegin(PeerKey to, const char* name, int totalKb) {
    u64 token = tgvNextToken();
    for (Row& r : g_rows) {
        if (r.used) continue;
        r = Row{ true, token, to, {}, 0, totalKb };
        tgvCopy(r.name, name, sizeof(r.name));
        repaintTelegram();
        return token;
    }
    return token;   // полоска переполнена: файл всё равно уйдёт, только без строки
}

void tgUploadSized(u64 token, int totalKb) {
    if (Row* r = rowOf(token)) { r->totalKb = totalKb; repaintTelegram(); }
}

void tgUploadGone(u64 token) {
    if (Row* r = rowOf(token)) { r->used = false; repaintTelegram(); }
}

void tgUploadProgress(u64 token, int doneKb, int totalKb) {
    Row* r = rowOf(token);
    if (!r) return;
    r->doneKb = doneKb;
    if (totalKb) r->totalKb = totalKb;
}

bool tgUploadsBusy() {
    for (Row& r : g_rows) if (r.used) return true;
    return false;
}

int tgUploadRows(PeerKey to) {
    int n = 0;
    for (Row& r : g_rows) if (r.used && r.to == to) ++n;
    return imin(n, MAX_SHOWN);
}

int tgUploadsH(PeerKey to) { return tgUploadRows(to) * ROW_H; }

void tgUploadPaint(Painter& p, Rect area, PeerKey to) {
    const Theme& t = theme();
    const Fonts& F = fonts();
    p.fill(area, t.sidebar);
    p.fill(Rect(area.x, area.y, area.w, 1), t.divider);
    int y = area.y;
    for (Row& r : g_rows) {
        if (!r.used || !(r.to == to)) continue;
        if (y >= area.bottom()) break;
        float cy = y + ROW_H / 2.0f, cx = area.x + 32.0f;
        p.fillCircle(cx, cy, SPIN_R + 5, t.accent);
        tgSpinner(p, cx, cy, SPIN_R, r.totalKb ? (float)r.doneKb / (float)r.totalKb : 0, rgb(0xFFFFFF), rgb(0xFFFFFF));
        p.textIn(Rect(area.x + 62, y + 5, area.w - 90, 20), r.name, F.bodyMed, t.text, AL_LEFT | AL_VCENTER | AL_ELLIPSIS);
        char line[48];
        if (r.totalKb) tgSizePair(r.doneKb, r.totalKb, line, sizeof(line));
        else tgvCopy(line, "Подготовка", sizeof(line));
        p.textIn(Rect(area.x + 62, y + 24, area.w - 90, 18), line, F.small, t.textDim, AL_LEFT | AL_VCENTER);
        y += ROW_H;
    }
}

bool tgUploadClick(int x, int y, Rect area, PeerKey to) {
    if (x > area.x + 62) return false;
    int row = (y - area.y) / ROW_H, k = 0;
    for (Row& r : g_rows) {
        if (!r.used || !(r.to == to)) continue;
        if (k++ == row) { tgAskCancel(r.token, true); return true; }
    }
    return false;
}

void tgAskCancel(u64 token, bool uploading) {
    messageBox(tgWindow(), "Ывакграм", uploading ? "Отменить отправку?" : "Отменить загрузку?", "Нет|Да", DLG_QUESTION,
               [token](int r) {
                   if (r != 1) return;
                   cancelTransfer(token);
                   g_tg.view.cancelled(token);
                   tgUploadGone(token);
               });
}

void tgSendDialogFile(PeerKey to, const char* path) {
    fs::Node* f = fs::resolve(path, nullptr);
    if (!f || f->isDir || !fs::load(f) || !f->size) {
        notify("Ывакграм", "Этот файл не прочитался.", "app-telegram", N_WARN);
        return;
    }
    if (f->size > MAX_ORIGINAL) { notify("Ывакграм", "Файл слишком большой.", "app-telegram", N_WARN); return; }
    u8* keep = (u8*)allocBytes(f->size);
    u8* forDecode = keep ? (u8*)allocBytes(f->size) : nullptr;
    if (!forDecode) {
        if (keep) freeBytes(keep);
        notify("Ывакграм", "Не хватило памяти на картинку.", "app-telegram", N_WARN);
        return;
    }
    memcpy(keep, f->data, f->size);
    memcpy(forDecode, f->data, f->size);
    SendWin* w = new SendWin(to, f->name);
    u64 token = tgvNextToken();
    w->waitFor(token, keep, (u32)f->size);
    showDialog(w);
    if (!tgDecode(token, forDecode, (u32)f->size, 0, 0)) {
        Surface none;
        w->decoded(token, none, false);
    }
}

void tgSendDialogSurface(PeerKey to, const Surface& s) {
    Surface c;
    if (!c.alloc(s.w, s.h)) { notify("Ывакграм", "Не хватило памяти на картинку.", "app-telegram", N_WARN); return; }
    for (int y = 0; y < s.h; ++y) memcpy(c.row(y), s.row(y), (u64)s.w * 4);
    SendWin* w = new SendWin(to, "image.jpg");
    w->setImage(c);
    showDialog(w);
}

bool tgSendDialogReady(u64 token, Surface& img, bool ok) { return g_dlg && g_dlg->decoded(token, img, ok); }
}
