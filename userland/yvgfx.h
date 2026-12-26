// ЫвакОС - графика для программ кольца 3: свой кадр в памяти и yv_blit одним вызовом.
// Плавающей точки у программ нет (собираются без SSE), поэтому всё в целых числах:
// углы - 1024 деления на оборот, синус в формате 2.14 (16384 = 1.0), координаты 3D
// в 16.16. Так считали демо на 386-х, и шестерёнки крутятся не хуже.
#ifndef YVGFX_H
#define YVGFX_H
#include "yvakos.h"

#define YG_ONE   16384          // 1.0 для синуса
#define YG_ANG   1024           // углов на полный оборот
#define YG_FX    16             // сдвиг фиксированной точки 16.16

static const short yg_sin_tab[1024] = {
0, 101, 201, 302, 402, 503, 603, 704, 804, 904, 1005, 1105, 1205, 1306, 1406, 1506,
1606, 1706, 1806, 1906, 2006, 2105, 2205, 2305, 2404, 2503, 2603, 2702, 2801, 2900, 2999, 3098,
3196, 3295, 3393, 3492, 3590, 3688, 3786, 3883, 3981, 4078, 4176, 4273, 4370, 4467, 4563, 4660,
4756, 4852, 4948, 5044, 5139, 5235, 5330, 5425, 5520, 5614, 5708, 5803, 5897, 5990, 6084, 6177,
6270, 6363, 6455, 6547, 6639, 6731, 6823, 6914, 7005, 7096, 7186, 7276, 7366, 7456, 7545, 7635,
7723, 7812, 7900, 7988, 8076, 8163, 8250, 8337, 8423, 8509, 8595, 8680, 8765, 8850, 8935, 9019,
9102, 9186, 9269, 9352, 9434, 9516, 9598, 9679, 9760, 9841, 9921, 10001, 10080, 10159, 10238, 10316,
10394, 10471, 10549, 10625, 10702, 10778, 10853, 10928, 11003, 11077, 11151, 11224, 11297, 11370, 11442, 11514,
11585, 11656, 11727, 11797, 11866, 11935, 12004, 12072, 12140, 12207, 12274, 12340, 12406, 12472, 12537, 12601,
12665, 12729, 12792, 12854, 12916, 12978, 13039, 13100, 13160, 13219, 13279, 13337, 13395, 13453, 13510, 13567,
13623, 13678, 13733, 13788, 13842, 13896, 13949, 14001, 14053, 14104, 14155, 14206, 14256, 14305, 14354, 14402,
14449, 14497, 14543, 14589, 14635, 14680, 14724, 14768, 14811, 14854, 14896, 14937, 14978, 15019, 15059, 15098,
15137, 15175, 15213, 15250, 15286, 15322, 15357, 15392, 15426, 15460, 15493, 15525, 15557, 15588, 15619, 15649,
15679, 15707, 15736, 15763, 15791, 15817, 15843, 15868, 15893, 15917, 15941, 15964, 15986, 16008, 16029, 16049,
16069, 16088, 16107, 16125, 16143, 16160, 16176, 16192, 16207, 16221, 16235, 16248, 16261, 16273, 16284, 16295,
16305, 16315, 16324, 16332, 16340, 16347, 16353, 16359, 16364, 16369, 16373, 16376, 16379, 16381, 16383, 16384,
16384, 16384, 16383, 16381, 16379, 16376, 16373, 16369, 16364, 16359, 16353, 16347, 16340, 16332, 16324, 16315,
16305, 16295, 16284, 16273, 16261, 16248, 16235, 16221, 16207, 16192, 16176, 16160, 16143, 16125, 16107, 16088,
16069, 16049, 16029, 16008, 15986, 15964, 15941, 15917, 15893, 15868, 15843, 15817, 15791, 15763, 15736, 15707,
15679, 15649, 15619, 15588, 15557, 15525, 15493, 15460, 15426, 15392, 15357, 15322, 15286, 15250, 15213, 15175,
15137, 15098, 15059, 15019, 14978, 14937, 14896, 14854, 14811, 14768, 14724, 14680, 14635, 14589, 14543, 14497,
14449, 14402, 14354, 14305, 14256, 14206, 14155, 14104, 14053, 14001, 13949, 13896, 13842, 13788, 13733, 13678,
13623, 13567, 13510, 13453, 13395, 13337, 13279, 13219, 13160, 13100, 13039, 12978, 12916, 12854, 12792, 12729,
12665, 12601, 12537, 12472, 12406, 12340, 12274, 12207, 12140, 12072, 12004, 11935, 11866, 11797, 11727, 11656,
11585, 11514, 11442, 11370, 11297, 11224, 11151, 11077, 11003, 10928, 10853, 10778, 10702, 10625, 10549, 10471,
10394, 10316, 10238, 10159, 10080, 10001, 9921, 9841, 9760, 9679, 9598, 9516, 9434, 9352, 9269, 9186,
9102, 9019, 8935, 8850, 8765, 8680, 8595, 8509, 8423, 8337, 8250, 8163, 8076, 7988, 7900, 7812,
7723, 7635, 7545, 7456, 7366, 7276, 7186, 7096, 7005, 6914, 6823, 6731, 6639, 6547, 6455, 6363,
6270, 6177, 6084, 5990, 5897, 5803, 5708, 5614, 5520, 5425, 5330, 5235, 5139, 5044, 4948, 4852,
4756, 4660, 4563, 4467, 4370, 4273, 4176, 4078, 3981, 3883, 3786, 3688, 3590, 3492, 3393, 3295,
3196, 3098, 2999, 2900, 2801, 2702, 2603, 2503, 2404, 2305, 2205, 2105, 2006, 1906, 1806, 1706,
1606, 1506, 1406, 1306, 1205, 1105, 1005, 904, 804, 704, 603, 503, 402, 302, 201, 101,
0, -101, -201, -302, -402, -503, -603, -704, -804, -904, -1005, -1105, -1205, -1306, -1406, -1506,
-1606, -1706, -1806, -1906, -2006, -2105, -2205, -2305, -2404, -2503, -2603, -2702, -2801, -2900, -2999, -3098,
-3196, -3295, -3393, -3492, -3590, -3688, -3786, -3883, -3981, -4078, -4176, -4273, -4370, -4467, -4563, -4660,
-4756, -4852, -4948, -5044, -5139, -5235, -5330, -5425, -5520, -5614, -5708, -5803, -5897, -5990, -6084, -6177,
-6270, -6363, -6455, -6547, -6639, -6731, -6823, -6914, -7005, -7096, -7186, -7276, -7366, -7456, -7545, -7635,
-7723, -7812, -7900, -7988, -8076, -8163, -8250, -8337, -8423, -8509, -8595, -8680, -8765, -8850, -8935, -9019,
-9102, -9186, -9269, -9352, -9434, -9516, -9598, -9679, -9760, -9841, -9921, -10001, -10080, -10159, -10238, -10316,
-10394, -10471, -10549, -10625, -10702, -10778, -10853, -10928, -11003, -11077, -11151, -11224, -11297, -11370, -11442, -11514,
-11585, -11656, -11727, -11797, -11866, -11935, -12004, -12072, -12140, -12207, -12274, -12340, -12406, -12472, -12537, -12601,
-12665, -12729, -12792, -12854, -12916, -12978, -13039, -13100, -13160, -13219, -13279, -13337, -13395, -13453, -13510, -13567,
-13623, -13678, -13733, -13788, -13842, -13896, -13949, -14001, -14053, -14104, -14155, -14206, -14256, -14305, -14354, -14402,
-14449, -14497, -14543, -14589, -14635, -14680, -14724, -14768, -14811, -14854, -14896, -14937, -14978, -15019, -15059, -15098,
-15137, -15175, -15213, -15250, -15286, -15322, -15357, -15392, -15426, -15460, -15493, -15525, -15557, -15588, -15619, -15649,
-15679, -15707, -15736, -15763, -15791, -15817, -15843, -15868, -15893, -15917, -15941, -15964, -15986, -16008, -16029, -16049,
-16069, -16088, -16107, -16125, -16143, -16160, -16176, -16192, -16207, -16221, -16235, -16248, -16261, -16273, -16284, -16295,
-16305, -16315, -16324, -16332, -16340, -16347, -16353, -16359, -16364, -16369, -16373, -16376, -16379, -16381, -16383, -16384,
-16384, -16384, -16383, -16381, -16379, -16376, -16373, -16369, -16364, -16359, -16353, -16347, -16340, -16332, -16324, -16315,
-16305, -16295, -16284, -16273, -16261, -16248, -16235, -16221, -16207, -16192, -16176, -16160, -16143, -16125, -16107, -16088,
-16069, -16049, -16029, -16008, -15986, -15964, -15941, -15917, -15893, -15868, -15843, -15817, -15791, -15763, -15736, -15707,
-15679, -15649, -15619, -15588, -15557, -15525, -15493, -15460, -15426, -15392, -15357, -15322, -15286, -15250, -15213, -15175,
-15137, -15098, -15059, -15019, -14978, -14937, -14896, -14854, -14811, -14768, -14724, -14680, -14635, -14589, -14543, -14497,
-14449, -14402, -14354, -14305, -14256, -14206, -14155, -14104, -14053, -14001, -13949, -13896, -13842, -13788, -13733, -13678,
-13623, -13567, -13510, -13453, -13395, -13337, -13279, -13219, -13160, -13100, -13039, -12978, -12916, -12854, -12792, -12729,
-12665, -12601, -12537, -12472, -12406, -12340, -12274, -12207, -12140, -12072, -12004, -11935, -11866, -11797, -11727, -11656,
-11585, -11514, -11442, -11370, -11297, -11224, -11151, -11077, -11003, -10928, -10853, -10778, -10702, -10625, -10549, -10471,
-10394, -10316, -10238, -10159, -10080, -10001, -9921, -9841, -9760, -9679, -9598, -9516, -9434, -9352, -9269, -9186,
-9102, -9019, -8935, -8850, -8765, -8680, -8595, -8509, -8423, -8337, -8250, -8163, -8076, -7988, -7900, -7812,
-7723, -7635, -7545, -7456, -7366, -7276, -7186, -7096, -7005, -6914, -6823, -6731, -6639, -6547, -6455, -6363,
-6270, -6177, -6084, -5990, -5897, -5803, -5708, -5614, -5520, -5425, -5330, -5235, -5139, -5044, -4948, -4852,
-4756, -4660, -4563, -4467, -4370, -4273, -4176, -4078, -3981, -3883, -3786, -3688, -3590, -3492, -3393, -3295,
-3196, -3098, -2999, -2900, -2801, -2702, -2603, -2503, -2404, -2305, -2205, -2105, -2006, -1906, -1806, -1706,
-1606, -1506, -1406, -1306, -1205, -1105, -1005, -904, -804, -704, -603, -503, -402, -302, -201, -101
};
static inline int yg_sin(int a) { return yg_sin_tab[a & 1023]; }
static inline int yg_cos(int a) { return yg_sin_tab[(a + 256) & 1023]; }

