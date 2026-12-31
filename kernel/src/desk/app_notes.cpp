// ЫвакОС - Заметки: доска цветных стикеров. Каждая заметка - обычный файл

#include "applist.hpp"
#include "fileutil.hpp"
#include "../drivers/keyboard.hpp"
#include "../ui/editor.hpp"
#include "../ui/dialogs.hpp"
#include "../lib/string.h"

namespace yvak::desk {
namespace {
void scopy(char* d, const char* s, int cap) { int i = 0; if (s) for (; s[i] && i < cap - 1; ++i) d[i] = s[i]; d[i] = 0; }

constexpr int MAX_NOTES = 200;
constexpr int NCOLORS = 6;
const u32 NOTE_COLORS[NCOLORS] = { 0xF7D154, 0xF4A9BE, 0x9ED9B8, 0x9CC3F2, 0xF5A45D, 0xFBF7EE };
const char* const COLOR_NAMES[NCOLORS] = { "Жёлтый", "Розовый", "Мятный", "Голубой", "Оранжевый", "Бумага" };

struct Note {
    fs::Node* file;
    int color;
    bool pinned;
};

Note g_notes[MAX_NOTES];
int g_n = 0;

fs::Node* notesDir() { return userDir("Заметки"); }

void saveMeta() {
    char* buf = (char*)allocBytes(MAX_NOTES * 80 + 16);
    if (!buf) return;
    int k = 0;
    for (int i = 0; i < g_n; ++i) {
        for (const char* c = g_notes[i].file->name; *c; ++c) buf[k++] = *c;
        buf[k++] = '\t'; buf[k++] = (char)('0' + g_notes[i].color);
        buf[k++] = '\t'; buf[k++] = g_notes[i].pinned ? '1' : '0';
        buf[k++] = '\n';
    }
    writeAll(appDataDir("заметки"), "мета.txt", buf, k);
    freeBytes(buf);
}

void metaFor(const char* meta, const char* name, int& color, bool& pinned) {
    if (!meta) return;
    int nl = (int)strlen(name);
    for (const char* p = meta; *p;) {
        const char* e = p; while (*e && *e != '\n') ++e;
        if (strncmp(p, name, (u64)nl) == 0 && p[nl] == '\t' && e - p >= nl + 4) {
            color = p[nl + 1] - '0';
            if (color < 0 || color >= NCOLORS) color = 0;
            pinned = p[nl + 3] == '1';
            return;
        }
        p = *e ? e + 1 : e;
    }
}

void scan() {
    g_n = 0;
    fs::Node* d = notesDir();
    if (!d) return;
    fs::Node* md = appDataDir("заметки");
    fs::Node* mf = md ? fs::find(md, "мета.txt") : nullptr;
    char* meta = mf ? readAll(mf, nullptr) : nullptr;
    int auto_ = 0;
    fs::list(d);
    for (fs::Node* c = d->firstChild; c && g_n < MAX_NOTES; c = c->nextSibling) {
        if (c->isDir || !hasExt(c->name, ".txt")) continue;
        Note& n = g_notes[g_n++];
        n.file = c; n.color = auto_++ % (NCOLORS - 1); n.pinned = false;
        metaFor(meta, c->name, n.color, n.pinned);
    }
    if (meta) freeBytes(meta);

    for (int i = 1; i < g_n; ++i) {
        Note x = g_notes[i]; int j = i - 1;
        auto before = [](const Note& a, const Note& b) { if (a.pinned != b.pinned) return a.pinned; return a.file->mtime > b.file->mtime; };
        while (j >= 0 && before(x, g_notes[j])) { g_notes[j + 1] = g_notes[j]; --j; }
        g_notes[j + 1] = x;
    }
}

void splitNote(fs::Node* f, const char*& title, int& tlen, const char*& body, int& blen) {
    const char* s = f->data ? f->data : "";
    int n = (int)f->size;
    int i = 0; while (i < n && s[i] != '\n') ++i;
    title = s; tlen = i;
    body = i < n ? s + i + 1 : s + n; blen = i < n ? n - i - 1 : 0;
}

u32 lowerCp(u32 c) {
    if (c >= 'A' && c <= 'Z') return c + 32;
    if (c >= 0x410 && c <= 0x42F) return c + 32;
    if (c == 0x401) return 0x451;
    return c;
}

bool containsCi(const char* hay, int n, const char* needle) {
    if (!needle[0]) return true;
    int nl = (int)strlen(needle);
    for (int i = 0; i < n; ) {
        int a = i, b = 0;
        while (b < nl && a < n) {
            u32 ca, cb;
            int la = utf8Decode(hay + a, n - a, ca), lb = utf8Decode(needle + b, nl - b, cb);
            if (la <= 0 || lb <= 0 || lowerCp(ca) != lowerCp(cb)) break;
            a += la; b += lb;
        }
        if (b >= nl) return true;
        u32 c; int l = utf8Decode(hay + i, n - i, c);
        i += l > 0 ? l : 1;
    }
    return false;
}

class Board : public Widget {
public:
    int rows[MAX_NOTES];
    int nrows = 0;
    int scroll = 0;
    int selected = -1;
    int hover = -1;
    int cols = 3;
    static constexpr int CARD_H = 200, GAP = 22;
    Fn<void(int)> onPick;
    Fn<void(int, int, int)> onContext;

