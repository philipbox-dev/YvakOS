// ЫвакОС - быстрый просмотр (см. quicklook.hpp).
#include "quicklook.hpp"
#include "applist.hpp"
#include "docload.hpp"
#include "files_info.hpp"
#include "fileutil.hpp"
#include "pdfview.hpp"
#include "photo_loader.hpp"
#include "player.hpp"
#include "../doc/office.hpp"
#include "../media/player.hpp"
#include "../ui/editor.hpp"
#include "../ui/richtext.hpp"

namespace yvak::desk {
namespace {
constexpr int BAR_H = 44;                      // нижняя полоса: сведения и время
constexpr u64 TEXT_MAX = 512 << 10;            // длинный журнал показываю с начала
constexpr u64 PDF_MAX = 128ull << 20, DOC_MAX = 32ull << 20;
constexpr int SNIFF = 4096;
constexpr int FAST_TICK = 16, SLOW_TICK = 100;

void scopy(char* d, const char* s, int cap) { int i = 0; for (; s[i] && i < cap - 1; ++i) d[i] = s[i]; d[i] = 0; }
void scat(char* d, const char* s, int cap) { int n = (int)strlen(d); scopy(d + n, s, cap - n); }
void timeText(char* out, u64 ms) {
    u64 s = ms / 1000;
    int k = 0;
    if (s >= 600) out[k++] = (char)('0' + s / 600 % 10);
    out[k++] = (char)('0' + s / 60 % 10); out[k++] = ':';
    out[k++] = (char)('0' + s % 60 / 10); out[k++] = (char)('0' + s % 10); out[k] = 0;
}

class QuickLook : public Form {
public:
    enum Mode { M_INFO, M_PICTURE, M_VIDEO, M_MUSIC, M_PDF, M_DOC, M_TEXT };

    QuickLook(Window* own, Fn<fs::Node*(int)> step)
        : Form("", 900, 640, WF_DECOR | WF_RESIZE | WF_NOMIN | WF_NOTASKBAR | WF_TRANSIENT), step_(step) {
        owner = own;
        minW = 420; minH = 300;
        pdf_ = add(new PdfView());
        rich_ = add(new RichEdit());
        rich_->readOnly = true;
        text_ = add(new TextEditor());
        text_->readOnly = true;
        text_->font = fonts().mono;
        setTimer(SLOW_TICK);
    }
    ~QuickLook() override { drop(); }

    void show(fs::Node* f) {
        drop();
        fs::pathOf(f, path_, sizeof(path_));
        setTitle(f->name);
        mode_ = f->isDir ? M_INFO : pick(f);
        pdf_->visible = mode_ == M_PDF;
        rich_->visible = mode_ == M_DOC;
        text_->visible = mode_ == M_TEXT;
        setFocus(mode_ == M_PDF ? (Widget*)pdf_ : mode_ == M_DOC ? (Widget*)rich_ : mode_ == M_TEXT ? (Widget*)text_ : nullptr);
        layout();
        setTimer(mode_ == M_VIDEO ? FAST_TICK : SLOW_TICK);
        invalidate();
    }

    void layout() override {
        Rect c = body();
        pdf_->setRect(c); rich_->setRect(c); text_->setRect(c);
        if (mode_ == M_PICTURE && full_.px) fitPicture();
    }

    // Клавиши просмотра раньше виджета: пробел в PDF листал бы страницу, а должен закрыть.
    bool onKey(const KeyEvent& e) override {
        using namespace keyboard;
        if (!e.down) return Form::onKey(e);
        if (e.key == K_SPACE || e.key == K_ESC) { destroy(); return true; }
        if (e.key == K_ENTER) {
            fs::Node* f = file();
            destroy();
            if (f) openFile(f);
            return true;
        }
        bool reads = mode_ == M_PDF || mode_ == M_DOC || mode_ == M_TEXT;
        int d = e.key == K_LEFT || (e.key == K_UP && !reads) ? -1 : e.key == K_RIGHT || (e.key == K_DOWN && !reads) ? 1 : 0;
        if (d && !(e.mods & (M_CTRL | M_SHIFT | M_ALT))) {
            if (fs::Node* next = step_(d)) show(next);
            return true;
        }
        return Form::onKey(e);
    }