// w, h - размер, в котором рисует программа ("расчётный", например 640x400).
// rw, rh - настоящий размер буфера в точках. ox, oy, s - вид: смещение и масштаб
// (s = 256 значит 1:1). У yg_fb_init вид 1:1, у yg_frame (ниже) - по окну.
typedef struct { u32* px; int w, h; unsigned short* z; int rw, rh, ox, oy, s; } yg_fb;
// Кадр только так, по полям. "yg_fb f = { px, W, H, 0 }" компилятор может сложить в
// константу с готовым адресом px, а программа грузится по другому адресу и упадёт.
static inline void yg_fb_init(yg_fb* f, u32* px, int w, int h, unsigned short* z) {
    *(u32* volatile*)&f->px = px;
    f->w = w; f->h = h;
    *(unsigned short* volatile*)&f->z = z;
    f->rw = w; f->rh = h; f->ox = 0; f->oy = 0; f->s = 256;
}
// Перевод расчётных координат в точки буфера.
static inline int yg_tx(const yg_fb* f, int x) { return f->ox + (int)(((long long)x * f->s) >> 8); }
static inline int yg_ty(const yg_fb* f, int y) { return f->oy + (int)(((long long)y * f->s) >> 8); }
static inline int yg_tl(const yg_fb* f, int v) { int r = (int)(((long long)v * f->s + 128) >> 8); return v > 0 && r < 1 ? 1 : r; }

