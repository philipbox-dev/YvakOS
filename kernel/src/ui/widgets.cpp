#include "../ui/locale.hpp"
// ЫвакОС - реализация виджетов.
#include "widgets.hpp"
#include "bevel.hpp"
#include "skin.hpp"
#include "../drivers/keyboard.hpp"
#include "../lib/string.h"
#include "../lib/klog.hpp"

namespace yvak::ui {
using namespace keyboard;

namespace {
void scopy(char* d, const char* s, int cap) {
    int i = 0;
    if (s) for (; s[i] && i < cap - 1; ++i) d[i] = s[i];
    d[i] = 0;
}

bool isWordChar(u8 c) { return c >= 0x80 || (c >= '0' && c <= '9') || (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '_'; }
}

Color roleColor(int role) {
    const Theme& t = theme();
    switch (role) {
        case 1: return t.textDim;
        case 2: return t.textFaint;
        case 3: return t.accent;
        case 4: return t.danger;
        case 5: return t.success;
        default: return t.text;
    }
}

void Widget::invalidate() { if (form) form->invalidate(r.inset(-4)); }
bool Widget::focused() const { return form && form->focusWidget() == this && form->focused(); }
void Widget::focus() { if (form) form->setFocus(this); }

Form::Form(const char* title, int w, int h, u32 flags) : Window(title, w, h, flags) {
    setTimer(500);
}

Form::~Form() {
    for (int i = 0; i < nw_; ++i) delete widgets_[i];
}

void Form::addWidget(Widget* w) {
    // Места нет. Раньше виджет тут же удалялся, а add() всё равно отдавал указатель на
    // него: настройщик писал в освобождённую память (onChange, visible), и куча
    // портилась. На Мостехе Настройки падали, как только что-нибудь меняли. Теперь
    // виджет живёт (не нарисуется, зато ничего не портит), а в журнале видно, где тесно.
    if (nw_ >= (int)(sizeof(widgets_) / sizeof(widgets_[0]))) {
        klog::f("ui: в окне \"%s\" больше %d виджетов, лишний не показан\n", title, nw_);
        w->form = this;
        return;
    }
    w->form = this;
    widgets_[nw_++] = w;
    invalidate();
}

void Form::removeWidget(Widget* w) {
    for (int i = 0; i < nw_; ++i) {
        if (widgets_[i] != w) continue;
        for (int j = i; j + 1 < nw_; ++j) widgets_[j] = widgets_[j + 1];
        --nw_;
        if (focus_ == w) focus_ = nullptr;
        if (hover_ == w) hover_ = nullptr;
        if (capture_ == w) capture_ = nullptr;
        delete w;
        invalidate();
        return;
    }
}

void Form::setFocus(Widget* w) {
    if (focus_ == w) return;
    Widget* old = focus_;
    focus_ = w;
    if (old) { old->onFocus(false); old->invalidate(); }
    if (w) { w->onFocus(true); w->invalidate(); }
}

// Страховка от испорченного списка виджетов: лучше потерять кнопку на экране,
// чем уронить всю систему. Указатели ядра всегда в верхней половине адресов.
void Form::validate() {
    const int cap = (int)(sizeof(widgets_) / sizeof(widgets_[0]));
    if (nw_ < 0 || nw_ > cap) {
        klog::f("форма \"%s\": список виджетов испорчен (%d), чищу\n", title, nw_);
        nw_ = 0;
        focus_ = hover_ = capture_ = nullptr;
        return;
    }
    for (int i = 0; i < nw_;) {
        if ((yvak::u64)widgets_[i] >= 0xFFFF800000000000ull) { ++i; continue; }
        klog::f("форма \"%s\": виджет %d битый, убираю\n", title, i);
        if (focus_ == widgets_[i]) focus_ = nullptr;
        if (hover_ == widgets_[i]) hover_ = nullptr;
        if (capture_ == widgets_[i]) capture_ = nullptr;
        for (int j = i; j + 1 < nw_; ++j) widgets_[j] = widgets_[j + 1];
        --nw_;
    }
}

void Form::focusNext(bool back) {
    validate();
    if (nw_ <= 0) return;
    int start = -1;
    for (int i = 0; i < nw_; ++i) if (widgets_[i] == focus_) start = i;
    for (int k = 1; k <= nw_; ++k) {
        int i = back ? (start - k + nw_ * 2) % nw_ : (start + k) % nw_;
        Widget* w = widgets_[i];
        if (w->visible && w->enabled && w->focusable) { setFocus(w); return; }
    }
}

void Form::paint(Painter& p) {
    validate();
    paintContent(p);
    for (int i = 0; i < nw_; ++i) {
        Widget* w = widgets_[i];
        if (!w->visible || w->r.empty()) continue;
        if (!p.visible(w->r.inset(-4))) continue;
        Painter::State st = p.save();
        p.setAlpha(w->enabled ? 255 : 110);
        if (w->clipTop > w->r.y - 8) p.clipRect(Rect(w->r.x - 8, w->clipTop, w->r.w + 16, imax(0, w->r.bottom() + 8 - w->clipTop)));
        w->paint(p);
        p.restore(st);
    }
}

void Form::onMouse(const MouseEvent& e) {
    validate();
    Widget* target = capture_;
    if (!target) {
        for (int i = nw_ - 1; i >= 0; --i) {
            Widget* w = widgets_[i];
            if (w->visible && w->r.contains(e.x, e.y) && e.y >= w->clipTop) { target = w; break; }
        }
    }
    if (e.type == MOUSE_LEAVE) {
        if (hover_) { hover_->hovered = false; hover_->onMouse(e); hover_->invalidate(); hover_ = nullptr; }
        onMouseContent(e);
        return;
    }
    if (!capture_ && target != hover_) {
        if (hover_) {
            hover_->hovered = false;
            MouseEvent l = e; l.type = MOUSE_LEAVE;
            hover_->onMouse(l);
            hover_->invalidate();
        }
        hover_ = target;
        if (hover_) { hover_->hovered = true; hover_->invalidate(); }
    }
    if (e.type == MOUSE_WHEEL && target && target->passWheel()) target = nullptr;
    if (!target || !target->enabled) {
        if (e.type == MOUSE_DOWN) setFocus(nullptr);
        onMouseContent(e);
        return;
    }
    if (e.type == MOUSE_DOWN) {
        capture_ = target;
        if (target->focusable) setFocus(target);
        else if (focus_ && focus_ != target) setFocus(nullptr);
    }
    target->onMouse(e);
    if (e.type == MOUSE_UP && capture_ == target) {
        capture_ = nullptr;

        if (!target->r.contains(e.x, e.y)) {
            target->hovered = false;
            target->invalidate();
            hover_ = nullptr;
        }
    }
}

bool Form::onKey(const KeyEvent& e) {
    validate();
    if (focus_ && focus_->visible && focus_->enabled && focus_->onKey(e)) return true;
    if (!e.down) return onKeyContent(e);
    if (e.key == K_TAB && !(e.mods & (M_CTRL | M_ALT))) { focusNext(e.mods & M_SHIFT); return true; }
    if (onKeyContent(e)) return true;

    if ((e.key == K_LEFT || e.key == K_RIGHT || e.key == K_UP || e.key == K_DOWN) && (!focus_ || focus_->isButton()))
        if (focusButton(e.key == K_LEFT || e.key == K_UP)) return true;
    if (e.key == K_ENTER) { onAccept(); return true; }
    if (e.key == K_ESC) { onEscape(); return true; }
    return false;
}

bool Form::focusButton(bool back) {
    validate();
    auto before = [](const Widget* a, const Widget* b) {
        if (a->r.y + a->r.h / 2 < b->r.y) return true;
        if (b->r.y + b->r.h / 2 < a->r.y) return false;
        return a->r.x < b->r.x;
    };
    Widget* cur = focus_ && focus_->isButton() ? focus_ : nullptr;
    Widget* best = nullptr;
    for (int i = 0; i < nw_; ++i) {
        Widget* w = widgets_[i];
        if (w == cur || !w->isButton() || !w->visible || !w->enabled) continue;
        if (cur && (back ? !before(w, cur) : !before(cur, w))) continue;
        if (!best || (back ? before(best, w) : before(w, best))) best = w;
    }
    if (!best && cur) {
        for (int i = 0; i < nw_; ++i) {
            Widget* w = widgets_[i];
            if (!w->isButton() || !w->visible || !w->enabled) continue;
            if (!best || (back ? before(best, w) : before(w, best))) best = w;
        }
    }
    if (!best) return false;
    setFocus(best);
    return true;
}

void Form::onFocus(bool f) {
    if (focus_) { focus_->onFocus(f); focus_->invalidate(); }
}

void Form::onTimer() {
    validate();
    u64 now = wm::nowMs();
    if (now - lastTick_ < 500) return;
    lastTick_ = now;
    for (int i = 0; i < nw_; ++i) if (widgets_[i]->visible) widgets_[i]->onTick();
}

int Form::cursorAt(int x, int y) {
    validate();
    Widget* t = capture_;
    if (!t) for (int i = nw_ - 1; i >= 0; --i) {
        Widget* w = widgets_[i];
        if (w->visible && w->r.contains(x, y)) { t = w; break; }
    }
    return t && t->enabled ? t->cursor(x, y) : CUR_ARROW;
}

Label::Label(const char* t, const Face* f, int a) : font(f), align(a) { scopy(text, locale::tr(t), sizeof(text)); }
void Label::setText(const char* t) { scopy(text, locale::tr(t), sizeof(text)); invalidate(); }
void Label::paint(Painter& p) {
    const Face* f = font ? font : fonts().body;
    if (wrap) p.textWrap(r, text, f, roleColor(role));
    else p.textIn(r, text, f, roleColor(role), align | AL_ELLIPSIS);
}

Button::Button(const char* t, ButtonKind k, const char* ic) : kind(k) {
    scopy(text, locale::tr(t), sizeof(text));
    scopy(icon, ic, sizeof(icon));
    focusable = true;
}

void Button::setText(const char* t) { scopy(text, locale::tr(t), sizeof(text)); invalidate(); }

void Button::paint(Painter& p) {
    const Theme& t = theme();
    bool prs = pressed && hovered;
    bool flat = kind == BTN_GHOST || kind == BTN_ICON;
    Color bg = t.card, fg = t.text;
    switch (kind) {
        case BTN_PRIMARY: bg = hovered ? t.accentHover : t.accent; fg = t.onAccent; break;
        case BTN_DANGER:  bg = hovered ? mix(t.danger, rgb(0xFFFFFF), 24) : t.danger; fg = rgb(0xFFFFFF); break;
        case BTN_SECONDARY: bg = hovered ? t.hover : t.card; break;
        default: bg = checked ? t.selected : (hovered ? t.hover : 0); break;
    }
    if (customBg >> 24) bg = hovered ? mix(customBg, t.dark ? rgb(0xFFFFFF) : rgb(0x000000), 22) : customBg;
    if (customFg >> 24) fg = customFg;
    Rect b = r;
    int so = t.shadowBtn;
    if (t.bevel) {
        // 95-й: кнопка всегда выпуклая, плоские тоже, иначе их не отличить от текста.
        Color face = (kind == BTN_DANGER || (customBg >> 24)) ? bg : t.window;
        if (kind == BTN_PRIMARY && !(customFg >> 24)) fg = t.text;
        if (!flat || checked || hovered) b = bevel::button(p, r, face, prs || checked, t);
        // Кнопка по умолчанию в 95-м обведена чёрным.
        if (kind == BTN_PRIMARY) p.strokeRound(r.inset(-1), 0, 1, t.ink);
    } else if (t.skin) {
        skin::ButtonFace face = flat ? skin::BF_FLAT : kind == BTN_PRIMARY ? skin::BF_PRIMARY : kind == BTN_DANGER ? skin::BF_DANGER : skin::BF_NORMAL;
        Color c = skin::button(p, r, face, { hovered, prs, focused() && kind != BTN_ICON, checked, true }, customBg);
        if (!(customFg >> 24)) fg = c;
    } else if (t.flat) {
        if (kind == BTN_PRIMARY || kind == BTN_DANGER || kind == BTN_SECONDARY) { p.fillRound(b, 4, bg); if (kind == BTN_SECONDARY) p.strokeRound(b, 4, 1, t.border); }
        else if (checked || hovered) p.fillRound(b, 4, bg);
    } else if (flat) {
        if (checked || hovered) {
            if (prs) b = b.offset(1, 1);
            p.fillRound(b, RADIUS_S, bg);
            p.strokeRound(b, RADIUS_S, 2, t.ink);
        }
    } else {
        if (prs) b = b.offset(so, so);
        else p.fillRound(r.offset(so, so), RADIUS_S, t.hardShadow);
        p.fillRound(b, RADIUS_S, bg);
        p.strokeRound(b, RADIUS_S, 2, t.ink);
    }
    if (focused() && kind != BTN_ICON && !t.skin) {
        if (t.bevel) p.strokeRound(r.inset(4), 0, 1, t.ink);
        else p.strokeRound(b.inset(-4), RADIUS_S + 4, 2, t.accent);
    }
    const Face* f = font ? font : fonts().bold;
    int tw = text[0] ? textWidth(f, text) : 0;
    int iw = icon[0] ? iconSize : 0;
    int gap = (tw && iw) ? 8 : 0;
    int total = tw + iw + gap;
    int x = (align == AL_LEFT) ? b.x + 12 : b.x + (b.w - total) / 2;
    if (iw) {
        bool tile = icon[0] == 'a' && icon[1] == 'p' && icon[2] == 'p' && icon[3] == '-';
        p.icon(icon, iconSize, x, b.y + (b.h - iconSize) / 2, tile ? 0xFFFFFFFF : fg);
        x += iw + gap;
    }
    if (tw) p.textIn(Rect(x, b.y, b.right() - x, b.h), text, f, fg, AL_LEFT | AL_VCENTER | AL_ELLIPSIS);
}

void Button::onMouse(const MouseEvent& e) {
    if (e.type == MOUSE_DOWN && e.button == BTN_LEFT) { pressed = true; invalidate(); }
    else if (e.type == MOUSE_MOVE) { if (pressed) invalidate(); }
    else if (e.type == MOUSE_UP && e.button == BTN_LEFT) {
        bool fire = pressed && r.contains(e.x, e.y);
        pressed = false;
        invalidate();
        if (fire && onClick) onClick();
    } else if (e.type == MOUSE_LEAVE) invalidate();
}

bool Button::onKey(const KeyEvent& e) {
    if (e.down && (e.key == K_ENTER || e.key == ' ')) { if (onClick) onClick(); return true; }
    return false;
}

TextField::TextField(const char* ph) {
    buf[0] = 0;
    scopy(placeholder, locale::tr(ph), sizeof(placeholder));
    icon[0] = 0;
    focusable = true;
}

void TextField::setText(const char* t) {
    scopy(buf, t, sizeof(buf));
    len = (int)strlen(buf);
    caret_ = anchor_ = len;
    scroll_ = 0;
    invalidate();
}

void TextField::selectAll() { anchor_ = 0; caret_ = len; invalidate(); }
void TextField::selectStem() {
    int dot = len;
    for (int i = 1; i < len; ++i) if (buf[i] == '.') dot = i;
    anchor_ = 0; caret_ = dot; invalidate();
}

int TextField::textX() const { return r.x + 12 + (icon[0] ? 24 : 0); }

void TextField::changed() { invalidate(); if (onChange) onChange(); }

void TextField::eraseSel() {
    if (!hasSel()) return;
    int a = imin(caret_, anchor_), b = imax(caret_, anchor_);
    memmove(buf + a, buf + b, (u64)(len - b + 1));
    len -= b - a;
    caret_ = anchor_ = a;
}

void TextField::insert(const char* s, int n) {
    eraseSel();

    for (int i = 0; i < n; ++i) {
        if (len + 1 >= (int)sizeof(buf)) break;
        char c = s[i];
        if (c == '\n' || c == '\r' || c == '\t') c = ' ';
        memmove(buf + caret_ + 1, buf + caret_, (u64)(len - caret_ + 1));
        buf[caret_] = c;
        ++caret_; ++len;
    }
    anchor_ = caret_;
}

void TextField::ensureVisible() {
    const Face* f = font ? font : fonts().body;
    int avail = r.w - (textX() - r.x) - 12;
    int cx = password ? caret_ * 8 : textWidth(f, buf, caret_);
    if (cx - scroll_ > avail) scroll_ = cx - avail;
    if (cx - scroll_ < 0) scroll_ = cx;
    if (scroll_ < 0) scroll_ = 0;
}

void TextField::paint(Painter& p) {
    const Theme& t = theme();
    const Face* f = font ? font : fonts().body;
    bool foc = focused();

    if (t.bevel) {
        p.fill(r, t.card);
        bevel::sunken(p, r, t);
    } else if (t.skin) {
        skin::field(p, r, { hovered, false, foc, false, true });
    } else if (t.flat) {
        p.fillRound(r, 4, t.card);
        p.strokeRound(r, 4, 1, foc ? t.accent : t.border);
    } else {
        if (foc) p.fillRound(r.offset(3, 3), RADIUS_S, t.accent);
        p.fillRound(r, RADIUS_S, t.dark ? t.card : rgb(0xFFFFFF));
        p.strokeRound(r, RADIUS_S, 2, (hovered || foc) ? t.ink : withAlpha(t.ink, 170));
    }
    if (icon[0]) p.icon(icon, 16, r.x + 12, r.y + (r.h - 16) / 2, t.textDim);
    int tx = textX();
    Rect inner(tx, r.y, r.right() - 10 - tx, r.h);
    Painter::State st = p.save();
    p.clipRect(inner);
    int lh = lineHeight(f);
    int ty = r.y + (r.h - lh) / 2;
    if (!len && !foc) p.text(tx, ty, placeholder, f, t.textFaint);
    else if (!len) p.text(tx, ty, placeholder, f, t.textFaint);
    const char* shown = buf;
    char masked[512];
    int slen = len;
    if (password) {
        int k = 0;
        for (int i = 0; i < len && k < 500;) { i = utf8Next(buf, len, i); masked[k++] = '*'; }
        masked[k] = 0; shown = masked; slen = k;
    }
    auto xAt = [&](int off) -> int {
        if (password) { int k = 0; for (int i = 0; i < off;) { i = utf8Next(buf, len, i); ++k; } return textWidth(f, masked, k); }
        return textWidth(f, buf, off);
    };
    if (hasSel() && foc) {
        int a = imin(caret_, anchor_), b = imax(caret_, anchor_);
        int x0 = tx - scroll_ + xAt(a), x1 = tx - scroll_ + xAt(b);
        p.fill(Rect(x0, ty + 1, x1 - x0, lh - 2), t.selText);
    }
    if (len) p.text(tx - scroll_, ty, shown, f, t.text, slen);
    if (foc && blink_ && !readOnly) {
        int cx = tx - scroll_ + xAt(caret_);
        p.fill(Rect(cx, ty + 2, 1, lh - 4), t.text);
    }
    p.restore(st);
}

void TextField::onMouse(const MouseEvent& e) {
    const Face* f = font ? font : fonts().body;
    auto offAt = [&](int x) -> int {
        if (password) {
            int k = 0, w = textWidth(f, "*");
            int target = (x - textX() + scroll_ + w / 2) / imax(1, w);
            int i = 0;
            while (i < len && k < target) { i = utf8Next(buf, len, i); ++k; }
            return i;
        }
        return hitTest(f, buf, len, x - textX() + scroll_);
    };
    if (e.type == MOUSE_DOWN && e.button == BTN_LEFT) {
        // Экранной клавиатуре - только касание самого поля. Раньше хватало фокуса, и
        // пуск, ставящий курсор в поиск сам, на панели открывался вместе с клавиатурой.
        wm::textFocused();
        int o = offAt(e.x);
        if (e.clicks >= 2) {
            if (e.clicks >= 3) { anchor_ = 0; caret_ = len; }
            else {
                int a = o, b = o;
                while (a > 0 && isWordChar((u8)buf[a - 1])) --a;
                while (b < len && isWordChar((u8)buf[b])) ++b;
                anchor_ = a; caret_ = b;
            }
        } else {
            caret_ = o;
            if (!(e.mods & M_SHIFT)) anchor_ = o;
            dragging_ = true;
        }
        blink_ = true;
        invalidate();
    } else if (e.type == MOUSE_MOVE && dragging_ && (e.buttons & BTN_LEFT)) {
        caret_ = offAt(e.x);
        ensureVisible();
        invalidate();
    } else if (e.type == MOUSE_UP) {
        dragging_ = false;
    } else if (e.type == MOUSE_DOWN && e.button == BTN_RIGHT) {
        Point sp = form->toScreen(e.x, e.y);
        static const MenuItem items[] = {
            { "Вырезать", "scissors", "Ctrl+X", 1, false, false },
            { "Копировать", "copy", "Ctrl+C", 2, false, false },
            { "Вставить", "clipboard-paste", "Ctrl+V", 3, false, false },
            { nullptr, nullptr, nullptr, 0, false, false },
            { "Выделить всё", nullptr, "Ctrl+A", 4, false, false },
        };
        TextField* self = this;
        showMenu(form, sp.x, sp.y, items, 5, [self](int id) {
            KeyEvent k{ 0, 0, M_CTRL, true };
            k.key = id == 1 ? 'x' : id == 2 ? 'c' : id == 3 ? 'v' : 'a';
            self->onKey(k);
        });
    }
}

bool TextField::onKey(const KeyEvent& e) {
    if (onKeyHook && onKeyHook(e)) return true;
    if (!e.down) return false;
    bool shift = e.mods & M_SHIFT, ctrl = e.mods & M_CTRL;
    blink_ = true;
    auto move = [&](int to) { caret_ = iclamp(to, 0, len); if (!shift) anchor_ = caret_; ensureVisible(); invalidate(); };
    auto wordLeft = [&]() { int i = caret_; while (i > 0 && !isWordChar((u8)buf[i - 1])) --i; while (i > 0 && isWordChar((u8)buf[i - 1])) --i; return i; };
    auto wordRight = [&]() { int i = caret_; while (i < len && !isWordChar((u8)buf[i])) ++i; while (i < len && isWordChar((u8)buf[i])) ++i; return i; };
    switch (e.key) {
        case K_LEFT:
            if (hasSel() && !shift) { move(imin(caret_, anchor_)); return true; }
            move(ctrl ? wordLeft() : utf8Prev(buf, caret_)); return true;
        case K_RIGHT:
            if (hasSel() && !shift) { move(imax(caret_, anchor_)); return true; }
            move(ctrl ? wordRight() : utf8Next(buf, len, caret_)); return true;
        case K_HOME: move(0); return true;
        case K_END: move(len); return true;
        case K_BACKSPACE:
            if (readOnly) return true;
            if (hasSel()) eraseSel();
            else if (caret_ > 0) { anchor_ = ctrl ? wordLeft() : utf8Prev(buf, caret_); eraseSel(); }
            ensureVisible(); changed(); return true;
        case K_DELETE:
            if (readOnly) return true;
            if (hasSel()) eraseSel();
            else if (caret_ < len) { anchor_ = ctrl ? wordRight() : utf8Next(buf, len, caret_); eraseSel(); }
            ensureVisible(); changed(); return true;
        case K_ENTER:
            if (onEnter) { onEnter(); return true; }
            return false;
        default: break;
    }
    if (ctrl && !(e.mods & M_ALT)) {
        int a = imin(caret_, anchor_), b = imax(caret_, anchor_);
        switch (e.key) {
            case 'a': selectAll(); return true;
            case 'c': if (b > a && !password) clipboard::set(buf + a, b - a); return true;
            case 'x':
                if (b > a && !password && !readOnly) { clipboard::set(buf + a, b - a); eraseSel(); ensureVisible(); changed(); }
                return true;
            case 'v':
                if (!readOnly && !clipboard::empty()) { insert(clipboard::get(), clipboard::length()); ensureVisible(); changed(); }
                return true;
            default: return false;
        }
    }
    if (e.cp >= ' ' && e.cp != 127 && !readOnly) {
        char u[4];
        int n = utf8Encode(e.cp, u);
        insert(u, n);
        ensureVisible();
        changed();
        return true;
    }
    return false;
}

void TextField::onFocus(bool f) {
    blink_ = true;
    if (!f) { anchor_ = caret_; dragging_ = false; }
    invalidate();
}

void TextField::onTick() {
    if (!focused()) { if (!blink_) { blink_ = true; invalidate(); } return; }
    blink_ = !blink_;
    invalidate();
}

CheckBox::CheckBox(const char* t, bool o) : on(o) { scopy(text, locale::tr(t), sizeof(text)); focusable = true; }

void CheckBox::paint(Painter& p) {
    const Theme& t = theme();
    Rect box(r.x, r.y + (r.h - 22) / 2, 22, 22);
    if (t.bevel) {
        // Белый колодец и чёрная галка, без заливки акцентом.
        p.fill(box, t.card);
        bevel::sunken(p, box, t);
        if (on) {
            p.line(box.x + 5.5f, box.y + 11.5f, box.x + 9.5f, box.y + 15.5f, 2.6f, t.text);
            p.line(box.x + 9.5f, box.y + 15.5f, box.x + 16.5f, box.y + 6.5f, 2.6f, t.text);
        }
    } else if (t.skin) {
        skin::check(p, box, { hovered, false, focused(), on, true });
    } else {
        if (on) p.fillRound(box.offset(2, 2), 5, t.hardShadow);
        p.fillRound(box, 5, on ? t.accent : (hovered ? t.hover : t.card));
        p.strokeRound(box, 5, 2, t.ink);
        if (on) {
            p.line(box.x + 5.5f, box.y + 11.5f, box.x + 9.5f, box.y + 15.5f, 2.6f, t.onAccent);
            p.line(box.x + 9.5f, box.y + 15.5f, box.x + 16.5f, box.y + 6.5f, 2.6f, t.onAccent);
        }
    }
    if (focused() && !t.skin) p.strokeRound(box.inset(-4), 8, 2, t.accent);
    p.textIn(Rect(box.right() + 10, r.y, r.w - 32, r.h), text, fonts().body, t.text, AL_LEFT | AL_VCENTER | AL_ELLIPSIS);
}

void CheckBox::onMouse(const MouseEvent& e) {
    if (e.type == MOUSE_UP && e.button == BTN_LEFT && r.contains(e.x, e.y)) {
        on = !on; invalidate(); if (onChange) onChange();
    }
}

bool CheckBox::onKey(const KeyEvent& e) {
    if (e.down && e.key == ' ') { on = !on; invalidate(); if (onChange) onChange(); return true; }
    return false;
}

Switch::Switch(bool o) : on(o) { focusable = true; }

void Switch::paint(Painter& p) {
    const Theme& t = theme();
    Rect tr(r.x, r.y + (r.h - 26) / 2, 48, 26);
    if (t.skin) { skin::toggle(p, tr, { hovered, false, focused(), on, true }); return; }
    p.fillRound(tr.offset(2, 2), 13, t.hardShadow);
    p.fillRound(tr, 13, on ? t.accent : (hovered ? t.hover : t.card));
    p.strokeRound(tr, 13, 2, t.ink);
    float cx = on ? tr.right() - 13.0f : tr.x + 13.0f;
    p.fillCircle(cx, tr.y + 13.0f, 7.5f, on ? rgb(0xFFFFFF) : t.ink);
    p.strokeCircle(cx, tr.y + 13.0f, 7.5f, 2, t.ink);
    if (focused()) p.strokeRound(tr.inset(-4), 16, 2, t.accent);
}

void Switch::onMouse(const MouseEvent& e) {
    if (e.type == MOUSE_UP && e.button == BTN_LEFT && r.contains(e.x, e.y)) {
        on = !on; invalidate(); if (onChange) onChange();
    }
}

bool Switch::onKey(const KeyEvent& e) {
    if (e.down && (e.key == ' ' || e.key == K_ENTER)) { on = !on; invalidate(); if (onChange) onChange(); return true; }
    return false;
}

Slider::Slider(int mn, int mx, int v) : minV(mn), maxV(mx), value(v) { focusable = true; }

void Slider::paint(Painter& p) {
    const Theme& t = theme();
    int cy = r.y + r.h / 2;
    Rect track(r.x + 10, cy - 4, r.w - 20, 8);
    int span = imax(1, maxV - minV);
    int kx = track.x + (int)((i64)(value - minV) * track.w / span);
    if (t.skin) { skin::slider(p, track, kx, { hovered, drag_, focused(), false, true }); return; }
    p.fillRound(track, 4, t.card);
    if (kx > track.x) p.fillRound(Rect(track.x, track.y, kx - track.x + 4, 8), 4, t.accent);
    p.strokeRound(track, 4, 2, t.ink);
    Rect knob(kx - 9, cy - 11, 18, 22);
    p.fillRound(knob.offset(2, 2), 5, t.hardShadow);
    p.fillRound(knob, 5, (drag_ || hovered) ? t.accent : t.card);
    p.strokeRound(knob, 5, 2, t.ink);
}

void Slider::setFromX(int x) {
    int tx = r.x + 8, tw = imax(1, r.w - 16);
    int v = minV + (int)((i64)(x - tx) * (maxV - minV) + tw / 2) / tw;
    v = iclamp(v, minV, maxV);
    if (v != value) { value = v; invalidate(); if (onChange) onChange(); }
}

void Slider::onMouse(const MouseEvent& e) {
    if (e.type == MOUSE_DOWN && e.button == BTN_LEFT) { drag_ = true; setFromX(e.x); }
    else if (e.type == MOUSE_MOVE && drag_) setFromX(e.x);
    else if (e.type == MOUSE_UP) { drag_ = false; invalidate(); }
    else if (e.type == MOUSE_WHEEL) {
        int step = imax(1, (maxV - minV) / 20);
        int v = iclamp(value + (e.wheel > 0 ? step : -step), minV, maxV);
        if (v != value) { value = v; invalidate(); if (onChange) onChange(); }
    }
}

bool Slider::onKey(const KeyEvent& e) {
    if (!e.down) return false;
    int step = imax(1, (maxV - minV) / 20);
    int v = value;
    if (e.key == K_LEFT || e.key == K_DOWN) v -= step;
    else if (e.key == K_RIGHT || e.key == K_UP) v += step;
    else if (e.key == K_HOME) v = minV;
    else if (e.key == K_END) v = maxV;
    else return false;
    v = iclamp(v, minV, maxV);
    if (v != value) { value = v; invalidate(); if (onChange) onChange(); }
    return true;
}

void ProgressBar::paint(Painter& p) {
    const Theme& t = theme();
    if (t.bevel) {
        // Прогресс из кирпичиков, как при копировании файлов в 95-м.
        Rect well(r.x, r.y + (r.h - 20) / 2, r.w, 20);
        p.fill(well, t.window);
        bevel::sunken(p, well, t);
        Rect in = well.inset(3);
        int fillW = maxV > 0 ? (int)((i64)in.w * iclamp(value, 0, maxV) / maxV) : 0;
        constexpr int BRICK = 10, GAP = 2;
        for (int x = 0; x + BRICK <= fillW + BRICK / 2 && x < in.w; x += BRICK + GAP)
            p.fill(Rect(in.x + x, in.y, imin(BRICK, in.w - x), in.h), t.accent);
        return;
    }
    if (t.skin) { skin::progress(p, r, maxV > 0 ? (int)((i64)r.w * iclamp(value, 0, maxV) / maxV) : 0, wm::nowMs()); return; }
    Rect tr(r.x, r.y + (r.h - 12) / 2, r.w, 12);
    p.fillRound(tr, 6, t.card);
    int w = maxV > 0 ? (int)((i64)tr.w * iclamp(value, 0, maxV) / maxV) : 0;
    if (w > 0) p.fillRound(Rect(tr.x, tr.y, imax(12, w), 12), 6, t.accent);
    p.strokeRound(tr, 6, 2, t.ink);
}

Rect ScrollBar::thumb() const {
    if (!needed()) return Rect();
    int th = imax(28, (int)((i64)track.h * view / imax(1, content)));
    int range = imax(1, content - view);
    int ty = track.y + (int)((i64)(track.h - th) * pos / range);
    return Rect(track.x, ty, track.w, th);
}

void ScrollBar::paint(Painter& p) const {
    if (!needed()) return;
    const Theme& t = theme();
    Rect th = thumb();
    if (t.bevel) {
        // Полоса прокрутки 95-го: клетчатый жёлоб и выпуклый бегунок во всю ширину.
        constexpr int SW = 16;
        Rect gutter(track.right() - SW, track.y, SW, track.h);
        p.fill(gutter, mix(t.window, rgb(0xFFFFFF), 120));
        Rect knob(gutter.x, th.y, SW, th.h);
        bevel::button(p, knob, t.window, drag, t);
        return;
    }
    if (t.skin) { skin::scrollThumb(p, th, hover || drag); return; }
    int w = (hover || drag) ? 8 : 6;
    Rect r(track.right() - w - 2, th.y + 2, w, th.h - 4);
    p.fillRound(r, w / 2.0f, t.flat ? withAlpha(t.scroll, hover || drag ? 220 : 130) : (hover || drag) ? t.accent : withAlpha(t.ink, 150));
    if (hover || drag) p.strokeRound(r, w / 2.0f, 1.5f, t.ink);
}

void ScrollBar::clamp() {
    int mx = imax(0, content - view);
    pos = iclamp(pos, 0, mx);
}

bool ScrollBar::mouse(const MouseEvent& e) {
    if (!needed()) { hover = false; return false; }
    bool inTrack = track.contains(e.x, e.y);
    if (e.type == MOUSE_MOVE) {
        if (drag) {
            Rect th = thumb();
            int range = imax(1, track.h - th.h);
            pos = (int)((i64)(e.y - dragOff - track.y) * (content - view) / range);
            clamp();
            return true;
        }
        hover = inTrack;
        return false;
    }
    if (e.type == MOUSE_DOWN && e.button == BTN_LEFT && inTrack) {
        Rect th = thumb();
        if (th.contains(e.x, e.y)) { drag = true; dragOff = e.y - th.y; }
        else { pos += (e.y < th.y ? -view : view); clamp(); }
        return true;
    }
    if (e.type == MOUSE_UP && drag) { drag = false; return true; }
    if (e.type == MOUSE_LEAVE) { hover = false; drag = false; }
    return false;
}

// Пустое место в окне: значок в мягком круге цвета акцента, заголовок, подсказка.
void paintEmptyState(Painter& p, Rect r, const char* icon, const char* title, const char* sub) {
    const Theme& t = theme();
    int total = 72 + 16 + 26 + (sub && sub[0] ? 24 : 0);
    int y = r.y + (r.h - total) / 2;
    int cx = r.x + r.w / 2;
    p.fillCircle(cx, y + 36, 36, mix(t.window, t.accent, t.dark ? 50 : 32));
    p.iconCentered(icon, 32, Rect(cx - 36, y, 72, 72), t.accent);
    p.textIn(Rect(r.x, y + 88, r.w, 26), title, fonts().sub, t.text, AL_CENTER | AL_VCENTER);
    if (sub && sub[0]) p.textIn(Rect(r.x + 24, y + 114, r.w - 48, 22), sub, fonts().small, t.textDim, AL_CENTER | AL_VCENTER);
}

ListView::ListView() { focusable = true; scopy(emptyText, "Пусто", sizeof(emptyText)); }

void ListView::sync() {
    int n = count ? count() : 0;
    sb_.track = Rect(r.right() - 10, r.y + headerH, 10, r.h - headerH);
    sb_.content = n * rowH;
    sb_.view = r.h - headerH;
    sb_.clamp();
}

int ListView::rowAt(int y) const {
    if (y < r.y + headerH) return -1;
    int i = (y - r.y - headerH + sb_.pos) / rowH;
    int n = count ? count() : 0;
    return (i >= 0 && i < n) ? i : -1;
}

// Подпись пустого списка лежит в буфере виджета, а не в константах ядра.
static const char* emptyLabel(const char* s) { return locale::english ? locale::lookup(s) : s; }

void ListView::paint(Painter& p) {
    sync();
    const Theme& t = theme();
    int n = count ? count() : 0;
    Painter::State st = p.save();
    if (headerH && paintHeader) {
        Painter::State s2 = p.save();
        p.clipRect(Rect(r.x, r.y, r.w, headerH));
        paintHeader(p, Rect(r.x, r.y, r.w, headerH));
        p.restore(s2);
    }
    Rect body(r.x, r.y + headerH, r.w, r.h - headerH);
    p.clipRect(body);
    int first = sb_.pos / rowH;
    int y = body.y - (sb_.pos % rowH);
    for (int i = first; i < n && y < body.bottom(); ++i, y += rowH) {
        Rect row(r.x, y, r.w - (sb_.needed() ? 8 : 0), rowH);
        bool sel = i == selected, hov = i == hoverRow;
        if (paintRow) paintRow(p, i, row, sel, hov);
    }
    if (!n && emptyHint && emptyIcon[0]) paintEmptyState(p, body, emptyIcon, emptyLabel(emptyText), emptyLabel(emptySub));
    else if (!n && emptyHint) p.textIn(body, emptyLabel(emptyText), fonts().body, t.textFaint, AL_CENTER | AL_VCENTER);
    p.restore(st);
    sb_.paint(p);
}

void ListView::select(int i, bool notify) {
    int n = count ? count() : 0;
    if (n == 0) { selected = -1; invalidate(); return; }
    i = iclamp(i, 0, n - 1);
    if (i == selected) return;
    selected = i;
    ensureVisible(i);
    invalidate();
    if (notify && onSelect) onSelect(i);
}

void ListView::ensureVisible(int i) {
    sync();
    int top = i * rowH, bot = top + rowH;
    if (top < sb_.pos) sb_.pos = top;
    else if (bot > sb_.pos + sb_.view) sb_.pos = bot - sb_.view;
    sb_.clamp();
}

void ListView::onMouse(const MouseEvent& e) {
    sync();
    if (sb_.mouse(e)) { invalidate(); return; }
    if (e.type == MOUSE_WHEEL) {
        sb_.pos -= e.wheel * rowH * 3;
        sb_.clamp();
        hoverRow = rowAt(e.y);
        invalidate();
        return;
    }
    if (e.type == MOUSE_LEAVE) { if (hoverRow != -1) { hoverRow = -1; invalidate(); } return; }
    if (headerH && e.y < r.y + headerH) {
        if (e.type == MOUSE_DOWN && e.button == BTN_LEFT && onHeaderClick) onHeaderClick(e.x - r.x);
        return;
    }
    int row = rowAt(e.y);
    if (e.type == MOUSE_MOVE) {
        if (dragRow_ >= 0 && (e.buttons & BTN_LEFT) && onDragStart) {
            int dx = e.x - dragX_, dy = e.y - dragY_;
            if (dx * dx + dy * dy > 36) { int r0 = dragRow_; dragRow_ = -1; onDragStart(r0); return; }
        }
        if (row != hoverRow) { hoverRow = row; invalidate(); }
        return;
    }
    if (e.type == MOUSE_UP) { int was = dragRow_; dragRow_ = -1; if (was >= 0 && onRelease) onRelease(was); return; }
    if (e.type == MOUSE_DOWN) {
        if ((e.button == BTN_LEFT || e.button == BTN_RIGHT) && onPress) onPress(row, e.button);
        inPress = true;
        if (e.button == BTN_LEFT && row >= 0) { dragRow_ = row; dragX_ = e.x; dragY_ = e.y; }
        if (e.button == BTN_LEFT || e.button == BTN_RIGHT) {
            if (row >= 0) select(row);
            else if (e.button == BTN_LEFT) { selected = -1; invalidate(); if (onSelect) onSelect(-1); }
        }
        inPress = false;
        if (e.button == BTN_LEFT && e.clicks == 2 && row >= 0 && onActivate) onActivate(row);
        if (e.button == BTN_RIGHT && onContext) {
            Point sp = form->toScreen(e.x, e.y);
            onContext(row, sp.x, sp.y);
        }
    }
}

bool ListView::onKey(const KeyEvent& e) {
    if (onKeyExtra && onKeyExtra(e)) return true;
    if (!e.down) return false;
    int n = count ? count() : 0;
    int page = imax(1, (r.h - headerH) / rowH - 1);
    switch (e.key) {
        case K_UP: select(selected <= 0 ? 0 : selected - 1); return true;
        case K_DOWN: select(selected < 0 ? 0 : selected + 1); return true;
        case K_PGUP: select(selected - page); return true;
        case K_PGDN: select(selected + page); return true;
        case K_HOME: select(0); return true;
        case K_END: select(n - 1); return true;
        case K_ENTER: if (selected >= 0 && onActivate) { onActivate(selected); return true; } return false;
        case K_MENU:
            if (onContext) {
                Point sp = form->toScreen(r.x + 40, r.y + headerH + (selected - sb_.pos / rowH) * rowH + rowH / 2);
                onContext(selected, sp.x, sp.y);
            }
            return true;
        default: return false;
    }
}

NavList::NavList() { focusable = true; }

int NavList::add(const char* text, const char* ic, bool header) {
    if (n >= MAX) return -1;
    Item& it = items[n];
    scopy(it.text, locale::tr(text), sizeof(it.text));
    scopy(it.icon, ic, sizeof(it.icon));
    it.header = header;
    it.badge[0] = 0;
    return n++;
}

void NavList::syncBar() {
    sb_.track = Rect(r.right() - 9, r.y + 2, 9, r.h - 4);
    sb_.content = n * itemH; sb_.view = r.h; sb_.pos = scroll;
    sb_.clamp();
    scroll = sb_.pos;
}

void NavList::paint(Painter& p) {
    syncBar();
    const Theme& t = theme();
    const Fonts& F = fonts();
    Painter::State st = p.save();
    p.clipRect(r);
    int y = r.y - scroll;
    for (int i = 0; i < n; ++i) {
        Item& it = items[i];
        if (it.header) {
            p.textIn(Rect(r.x + 14, y + 8, r.w - 20, itemH - 8), it.text, F.bold, t.textDim, AL_LEFT | AL_VCENTER);
            y += itemH;
            continue;
        }
        Rect row(r.x + 6, y + 2, r.w - (sb_.needed() ? 18 : 12), itemH - 4);
        if (t.skin) {
            skin::row(p, row, { i == hoverIdx, false, false, i == selected, true });
        } else if (i == selected) {
            p.fillRound(row.offset(3, 3), RADIUS_S, t.hardShadow);
            p.fillRound(row, RADIUS_S, t.accent);
            p.strokeRound(row, RADIUS_S, 2, t.ink);
        } else if (i == hoverIdx) {
            p.fillRound(row, RADIUS_S, t.hover);
            p.strokeRound(row, RADIUS_S, 2, withAlpha(t.ink, 70));
        }
        int x = row.x + 14;
        bool inverse = i == selected && !t.skin;
        Color fgc = inverse ? t.onAccent : t.text;
        if (it.icon[0]) { p.icon(it.icon, 16, x, row.y + (row.h - 16) / 2, inverse ? t.onAccent : i == selected ? t.accent : t.textDim); x += 28; }
        int right = row.right() - 10;
        if (it.badge[0]) {
            int bw = imax(20, textWidth(F.caption, it.badge) + 12);
            Rect b(right - bw, row.y + (row.h - 20) / 2, bw, 20);
            p.fillRound(b, 10, t.accentSoft);
            p.textIn(b, it.badge, F.caption, t.text, AL_CENTER | AL_VCENTER);
            right = b.x - 6;
        }
        p.textIn(Rect(x, row.y, right - x, row.h), it.text, i == selected ? F.bold : F.bodyMed, fgc, AL_LEFT | AL_VCENTER | AL_ELLIPSIS);
        y += itemH;
    }
    sb_.paint(p);
    p.restore(st);
}

void NavList::onMouse(const MouseEvent& e) {
    syncBar();
    bool was = sb_.hover;
    if (sb_.mouse(e)) { scroll = sb_.pos; invalidate(); return; }
    if (was != sb_.hover) invalidate();
    int idx = (e.y - r.y + scroll) / itemH;
    if (idx < 0 || idx >= n || items[idx].header) idx = -1;
    if (e.type == MOUSE_MOVE || e.type == MOUSE_LEAVE) {
        int h = e.type == MOUSE_LEAVE ? -1 : idx;
        if (h != hoverIdx) { hoverIdx = h; invalidate(); }
    } else if (e.type == MOUSE_DOWN && e.button == BTN_LEFT && idx >= 0) {
        if (idx != selected) { selected = idx; invalidate(); if (onSelect) onSelect(idx); }
    } else if (e.type == MOUSE_DOWN && (e.button == BTN_RIGHT || e.button == BTN_MIDDLE) && idx >= 0) {
        if (onButton) onButton(idx, e.button, e.x, e.y);
    } else if (e.type == MOUSE_WHEEL) {
        int total = n * itemH;
        scroll = iclamp(scroll - e.wheel * itemH, 0, imax(0, total - r.h));
        invalidate();
    }
}

bool NavList::onKey(const KeyEvent& e) {
    if (!e.down) return false;
    int d = e.key == K_UP ? -1 : e.key == K_DOWN ? 1 : 0;
    if (!d) return false;
    int i = selected;
    for (int k = 0; k < n; ++k) {
        i += d;
        if (i < 0 || i >= n) return true;
        if (!items[i].header) break;
    }
    selected = i; invalidate();
    scroll = iclamp(scroll, (i + 1) * itemH - r.h, i * itemH);      // выбранный пункт всегда на виду
    if (onSelect) onSelect(i);
    return true;
}

Segmented::Segmented() { focusable = false; }
int Segmented::add(const char* t) { if (n >= 6) return -1; scopy(items[n], locale::tr(t), 64); return n++; }

void Segmented::paint(Painter& p) {
    const Theme& t = theme();
    if (t.skin && n) {
        int cw = r.w / n;
        for (int i = 0; i < n; ++i) {
            Rect c(r.x + i * cw, r.y, i == n - 1 ? r.w - i * cw : cw, r.h);
            skin::segment(p, r, c, i == selected);
            p.textIn(c, items[i], i == selected ? fonts().bold : fonts().bodyMed, i == selected ? t.accent : t.text, AL_CENTER | AL_VCENTER);
        }
        return;
    }
    p.fillRound(r.offset(3, 3), RADIUS_S, t.hardShadow);
    p.fillRound(r, RADIUS_S, t.card);
    if (!n) { p.strokeRound(r, RADIUS_S, 2, t.ink); return; }
    int w = r.w / n;
    for (int i = 0; i < n; ++i) {
        Rect c(r.x + i * w, r.y, (i == n - 1 ? r.w - i * w : w), r.h);
        if (i == selected) {
            Painter::State st = p.save();
            p.clipRect(c);
            p.fillRound(r, RADIUS_S, t.accent);
            p.restore(st);
        }
        if (i > 0) p.vline(c.x, r.y, r.h, t.ink), p.vline(c.x - 1, r.y, r.h, t.ink);
        p.textIn(c, items[i], fonts().bold, i == selected ? t.onAccent : t.text, AL_CENTER | AL_VCENTER);
    }
    p.strokeRound(r, RADIUS_S, 2, t.ink);
}

void Segmented::onMouse(const MouseEvent& e) {
    if (e.type != MOUSE_DOWN || e.button != BTN_LEFT || !n) return;
    int i = iclamp((e.x - r.x) * n / imax(1, r.w), 0, n - 1);
    if (i != selected) { selected = i; invalidate(); if (onChange) onChange(i); }
}

Dropdown::Dropdown() { focusable = true; }
int Dropdown::add(const char* t) { if (n >= 24) return -1; scopy(items[n], locale::tr(t), 48); return n++; }

void Dropdown::paint(Painter& p) {
    const Theme& t = theme();
    if (t.skin) {
        skin::button(p, r, skin::BF_NORMAL, { hovered, false, focused(), false, true });
        const char* now = selected >= 0 && selected < n ? items[selected] : "";
        p.textIn(Rect(r.x + 14, r.y, r.w - 46, r.h), now, fonts().bodyMed, t.text, AL_LEFT | AL_VCENTER | AL_ELLIPSIS);
        p.icon("chevron-down", 14, r.right() - 26, r.y + (r.h - 14) / 2, t.textDim);
        return;
    }
    p.fillRound(r.offset(3, 3), RADIUS_S, t.hardShadow);
    p.fillRound(r, RADIUS_S, hovered ? t.hover : t.card);
    p.strokeRound(r, RADIUS_S, 2, t.ink);
    if (focused()) p.strokeRound(r.inset(-4), RADIUS_S + 4, 2, t.accent);
    const char* cur = (selected >= 0 && selected < n) ? items[selected] : "";
    p.textIn(Rect(r.x + 12, r.y, r.w - 44, r.h), cur, fonts().bodyMed, t.text, AL_LEFT | AL_VCENTER | AL_ELLIPSIS);
    p.vline(r.right() - 36, r.y, r.h, t.ink);
    p.vline(r.right() - 35, r.y, r.h, t.ink);
    p.icon("chevron-down", 16, r.right() - 26, r.y + (r.h - 16) / 2, t.text);
}

void Dropdown::onMouse(const MouseEvent& e) {
    if (e.type != MOUSE_DOWN || e.button != BTN_LEFT) return;
    MenuItem mi[24];
    for (int i = 0; i < n; ++i) mi[i] = { items[i], nullptr, nullptr, i, false, i == selected };
    Point sp = form->toScreen(r.x, r.bottom() + 4);
    Dropdown* self = this;
    showMenu(form, sp.x, sp.y, mi, n, [self](int id) {
        if (id != self->selected) { self->selected = id; self->invalidate(); if (self->onChange) self->onChange(id); }
    }, r.w);
}

bool Dropdown::onKey(const KeyEvent& e) {
    if (!e.down) return false;
    int d = e.key == K_UP ? -1 : e.key == K_DOWN ? 1 : 0;
    if (!d) return false;
    int v = iclamp(selected + d, 0, n - 1);
    if (v != selected) { selected = v; invalidate(); if (onChange) onChange(v); }
    return true;
}

namespace {
class MenuWindow : public Window {
public:
    MenuItem items[32];
    char texts[32][64];
    char icons[32][32];
    char shorts[32][24];
    int n = 0;
    int hover = -1;
    Fn<void(int)> pick;
    Theme look;             // свои цвета, если меню открыла программа со своей палитрой
    bool hasLook = false;
    static constexpr int ITEM_H = 34, SEP_H = 11, PAD = 7;