    Board() { focusable = true; }

    int cardW() const { return (r.w - 24 - GAP * (cols - 1)) / cols; }
    Rect cardRect(int k) const {
        int cw = cardW();
        int c = k % cols, row = k / cols;
        return Rect(r.x + 12 + c * (cw + GAP), r.y + 12 + row * (CARD_H + GAP) - scroll, cw, CARD_H);
    }
    int contentH() const { return (nrows + cols - 1) / cols * (CARD_H + GAP) + 24; }
    void clampScroll() { int m = contentH() - r.h; if (m < 0) m = 0; scroll = iclamp(scroll, 0, m); }
    int hit(int x, int y) const {
        for (int k = 0; k < nrows; ++k) if (cardRect(k).contains(x, y)) return k;
        return -1;
    }

    void setRect(Rect nr) override {
        r = nr;
        cols = r.w >= 980 ? 4 : r.w >= 700 ? 3 : r.w >= 440 ? 2 : 1;
        clampScroll();
        invalidate();
    }

    void paint(Painter& p) override {
        const Theme& t = theme();
        const Fonts& F = fonts();
        p.clipRect(r);
        if (!nrows) {
            p.iconCentered("sticky-note", 40, Rect(r.x, r.y + r.h / 2 - 70, r.w, 48), t.textFaint);
            p.textIn(Rect(r.x, r.y + r.h / 2 - 10, r.w, 24), "Заметок пока нет", F.sub, t.textDim, AL_CENTER | AL_VCENTER);
            p.textIn(Rect(r.x, r.y + r.h / 2 + 18, r.w, 24), "Ctrl+N создаёт новую", F.small, t.textFaint, AL_CENTER | AL_VCENTER);
            return;
        }
        for (int k = 0; k < nrows; ++k) {
            Rect c = cardRect(k);
            if (!p.visible(c.inset(-8))) continue;
            Note& n = g_notes[rows[k]];
            bool sel = rows[k] == selected, hov = k == hover;
            int sh = sel ? 8 : hov ? 6 : 5;
            Rect cc = hov && !sel ? c.offset(-1, -1) : c;
            p.fillRound(cc.offset(sh, sh), RADIUS, t.hardShadow);
            p.fillRound(cc, RADIUS, rgb(NOTE_COLORS[n.color]));
            p.strokeRound(cc, RADIUS, sel ? 3.0f : 2.0f, rgb(0x161B26));
            const char* ti; int tl; const char* bo; int bl;
            splitNote(n.file, ti, tl, bo, bl);
            Color ink = rgb(0x161B26), dim = rgba(0x161B26, 170);
            int tx = cc.x + 18, tw = cc.w - 36;
            if (n.pinned) { p.icon("flag", 16, cc.right() - 32, cc.y + 16, ink); tw -= 22; }
            p.textIn(Rect(tx, cc.y + 14, tw, 24), tl ? ti : "Без названия", F.sub, ink, AL_LEFT | AL_VCENTER | AL_ELLIPSIS, tl ? tl : -1);
            p.fill(Rect(tx, cc.y + 46, 36, 3), ink);
            Painter::State st = p.save();
            p.clipRect(Rect(tx, cc.y + 58, tw, cc.h - 58 - 40));
            p.textWrap(Rect(tx, cc.y + 58, tw, cc.h - 98), bo, F.body, dim, 21, true, bl > 600 ? 600 : bl);
            p.restore(st);
            char dt[40]; dateText(n.file->mtime, dt, true);
            p.textIn(Rect(tx, cc.bottom() - 34, tw, 22), dt, F.caption, dim, AL_LEFT | AL_VCENTER);
        }

        int ch = contentH();
        if (ch > r.h) {
            int th = imax(40, r.h * r.h / ch);
            int ty = r.y + (r.h - th) * scroll / (ch - r.h);
            p.fillRound(Rect(r.right() - 6, ty, 4, th), 2, t.scroll);
        }
    }