static inline int yg_abs(int v) { return v < 0 ? -v : v; }
static inline int yg_min(int a, int b) { return a < b ? a : b; }
static inline int yg_max(int a, int b) { return a > b ? a : b; }
static inline int yg_clamp(int v, int lo, int hi) { return v < lo ? lo : v > hi ? hi : v; }

// Целый квадратный корень: для длин и нормалей.
static inline u32 yg_isqrt(u64 v) {
    u64 r = 0, bit = (u64)1 << 62;
    while (bit > v) bit >>= 2;
    while (bit) {
        if (v >= r + bit) { v -= r + bit; r = (r >> 1) + bit; } else r >>= 1;
        bit >>= 2;
    }
    return (u32)r;
}

// Цвет, умноженный на яркость 0..256.
static inline u32 yg_shade(u32 c, int k) {
    if (k < 0) k = 0; if (k > 256) k = 256;
    u32 r = ((c >> 16) & 255) * (u32)k >> 8, g = ((c >> 8) & 255) * (u32)k >> 8, b = (c & 255) * (u32)k >> 8;
    return (r << 16) | (g << 8) | b;
}
// Смесь a и b, t от 0 (a) до 256 (b).
static inline u32 yg_mix(u32 a, u32 b, int t) {
    if (t < 0) t = 0; if (t > 256) t = 256;
    u32 it = 256 - (u32)t;
    u32 r = (((a >> 16) & 255) * it + ((b >> 16) & 255) * (u32)t) >> 8;
    u32 g = (((a >> 8) & 255) * it + ((b >> 8) & 255) * (u32)t) >> 8;
    u32 bl = ((a & 255) * it + (b & 255) * (u32)t) >> 8;
    return (r << 16) | (g << 8) | bl;
}

