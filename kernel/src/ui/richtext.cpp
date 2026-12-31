// ЫвакОС - реализация редактора с оформлением (см. richtext.hpp).

#include "richtext.hpp"
#include "vecface.hpp"
#include "../drivers/keyboard.hpp"
#include "../lib/string.h"

namespace yvak::ui {
using namespace keyboard;

namespace {
constexpr int MAX_UNDO = 300;
constexpr int PARA_GAP = 10;
constexpr int HEAD_GAP = 16;

bool wordCh(u8 c) { return c >= 0x80 || (c >= '0' && c <= '9') || (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '_'; }

char* dupText(const char* s, int n) {
    if (n <= 0) return nullptr;
    char* d = (char*)allocBytes((u64)n);
    if (d) memcpy(d, s, (u64)n);
    return d;
}

Attr* dupAttr(const Attr* s, int n) {
    if (n <= 0) return nullptr;
    Attr* d = (Attr*)allocBytes((u64)n * sizeof(Attr));
    if (d) memcpy(d, s, (u64)n * sizeof(Attr));
    return d;
}

bool sameRun(const Attr& a, const Attr& b) {
    return a.flags == b.flags && a.size == b.size && a.color == b.color && (a.para & PA_HEAD) == (b.para & PA_HEAD);
}

const int HEAD_PT[4] = { 0, 30, 24, 19 };
}

Color rtColor(int idx) {
    const Theme& t = theme();
    switch (idx) {
        case 1: return rgb(0xE8503A);
        case 2: return rgb(0xF2B229);
        case 3: return rgb(0x3DBE7E);
        case 4: return rgb(0x4F86F0);
        case 5: return rgb(0xA07CF0);
        case 6: return rgb(0xF57FB0);
        case 7: return t.textDim;
        default: return t.text;
    }
}

RichEdit::RichEdit() {
    focusable = true;
    placeholder[0] = 0;
    reserve(256);
    pending_ = Attr{};
}

RichEdit::~RichEdit() {
    freeBytes(buf_);
    freeBytes(attr_);
    freeBytes(ln_);
    for (int i = 0; i < nUndo_; ++i) freeOp(undo_[i]);
    freeBytes(undo_);
}

void RichEdit::freeOp(Op& op) {
    freeBytes(op.delText); freeBytes(op.delAttr);
    freeBytes(op.insText); freeBytes(op.insAttr);
    op = Op{};
}

bool RichEdit::reserve(int n) {
    if (n <= cap_) return true;
    int nc = cap_ ? cap_ * 2 : 256;
    while (nc < n) nc *= 2;
    char* nb = (char*)allocBytes((u64)nc);
    Attr* na = (Attr*)allocBytes((u64)nc * sizeof(Attr));
    if (!nb || !na) { freeBytes(nb); freeBytes(na); return false; }
    if (len_) { memcpy(nb, buf_, (u64)len_); memcpy(na, attr_, (u64)len_ * sizeof(Attr)); }
    freeBytes(buf_); freeBytes(attr_);
    buf_ = nb; attr_ = na; cap_ = nc;
    return true;
}

void RichEdit::changed() {
    modified = true;
    invalidateLayout();
    invalidate();
    if (onChange) onChange();
}

int RichEdit::effSize(const Attr& a) const {
    int h = (a.para & PA_HEAD) >> PA_HEAD_S;
    if (h >= 1 && h <= 3) return HEAD_PT[h];
    return a.size ? a.size : 16;
}

const Face* RichEdit::faceAt(const Attr& a) const {
    int h = (a.para & PA_HEAD) >> PA_HEAD_S;
    int w = (a.flags & RT_BOLD) || h ? BOLD : REGULAR;
    if (int f = rtFont(a)) return font(effSize(a), w, VEC_FAMILY + f - 1);
    return font(effSize(a), w, (a.flags & RT_MONO) ? MONO : SANS);
}

int RichEdit::runEnd(int i, int stop) const {
    int e = i + 1;
    while (e < stop && sameRun(attr_[e], attr_[i])) ++e;
    return e;
}

int RichEdit::measure(int from, int to) const {
    int w = 0;
    for (int i = from; i < to;) {
        int e = runEnd(i, to);
        w += textWidth(faceAt(attr_[i]), buf_ + i, e - i);
        i = e;
    }
    return w;
}

void RichEdit::paraRange(int off, int& a, int& b) const {
    if (off < 0) off = 0;
    if (off > len_) off = len_;
    a = off;
    while (a > 0 && buf_[a - 1] != '\n') --a;
    b = off;
    while (b < len_ && buf_[b] != '\n') ++b;
}

int RichEdit::paraOf(int off) const {
    int n = 0;
    for (int i = 0; i < off && i < len_; ++i) if (buf_[i] == '\n') ++n;
    return n;
}

// Строка таблицы, нарисованной линиями: между такими строками зазора быть не должно.
bool RichEdit::boxed(int start) const {
    return start + 2 < len_ && (attr_[start].flags & RT_MONO) && (u8)buf_[start] == 0xE2 && ((u8)buf_[start + 1] == 0x94 || (u8)buf_[start + 1] == 0x95);
}

void RichEdit::pushLine(int start, int end, u8 para) {
    if (nln_ >= capln_) {
        int nc = capln_ ? capln_ * 2 : 64;
        Line* nl = (Line*)allocBytes((u64)nc * sizeof(Line));
        if (!nl) return;
        if (nln_) memcpy(nl, ln_, (u64)nln_ * sizeof(Line));
        freeBytes(ln_);
        ln_ = nl; capln_ = nc;
    }
    Line L{};
    L.start = start;
    L.len = end - start;
    L.para = para;
    int h = 0, asc = 0;
    if (L.len > 0) {
        for (int i = start; i < end;) {
            int e = runEnd(i, end);
            const Face* f = faceAt(attr_[i]);
            int lh = lineHeight(f), as = ascent(f);
            if (lh > h) h = lh;
            if (as > asc) asc = as;
            i = e;
        }
    } else {
        Attr a = start < len_ ? attr_[start] : (start > 0 ? attr_[start - 1] : pending_);
        if (hasPending_ && start == caret_) a = pending_;
        a.para = para;
        const Face* f = faceAt(a);
        h = lineHeight(f); asc = ascent(f);
    }
    L.h = boxed(start) ? h : h + 2;
    L.asc = asc;
    L.w = measure(start, end);
    L.top = nln_ ? ln_[nln_ - 1].top + ln_[nln_ - 1].h : 0;
    ln_[nln_++] = L;
}

void RichEdit::layout() {
    int avail = textW();
    if (layoutValid_ && layoutW_ == avail) return;
    layoutValid_ = true;
    layoutW_ = avail;
    nln_ = 0;

    int ps = 0;
    while (true) {
        int pe = ps;
        while (pe < len_ && buf_[pe] != '\n') ++pe;
        u8 para = ps < len_ && buf_[ps] != '\n' ? attr_[ps].para
                : (ps > 0 && ps - 1 < len_ ? attr_[ps - 1].para : pending_.para);
        if (hasPending_ && ps == caret_ && (ps >= len_ || buf_[ps] == '\n')) para = pending_.para;
        int width = avail - indentOf(para);
        int firstOfPara = nln_;

        if (ps == pe) {
            pushLine(ps, pe, para);
        } else {
            int lineStart = ps, lineW = 0;
            int i = ps;
            while (i < pe) {
                int we = i;
                while (we < pe && buf_[we] != ' ') ++we;
                int wordEnd = we;
                while (we < pe && buf_[we] == ' ') ++we;
                int wNoSp = measure(i, wordEnd);
                int wAll = measure(i, we);

                if (lineW && lineW + wNoSp > width) {
                    pushLine(lineStart, i, para);
                    lineStart = i;
                    lineW = 0;
                }
                // Слово длиннее строки: режем по символам, иначе оно уедет за лист.
                if (!lineW && wNoSp > width) {
                    int j = i;
                    while (j < wordEnd) {
                        int k = j, cw = 0;
                        while (k < wordEnd) {
                            int nx = utf8Next(buf_, len_, k);
                            int add = measure(k, nx);
                            if (cw && cw + add > width) break;
                            cw += add;
                            k = nx;
                        }
                        if (k == j) k = utf8Next(buf_, len_, j);
                        if (k < wordEnd) { pushLine(j, k, para); j = k; }
                        else { lineStart = j; lineW = cw; break; }
                    }
                    lineW += measure(wordEnd, we);
                    i = we;
                    continue;
                }
                lineW += wAll;
                i = we;
            }
            pushLine(lineStart, pe, para);
        }
        // Между абзацами оставляем воздух, перед заголовком побольше.
        if (nln_) {
            bool head = (para & PA_HEAD) != 0;
            if (!(boxed(ps) && boxed(pe + 1))) ln_[nln_ - 1].h += PARA_GAP;
            if (head && firstOfPara > 0) ln_[firstOfPara].top += HEAD_GAP;
            for (int i = firstOfPara + 1; i < nln_; ++i) ln_[i].top = ln_[i - 1].top + ln_[i - 1].h;
            if (head && firstOfPara > 0) ln_[nln_ - 1].h += HEAD_GAP / 2;
        }
        if (pe >= len_) break;
        ps = pe + 1;
    }

    int total = nln_ ? ln_[nln_ - 1].top + ln_[nln_ - 1].h : 0;
    sb_.content = total + margin * 2;
    sb_.view = r.h;
    sb_.track = Rect(r.right() - 12, r.y, 12, r.h);
    sb_.clamp();
}

int RichEdit::sheetX() const {
    int x = r.x + (r.w - sheetW()) / 2;
    if (x < r.x) x = r.x;
    return x;
}

int RichEdit::lineOf(int off) const {
    for (int i = 0; i < nln_; ++i) {
        int end = ln_[i].start + ln_[i].len;
        if (off < end || (off == end && (i == nln_ - 1 || ln_[i + 1].start > off))) return i;
    }
    return nln_ ? nln_ - 1 : 0;
}

int RichEdit::xOf(int off) const {
    int li = lineOf(off);
    if (li >= nln_) return 0;
    const Line& L = ln_[li];
    int w = measure(L.start, off < L.start ? L.start : off);
    int base = indentOf(L.para);
    u8 al = L.para & PA_ALIGN;
    if (al == AL_P_CENTER) base += (textW() - indentOf(L.para) - L.w) / 2;
    else if (al == AL_P_RIGHT) base += textW() - indentOf(L.para) - L.w;
    return base + w;
}

int RichEdit::offAt(int lineIdx, int x) const {
    if (lineIdx < 0 || lineIdx >= nln_) return 0;
    const Line& L = ln_[lineIdx];
    int base = indentOf(L.para);
    u8 al = L.para & PA_ALIGN;
    if (al == AL_P_CENTER) base += (textW() - indentOf(L.para) - L.w) / 2;
    else if (al == AL_P_RIGHT) base += textW() - indentOf(L.para) - L.w;
    int cx = base;
    int end = L.start + L.len;
    for (int i = L.start; i < end;) {
        int e = runEnd(i, end);
        const Face* f = faceAt(attr_[i]);
        int w = textWidth(f, buf_ + i, e - i);
        if (x < cx + w) return i + hitTest(f, buf_ + i, e - i, x - cx);
        cx += w;
        i = e;
    }
    return end;
}

void RichEdit::setRect(Rect nr) {
    r = nr;
    invalidateLayout();
    invalidate();
}

void RichEdit::setPlain(const char* s, int len) {
    if (len < 0) { len = 0; while (s && s[len]) ++len; }
    if (!reserve(len + 1)) return;
    for (int i = 0; i < len; ++i) { buf_[i] = s[i]; attr_[i] = Attr{}; }
    len_ = len;
    caret_ = anchor_ = 0;
    clearUndo();
    modified = false;
    invalidateLayout();
    invalidate();
    if (onChange) onChange();
}

void RichEdit::pushUndo(Op op) {
    if (!undo_) {
        undo_ = (Op*)allocBytes((u64)MAX_UNDO * sizeof(Op));
        if (!undo_) return;
        memset(undo_, 0, (u64)MAX_UNDO * sizeof(Op));
    }
    for (int i = posUndo_; i < nUndo_; ++i) freeOp(undo_[i]);
    nUndo_ = posUndo_;
    if (nUndo_ >= MAX_UNDO) {
        freeOp(undo_[0]);
        for (int i = 1; i < nUndo_; ++i) undo_[i - 1] = undo_[i];
        --nUndo_;
    }
    undo_[nUndo_++] = op;
    posUndo_ = nUndo_;
}

void RichEdit::clearUndo() {
    for (int i = 0; i < nUndo_; ++i) freeOp(undo_[i]);
    nUndo_ = posUndo_ = 0;
}

void RichEdit::rawReplace(int pos, int delLen, const char* s, const Attr* at, int n, bool record) {
    if (readOnly) return;
    if (pos < 0) pos = 0;
    if (pos > len_) pos = len_;
    if (delLen < 0) delLen = 0;
    if (pos + delLen > len_) delLen = len_ - pos;
    if (!reserve(len_ - delLen + n + 1)) return;

    Op op{};
    if (record) {
        op.pos = pos; op.delLen = delLen; op.insLen = n;
        op.caretBefore = caret_;
        op.delText = dupText(buf_ + pos, delLen);
        op.delAttr = dupAttr(attr_ + pos, delLen);
        op.insText = dupText(s, n);
        op.insAttr = dupAttr(at, n);
    }

    int tail = len_ - pos - delLen;
    memmove(buf_ + pos + n, buf_ + pos + delLen, (u64)tail);
    memmove(attr_ + pos + n, attr_ + pos + delLen, (u64)tail * sizeof(Attr));
    if (n) {
        memcpy(buf_ + pos, s, (u64)n);
        memcpy(attr_ + pos, at, (u64)n * sizeof(Attr));
    }
    len_ = len_ - delLen + n;
    caret_ = anchor_ = pos + n;
    if (record) { op.caretAfter = caret_; pushUndo(op); }
    changed();
}

bool RichEdit::undo() {
    if (posUndo_ <= 0) return false;
    Op& op = undo_[--posUndo_];
    rawReplace(op.pos, op.insLen, op.delText, op.delAttr, op.delLen, false);
    caret_ = anchor_ = op.caretBefore;
    scrollToCaret();
    return true;
}

bool RichEdit::redo() {
    if (posUndo_ >= nUndo_) return false;
    Op& op = undo_[posUndo_++];
    rawReplace(op.pos, op.delLen, op.insText, op.insAttr, op.insLen, false);
    caret_ = anchor_ = op.caretAfter;
    scrollToCaret();
    return true;
}

void RichEdit::insertText(const char* s, int n) {
    if (readOnly || n <= 0) return;
    int a = caret_ < anchor_ ? caret_ : anchor_;
    int b = caret_ < anchor_ ? anchor_ : caret_;
    Attr base = hasPending_ ? pending_ : attrAtCaret();
    Attr* tmp = (Attr*)allocBytes((u64)n * sizeof(Attr));
    if (!tmp) return;
    for (int i = 0; i < n; ++i) {
        tmp[i] = base;
        // Свойства абзаца тянем от того абзаца, куда пишем.
        tmp[i].para = base.para;
    }
    rawReplace(a, b - a, s, tmp, n, true);
    freeBytes(tmp);
    hasPending_ = false;
    scrollToCaret();
}

void RichEdit::deleteSelection() {
    if (!hasSelection()) return;
    int a = caret_ < anchor_ ? caret_ : anchor_;
    int b = caret_ < anchor_ ? anchor_ : caret_;
    rawReplace(a, b - a, nullptr, nullptr, 0, true);
    scrollToCaret();
}

void RichEdit::selectAll() { anchor_ = 0; caret_ = len_; invalidate(); if (onCaretMove) onCaretMove(); }

void RichEdit::copy() {
    if (!hasSelection()) return;
    int a = caret_ < anchor_ ? caret_ : anchor_;
    int b = caret_ < anchor_ ? anchor_ : caret_;
    clipboard::set(buf_ + a, b - a);
}

void RichEdit::cut() { copy(); deleteSelection(); }

void RichEdit::paste() {
    if (readOnly || clipboard::empty()) return;
    insertText(clipboard::get(), clipboard::length());
}

Attr RichEdit::attrAtCaret() const {
    if (!len_) return pending_;
    int i = caret_ > 0 ? caret_ - 1 : 0;
    if (i >= len_) i = len_ - 1;
    if (buf_[i] == '\n' && caret_ < len_) return attr_[caret_];
    return attr_[i];
}

void RichEdit::applyToRange(int a, int b, void (*fn)(Attr&, int), int arg) {
    if (a > b) { int t = a; a = b; b = t; }
    if (a < 0) a = 0;
    if (b > len_) b = len_;
    if (a >= b) return;
    int n = b - a;
    Attr* na = dupAttr(attr_ + a, n);
    if (!na) return;
    for (int i = 0; i < n; ++i) fn(na[i], arg);
    int keepA = anchor_, keepC = caret_;
    rawReplace(a, n, buf_ + a, na, n, true);
    freeBytes(na);
    anchor_ = keepA; caret_ = keepC;
}

void RichEdit::toggleFlag(u8 flag) {
    if (!hasSelection()) {
        pending_ = attrAtCaret();
        pending_.flags = (u8)(pending_.flags ^ flag);
        hasPending_ = true;
        invalidate();
        if (onCaretMove) onCaretMove();
        return;
    }
    int a = caret_ < anchor_ ? caret_ : anchor_;
    int b = caret_ < anchor_ ? anchor_ : caret_;
    bool all = true;
    for (int i = a; i < b; ++i) if (!(attr_[i].flags & flag)) { all = false; break; }
    applyToRange(a, b, all ? +[](Attr& x, int f) { x.flags = (u8)(x.flags & ~f); }
                           : +[](Attr& x, int f) { x.flags = (u8)(x.flags | f); }, flag);
}

void RichEdit::setSize(int pt) {
    if (pt < 8) pt = 8;
    if (pt > 72) pt = 72;
    if (!hasSelection()) {
        pending_ = attrAtCaret();
        pending_.size = (u8)pt;
        hasPending_ = true;
        if (onCaretMove) onCaretMove();
        return;
    }
    int a = caret_ < anchor_ ? caret_ : anchor_;
    int b = caret_ < anchor_ ? anchor_ : caret_;
    applyToRange(a, b, +[](Attr& x, int v) { x.size = (u8)v; }, pt);
}

void RichEdit::setColor(int idx) {
    if (idx < 0 || idx >= RT_COLORS) idx = 0;
    if (!hasSelection()) {
        pending_ = attrAtCaret();
        pending_.color = (u8)((pending_.color & ~7) | idx);
        hasPending_ = true;
        if (onCaretMove) onCaretMove();
        return;
    }
    int a = caret_ < anchor_ ? caret_ : anchor_;
    int b = caret_ < anchor_ ? anchor_ : caret_;
    applyToRange(a, b, +[](Attr& x, int v) { x.color = (u8)((x.color & ~7) | v); }, idx);
}

void RichEdit::setFont(int idx) {
    if (idx < 0 || idx > RT_FONTS) idx = 0;
    if (!hasSelection()) {
        pending_ = attrAtCaret();
        pending_.color = (u8)((pending_.color & 7) | idx << RT_FONT_SHIFT);
        hasPending_ = true;
        if (onCaretMove) onCaretMove();
        return;
    }
    int a = caret_ < anchor_ ? caret_ : anchor_;
    int b = caret_ < anchor_ ? anchor_ : caret_;
    applyToRange(a, b, +[](Attr& x, int v) { x.color = (u8)((x.color & 7) | v << RT_FONT_SHIFT); }, idx);
}

void RichEdit::setAlign(int al) {
    int a, b, pb;
    paraRange(caret_ < anchor_ ? caret_ : anchor_, a, pb);
    paraRange(caret_ < anchor_ ? anchor_ : caret_, pb, b);
    if (a == b) {
        pending_ = attrAtCaret();
        pending_.para = (u8)((pending_.para & ~PA_ALIGN) | (al & PA_ALIGN));
        hasPending_ = true;
        invalidateLayout();
        invalidate();
        return;
    }
    applyToRange(a, b, +[](Attr& x, int v) { x.para = (u8)((x.para & ~PA_ALIGN) | (v & PA_ALIGN)); }, al);
}

void RichEdit::setHeading(int level) {
    int a, b, pb;
    paraRange(caret_ < anchor_ ? caret_ : anchor_, a, pb);
    paraRange(caret_ < anchor_ ? anchor_ : caret_, pb, b);
    if (a == b) {
        // Абзац пустой: запомним оформление для того, что сейчас наберут.
        pending_ = attrAtCaret();
        pending_.para = (u8)((pending_.para & ~PA_HEAD) | ((level << PA_HEAD_S) & PA_HEAD));
        hasPending_ = true;
    } else {
        applyToRange(a, b, +[](Attr& x, int v) { x.para = (u8)((x.para & ~PA_HEAD) | ((v << PA_HEAD_S) & PA_HEAD)); }, level);
    }
    invalidateLayout();
    invalidate();
}

void RichEdit::toggleList(bool numbered) {
    int a, b, pb;
    paraRange(caret_ < anchor_ ? caret_ : anchor_, a, pb);
    paraRange(caret_ < anchor_ ? anchor_ : caret_, pb, b);
    u8 bit = numbered ? PA_NUM : PA_BULLET;
    if (a == b) {
        pending_ = attrAtCaret();
        bool was = (pending_.para & bit) != 0;
        pending_.para = (u8)(pending_.para & ~(PA_BULLET | PA_NUM));
        if (!was) pending_.para = (u8)(pending_.para | bit);
        hasPending_ = true;
    } else {
        bool on = a < len_ && (attr_[a].para & bit);
        applyToRange(a, b, on ? +[](Attr& x, int v) { x.para = (u8)(x.para & ~v); }
                              : +[](Attr& x, int v) { x.para = (u8)((x.para & ~(PA_BULLET | PA_NUM)) | v); }, bit);
    }
    invalidateLayout();
    invalidate();
}

int RichEdit::wordCount() const {
    int n = 0;
    bool in = false;
    for (int i = 0; i < len_; ++i) {
        bool w = wordCh((u8)buf_[i]);
        if (w && !in) ++n;
        in = w;
    }
    return n;
}

int RichEdit::pageCount() const {
    int h = nln_ ? ln_[nln_ - 1].top + ln_[nln_ - 1].h : 0;
    int per = 1000;
    return h / per + 1;
}

void RichEdit::moveCaret(int off, bool select) {
    if (off < 0) off = 0;
    if (off > len_) off = len_;
    caret_ = off;
    if (!select) anchor_ = off;
    hasPending_ = false;
    blink_ = true;
    scrollToCaret();
    invalidate();
    if (onCaretMove) onCaretMove();
}

void RichEdit::setCaret(int off, bool select) { layout(); moveCaret(off, select); }

void RichEdit::scrollToCaret() {
    layout();
    int li = lineOf(caret_);
    if (li >= nln_) return;
    int top = ln_[li].top + margin;
    int bot = top + ln_[li].h;
    if (top - sb_.pos < 0) sb_.pos = top;
    if (bot - sb_.pos > r.h) sb_.pos = bot - r.h;
    sb_.clamp();
}

void RichEdit::onFocus(bool f) { blink_ = true; (void)f; invalidate(); }
void RichEdit::onTick() { blink_ = !blink_; if (focused()) invalidate(); }
int RichEdit::cursor(int x, int y) { (void)x; (void)y; return CUR_TEXT; }

void RichEdit::paint(Painter& p) {
    layout();
    const Theme& t = theme();
    p.fill(r, t.window);

    int sx = sheetX();
    int sheetH = (nln_ ? ln_[nln_ - 1].top + ln_[nln_ - 1].h : 0) + margin * 2;
    if (sheetH < r.h) sheetH = r.h;
    Rect sheet(sx, r.y - sb_.pos, sheetW(), sheetH);
    p.shadow(sheet, 2, 18, t.shadow, 4);
    p.fill(sheet, t.card);

    Painter::State st = p.save();
    p.clipRect(r);

    int tx = sx + margin;
    int a = caret_ < anchor_ ? caret_ : anchor_;
    int b = caret_ < anchor_ ? anchor_ : caret_;

    int num = 0;
    u8 prevPara = 0;
    for (int i = 0; i < nln_; ++i) {
        const Line& L = ln_[i];
        int y = r.y + margin + L.top - sb_.pos;
        bool first = (i == 0) || (ln_[i - 1].start + ln_[i - 1].len < L.start);
        if (first) {
            if (L.para & PA_NUM) num = (prevPara & PA_NUM) ? num + 1 : 1;
            else num = 0;
            prevPara = L.para;
        }
        if (y + L.h < r.y || y > r.bottom()) continue;

        int base = tx + indentOf(L.para);
        u8 al = L.para & PA_ALIGN;
        if (al == AL_P_CENTER) base += (textW() - indentOf(L.para) - L.w) / 2;
        else if (al == AL_P_RIGHT) base += textW() - indentOf(L.para) - L.w;

        if (first && (L.para & (PA_BULLET | PA_NUM))) {
            Attr ma = L.start < len_ ? attr_[L.start] : pending_;
            const Face* mf = faceAt(ma);
            if (L.para & PA_BULLET) {
                p.fillCircle((float)(tx + 8), (float)(y + L.asc - 5), 3.0f, t.text);
            } else {
                char nb[8]; int k = 0; int v = num ? num : 1;
                if (v >= 10) nb[k++] = (char)('0' + v / 10);
                nb[k++] = (char)('0' + v % 10);
                nb[k++] = '.'; nb[k] = 0;
                p.textBaseline(tx, y + L.asc, nb, mf, t.text);
            }
        }

        int end = L.start + L.len;
        int cx = base;
        for (int j = L.start; j < end;) {
            int e = runEnd(j, end);
            const Attr& at = attr_[j];
            const Face* f = faceAt(at);
            int w = textWidth(f, buf_ + j, e - j);
            if (b > a && j < b && e > a) {
                int s0 = j > a ? j : a, s1 = e < b ? e : b;
                int x0 = cx + textWidth(f, buf_ + j, s0 - j);
                int x1 = cx + textWidth(f, buf_ + j, s1 - j);
                p.fill(Rect(x0, y, x1 - x0, L.h), t.selected);
            }
            p.textBaseline(cx, y + L.asc, buf_ + j, f, rtColor(at.color & 7), e - j);
            if (at.flags & RT_UNDER) p.hline(cx, y + L.asc + 2, w, rtColor(at.color & 7));
            if (at.flags & RT_STRIKE) p.hline(cx, y + L.asc - ascent(f) / 3, w, rtColor(at.color & 7));
            cx += w;
            j = e;
        }
        if (b > a && b > end && L.len >= 0 && a <= end) {
            // Выделение захватывает перевод строки: подсветим хвост строки.
            if (end < len_ && buf_[end] == '\n' && a <= end)
                p.fill(Rect(cx, y, 8, L.h), t.selected);
        }
    }

    if (!len_ && placeholder[0]) {
        p.text(tx, r.y + margin + 4, placeholder, fonts().body, t.textFaint);
    }

    if (focused() && blink_ && !readOnly) {
        int li = lineOf(caret_);
        if (li < nln_) {
            int y = r.y + margin + ln_[li].top - sb_.pos;
            int x = tx + xOf(caret_);
            p.fill(Rect(x, y + 1, 2, ln_[li].h - 2), t.accent);
        }
    }

    p.restore(st);
    if (sb_.needed()) sb_.paint(p);
}

void RichEdit::onMouse(const MouseEvent& e) {
    layout();
    if (sb_.needed() && sb_.mouse(e)) { invalidate(); return; }
    if (e.type == MOUSE_WHEEL) {
        sb_.pos -= e.wheel * 60;
        sb_.clamp();
        invalidate();
        return;
    }
    int sx = sheetX() + margin;
    auto offAtPoint = [&](int x, int y) {
        int yy = y - r.y - margin + sb_.pos;
        int li = 0;
        for (; li < nln_; ++li) if (yy < ln_[li].top + ln_[li].h) break;
        if (li >= nln_) li = nln_ ? nln_ - 1 : 0;
        return offAt(li, x - sx);
    };
    if (e.type == MOUSE_DOWN && e.button == BTN_LEFT) {
        focus();
        int off = offAtPoint(e.x, e.y);
        dragging_ = true;
        dragMode_ = e.clicks >= 3 ? 2 : e.clicks == 2 ? 1 : 0;
        if (dragMode_ == 1) {
            int a = off, b = off;
            while (a > 0 && wordCh((u8)buf_[a - 1])) --a;
            while (b < len_ && wordCh((u8)buf_[b])) ++b;
            anchor_ = a; caret_ = b;
        } else if (dragMode_ == 2) {
            int a, b;
            paraRange(off, a, b);
            anchor_ = a; caret_ = b;
        } else {
            moveCaret(off, (e.mods & M_SHIFT) != 0);
        }
        dragA_ = anchor_; dragB_ = caret_;
        invalidate();
        if (onCaretMove) onCaretMove();
        return;
    }
    if (e.type == MOUSE_MOVE && dragging_) {
        int off = offAtPoint(e.x, e.y);
        caret_ = off;
        if (dragMode_ == 0) {} else { anchor_ = off < dragA_ ? dragB_ : dragA_; }
        invalidate();
        if (onCaretMove) onCaretMove();
        return;
    }
    if (e.type == MOUSE_UP) dragging_ = false;
}

bool RichEdit::onKey(const KeyEvent& e) {
    if (!e.down) return false;
    layout();
    bool shift = (e.mods & M_SHIFT) != 0, ctrl = (e.mods & M_CTRL) != 0;
    if (e.mods & M_ALT) return false;
    blink_ = true;

    auto wordLeft = [&](int i) { while (i > 0 && !wordCh((u8)buf_[i - 1])) --i; while (i > 0 && wordCh((u8)buf_[i - 1])) --i; return i; };
    auto wordRight = [&](int i) { while (i < len_ && !wordCh((u8)buf_[i])) ++i; while (i < len_ && wordCh((u8)buf_[i])) ++i; return i; };
    auto vertical = [&](int dl) {
        int li = lineOf(caret_);
        if (prefX_ < 0) prefX_ = xOf(caret_);
        int nl = li + dl;
        if (nl < 0) nl = 0;
        if (nl >= nln_) nl = nln_ ? nln_ - 1 : 0;
        int off = offAt(nl, prefX_);
        caret_ = off;
        if (!shift) anchor_ = off;
        scrollToCaret();
        invalidate();
        if (onCaretMove) onCaretMove();
    };

    if (ctrl) {
        switch (e.cp ? (e.cp | 32) : 0) {
            case 'b': toggleFlag(RT_BOLD); return true;
            case 'u': toggleFlag(RT_UNDER); return true;
            case 'a': selectAll(); return true;
            case 'c': copy(); return true;
            case 'x': cut(); return true;
            case 'v': paste(); return true;
            case 'z': undo(); return true;
            case 'y': redo(); return true;
            case 'l': setAlign(AL_P_LEFT); return true;
            case 'e': setAlign(AL_P_CENTER); return true;
            case 'r': setAlign(AL_P_RIGHT); return true;
        }
        if (e.cp >= '0' && e.cp <= '3') { setHeading((int)(e.cp - '0')); return true; }
    }

    int page = r.h > 60 ? r.h - 40 : 60;
    switch (e.key) {
        case K_LEFT:
            if (hasSelection() && !shift) { moveCaret(caret_ < anchor_ ? caret_ : anchor_, false); return true; }
            prefX_ = -1;
            moveCaret(ctrl ? wordLeft(caret_) : utf8Prev(buf_, caret_), shift); return true;
        case K_RIGHT:
            if (hasSelection() && !shift) { moveCaret(caret_ > anchor_ ? caret_ : anchor_, false); return true; }
            prefX_ = -1;
            moveCaret(ctrl ? wordRight(caret_) : utf8Next(buf_, len_, caret_), shift); return true;
        case K_UP: vertical(-1); return true;
        case K_DOWN: vertical(1); return true;
        case K_PGUP: sb_.pos -= page; sb_.clamp(); vertical(-(page / 24)); return true;
        case K_PGDN: sb_.pos += page; sb_.clamp(); vertical(page / 24); return true;
        case K_HOME: {
            prefX_ = -1;
            if (ctrl) { moveCaret(0, shift); return true; }
            int li = lineOf(caret_);
            moveCaret(li < nln_ ? ln_[li].start : 0, shift);
            return true;
        }
        case K_END: {
            prefX_ = -1;
            if (ctrl) { moveCaret(len_, shift); return true; }
            int li = lineOf(caret_);
            moveCaret(li < nln_ ? ln_[li].start + ln_[li].len : len_, shift);
            return true;
        }
        case K_BACKSPACE:
            if (readOnly) return true;
            if (hasSelection()) { deleteSelection(); return true; }
            if (caret_ > 0) {
                int a = ctrl ? wordLeft(caret_) : utf8Prev(buf_, caret_);
                rawReplace(a, caret_ - a, nullptr, nullptr, 0, true);
                scrollToCaret();
            }
            return true;
        case K_DELETE:
            if (readOnly) return true;
            if (hasSelection()) { deleteSelection(); return true; }
            if (caret_ < len_) {
                int b = ctrl ? wordRight(caret_) : utf8Next(buf_, len_, caret_);
                int keep = caret_;
                rawReplace(caret_, b - caret_, nullptr, nullptr, 0, true);
                caret_ = anchor_ = keep;
            }
            return true;
        case K_ENTER: {
            if (readOnly) return true;
            char nl = '\n';
            insertText(&nl, 1);
            return true;
        }
        case K_TAB: {
            if (readOnly) return true;
            const char* sp = "    ";
            insertText(sp, 4);
            return true;
        }
        default: break;
    }

    if (e.cp >= 32 && !ctrl) {
        char tmp[8];
        int n = utf8Encode(e.cp, tmp);
        prefX_ = -1;
        insertText(tmp, n);
        return true;
    }
    return false;
}

// Свой формат: заголовок YKTX, длина, текст, затем по четыре байта на символ.
// Номер своего шрифта на другом компьютере другой, поэтому после текста идёт список имён:
// "YFNT", число, записи по 64 байта (номер, имя). Прежние версии этот хвост не читают.
namespace {
constexpr int FONT_ROW = 64;
int fontsUsed(const Attr* a, int n, u8* out) {
    u32 seen = 0; int k = 0;
    for (int i = 0; i < n; ++i) seen |= 1u << rtFont(a[i]);
    for (int i = 1; i <= RT_FONTS; ++i) if (seen >> i & 1) out[k++] = (u8)i;
    return k;
}
}

u8* RichEdit::save(int& outLen) const {
    u8 used[RT_FONTS]; int nf = fontsUsed(attr_, len_, used);
    int tail = 12 + len_ + len_ * (int)sizeof(Attr);
    int need = tail + (nf ? 5 + nf * FONT_ROW : 0);
    u8* d = (u8*)allocBytes((u64)need);
    if (!d) { outLen = 0; return nullptr; }
    d[0] = 'Y'; d[1] = 'K'; d[2] = 'T'; d[3] = 'X';
    d[4] = 1; d[5] = 0; d[6] = 0; d[7] = 0;
    d[8] = (u8)len_; d[9] = (u8)(len_ >> 8); d[10] = (u8)(len_ >> 16); d[11] = (u8)(len_ >> 24);
    if (len_) {
        memcpy(d + 12, buf_, (u64)len_);
        memcpy(d + 12 + len_, attr_, (u64)len_ * sizeof(Attr));
    }
    if (nf) {
        u8* t = d + tail;
        memset(t, 0, (u64)(need - tail));
        memcpy(t, "YFNT", 4); t[4] = (u8)nf;
        for (int i = 0; i < nf; ++i) {
            u8* row = t + 5 + i * FONT_ROW; row[0] = used[i];
            const char* name = vecFamilyName(VEC_FAMILY + used[i] - 1);
            for (int k = 0; name[k] && k < FONT_ROW - 2; ++k) row[1 + k] = (u8)name[k];
        }
    }
    outLen = need;
    return d;
}

bool RichEdit::load(const u8* d, int n) {
    if (!d || n < 12 || d[0] != 'Y' || d[1] != 'K' || d[2] != 'T' || d[3] != 'X') return false;
    int tl = (int)(d[8] | (d[9] << 8) | (d[10] << 16) | ((u32)d[11] << 24));
    if (tl < 0 || 12 + (i64)tl * (i64)(1 + sizeof(Attr)) > n) return false;
    if (!reserve(tl + 1)) return false;
    if (tl) {
        memcpy(buf_, d + 12, (u64)tl);
        memcpy(attr_, d + 12 + tl, (u64)tl * sizeof(Attr));
    }
    const u8* t = d + 12 + (i64)tl * (i64)(1 + sizeof(Attr)); i64 rest = d + n - t;
    if (rest >= 5 && !memcmp(t, "YFNT", 4) && t[4] <= RT_FONTS && rest >= 5 + t[4] * FONT_ROW) {
        u8 map[RT_FONTS + 1] = {};
        for (int i = 0; i < t[4]; ++i) {
            const u8* row = t + 5 + i * FONT_ROW;
            char name[FONT_ROW]; memcpy(name, row + 1, FONT_ROW - 1); name[FONT_ROW - 1] = 0;
            int f = vecFamilyByName(name) - VEC_FAMILY + 1;
            if (row[0] <= RT_FONTS && f > 0 && f <= RT_FONTS) map[row[0]] = (u8)f;
        }
        for (int i = 0; i < tl; ++i) attr_[i].color = (u8)((attr_[i].color & 7) | map[rtFont(attr_[i])] << RT_FONT_SHIFT);
    }
    len_ = tl;
    caret_ = anchor_ = 0;
    clearUndo();
    modified = false;
    invalidateLayout();
    invalidate();
    if (onChange) onChange();
    return true;
}
}
