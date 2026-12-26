// ЫвакОС - Мандельброт без дна. Пять фракталов, шесть палитр, автополёт.
//
// Как приближение идёт "до бесконечности": центр кадра хранится длинным числом
// (до 1280 бит), по нему одна опорная орбита считается точно, а каждая точка
// экрана - малой поправкой к ней в double (метод возмущений). Когда поправка
// перестаёт быть малой, точка переезжает на начало опорной орбиты (перебазировка
// по Чжуорану), так обходятся без поиска "глючных" точек. Глубина - до 1e-300,
// дальше кончается сам double у поправок. Горящий корабль, Мандельбар и z^3 идут
// по обычной двойной точности, у них предел около 1e-13.
//
// Колесо, щелчок - ближе к точке; правая кнопка - дальше; тянуть - сдвиг.
// Tab - следующий фрактал, J - Жюлиа для точки под курсором, 1-6 - палитра,
// A - бег палитры, Пробел - автополёт, +/- итерации, C - координаты в буфер,
// R - сначала.
#include "yvui.h"

#define MAX_W 1920
#define MAX_H 1200
#define LIMBS 42                      // 32 бита на знак: целая часть и 1312 бит дроби
#define MAX_ITER 200000
#define ESCAPE 1024.0                 // радиус ухода в квадрате: плавная окраска ровнее

typedef struct { int neg; u32 d[LIMBS]; } big;   // d[0] - целая часть, дальше дробь

enum { F_MANDEL, F_JULIA, F_SHIP, F_TRICORN, F_CUBIC, F_COUNT };
static const char* fractalName(int f) {
    switch (f) {
    case F_MANDEL:  return "Мандельброт";
    case F_JULIA:   return "Жюлиа";
    case F_SHIP:    return "Горящий корабль";
    case F_TRICORN: return "Мандельбар";
    default:        return "Мультиброт z³";
    }
}
static int deepCapable(int f) { return f == F_MANDEL || f == F_JULIA; }

// ---------- длинные числа с фиксированной точкой ----------
static int g_prec = 4;                // сколько слов сейчас в ходу (растёт с глубиной)

static void bigZero(big* a) { a->neg = 0; for (int i = 0; i < LIMBS; ++i) a->d[i] = 0; }
static void bigCopy(big* a, const big* b) { a->neg = b->neg; for (int i = 0; i < LIMBS; ++i) a->d[i] = b->d[i]; }

static int magCmp(const big* a, const big* b) {
    for (int i = 0; i < g_prec; ++i) if (a->d[i] != b->d[i]) return a->d[i] < b->d[i] ? -1 : 1;
    return 0;
}
static void magAdd(big* r, const big* a, const big* b) {
    u64 c = 0;
    for (int i = g_prec - 1; i >= 0; --i) { c += (u64)a->d[i] + b->d[i]; r->d[i] = (u32)c; c >>= 32; }
}
static void magSub(big* r, const big* a, const big* b) {   // |a| >= |b|
    long long br = 0;
    for (int i = g_prec - 1; i >= 0; --i) {
        long long v = (long long)a->d[i] - b->d[i] - br;
        br = v < 0; r->d[i] = (u32)(v + (br << 32));
    }
}
static void bigAdd(big* r, const big* a, const big* b) {
    if (a->neg == b->neg) { magAdd(r, a, b); r->neg = a->neg; return; }
    if (magCmp(a, b) >= 0) { magSub(r, a, b); r->neg = a->neg; }
    else { magSub(r, b, a); r->neg = b->neg; }
}
static void bigSub(big* r, const big* a, const big* b) { big nb; bigCopy(&nb, b); nb.neg = !nb.neg; bigAdd(r, a, &nb); }