static inline void yg_clear(yg_fb* f, u32 c) { u64 n = (u64)f->rw * f->rh; for (u64 i = 0; i < n; ++i) f->px[i] = c; }
static inline void yg_zclear(yg_fb* f) { u64 n = (u64)f->rw * f->rh; for (u64 i = 0; i < n; ++i) f->z[i] = 0xFFFF; }

// Прямоугольник уже в точках буфера, с обрезкой.
static inline void yg_raw_rect(yg_fb* f, int x0, int y0, int x1, int y1, u32 c, int alpha) {
    x0 = yg_max(0, x0); y0 = yg_max(0, y0); x1 = yg_min(f->rw, x1); y1 = yg_min(f->rh, y1);
    for (int yy = y0; yy < y1; ++yy) {
        u32* r = f->px + yy * f->rw;
        if (alpha >= 256) for (int xx = x0; xx < x1; ++xx) r[xx] = c;
        else for (int xx = x0; xx < x1; ++xx) r[xx] = yg_mix(r[xx], c, alpha);
    }
}
// Расчётный отрезок [a, a+len) в точки. Отрезок во всю ширину (высоту) расчётного кадра
// тянется на всё окно: фон, затемнение под диалогом и плашка не оставляют полос по краям.
static inline void yg_span(const yg_fb* f, int a, int len, int full, int real, int vert, int* o0, int* o1) {
    if (a <= 0 && a + len >= full) { *o0 = 0; *o1 = real; return; }
    *o0 = vert ? yg_ty(f, a) : yg_tx(f, a);
    *o1 = vert ? yg_ty(f, a + len) : yg_tx(f, a + len);
    if (len > 0 && *o1 <= *o0) *o1 = *o0 + 1;
}
static inline void yg_pixel(yg_fb* f, int x, int y, u32 c) {
    if (f->s == 256 && !f->ox && !f->oy) {
        if ((unsigned)x < (unsigned)f->rw && (unsigned)y < (unsigned)f->rh) f->px[y * f->rw + x] = c;
        return;
    }
    int x0 = yg_tx(f, x), y0 = yg_ty(f, y), x1 = yg_tx(f, x + 1), y1 = yg_ty(f, y + 1);
    yg_raw_rect(f, x0, y0, x1 > x0 ? x1 : x0 + 1, y1 > y0 ? y1 : y0 + 1, c, 256);
}

