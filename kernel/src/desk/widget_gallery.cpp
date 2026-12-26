// ЫвакОС - галерея виджетов: колонка с живыми превью и поиском, как в Плазме.
#include "../ui/locale.hpp"
#include "applist.hpp"
#include "widgets_ext.hpp"
#include "../ui/image.hpp"
#include "../lib/string.h"

namespace yvak::desk {
namespace {
constexpr int MAX_KINDS = 40 + 32;     // встроенные, из таблицы и свои из Конструктора
constexpr int COLS = 3, TILE_W = 196, TILE_H = 208, PAD = 14, HEAD = 112;
constexpr int THUMB_W = 164, THUMB_H = 116;

u32 lowerCp(u32 c) {
    if (c >= 'A' && c <= 'Z') return c + 32;
    if (c == 0x401 || c == 0x451) return 0x435;      // Ё ищется и как Е
    if (c >= 0x410 && c <= 0x42F) return c + 32;
    return c;
}

bool hasWord(const char* hay, const char* nd) {
    if (!nd[0]) return true;
    int hl = (int)strlen(hay), nl = (int)strlen(nd);
    for (int i = 0; i < hl; i = utf8Next(hay, hl, i)) {
        int a = i, b = 0;
        while (b < nl && a < hl) {
            u32 ca, cb;
            int na = utf8Decode(hay + a, hl - a, ca), nb = utf8Decode(nd + b, nl - b, cb);
            if (lowerCp(ca) != lowerCp(cb)) break;
            a += na; b += nb;
        }
        if (b >= nl) return true;
    }
    return false;
}

class Gallery;
Gallery* g_open = nullptr;

class Gallery : public Form {
public:
    TextField* search;
    Button* closeB;
    Surface thumbs[MAX_KINDS];
    int shown[MAX_KINDS];
    int nshown = 0;
    int scroll = 0, hover = -1;

    Gallery() : Form("Виджеты", COLS * TILE_W + PAD * 2 + 8, 600, WF_POPUP | WF_TOPMOST | WF_NOTASKBAR) {
        // Там, где открыли: виджет потом ляжет на этот же экран.
        Rect wa = wm::pointerArea();
        frame = Rect(taskbarPos() == 3 ? wa.right() - frame.w - 8 : wa.x + 8, wa.y + 8, frame.w, wa.h - 16);
        radius = RADIUS_L;
        Gallery* self = this;
        search = add(new TextField("Найти виджет"));
        scopyIcon(search->icon, "search");
        search->r = Rect(PAD, 58, frame.w - PAD * 2, 42);
        search->onChange = [self]() { self->scroll = 0; self->filter(); };
        closeB = add(new Button("", BTN_ICON, "x"));
        closeB->r = Rect(frame.w - PAD - 36, 12, 36, 36);
        closeB->onClick = [self]() { self->destroy(); };
        setFocus(search);
        makeThumbs();
        filter();
    }

    ~Gallery() override {
        for (Surface& s : thumbs) s.release();
        g_open = nullptr;
    }

    static void scopyIcon(char* d, const char* s) { int i = 0; for (; s[i] && i < 31; ++i) d[i] = s[i]; d[i] = 0; }

    // Рисуем виджет в настоящем размере и уменьшаем: так превью никогда не
    // расходится с тем, что получится на столе.
    void makeThumbs() {
        int n = imin(widgetKindCount(), MAX_KINDS);
        for (int i = 0; i < n; ++i) {
            const WidgetInfo* wi = widgetKindAt(i);
            Surface full;
            if (!full.alloc(wi->w + 8, wi->h + 8)) continue;
            full.clear(0);
            Painter p(full);
            desktopPreviewWidget(p, wi->kind, Rect(0, 0, wi->w, wi->h));
            int tw = THUMB_W, th = full.h * THUMB_W / full.w;
            if (th > THUMB_H) { th = THUMB_H; tw = full.w * THUMB_H / full.h; }
            if (thumbs[i].alloc(tw, th)) scaleInto(full, thumbs[i], false);
            full.release();
        }
    }

    void filter() {
        nshown = 0;
        int n = imin(widgetKindCount(), MAX_KINDS);
        for (int i = 0; i < n; ++i) {
            const WidgetInfo* wi = widgetKindAt(i);
            // Ищем по обоим языкам: на английском столе виджет всё равно помнят и по-русски.
            const char* q = search->value();
            const char* desc = widgetKindDesc(wi->kind);
            if (hasWord(wi->name, q) || hasWord(desc, q) || hasWord(ui::locale::tr(wi->name), q) || hasWord(ui::locale::tr(desc), q)) shown[nshown++] = i;
        }
        invalidate();
    }

