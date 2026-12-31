// ЫвакОС - Текст: документы с оформлением.
#include "ownfonts.hpp"
#include "printing.hpp"
#include "../ui/locale.hpp"
#include "applist.hpp"
#include "docload.hpp"
#include "fileutil.hpp"
#include "pdfexport.hpp"
#include "../doc/office.hpp"
#include "../mem/heap.hpp"
#include "../drivers/keyboard.hpp"
#include "../ui/richtext.hpp"
#include "../ui/dialogs.hpp"
#include "../lib/string.h"

namespace yvak::desk {
namespace {
void scopy(char* d, const char* s, int cap) { int i = 0; if (s) for (; s[i] && i < cap - 1; ++i) d[i] = s[i]; d[i] = 0; }

const int SIZES[] = { 10, 12, 14, 16, 18, 22, 28, 36 };
constexpr int NSIZES = (int)(sizeof(SIZES) / sizeof(SIZES[0]));

class TextApp : public Form {
public:
    RichEdit* ed;
    char path[256];
    char suggest[160] = "";       // имя для сохранения, если открыт чужой формат
    Button *bNew, *bOpen, *bSave, *bPdf, *bPrint;
    Button *bBold, *bUnder, *bStrike;
    Button *bMinus, *bPlus;
    Button *bLeft, *bCenter, *bRight;
    Button *bH1, *bH2, *bBody;
    Button *bBullet, *bNum;
    Button *bColor, *bFont;
    Label* sizeLbl;
    Label* stats;
    bool closing = false;
    Fn<void()> after;

    TextApp(const char* file) : Form("Текст", 1040, 720) {
        minW = 680; minH = 420;
        path[0] = 0;
        TextApp* self = this;
        auto tool = [&](const char* icon) { return add(new Button("", BTN_ICON, icon)); };

        bNew = tool("file-plus");     bNew->onClick = [self]() { self->askSave([self]() { self->newDoc(); }); };
        bOpen = tool("folder-open");  bOpen->onClick = [self]() { self->openDlg(); };
        bSave = tool("save");         bSave->onClick = [self]() { self->save(false, nullptr); };
        bPdf = tool("file-text");     bPdf->onClick = [self]() { self->toPdf(); };

        bPrint = tool("printer");     bPrint->onClick = [self]() { printRich(self, *self->ed, self->fileName()); };

        bBold = tool("bold");         bBold->onClick = [self]() { self->ed->toggleFlag(RT_BOLD); self->setFocus(self->ed); self->refresh(); };
        bUnder = tool("underline");   bUnder->onClick = [self]() { self->ed->toggleFlag(RT_UNDER); self->setFocus(self->ed); self->refresh(); };
        bStrike = tool("strikethrough"); bStrike->onClick = [self]() { self->ed->toggleFlag(RT_STRIKE); self->setFocus(self->ed); self->refresh(); };

        bMinus = tool("minus");       bMinus->onClick = [self]() { self->stepSize(-1); };
        bPlus = tool("plus");         bPlus->onClick = [self]() { self->stepSize(1); };
        sizeLbl = add(new Label("16", fonts().bodySemi));

        bLeft = tool("align-left");     bLeft->onClick = [self]() { self->ed->setAlign(AL_P_LEFT); self->setFocus(self->ed); self->refresh(); };
        bCenter = tool("align-center"); bCenter->onClick = [self]() { self->ed->setAlign(AL_P_CENTER); self->setFocus(self->ed); self->refresh(); };
        bRight = tool("align-right");   bRight->onClick = [self]() { self->ed->setAlign(AL_P_RIGHT); self->setFocus(self->ed); self->refresh(); };

        bH1 = add(new Button("Заголовок", BTN_GHOST));
        bH1->onClick = [self]() { self->ed->setHeading(self->headLevel() == 1 ? 0 : 1); self->setFocus(self->ed); self->refresh(); };
        bH2 = add(new Button("Подзаголовок", BTN_GHOST));
        bH2->onClick = [self]() { self->ed->setHeading(self->headLevel() == 2 ? 0 : 2); self->setFocus(self->ed); self->refresh(); };
        bBody = add(new Button("Обычный", BTN_GHOST));
        bBody->onClick = [self]() { self->ed->setHeading(0); self->setFocus(self->ed); self->refresh(); };

        bBullet = tool("list");        bBullet->onClick = [self]() { self->ed->toggleList(false); self->setFocus(self->ed); self->refresh(); };
        bNum = tool("list-ordered");   bNum->onClick = [self]() { self->ed->toggleList(true); self->setFocus(self->ed); self->refresh(); };

        bColor = tool("palette");      bColor->onClick = [self]() { self->colorMenu(); };

        bFont = add(new Button("Обычный шрифт", BTN_GHOST, "type"));
        bFont->onClick = [self]() { self->fontMenu(); };

        stats = add(new Label("", fonts().small));
        stats->role = 1;

        ed = add(new RichEdit());
        scopy(ed->placeholder, "Начните печатать…", 96);
        ed->onChange = [self]() { self->updateTitle(); self->refresh(); };
        ed->onCaretMove = [self]() { self->refresh(); };

        layout();
        if (file && file[0]) load(file);
        else newDoc();
        setFocus(ed);
    }

