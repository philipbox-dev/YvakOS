// ЫвакОС - скины Aurora и Zen (см. skin.hpp).
#include "skin.hpp"

#include "icons.hpp"
#include "tile_glyphs.inc"
#include "../lib/string.h"

namespace yvak::ui::skin {
namespace {
constexpr Color WHITE = 0xFFFFFFFFu;
constexpr Color white(u32 a) { return rgba(0xFFFFFF, a); }
constexpr Color black(u32 a) { return rgba(0x000000, a); }
bool aero() { return theme().skin == SKIN_AERO; }
// strokeRound делит толщину по ключу border темы (у скинов он 1), а мне нужна настоящая.
void ring(Painter& p, Rect r, float rad, float w, Color c) { p.strokeRound(r, rad, w * 2, c); }

// Двухэтажный градиент Висты: светлый верх, на середине ступенька, ниже темнее.
void gloss(Painter& p, Rect r, float rad, Color a, Color b, Color c, Color d) {
    int half = r.h / 2;
    Painter::State st = p.save();
    p.clipRect(Rect(r.x, r.y, r.w, half));
    p.fillRoundGradientV(Rect(r.x, r.y, r.w, half * 2), rad, a, b);
    p.restore(st);
    st = p.save();
    p.clipRect(Rect(r.x, r.y + half, r.w, r.h - half));
    p.fillRoundGradientV(Rect(r.x, r.y + half - (r.h - half), r.w, (r.h - half) * 2), rad, c, d);
    p.restore(st);
}

// Свечение снизу: полоса света, которая гаснет к краям и вверх.
void glowUnder(Painter& p, Rect r, Color c) {
    int steps = 7;
    for (int i = 0; i < steps; ++i) {
        int inX = r.w * i / (steps * 3), top = r.y + r.h * (i + 3) / (steps + 3);
        p.fillRoundGradientV(Rect(r.x + inX, top, r.w - 2 * inX, r.bottom() - top), 3, withAlpha(c, 0), withAlpha(c, (c >> 24) / 4));
    }
}

// Линия, которая тает к обоим концам: у Дзена ничего не обрывается резко.
void fadeLine(Painter& p, int x, int y, int w, Color c) {
    p.gradientH(Rect(x, y, w / 2, 1), withAlpha(c, 0), c);
    p.gradientH(Rect(x + w / 2, y, w - w / 2, 1), c, withAlpha(c, 0));
}

void glyph(Painter& p, int kind, bool maximized, float cx, float cy, float s, float width, Color c) {
    auto box = [&](float x0, float y0, float x1, float y1) {
        p.line(x0, y0, x1, y0, width, c); p.line(x1, y0, x1, y1, width, c);
        p.line(x1, y1, x0, y1, width, c); p.line(x0, y1, x0, y0, width, c);
    };
    if (kind == 0) p.line(cx - s, cy + s * 0.55f, cx + s, cy + s * 0.55f, width, c);
    else if (kind == 1 && !maximized) box(cx - s, cy - s * 0.8f, cx + s, cy + s * 0.8f);
    else if (kind == 1) { box(cx - s, cy - s * 0.2f, cx + s * 0.45f, cy + s); p.line(cx - s * 0.4f, cy - s * 0.85f, cx + s, cy - s * 0.85f, width, c); p.line(cx + s, cy - s * 0.85f, cx + s, cy + s * 0.4f, width, c); }
    else { p.line(cx - s * 0.8f, cy - s * 0.8f, cx + s * 0.8f, cy + s * 0.8f, width, c); p.line(cx + s * 0.8f, cy - s * 0.8f, cx - s * 0.8f, cy + s * 0.8f, width, c); }
}

void aeroCaptionButtons(Painter& p, const Caption& c) {
    int first = c.mask & 1 ? 0 : c.mask & 2 ? 1 : 2;
    Rect all = c.b[first].unite(c.b[2]);
    // Плашка на все кнопки: углы только снизу, верх упирается в кромку окна.
    float rad = 5;
    p.fillRound4(Rect(all.x - 1, all.y, all.w + 2, all.h + 1), 0, 0, rad + 1, rad + 1, black(c.focused ? 120 : 70));
    for (int i = 0; i < 3; ++i) {
        if (!(c.mask & (1 << i))) continue;
        Rect r = c.b[i];
        bool hot = c.hover == i, prs = hot && c.press == i, close = i == 2;
        float bl = i == first ? rad : 0, br = close ? rad : 0;
        Color hi, lo, deep;
        if (close && (c.focused || hot)) {
            hi = hot ? rgb(0xF6A898) : rgb(0xD99A92); lo = hot ? rgb(0xE4573B) : rgb(0xB8473A); deep = hot ? rgb(0xFF8B4A) : rgb(0x9C2B22);
        } else {
            hi = hot ? rgb(0xBFE7FF) : white(c.focused ? 96 : 60); lo = hot ? rgb(0x2F8FCF) : black(18); deep = hot ? rgb(0x4FE0FF) : white(34);
        }
        if (prs) { hi = mix(hi | 0xFF000000u, rgb(0x001830), 110); lo = mix(lo | 0xFF000000u, rgb(0x001830), 110); }
        Rect in(r.x + (i == first ? 0 : 1), r.y + 1, r.w - (i == first ? 0 : 1), r.h - 1);
        int half = in.h * 11 / 20;
        p.gradientV(Rect(in.x, in.y, in.w, half), hi, mix(hi, lo, 90));
        p.fillRound4(Rect(in.x, in.y + half, in.w, in.h - half), 0, 0, br, bl, lo);
        if (hot && !prs) glowUnder(p, Rect(in.x + 2, in.y + 3, in.w - 4, in.h - 4), withAlpha(deep, 230));
        else if (close && c.focused) glowUnder(p, Rect(in.x + 4, in.y + 6, in.w - 8, in.h - 7), withAlpha(rgb(0xE8785C), 150));
        p.hline(in.x, in.y, in.w, white(hot ? 190 : 120));
        p.vline(in.x, in.y, in.h - 2, white(hot ? 120 : 70));
        // Значок белый с тёмной обводкой: читается и на светлом стекле, и на тёмном.
        float cx = r.x + r.w / 2.0f, cy = r.y + r.h / 2.0f;
        Color g = c.focused || hot ? WHITE : white(170);
        glyph(p, i, c.maximized, cx, cy, 4.6f, 4.2f, rgba(0x0B1E30, c.focused || hot ? 170 : 90));
        glyph(p, i, c.maximized, cx, cy, 4.6f, 2.0f, g);
    }
}

void aeroDecor(Painter& p, const Caption& c) {
    const Theme& t = theme();
    const Fonts& F = fonts();
    float r = (float)c.radius;
    Color tint = c.focused ? t.titleActive : t.titlebar;
    int b = c.frame;
    p.fillRound4(Rect(0, 0, c.w, TITLE_H), r, r, 0, 0, tint);
    if (b) {
        p.fill(Rect(0, TITLE_H, b, c.h - TITLE_H - b), tint);
        p.fill(Rect(c.w - b, TITLE_H, b, c.h - TITLE_H - b), tint);
        p.fillRound4(Rect(0, c.h - b, c.w, b), 0, 0, r, r, tint);
    }
    // Свет ложится на верх заголовка и гаснет к содержимому.
    p.fillRound4(Rect(0, 0, c.w, TITLE_H / 3), r, r, 0, 0, white(c.focused ? 26 : 14));
    // Содержимое утоплено в стекло: тёмная линия, за ней светлая.
    Rect in(b, TITLE_H, c.w - 2 * b, c.h - TITLE_H - b);
    if (b) {
        ring(p, in.inset(-2), 3, 1, white(c.focused ? 150 : 90));
        ring(p, in.inset(-1), 2, 1, rgba(0x0A2236, c.focused ? 170 : 110));
    } else p.hline(0, TITLE_H - 1, c.w, rgba(0x0A2236, 150));

    int first = c.mask & 1 ? 0 : c.mask & 2 ? 1 : 2, x = b + 4, right = c.b[first].x - 12;
    int cy = TITLE_H / 2 + 1;
    if (c.icon[0]) { p.icon(c.icon, 18, x, cy - 9); x += 25; }
    int tw = imin(textWidth(F.windowTitle, c.title), right - x);
    // Белое облако за надписью, иначе на тёмных обоях заголовок не прочитать.
    if (tw > 0) p.shadow(Rect(x + 2, cy - 4, tw - 4, 8), 4, 11, white(c.focused ? 235 : 160));
    p.textIn(Rect(x, cy - 12, right - x, 24), c.title, F.windowTitle, c.focused ? t.titleText : mix(t.titleText, rgb(0x5A7386), 120), AL_LEFT | AL_VCENTER | AL_ELLIPSIS);
    aeroCaptionButtons(p, c);
}

// Кнопки Дзена - три гальки разного размера. Значок проступает только под мышью.
void zenPebbles(Painter& p, const Caption& c) {
    static constexpr u32 STONE[3] = { 0x9DB7A5, 0xC9B68E, 0xB9796A };
    static constexpr float SIZE[3] = { 5.5f, 6.5f, 7.5f };
    for (int i = 0; i < 3; ++i) {
        if (!(c.mask & (1 << i))) continue;
        float cx = c.b[i].x + c.b[i].w / 2.0f, cy = c.b[i].y + c.b[i].h / 2.0f + 0.5f;
        bool hot = c.hover == i;
        float r = hot ? 10.5f : SIZE[i];
        Color s = c.focused || hot ? rgb(STONE[i]) : mix(rgb(STONE[i]), rgb(0xE6EAE0), 150);
        if (hot && c.press == i) s = mix(s, rgb(0x2B3B33), 50);
        p.fillCircle(cx + 0.6f, cy + 1.6f, r, rgba(0x1E3328, 40));
        p.fillCircle(cx, cy, r, s);
        p.fillCircle(cx - r * 0.28f, cy - r * 0.34f, r * 0.42f, white(70));
        if (hot) glyph(p, i, c.maximized, cx, cy, 3.6f, 1.6f, rgb(0xFFFDF4));
    }
}

void zenDecor(Painter& p, const Caption& c) {
    const Theme& t = theme();
    const Fonts& F = fonts();
    float r = (float)c.radius;
    p.fillRound4(Rect(0, 0, c.w, TITLE_H), r, r, 0, 0, c.focused ? t.titleActive : t.titlebar);
    fadeLine(p, 24, TITLE_H - 1, c.w - 48, rgba(0x3E5F50, c.focused ? 90 : 45));
    int first = c.mask & 1 ? 0 : c.mask & 2 ? 1 : 2;
    int side = c.w - c.b[first].x + 8;          // столько же оставляю слева, чтобы центр был центром
    int room = c.w - 2 * side;
    Color fg = c.focused ? t.titleText : t.textFaint;
    int tw = imin(textWidth(F.windowTitle, c.title), imax(0, room - 26));
    int x = room > 80 ? (c.w - tw - (c.icon[0] ? 26 : 0)) / 2 : 14;
    if (c.icon[0]) { p.icon(c.icon, 18, x, (TITLE_H - 18) / 2); x += 26; }
    p.textIn(Rect(x, 0, c.b[first].x - 8 - x, TITLE_H), c.title, F.windowTitle, fg, AL_LEFT | AL_VCENTER | AL_ELLIPSIS);
    zenPebbles(p, c);
}
}

const liquid::Look& glassLook() {
    static const liquid::Look AERO = { 13, 17, 330, 0, 0xFFFFFF, true, 210 };
    static const liquid::Look ZEN = { 18, 13, 250, 84, 0xF4F6EC, false, 150 };
    return aero() ? AERO : ZEN;
}

void decor(Painter& p, const Caption& c) { if (aero()) aeroDecor(p, c); else zenDecor(p, c); }

void outline(Painter& p, int w, int h, float radius, bool focused, bool decorated) {
    Rect r(0, 0, w, h);
    if (aero()) {
        ring(p, r, radius, 1, rgba(0x06182A, focused ? 200 : 130));
        if (!decorated) ring(p, r.inset(1), radius - 1, 1, white(120));
    } else ring(p, r, radius, 1, rgba(0x47665A, focused ? 70 : 45));
}

Color button(Painter& p, Rect r, ButtonFace face, State s, Color custom) {
    const Theme& t = theme();
    bool tinted = (custom >> 24) != 0;
    if (aero()) {
        float rad = 4;
        if (face == BF_FLAT) {
            if (s.on || s.press) { gloss(p, r, rad, rgb(0xC5E6F6), rgb(0xB5DEF3), rgb(0x98D1EF), rgb(0xAEE4F7)); ring(p, r, rad, 1, rgb(0x2C628B)); }
            else if (s.hover) { gloss(p, r, rad, white(210), rgba(0xE4F4FC, 200), rgba(0xC4E5F6, 200), rgba(0xDDF6FF, 220)); ring(p, r, rad, 1, rgba(0x3C7FB1, 170)); }
            return tinted ? custom : t.text;
        }
        Color a = rgb(0xF6FAFC), b = rgb(0xECF2F6), c = rgb(0xDCE5EB), d = rgb(0xCEDAE2), edge = rgb(0x6F8492), fg = t.text;
        if (face == BF_PRIMARY || face == BF_DANGER || tinted) {
            Color base = tinted ? custom : face == BF_DANGER ? t.danger : t.accent;
            a = mix(base, WHITE, 150); b = mix(base, WHITE, 82); c = base; d = mix(base, rgb(0x5FE9FF), face == BF_DANGER ? 20 : 95);
            edge = mix(base, rgb(0x001020), 110); fg = tinted ? t.text : WHITE;
            if (s.hover) { a = mix(a, WHITE, 60); b = mix(b, WHITE, 40); c = mix(c, WHITE, 26); d = mix(d, WHITE, 50); }
        } else if (s.hover) { a = rgb(0xF1FAFE); b = rgb(0xDDF2FC); c = rgb(0xBEE6FD); d = rgb(0xA5DCF7); edge = rgb(0x3C7FB1); }
        if (s.press) { a = mix(a, rgb(0x3A7CA5), 70); b = mix(b, rgb(0x3A7CA5), 70); c = mix(c, rgb(0x20567A), 60); d = mix(d, rgb(0x3A7CA5), 40); }
        gloss(p, r, rad, a, b, c, d);
        ring(p, r.inset(1), rad - 1, 1, white(s.press ? 60 : 190));
        ring(p, r, rad, 1, edge);
        if (s.focus) ring(p, r.inset(1), rad - 1, 1, rgb(0x46D2FF));
        return fg;
    }
    float rad = fminf_(r.h / 2.0f, 20);
    if (face == BF_FLAT) {
        rad = fminf_(rad, 12);
        if (s.on) p.fillRound(r, rad, t.selected);
        else if (s.hover) p.fillRound(r, rad, s.press ? t.pressed : t.hover);
        return tinted ? custom : t.text;
    }
    Color base = tinted ? custom : face == BF_DANGER ? t.danger : face == BF_PRIMARY ? t.accent : t.card;
    bool solid = face != BF_NORMAL && !tinted;
    if (s.hover) base = solid ? mix(base, WHITE, 24) : t.hover;
    if (s.press) base = mix(base, rgb(0x1E3A30), 34);
    if (!s.press) p.shadow(r.inset(2, 0), rad, 7, rgba(0x2B4A3E, solid ? 70 : 38), 3);
    p.fillRound(r, rad, base);
    if (!solid) ring(p, r, rad, 1, rgba(0x47665A, 60));
    if (s.focus) ring(p, r.inset(-3), rad + 3, 1.5f, withAlpha(t.accent, 150));
    return solid ? t.onAccent : t.text;
}

void field(Painter& p, Rect r, State s) {
    const Theme& t = theme();
    if (aero()) {
        p.fillRound(r, 3, rgb(0xFFFFFF));
        p.fillRoundGradientV(Rect(r.x, r.y, r.w, 6), 3, rgba(0x2D5F80, 46), rgba(0x2D5F80, 0));
        ring(p, r, 3, 1, s.focus ? rgb(0x2F9FD8) : s.hover ? rgb(0x6FB7DC) : rgb(0x93A9B7));
        if (s.focus) ring(p, r.inset(-1), 4, 1, rgba(0x4FC8F5, 120));
        return;
    }
    float rad = fminf_(r.h / 2.0f, 16);
    p.fillRound(r, rad, s.focus ? rgb(0xFFFFFB) : t.card);
    ring(p, r, rad, s.focus ? 1.5f : 1.0f, s.focus ? withAlpha(t.accent, 170) : rgba(0x47665A, s.hover ? 95 : 60));
}

void check(Painter& p, Rect b, State s) {
    const Theme& t = theme();
    if (aero()) {
        p.fillRoundGradientV(b, 3, s.hover ? rgb(0xDDF2FC) : rgb(0xF2F6F8), rgb(0xFFFFFF));
        ring(p, b, 3, 1, s.hover || s.on ? rgb(0x3C7FB1) : rgb(0x8296A3));
        if (s.on) { p.line(b.x + 5.5f, b.y + 11.5f, b.x + 9.5f, b.y + 15.5f, 3.2f, rgb(0x0B6FA8)); p.line(b.x + 9.5f, b.y + 15.5f, b.x + 16.5f, b.y + 5.5f, 3.2f, rgb(0x0B6FA8)); }
    } else {
        float cx = b.x + b.w / 2.0f, cy = b.y + b.h / 2.0f;
        p.fillCircle(cx, cy, b.w / 2.0f, s.on ? t.accent : s.hover ? t.hover : t.card);
        if (!s.on) p.strokeCircle(cx, cy, b.w / 2.0f, 1, rgba(0x47665A, 110));
        if (s.on) { p.line(b.x + 6.5f, b.y + 11.5f, b.x + 9.8f, b.y + 14.8f, 2, t.onAccent); p.line(b.x + 9.8f, b.y + 14.8f, b.x + 15.5f, b.y + 7.8f, 2, t.onAccent); }
    }
    if (s.focus) ring(p, b.inset(-3), aero() ? 5 : 14, 1, withAlpha(t.accent, 170));
}

void toggle(Painter& p, Rect r, State s) {
    const Theme& t = theme();
    float rad = r.h / 2.0f, cx = s.on ? r.right() - rad : r.x + rad, cy = r.y + rad;
    if (aero()) {
        if (s.on) gloss(p, r, rad, rgb(0x7ED3F2), rgb(0x3FAEDD), t.accent, rgb(0x3BC4E8));
        else gloss(p, r, rad, rgb(0xD5DEE4), rgb(0xC8D3DA), rgb(0xBAC7D0), rgb(0xD4DFE6));
        ring(p, r, rad, 1, s.on ? rgb(0x0F4F78) : rgb(0x7E929F));
        p.shadow(Rect((int)(cx - rad) + 3, r.y + 3, r.h - 6, r.h - 6), rad - 3, 4, black(90), 1);
        p.fillRoundGradientV(Rect((int)(cx - rad) + 2, r.y + 2, r.h - 4, r.h - 4), rad - 2, rgb(0xFFFFFF), rgb(0xD3DEE6));
        p.strokeCircle(cx, cy, rad - 2, 1, rgba(0x32586F, 170));
    } else {
        p.fillRound(r, rad, s.on ? t.accent : s.hover ? t.pressed : rgb(0xDDE5DA));
        p.fillCircle(cx + 0.4f, cy + 1.4f, rad - 4, rgba(0x1E3328, 60));
        p.fillCircle(cx, cy, rad - 4, rgb(0xFFFEF8));
    }
    if (s.focus) ring(p, r.inset(-3), rad + 3, 1, withAlpha(t.accent, 170));
}

void slider(Painter& p, Rect tr, int kx, State s) {
    const Theme& t = theme();
    float cy = tr.y + tr.h / 2.0f;
    if (aero()) {
        p.fillRoundGradientV(Rect(tr.x, tr.y + 1, tr.w, 6), 3, rgb(0xB4C3CE), rgb(0xE9F0F4));
        if (kx > tr.x) p.fillRoundGradientV(Rect(tr.x, tr.y + 1, kx - tr.x, 6), 3, rgb(0x8BE3FA), t.accent);
        ring(p, Rect(tr.x, tr.y + 1, tr.w, 6), 3, 1, rgb(0x7F95A3));
        Rect k(kx - 6, (int)cy - 11, 12, 22);
        button(p, k, BF_NORMAL, State{ s.hover, s.press, false, false, true });
        return;
    }
    p.fillRound(Rect(tr.x, (int)cy - 2, tr.w, 4), 2, rgb(0xD6E0D3));
    if (kx > tr.x) p.fillRound(Rect(tr.x, (int)cy - 2, kx - tr.x, 4), 2, t.accent);
    float r = s.hover || s.press ? 10.0f : 8.5f;
    p.fillCircle((float)kx + 0.5f, cy + 1.8f, r, rgba(0x1E3328, 55));
    p.fillCircle((float)kx, cy, r, rgb(0xFFFEF8));
    p.fillCircle((float)kx, cy, r * 0.42f, t.accent);
}

void progress(Painter& p, Rect r, int fill, u64 now) {
    const Theme& t = theme();
    if (aero()) {
        Rect tr(r.x, r.y + (r.h - 16) / 2, r.w, 16);
        gloss(p, tr, 3, rgb(0xF4F7F9), rgb(0xE3E9ED), rgb(0xCDD6DC), rgb(0xE6EDF1));
        if (fill > 2) {
            Rect f(tr.x + 1, tr.y + 1, imin(fill, tr.w - 2), tr.h - 2);
            gloss(p, f, 2, rgb(0xCBF7D9), rgb(0x7BE59C), rgb(0x23C455), rgb(0x5DEB86));
            // Блик бежит по полосе раз в две секунды с небольшим.
            Painter::State st = p.save();
            p.clipRect(f);
            int w = 90, x = f.x - w + (int)((now % 2300) * (u64)(f.w + 2 * w) / 2300);
            p.gradientH(Rect(x, f.y, w / 2, f.h), white(0), white(150));
            p.gradientH(Rect(x + w / 2, f.y, w / 2, f.h), white(150), white(0));
            p.restore(st);
        }
        ring(p, tr, 3, 1, rgb(0x8A9AA5));
        return;
    }
    Rect tr(r.x, r.y + (r.h - 6) / 2, r.w, 6);
    p.fillRound(tr, 3, rgb(0xDCE5DA));
    if (fill > 0) {
        p.fillRound(Rect(tr.x, tr.y, imax(6, fill), 6), 3, t.accent);
        p.fillCircle((float)(tr.x + imax(6, fill) - 3), tr.y + 3.0f, 5, t.accent);
    }
}

void scrollThumb(Painter& p, Rect r, bool hot) {
    const Theme& t = theme();
    if (aero()) {
        Rect b(r.right() - 11, r.y, 10, r.h);
        Color a = hot ? rgb(0xDDF3FD) : rgb(0xF4F7F9), d = hot ? rgb(0x9AD6F4) : rgb(0xC6D2DA);
        p.fillRound(b, 3, d);
        p.gradientH(Rect(b.x + 1, b.y + 2, 5, b.h - 4), a, mix(a, d, 90));
        ring(p, b, 3, 1, hot ? rgb(0x3C7FB1) : rgb(0x8799A5));
        if (b.h > 34) for (int i = -1; i <= 1; ++i) p.hline(b.x + 3, b.y + b.h / 2 + i * 3, 4, rgba(0x33556B, 190));
        return;
    }
    int w = hot ? 7 : 4;
    p.fillRound(Rect(r.right() - w - 3, r.y + 3, w, r.h - 6), w / 2.0f, hot ? t.accent : rgba(0x47665A, 110));
}

Color row(Painter& p, Rect r, State s) {
    const Theme& t = theme();
    if (!s.on && !s.hover) return t.text;
    if (aero()) {
        // Выделение Висты: голубое стекло в тонкой рамке, текст остаётся тёмным.
        p.fillRoundGradientV(r, 3, s.on ? rgba(0xE3F6FF, 235) : rgba(0xF3FBFF, 200), s.on ? rgba(0xB4E3FB, 245) : rgba(0xDCF2FD, 210));
        ring(p, r, 3, 1, s.on ? rgb(0x7DBEE0) : rgba(0x9BD0EA, 200));
        ring(p, r.inset(1), 2, 1, white(170));
        return t.text;
    }
    float rad = fminf_(r.h / 2.0f, 13);
    p.fillRound(r, rad, s.on ? t.selected : t.hover);
    if (s.on) p.fillCircle(r.x + 5.0f, r.y + r.h / 2.0f, 2, t.accent);
    return t.text;
}

void segment(Painter& p, Rect whole, Rect cell, bool on) {
    const Theme& t = theme();
    if (aero()) {
        Painter::State st = p.save();
        p.clipRect(cell);
        button(p, whole, BF_NORMAL, State{ on, false, false, false, true });
        p.restore(st);
        if (cell.x > whole.x) p.vline(cell.x, whole.y + 1, whole.h - 2, rgb(0x8296A3));
        return;
    }
    if (cell.x == whole.x) p.fillRound(whole, fminf_(whole.h / 2.0f, 16), rgb(0xE4EBE0));
    if (on) {
        Rect in = cell.inset(3);
        p.shadow(in, in.h / 2.0f, 5, rgba(0x2B4A3E, 50), 1);
        p.fillRound(in, fminf_(in.h / 2.0f, 14), t.card);
    }
}

void bar(Painter& p, int w, int h, float radius) {
    if (aero()) {
        // Верх светится, середина обрывается в темноту, у самого низа синий отблеск.
        p.gradientV(Rect(0, 0, w, h * 9 / 20), white(74), white(20));
        p.gradientV(Rect(0, h * 9 / 20, w, h - h * 9 / 20), black(66), rgba(0x0E5C86, 60));
        p.hline(0, 0, w, black(150));
        p.hline(0, 1, w, white(120));
        return;
    }
    // Рисовая бумага поверх стекла: на ночных обоях тёмный текст панели иначе не прочесть.
    p.fillRound(Rect(0, 0, w, h), radius, rgba(0xFBFAF2, 88));
    ring(p, Rect(0, 0, w, h), radius, 1, white(130));
}

void barItem(Painter& p, Rect r, bool active, bool running, bool many, bool hover, bool press) {
    const Theme& t = theme();
    if (aero()) {
        if (!running && !hover) return;
        Rect b = r.inset(0, -1);
        if (many) { Rect back(b.x + 4, b.y, b.w, b.h); p.fillRound4(back, 0, 4, 4, 0, white(26)); ring(p, back, 4, 1, white(60)); }
        gloss(p, b, 4, white(active ? 120 : hover ? 92 : 44), white(active ? 60 : hover ? 40 : 18), white(active ? 26 : 6), rgba(0x8FE4FF, active ? 90 : hover ? 80 : 22));
        if (press) p.fillRound(b, 4, black(60));
        ring(p, b, 4, 1, black(150));
        ring(p, b.inset(1), 3, 1, white(active ? 130 : 70));
        return;
    }
    float cx = r.x + r.w / 2.0f;
    if (active || hover) p.fillCircle(cx, r.y + r.h / 2.0f, r.w / 2.0f, active ? withAlpha(t.accent, 38) : rgba(0x47665A, 26));
    if (!running) return;
    // Открытое окно - капля под значком, несколько окон - две.
    float y = r.bottom() + 1.0f;
    Color c = active ? t.accent : rgba(0x47665A, 150);
    if (many) { p.fillCircle(cx - 4, y, 2, c); p.fillCircle(cx + 4, y, 2, c); }
    else p.fillCircle(cx, y, active ? 2.8f : 2.0f, c);
}

bool appIcon(Painter& p, const char* name, int size, int x, int y) {
    if (theme().skin != SKIN_ZEN || strncmp(name, "app-", 4)) return false;
    const TileGlyph* g = nullptr;
    for (const TileGlyph& t : TILE_GLYPHS) if (!strcmp(t.tile, name)) g = &t;
    if (!g || !icons::has(g->glyph)) return false;
    Color base = mix(rgb(g->color), rgb(0x8AA597), 96);
    // Чёрный и почти чёрный исходный цвет светлеет: на песке он смотрится дырой.
    int lum = (int)(((base >> 16 & 255) * 3 + (base >> 8 & 255) * 6 + (base & 255)) / 10);
    if (lum < 105) base = mix(base, rgb(0xC7D3C8), 70);
    float r = size / 2.0f, cx = x + r, cy = y + r;
    if (size >= 28) p.fillCircle(cx + 0.5f, cy + size * 0.045f, r - 1, rgba(0x1E3328, 46));
    p.fillRoundGradientV(Rect(x + 1, y + 1, size - 2, size - 2), r - 1, mix(base, WHITE, 52), mix(base, rgb(0x1E3A30), 30));
    int gs = size >= 60 ? 32 : size >= 44 ? 24 : size >= 34 ? 18 : size >= 26 ? 16 : 14;
    if (size >= 18) p.iconCentered(g->glyph, gs, Rect(x, y, size, size), rgb(0xFFFDF4));
    return true;
}

void haloText(Painter& p, Rect r, const char* s, const Face* f, int align, bool wrap, int lineH, int lum) {
    auto put = [&](int dx, int dy, Color c) {
        if (wrap) p.textWrap(r.offset(dx, dy), s, f, c, lineH); else p.textIn(r.offset(dx, dy), s, f, c, align);
    };
    // Тёмные буквы Zen пропадают на ночных обоях: lum - яркость обоев под подписью.
    bool dark = theme().skin == SKIN_ZEN && lum > 105;
    Color halo = dark ? rgba(0xFFFEF6, 74) : rgba(0x00060E, 96);
    for (int y = -1; y <= 2; ++y) for (int x = -1; x <= 1; ++x) if (x || y) put(x, y, halo);
    put(0, 0, dark ? theme().text : WHITE);
}

void panel(Painter& p, Rect r, float radius) {
    if (aero()) {
        p.fillRoundGradientV(r, radius, rgb(0xFFFFFF), rgb(0xEDF6FB));
        ring(p, r, radius, 1, rgba(0x0B2A40, 140));
    } else {
        p.fillRound(r, radius, theme().card);
        ring(p, r, radius, 1, rgba(0x47665A, 45));
    }
}
}
