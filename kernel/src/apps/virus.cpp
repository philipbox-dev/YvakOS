// ЫвакОС - "вирус": реальная порча живого фреймбуфера, черепа, кровь, звук, зависание.
// Деструктивный эффект для виртуальной машины; перезагрузка всё восстанавливает.
#include "virus.hpp"
#include "../framebuffer.hpp"
#include "../font.hpp"
#include "../cpu/pit.hpp"
#include "../drivers/speaker.hpp"

namespace yvak::virus {

using namespace yvak;

namespace {

u32 g_seed = 0x1badb002;
inline u32 rnd() { g_seed = g_seed * 1103515245u + 12345u; return g_seed >> 8; }

inline void px(const fb::Framebuffer& f, u64 x, u64 y, u32 c) {
    if (x < f.width && y < f.height)
        *reinterpret_cast<volatile u32*>(f.base + y * f.pitch + x * 4) = c;
}
inline u32 getpx(const fb::Framebuffer& f, u64 x, u64 y) {
    if (x < f.width && y < f.height)
        return *reinterpret_cast<volatile u32*>(f.base + y * f.pitch + x * 4);
    return 0;
}

void delayMs(u64 ms) {
    u64 hz = pit::hz() ? pit::hz() : 100;
    u64 ticks = (ms * hz) / 1000 + 1;
    u64 s = pit::ticks();
    while (pit::ticks() - s < ticks) asm volatile("pause");
}

void block(const fb::Framebuffer& f, u64 x, u64 y, u64 w, u64 h, u32 c) {
    for (u64 yy = y; yy < y + h && yy < f.height; ++yy)
        for (u64 xx = x; xx < x + w && xx < f.width; ++xx) px(f, xx, yy, c);
}

void text(const fb::Framebuffer& f, u64 x, u64 y, const char* s, u32 color, int scale) {
    u32 gw = font::width();
    while (*s) {
        u32 cp = 0; s += font::decodeUtf8(s, cp);
        font::blitGlyph(cp, x, y, [&](u64 dx, u64 dy, u8 cov) {
            if (cov <= 128) return;   // грубый порог - шутке идёт блочность, не сглаживание
            u64 rx = dx - x, ry = dy - y;
            block(f, x + rx * scale, y + ry * scale, scale, scale, color);
        });
        x += gw * scale;
    }
}

// ---- Череп (блочный рисунок) ----
const char* kSkull[] = {
    "                 uuuuuuu",
    "             uu$$$$$$$$$$$uu",
    "          uu$$$$$$$$$$$$$$$$$uu",
    "         u$$$$$$$$$$$$$$$$$$$$$u",
    "        u$$$$$$$$$$$$$$$$$$$$$$$u",
    "       u$$$$$$$$$$$$$$$$$$$$$$$$$u",
    "       u$$$$$$$$$$$$$$$$$$$$$$$$$u",
    "       u$$$$\"   \"$$$\"   \"$$$$$$u",
    "       \"$$$$\"      u$u       $$$$\"",
    "        $$$u       u$u       u$$$",
    "        $$$u      u$$$u      u$$$",
    "         \"$$$$uu$$$   $$$uu$$$$\"",
    "          \"$$$$$$$\"   \"$$$$$$$\"",
    "            u$$$$$$$u$$$$$$$u",
    "             u$\"$\"$\"$\"$\"$\"$u",
    "  uuu        $$u$ $ $ $ $u$$       uuu",
    " u$$$$        $$$$$u$u$u$$$       u$$$$",
    "  $$$$$uu      \"$$$$$$$$$\"     uu$$$$$$",
    "u$$$$$$$$$$$uu    \"\"\"\"\"    uuuu$$$$$$$$$$",
    "$$$$\"\"\"$$$$$$$$$$uuu   uu$$$$$$$$$\"\"\"$$$\"",
    " \"\"\"      \"\"$$$$$$$$$$$uu \"\"$\"\"\"",
    "           uuuu \"\"$$$$$$$$$$uuu",
    "  u$$$uuu$$$$$$$$$uu \"\"$$$$$$$$$$$uuu$$$",
    "  $$$$$$$$$$\"\"\"           \"\"$$$$$$$$$$$\"",
    "   \"$$$$$\"                      \"\"$$$$\"\"",
    "     $$$\"                         $$$$\""
};
void skull(const fb::Framebuffer& f, u64 x, u64 y, int s, u32 bone) {
    int rows = (int)(sizeof(kSkull) / sizeof(kSkull[0]));
    for (int r = 0; r < rows; ++r)
        for (int c = 0; kSkull[r][c]; ++c)
            if (kSkull[r][c] != ' ')                       // силуэт по ASCII-арту
                block(f, x + c * s, y + r * s, s, s, bone);
}

void glitchBlocks(const fb::Framebuffer& f, int n) {
    for (int i = 0; i < n; ++i)
        block(f, rnd() % f.width, rnd() % f.height, 8 + rnd() % 160, 4 + rnd() % 40, rnd() | 0x202020);
}
void noiseBands(const fb::Framebuffer& f, int bands) {
    for (int b = 0; b < bands; ++b) {
        u64 y0 = rnd() % f.height, h = 2 + rnd() % 30;
        for (u64 y = y0; y < y0 + h && y < f.height; ++y)
            for (u64 x = 0; x < f.width; ++x) px(f, x, y, rnd());
    }
}
void melt(const fb::Framebuffer& f, int bands) {
    for (int b = 0; b < bands; ++b) {
        u64 x0 = rnd() % f.width, w = 20 + rnd() % 200, shift = 1 + rnd() % 6;
        for (u64 y = f.height - 1; y > shift; --y)
            for (u64 x = x0; x < x0 + w && x < f.width; ++x)
                px(f, x, y, getpx(f, x, y - shift));
    }
}
void corrupt(const fb::Framebuffer& f) {
    u64 x0 = rnd() % f.width, y0 = rnd() % f.height, w = rnd() % 300, h = rnd() % 120;
    u32 mask = rnd();
    for (u64 y = y0; y < y0 + h && y < f.height; ++y)
        for (u64 x = x0; x < x0 + w && x < f.width; ++x)
            px(f, x, y, getpx(f, x, y) ^ mask);
}

// ---- Капающая кровь ----
struct Drip { u64 x; u64 len; u64 speed; };
Drip g_drip[40];
int  g_ndrip = 0;
void bloodInit(const fb::Framebuffer& f) {
    g_ndrip = 36;
    for (int i = 0; i < g_ndrip; ++i) g_drip[i] = { rnd() % f.width, 0, 3 + rnd() % 9 };
}
void bloodFrame(const fb::Framebuffer& f) {
    for (int i = 0; i < g_ndrip; ++i) {
        Drip& d = g_drip[i];
        d.len += d.speed;
        if (d.len > f.height) { d.len = 0; d.x = rnd() % f.width; d.speed = 3 + rnd() % 9; }
        for (u64 y = 0; y < d.len && y < f.height; ++y) { px(f, d.x, y, 0x600000); px(f, d.x + 1, y, 0x700000); }
        block(f, d.x - 1, d.len, 4, 7, 0xCC0000);   // капля
    }
}

// ---- "Матрица": столбцы glitch-символов ----
void matrix(const fb::Framebuffer& f) {
    const char* hex = "0123456789ABCDEF#@%$";
    for (int i = 0; i < 60; ++i) {
        char b[2] = { hex[rnd() % 20], 0 };
        text(f, rnd() % f.width, rnd() % f.height, b, 0x00FF44, 1 + rnd() % 2);
    }
}

void jitter(const fb::Framebuffer& f, const char* s, int scale, u32 c) {
    u64 x = (f.width / 2) - 140 + (rnd() % 50) - 25;
    u64 y = (f.height / 2) - 50 + (rnd() % 36) - 18;
    text(f, x, y, s, c, scale);
}

} // namespace

[[noreturn]] void unleash() {
    const fb::Framebuffer& f = fb::get();
    g_seed ^= pit::ticks() | 1;

    // Фаза 1 - заражение крадётся (≈2 с): глитчи + "матрица".
    for (int frame = 0; frame < 50; ++frame) {
        glitchBlocks(f, 2 + frame / 6);
        matrix(f);
        if (frame % 8 == 0) { jitter(f, "ZARAZHENIE...", 2, 0x33FF33); speaker::tone(120 + rnd() % 80); }
        if (frame % 8 == 4) speaker::silence();
        fb::markDirtyAll(); fb::present();
        delayMs(20);
    }

    // Фаза 2 - система плавится + кровь (≈2.5 с).
    bloodInit(f);
    for (int frame = 0; frame < 60; ++frame) {
        melt(f, 3); noiseBands(f, 2); corrupt(f); glitchBlocks(f, 8);
        bloodFrame(f);
        skull(f, f.width / 2 - 80, 120, 12, 0xD8D0C0);     // череп сверху
        if (frame % 4 == 0) jitter(f, "СИСТЕМА ВЗЛОМАНА", 3, 0xFF2020);
        speaker::tone((frame & 1) ? 220 : 90);             // вой (две частоты)
        fb::markDirtyAll(); fb::present();
        delayMs(20);
    }

    // Фаза 3 - уничтожение (≈2 с): шум, строб, черепа, убывающая сирена.
    for (int frame = 0; frame < 50; ++frame) {
        noiseBands(f, 10); melt(f, 6); bloodFrame(f);
        if (frame % 3 == 0) fb::clear(rnd());              // строб
        skull(f, f.width / 2 - 130, f.height / 2 - 120, 18, 0xFFFFFF);
        skull(f, 80, 80, 8, 0xFF4040);
        skull(f, f.width - 200, 80, 8, 0xFF4040);
        jitter(f, "ВИРУС ЫВАК-666", 4, rnd() | 0x808080);
        speaker::tone(900 - frame * 16);                   // сирена вниз
        fb::markDirtyAll(); fb::present();
        delayMs(10);
    }

    // Финал - экран смерти + череп + вечный гул, ядро намертво.
    fb::clear(0x000000);
    u64 cx = f.width / 2, cy = f.height / 2;
    skull(f, cx - 90, cy - 240, 14, 0x990000);
    text(f, cx - 200, cy - 40, "СИСТЕМА МЕРТВА", 0xBE0000, 4);
    text(f, cx - 230, cy + 40, "Ядро уничтожено вирусом ЫВАК-666.", 0x880000, 2);
    text(f, cx - 240, cy + 70, "Перезагрузите машину (reset).", 0x550000, 2);
    speaker::tone(55);   // низкий гул смерти - не выключаем (до reset)
    fb::markDirtyAll(); fb::present();

    asm volatile("cli");
    for (;;) asm volatile("hlt");
}

} // namespace yvak::virus