    int headLevel() const { return (ed->attrAtCaret().para & PA_HEAD) >> PA_HEAD_S; }

    void stepSize(int d) {
        int cur = ed->attrAtCaret().size;
        int best = 0;
        for (int i = 0; i < NSIZES; ++i) if (SIZES[i] <= cur) best = i;
        int ni = best + d;
        if (ni < 0) ni = 0;
        if (ni >= NSIZES) ni = NSIZES - 1;
        ed->setSize(SIZES[ni]);
        setFocus(ed);
        refresh();
    }

    void colorMenu() {
        TextApp* self = this;
        static const MenuItem items[] = {
            { "Обычный", "circle", "", 0, false, false },
            { "Красный", "circle", "", 1, false, false },
            { "Жёлтый", "circle", "", 2, false, false },
            { "Зелёный", "circle", "", 3, false, false },
            { "Синий", "circle", "", 4, false, false },
            { "Фиолетовый", "circle", "", 5, false, false },
            { "Розовый", "circle", "", 6, false, false },
            { "Серый", "circle", "", 7, false, false },
        };
        showMenu(this, bColor->r.x, bColor->r.bottom() + 4, items, 8, [self](int id) {
            self->ed->setColor(id);
            self->setFocus(self->ed);
            self->refresh();
        }, 180);
    }

    void fontMenu() {
        TextApp* self = this;
        static MenuItem mi[MAX_FONT_MENU];
        int cur = rtFont(ed->attrAtCaret());
        int k = fontMenuItems(mi, RT_FONTS + 1, 0, cur ? VEC_FAMILY + cur - 1 : 0, false), m = 0;
        for (int i = 0; i < k; ++i) if (mi[i].id <= RT_FONTS) mi[m++] = mi[i];
        Point sp = toScreen(bFont->r.x, bFont->r.bottom() + 4);
        showMenu(this, sp.x, sp.y, mi, m, [self](int id) { self->ed->setFont(id); self->setFocus(self->ed); self->refresh(); }, 220);
    }

    void refresh() {
        Attr a = ed->attrAtCaret();
        const char* fname = rtFont(a) ? vecFamilyName(VEC_FAMILY + rtFont(a) - 1) : "";
        scopy(bFont->text, fname[0] ? fname : "Обычный шрифт", sizeof(bFont->text));
        bBold->checked = (a.flags & RT_BOLD) != 0;
        bUnder->checked = (a.flags & RT_UNDER) != 0;
        bStrike->checked = (a.flags & RT_STRIKE) != 0;
        u8 al = a.para & PA_ALIGN;
        bLeft->checked = al == AL_P_LEFT;
        bCenter->checked = al == AL_P_CENTER;
        bRight->checked = al == AL_P_RIGHT;
        int h = (a.para & PA_HEAD) >> PA_HEAD_S;
        bH1->checked = h == 1;
        bH2->checked = h == 2;
        bBody->checked = h == 0;
        bBullet->checked = (a.para & PA_BULLET) != 0;
        bNum->checked = (a.para & PA_NUM) != 0;

        char sb[8]; int k = 0, v = h ? (h == 1 ? 30 : 24) : a.size;
        if (v >= 10) sb[k++] = (char)('0' + v / 10);
        sb[k++] = (char)('0' + v % 10);
        sb[k] = 0;
        sizeLbl->setText(sb);

        char st[64]; int n = 0;
        auto put = [&](const char* s) { s = ui::locale::part(s); for (; *s && n < 60; ++s) st[n++] = *s; };
        auto num = [&](int x) { char t[12]; int q = 0; do { t[q++] = (char)('0' + x % 10); x /= 10; } while (x); while (q && n < 60) st[n++] = t[--q]; };
        put("Слов: "); num(ed->wordCount());
        put("   знаков: "); num(ed->length());
        st[n] = 0;
        stats->setText(st);
        invalidate();
    }