    void onMouse(const MouseEvent& e) override {
        if (e.type == MOUSE_WHEEL) { scroll -= e.wheel * 60; clampScroll(); invalidate(); return; }
        int k = hit(e.x, e.y);
        if (e.type == MOUSE_MOVE || e.type == MOUSE_LEAVE) {
            if (e.type == MOUSE_LEAVE) k = -1;
            if (k != hover) { hover = k; invalidate(); }
            return;
        }
        if (e.type == MOUSE_DOWN) {
            focus();
            if (k < 0) return;
            if (e.button == BTN_LEFT && onPick) onPick(rows[k]);
            else if (e.button == BTN_RIGHT && onContext) { Point sp = form->toScreen(e.x, e.y); onContext(rows[k], sp.x, sp.y); }
        }
    }

    int cursor(int x, int y) override { return hit(x, y) >= 0 ? CUR_HAND : CUR_ARROW; }

    bool onKey(const KeyEvent& e) override {
        if (!e.down || !nrows) return false;
        int k = 0;
        for (int i = 0; i < nrows; ++i) if (rows[i] == selected) k = i;
        int nk = k;
        if (e.key == keyboard::K_LEFT) nk = k - 1;
        else if (e.key == keyboard::K_RIGHT) nk = k + 1;
        else if (e.key == keyboard::K_UP) nk = k - cols;
        else if (e.key == keyboard::K_DOWN) nk = k + cols;
        else return false;
        nk = iclamp(nk, 0, nrows - 1);
        if (onPick) onPick(rows[nk]);
        Rect c = cardRect(nk);
        if (c.y < r.y) scroll -= r.y - c.y + 12;
        if (c.bottom() > r.bottom()) scroll += c.bottom() - r.bottom() + 12;
        clampScroll();
        invalidate();
        return true;
    }
};

class Notes : public Form {
public:
    TextField* search;
    Button* bNew;
    Board* board;

    TextField* eTitle;
    TextEditor* eBody;
    Button* eColor[NCOLORS];
    Button *ePin, *eDel, *eOpen, *eClose;
    fs::Node* cur = nullptr;
    bool loading = false;
    static constexpr int PANEL_W = 440, TOP_H = 84;

    Notes() : Form("Заметки", 1180, 740) {
        minW = 720; minH = 460;
        Notes* self = this;
        search = add(new TextField("Поиск по заметкам"));
        scopy(search->icon, "search", 32);
        search->onChange = [self]() { self->refresh(); };
        bNew = add(new Button("Новая заметка", BTN_PRIMARY, "plus"));
        bNew->onClick = [self]() { self->create(); };
        board = add(new Board());
        board->onPick = [self](int i) { self->open(g_notes[i].file); };
        board->onContext = [self](int i, int x, int y) { self->context(i, x, y); };

        eTitle = add(new TextField("Заголовок"));
        eTitle->font = fonts().title;
        eTitle->onChange = [self]() { self->changed(); };
        eBody = add(new TextEditor());
        eBody->border = true;
        eBody->padding = 14;
        eBody->spell = true;
        scopy(eBody->placeholder, "Текст заметки…", 96);
        eBody->onChange = [self]() { self->changed(); };
        for (int i = 0; i < NCOLORS; ++i) {
            eColor[i] = add(new Button("", BTN_SECONDARY));
            eColor[i]->customBg = rgb(NOTE_COLORS[i]);
            eColor[i]->tag = i;
            int ci = i;
            eColor[i]->onClick = [self, ci]() { self->setColor(ci); };
        }
        ePin = add(new Button("Закрепить", BTN_SECONDARY, "flag"));
        ePin->onClick = [self]() { self->togglePin(); };
        eOpen = add(new Button("", BTN_ICON, "file-text"));
        eOpen->onClick = [self]() { if (self->cur) { char path[200]; fs::pathOf(self->cur, path, sizeof(path)); launch("notepad", path); } };
        eDel = add(new Button("", BTN_ICON, "trash-2"));
        eDel->onClick = [self]() { self->removeCur(); };
        eClose = add(new Button("", BTN_ICON, "x"));
        eClose->onClick = [self]() { self->close_(); };
        scan();
        refresh();
        if (g_n) open(g_notes[0].file);
        else showEditor(false);
        layout();
    }

    Note* curNote() {
        for (int i = 0; i < g_n; ++i) if (g_notes[i].file == cur) return &g_notes[i];
        return nullptr;
    }
    int curIndex() { for (int i = 0; i < g_n; ++i) if (g_notes[i].file == cur) return i; return -1; }