// Произведение с отбрасыванием младших слов: столбцы ниже g_prec-2 не считаем.
static void bigMul(big* r, const big* a, const big* b) {
    u64 col[2 * LIMBS + 1];
    int n = g_prec;
    for (int i = 0; i < 2 * n + 1; ++i) col[i] = 0;
    for (int i = 0; i < n; ++i) {
        if (!a->d[i]) continue;
        for (int j = 0; j < n; ++j) {
            if (i + j > n) break;
            u64 p = (u64)a->d[i] * b->d[j];
            int k = i + j;
            u64 lo = p & 0xFFFFFFFFull, hi = p >> 32;
            col[k] += lo;
            if (k > 0) col[k - 1] += hi;          // выше целой части - переполнение, его нет
        }
    }
    // Нормализация снизу вверх: каждое слово 32 бита, перенос в старшее.
    u64 c = 0;
    for (int k = n; k >= 0; --k) { c += col[k]; col[k] = c & 0xFFFFFFFFull; c >>= 32; }
    for (int k = 0; k < n; ++k) r->d[k] = (u32)col[k];
    for (int k = n; k < LIMBS; ++k) r->d[k] = 0;
    r->neg = (a->neg != b->neg);
}

static void bigFromDouble(big* r, double v) {
    bigZero(r);
    if (v < 0) { r->neg = 1; v = -v; }
    u32 ip = (u32)v;
    r->d[0] = ip;
    double f = v - (double)ip;
    for (int i = 1; i < LIMBS && f > 0; ++i) { f *= 4294967296.0; u32 w = (u32)f; r->d[i] = w; f -= (double)w; }
}
static double bigToDouble(const big* a) {
    double v = 0, s = 1;
    int seen = 0;
    for (int i = 0; i < g_prec && seen < 4; ++i) { if (a->d[i] || seen) { v += (double)a->d[i] * s; ++seen; } s *= 1.0 / 4294967296.0; }
    return a->neg ? -v : v;
}
static void bigAddDouble(big* a, double v) { big t; bigFromDouble(&t, v); bigAdd(a, a, &t); }

// ---------- немного математики без libm ----------
static double dabs(double v) { return v < 0 ? -v : v; }
// log2 по битам числа и ряду для мантиссы: для окраски хватает с запасом.
static double dlog2(double x) {
    if (x <= 0) return -1e9;
    union { double d; u64 u; } b = { x };
    int e = (int)((b.u >> 52) & 0x7FF) - 1023;
    b.u = (b.u & 0x000FFFFFFFFFFFFFull) | 0x3FF0000000000000ull;   // мантисса в [1, 2)
    double m = b.d, t = (m - 1) / (m + 1), t2 = t * t;
    double ln = 2 * t * (1 + t2 * (1.0 / 3 + t2 * (1.0 / 5 + t2 * (1.0 / 7 + t2 / 9))));
    return e + ln * 1.4426950408889634;
}
static double dexp2(double x) {                 // 2^x для небольших x
    int i = (int)x; if (x < i) --i;
    double f = x - i, r = 1, term = 1;
    for (int k = 1; k < 12; ++k) { term *= f * 0.6931471805599453 / k; r += term; }
    union { double d; u64 u; } b; b.u = (u64)(i + 1023) << 52;
    return r * b.d;
}

// ---------- состояние ----------
static int W = 640, H = 400;
static u32* pix;                       // кадр
static float* itv;                     // плавное число итераций, -1 - внутри
static double* orbRe; static double* orbIm;
static int orbLen;

static int fractal = F_MANDEL;
static big cx, cy;                     // центр кадра
static double step;                    // ширина точки
static double startStep;
static double jRe = -0.7269, jIm = 0.1889;   // параметр Жюлиа
static int maxIt, iterBoost = 0;
static int palette = 0, cycle = 0, cycleOn = 0;
static int pass, passY, done;          // постепенная отрисовка: блоки 16, 8, 4, 2, 1
static int autoFly = 0;
static u64 renderStart, renderMs;
static float colorMin = 0, frameMin, frameMax;   // окраска от самой малой итерации кадра
static int insideCount;

static void resetView(void) {
    g_prec = 4;
    colorMin = 0;
    double sx = -0.6, sy = 0, width = 3.4;
    if (fractal == F_JULIA)   { sx = 0; width = 3.2; }
    if (fractal == F_SHIP)    { sx = -0.4; sy = -0.55; width = 3.6; }
    if (fractal == F_TRICORN) { sx = -0.3; width = 3.6; }
    if (fractal == F_CUBIC)   { sx = 0; width = 3.0; }
    bigFromDouble(&cx, sx); bigFromDouble(&cy, sy);
    // Влезть и по ширине, и по высоте: широкое окно иначе резало фрактал сверху и снизу.
    double hs = width * 0.8 / H, ws = width / W;
    step = hs > ws ? hs : ws;
    startStep = step;
}