static inline void yg_rect(yg_fb* f, int x, int y, int w, int h, u32 c) {
    int x0, x1, y0, y1;
    yg_span(f, x, w, f->w, f->rw, 0, &x0, &x1);
    yg_span(f, y, h, f->h, f->rh, 1, &y0, &y1);
    yg_raw_rect(f, x0, y0, x1, y1, c, 256);
}
// Вертикальный градиент во всю ширину: небо, пол, фон окна. Считается по точкам буфера.
static inline void yg_vgrad(yg_fb* f, int y, int h, u32 top, u32 bot) {
    int y0, y1;
    yg_span(f, y, h, f->h, f->rh, 1, &y0, &y1);
    int n = y1 - y0;
    for (int i = 0; i < n; ++i) yg_raw_rect(f, 0, y0 + i, f->rw, y0 + i + 1, yg_mix(top, bot, n > 1 ? i * 256 / (n - 1) : 0), 256);
}
// Полупрозрачный прямоугольник: панели поверх 3D.
static inline void yg_blend_rect(yg_fb* f, int x, int y, int w, int h, u32 c, int alpha) {
    int x0, x1, y0, y1;
    yg_span(f, x, w, f->w, f->rw, 0, &x0, &x1);
    yg_span(f, y, h, f->h, f->rh, 1, &y0, &y1);
    yg_raw_rect(f, x0, y0, x1, y1, c, alpha);
}

// Линия: концы переводятся в точки, толщина растёт с масштабом.
static inline void yg_line(yg_fb* f, int x0, int y0, int x1, int y1, u32 c) {
    int th = f->s > 256 ? (f->s + 128) >> 8 : 1;
    x0 = yg_tx(f, x0); y0 = yg_ty(f, y0); x1 = yg_tx(f, x1); y1 = yg_ty(f, y1);
    int dx = yg_abs(x1 - x0), sx = x0 < x1 ? 1 : -1, dy = -yg_abs(y1 - y0), sy = y0 < y1 ? 1 : -1, e = dx + dy;
    for (int guard = 0; guard < 32768; ++guard) {
        yg_raw_rect(f, x0 - th / 2, y0 - th / 2, x0 - th / 2 + th, y0 - th / 2 + th, c, 256);
        if (x0 == x1 && y0 == y1) break;
        int e2 = 2 * e;
        if (e2 >= dy) { e += dy; x0 += sx; }
        if (e2 <= dx) { e += dx; y0 += sy; }
    }
}

static inline void yg_circle(yg_fb* f, int cx, int cy, int r, u32 c, int filled) {
    cx = yg_tx(f, cx); cy = yg_ty(f, cy); r = yg_tl(f, r);
    int th = f->s > 256 ? (f->s + 128) >> 8 : 1;
    for (int y = -r; y <= r; ++y) {
        int w = (int)yg_isqrt((u64)(r * r - y * y));
        if (filled) yg_raw_rect(f, cx - w, cy + y, cx + w + 1, cy + y + 1, c, 256);
        else {
            yg_raw_rect(f, cx - w, cy + y, cx - w + th, cy + y + 1, c, 256);
            yg_raw_rect(f, cx + w - th + 1, cy + y, cx + w + 1, cy + y + 1, c, 256);
        }
    }
}

