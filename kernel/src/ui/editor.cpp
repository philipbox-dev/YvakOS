// ЫвакОС - реализация многострочного редактора.
#include "editor.hpp"
#include "spell.hpp"
#include "../drivers/keyboard.hpp"
#include "../lib/string.h"

namespace yvak::ui {
using namespace keyboard;

namespace {
constexpr int MAX_UNDO = 400;

bool wordCh(u8 c) { return c >= 0x80 || (c >= '0' && c <= '9') || (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '_'; }

char* dupBytes(const char* s, int n) {
    if (n <= 0) return nullptr;
    char* d = (char*)allocBytes((u64)n);
    if (d) memcpy(d, s, (u64)n);
    return d;
}

u32 lowerCp(u32 c) {
    if (c >= 'A' && c <= 'Z') return c + 32;
    if (c >= 0x410 && c <= 0x42F) return c + 32;
    if (c == 0x401) return 0x451;
    return c;
}

int matchAt(const char* s, int len, int i, const char* nd, int nlen, bool ci) {
    if (!ci) {
        if (i + nlen > len) return 0;
        return memcmp(s + i, nd, (u64)nlen) == 0 ? nlen : 0;
    }
    int a = i, b = 0;
    while (b < nlen) {
        if (a >= len) return 0;
        u32 ca, cb;
        int na = utf8Decode(s + a, len - a, ca);
        int nb = utf8Decode(nd + b, nlen - b, cb);
        if (lowerCp(ca) != lowerCp(cb)) return 0;
        a += na; b += nb;
    }
    return a - i;
}
}

TextEditor::TextEditor() {
    focusable = true;
    placeholder[0] = 0;
    reserve(256);
    buf_[0] = 0;
    undo_ = (Op*)allocBytes(sizeof(Op) * MAX_UNDO);
    for (int i = 0; i < 8; ++i) palette[i] = 0;
}

TextEditor::~TextEditor() {
    clearUndo();
    if (undo_) freeBytes(undo_);
    if (buf_) freeBytes(buf_);
    if (vl_) freeBytes(vl_);
}

bool TextEditor::reserve(int n) {
    if (n + 1 <= cap_) return true;
    int nc = cap_ ? cap_ : 256;
    while (nc < n + 1) nc *= 2;
    char* nb = (char*)allocBytes((u64)nc);
    if (!nb) return false;
    if (buf_) { memcpy(nb, buf_, (u64)len_ + 1); freeBytes(buf_); }
    buf_ = nb; cap_ = nc;
    return true;
}

void TextEditor::setRect(Rect nr) {
    if (nr.w != r.w) layoutValid_ = false;
    r = nr;
    invalidate();
}

int TextEditor::lineH() const {
    const Face* f = font ? font : fonts().body;
    return lineHeight(f) + (faceSize(f) >= 14 ? 2 : 1);
}

int TextEditor::gutterW() const {
    if (!lineNumbers) return 0;
    const Face* f = font ? font : fonts().body;
    int lines = 1;
    for (int i = 0; i < len_; ++i) if (buf_[i] == '\n') ++lines;
    int digits = lines >= 10000 ? 5 : lines >= 1000 ? 4 : 3;
    return digits * textWidth(f, "0") + 22;
}

Rect TextEditor::textArea() const {
    int g = gutterW();
    return Rect(r.x + g + padding, r.y + padding / 2 + 2, r.w - g - padding * 2 - 6, r.h - padding - 4);
}

void TextEditor::layout() {
    if (layoutValid_) return;
    const Face* f = font ? font : fonts().body;
    Rect ta = textArea();
    int w = imax(40, ta.w);
    layoutW_ = w;
    nvl_ = 0;
    auto push = [&](int start) {
        if (nvl_ + 1 > capvl_) {
            int nc = capvl_ ? capvl_ * 2 : 256;
            int* nv = (int*)allocBytes((u64)nc * sizeof(int));
            if (!nv) return;
            if (vl_) { memcpy(nv, vl_, (u64)nvl_ * sizeof(int)); freeBytes(vl_); }
            vl_ = nv; capvl_ = nc;
        }
        vl_[nvl_++] = start;
    };
    int i = 0;
    for (;;) {
        int e = i;
        while (e < len_ && buf_[e] != '\n') ++e;
        if (!wrap) push(i);
        else {
            int p = i;
            for (;;) {
                int n = fitBytes(f, buf_ + p, e - p, w);
                if (p + n >= e) { push(p); break; }
                if (n <= 0) n = utf8Next(buf_ + p, e - p, 0);
                int b = n;
                while (b > 0 && buf_[p + b - 1] != ' ' && buf_[p + b - 1] != '\t') --b;
                if (b > 0) n = b;
                push(p);
                p += n;
            }
        }
        if (e >= len_) break;
        i = e + 1;
    }
    layoutValid_ = true;
    sb_.content = nvl_ * lineH() + padding;
}

int TextEditor::visualLineOf(int off) const {
    int lo = 0, hi = nvl_ - 1, ans = 0;
    while (lo <= hi) {
        int mid = (lo + hi) >> 1;
        if (vl_[mid] <= off) { ans = mid; lo = mid + 1; } else hi = mid - 1;
    }
    return ans;
}

int TextEditor::lineEnd(int v) const {
    int e = (v + 1 < nvl_) ? vl_[v + 1] : len_;
    if (e > vl_[v] && e <= len_ && v + 1 < nvl_ && buf_[e - 1] == '\n') --e;
    return e;
}

int TextEditor::xOf(int off) {
    layout();
    const Face* f = font ? font : fonts().body;
    int v = visualLineOf(off);
    return textWidth(f, buf_ + vl_[v], off - vl_[v]);
}

int TextEditor::offsetAt(int x, int y) {
    layout();
    const Face* f = font ? font : fonts().body;
    Rect ta = textArea();
    int v = (y - ta.y + sb_.pos) / lineH();
    if (y < ta.y && sb_.pos == 0) v = 0;
    v = iclamp(v, 0, nvl_ - 1);
    int s = vl_[v], e = lineEnd(v);
    return s + hitTest(f, buf_ + s, e - s, x - ta.x + scrollX_);
}

void TextEditor::caretLineCol(int& line, int& col) const {
    line = 1; col = 1;
    int ls = 0;
    for (int i = 0; i < caret_ && i < len_; ++i) if (buf_[i] == '\n') { ++line; ls = i + 1; }
    for (int i = ls; i < caret_;) { i = utf8Next(buf_, len_, i); ++col; }
}

int TextEditor::lineCount() const {
    int n = 1;
    for (int i = 0; i < len_; ++i) if (buf_[i] == '\n') ++n;
    return n;
}

void TextEditor::gotoLine(int line) {
    int l = 1, i = 0;
    while (i < len_ && l < line) { if (buf_[i] == '\n') ++l; ++i; }
    setCaret(i);
}

void TextEditor::changed() {
    modified = true;
    layoutValid_ = false;
    blink_ = true;
    invalidate();
    if (onChange) onChange();
}

void TextEditor::pushUndo(int pos, const char* del, int delLen, const char* ins, int insLen, int cb, int ca) {
    if (!undo_) return;

    for (int i = posUndo_; i < nUndo_; ++i) {
        if (undo_[i].del) freeBytes(undo_[i].del);
        if (undo_[i].ins) freeBytes(undo_[i].ins);
    }
    nUndo_ = posUndo_;
    u64 now = wm::nowMs();

    if (nUndo_ > 0 && delLen == 0 && insLen > 0 && insLen < 8) {
        Op& pr = undo_[nUndo_ - 1];
        bool boundary = ins[0] == ' ' || ins[0] == '\n';
        if (pr.delLen == 0 && pr.pos + pr.insLen == pos && now - pr.t < 1500 && !boundary && pr.insLen < 4000) {
            char* ni = (char*)allocBytes((u64)pr.insLen + insLen);
            if (ni) {
                memcpy(ni, pr.ins, (u64)pr.insLen);
                memcpy(ni + pr.insLen, ins, (u64)insLen);
                freeBytes(pr.ins);
                pr.ins = ni; pr.insLen += insLen; pr.caretAfter = ca; pr.t = now;
                return;
            }
        }
    }
    if (nUndo_ >= MAX_UNDO) {
        if (undo_[0].del) freeBytes(undo_[0].del);
        if (undo_[0].ins) freeBytes(undo_[0].ins);
        memmove(undo_, undo_ + 1, sizeof(Op) * (MAX_UNDO - 1));
        --nUndo_;
    }
    Op& o = undo_[nUndo_++];
    o.pos = pos; o.del = dupBytes(del, delLen); o.delLen = o.del ? delLen : 0;
    o.ins = dupBytes(ins, insLen); o.insLen = o.ins ? insLen : 0;
    o.caretBefore = cb; o.caretAfter = ca; o.t = now;
    posUndo_ = nUndo_;
}

void TextEditor::rawReplace(int pos, int delLen, const char* ins, int insLen, bool record) {
    pos = iclamp(pos, 0, len_);
    delLen = iclamp(delLen, 0, len_ - pos);
    if (!reserve(len_ - delLen + insLen)) return;
    int cb = caret_;
    if (record) pushUndo(pos, buf_ + pos, delLen, ins, insLen, cb, pos + insLen);
    memmove(buf_ + pos + insLen, buf_ + pos + delLen, (u64)(len_ - pos - delLen + 1));
    if (insLen) memcpy(buf_ + pos, ins, (u64)insLen);
    len_ += insLen - delLen;
    caret_ = anchor_ = pos + insLen;
    prefX_ = -1;
    changed();
}

void TextEditor::setText(const char* s, int n) {
    if (n < 0) n = s ? (int)strlen(s) : 0;
    if (!reserve(n)) return;
    if (n) memcpy(buf_, s, (u64)n);
    len_ = n; buf_[len_] = 0;
    caret_ = anchor_ = 0;
    sb_.pos = 0; scrollX_ = 0;
    clearUndo();
    layoutValid_ = false;
    modified = false;
    invalidate();
}

void TextEditor::clearUndo() {
    if (!undo_) return;
    for (int i = 0; i < nUndo_; ++i) {
        if (undo_[i].del) freeBytes(undo_[i].del);
        if (undo_[i].ins) freeBytes(undo_[i].ins);
    }
    nUndo_ = posUndo_ = 0;
}

bool TextEditor::undo() {
    if (posUndo_ <= 0 || readOnly) return false;
    Op& o = undo_[--posUndo_];
    rawReplace(o.pos, o.insLen, o.del, o.delLen, false);
    caret_ = anchor_ = iclamp(o.caretBefore, 0, len_);
    if (o.delLen && o.caretBefore == o.pos + o.delLen) { anchor_ = o.pos; }
    scrollToCaret();
    return true;
}

bool TextEditor::redo() {
    if (posUndo_ >= nUndo_ || readOnly) return false;
    Op& o = undo_[posUndo_++];
    rawReplace(o.pos, o.delLen, o.ins, o.insLen, false);
    caret_ = anchor_ = iclamp(o.caretAfter, 0, len_);
    scrollToCaret();
    return true;
}

void TextEditor::insertText(const char* s, int n) {
    if (readOnly) return;
    int a = imin(caret_, anchor_), b = imax(caret_, anchor_);
    rawReplace(a, b - a, s, n, true);
    scrollToCaret();
}

void TextEditor::deleteSelection() {
    if (!hasSelection() || readOnly) return;
    int a = imin(caret_, anchor_), b = imax(caret_, anchor_);
    rawReplace(a, b - a, nullptr, 0, true);
    scrollToCaret();
}

void TextEditor::selectAll() { anchor_ = 0; caret_ = len_; invalidate(); if (onCaretMove) onCaretMove(); }

void TextEditor::copy() {
    if (!hasSelection()) return;
    int a = imin(caret_, anchor_), b = imax(caret_, anchor_);
    clipboard::set(buf_ + a, b - a);
}

void TextEditor::cut() { if (readOnly) { copy(); return; } copy(); deleteSelection(); }

void TextEditor::paste() {
    if (readOnly || clipboard::empty()) return;

    const char* s = clipboard::get();
    int n = clipboard::length();
    char* tmp = (char*)allocBytes((u64)n + 1);
    if (!tmp) return;
    int k = 0;
    for (int i = 0; i < n; ++i) if (s[i] != '\r') tmp[k++] = s[i];
    insertText(tmp, k);
    freeBytes(tmp);
}

void TextEditor::setCaret(int off, bool select) {
    caret_ = iclamp(off, 0, len_);
    if (!select) anchor_ = caret_;
    prefX_ = -1;
    scrollToCaret();
    invalidate();
    if (onCaretMove) onCaretMove();
}

void TextEditor::selectRange(int a, int b) {
    anchor_ = iclamp(a, 0, len_);
    caret_ = iclamp(b, 0, len_);
    scrollToCaret();
    invalidate();
    if (onCaretMove) onCaretMove();
}

void TextEditor::moveCaret(int off, bool select) {
    caret_ = iclamp(off, 0, len_);
    if (!select) anchor_ = caret_;
    blink_ = true;
    scrollToCaret();
    invalidate();
    if (onCaretMove) onCaretMove();
}

void TextEditor::scrollToCaret() {
    layout();
    Rect ta = textArea();
    int lh = lineH();
    sb_.view = ta.h;
    int v = visualLineOf(caret_);
    int top = v * lh;
    if (top < sb_.pos) sb_.pos = top;
    else if (top + lh > sb_.pos + ta.h) sb_.pos = top + lh - ta.h;
    sb_.clamp();
    if (!wrap) {
        int cx = xOf(caret_);
        if (cx - scrollX_ > ta.w - 20) scrollX_ = cx - ta.w + 40;
        if (cx - scrollX_ < 0) scrollX_ = imax(0, cx - 40);
    } else scrollX_ = 0;
}

bool TextEditor::find(const char* nd, bool fwd, bool ci) {
    int nlen = (int)strlen(nd);
    if (!nlen || !len_) return false;
    int start = fwd ? imax(caret_, anchor_) : imin(caret_, anchor_) - 1;
    for (int pass = 0; pass < 2; ++pass) {
        if (fwd) {
            for (int i = pass ? 0 : start; i < len_; ++i) {
                int m = matchAt(buf_, len_, i, nd, nlen, ci);
                if (m) { selectRange(i, i + m); return true; }
            }
        } else {
            for (int i = pass ? len_ - 1 : start; i >= 0; --i) {
                int m = matchAt(buf_, len_, i, nd, nlen, ci);
                if (m) { selectRange(i, i + m); return true; }
            }
        }
    }
    return false;
}

int TextEditor::replaceAll(const char* nd, const char* with, bool ci) {
    int nlen = (int)strlen(nd), wlen = (int)strlen(with);
    if (!nlen || readOnly) return 0;
    int count = 0;
    for (int i = 0; i < len_;) {
        int m = matchAt(buf_, len_, i, nd, nlen, ci);
        if (m) { rawReplace(i, m, with, wlen, true); i += wlen; ++count; }
        else ++i;
    }
    return count;
}

void TextEditor::indentSelection(bool back) {
    int a = imin(caret_, anchor_), b = imax(caret_, anchor_);
    while (a > 0 && buf_[a - 1] != '\n') --a;

    int cap = (b - a) * 2 + 64 + tabSize * 64;
    char* out = (char*)allocBytes((u64)cap);
    if (!out) return;
    int k = 0;
    int i = a;
    for (;;) {
        if (back) {
            int sp = 0;
            while (sp < tabSize && i < b && buf_[i] == ' ') { ++i; ++sp; }
            if (sp == 0 && i < b && buf_[i] == '\t') ++i;
        } else {
            for (int t = 0; t < tabSize && k < cap - 1; ++t) out[k++] = ' ';
        }
        while (i < b && buf_[i] != '\n' && k < cap - 1) out[k++] = buf_[i++];
        if (i >= b) break;
        if (k < cap - 1) out[k++] = buf_[i++];
        if (i >= b) break;
    }
    rawReplace(a, b - a, out, k, true);
    freeBytes(out);
    anchor_ = a; caret_ = a + k;
    invalidate();
}

// Скобка у курсора и её пара. Строки и комментарии не разбираю: подсказка для глаза, не разбор.
bool TextEditor::bracketPair(int& a, int& b) const {
    constexpr int REACH = 20000;
    static constexpr char OPEN[] = "([{", CLOSE[] = ")]}";
    for (int at = caret_ - 1; at <= caret_; ++at) {
        if (at < 0 || at >= len_) continue;
        for (int k = 0; k < 3; ++k) {
            int dir = buf_[at] == OPEN[k] ? 1 : buf_[at] == CLOSE[k] ? -1 : 0;
            if (!dir) continue;
            int depth = 0;
            for (int i = at, n = 0; i >= 0 && i < len_ && n < REACH; i += dir, ++n) {
                if (buf_[i] == OPEN[k]) depth += dir;
                else if (buf_[i] == CLOSE[k]) depth -= dir;
                if (!depth) { a = at; b = i; return true; }
            }
            return false;
        }
    }
    return false;
}

void TextEditor::paint(Painter& p) {
    layout();
    const Theme& t = scheme ? *scheme : theme();
    const Face* f = font ? font : fonts().body;
    Rect ta = textArea();
    int lh = lineH();
    sb_.track = Rect(r.right() - 10, r.y + 2, 10, r.h - 4);
    sb_.view = ta.h;
    sb_.content = nvl_ * lh + 8;
    sb_.clamp();
    if (border) {
        p.fillRound(r, RADIUS_S, t.dark ? mix(t.card, rgb(0), 30) : rgb(0xFFFFFF));
        p.strokeRound(r, RADIUS_S, 1, focused() ? withAlpha(t.accent, 160) : t.border);
    }
    if (scheme && !border) p.fill(r, t.card);
    int gw = gutterW();
    Painter::State st = p.save();
    p.clipRect(r.inset(1));
    int first = sb_.pos / lh;
    int y0 = ta.y - (sb_.pos % lh);
    int selA = imin(caret_, anchor_), selB = imax(caret_, anchor_);
    bool foc = focused();
    int caretV = visualLineOf(caret_);

    int logical = 1;
    if (lineNumbers) {
        int s = nvl_ ? vl_[iclamp(first, 0, nvl_ - 1)] : 0;
        for (int i = 0; i < s; ++i) if (buf_[i] == '\n') ++logical;
    }
    int pairA = -1, pairB = -1, guide = 0;
    if (matchBrackets && foc && !hasSelection()) bracketPair(pairA, pairB);
    int guideW = textWidth(f, " ") * tabSize;
    u8* cls = nullptr;
    if (highlighter) cls = (u8*)allocBytes(4096);
    for (int v = first, y = y0; v < nvl_ && y < r.bottom(); ++v, y += lh) {
        int s = vl_[v], e = lineEnd(v);
        bool lineStart = v == 0 || buf_[s - 1] == '\n';
        if (highlightLine && foc && v == caretV)
            p.fill(Rect(r.x + gw, y, r.w - gw, lh), t.dark ? rgba(0xFFFFFF, 8) : rgba(0x000000, 8));
        if (lineStart && v != first) ++logical;
        if (nmarks && lineNumbers) {
            bool marked = false;
            for (int k = 0; k < nmarks; ++k) if (marks[k] == logical) marked = true;
            if (marked) {
                p.fill(Rect(r.x + gw, y, r.w - gw, lh), withAlpha(t.danger, t.dark ? 40 : 26));
                if (lineStart) p.fillRound(Rect(r.x + 4, y + lh / 2 - 4, 8, 8), 4, t.danger);
            }
        }
        if (lineNumbers && (nbreaks || execLine)) {
            bool bp = false;
            for (int k = 0; k < nbreaks; ++k) if (breaks[k] == logical) bp = true;
            bool here = execLine == logical;
            if (here) p.fill(Rect(r.x + gw, y, r.w - gw, lh), withAlpha(t.warning, t.dark ? 60 : 70));
            if (bp && lineStart) p.fillRound(Rect(r.x + 3, y + lh / 2 - 6, 12, 12), 6, t.danger);
            if (here && lineStart) {
                // Стрелка "программа здесь" поверх кружка.
                int ax = r.x + 4, ay = y + lh / 2;
                for (int i = 0; i < 6; ++i) p.fill(Rect(ax + i, ay - 6 + i, 1, 12 - 2 * i + 1), t.text);
            }
        }
        if (lineNumbers) {
            if (lineStart) {
                char num[12]; int k = 0; int x = logical;
                char tmp[12]; int tk = 0;
                do { tmp[tk++] = (char)('0' + x % 10); x /= 10; } while (x);
                while (tk) num[k++] = tmp[--tk];
                num[k] = 0;
                p.textIn(Rect(r.x, y, gw - 12, lh), num, f, v == caretV ? t.textDim : t.textFaint, AL_RIGHT | AL_VCENTER);
            }
        }
        Painter::State st2 = p.save();
        p.clipRect(Rect(ta.x - 2, r.y, r.right() - ta.x - 8, r.h));
        int tx = ta.x - scrollX_;

        if (selB > selA && selA <= e && selB >= s) {
            int a = imax(selA, s), b = imin(selB, e);
            int x0 = tx + textWidth(f, buf_ + s, a - s);
            int x1 = tx + textWidth(f, buf_ + s, b - s);
            if (selB > e && e < len_) x1 += 6;
            if (x1 > x0) p.fill(Rect(x0, y, x1 - x0, lh), foc ? t.selText : withAlpha(t.text, 30));
        }
        if (indentGuides && lineStart && guideW > 0) {
            // Пустая строка продолжает линии соседней сверху, иначе они рвутся.
            int sp = 0, i = s;
            for (; i < e && (buf_[i] == ' ' || buf_[i] == '\t'); ++i) sp += buf_[i] == '\t' ? tabSize : 1;
            if (i < e) guide = (sp + tabSize - 1) / tabSize;
            for (int k = 1; k < guide; ++k) p.vline(tx + k * guideW, y, lh, withAlpha(t.text, 26));
        }
        const int pair[] = { pairA, pairB };
        for (int at : pair) {
            if (at < s || at >= e) continue;
            int bx = tx + textWidth(f, buf_ + s, at - s);
            Rect br(bx - 1, y + 1, textWidth(f, buf_ + at, 1) + 2, lh - 2);
            p.fillRound(br, 2, withAlpha(t.accent, 40));
            p.strokeRound(br, 2, 1, withAlpha(t.accent, 170));
        }
        int ty = y + (lh - lineHeight(f)) / 2;
        if (cls && e - s <= 4096 && e > s) {
            highlighter(buf_ + s, e - s, cls);
            int i = s;
            int x = tx;
            while (i < e) {
                int j = i;
                u8 c = cls[i - s];
                while (j < e && cls[j - s] == c) ++j;
                Color col = (c && c < 8 && (palette[c] >> 24)) ? palette[c] : t.text;
                x = p.text(x, ty, buf_ + i, f, col, j - i);
                i = j;
            }
        } else if (e > s) {
            p.text(tx, ty, buf_ + s, f, t.text, e - s);
        }
        if (spell && spelling::enabled && e > s) paintSpelling(p, s, e, tx, ty + lineHeight(f) - 3);
        if (foc && blink_ && v == caretV && !readOnly) {
            int cx = tx + textWidth(f, buf_ + s, caret_ - s);
            p.fill(Rect(cx, y + 2, 2, lh - 4), t.accent);
        }
        p.restore(st2);
    }
    if (cls) freeBytes(cls);
    if (!len_ && placeholder[0] && !foc) p.text(ta.x, ta.y, placeholder, f, t.textFaint);
    if (lineNumbers) p.vline(r.x + gw - 4, r.y, r.h, t.divider);
    p.restore(st);
    sb_.paint(p);
}

bool TextEditor::caretPos(int& x, int& y, int& h) {
    layout();
    int lh = lineH();
    int v = visualLineOf(caret_);
    if (v < 0 || v >= nvl_) return false;
    Rect ta = textArea();
    x = ta.x - scrollX_ + xOf(caret_) - r.x;
    y = ta.y + v * lh - sb_.pos - r.y + lh;
    h = lh;
    return y > 0 && y <= r.h + lh;
}

int TextEditor::cursor(int x, int y) {
    if (sb_.needed() && sb_.track.contains(x, y)) return CUR_ARROW;
    return CUR_TEXT;
}

// Номер строки (с 1) под точкой y виджета; 0 - ниже текста.
int TextEditor::lineAtY(int y) {
    layout();
    Rect ta = textArea();
    int o = offsetAt(ta.x + 1, y);
    if (o < 0) return 0;
    int ln = 1;
    for (int i = 0; i < o && i < len_; ++i) if (buf_[i] == '\n') ++ln;
    return ln;
}

void TextEditor::onMouse(const MouseEvent& e) {
    layout();
    if (sb_.mouse(e)) { invalidate(); return; }
    if (e.type == MOUSE_WHEEL && onZoom && (e.mods & 2)) { onZoom(e.wheel > 0 ? 1 : -1); return; }
    if (e.type == MOUSE_WHEEL) {
        sb_.pos -= e.wheel * lineH() * 3;
        sb_.clamp();
        invalidate();
        return;
    }
    if (e.type == MOUSE_DOWN && e.button == BTN_LEFT && onGutterClick && lineNumbers && e.x < r.x + gutterW()) {
        int ln = lineAtY(e.y);
        if (ln > 0) onGutterClick(ln);
        invalidate();
        return;
    }
    if (e.type == MOUSE_DOWN && e.button == BTN_LEFT) {
        int o = offsetAt(e.x, e.y);
        if (e.clicks == 2) {
            int a = o, b = o;
            while (a > 0 && wordCh((u8)buf_[a - 1])) --a;
            while (b < len_ && wordCh((u8)buf_[b])) ++b;
            dragMode_ = 1; dragA_ = a; dragB_ = b;
            anchor_ = a; caret_ = b;
        } else if (e.clicks >= 3) {
            int a = o, b = o;
            while (a > 0 && buf_[a - 1] != '\n') --a;
            while (b < len_ && buf_[b] != '\n') ++b;
            if (b < len_) ++b;
            dragMode_ = 2; dragA_ = a; dragB_ = b;
            anchor_ = a; caret_ = b;
        } else {
            dragMode_ = 0;
            caret_ = o;
            if (!(e.mods & M_SHIFT)) anchor_ = o;
        }
        dragging_ = true;
        prefX_ = -1;
        blink_ = true;
        invalidate();
        if (onCaretMove) onCaretMove();
    } else if (e.type == MOUSE_MOVE && dragging_ && (e.buttons & BTN_LEFT)) {
        Rect ta = textArea();
        if (e.y < ta.y) { sb_.pos -= lineH(); sb_.clamp(); }
        if (e.y > ta.bottom()) { sb_.pos += lineH(); sb_.clamp(); }
        int o = offsetAt(e.x, e.y);
        if (dragMode_ == 0) caret_ = o;
        else {
            int a = o, b = o;
            if (dragMode_ == 1) {
                while (a > 0 && wordCh((u8)buf_[a - 1])) --a;
                while (b < len_ && wordCh((u8)buf_[b])) ++b;
            } else {
                while (a > 0 && buf_[a - 1] != '\n') --a;
                while (b < len_ && buf_[b] != '\n') ++b;
                if (b < len_) ++b;
            }
            if (o < dragA_) { anchor_ = dragB_; caret_ = a; } else { anchor_ = dragA_; caret_ = b; }
        }
        invalidate();
        if (onCaretMove) onCaretMove();
    } else if (e.type == MOUSE_UP) {
        dragging_ = false;
    } else if (e.type == MOUSE_DOWN && e.button == BTN_RIGHT) {
        contextMenu(e.x, e.y);
    }
}

void TextEditor::contextMenu(int x, int y) {
    enum { CUT = 1, COPY, PASTE, ALL, UNDO, LEARN, TIP };
    Point sp = form->toScreen(x, y);
    bool sel = hasSelection();
    MenuItem items[24];
    int n = 0;
    // Слово под указателем с ошибкой: сверху подсказки. Тексты живут, пока открыто меню.
    static char tips[yvak::spell::TIPS][yvak::spell::WORD_MAX * 4 + 1];
    static yvak::spell::Word wrong;
    int from = 0, to = 0;
    if (spell && spelling::enabled && !readOnly && spelling::dicts()) {
        int o = offsetAt(x, y), a = o, at = 0;
        while (a > 0 && buf_[a - 1] != '\n') --a;
        int b = o;
        while (b < len_ && buf_[b] != '\n') ++b;
        yvak::spell::Word w;
        bool found = false;
        while (!found && yvak::spell::nextWord(buf_ + a, b - a, at, from, to, w))
            found = o >= a + from && o <= a + to && !spelling::dicts()->good(w);
        if (found) {
            from += a; to += a;
            wrong = w;
            yvak::spell::Word t[yvak::spell::TIPS];
            int k = spelling::dicts()->tips(w, t, yvak::spell::TIPS);
            for (int i = 0; i < k; ++i) {
                int len = 0;
                for (int j = 0; j < t[i].n; ++j) len += utf8Encode(t[i].c[j], tips[i] + len);
                tips[i][len] = 0;
                items[n++] = { tips[i], i ? nullptr : "spell-check", nullptr, TIP + i, false, false };
            }
            if (!k) items[n++] = { "Похожих слов нет", "spell-check", nullptr, 0, true, false };
            items[n++] = { "Добавить в словарь", "plus", nullptr, LEARN, false, false };
            items[n++] = { nullptr, nullptr, nullptr, 0, false, false };
        }
    }
    items[n++] = { "Отменить", "undo-2", "Ctrl+Z", UNDO, posUndo_ <= 0 || readOnly, false };
    items[n++] = { nullptr, nullptr, nullptr, 0, false, false };
    items[n++] = { "Вырезать", "scissors", "Ctrl+X", CUT, !sel || readOnly, false };
    items[n++] = { "Копировать", "copy", "Ctrl+C", COPY, !sel, false };
    items[n++] = { "Вставить", "clipboard-paste", "Ctrl+V", PASTE, readOnly || clipboard::empty(), false };
    items[n++] = { nullptr, nullptr, nullptr, 0, false, false };
    items[n++] = { "Выделить всё", nullptr, "Ctrl+A", ALL, false, false };
    TextEditor* self = this;
    showMenu(form, sp.x, sp.y, items, n, [self, from, to](int id) {
        if (id == CUT) self->cut();
        else if (id == COPY) self->copy();
        else if (id == PASTE) self->paste();
        else if (id == ALL) self->selectAll();
        else if (id == UNDO) self->undo();
        else if (id == LEARN) { spelling::addOwn(wrong); self->invalidate(); }
        else if (id >= TIP && id < TIP + yvak::spell::TIPS && to <= self->length()) {
            self->selectRange(from, to);
            self->insertText(tips[id - TIP], (int)strlen(tips[id - TIP]));
        }
    });
}

// s..e - видимая строка, x - её левый край, y - низ букв.
void TextEditor::paintSpelling(Painter& p, int s, int e, int x, int y) {
    const yvak::spell::Dicts* d = spelling::dicts();
    if (!d) return;
    const Face* f = font ? font : fonts().body;
    Color c = (scheme ? *scheme : theme()).danger;
    yvak::spell::Word w;
    int at = 0, a, b;
    while (yvak::spell::nextWord(buf_ + s, e - s, at, a, b, w)) {
        // Слово, которое ещё набирают, не подчёркиваю.
        if ((focused() && caret_ == s + b) || d->good(w)) continue;
        int x0 = x + textWidth(f, buf_ + s, a), x1 = x + textWidth(f, buf_ + s, b);
        for (int i = 0; x0 + i < x1; i += 2) p.fill(Rect(x0 + i, y + (i / 2 & 1), 2, 2), c);
    }
}

bool TextEditor::onKey(const KeyEvent& e) {
    if (!e.down) return false;
    if (onKeyHook && onKeyHook(e)) return true;
    layout();
    bool shift = e.mods & M_SHIFT, ctrl = e.mods & M_CTRL;
    if (e.mods & M_ALT) return false;
    blink_ = true;
    auto wordLeft = [&](int i) { while (i > 0 && !wordCh((u8)buf_[i - 1])) --i; while (i > 0 && wordCh((u8)buf_[i - 1])) --i; return i; };
    auto wordRight = [&](int i) { while (i < len_ && !wordCh((u8)buf_[i])) ++i; while (i < len_ && wordCh((u8)buf_[i])) ++i; return i; };
    auto vertical = [&](int dl) {
        const Face* f = font ? font : fonts().body;
        int v = visualLineOf(caret_);
        if (prefX_ < 0) prefX_ = xOf(caret_);
        int px = prefX_;
        int nv = iclamp(v + dl, 0, nvl_ - 1);
        int o;
        if (v + dl < 0) o = 0;
        else if (v + dl >= nvl_) o = len_;
        else { int s = vl_[nv], en = lineEnd(nv); o = s + hitTest(f, buf_ + s, en - s, px); }
        caret_ = o;
        if (!shift) anchor_ = caret_;
        scrollToCaret();
        invalidate();
        if (onCaretMove) onCaretMove();
    };
    int page = imax(1, textArea().h / lineH() - 1);
    switch (e.key) {
        case K_LEFT:
            if (hasSelection() && !shift) { moveCaret(imin(caret_, anchor_), false); return true; }
            moveCaret(ctrl ? wordLeft(caret_) : utf8Prev(buf_, caret_), shift); return true;
        case K_RIGHT:
            if (hasSelection() && !shift) { moveCaret(imax(caret_, anchor_), false); return true; }
            moveCaret(ctrl ? wordRight(caret_) : utf8Next(buf_, len_, caret_), shift); return true;
        case K_UP: if (ctrl) { sb_.pos -= lineH(); sb_.clamp(); invalidate(); return true; } vertical(-1); return true;
        case K_DOWN: if (ctrl) { sb_.pos += lineH(); sb_.clamp(); invalidate(); return true; } vertical(1); return true;
        case K_PGUP: vertical(-page); return true;
        case K_PGDN: vertical(page); return true;
        case K_HOME: {
            if (ctrl) { moveCaret(0, shift); return true; }
            int v = visualLineOf(caret_);
            int s = vl_[v];

            int fs = s;
            while (fs < len_ && (buf_[fs] == ' ' || buf_[fs] == '\t')) ++fs;
            moveCaret(caret_ == fs ? s : fs, shift);
            return true;
        }
        case K_END:
            if (ctrl) { moveCaret(len_, shift); return true; }
            moveCaret(lineEnd(visualLineOf(caret_)), shift); return true;
        case K_BACKSPACE:
            if (readOnly) return true;
            if (hasSelection()) { deleteSelection(); return true; }
            if (caret_ > 0) {
                int a = ctrl ? wordLeft(caret_) : utf8Prev(buf_, caret_);

                if (!ctrl && buf_[caret_ - 1] == ' ') {
                    int ls = caret_;
                    while (ls > 0 && buf_[ls - 1] != '\n') --ls;
                    bool allSp = true;
                    for (int i = ls; i < caret_; ++i) if (buf_[i] != ' ') { allSp = false; break; }
                    if (allSp && caret_ - ls > 0) {
                        int col = caret_ - ls;
                        int to = ((col - 1) / tabSize) * tabSize;
                        a = ls + to;
                    }
                }
                rawReplace(a, caret_ - a, nullptr, 0, true);
                scrollToCaret();
            }
            return true;
        case K_DELETE:
            if (readOnly) return true;
            if (hasSelection()) { deleteSelection(); return true; }
            if (caret_ < len_) {
                int b = ctrl ? wordRight(caret_) : utf8Next(buf_, len_, caret_);
                int keep = caret_;
                rawReplace(caret_, b - caret_, nullptr, 0, true);
                caret_ = anchor_ = keep;
                scrollToCaret();
            }
            return true;
        case K_ENTER: {
            if (readOnly) return true;
            char tmp[256]; int k = 0;
            tmp[k++] = '\n';
            if (autoIndent) {
                int ls = imin(caret_, anchor_);
                while (ls > 0 && buf_[ls - 1] != '\n') --ls;
                while (ls < len_ && (buf_[ls] == ' ' || buf_[ls] == '\t') && k < 200) tmp[k++] = buf_[ls++];

                int pc = imin(caret_, anchor_) - 1;
                while (pc >= 0 && buf_[pc] == ' ') --pc;
                if (pc >= 0 && (buf_[pc] == ':' || buf_[pc] == '{') && lineNumbers)
                    for (int i = 0; i < tabSize && k < 250; ++i) tmp[k++] = ' ';
            }
            insertText(tmp, k);
            return true;
        }
        case K_TAB:
            if (readOnly || ctrl) return false;
            if (hasSelection()) {
                int a = imin(caret_, anchor_), b = imax(caret_, anchor_);
                bool multi = false;
                for (int i = a; i < b; ++i) if (buf_[i] == '\n') { multi = true; break; }
                if (multi || shift) { indentSelection(shift); return true; }
            }
            if (shift) { indentSelection(true); return true; }
            {
                int ls = caret_;
                while (ls > 0 && buf_[ls - 1] != '\n') --ls;
                int col = caret_ - ls;
                int n = tabSize - col % tabSize;
                char sp[16];
                for (int i = 0; i < n; ++i) sp[i] = ' ';
                insertText(sp, n);
            }
            return true;
        default: break;
    }
    if (ctrl) {
        switch (e.key) {
            case 'a': selectAll(); return true;
            case 'c': copy(); return true;
            case 'x': cut(); return true;
            case 'v': paste(); return true;
            case 'z': if (shift) redo(); else undo(); return true;
            case 'y': redo(); return true;
            case 'd': {
                if (readOnly) return true;
                int a = caret_, b = caret_;
                while (a > 0 && buf_[a - 1] != '\n') --a;
                while (b < len_ && buf_[b] != '\n') ++b;
                int keep = caret_ + (b - a) + 1;
                char* tmp = (char*)allocBytes((u64)(b - a) + 2);
                if (!tmp) return true;
                tmp[0] = '\n';
                memcpy(tmp + 1, buf_ + a, (u64)(b - a));
                rawReplace(b, 0, tmp, b - a + 1, true);
                freeBytes(tmp);
                setCaret(keep);
                return true;
            }
            default: return false;
        }
    }
    if (e.cp >= ' ' && e.cp != 127 && !readOnly) {
        char u[4];
        int n = utf8Encode(e.cp, u);
        insertText(u, n);
        return true;
    }
    return false;
}

void TextEditor::onFocus(bool f) {
    blink_ = true;
    if (!f) dragging_ = false;
    invalidate();
}

void TextEditor::onTick() {
    if (!focused()) return;
    blink_ = !blink_;
    invalidate();
}

namespace {
bool isIdStart(u8 c) { return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '_' || c >= 0x80; }
bool isId(u8 c) { return isIdStart(c) || (c >= '0' && c <= '9'); }
bool isDigit(u8 c) { return c >= '0' && c <= '9'; }

bool inList(const char* w, int n, const char* const* list) {
    for (int i = 0; list[i]; ++i) {
        const char* k = list[i];
        int j = 0;
        while (j < n && k[j] == w[j]) ++j;
        if (j == n && k[j] == 0) return true;
    }
    return false;
}

}

void highlightGeneric(const char* s, int n, u8* cls, const char* const* kw, const char* const* types,
                      const char* const* builtins, char lineComment, bool slashComments) {
    for (int i = 0; i < n; ++i) cls[i] = 0;
    int i = 0;
    while (i < n) {
        u8 c = (u8)s[i];
        if ((lineComment && c == (u8)lineComment) || (slashComments && c == '/' && i + 1 < n && s[i + 1] == '/')) {
            for (; i < n; ++i) cls[i] = 3;
            return;
        }
        if (slashComments && c == '/' && i + 1 < n && s[i + 1] == '*') {
            int j = i + 2;
            while (j + 1 < n && !(s[j] == '*' && s[j + 1] == '/')) ++j;
            j = imin(n, j + 2);
            for (; i < j; ++i) cls[i] = 3;
            continue;
        }
        if (c == '"' || c == '\'') {
            int j = i + 1;
            while (j < n && (u8)s[j] != c) { if (s[j] == '\\') ++j; ++j; }
            j = imin(n, j + 1);
            for (; i < j; ++i) cls[i] = 2;
            continue;
        }
        if (isDigit(c)) {
            int j = i;
            while (j < n && (isId((u8)s[j]) || s[j] == '.')) ++j;
            for (; i < j; ++i) cls[i] = 4;
            continue;
        }
        if (isIdStart(c)) {
            int j = i;
            while (j < n && isId((u8)s[j])) ++j;
            u8 k = 0;
            if (inList(s + i, j - i, kw)) k = 1;
            else if (types && inList(s + i, j - i, types)) k = 7;
            else if (builtins && inList(s + i, j - i, builtins)) k = 5;
            else {
                int q = j;
                while (q < n && s[q] == ' ') ++q;
                if (q < n && s[q] == '(') k = 5;
            }
            for (; i < j; ++i) cls[i] = k;
            continue;
        }
        if (c == '+' || c == '-' || c == '*' || c == '/' || c == '=' || c == '<' || c == '>' || c == '!' ||
            c == '&' || c == '|' || c == '%' || c == '^') cls[i] = 6;
        ++i;
    }
}

namespace {
const char* const YS_KW[] = { "def", "return", "if", "elif", "else", "while", "for", "in", "and", "or", "not",
                              "break", "continue", "struct", "True", "False", "None", "pass", "import", nullptr };
const char* const YS_BI[] = { "print", "input", "len", "append", "range", "str", "int", "abs", "rgb", "window",
                              "gfx_clear", "gfx_rect", "gfx_line", "gfx_text", "gfx_flush", "gfx_pixel", "sleep",
                              "ticks", "poll_event", "alloc", "free", "peek32", "poke32", "read_file", "write_file",
                              "uptime", "split", "join", "find", "replace", "upper", "lower", "strip", "startswith",
                              "endswith", "substr", "pop", "insert", "sort", "dict", "keys", "has", "remove",
                              "contains", nullptr };
const char* const C_KW[] = { "if", "else", "while", "for", "do", "return", "break", "continue", "switch", "case",
                             "default", "struct", "typedef", "sizeof", "static", "const", "extern", "enum", "union",
                             "goto", "volatile", "inline", "#include", "#define", nullptr };
const char* const C_TY[] = { "int", "char", "void", "long", "short", "unsigned", "signed", "float", "double",
                             "u8", "u16", "u32", "u64", "i8", "i16", "i32", "i64", "bool", "size_t", nullptr };
}

void highlightYScript(const char* s, int n, u8* cls) { highlightGeneric(s, n, cls, YS_KW, nullptr, YS_BI, '#', false); }
void highlightC(const char* s, int n, u8* cls) { highlightGeneric(s, n, cls, C_KW, C_TY, nullptr, 0, true); }

void TextEditor::scrollTo(int px) { sb_.pos = px; sb_.clamp(); invalidate(); }
int TextEditor::visualCount() { layout(); return nvl_; }

void setupCodePalette(TextEditor* ed) {
    bool d = themeDark();
    ed->palette[1] = d ? rgb(0xE5806E) : rgb(0xB03A2E);
    ed->palette[2] = d ? rgb(0x9FD08A) : rgb(0x3D7A2A);
    ed->palette[3] = d ? rgb(0x6E7890) : rgb(0x8A8F9C);
    ed->palette[4] = d ? rgb(0xE8B96A) : rgb(0xA86A00);
    ed->palette[5] = d ? rgb(0x7FB4F0) : rgb(0x2D63B5);
    ed->palette[6] = d ? rgb(0xC0C6D4) : rgb(0x4A5265);
    ed->palette[7] = d ? rgb(0xB79AF0) : rgb(0x6D45B8);
}
}