    void onMouseContent(const MouseEvent& e) override {
        if (e.type != MOUSE_DOWN || e.button != BTN_LEFT) return;
        if (mode_ != M_VIDEO && mode_ != M_MUSIC) return;
        Rect s = seekRect();
        if (duration() && s.inset(-4, -8).contains(e.x, e.y)) {
            u64 to = duration() * (u64)iclamp(e.x - s.x, 0, s.w) / (u64)imax(1, s.w);
            if (mode_ == M_VIDEO) mov_->seekMs(to); else if (ours()) player::seekMs(to);
        } else if (mode_ == M_VIDEO) mov_->pause(!mov_->paused());
        else if (ours()) player::pause(!player::paused());
        invalidate();
    }

    void onTimer() override {
        Form::onTimer();
        if (!file()) { destroy(); return; }
        photoload::Done d;
        while (photoload::take(this, d)) {
            if (d.key != key_) { d.full.release(); d.small.release(); continue; }
            key_ = 0;
            full_ = d.full; small_ = d.small;
            if (!d.ok) mode_ = M_INFO;
            invalidate();
        }
        if (mode_ == M_VIDEO && mov_->pump(wm::nowMs())) invalidate(body());
        if (mode_ == M_INFO && waiting_) invalidate();
        u64 now = wm::nowMs();
        if ((mode_ == M_VIDEO || mode_ == M_MUSIC) && now - lastBar_ > 500) { lastBar_ = now; invalidate(bar()); }
    }

    void paintContent(Painter& p) override {
        const Theme& t = theme();
        const Fonts& F = fonts();
        Rect c = body();
        if (mode_ == M_INFO || mode_ == M_MUSIC) {
            fs::Node* f = file();
            waiting_ = f && paintFileInfo(p, Rect(c.x + (c.w - INFO_W) / 2, c.y, INFO_W, c.h), f);
        } else if (mode_ == M_PICTURE || mode_ == M_VIDEO) {
            p.fill(c, rgb(0x101014));
            if (mode_ == M_VIDEO) {
                const Surface& s = mov_->frame();
                if (s.px) p.blitScaled(s, fit(mov_->width(), mov_->height()), false);
            } else if (full_.px) {
                int sc = imax(1, p.surface().scale);
                Rect r = fit((full_.w + sc - 1) / sc, (full_.h + sc - 1) / sc);
                p.blitScaled(small_.px ? small_ : full_, r, true);
            } else p.textIn(c, "Открываю", F.body, rgb(0xC8C8D0), AL_CENTER | AL_VCENTER);
        }
        paintBar(p);
    }

private:
    static constexpr int INFO_W = 420;
    Fn<fs::Node*(int)> step_;
    PdfView* pdf_;
    RichEdit* rich_;
    TextEditor* text_;
    Mode mode_ = M_INFO;
    char path_[1024] = "";
    media::Player* mov_ = nullptr;
    Surface full_, small_;
    u64 key_ = 0, lastBar_ = 0;
    bool waiting_ = false, cut_ = false, music_ = false;

    fs::Node* file() const { return fs::lookup(path_, nullptr); }
    bool ours() const { return music_ && player::active() && player::current() == file(); }
    Rect body() const { return Rect(0, 0, clientW(), imax(1, clientH() - BAR_H)); }
    Rect bar() const { return Rect(0, clientH() - BAR_H, clientW(), BAR_H); }
    Rect seekRect() const { return Rect(48, bar().y + 16, imax(10, clientW() - 48 - 130), 12); }
    u64 duration() const { return mode_ == M_VIDEO ? mov_->durationMs() : ours() ? player::durMs() : 0; }

    Rect fit(int w, int h) const {
        Rect c = body();
        float s = photoload::fitScale(w, h, c.w, c.h);
        // Видео растягивается на всё окно, картинка больше своего размера не становится.
        if (mode_ == M_VIDEO && w > 0 && h > 0) s = (float)c.w / w < (float)c.h / h ? (float)c.w / w : (float)c.h / h;
        int rw = photoload::scaled(w, s), rh = photoload::scaled(h, s);
        return Rect(c.x + (c.w - rw) / 2, c.y + (c.h - rh) / 2, rw, rh);
    }
    // Размер окна сменился: уменьшенная копия уже не та, до конца перетаскивания рисую с полной.
    void fitPicture() { small_.release(); }

    void drop() {
        photoload::cancelAll(this);
        key_ = 0;
        full_.release(); small_.release();
        delete mov_; mov_ = nullptr;
        if (ours()) player::stop();
        music_ = false; cut_ = false; waiting_ = false;
        pdf_->clear();
    }