// Закрашенный треугольник с буфером глубины (z 0..65535, меньше - ближе).
// Вершины в целых точках экрана. Без перспективной коррекции: для плоской заливки не нужна.
typedef struct { int x, y, z; } yg_v;
static inline void yg_tri(yg_fb* f, yg_v a, yg_v b, yg_v c, u32 col) {
    yg_v t;
    if (f->s != 256 || f->ox || f->oy) {
        a.x = yg_tx(f, a.x); a.y = yg_ty(f, a.y); b.x = yg_tx(f, b.x); b.y = yg_ty(f, b.y);
        c.x = yg_tx(f, c.x); c.y = yg_ty(f, c.y);
    }
    if (a.y > b.y) { t = a; a = b; b = t; }
    if (a.y > c.y) { t = a; a = c; c = t; }
    if (b.y > c.y) { t = b; b = c; c = t; }
    if (c.y == a.y) return;
    for (int y = yg_max(a.y, 0); y <= yg_min(c.y, f->rh - 1); ++y) {
        int second = y >= b.y;
        // Длинная сторона a-c и короткая a-b или b-c, в 16.16.
        long long tl = ((long long)(y - a.y) << 16) / (c.y - a.y);
        int xl = a.x + (int)(((long long)(c.x - a.x) * tl) >> 16), zl = a.z + (int)(((long long)(c.z - a.z) * tl) >> 16);
        int xr, zr;
        if (!second) {
            if (b.y == a.y) { xr = b.x; zr = b.z; }
            else { long long ts = ((long long)(y - a.y) << 16) / (b.y - a.y); xr = a.x + (int)(((long long)(b.x - a.x) * ts) >> 16); zr = a.z + (int)(((long long)(b.z - a.z) * ts) >> 16); }
        } else {
            if (c.y == b.y) { xr = b.x; zr = b.z; }
            else { long long ts = ((long long)(y - b.y) << 16) / (c.y - b.y); xr = b.x + (int)(((long long)(c.x - b.x) * ts) >> 16); zr = b.z + (int)(((long long)(c.z - b.z) * ts) >> 16); }
        }
        if (xl > xr) { int q = xl; xl = xr; xr = q; q = zl; zl = zr; zr = q; }
        int span = xr - xl;
        u32* row = f->px + y * f->rw;
        unsigned short* zrow = f->z ? f->z + y * f->rw : 0;
        for (int x = yg_max(xl, 0); x <= yg_min(xr, f->rw - 1); ++x) {
            if (zrow) {
                int z = span ? zl + (int)((long long)(zr - zl) * (x - xl) / span) : zl;
                if (z < 0) z = 0; if (z > 65534) z = 65534;
                if (z >= zrow[x]) continue;
                zrow[x] = (unsigned short)z;
            }
            row[x] = col;
        }
    }
}

// Простой генератор случайных чисел (xorshift).
static u32 yg_seed = 2463534242u;
static inline u32 yg_rand(void) { yg_seed ^= yg_seed << 13; yg_seed ^= yg_seed >> 17; yg_seed ^= yg_seed << 5; return yg_seed; }

// Вывести кадр целиком.
static inline void yg_present(yg_fb* f) { yv_blit(f->px, f->rw, f->rh, 0, 0); }

