// ЫвакОС - лист PDF: страницы одна под другой. Общий для "Документов" и быстрого просмотра.
#pragma once
#include "desk.hpp"
#include "../doc/pdf.hpp"
#include "../drivers/keyboard.hpp"
#include "../lib/string.h"

namespace yvak::desk {
constexpr int PAGE_GAP = 18;

// Лист PDF: страницы одна под другой, как в обычной читалке.
class PdfView : public Widget {
public:
    PdfView() { focusable = true; }
    ~PdfView() override { clear(); }

    void clear() {
        delete doc_;
        doc_ = nullptr;
        freeBytes(data_);
        data_ = nullptr;
        for (Cache& c : cache_) { c.s.release(); c.page = -1; }
        cur_ = 0;
        sb_.pos = 0;
        hpos_ = 0;
    }

    bool open(const u8* d, u64 n) {
        clear();
        data_ = (u8*)allocBytes(n ? n : 1);
        if (!data_) return false;
        memcpy(data_, d, n);
        len_ = n;
        doc_ = doc::pdf::Document::open(data_, len_);
        if (!doc_) { freeBytes(data_); data_ = nullptr; return false; }
        fit_ = true;
        invalidate();
        return true;
    }

    const u8* data() const { return data_; }
    u64 size() const { return len_; }
    int pages() const { return doc_ ? doc_->pages() : 0; }
    int current() const { return cur_; }
    int zoomPercent() const { return (int)(zoom_ * 100 + 0.5f); }

    void setZoom(float z) {
        if (z < 0.25f) z = 0.25f;
        if (z > 4.0f) z = 4.0f;
        if (z == zoom_) return;
        hpos_ = 0;
        float mid = (sb_.pos + r.h / 2) / (zoom_ > 0 ? zoom_ : 1);
        zoom_ = z;
        fit_ = false;
        dropCache();
        sb_.pos = (int)(mid * zoom_) - r.h / 2;
        sb_.clamp();
        invalidate();
    }
    void stepZoom(int d) { setZoom(zoom_ * (d > 0 ? 1.25f : 0.8f)); }
    void fitWidth() { fit_ = true; dropCache(); invalidate(); }

    void goPage(int i) {
        if (!doc_ || i < 0 || i >= doc_->pages()) return;
        int y = PAGE_GAP;
        for (int k = 0; k < i; ++k) y += pageH(k) + PAGE_GAP;
        sb_.pos = y - PAGE_GAP;
        sb_.clamp();
        cur_ = i;
        invalidate();
        if (onPage) onPage();
    }
    void step(int d) { goPage(cur_ + d); }

    void paint(Painter& p) override {
        const Theme& t = theme();
        p.fill(r, t.window);
        if (!doc_) return;
        Painter::State st = p.save();
        p.clipRect(r);
        applyFit();
        int total = PAGE_GAP;
        for (int i = 0; i < doc_->pages(); ++i) total += pageH(i) + PAGE_GAP;
        sb_.content = total;
        sb_.view = r.h;
        sb_.track = Rect(r.right() - 12, r.y, 12, r.h);
        sb_.clamp();

        int y = PAGE_GAP;
        int seen = -1;
        for (int i = 0; i < doc_->pages(); ++i) {
            int ph = pageH(i), pw = pageW(i);
            int sy = r.y + y - sb_.pos;
            if (sy + ph > r.y && sy < r.bottom()) {
                int sx = r.x + (r.w - 12 - pw) / 2;
                if (sx < 4) sx = 4;
                clampH(pw);
                sx -= hpos_;
                Rect dst(sx, sy, pw, ph);
                p.shadow(dst, 2, 14, t.shadow, 3);
                p.fill(dst, rgb(0xFFFFFF));
                const Surface* s = surfaceFor(i, pw);
                if (s && s->px) p.blit(*s, sx, sy);
                else p.textIn(dst, "Страница не разобралась", fonts().body, t.textDim, AL_CENTER | AL_VCENTER);
                if (seen < 0) seen = i;
            }
            y += ph + PAGE_GAP;
        }
        if (seen >= 0 && seen != cur_) { cur_ = seen; if (onPage) onPage(); }
        if (sb_.needed()) sb_.paint(p);
        p.restore(st);
    }

