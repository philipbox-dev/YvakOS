// ЫвакОС - рисование свёрстанной страницы (список Item) на поверхности.
#include "page.hpp"
#include "../ui/gfx.hpp"
#include "../ui/image.hpp"
#include "../lib/string.h"

namespace yvak::web {
namespace {
using namespace yvak::ui;

void scopy(char* d, const char* s, int cap) { int i = 0; if (s) for (; s[i] && i < cap - 1; ++i) d[i] = s[i]; d[i] = 0; }

void drawImage(Painter& p, Page* page, const Item& it, int x, int y) {
    if (!page || it.img < 0 || it.img >= page->nimg) return;
    PageImage& im = page->imgs[it.img];
    if (im.state != IMG_OK || !im.surf.px) {
        if (it.w > 4 && it.h > 4) {
            p.fill(Rect(x, y, it.w, it.h), rgb(0xECE9E2));
            if (it.w >= 28 && it.h >= 28) p.iconCentered(im.state == IMG_FAIL ? "image" : "hourglass", 16, Rect(x, y, it.w, it.h), rgb(0xA8A399));
        }
        return;
    }
    if (it.w == im.surf.w && it.h == im.surf.h) {
        if (it.radius > 0) p.blitScaledRound(im.surf, Rect(x, y, it.w, it.h), (float)it.radius);
        else p.blit(im.surf, x, y);
        return;
    }

    if (it.w <= 2400 && it.h <= 2400 && it.w > 0 && it.h > 0) {
        if (im.scaled.w != it.w || im.scaled.h != it.h || !im.scaled.px) {
            if (im.scaled.alloc(it.w, it.h)) scaleInto(im.surf, im.scaled, false);
        }
        if (im.scaled.px && im.scaled.w == it.w && im.scaled.h == it.h) {
            if (it.radius > 0) p.blitScaledRound(im.scaled, Rect(x, y, it.w, it.h), (float)it.radius);
            else p.blit(im.scaled, x, y);
            return;
        }
    }
    p.blitScaled(im.surf, Rect(x, y, it.w, it.h), true);
}

// background-image: картинка в рамке блока с размером (cover, contain, свой), местом
// и повтором. Масштаб под блок держим в bgScaled, чтобы не считать его каждый кадр.
void drawBgImage(Painter& p, Page* page, const Item& it, int x, int y) {
    if (!page || !it.node || !it.node->style) return;
    Style* s = it.node->style;
    if (!s->bgImg) return;
    if (s->bgIdx == -2) {
        const char* u = cssUrl(s->bgImg);
        s->bgIdx = u ? pageImage(page, u) : -1;
    }
    if (s->bgIdx < 0 || s->bgIdx >= page->nimg) return;
    PageImage& im = page->imgs[s->bgIdx];
    if (im.state != IMG_OK || !im.surf.px || it.w <= 0 || it.h <= 0) return;
    int iw = im.w > 0 ? im.w : im.surf.w, ih = im.h > 0 ? im.h : im.surf.h;
    int dw = iw, dh = ih;
    if (s->bgSize == 1 || s->bgSize == 2) {
        // cover - закрыть весь блок, contain - войти целиком.
        bool byW = s->bgSize == 1 ? (i64)it.w * ih >= (i64)it.h * iw : (i64)it.w * ih <= (i64)it.h * iw;
        if (byW) { dw = it.w; dh = (int)((i64)ih * it.w / imax(1, iw)); }
        else { dh = it.h; dw = (int)((i64)iw * it.h / imax(1, ih)); }
    } else if (s->bgSize == 3) {
        int fl = s->bgSzFlags;
        int w = fl & 4 ? -1 : (fl & 1 ? it.w * s->bgSzW / 100 : s->bgSzW);
        int h = fl & 8 ? -1 : (fl & 2 ? it.h * s->bgSzH / 100 : s->bgSzH);
        if (w < 0 && h < 0) { w = iw; h = ih; }
        else if (w < 0) w = (int)((i64)iw * h / imax(1, ih));
        else if (h < 0) h = (int)((i64)ih * w / imax(1, iw));
        dw = w; dh = h;
    }
    if (dw <= 0 || dh <= 0 || dw > 4096 || dh > 4096) return;
    int px = s->bgPosFlags & 1 ? (it.w - dw) * s->bgPosX / 100 : s->bgPosX;
    int py = s->bgPosFlags & 2 ? (it.h - dh) * s->bgPosY / 100 : s->bgPosY;
    const Surface* src = &im.surf;
    if (dw != im.surf.w || dh != im.surf.h) {
        if (im.bgScaled.w != dw || im.bgScaled.h != dh || !im.bgScaled.px) {
            im.bgScaled.release();
            if (im.bgScaled.alloc(dw, dh)) scaleInto(im.surf, im.bgScaled, true);
        }
        if (!im.bgScaled.px) return;
        src = &im.bgScaled;
    }
    Painter::State st = p.save();
    p.clipRect(Rect(x, y, it.w, it.h));
    bool rx = s->bgRepeat == 0 || s->bgRepeat == 2, ry = s->bgRepeat == 0 || s->bgRepeat == 3;
    int x0 = x + px, y0 = y + py;
    if (rx) while (x0 > x) x0 -= dw;
    if (ry) while (y0 > y) y0 -= dh;
    int tiles = 0;
    for (int ty = y0; ty < y + it.h && tiles < 400; ty += dh) {
        for (int tx = x0; tx < x + it.w && tiles < 400; tx += dw) {
            p.blit(*src, tx, ty);
            ++tiles;
            if (!rx) break;
        }
        if (!ry) break;
    }
    p.restore(st);
}

void drawControl(Painter& p, const Item& it, int x, int y, const PaintOpts& o) {
    Node* n = it.node;
    Rect r(x, y, it.w, it.h);
    const Face* f = it.face ? it.face : font(14);
    bool foc = n == o.focusCtl;
    const char* type = inputType(n);
    Color accent = o.accent;
    if (n->tag == T_INPUT && (!strcmp(type, "checkbox") || !strcmp(type, "radio"))) {
        int sz = it.h;
        Rect b(x, y, sz, sz);
        bool radio = type[0] == 'r';
        if (radio) {
            p.fillCircle(x + sz / 2.f, y + sz / 2.f, sz / 2.f, rgb(0xFFFFFF));
            p.strokeCircle(x + sz / 2.f, y + sz / 2.f, sz / 2.f - 0.5f, 1.5f, n->checked ? accent : rgb(0x6F737C));
            if (n->checked) p.fillCircle(x + sz / 2.f, y + sz / 2.f, sz / 4.f, accent);
        } else {
            p.fillRound(b, 3, n->checked ? accent : rgb(0xFFFFFF));
            p.strokeRound(b, 3, 1.5f, n->checked ? accent : rgb(0x6F737C));
            if (n->checked) p.iconCentered("check", imax(sz - 3, 8), b, rgb(0xFFFFFF));
        }
        if (foc) p.strokeRound(b.inset(-3), 5, 2, withAlpha(accent, 140));
        return;
    }
    bool button = n->tag == T_BUTTON || (n->tag == T_INPUT && (!strcmp(type, "submit") || !strcmp(type, "button") || !strcmp(type, "reset") || !strcmp(type, "file")));
    float rad = (float)imin(it.radius > 0 ? it.radius : 6, it.h / 2);
    if (button) {
        Color bg = it.bg ? it.bg : rgb(0xEFEDE8);
        p.fillRound(r, rad, bg);
        p.strokeRound(r, rad, 1, rgb(0x9C9A94));
        char lab[160];
        if (n->tag == T_BUTTON) { collectText(n, lab, sizeof(lab)); if (!lab[0] && n->attr("value")) scopy(lab, n->attr("value"), sizeof(lab)); }
        else {
            const char* v = n->attr("value");
            scopy(lab, v && *v ? v : (!strcmp(type, "reset") ? "Сбросить" : !strcmp(type, "file") ? "Выбрать файл" : !strcmp(type, "submit") ? "Отправить" : "Кнопка"), sizeof(lab));
        }
        u32 lum = ((it.bg >> 16) & 255) * 3 + ((it.bg >> 8) & 255) * 6 + (it.bg & 255);
        Color fg = it.bg && lum < 1200 ? rgb(0xFFFFFF) : (it.color ? it.color : rgb(0x1B1F27));
        p.textIn(r.inset(6, 0), lab, f, fg, AL_CENTER | AL_VCENTER | AL_ELLIPSIS);
        if (foc) p.strokeRound(r.inset(-3), rad + 3, 2, withAlpha(accent, 140));
        return;
    }
    p.fillRound(r, rad, rgb(0xFFFFFF));
    p.strokeRound(r, rad, foc ? 2.f : 1.f, foc ? accent : rgb(0x8F9299));
    Painter::State st = p.save();
    p.clipRect(r.inset(2));
    int padH = imax(it.h / 4, 6);
    if (n->tag == T_SELECT) {
        char lab[200]; lab[0] = 0;
        int i = 0;
        for (Node* q0 = n->first; q0; q0 = q0->next) {
            if (q0->tag == T_OPTION) { if (i == n->selIndex) collectText(q0, lab, sizeof(lab)); ++i; }
            else if (q0->tag == T_OPTGROUP) for (Node* q = q0->first; q; q = q->next) if (q->tag == T_OPTION) { if (i == n->selIndex) collectText(q, lab, sizeof(lab)); ++i; }
        }
        p.textIn(Rect(x + padH, y, it.w - padH - 26, it.h), lab, f, rgb(0x1B1F27), AL_LEFT | AL_VCENTER | AL_ELLIPSIS);
        p.icon("chevron-down", 16, x + it.w - 22, y + (it.h - 16) / 2, rgb(0x5B6170));
        p.restore(st);
        return;
    }
    const char* val = n->value ? n->value : "";
    int vl = n->value ? n->valueLen : 0;
    bool pass = n->tag == T_INPUT && !strcmp(type, "password");
    char masked[512];
    int caretB = imin(o.caret, vl);
    if (pass) {
        int k = 0, ck = 0;
        for (int i = 0; i < vl && k < 500; i = utf8Next(val, vl, i)) { if (i < o.caret) ++ck; masked[k++] = '*'; }
        masked[k] = 0; val = masked; vl = k; caretB = ck;
    }
    int tx = x + padH;
    if (n->tag == T_TEXTAREA) {
        int lh = lineHeight(f);
        int ly = y + 5;
        int s = 0;
        for (int i = 0; i <= vl; ++i) {
            if (i == vl || val[i] == '\n') {
                p.text(tx, ly, val + s, f, rgb(0x1B1F27), i - s);
                if (foc && o.caretOn && caretB >= s && caretB <= i)
                    p.fill(Rect(tx + caretX(f, val + s, i - s, caretB - s), ly + 1, 1, lh - 2), rgb(0x1B1F27));
                ly += lh; s = i + 1;
            }
        }
        if (!vl && n->attr("placeholder") && !foc) p.text(tx, y + 5, n->attr("placeholder"), f, rgb(0x9A9DA5));
    } else {
        int avail = it.w - 2 * padH;
        int cx = caretX(f, val, vl, caretB);
        int shift = cx > avail - 4 ? cx - avail + 4 : 0;
        int ty = y + (it.h - lineHeight(f)) / 2;
        if (vl) p.text(tx - shift, ty, val, f, rgb(0x1B1F27), vl);
        else if (n->attr("placeholder") && !foc) p.text(tx, ty, n->attr("placeholder"), f, rgb(0x9A9DA5));
        if (foc && o.caretOn) p.fill(Rect(tx + cx - shift, ty + 2, 1, lineHeight(f) - 4), rgb(0x1B1F27));
    }
    p.restore(st);
}
}

void paintLayout(ui::Painter& p, Layout& L, Page* page, int ox, int oy, int top, int bottom, const PaintOpts& o) {
    Painter::State clipStack[32];
    int nclip = 0;
    for (int i = 0; i < L.n; ++i) {
        const Item& it = L.items[i];
        if (it.kind == IT_CLIP) {
            if (nclip < 32) { clipStack[nclip++] = p.save(); p.clipRect(Rect(ox + it.x, oy + it.y, it.w, it.h)); }
            continue;
        }
        if (it.kind == IT_UNCLIP) { if (nclip) p.restore(clipStack[--nclip]); continue; }
        if (it.y > bottom || it.y + it.h < top) continue;
        int x = ox + it.x, y = oy + it.y;
        switch (it.kind) {
            case IT_BOX: {
                Rect r(x, y, it.w, it.h);
                int rad = imin(it.radius, imin(it.w, it.h) / 2);
                if (it.bg && alphaOf(it.bg)) {
                    if (rad > 0) p.fillRound(r, (float)rad, it.bg);
                    else p.fill(r, it.bg);
                }
                drawBgImage(p, page, it, x, y);
                bool uniform = it.bw[0] == it.bw[1] && it.bw[1] == it.bw[2] && it.bw[2] == it.bw[3] && it.bc[0] == it.bc[1] && it.bc[1] == it.bc[2] && it.bc[2] == it.bc[3];
                if (rad > 0 && uniform && it.bw[0]) {
                    if (alphaOf(it.bc[0])) p.strokeRound(r, (float)rad, (float)it.bw[0], it.bc[0]);
                } else {
                    if (it.bw[0] && alphaOf(it.bc[0])) p.fill(Rect(x, y, it.w, it.bw[0]), it.bc[0]);
                    if (it.bw[2] && alphaOf(it.bc[2])) p.fill(Rect(x, y + it.h - it.bw[2], it.w, it.bw[2]), it.bc[2]);
                    if (it.bw[3] && alphaOf(it.bc[3])) p.fill(Rect(x, y, it.bw[3], it.h), it.bc[3]);
                    if (it.bw[1] && alphaOf(it.bc[1])) p.fill(Rect(x + it.w - it.bw[1], y, it.bw[1], it.h), it.bc[1]);
                }
                break;
            }
            case IT_TEXT: {
                if (it.bg && alphaOf(it.bg)) p.fill(Rect(x - 1, y - 1, it.w + 2, it.h + 2), it.bg);
                bool hov = it.link && it.link == o.hoverLink;
                Color c = it.color;
                if (hov) c = mix(c | 0xFF000000u, rgb(0xC0392B), 90);
                p.textBaseline(x, y + it.asc, it.text, it.face, c, it.len);
                if (it.deco == 1 || hov) p.fill(Rect(x, y + it.asc + 2, it.w, 1), c);
                else if (it.deco == 2) p.fill(Rect(x, y + it.asc - ascent(it.face) / 3, it.w, 1), c);
                break;
            }
            case IT_IMAGE:
                drawImage(p, page, it, x, y);
                if (it.link && it.link == o.hoverLink) p.strokeRound(Rect(x - 1, y - 1, it.w + 2, it.h + 2), 2, 2, withAlpha(o.accent, 160));
                break;
            case IT_CONTROL: drawControl(p, it, x, y, o); break;
            case IT_BULLET: {
                float cx = x + it.w / 2.f, cy = y + it.h / 2.f, r = it.w / 2.f;
                if (it.bullet == L_DISC) p.fillCircle(cx, cy, r, it.color);
                else if (it.bullet == L_CIRCLE) p.strokeCircle(cx, cy, r - 0.5f, 1.2f, it.color);
                else p.fill(Rect(x, y, it.w, it.h), it.color);
                break;
            }
            default: break;
        }
    }
    while (nclip) p.restore(clipStack[--nclip]);
}
}