    void layout() override {
        int w = clientW(), h = clientH();
        int x = 12;
        auto place = [&](Button* b, int bw) { b->r = Rect(x, 10, bw, 38); x += bw + 4; };
        place(bNew, 38); place(bOpen, 38); place(bSave, 38); place(bPdf, 38); place(bPrint, 38);
        x += 12;
        place(bBold, 38); place(bUnder, 38); place(bStrike, 38);
        x += 12;
        place(bMinus, 38);
        sizeLbl->r = Rect(x, 10, 34, 38);
        x += 34;
        place(bPlus, 38);
        x += 12;
        place(bLeft, 38); place(bCenter, 38); place(bRight, 38);
        x += 12;
        place(bBullet, 38); place(bNum, 38);
        x += 12;
        place(bColor, 38);

        int y2 = 56;
        int x2 = 12;
        auto place2 = [&](Button* b, int bw) { b->r = Rect(x2, y2, bw, 34); x2 += bw + 6; };
        place2(bH1, 110); place2(bH2, 136); place2(bBody, 104); place2(bFont, 190);

        stats->r = Rect(w - 220, y2, 208, 34);

        int top = 96;
        ed->setRect(Rect(0, top, w, h - top));
        invalidate();
    }

    void paintContent(Painter& p) override {
        const Theme& t = theme();
        p.fill(Rect(0, 0, clientW(), 94), t.sidebar);
        p.hline(0, 94, clientW(), t.divider);
    }

    const char* fileName() const {
        if (!path[0]) return suggest[0] ? suggest : "Без названия";
        const char* s = path;
        for (const char* p = path; *p; ++p) if (*p == '/') s = p + 1;
        return s;
    }

    void updateTitle() {
        char t[96]; int k = 0;
        if (ed->modified) t[k++] = '*';
        for (const char* s = fileName(); *s && k < 70; ++s) t[k++] = *s;
        const char* suf = " - Текст";
        for (; *suf && k < 95; ++suf) t[k++] = *suf;
        t[k] = 0;
        setTitle(t);
    }

    void newDoc() {
        path[0] = 0;
        suggest[0] = 0;
        ed->pageW = 760;
        ed->setPlain("", 0);
        updateTitle();
        refresh();
    }

    int onDragOver(int, int, const DragData& d) override {
        if (d.count != 1) return DROP_NONE;
        fs::Node* f = fs::lookup(d.paths[0], nullptr);
        return f && !f->isDir ? DROP_OPEN : DROP_NONE;
    }
    void onDrop(int, int, const DragData& d, int) override { load(d.paths[0]); requestFocus(); }

    bool sessionItem(int i, char* out, int cap) override { if (i || !path[0]) return false; scopy(out, path, cap); return true; }
    void load(const char* p) {
        fs::Node* f = fs::resolve(p, nullptr);
        if (!f || f->isDir) { messageBox(this, "Не открылось", "Файл не найден.", "ОК", DLG_ERROR, nullptr); newDoc(); return; }
        if (!f->data && f->ext) fs::load(f);
        // Markdown здесь правят как текст, остальное чужое приходит уже оформленным.
        DocInfo info;
        if (hasExt(f->name, ".md")) ed->setPlain(f->data ? f->data : "", (int)f->size);
        else if (const char* err = loadDocument(*ed, f, info)) { messageBox(this, "Не открылось", err, "ОК", DLG_ERROR, nullptr); newDoc(); return; }
        fs::pathOf(f, path, sizeof(path));
        // Картинки и сложная вёрстка при чтении теряются, поэтому оригинал не трогаю:
        // сохранение предложит новое имя.
        suggest[0] = 0;
        if (info.foreign) {
            scopy(suggest, f->name, sizeof(suggest) - 6);
            for (int k = (int)strlen(suggest) - 1; k > 0; --k) if (suggest[k] == '.') { suggest[k] = 0; break; }
            scopy(suggest + strlen(suggest), " (правка).docx", (int)(sizeof(suggest) - strlen(suggest)));
            path[0] = 0;
        }
        updateTitle();
        refresh();
        addRecent(path);
    }

