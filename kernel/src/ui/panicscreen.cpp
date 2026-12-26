// ЫвакОС - экран критической ошибки.
//
// Коротко, без утешений: что случилось и что делать. Подробности остаются внизу, их
// удобно снять на телефон. Рисует это умирающая система, поэтому всё, что может
// сломаться, проверяет вызывающий: при второй ошибке он вернётся на простой текст.
#include "panicscreen.hpp"
#include "gfx.hpp"
#include "splash.hpp"
#include "../framebuffer.hpp"

namespace yvak::ui::panicscreen {
namespace {
const Color PAPER = rgb(0xF6F2EA), PAPER_LOW = rgb(0xEAE3D6), NAVY = rgb(0x203C54), RED = rgb(0xA7322B);
const Color SOFT = rgb(0x5B6470), CARD = rgb(0xFFFDF8), LINE = rgb(0xD8D0C0);
constexpr int MAX_LOG_LINES = 7;
constexpr int LOG_LINE_CAP = 118;

int row(Painter& p, int x, int y, int w, const char* key, const char* value) {
    p.text(x, y, key, font(14, 500), SOFT);
    p.textIn(Rect(x + 150, y - 2, w - 150, 22), value, font(14, 600), NAVY, AL_LEFT | AL_VCENTER | AL_ELLIPSIS);
    return y + 26;
}

void hex(u64 v, char* out) {
    static const char D[] = "0123456789ABCDEF";
    out[0] = '0'; out[1] = 'x';
    for (int i = 0; i < 16; ++i) out[2 + i] = D[(v >> (60 - i * 4)) & 15];
    out[18] = 0;
}

void paintLog(Painter& p, Rect r, const char* log) {
    const char* e = log;
    while (*e) ++e;
    const char* s = e;
    int lines = 0;
    while (s > log && lines <= MAX_LOG_LINES) { --s; if (*s == '\n') ++lines; }
    if (s > log) ++s;
    int y = r.y;
    char line[LOG_LINE_CAP + 1];
    while (*s && y + 18 <= r.bottom()) {
        int k = 0;
        while (*s && *s != '\n' && k < LOG_LINE_CAP) line[k++] = *s++;
        while (*s && *s != '\n') ++s;
        if (*s) ++s;
        line[k] = 0;
        p.textIn(Rect(r.x, y, r.w, 18), line, font(12, 400, MONO), SOFT, AL_LEFT | AL_VCENTER | AL_ELLIPSIS);
        y += 18;
    }
}
}

bool paint(const Info& in) {
    if (!fb::ready() || !fontsInit()) return false;
    fb::beginSharedScreen();
    const fb::Framebuffer& f = fb::get();
    Surface s;
    s.px = reinterpret_cast<u32*>(f.base);
    s.w = (int)f.width; s.h = (int)f.height;
    s.stride = (int)(f.pitch / 4);
    s.owned = false;
    if (!s.px || s.w < 640 || s.h < 480) return false;
    // Экран смерти считает в логических точках: на 4K иначе он вышел бы вдвое мельче.
    s.scale = fb::uiScale();
    const int W = s.w / s.scale, H = s.h / s.scale;

    Painter p(s);
    p.gradientV(s.rect(), PAPER, PAPER_LOW);
    int w = W < 1040 ? W - 64 : 960;
    int x = (W - w) / 2;
    int y = imax(40, H / 2 - 360);

    int logoW = 170;
    splash::paintLogo(s, x, y, logoW);
    int tx = x + logoW + 40, tw = w - logoW - 40;
    p.textWrap(Rect(tx, y + 4, tw, 100), "Произошла ошибка, несовместимая с жизнью", font(40, 800), NAVY, 48);
    p.text(tx, y + 112, "Перезагрузите компьютер.", font(20, 600), RED);
    y += 172;

    int cardH = in.log && in.log[0] ? 136 + MAX_LOG_LINES * 18 + 44 : 136;
    Rect card(x, y, w, cardH);
    p.fillRound(card, 14, CARD);
    p.strokeRound(card, 14, 1, LINE);
    int cx = x + 24, cw = w - 48, cy = y + 18;
    p.text(cx, cy, "Подробности", font(16, 600), NAVY);
    cy += 34;
    char a[20], b[20], c[20];
    hex(in.rip, a); hex(in.address, b); hex(in.errorCode, c);
    cy = row(p, cx, cy, cw, "Что случилось", in.reason);
    cy = row(p, cx, cy, cw, "Где", in.thread);
    int half = cw / 2;
    row(p, cx, cy, half, "Адрес кода", a);
    row(p, cx + half, cy, half, in.hasAddress ? "Адрес данных" : "Код ошибки", in.hasAddress ? b : c);
    cy += 34;
    if (in.log && in.log[0]) {
        p.fill(Rect(cx, cy - 4, cw, 1), LINE);
        p.text(cx, cy + 6, "Последние записи журнала", font(14, 500), SOFT);
        paintLog(p, Rect(cx, cy + 30, cw, MAX_LOG_LINES * 18), in.log);
    }
    fb::markDirtyAll();
    fb::present();
    return true;
}
}
