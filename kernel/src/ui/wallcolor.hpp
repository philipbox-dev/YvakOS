// ЫвакОС - цвета рабочего стола из обоев: основной тон, акцент и светлота картинки.
// Только арифметика над точками, без окон: проверяет test_wallcolor на хосте.
//
// Перекраска интерфейса меняет у цвета оттенок и насыщенность, а светлоту оставляет
// как была в теме. Поэтому текст на окнах читается так же, как без подстройки:
// первая попытка смешивала с цветом обоев напрямую, и на "Плавке" серый текст тонул
// в рыжем заголовке.
#pragma once
#include "../types.h"

namespace yvak::wallcolor {

struct Palette {
    bool ok = false;        // картинка разобрана
    bool hasAccent = false; // нашёлся насыщенный цвет (у серых обоев его нет)
    u32 base = 0;           // самый частый тон, 0xRRGGBB
    u32 accent = 0;         // заметный насыщенный цвет, 0xRRGGBB (сырой, до подгонки)
    int lum = 0;            // средняя яркость 0..255
    bool dark() const { return lum < 118; }
};

struct Hsl { int h, s, l; };   // h в десятых долях градуса 0..3599, s и l 0..255

inline int imx(int a, int b) { return a > b ? a : b; }
inline int imn(int a, int b) { return a < b ? a : b; }

inline Hsl toHsl(u32 c) {
    int r = (int)((c >> 16) & 255), g = (int)((c >> 8) & 255), b = (int)(c & 255);
    int mx = imx(r, imx(g, b)), mn = imn(r, imn(g, b));
    Hsl o{ 0, 0, (mx + mn) / 2 };
    int d = mx - mn;
    if (!d) return o;
    int sum = mx + mn;
    o.s = o.l < 128 ? d * 255 / imx(1, sum) : d * 255 / imx(1, 510 - sum);
    if (o.s > 255) o.s = 255;
    int h;
    if (mx == r) h = 600 * (g - b) / d;
    else if (mx == g) h = 600 * (b - r) / d + 1200;
    else h = 600 * (r - g) / d + 2400;
    if (h < 0) h += 3600;
    o.h = h % 3600;
    return o;
}

inline int hueToRgb(int p, int q, int t) {   // p, q 0..255*255, t в десятых градуса
    if (t < 0) t += 3600;
    if (t >= 3600) t -= 3600;
    if (t < 600) return p + (q - p) * t / 600;
    if (t < 1800) return q;
    if (t < 2400) return p + (q - p) * (2400 - t) / 600;
    return p;
}

inline u32 fromHsl(Hsl c) {
    int s = imx(0, imn(255, c.s)), l = imx(0, imn(255, c.l));
    if (!s) return ((u32)l << 16) | ((u32)l << 8) | (u32)l;
    // Всё в 255*255, чтобы не терять точность на целых.
    int q = l < 128 ? l * (255 + s) : (l + s) * 255 - l * s;
    int p = 2 * l * 255 - q;
    int r = (hueToRgb(p, q, c.h + 1200) + 127) / 255, g = (hueToRgb(p, q, c.h) + 127) / 255, b = (hueToRgb(p, q, c.h - 1200) + 127) / 255;
    r = imx(0, imn(255, r)); g = imx(0, imn(255, g)); b = imx(0, imn(255, b));
    return ((u32)r << 16) | ((u32)g << 8) | (u32)b;
}

// Разбор картинки: px - точки 0xAARRGGBB построчно со stride. Смотрим не больше
// ~100x100 точек: обоям на 4K хватает с запасом, а пересчёт при смене обоев мгновенный.
inline Palette analyze(const u32* px, int w, int h, int stride) {
    Palette p;
    if (!px || w <= 0 || h <= 0) return p;
    static u32 cnt[4096], sr[4096], sg[4096], sb[4096];
    for (int i = 0; i < 4096; ++i) cnt[i] = sr[i] = sg[i] = sb[i] = 0;
    int sx = imx(1, w / 100), sy = imx(1, h / 100);
    // Оттенки по 10 градусов с весом по насыщенности: основной тон картинки. Самая
    // частая ячейка цвета для этого не годилась - на тёмных обоях это почти чёрный, а у
    // него оттенок случайный (у "Индустрии" вышел фиолетовый, у "Плавки" розовый).
    static u64 hueW[36], hueS[36], hueL[36];
    for (int i = 0; i < 36; ++i) hueW[i] = hueS[i] = hueL[i] = 0;
    u64 lumSum = 0, n = 0;
    for (int y = sy / 2; y < h; y += sy) {
        const u32* row = px + (u64)y * (u64)stride;
        for (int x = sx / 2; x < w; x += sx) {
            u32 c = row[x];
            u32 r = (c >> 16) & 255, g = (c >> 8) & 255, b = c & 255;
            int k = (int)(((r >> 4) << 8) | ((g >> 4) << 4) | (b >> 4));
            ++cnt[k]; sr[k] += r; sg[k] += g; sb[k] += b;
            lumSum += (r * 299 + g * 587 + b * 114) / 1000;
            ++n;
            Hsl hc = toHsl(c & 0xFFFFFF);
            if (hc.s >= 40 && hc.l >= 30 && hc.l <= 225) {
                int hb = hc.h / 100;
                hueW[hb] += (u64)hc.s; hueS[hb] += (u64)hc.s * (u64)hc.s; hueL[hb] += (u64)hc.s * (u64)hc.l;
            }
        }
    }
    if (!n) return p;
    p.ok = true;
    p.lum = (int)(lumSum / n);

    // Соседние ячейки сливаются: плавный градиент иначе рассыпается на десятки
    // маленьких и проигрывает одной большой серой.
    auto mean = [&](int k) -> u32 {
        u32 c = cnt[k] ? cnt[k] : 1;
        return ((sr[k] / c) << 16) | ((sg[k] / c) << 8) | (sb[k] / c);
    };
    auto near = [&](int k) -> u64 {
        int r = k >> 8, g = (k >> 4) & 15, b = k & 15;
        u64 s = 0;
        for (int dr = -1; dr <= 1; ++dr) for (int dg = -1; dg <= 1; ++dg) for (int db = -1; db <= 1; ++db) {
            int rr = r + dr, gg = g + dg, bb = b + db;
            if (rr < 0 || gg < 0 || bb < 0 || rr > 15 || gg > 15 || bb > 15) continue;
            s += cnt[(rr << 8) | (gg << 4) | bb] * ((dr | dg | db) ? 1u : 4u);
        }
        return s;
    };

    u64 bestBase = 0, bestAcc = 0;
    int kb = -1, ka = -1;
    for (int k = 0; k < 4096; ++k) {
        if (!cnt[k]) continue;
        u64 w0 = near(k);
        if (w0 > bestBase) { bestBase = w0; kb = k; }
        Hsl c = toHsl(mean(k));
        // Акцент: насыщенный и не слишком тёмный или белёсый; насыщенность в квадрате,
        // иначе побеждает большая блёклая заливка.
        if (c.s < 70 || c.l < 40 || c.l > 225) continue;
        u64 sc = w0 * (u64)c.s * (u64)c.s;
        if (c.l < 70) sc /= 2;
        if (sc > bestAcc) { bestAcc = sc; ka = k; }
    }
    p.base = kb >= 0 ? mean(kb) : 0x808080;
    {
        u64 best = 0, all = 0; int hb = -1;
        for (int i = 0; i < 36; ++i) {
            all += hueW[i];
            u64 wsum = hueW[i] * 2 + hueW[(i + 35) % 36] + hueW[(i + 1) % 36];
            if (wsum > best) { best = wsum; hb = i; }
        }
        // Окрашенных точек совсем мало (серые, чёрно-белые обои): тона нет, подкраски нет.
        if (hb >= 0 && all * 8 >= (u64)n * 40 / 8 && hueW[hb]) {
            u64 ws = 0, ss = 0, ls = 0, hs = 0;
            for (int d = -1; d <= 1; ++d) {
                int i = (hb + d + 36) % 36;
                ws += hueW[i]; ss += hueS[i]; ls += hueL[i]; hs += hueW[i] * (u64)(hb * 100 + d * 100 + 50 + 3600);
            }
            Hsl bc{ (int)((hs / ws) % 3600), (int)(ss / ws), (int)(ls / ws) };
            p.base = fromHsl(bc);
        } else {
            u32 l = (u32)p.lum;
            p.base = (l << 16) | (l << 8) | l;
        }
    }
    // Совсем редкий цвет акцентом не берём: блик на сером небе - не цвет обоев.
    if (ka >= 0 && near(ka) * 400 >= n) { p.hasAccent = true; p.accent = mean(ka); }
    return p;
}

// Акцент для интерфейса: оттенок с обоев, а насыщенность и светлота такие, чтобы на
// нём читался текст кнопки и он был виден на окне своей темы.
inline u32 uiAccent(u32 raw, bool darkTheme) {
    Hsl c = toHsl(raw);
    c.s = imx(c.s, 140);
    c.l = darkTheme ? imx(130, imn(c.l, 175)) : imx(85, imn(c.l, 135));
    return fromHsl(c);
}

// Цвет поверхности темы в оттенке обоев: светлота своя, оттенок чужой, насыщенность
// не больше maxSat (0..255). Серые обои (base без насыщенности) ничего не меняют.
inline u32 tint(u32 surface, u32 base, int maxSat) {
    Hsl b = toHsl(base), s = toHsl(surface);
    if (b.s < 12) return surface & 0xFFFFFF;
    Hsl o{ b.h, imn(maxSat, imx(b.s, maxSat / 2)), s.l };
    return fromHsl(o);
}
}
