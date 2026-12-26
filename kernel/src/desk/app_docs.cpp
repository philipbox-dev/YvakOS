// ЫвакОС - Документы: просмотр PDF и других документов.
#include "../ui/locale.hpp"
#include "applist.hpp"
#include "docload.hpp"
#include "fileutil.hpp"
#include "../drivers/keyboard.hpp"
#include "../doc/pdf.hpp"
#include "../ui/richtext.hpp"
#include "../ui/dialogs.hpp"
#include "../lib/string.h"

namespace yvak::desk {
namespace {
void scopy(char* d, const char* s, int cap) { int i = 0; if (s) for (; s[i] && i < cap - 1; ++i) d[i] = s[i]; d[i] = 0; }

const int GAP = 18;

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
        int y = GAP;
        for (int k = 0; k < i; ++k) y += pageH(k) + GAP;
        sb_.pos = y - GAP;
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
        int total = GAP;
        for (int i = 0; i < doc_->pages(); ++i) total += pageH(i) + GAP;
        sb_.content = total;
        sb_.view = r.h;
        sb_.track = Rect(r.right() - 12, r.y, 12, r.h);
        sb_.clamp();

        int y = GAP;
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
            y += ph + GAP;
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
        float want = (float)(r.w - 12 - 2 * GAP);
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

class DocsApp : public Form {
public:
    PdfView* pdf;
    RichEdit* rich;
    Button *bOpen, *bPrev, *bNext, *bZoomOut, *bZoomIn, *bFit, *bCopy, *bEdit;
    Label *pageLbl, *zoomLbl, *nameLbl;
    char path[256];
    int mode = 0;          // 0 пусто, 1 PDF, 2 текст с оформлением
    DocInfo info;

    DocsApp(const char* file) : Form("Документы", 1060, 760) {
        minW = 640; minH = 420;
        path[0] = 0;
        DocsApp* self = this;
        auto tool = [&](const char* icon) { return add(new Button("", BTN_ICON, icon)); };

        bOpen = tool("folder-open"); bOpen->onClick = [self]() { self->openDlg(); };
        bPrev = tool("chevron-left"); bPrev->onClick = [self]() { self->pdf->step(-1); };
        bNext = tool("chevron-right"); bNext->onClick = [self]() { self->pdf->step(1); };
        pageLbl = add(new Label("", fonts().bodySemi, AL_CENTER | AL_VCENTER));
        bZoomOut = tool("zoom-out"); bZoomOut->onClick = [self]() { self->pdf->stepZoom(-1); self->refresh(); };
        zoomLbl = add(new Label("", fonts().small, AL_CENTER | AL_VCENTER));
        bZoomIn = tool("zoom-in"); bZoomIn->onClick = [self]() { self->pdf->stepZoom(1); self->refresh(); };
        bFit = tool("scaling"); bFit->onClick = [self]() { self->pdf->fitWidth(); self->refresh(); };
        bCopy = tool("copy"); bCopy->onClick = [self]() { self->copyPage(); };
        bEdit = add(new Button("Изменить", BTN_SECONDARY, "pencil")); bEdit->onClick = [self]() { launch("text", self->path); };
        nameLbl = add(new Label("", fonts().small));
        nameLbl->role = 1;

        pdf = add(new PdfView());
        pdf->onPage = [self]() { self->refresh(); };
        rich = add(new RichEdit());
        rich->readOnly = true;
        rich->visible = false;
        scopy(rich->placeholder, "Откройте документ", 96);

        layout();
        if (file && file[0]) load(file);
        else refresh();
    }

    const char* fileName() const {
        if (!path[0]) return "";
        const char* s = path;
        for (const char* p = path; *p; ++p) if (*p == '/') s = p + 1;
        return s;
    }

    void updateTitle() {
        char t[96]; int k = 0;
        for (const char* s = fileName(); *s && k < 70; ++s) t[k++] = *s;
        if (k) { const char* suf = " - Документы"; for (; *suf && k < 95; ++suf) t[k++] = *suf; }
        else scopy(t, "Документы", 96), k = (int)strlen(t);
        t[k] = 0;
        setTitle(t);
    }

    void refresh() {
        bool isPdf = mode == 1;
        pdf->visible = isPdf;
        rich->visible = mode == 2;
        bPrev->visible = bNext->visible = pageLbl->visible = isPdf;
        bZoomOut->visible = bZoomIn->visible = zoomLbl->visible = bFit->visible = isPdf;
        bCopy->visible = isPdf;
        bEdit->visible = mode == 2;

        char b[48]; int n = 0;
        auto put = [&](const char* s) { s = ui::locale::part(s); for (; *s && n < 44; ++s) b[n++] = *s; };
        auto num = [&](int x) { char t[12]; int q = 0; do { t[q++] = (char)('0' + x % 10); x /= 10; } while (x); while (q && n < 44) b[n++] = t[--q]; };
        if (isPdf && pdf->pages()) {
            num(pdf->current() + 1); put(" из "); num(pdf->pages());
        }
        b[n] = 0;
        pageLbl->setText(b);
        bPrev->enabled = isPdf && pdf->current() > 0;
        bNext->enabled = isPdf && pdf->current() + 1 < pdf->pages();

        n = 0;
        if (isPdf) { num(pdf->zoomPercent()); put("%"); }
        b[n] = 0;
        zoomLbl->setText(b);
        char full[340]; scopy(full, fileName(), 200);
        if (mode == 2 && info.kind[0]) {
            auto more = [&](const char* s) { int l = (int)strlen(full); scopy(full + l, s, (int)sizeof(full) - l); };
            more("   "); more(ui::locale::part(info.kind));
            if (info.cutShort) more(ui::locale::part(", показано не целиком"));
        }
        nameLbl->setText(full);
        layout();
    }

