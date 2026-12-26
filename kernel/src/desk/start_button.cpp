// ЫвакОС - кнопка "Пуск" (см. start_button.hpp).
#include "../ui/bevel.hpp"
#include "start_button.hpp"
#include "../ui/image.hpp"
#include "../lib/string.h"

namespace yvak::desk {
namespace {
// "logo" и "letter" рисуются особо, "image" это своя картинка, остальное имена значков.
struct Choice { const char* id; const char* label; };
constexpr Choice CHOICES[] = {
    { "logo", "Логотип ЫвакОС" }, { "letter", "Буква Ы" }, { "image", "Своя картинка" },
    { "layout-grid", "Сетка" }, { "menu", "Три полоски" }, { "house", "Домик" },
    { "sparkles", "Искры" }, { "star", "Звезда" }, { "sun", "Солнце" }, { "moon", "Луна" },
    { "terminal", "Терминал" }, { "cpu", "Процессор" }, { "gamepad-2", "Геймпад" },
    { "power", "Кнопка питания" }, { "palette", "Палитра" }, { "brain", "Мозг" },
};
constexpr int NCHOICES = sizeof(CHOICES) / sizeof(CHOICES[0]);

// Своя картинка грузится один раз и лежит готовой под нужный размер.
struct Pic { char path[256] = ""; u64 size = 0; int side = 0; Surface s; bool bad = false; };
Pic g_pic;

const Surface* customPicture(int side) {
    const char* path = cfg("start.image", "");
    fs::Node* n = path[0] ? fs::resolve(path, nullptr) : nullptr;
    if (!n || n->isDir) return nullptr;
    u64 sz = fs::sizeOf(n);
    if (!strcmp(g_pic.path, path) && g_pic.size == sz && g_pic.side == side) return g_pic.bad ? nullptr : &g_pic.s;
    g_pic.s.release();
    int k = 0; for (; path[k] && k < 255; ++k) g_pic.path[k] = path[k]; g_pic.path[k] = 0;
    g_pic.size = sz; g_pic.side = side; g_pic.bad = true;
    if (!sz || sz > (16ull << 20)) return nullptr;
    u8* buf = static_cast<u8*>(allocBytes(sz));
    if (!buf) return nullptr;
    Surface src;
    if (fs::readAt(n, 0, buf, sz) == (i64)sz && decodeImage(buf, sz, src) && g_pic.s.alloc(side, side)) {
        scaleInto(src, g_pic.s, true);
        g_pic.bad = false;
    }
    src.release();
    freeBytes(buf);
    return g_pic.bad ? nullptr : &g_pic.s;
}

const char* currentId() { return CHOICES[startIconIndex()].id; }
}

int startIconCount() { return NCHOICES; }
const char* startIconLabel(int i) { return i >= 0 && i < NCHOICES ? CHOICES[i].label : ""; }

int startIconIndex() {
    const char* id = cfg("start.icon", "logo");
    for (int i = 0; i < NCHOICES; ++i) if (!strcmp(CHOICES[i].id, id)) return i;
    return 0;
}

void setStartIcon(int i) {
    if (i < 0 || i >= NCHOICES) return;
    setCfg("start.icon", CHOICES[i].id);
    taskbarChanged();
}

void setStartIconByName(const char* v) {
    if (!v || !v[0]) return;
    if (v[0] == '/' || v[0] == '~') { setStartImage(v); return; }
    for (int i = 0; i < NCHOICES; ++i) if (!strcmp(CHOICES[i].id, v)) { setStartIcon(i); return; }
}

void setStartImage(const char* path) {
    setCfg("start.image", path ? path : "");
    setCfg("start.icon", "image");
    taskbarChanged();
}

const char* startLabel() { return cfg("start.label", ""); }
void setStartLabel(const char* text) { setCfg("start.label", text ? text : ""); taskbarChanged(); }

int startButtonWidth(int side, bool vertical) {
    const char* l = startLabel();
    if (vertical || !l[0]) return side;
    return side + textWidth(fonts().bold, l) + 16;
}

void paintStartButton(Painter& p, Rect r, bool hover, bool vertical) {
    const Theme& t = theme();
    const char* id = currentId();
    const char* label = vertical ? "" : startLabel();
    int side = r.h;
    Rect ic(r.x, r.y, side, side);
    bool paper = !strcmp(id, "logo") && hasLogo();
    if (t.bevel) {
        // 95-й: серая выпуклая кнопка, значок цветом акцента, подпись жирным чёрным.
        Rect in = bevel::button(p, r.inset(2), t.window, false, t);
        Rect bic(in.x + 2, in.y, in.h, in.h);
        if (!strcmp(id, "letter") || !strcmp(id, "logo") || !strcmp(id, "image"))
            p.textIn(bic, "Ы", font(22, BOLD), t.accent, AL_CENTER | AL_VCENTER);
        else p.iconCentered(id, iclamp(in.h * 3 / 5, 16, 28), bic, t.accent);
        if (label[0]) p.textIn(Rect(bic.right(), in.y, in.right() - bic.right() - 4, in.h), label, fonts().bold, t.text, AL_LEFT | AL_VCENTER | AL_ELLIPSIS);
        return;
    }
    p.fillRound(r, RADIUS_S, paper ? (hover ? t.hover : rgb(0xFBF7EE)) : (hover ? t.accentHover : t.accent));
    Color fg = paper ? rgb(0x161B26) : t.onAccent;
    if (paper) drawLogo(p, ic.inset(5));
    else if (!strcmp(id, "image")) {
        if (const Surface* s = customPicture((side - 8) * p.pixelScale())) p.blitScaledRound(*s, ic.inset(4), RADIUS_S - 2);
        else p.textIn(ic, "Ы", font(24, BOLD), fg, AL_CENTER | AL_VCENTER);
    } else if (!strcmp(id, "letter") || !strcmp(id, "logo")) p.textIn(ic, "Ы", font(24, BOLD), fg, AL_CENTER | AL_VCENTER);
    else p.iconCentered(id, iclamp(side * 3 / 5, 16, 32), ic, fg);
    if (label[0]) p.textIn(Rect(r.x + side - 4, r.y, r.w - side, r.h), label, fonts().bold, fg, AL_LEFT | AL_VCENTER | AL_ELLIPSIS);
    p.strokeRound(r, RADIUS_S, 2, t.ink);
}
}
