// ЫвакОС - Документы: просмотр PDF и других документов.
#include "../ui/locale.hpp"
#include "applist.hpp"
#include "docload.hpp"
#include "pdfview.hpp"
#include "printing.hpp"
#include "fileutil.hpp"
#include "../drivers/keyboard.hpp"
#include "../doc/pdf.hpp"
#include "../ui/richtext.hpp"
#include "../ui/dialogs.hpp"
#include "../lib/string.h"

namespace yvak::desk {
namespace {
void scopy(char* d, const char* s, int cap) { int i = 0; if (s) for (; s[i] && i < cap - 1; ++i) d[i] = s[i]; d[i] = 0; }

class DocsApp : public Form {
public:
    PdfView* pdf;
    RichEdit* rich;
    Button *bOpen, *bPrev, *bNext, *bZoomOut, *bZoomIn, *bFit, *bCopy, *bEdit, *bPrint;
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
        bPrint = tool("printer"); bPrint->onClick = [self]() { self->print(); };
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

    bool sessionItem(int i, char* out, int cap) override { if (i || !path[0]) return false; scopy(out, path, cap); return true; }
    const char* fileName() const {
        if (!path[0]) return "";
        const char* s = path;
        for (const char* p = path; *p; ++p) if (*p == '/') s = p + 1;
        return s;
    }

    void print() {
        if (mode == 2) { printRich(this, *rich, fileName()); return; }
        u8* d = pdf->data() ? (u8*)allocBytes(pdf->size()) : nullptr;
        if (d) memcpy(d, pdf->data(), pdf->size());
        printPdf(this, d, pdf->size(), fileName());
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
        bPrint->visible = mode != 0;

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
        if (mode == 2) x = 198;
        place(bPrint, 38);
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
        if (mode && ctrl && e.key == 'p') { print(); return true; }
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