static double zoomLog2(void) { return dlog2(startStep / step); }

static void restart(void) {
    // Точность центра: столько слов, чтобы шаг точки был виден с запасом в 64 бита.
    int need = 3 + (int)((-dlog2(step) + 64) / 32);
    if (need < 4) need = 4;
    if (need > LIMBS) need = LIMBS;
    g_prec = need;
    double z = zoomLog2(); if (z < 0) z = 0;
    maxIt = (int)(250 + z * 60 + z * z * 1.2) * (iterBoost >= 0 ? (1 << iterBoost) : 1) / (iterBoost < 0 ? (1 << -iterBoost) : 1);
    if (maxIt < 64) maxIt = 64;
    if (maxIt > MAX_ITER) maxIt = MAX_ITER;
    pass = 0; passY = 0; done = 0; orbLen = -1;
    frameMin = 1e30f; frameMax = 0; insideCount = 0;
    renderStart = yv_ticks_ms();
}

// ---------- опорная орбита ----------
static void computeOrbit(void) {
    big zr, zi, cr, ci, t1, t2, t3;
    if (fractal == F_JULIA) {
        bigCopy(&zr, &cx); bigCopy(&zi, &cy);
        bigFromDouble(&cr, jRe); bigFromDouble(&ci, jIm);
    } else {
        bigZero(&zr); bigZero(&zi);
        bigCopy(&cr, &cx); bigCopy(&ci, &cy);
    }
    int n = 0;
    for (; n <= maxIt; ++n) {
        double re = bigToDouble(&zr), im = bigToDouble(&zi);
        orbRe[n] = re; orbIm[n] = im;
        if (re * re + im * im > ESCAPE) { ++n; break; }
        bigMul(&t1, &zr, &zr);
        bigMul(&t2, &zi, &zi);
        bigMul(&t3, &zr, &zi);
        bigSub(&zr, &t1, &t2); bigAdd(&zr, &zr, &cr);
        bigAdd(&zi, &t3, &t3); bigAdd(&zi, &zi, &ci);
    }
    orbLen = n;
}

// Плавное число итераций по |z|^2 на выходе.
static float smoothIt(int n, double mag2) {
    double l = dlog2(dlog2(mag2) * 0.5);
    return (float)(n + 1 - l);
}

// Точка по методу возмущений: (dx, dy) - смещение от центра.
static float iterPerturb(double dx, double dy) {
    double zr, zi, dcr, dci;
    if (fractal == F_JULIA) { zr = dx; zi = dy; dcr = 0; dci = 0; }
    else { zr = 0; zi = 0; dcr = dx; dci = dy; }
    int m = 0;
    for (int n = 0; n < maxIt; ++n) {
        double Zr = orbRe[m], Zi = orbIm[m];
        // z' = 2Zz + z^2 + dc
        double nr = 2 * (Zr * zr - Zi * zi) + (zr * zr - zi * zi) + dcr;
        double ni = 2 * (Zr * zi + Zi * zr) + 2 * zr * zi + dci;
        zr = nr; zi = ni;
        ++m;
        double fr = orbRe[m] + zr, fi = orbIm[m] + zi;
        double mag = fr * fr + fi * fi;
        if (mag > ESCAPE) return smoothIt(n + 1, mag);
        // Перебазировка: полная точка ближе к нулю, чем поправка, или орбита кончилась.
        if (mag < zr * zr + zi * zi || m >= orbLen - 1) {
            zr = fr - orbRe[0]; zi = fi - orbIm[0];
            m = 0;
        }
    }
    return -1;
}