    Rect tile(int i) const { return Rect(PAD + (i % COLS) * TILE_W, HEAD + (i / COLS) * TILE_H - scroll, TILE_W - 8, TILE_H - 8); }
    int maxScroll() const { return imax(0, (nshown + COLS - 1) / COLS * TILE_H + HEAD + 8 - clientH()); }

    void paintContent(Painter& p) override {
        const Theme& t = theme();
        const Fonts& F = fonts();
        Painter::State st = p.save();
        p.clipRect(Rect(0, HEAD - 4, clientW(), clientH() - HEAD + 4));
        for (int i = 0; i < nshown; ++i) {
            Rect r = tile(i);
            if (r.bottom() < HEAD || r.y > clientH()) continue;
            int k = shown[i];
            const WidgetInfo* wi = widgetKindAt(k);
            if (i == hover) { p.fillRound(r, RADIUS_S, mix(t.menu, t.accent, 70)); p.strokeRound(r, RADIUS_S, 2, t.accent); }
            Surface& s = thumbs[k];
            if (s.px) p.blit(s, r.x + (r.w - s.w) / 2, r.y + 8 + (THUMB_H - s.h) / 2);
            else p.iconCentered(wi->icon, 48, Rect(r.x, r.y + 8, r.w, THUMB_H), t.text);
            p.textIn(Rect(r.x + 6, r.y + THUMB_H + 14, r.w - 12, 24), wi->name, F.bodySemi, t.text, AL_CENTER | AL_VCENTER | AL_ELLIPSIS);
            const char* d = widgetKindDesc(wi->kind);
            if (d[0]) p.textIn(Rect(r.x + 6, r.y + THUMB_H + 38, r.w - 12, 20), d, F.caption, t.textDim, AL_CENTER | AL_VCENTER | AL_ELLIPSIS);
        }
        p.restore(st);
        p.text(PAD, 18, "Виджеты", F.title, t.text);
    }

    void onMouseContent(const MouseEvent& e) override {
        int h = -1;
        for (int i = 0; i < nshown; ++i) if (e.y >= HEAD && tile(i).contains(e.x, e.y)) h = i;
        if (e.type == MOUSE_LEAVE) h = -1;
        if (h != hover) { hover = h; invalidate(); }
        if (e.type == MOUSE_WHEEL) {
            scroll = iclamp(scroll - e.wheel * 60, 0, maxScroll());
            invalidate();
        } else if (e.type == MOUSE_DOWN && e.button == BTN_LEFT && h >= 0) {
            pressed = h; pressX = e.x; pressY = e.y;
        } else if (e.type == MOUSE_MOVE && pressed >= 0 && (e.buttons & BTN_LEFT)) {
            if (imax(e.x - pressX, pressX - e.x) + imax(e.y - pressY, pressY - e.y) > DRAG_START) startWidgetDrag();
        } else if (e.type == MOUSE_UP) {
            if (pressed >= 0 && pressed == h) desktopAddWidget(widgetKindAt(shown[h])->kind, toScreen(frame.w / 2, frame.h / 2));
            pressed = -1;
        }
    }

    void onEscape() override { destroy(); }

private:
    static constexpr int DRAG_START = 6;
    int pressed = -1, pressX = 0, pressY = 0;

    // Виджет едет за мышью как файл, а принимает его рабочий стол под курсором.
    void startWidgetDrag() {
        static DragData d;
        d = DragData();
        const WidgetInfo* wi = widgetKindAt(shown[pressed]);
        d.count = 1;
        char num[12];
        numToText(wi->kind, num);
        int k = 0;
        for (const char* c = "widget:"; *c; ++c) d.paths[0][k++] = *c;
        for (const char* c = num; *c; ++c) d.paths[0][k++] = *c;
        d.paths[0][k] = 0;
        k = 0;
        for (const char* c = wi->name; *c && k < 94; ++c) d.label[k++] = *c;
        d.label[k] = 0;
        scopyIcon(d.icon, wi->icon);
        d.source = this;
        pressed = -1;
        wm::beginDrag(d);
    }
};
}

void widgetGalleryOpen() {
    if (g_open) { wm::raise(g_open); return; }
    desktopEditMode(true);
    g_open = new Gallery();
    wm::add(g_open, true);
}
void widgetGalleryClose() { if (g_open) g_open->destroy(); }
}