// ---- Кадр по окну ----
// Программа рисует в расчётных w x h, а кадр совпадает с окном точка в точку: формы,
// скругления и текст рисуются сразу в настоящем размере, без растягивания и "лесенки".
// Масштаб один на обе оси, расчётный кадр по центру; фон во всю ширину тянется до краёв.
static struct { int on, ox, oy, s; } yg_view;
static u32* yg_frame_px;
static u64 yg_frame_cap;
static inline void yg_frame(yg_fb* f, int w, int h) {
    u64 ws = yv_window_size();
    int rw = (int)(ws >> 32), rh = (int)(ws & 0xFFFFFFFF);
    if (rw < 16 || rh < 16) { rw = w; rh = h; }
    if (rw > 3840) rw = 3840;
    if (rh > 2160) rh = 2160;
    u64 need = (u64)rw * (u64)rh * 4;
    if (need > yg_frame_cap) {
        // Память берётся только на рост: окно больше прежнего - новый кусок.
        void* p = yv_grow(need);
        if (p) { yg_frame_px = (u32*)p; yg_frame_cap = need; }
        else { rw = w; rh = h; }
    }
    if (!yg_frame_px) return;
    yv_canvas(rw, rh);
    int sx = rw * 256 / w, sy = rh * 256 / h;
    int s = sx < sy ? sx : sy;
    if (s < 64) s = 64;
    *(u32* volatile*)&f->px = yg_frame_px;
    f->w = w; f->h = h; f->z = 0;
    f->rw = rw; f->rh = rh; f->s = s;
    f->ox = (rw - (int)(((long long)w * s) >> 8)) / 2;
    f->oy = (rh - (int)(((long long)h * s) >> 8)) / 2;
    yg_view.on = 1; yg_view.ox = f->ox; yg_view.oy = f->oy; yg_view.s = s;
}

// Текст и мышь в расчётных координатах, пока кадр по окну. Без yg_frame - как раньше.
static inline int yg_vx(int x) { return yg_view.ox + (int)(((long long)x * yg_view.s) >> 8); }
static inline int yg_vy(int y) { return yg_view.oy + (int)(((long long)y * yg_view.s) >> 8); }
static inline u32 yg_vstyle(u32 st) {
    int size = (int)(st & 0xFFFF);
    if (size < 8) size = 15;
    size = (int)(((long long)size * yg_view.s + 128) >> 8);
    if (size < 8) size = 8;
    return (st & 0xFFFF0000u) | (u32)size | ((st >> 16) & 0xFF ? 0 : YV_W_MEDIUM);
}
static inline int yg_text_ex(int x, int y, const char* s, u32 c, u32 st) {
    if (!yg_view.on) return yv_text_ex(x, y, s, c, st);
    int r = yv_text_ex(yg_vx(x), yg_vy(y), s, c, yg_vstyle(st));
    return (int)(((long long)(r - yg_view.ox) << 8) / yg_view.s);
}
static inline int yg_text_width_ex(const char* s, u32 st) {
    if (!yg_view.on) return yv_text_width_ex(s, st);
    return (int)(((long long)yv_text_width_ex(s, yg_vstyle(st)) << 8) / yg_view.s);
}
static inline void yg_text(int x, int y, const char* s, u32 c) {
    if (!yg_view.on) { yv_text(x, y, s, c); return; }
    yg_text_ex(x, y + 1, s, c, YV_STYLE(15, YV_W_MEDIUM));
}
static inline int yg_text_width(const char* s) { return yg_view.on ? yg_text_width_ex(s, YV_STYLE(15, YV_W_MEDIUM)) : yv_text_width(s); }
static inline void yg_text_center(int cx, int y, const char* s, u32 c) { yg_text(cx - yg_text_width(s) / 2, y, s, c); }
static inline int yg_label_num(int x, int y, const char* label, unsigned v, u32 lc, u32 vc) {
    char num[12];
    yg_text(x, y, label, lc);
    x += yg_text_width(label) + 6;
    yv_utoa(v, num);
    yg_text(x, y, num, vc);
    return x + yg_text_width(num);
}
static inline int yg_poll(yv_event* e) {
    int r = yv_poll(e);
    if (r && yg_view.on && yg_view.s && (e->type == YV_EV_MOUSE || e->type == YV_EV_CLICK)) {
        e->x = (int)(((long long)(e->x - yg_view.ox) << 8) / yg_view.s);
        e->y = (int)(((long long)(e->y - yg_view.oy) << 8) / yg_view.s);
    }
    return r;
}
#define yv_text_ex yg_text_ex
#define yv_text_width_ex yg_text_width_ex
#define yv_text yg_text
#define yv_text_width yg_text_width
#define yv_text_center yg_text_center
#define yv_label_num yg_label_num
#define yv_poll yg_poll
#endif