// Обычная двойная точность для фракталов без длинной арифметики.
static float iterDirect(double dx, double dy) {
    double cr = bigToDouble(&cx) + dx, ci = bigToDouble(&cy) + dy;
    double zr = 0, zi = 0;
    for (int n = 0; n < maxIt; ++n) {
        double r2 = zr * zr, i2 = zi * zi;
        if (r2 + i2 > ESCAPE) return smoothIt(n, r2 + i2);
        double nr, ni;
        if (fractal == F_SHIP) { double ar = dabs(zr), ai = dabs(zi); nr = r2 - i2 + cr; ni = 2 * ar * ai + ci; }
        else if (fractal == F_TRICORN) { nr = r2 - i2 + cr; ni = -2 * zr * zi + ci; }
        else { nr = zr * (r2 - 3 * i2) + cr; ni = zi * (3 * r2 - i2) + ci; }
        zr = nr; zi = ni;
    }
    return -1;
}

// ---------- палитры ----------
#define PSTOPS 6
static const u32 PAL[6][PSTOPS] = {
    { 0x000764, 0x206BCB, 0xEDFFFF, 0xFFAA00, 0x7A2A00, 0x000200 },   // Классика
    { 0x05081A, 0x1A3BB0, 0x86B6E0, 0xF2E8C2, 0xE0A040, 0x4A1C06 },   // Латунь
    { 0x0A0303, 0x4A0A0A, 0xC1121F, 0xF2B229, 0xFFF3D6, 0x5A1A10 },   // Кумач
    { 0x02040A, 0x0B3954, 0x22A6B3, 0xBDF4F2, 0x6C8EBF, 0x111C3A },   // Лёд
    { 0x0B0014, 0x3D0A6B, 0xC2187A, 0xFF8A3D, 0xFFE9A8, 0x1E2A78 },   // Неон
    { 0x000000, 0x3A3A3A, 0xA8A8A8, 0xFFFFFF, 0x8A8A8A, 0x202020 },   // Серебро
};
static const char* paletteName(int p) {
    switch (p) { case 0: return "Классика"; case 1: return "Латунь"; case 2: return "Кумач";
                 case 3: return "Лёд"; case 4: return "Неон"; default: return "Серебро"; }
}

static u32 colorOf(float it) {
    if (it < 0) return 0x000000;
    // Логарифм числа итераций: на большой глубине полосы не сливаются в шум.
    // От самой малой итерации кадра: на глубине все точки за тысячу, и без сдвига
    // кадр выходил одного цвета. Мало итераций - тёмный край палитры.
    double t = (dlog2(it - colorMin + 8.0) - 3.0) * 1.4 + cycle * 0.01;
    if (t < 0) t = 0;
    t -= (int)(t / PSTOPS) * PSTOPS;
    int i = (int)t; double f = t - i;
    return yg_mix(PAL[palette][i % PSTOPS], PAL[palette][(i + 1) % PSTOPS], (int)(f * 256));
}

static void recolor(void) { for (int i = 0; i < W * H; ++i) pix[i] = colorOf(itv[i]); }

// ---------- постепенная отрисовка ----------
static const int BLOCK[5] = { 16, 8, 4, 2, 1 };

static float pointAt(int x, int y) {
    if (deepCapable(fractal) && orbLen < 2) return 0;        // центр сам далеко за краем
    double dx = (double)(x - W / 2) * step, dy = (double)(y - H / 2) * step;
    if (deepCapable(fractal)) return iterPerturb(dx, dy);
    return iterDirect(dx, dy);
}

static int insideCell(int x, int y, int g) {
    int x0 = x / g * g, y0 = y / g * g, x1 = x0 + g, y1 = y0 + g;
    if (x1 >= W || y1 >= H) return 0;
    return itv[y0 * W + x0] < 0 && itv[y0 * W + x1] < 0 && itv[y1 * W + x0] < 0 && itv[y1 * W + x1] < 0;
}