    Mode pick(fs::Node* f) {
        if (isImage(f) && (key_ = photoload::request(this, f, photoload::P_VIEW, body().w, body().h, wm::pixelScale(), true))) return M_PICTURE;
        if (media::isVideoName(f->name)) {
            player::stop();
            media::Source* s = media::fsrc::openNode(f);
            mov_ = s ? media::openVideo(s, f->name) : nullptr;
            return mov_ ? M_VIDEO : M_INFO;
        }
        if (media::isAudioName(f->name)) { music_ = player::play(f); return music_ ? M_MUSIC : M_INFO; }
        u64 size = fs::sizeOf(f);
        if (hasExt(f->name, ".pdf")) return size <= PDF_MAX && openPdf(f, size) ? M_PDF : M_INFO;
        if (doc::knownName(f->name) || hasExt(f->name, ".ykd")) {
            DocInfo info;
            if (size > DOC_MAX || loadDocument(*rich_, f, info)) return M_INFO;
            cut_ = info.cutShort;
            return M_DOC;
        }
        return openText(f, size) ? M_TEXT : M_INFO;
    }
    bool openPdf(fs::Node* f, u64 size) {
        if (!f->data && f->ext) fs::load(f);
        return f->data && pdf_->open((const u8*)f->data, size);
    }
    bool openText(fs::Node* f, u64 size) {
        u64 n = size < TEXT_MAX ? size : TEXT_MAX;
        char* b = (char*)allocBytes(n + 1);
        if (!b) return false;
        i64 got = n ? fs::readAt(f, 0, b, n) : 0;
        bool ok = got >= 0;
        for (i64 i = 0; ok && i < got && i < SNIFF; ++i) if (!b[i]) ok = false;
        // Не резать букву пополам.
        if (ok && (u64)got < size) { cut_ = true; while (got > 0 && ((u8)b[got - 1] & 0xC0) == 0x80) --got; if (got > 0 && (u8)b[got - 1] >= 0xC0) --got; }
        if (ok) { b[got] = 0; text_->setText(b, (int)got); text_->setCaret(0); text_->scrollTo(0); }
        freeBytes(b);
        return ok;
    }

    void paintBar(Painter& p) {
        const Theme& t = theme();
        const Fonts& F = fonts();
        Rect b = bar();
        p.fill(b, t.card);
        p.fill(Rect(b.x, b.y, b.w, 2), t.ink);
        if (mode_ == M_VIDEO || mode_ == M_MUSIC) {
            u64 pos = mode_ == M_VIDEO ? mov_->posMs() : ours() ? player::posMs() : 0, dur = duration();
            bool on = mode_ == M_VIDEO ? !mov_->paused() && !mov_->ended() : ours() && !player::paused();
            p.icon(on ? "pause" : "play", 20, 16, b.y + 12, t.text);
            Rect s = seekRect();
            p.fillRound(s, 6, t.window);
            p.strokeRound(s, 6, 2, t.ink);
            int w = dur ? (int)((u64)(s.w - 6) * (pos < dur ? pos : dur) / dur) : 0;
            if (w > 0) p.fillRound(Rect(s.x + 3, s.y + 3, w, s.h - 6), 3, t.accent);
            char line[40], d[16];
            timeText(line, pos); timeText(d, dur);
            scat(line, " / ", sizeof(line)); scat(line, d, sizeof(line));
            p.textIn(Rect(s.right() + 10, b.y, b.right() - s.right() - 20, b.h), line, F.small, t.textDim, AL_RIGHT | AL_VCENTER);
            return;
        }
        fs::Node* f = file();
        if (!f) return;
        char size[32] = "";
        if (!f->isDir) sizeText(fs::sizeOf(f), size);
        p.textIn(Rect(16, b.y, b.w / 2 - 16, b.h), cut_ ? "Показано только начало" : fileType(f), F.small, t.textDim, AL_LEFT | AL_VCENTER | AL_ELLIPSIS);
        p.textIn(Rect(b.w / 2, b.y, b.w / 2 - 16, b.h), size, F.small, t.textDim, AL_RIGHT | AL_VCENTER);
    }
};
}

void quickLook(Window* owner, fs::Node* f, Fn<fs::Node*(int)> step) {
    if (!f) return;
    QuickLook* w = new QuickLook(owner, step);
    w->show(f);
    w->centerOn(owner);
    wm::add(w, true);
}
}