    void openDlg() {
        TextApp* self = this;
        askSave([self]() {
            fileDialog(self, FD_OPEN, "Открыть", self->path[0] ? self->path : nullptr, nullptr, [self](const char* p) { self->load(p); });
        });
    }

    void save(bool as, Fn<void()> then) {
        if (!path[0] || as) {
            TextApp* self = this;
            char def[160]; scopy(def, path[0] || suggest[0] ? fileName() : "Документ.ykd", 160);
            after = then;
            fileDialog(this, FD_SAVE, "Сохранить как", path[0] ? path : nullptr, def, [self](const char* p) {
                scopy(self->path, p, sizeof(self->path));
                self->save(false, self->after);
            });
            return;
        }
        bool plain = hasExt(path, ".txt") || hasExt(path, ".md");
        int n = 0;
        u8* d = nullptr;
        if (!plain) d = ed->save(n);
        const char* bytes = plain ? ed->text() : reinterpret_cast<const char*>(d);
        u64 blen = plain ? (u64)ed->length() : (u64)n;
        u8* word = nullptr;
        if (hasExt(path, ".docx") && d) {
            word = doc::toDocx(d, (u64)n, blen);
            bytes = reinterpret_cast<const char*>(word);
        }

        fs::Node* f = fs::resolve(path, nullptr);
        if (!f) f = fs::writePath(path, "", 0);
        bool ok = f && !f->isDir && bytes && fs::write(f, bytes, blen, false);
        freeBytes(d);
        if (word) heap::kfree(word);
        if (!ok) {
            messageBox(this, "Не сохранилось", "Не записался: нет памяти или неверный путь.", "ОК", DLG_ERROR, nullptr);
            return;
        }
        ed->modified = false;
        updateTitle();
        invalidate();
        addRecent(path);
        if (then) then();
    }

    void toPdf() { savePdfDialog(this, *ed, path, fileName()); }

    void askSave(Fn<void()> then) {
        if (!ed->modified) { if (then) then(); return; }
        TextApp* self = this;
        char msg[160]; scopy(msg, "Сохранить изменения в \"", 160); int l = (int)strlen(msg); scopy(msg + l, fileName(), 160 - l); l = (int)strlen(msg); scopy(msg + l, "\"?", 160 - l);
        after = then;
        messageBox(this, "Текст", msg, "Сохранить|Не сохранять|Отмена", DLG_QUESTION, [self](int r) {
            if (r == 0) self->save(false, self->after);
            else if (r == 1) { self->ed->modified = false; if (self->after) self->after(); }
        });
    }

    bool onCloseRequest() override {
        if (!ed->modified || closing) return true;
        TextApp* self = this;
        askSave([self]() { self->closing = true; self->close(); });
        return false;
    }

    bool onKeyContent(const KeyEvent& e) override {
        if (!e.down) return false;
        using namespace keyboard;
        bool ctrl = e.mods & M_CTRL, shift = e.mods & M_SHIFT;
        TextApp* self = this;
        if (ctrl && e.key == 's') { save(shift, nullptr); return true; }
        if (ctrl && e.key == 'o') { openDlg(); return true; }
        if (ctrl && e.key == 'e') { toPdf(); return true; }
        if (ctrl && e.key == 'p') { printRich(this, *ed, fileName()); return true; }
        if (ctrl && e.key == 'n') { askSave([self]() { self->newDoc(); }); return true; }
        return false;
    }
};
}

Window* launchText(const char* arg) {
    TextApp* t = new TextApp(arg);
    t->centerOn(nullptr);
    wm::add(t, true);
    return t;
}
}