static void renderFor(u64 budgetMs) {
    if (done) return;
    if (deepCapable(fractal) && orbLen < 0) computeOrbit();
    u64 until = yv_ticks_ms() + budgetMs;
    while (pass < 5) {
        int b = BLOCK[pass];
        for (; passY < H; passY += b) {
            for (int x = 0; x < W; x += b) {
                // На следующих проходах точки прошлых сеток уже посчитаны.
                if (pass > 0 && (x % (b * 2)) == 0 && (passY % (b * 2)) == 0) continue;
                float v;
                // Угадывание: все четыре угла клетки прошлой сетки внутри множества -
                // значит и середина внутри (так у фракталеров со времён Fractint).
                if (pass > 0 && insideCell(x, passY, b * 2)) v = -1;
                else v = pointAt(x, passY);
                if (v < 0) ++insideCount;
                else { if (v < frameMin) frameMin = v; if (v > frameMax) frameMax = v; }
                u32 c = colorOf(v);
                for (int yy = passY; yy < passY + b && yy < H; ++yy)
                    for (int xx = x; xx < x + b && xx < W; ++xx) { itv[yy * W + xx] = v; pix[yy * W + xx] = c; }
            }
            if (yv_ticks_ms() >= until) { passY += b; return; }
        }
        ++pass; passY = 0;
    }
    done = 1;
    renderMs = yv_ticks_ms() - renderStart;
    if (frameMin < 1e29f && (frameMin - colorMin > 4 || colorMin - frameMin > 4)) { colorMin = frameMin; recolor(); }
}

// ---------- управление видом ----------
static void zoomAt(int mx, int my, double k) {
    if (k > 1 && !deepCapable(fractal) && step < 1e-13 * 4) return;    // предел double
    if (k > 1 && step < 1e-300) return;
    if (k < 1 && step > startStep * 4) return;
    double ox = (mx - W / 2) * step, oy = (my - H / 2) * step;
    bigAddDouble(&cx, ox - ox / k);
    bigAddDouble(&cy, oy - oy / k);
    step /= k;
    restart();
}

static void pan(int dx, int dy) {
    if (!dx && !dy) return;
    bigAddDouble(&cx, -dx * step);
    bigAddDouble(&cy, -dy * step);
    // Сдвинуть готовое, чтобы не моргало, и досчитать заново.
    restart();
}

// Автополёт: летим к краю чёрной области (там спирали и мини-копии множества), а не
// к самой "глубокой" точке: та обычно сидит в пыли, где на экране один шум.
static void flyStep(void) {
    int bx = -1, by = -1; float best = -1e30f;
    for (int y = H / 6; y < H * 5 / 6; y += 2)
        for (int x = W / 6; x < W * 5 / 6; x += 2) {
            float v = itv[y * W + x];
            if (v < 0) continue;
            // Сколько из восьми соседей на расстоянии 6 точек внутри множества: 1-3 -
            // это край снаружи, туда и летим. Больше - уходим в чёрное, меньше - в пустоту.
            int in = 0;
            for (int k = 0; k < 8; ++k) {
                static const signed char DX[8] = { -6, 0, 6, -6, 6, -6, 0, 6 }, DY[8] = { -6, -6, -6, 0, 0, 6, 6, 6 };
                if (itv[(y + DY[k]) * W + x + DX[k]] < 0) ++in;
            }
            int ddx = x - W / 2, ddy = y - H / 2;
            float score = (in >= 1 && in <= 3 ? 1e6f : 0) + v - (float)(ddx * ddx + ddy * ddy) * 0.01f;
            if (score > best) { best = score; bx = x; by = y; }
        }
    if (bx < 0) { zoomAt(W / 2, H / 2, 0.5); return; }
    // Не прыгать к цели сразу: треть пути за шаг, так полёт плавный.
    bigAddDouble(&cx, (double)(bx - W / 2) * step / 3);
    bigAddDouble(&cy, (double)(by - H / 2) * step / 3);
    step /= 1.6;
    if (step < 1e-300 || (!deepCapable(fractal) && step < 1e-13)) { autoFly = 0; yv_notify("Мандельброт", "Автополёт дошёл до предела точности."); }
    restart();
}