    void onMouse(const MouseEvent& e) override {
        if (sb_.needed() && sb_.mouse(e)) { invalidate(); return; }
        if (e.type == MOUSE_WHEEL) {
            if (e.mods & keyboard::M_CTRL) stepZoom(e.wheel > 0 ? 1 : -1);
            else if (e.mods & keyboard::M_SHIFT) { hpos_ -= e.wheel * 80; invalidate(); }
            else { sb_.pos -= e.wheel * 80; sb_.clamp(); invalidate(); }
            return;
        }
        if (e.type == MOUSE_DOWN && e.button == BTN_LEFT) {
            focus();
            drag_ = true;
            dragX_ = e.x; dragY_ = e.y;
            return;
        }
        if (e.type == MOUSE_MOVE && drag_) {
            hpos_ -= e.x - dragX_;
            sb_.pos -= e.y - dragY_;
            dragX_ = e.x; dragY_ = e.y;
            sb_.clamp();
            invalidate();
            return;
        }
        if (e.type == MOUSE_UP) drag_ = false;
    }

    bool onKey(const KeyEvent& e) override {
        if (!e.down) return false;
        using namespace keyboard;
        switch (e.key) {
            case K_DOWN: sb_.pos += 60; break;
            case K_UP: sb_.pos -= 60; break;
            case K_PGDN: case K_SPACE: sb_.pos += r.h - 40; break;
            case K_PGUP: sb_.pos -= r.h - 40; break;
            case K_LEFT: hpos_ -= 60; break;
            case K_RIGHT: hpos_ += 60; break;
            case K_HOME: sb_.pos = 0; hpos_ = 0; break;
            case K_END: sb_.pos = sb_.content; break;
            default:
                if (e.cp == '+' || e.cp == '=') { stepZoom(1); return true; }
                if (e.cp == '-') { stepZoom(-1); return true; }
                return false;
        }
        sb_.clamp();
        invalidate();
        return true;
    }

    int pageText(char* out, int cap) { return doc_ ? doc_->text(cur_, out, cap) : 0; }

    Fn<void()> onPage;

private:
    struct Cache { int page = -1; int w = 0; Surface s; };

    doc::pdf::Document* doc_ = nullptr;
    u8* data_ = nullptr;
    u64 len_ = 0;
    float zoom_ = 1.0f;
    bool fit_ = true;
    int cur_ = 0;
    Cache cache_[3];
    int next_ = 0;
    ScrollBar sb_;
    int hpos_ = 0;
    bool drag_ = false;
    int dragX_ = 0, dragY_ = 0;

    void clampH(int pw) {
        int over = pw - (r.w - 12) + 8;
        if (over < 0) over = 0;
        if (hpos_ > over) hpos_ = over;
        if (hpos_ < 0) hpos_ = 0;
    }

    void dropCache() { for (Cache& c : cache_) { c.s.release(); c.page = -1; } }

    void applyFit() {
        if (!fit_ || !doc_ || r.w < 80) return;
        float w = 612, h = 792;
        doc_->pageSize(cur_, w, h);
        float want = (float)(r.w - 12 - 2 * PAGE_GAP);
        float z = want / (w * 1.3333f);
        if (z < 0.25f) z = 0.25f;
        if (z > 4.0f) z = 4.0f;
        if (absf(z - zoom_) > 0.002f) { zoom_ = z; dropCache(); }
    }

    static float absf(float v) { return v < 0 ? -v : v; }
    float scale() const { return zoom_ * 1.3333f; }

    int pageW(int i) const {
        float w = 612, h = 792;
        doc_->pageSize(i, w, h);
        int v = (int)(w * scale() + 0.5f);
        return v < 8 ? 8 : v;
    }
    int pageH(int i) const {
        float w = 612, h = 792;
        doc_->pageSize(i, w, h);
        int v = (int)(h * scale() + 0.5f);
        return v < 8 ? 8 : v;
    }

    const Surface* surfaceFor(int i, int w) {
        for (Cache& c : cache_) if (c.page == i && c.w == w) return &c.s;
        Cache& c = cache_[next_ % 3];
        ++next_;
        c.s.release();
        c.page = -1;
        if (!doc_->render(i, c.s, scale())) { c.s.release(); return nullptr; }
        c.page = i;
        c.w = w;
        return &c.s;
    }
};
}