    void layout() override {
        int w = clientW(), h = clientH();
        int x = 12;
        auto place = [&](Widget* b, int bw) { b->r = Rect(x, 10, bw, 38); x += bw + 4; };
        place(bOpen, 38);
        x += 12;
        place(bPrev, 38);
        place(pageLbl, 92);
        place(bNext, 38);
        x += 12;
        place(bZoomOut, 38);
        place(zoomLbl, 54);
        place(bZoomIn, 38);
        place(bFit, 38);
        x += 12;
        place(bCopy, 38);
        bEdit->r = Rect(62, 10, 130, 38);
        if (mode == 2) x = 192;
        nameLbl->r = Rect(x + 8, 10, w - x - 20, 38);

        int top = 58;
        pdf->setRect(Rect(0, top, w, h - top));
        rich->setRect(Rect(0, top, w, h - top));
        invalidate();
    }

    void paintContent(Painter& p) override {
        const Theme& t = theme();
        p.fill(Rect(0, 0, clientW(), 57), t.sidebar);
        p.hline(0, 57, clientW(), t.divider);
        if (!mode) {
            Rect c(0, 58, clientW(), clientH() - 58);
            p.fill(c, t.window);
            paintEmptyState(p, c, "book-open", "Документ не открыт", "PDF, Word, Excel, PowerPoint, OpenDocument, RTF, EPUB, FB2, CSV, Markdown - откройте или перетащите сюда");
        }
    }

    int onDragOver(int, int, const DragData& d) override {
        if (d.count != 1) return DROP_NONE;
        fs::Node* f = fs::lookup(d.paths[0], nullptr);
        return f && !f->isDir ? DROP_OPEN : DROP_NONE;
    }
    void onDrop(int, int, const DragData& d, int) override { load(d.paths[0]); requestFocus(); }

    void load(const char* p) {
        fs::Node* f = fs::resolve(p, nullptr);
        if (!f || f->isDir) { messageBox(this, "Не открылось", "Файл не найден.", "ОК", DLG_ERROR, nullptr); return; }
        if (!f->data && f->ext) fs::load(f);
        const u8* d = reinterpret_cast<const u8*>(f->data);
        u64 n = f->size;
        if (!d || !n) { messageBox(this, "Не открылось", "Файл пустой.", "ОК", DLG_ERROR, nullptr); return; }

        if (doc::pdf::looksLikePdf(d, n)) {
            if (!pdf->open(d, n)) {
                messageBox(this, "Не открылось", "Этот PDF разобрать не удалось.", "ОК", DLG_ERROR, nullptr);
                return;
            }
            mode = 1;
            setFocus(pdf);
        } else {
            DocInfo di;
            if (const char* err = loadDocument(*rich, f, di)) { messageBox(this, "Не открылось", err, "ОК", DLG_ERROR, nullptr); return; }
            info = di;
            mode = 2;
            growTo(rich->pageW + 24);
            setFocus(rich);
        }
        rich->modified = false;
        fs::pathOf(f, path, sizeof(path));
        updateTitle();
        refresh();
        addRecent(path);
    }

    // Широкий лист (таблица): окно раздвигается, насколько пускает экран.
    void growTo(int inner) {
        int w = inner + (frame.w - clientW()), room = wm::screenW() - 40;
        if (w > room) w = room;
        if (maximized || w <= frame.w) return;
        int x = frame.x - (w - frame.w) / 2;
        if (x + w > wm::screenW() - 20) x = wm::screenW() - 20 - w;
        setFrame(Rect(x < 20 ? 20 : x, frame.y, w, frame.h));
    }

    void openDlg() {
        DocsApp* self = this;
        fileDialog(this, FD_OPEN, "Открыть документ", path[0] ? path : nullptr, nullptr,
                   [self](const char* p) { self->load(p); });
    }

    void copyPage() {
        if (mode != 1) return;
        const int cap = 64 * 1024;
        char* buf = (char*)allocBytes(cap);
        if (!buf) return;
        int n = pdf->pageText(buf, cap);
        if (n > 0) {
            clipboard::set(buf, n);
            notify("Документы", "Текст страницы скопирован", "copy");
        } else {
            notify("Документы", "На странице нет текста для копирования", "info");
        }
        freeBytes(buf);
    }

    bool onKeyContent(const KeyEvent& e) override {
        if (!e.down) return false;
        using namespace keyboard;
        bool ctrl = e.mods & M_CTRL;
        if (ctrl && e.key == 'o') { openDlg(); return true; }
        if (mode == 1 && ctrl && e.key == 'c') { copyPage(); return true; }
        return false;
    }
};
}

Window* launchDocs(const char* arg) {
    DocsApp* d = new DocsApp(arg);
    d->centerOn(nullptr);
    wm::add(d, true);
    return d;
}
}