// ---------- текст ----------
static void catD(char* d, long v) { if (v < 0) { yu_cat(d, "-"); v = -v; } yu_catn(d, (u32)v); }
// Число с плавающей точкой в строку: знаков после запятой - prec.
static void catF(char* d, double v, int prec) {
    if (v < 0) { yu_cat(d, "-"); v = -v; }
    u64 ip = (u64)v;
    char t[24]; int n = 0; u64 q = ip;
    do { t[n++] = (char)('0' + q % 10); q /= 10; } while (q && n < 20);
    char o[24]; int k = 0; while (n) o[k++] = t[--n]; o[k] = 0; yu_cat(d, o);
    if (prec <= 0) return;
    yu_cat(d, ".");
    double f = v - (double)ip;
    char fr[40]; int j = 0;
    for (; j < prec && j < 39; ++j) { f *= 10; int dg = (int)f; fr[j] = (char)('0' + dg); f -= dg; }
    fr[j] = 0; yu_cat(d, fr);
}
// Координата длинного числа в десятичном виде: digits знаков после запятой.
static void catBig(char* d, const big* a, int digits) {
    big t; bigCopy(&t, a);
    if (t.neg) yu_cat(d, "-");
    char s[16]; s[0] = 0; yu_catn(s, t.d[0]); yu_cat(d, s); yu_cat(d, ".");
    t.d[0] = 0; t.neg = 0;
    char buf[2]; buf[1] = 0;
    for (int i = 0; i < digits; ++i) {
        // Умножить дробь на 10: целая часть - следующая цифра.
        u64 c = 0;
        for (int k = g_prec - 1; k >= 1; --k) { c += (u64)t.d[k] * 10; t.d[k] = (u32)c; c >>= 32; }
        buf[0] = (char)('0' + (int)c); yu_cat(d, buf);
    }
}

static void zoomText(char* d) {
    double z10 = zoomLog2() * 0.30102999566;
    if (z10 < 6) { yu_cat(d, "×"); catF(d, dexp2(zoomLog2()), 0); return; }
    int e = (int)z10;
    double m = dexp2((z10 - e) * 3.3219280948873622);
    yu_cat(d, "×"); catF(d, m, 1); yu_cat(d, "e"); catD(d, e);
}

static void copyCoords(void) {
    char s[900]; s[0] = 0;
    int digits = (int)(zoomLog2() * 0.30103) + 8; if (digits > 300) digits = 300;
    yu_cat(s, fractalName(fractal)); yu_cat(s, "\nre = "); catBig(s, &cx, digits);
    yu_cat(s, "\nim = "); catBig(s, &cy, digits);
    yu_cat(s, "\nприближение "); zoomText(s);
    if (fractal == F_JULIA) { yu_cat(s, "\nc = "); catF(s, jRe, 6); yu_cat(s, " "); catF(s, jIm, 6); yu_cat(s, "i"); }
    u64 len = 0; while (s[len]) ++len;
    yv_clip_set(s, len);
    yv_notify("Мандельброт", "Координаты в буфере обмена.");
}

// ---------- окно ----------
static int ensureBuffers(int w, int h) {
    static int capW = 0, capH = 0;
    if (w > MAX_W) w = MAX_W;
    if (h > MAX_H) h = MAX_H;
    if (w < 320) w = 320;
    if (h < 240) h = 240;
    if ((u64)w * h > (u64)capW * capH) {
        // Память только растёт: берём сразу с запасом под самое большое окно.
        u64 n = (u64)MAX_W * MAX_H;
        if (!pix) {
            pix = (u32*)yv_grow(n * 4);
            itv = (float*)yv_grow(n * 4);
            if (!pix || !itv) return 0;
            capW = MAX_W; capH = MAX_H;
        }
    }
    if (yv_canvas(w, h) != 0) return 0;
    W = w; H = h;
    return 1;
}

static void hud(void) {
    char left[160]; left[0] = 0;
    yu_cat(left, fractalName(fractal)); yu_cat(left, "  ·  "); zoomText(left);
    char right[96]; right[0] = 0;
    yu_cat(right, "итераций "); yu_catn(right, (u32)maxIt);
    yu_cat(right, "  ·  "); yu_cat(right, paletteName(palette));
    yv_blit(pix, W, H, 0, 0);
    yu_glass_strip(pix, W, H, 0, YU_BAR_H);
    yv_text(14, 7, left, YU_PAPER);
    // Справа - сколько влезает: сначала итерации с палитрой, потом только итерации.
    if (yv_text_width(left) + yv_text_width(right) + 48 > W) { right[0] = 0; yu_catn(right, (u32)maxIt); }
    if (yv_text_width(left) + yv_text_width(right) + 48 <= W) yv_text(W - 14 - yv_text_width(right), 7, right, YU_GOLD);
    char low[96]; low[0] = 0;
    if (autoFly) yu_cat(low, "автополёт  ·  Пробел - стоп");
    else if (!done) yu_cat(low, "считаю...");
    else { yu_cat(low, "готово за "); catF(low, (double)renderMs / 1000.0, 1); yu_cat(low, " с"); if (W >= 900) yu_cat(low, "  ·  Tab фрактал  J Жюлиа  1-6 цвет  Пробел полёт"); }
    yu_glass_strip(pix, W, H, H - 32, 32);
    yv_text(14, H - 27, low, done && !autoFly ? YU_DIM : YU_PAPER);
    // Полоса хода внизу, пока кадр считается.
    if (!done) {
        int total = 5 * H, cur = pass * H + passY;
        yv_rect(0, H - 3, (int)((u64)W * (u64)cur / (u64)total), 3, yu_accent());
    }
}