    bool editorShown() const { return cur != nullptr; }

    void showEditor(bool on) {
        eTitle->visible = eBody->visible = ePin->visible = eDel->visible = eOpen->visible = eClose->visible = on;
        for (int i = 0; i < NCOLORS; ++i) eColor[i]->visible = on;
    }

    void layout() override {
        int W = clientW(), H = clientH();
        bool ed = editorShown();
        int bw = ed ? W - PANEL_W : W;
        search->setRect(Rect(28, 22, imin(420, bw - 28 - 220), 42));
        bNew->setRect(Rect(bw - 28 - 190, 22, 190, 42));
        board->setRect(Rect(16, TOP_H, bw - 28, H - TOP_H - 8));
        if (!ed) return;
        int x = bw + 24, w = PANEL_W - 48;
        eClose->setRect(Rect(W - 24 - 34, 22, 34, 34));
        eDel->setRect(Rect(W - 24 - 34 - 42, 22, 34, 34));
        eOpen->setRect(Rect(W - 24 - 34 - 84, 22, 34, 34));
        eTitle->setRect(Rect(x, 76, w, 48));
        int sw = 30;
        for (int i = 0; i < NCOLORS; ++i) eColor[i]->setRect(Rect(x + i * (sw + 10), 140, sw, sw));
        ePin->setRect(Rect(x + w - 140, 138, 140, 34));
        eBody->setRect(Rect(x, 190, w, H - 190 - 24));
    }

    void paintContent(Painter& p) override {
        const Theme& t = theme();
        const Fonts& F = fonts();
        int W = clientW(), H = clientH();
        if (!editorShown()) return;
        int px = W - PANEL_W;
        p.fill(Rect(px, 0, PANEL_W, H), t.sidebar);
        p.fill(Rect(px, 0, t.borderPx, H), t.ink);
        p.text(px + 24, 28, "Заметка", F.sub, t.text);

        Note* n = curNote();
        if (n) {
            Rect cr = eColor[n->color]->r.inset(-4);
            p.strokeRound(cr, RADIUS_S + 2, 2, t.ink);
        }

        if (cur) {
            char dt[40]; dateText(cur->mtime, dt, true);
            char line[96]; int k = 0;
            for (const char* c = "Изменено: "; *c; ++c) line[k++] = *c;
            for (const char* c = dt; *c && k < 90; ++c) line[k++] = *c;
            line[k] = 0;
            p.textIn(Rect(px + 24, H - 22, PANEL_W - 48, 18), line, F.caption, t.textFaint, AL_LEFT | AL_VCENTER);
        }
    }

    void refresh() {
        const char* q = search->value();
        board->nrows = 0;
        for (int i = 0; i < g_n; ++i) {
            fs::Node* f = g_notes[i].file;
            if (q[0] && !containsCi(f->data ? f->data : "", (int)f->size, q) && !containsCi(f->name, (int)strlen(f->name), q)) continue;
            board->rows[board->nrows++] = i;
        }
        board->selected = curIndex();
        board->clampScroll();
        board->invalidate();
        invalidate();
    }

    void open(fs::Node* f) {
        cur = f;
        loading = true;
        const char* ti; int tl; const char* bo; int bl;
        splitNote(f, ti, tl, bo, bl);
        char tb[160]; int n = imin(tl, 159); memcpy(tb, ti, (u64)n); tb[n] = 0;
        eTitle->setText(tb);
        eBody->setText(bo, bl);
        eBody->clearUndo();
        loading = false;
        showEditor(true);
        syncPin();
        layout();
        board->selected = curIndex();
        invalidate();
    }

    void close_() {
        cur = nullptr;
        showEditor(false);
        board->selected = -1;
        layout();
        invalidate();
    }

    void syncPin() {
        Note* n = curNote();
        ePin->setText(n && n->pinned ? "Открепить" : "Закрепить");
        ePin->checked = n && n->pinned;
    }

    void fileNameFor(const char* title, char* out, int cap) {
        int k = 0;
        for (const char* c = title; *c && k < 50; ++c) {
            u8 b = (u8)*c;
            if (b == '/' || b == '\\' || b < ' ') continue;
            if ((b & 0xC0) == 0xC0) {
                int len = (b & 0xE0) == 0xC0 ? 2 : (b & 0xF0) == 0xE0 ? 3 : 4;
                if (k + len > 50) break;
            }
            out[k++] = *c;
        }
        while (k && out[k - 1] == ' ') --k;
        if (!k) { const char* d = "Без названия"; while (*d) out[k++] = *d++; }
        out[k] = 0;
        (void)cap;
    }