    MenuWindow() : Window("", 200, 100, WF_POPUP | WF_TOPMOST | WF_TRANSIENT | WF_NOTASKBAR | WF_MENU) {}

    int itemY(int i) const {
        int y = PAD;
        for (int k = 0; k < i; ++k) y += items[k].text ? ITEM_H : SEP_H;
        return y;
    }
    int at(int y) const {
        int yy = PAD;
        for (int k = 0; k < n; ++k) {
            int h = items[k].text ? ITEM_H : SEP_H;
            if (y >= yy && y < yy + h) return items[k].text && !items[k].disabled ? k : -1;
            yy += h;
        }
        return -1;
    }
    void paint(Painter& p) override {
        const Theme& t = hasLook ? look : theme();
        const Fonts& F = fonts();
        if (hasLook) {
            p.fill(Rect(0, 0, clientW(), clientH()), t.menu);
            p.strokeRound(Rect(0, 0, clientW(), clientH()), radius, 1, mix(t.border, t.text, 40));
        }
        for (int i = 0; i < n; ++i) {
            int y = itemY(i);
            if (!items[i].text) { p.fill(Rect(PAD + 6, y + SEP_H / 2 - 1, clientW() - 2 * PAD - 12, t.flat ? 1 : 2), t.flat ? t.border : withAlpha(t.ink, 60)); continue; }
            Rect row(PAD, y, clientW() - 2 * PAD, ITEM_H);
            bool hv = i == hover;
            if (hv && t.skin) { skin::row(p, row, { true, false, false, true, true }); hv = false; }
            if (hv && t.flat) { p.fillRound(row, 4, t.selected); hv = false; }
            if (hv) { p.fillRound(row, RADIUS_S, t.accent); p.strokeRound(row, RADIUS_S, 2, t.ink); }
            Color fg = items[i].disabled ? t.textFaint : (hv ? t.onAccent : t.text);
            int x = row.x + 12;
            if (items[i].checked) p.icon("check", 16, x, row.y + 9, hv ? t.onAccent : t.accent);
            else if (items[i].icon) p.icon(items[i].icon, 16, x, row.y + 9, fg);
            x += 28;
            int sw = items[i].shortcut ? textWidth(F.small, items[i].shortcut) + 12 : 0;
            p.textIn(Rect(x, row.y, row.right() - x - sw - 8, row.h), items[i].text, F.body, fg, AL_LEFT | AL_VCENTER | AL_ELLIPSIS);
            if (items[i].shortcut) p.textIn(Rect(row.right() - sw - 8, row.y, sw, row.h), items[i].shortcut, F.small, hv ? t.onAccent : t.textFaint, AL_RIGHT | AL_VCENTER);
        }
    }
    void onMouse(const MouseEvent& e) override {
        if (e.type == MOUSE_MOVE || e.type == MOUSE_LEAVE) {
            int h = e.type == MOUSE_LEAVE ? -1 : at(e.y);
            if (h != hover) { hover = h; invalidate(); }
        } else if (e.type == MOUSE_UP && (e.button == BTN_LEFT || e.button == BTN_RIGHT)) {
            int i = at(e.y);
            if (i >= 0) choose(i);
        }
    }
    void choose(int i) {
        int id = items[i].id;
        Fn<void(int)> cb = pick;
        destroy();
        if (cb) cb(id);
    }
    bool onKey(const KeyEvent& e) override {
        if (!e.down) return true;
        if (e.key == keyboard::K_ESC) { destroy(); return true; }
        if (e.key == keyboard::K_UP || e.key == keyboard::K_DOWN) {
            int d = e.key == keyboard::K_UP ? -1 : 1;
            int i = hover;
            for (int k = 0; k < n; ++k) {
                i = (i + d + n) % n;
                if (items[i].text && !items[i].disabled) break;
            }
            hover = i; invalidate();
            return true;
        }
        if (e.key == keyboard::K_ENTER && hover >= 0) { choose(hover); return true; }
        return true;
    }
};
}

void showMenu(Window* owner, int x, int y, const MenuItem* items, int n, Fn<void(int)> onPick, int minW, const Theme* look) {
    MenuWindow* m = new MenuWindow();
    if (look) { m->look = *look; m->hasLook = true; }
    if (n > 32) n = 32;
    int w = minW;
    const Fonts& F = fonts();
    for (int i = 0; i < n; ++i) {
        m->items[i] = items[i];
        if (items[i].text) {
            scopy(m->texts[i], locale::tr(items[i].text), 64); m->items[i].text = m->texts[i];
            int tw = textWidth(F.body, items[i].text) + 40 + 24 + (items[i].shortcut ? textWidth(F.small, items[i].shortcut) + 28 : 0);
            w = imax(w, tw);
        }
        if (items[i].icon) { scopy(m->icons[i], items[i].icon, 32); m->items[i].icon = m->icons[i]; }
        if (items[i].shortcut) { scopy(m->shorts[i], items[i].shortcut, 24); m->items[i].shortcut = m->shorts[i]; }
    }
    m->n = n;
    m->pick = onPick;
    m->owner = owner;
    int h = m->itemY(n) + MenuWindow::PAD;
    Rect wa = wm::outputArea(x, y);
    if (x + w > wa.right() - 4) x = wa.right() - 4 - w;
    if (y + h > wa.bottom() - 4) y = imax(wa.y + 4, y - h);
    m->frame = Rect(imax(wa.x + 4, x), y, w, h);
    m->radius = RADIUS;
    wm::add(m, true);
}

namespace clipboard {
namespace {
char* g_buf = nullptr;
int g_len = 0;
Surface g_image;
void (*g_hook)(const char*, int, const Surface*) = nullptr;
}
void setHook(void (*hook)(const char*, int, const Surface*)) { g_hook = hook; }
void setImage(Surface& s) {
    g_image.release();
    g_image = s;
    s = Surface{};
    setSecret("", 0);
    if (g_hook && g_image.px) g_hook("", 0, &g_image);
}
const Surface* image() { return g_image.px ? &g_image : nullptr; }
namespace { u32 g_serial = 0; bool g_secret = false; }
u32 serial() { return g_serial; }
bool secret() { return g_secret; }
void set(const char* s, int len) {
    setSecret(s, len);
    g_secret = false;
    ++g_serial;
    if (g_hook && g_len > 0) g_hook(g_buf, g_len, nullptr);
}
void setSecret(const char* s, int len) {
    g_secret = true;
    if (len) g_image.release();
    if (g_buf) freeBytes(g_buf);
    g_buf = (char*)allocBytes((u64)len + 1);
    if (!g_buf) { g_len = 0; return; }
    memcpy(g_buf, s, (u64)len);
    g_buf[len] = 0;
    g_len = len;
}
const char* get() { return g_buf ? g_buf : ""; }
int length() { return g_len; }
bool empty() { return g_len == 0; }
}
}