__attribute__((section(".text.start"))) void _start(void) {
    yv_title("Мандельброт");
    orbRe = (double*)yv_grow((MAX_ITER + 2) * sizeof(double));
    orbIm = (double*)yv_grow((MAX_ITER + 2) * sizeof(double));
    u64 ws = yv_window_size();
    if (!orbRe || !orbIm || !ensureBuffers((int)(ws >> 32), (int)(ws & 0xFFFFFFFF))) {
        yv_notify("Мандельброт", "Не хватило памяти.");
        yv_exit();
    }
    resetView();
    restart();
    int dragging = 0, lx = W / 2, ly = H / 2, moved = 0, accX = 0, accY = 0;
    for (;;) {
        yv_event e;
        while (yv_poll(&e)) {
            if (e.type == YV_EV_CLOSE) yv_exit();
            if (e.type == YV_EV_RESIZE) {
                double keep = step * W, keepStart = startStep * W;
                if (ensureBuffers(e.x, e.y)) { step = keep / W; startStep = keepStart / W; restart(); }
            }
            if (e.type == YV_EV_KEY) {
                unsigned c = e.code;
                if (c == 'r' || c == 'R' || c == 0x43A || c == 0x41A) { autoFly = 0; iterBoost = 0; resetView(); restart(); }
                else if (c >= '1' && c <= '6') { palette = (int)c - '1'; recolor(); }
                else if (c == YV_KEY_TAB) { fractal = (fractal + 1) % F_COUNT; autoFly = 0; resetView(); restart(); }
                else if (e.x == 'j') {
                    if (fractal == F_JULIA) { fractal = F_MANDEL; }
                    else {
                        jRe = bigToDouble(&cx) + (lx - W / 2) * step;
                        jIm = bigToDouble(&cy) + (ly - H / 2) * step;
                        fractal = F_JULIA;
                    }
                    autoFly = 0; resetView(); restart();
                }
                else if (e.x == 'a') { cycleOn = !cycleOn; }
                else if (e.x == 'c') copyCoords();
                else if (c == YV_KEY_SPACE) { autoFly = !autoFly; }
                else if (c == '+' || c == '=') { if (iterBoost < 6) ++iterBoost; restart(); }
                else if (c == '-' || c == '_') { if (iterBoost > -3) --iterBoost; restart(); }
            }
            if (e.type == YV_EV_WHEEL) zoomAt(lx, ly, e.x > 0 ? 1.6 : 1 / 1.6);
            if (e.type == YV_EV_MOUSE) {
                if (e.code & 1) {
                    if (dragging && (e.x != lx || e.y != ly)) { accX += e.x - lx; accY += e.y - ly; moved = 1; }
                    dragging = 1;
                } else {
                    if (dragging && !moved) zoomAt(e.x, e.y, 2);
                    dragging = 0; moved = 0;
                }
                lx = e.x; ly = e.y;
            }
            if (e.type == YV_EV_CLICK && e.code == 2) zoomAt(e.x, e.y, 0.5);
        }
        if (accX || accY) { pan(accX, accY); accX = accY = 0; }
        if (cycleOn) { cycle = (cycle + 3) % 100000; if (done) recolor(); }
        renderFor(40);
        if (done && autoFly) flyStep();
        hud();
        yv_flush();
        if (done && !cycleOn && !autoFly) yv_wait();
    }
}