    void changed() {
        if (loading || !cur) return;
        const char* title = eTitle->value();
        int tl = (int)strlen(title), bl = eBody->length();
        char* buf = (char*)allocBytes((u64)(tl + bl + 2));
        if (!buf) return;
        memcpy(buf, title, (u64)tl); buf[tl] = '\n'; memcpy(buf + tl + 1, eBody->text(), (u64)bl);
        fs::write(cur, buf, (u64)(tl + 1 + bl), false);
        freeBytes(buf);

        char base[64]; fileNameFor(title, base, sizeof(base));
        char want[72]; int k = 0;
        for (const char* c = base; *c; ++c) want[k++] = *c;
        for (const char* c = ".txt"; *c; ++c) want[k++] = *c;
        want[k] = 0;
        if (strcmp(want, cur->name) != 0 && !fs::find(cur->parent, want)) {
            fs::rename(cur, want);
            saveMeta();
        }
        board->invalidate();
        invalidate(Rect(clientW() - PANEL_W, clientH() - 26, PANEL_W, 26));
    }

    void create() {
        fs::Node* d = notesDir();
        if (!d) return;
        char name[72];
        fs::uniqueName(d, "Новая заметка", ".txt", name, sizeof(name));
        fs::Node* f = fs::createFile(d, name);
        if (!f) return;
        char title[64]; int k = 0;
        for (const char* c = name; *c && k < 60; ++c) title[k++] = *c;
        if (k > 4) k -= 4;
        title[k] = 0;
        fs::write(f, title, (u64)k, false);
        f->data[k] = 0;
        int color = g_n % (NCOLORS - 1);
        scan();
        for (int i = 0; i < g_n; ++i) if (g_notes[i].file == f) g_notes[i].color = color;
        saveMeta();
        search->setText("");
        refresh();
        open(f);
        setFocus(eTitle);
        eTitle->selectAll();
    }

    void setColor(int c) {
        Note* n = curNote();
        if (!n) return;
        n->color = c;
        saveMeta();
        board->invalidate();
        invalidate();
    }

    void togglePin() {
        Note* n = curNote();
        if (!n) return;
        n->pinned = !n->pinned;
        saveMeta();
        fs::Node* keep = cur;
        scan();
        cur = keep;
        refresh();
        syncPin();
    }

    void removeCur() {
        if (!cur) return;
        Notes* self = this;
        messageBox(this, "Удалить заметку?", "Она уйдёт в корзину.", "Удалить|Отмена", DLG_QUESTION,
            [self](int b) {
                if (b != 0 || !self->cur) return;
                moveToTrash(self->cur);
                self->cur = nullptr;
                scan(); saveMeta();
                self->refresh();
                if (g_n) self->open(g_notes[self->board->nrows ? self->board->rows[0] : 0].file);
                else self->close_();
            });
    }

    void context(int i, int x, int y) {
        static const MenuItem mi[] = {
            { "Открыть", "square-pen", nullptr, 1, false, false },
            { "Открыть в Редакторе", "file-text", nullptr, 2, false, false },
            { "Закрепить / открепить", "flag", nullptr, 3, false, false },
            { nullptr, nullptr, nullptr, 0, false, false },
            { "Удалить", "trash-2", "Del", 4, false, false },
        };
        Notes* self = this;
        fs::Node* f = g_notes[i].file;
        showMenu(this, x, y, mi, 5, [self, f](int id) {
            self->open(f);
            if (id == 2) self->eOpen->onClick();
            else if (id == 3) self->togglePin();
            else if (id == 4) self->removeCur();
        });
    }

    bool onKeyContent(const KeyEvent& e) override {
        if (!e.down) return false;
        bool ctrl = e.mods & keyboard::M_CTRL;
        if (ctrl && e.key == 'n') { create(); return true; }
        if (ctrl && e.key == 'f') { setFocus(search); search->selectAll(); return true; }
        if (e.key == keyboard::K_DELETE && focusWidget() == board) { removeCur(); return true; }
        if (e.key == keyboard::K_ESC && cur) { close_(); return true; }
        return false;
    }

    void onFocus(bool f) override {
        Form::onFocus(f);

        if (f) { fs::Node* keep = cur; scan(); bool still = false; for (int i = 0; i < g_n; ++i) if (g_notes[i].file == keep) still = true; cur = still ? keep : nullptr; if (!cur) showEditor(false); refresh(); layout(); }
    }
};
}

Window* launchNotes(const char*) {
    Notes* n = new Notes();
    n->centerOn(nullptr);
    wm::add(n, true);
    return n;
}
}
