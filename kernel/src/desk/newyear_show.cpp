// ЫвакОС - новогодний отсчёт (см. newyear_show.hpp).
#include "newyear_show.hpp"

namespace yvak::newyear {
namespace {
constexpr float PI = 3.14159265f;
constexpr u32 NAVY = 0x3F7FE0, RED = 0xFF4A30, GOLD = 0xFFC23A, CREAM = 0xFBF7EE, TEAL = 0x35D0D8, PINK = 0xFF5FA8, GREEN = 0x58E08A, VIOLET = 0x9B6BFF;
constexpr u32 PARTY[] = { GOLD, RED, NAVY, CREAM, TEAL, PINK, GREEN, VIOLET };

inline float absf(float v) { return v < 0 ? -v : v; }
inline float minf(float a, float b) { return a < b ? a : b; }
inline float maxf(float a, float b) { return a > b ? a : b; }
inline float sat(float v) { return v < 0 ? 0 : v > 1 ? 1 : v; }
inline float mixf(float a, float b, float k) { return a + (b - a) * k; }
inline float smooth(float a, float b, float v) { v = sat((v - a) / (b - a)); return v * v * (3 - 2 * v); }
inline int floori(float v) { const int i = (int)v; return i - (v < (float)i); }
inline float root(float v) { return __builtin_sqrtf(v); }
float sine(float a) {
    a *= 1 / (2 * PI); a -= (float)floori(a);               // 0..1
    float x = a * 4;                                        // четверти
    float s = 1;
    if (x > 2) { x -= 2; s = -1; }
    x -= 1; const float q = x * x;                          // косинус от -1..1 четверти
    return s * (1 - q * (1.2336993f - q * (0.2536643f - q * 0.0204064f)));
}
float cosine(float a) { return sine(a + PI / 2); }
// Спад в half раз за секунду, целые доли считаем умножением.
float decay(float half, float dt) { float x = dt / half * 0.6931f; return 1 / (1 + x + x * x * .5f + x * x * x * .1667f); }
float backOut(float k) { k = sat(k) - 1; return 1 + k * k * (2.7f * k + 1.7f); }

inline u32 addSat(u32 a, u32 b) {                            // побайтно, с упором в 255
    u32 s = (a & 0x7F7F7F7F) + (b & 0x7F7F7F7F);
    s ^= (a ^ b) & 0x80808080;
    const u32 c = ((a & b) | ((a | b) & ~s)) & 0x80808080;
    return s | ((c << 1) - (c >> 7));
}
inline u32 scale(u32 c, u32 k) { return ((c & 0xFF00FF) * k >> 8 & 0xFF00FF) | ((c >> 8 & 0xFF) * k & 0xFF00); }   // k 0..256
inline u32 half(u32 a, u32 b) { return (a & b) + ((a ^ b) >> 1 & 0x7F7F7F7F); }
inline u32 blend(u32 a, u32 b, u32 k) { return scale(a, 256 - k) + scale(b, k); }
u32 bright(u32 c, float k) {
    int r = (int)((float)(c >> 16 & 255) * k), g = (int)((float)(c >> 8 & 255) * k), b = (int)((float)(c & 255) * k);
    // Ярче предела - белеет, как раскалённое.
    int over = 0; if (r > 255) { over += r - 255; r = 255; } if (g > 255) { over += g - 255; g = 255; } if (b > 255) { over += b - 255; b = 255; }
    over /= 3; r += over; g += over; b += over;
    return (u32)(r > 255 ? 255 : r < 0 ? 0 : r) << 16 | (u32)(g > 255 ? 255 : g < 0 ? 0 : g) << 8 | (u32)(b > 255 ? 255 : b < 0 ? 0 : b);
}
inline u32 lerp2(u32 a, u32 b, u32 c, u32 d, u32 fx, u32 fy) {      // четыре соседа, доли 0..256
    const u32 M = 0xFF00FF;
    const u32 w11 = fx * fy >> 8, w10 = fx - w11, w01 = fy - w11, w00 = 256 - fx - fy + w11;
    const u32 rb = ((a & M) * w00 + (b & M) * w10 + (c & M) * w01 + (d & M) * w11) >> 8 & M;
    const u32 g = ((a >> 8 & 255) * w00 + (b >> 8 & 255) * w10 + (c >> 8 & 255) * w01 + (d >> 8 & 255) * w11) & 0xFF00;
    return rb | g;
}
struct Story { int year; const char* text; };
const Story STORY[] = {
    { 862, "Рюрик приходит в Новгород" }, { 882, "Олег берёт Киев" }, { 988, "Крещение Руси" }, { 1066, "Битва при Гастингсе" },
    { 1088, "Университет в Болонье" }, { 1147, "Первое слово о Москве" }, { 1206, "Чингисхан собирает степь" }, { 1242, "Ледовое побоище" },
    { 1271, "Марко Поло уходит на восток" }, { 1325, "Иван Калита княжит в Москве" }, { 1380, "Куликовская битва" }, { 1410, "Грюнвальдская битва" },
    { 1455, "Гутенберг печатает Библию" }, { 1480, "Стояние на Угре" }, { 1492, "Колумб видит Америку" }, { 1519, "Магеллан идёт вокруг света" },
    { 1543, "Коперник: Земля вертится вокруг Солнца" }, { 1564, "Иван Фёдоров печатает книгу" }, { 1582, "Григорианский календарь" },
    { 1609, "Галилей смотрит на небо в трубу" }, { 1632, "Основан Якутск" }, { 1687, "Ньютон объясняет тяготение" },
    { 1700, "Пётр I велел встречать Новый год 1 января" }, { 1712, "Столица теперь Петербург" }, { 1755, "Открыт Московский университет" },
    { 1769, "Патент на паровую машину Уатта" }, { 1783, "Первый полёт на воздушном шаре" }, { 1799, "Родился Пушкин" }, { 1812, "Бородино" },
    { 1825, "Паровоз везёт первых пассажиров" }, { 1843, "Ада Лавлейс пишет программу" }, { 1861, "Крепостного права больше нет" },
    { 1869, "Таблица Менделеева" }, { 1876, "Белл звонит по телефону" }, { 1895, "Попов показывает радио" }, { 1903, "Самолёт братьев Райт" },
    { 1917, "Революция" }, { 1927, "До Нового года сто лет" }, { 1936, "Машина Тьюринга" }, { 1945, "Победа" }, { 1948, "1 января стало выходным" },
    { 1957, "Спутник" }, { 1961, "Гагарин: поехали!" }, { 1969, "Человек на Луне" }, { 1976, "Ирония судьбы, или С лёгким паром!" }, { 1984, "Тетрис" },
    { 1991, "Первый сайт и первый Linux" }, { 2000, "Миллениум" }, { 2007, "Телефон стал экраном" }, { 2012, "Конец света отменили" },
};
u32 nextCp(const char*& s) {
    const u8 a = (u8)*s++;
    if (a < 0x80) return a;
    if ((a & 0xE0) == 0xC0) return (u32)(a & 31) << 6 | ((u8)*s++ & 63);
    const u32 b = (u8)*s++ & 63, c = (u8)*s++ & 63;
    return (u32)(a & 15) << 12 | b << 6 | c;
}
void fill(void* p, u8 v, usize n) { u8* d = (u8*)p; for (usize i = 0; i < n; ++i) d[i] = v; }
}

bool Pack::open(const u8* p, u32 n) {
    if (n < 100 || p[0] != 'Y' || p[1] != 'N' || p[2] != 'Y' || p[3] != '1') return false;
    const i32* v = (const i32*)(p + 4);
    dw = v[0]; dh = v[1]; dspread = v[2]; glyphs = v[3]; em = v[4]; ascent = v[5]; tspread = v[6];
    logo[0].w = v[7]; logo[0].h = v[8]; logo[1].w = v[9]; logo[1].h = v[10]; envN = v[11]; envHz = v[12]; kicksN = v[13];
    drop = *(const float*)(p + 60);
    const u32* at = (const u32*)(p + 64);
    if (at[6] >= n) return false;
    digits = p + at[0]; glyph = (const Glyph*)(p + at[1]); text = p + at[2]; logo[0].px = (const u32*)(p + at[3]); logo[1].px = (const u32*)(p + at[4]);
    env = p + at[5]; kicks = (const float*)(p + at[6]);
    return true;
}

u32 Show::needed(int w, int h) { return (u32)((w + 1) / 2) * (u32)((h + 1) / 2) * 8 + 64; }

bool Show::begin(const Pack* pack, int w, int h, void* mem, int role, int quality) {
    pk_ = pack; w_ = w; h_ = h; role_ = role; quality_ = quality;
    gw_ = (w + 1) / 2; gh_ = (h + 1) / 2;
    glow_ = (u32*)mem; prev_ = glow_ + gw_ * gh_;
    fill(mem, 0, (usize)gw_ * (usize)gh_ * 8);
    u_ = minf((float)h, (float)w / 1.72f);
    pieces_ = h / 24 < 1 ? 1 : h / 24;
    for (Star& s : star_) { s.x = rnd(-1, 1); s.y = rnd(-1, 1); s.z = rnd(.05f, 1); }
    for (Spark& s : spark_) s.life = 0;
    for (Shell& s : shell_) s.on = false;
    for (Grain& g : grain_) { g.x = rnd(0, (float)w); g.y = rnd(0, (float)h); g.vx = g.vy = 0; g.c = g.tc = 0; g.delay = 0; }
    last_ = 1e9; beat_ = second_ = -1000000; morph_ = -1; grainAge_ = 0;
    return w > 0 && h > 0;
}

float Show::env(double t, int band) const {
    const float i = (float)((t + pk_->drop) * pk_->envHz);
    if (i < 0 || i >= (float)(pk_->envN - 1)) return 0;
    const int k = (int)i; const float f = i - (float)k;
    return mixf(pk_->env[k * 3 + band], pk_->env[k * 3 + 3 + band], f) * (1 / 255.f);
}

// --- сцена ---------------------------------------------------------------

void Show::prim(Kind k, float x, float y, float x1, float y1, float r, u32 c, bool sharp) {
    if (sharp) { if (sharps_ < MAX_SHARP) sharp_[sharps_++] = { x, y, x1, y1, r, c, k }; }
    else if (prims_ < MAX_PRIMS) prim_[prims_++] = { x, y, x1, y1, r, c, k };
}
void Show::label(const char* s, float cx, float cy, float size, u32 c, float alpha) {
    if (alpha > .01f && labels_ < 8) {
        const float w = textWidth(s, size), room = (float)w_ * .92f;
        if (w > room) size *= room / w;
        label_[labels_++] = { s, cx, cy, size, c, alpha };
    }
}
float Show::textWidth(const char* s, float size) const {
    float w = 0;
    while (*s) { const u32 cp = nextCp(s); for (int i = 0; i < pk_->glyphs; ++i) if (pk_->glyph[i].cp == cp) { w += pk_->glyph[i].adv; break; } }
    return w * size / (float)pk_->em;
}

// Северное сияние: три волны на грубой сетке, дальше её растягивает finalRows.
void Show::sky(double t) {
    const float a = (float)(t - (double)(i64)(t / 3600) * 3600);
    const float hot = t < 0 ? smooth(-600, -20, (float)t) : 1;
    const float low = env(t, 0), k = skyDim_;
    for (int y = 0; y <= SH; ++y) for (int x = 0; x <= SW; ++x) {
        const float fx = (float)x / SW, fy = (float)y / SH;
        const float wave = sine(fx * 5 + a * .21f + 2 * sine(fy * 2.3f + a * .13f)) * .5f + .5f;
        const float band = sine(fx * 3.1f - a * .17f + fy * 4) * .5f + .5f;
        const float up = 1 - fy, veil = wave * band * up * up;
        const float dx = fx - .5f, dy = fy - .5f, vig = 1 - 1.5f * (dx * dx + dy * dy);
        const float horizon = fy * fy * fy;
        float r = 7 + 26 * veil * hot + horizon * (18 + 60 * hot), g = 10 + 34 * veil * (1 - hot * .7f) + horizon * (16 + 14 * hot), b = 24 + 52 * veil + horizon * (34 - 14 * hot);
        const float s = maxf(0, vig) * k * (1 + low * .35f) * 256;
        u16* o = sky_[y * (SW + 1) + x];
        o[0] = (u16)minf(65535, r * s); o[1] = (u16)minf(65535, g * s); o[2] = (u16)minf(65535, b * s);
    }
}

void Show::stars(float dt, float speed, float k) {
    const float cx = (float)w_ * .5f, cy = (float)h_ * .5f, f = (float)w_ * .5f;
    const int n = quality_ == 2 ? STARS : quality_ ? STARS / 2 : STARS / 5;
    for (int i = 0; i < n; ++i) {
        Star& s = star_[i];
        const float z0 = s.z;
        s.z -= speed * dt;
        if (s.z < .03f) { s.x = rnd(-1, 1); s.y = rnd(-1, 1) * (float)h_ / (float)w_ * 1.4f; s.z = 1; continue; }
        const float x = cx + s.x * f / s.z, y = cy + s.y * f / s.z;
        if (x < -40 || x > (float)w_ + 40 || y < -40 || y > (float)h_ + 40) { if (s.z < .5f) s.z = .02f; continue; }
        const float a = sat((1 - s.z) * 1.5f) * k;
        const u32 c = i % 9 == 0 ? RED : i % 7 == 0 ? GOLD : i % 3 ? 0xBFD4FF : CREAM;
        const float r = u_ * .0011f / maxf(s.z, .12f) * .5f + .6f;
        const float zp = minf(z0 + speed * .012f, 1.2f);
        prim(LINE, x, y, cx + s.x * f / zp, cy + s.y * f / zp, r, bright(c, a));
    }
}

void Show::snow(double t, float k) {
    const int n = quality_ == 2 ? 260 : quality_ ? 140 : 50;
    const float s = (float)(t + 4000);
    for (int i = 0; i < n; ++i) {
        const u32 q = (u32)(i + 1) * 2654435761u, m = (q ^ q >> 15) * 2246822519u;
        const float near = (float)(m >> 24) / 255, v = .035f + near * .09f;
        float y = (float)(q >> 16) / 65536 + s * v; y -= (float)floori(y);
        float x = (float)(m & 0xFFFF) / 65536 + sine(s * (.3f + near * .4f) + (float)i) * .012f + s * .006f; x -= (float)floori(x);
        prim(DOT, x * (float)w_, (y * 1.06f - .03f) * (float)h_, 0, 0, u_ * (.0011f + near * near * .0042f) + .5f, bright(0xDCE8FF, k * (.25f + near * .6f)), true);
    }
}

void Show::gear(double t, float cx, float cy, float r, float k) {
    // Шестьдесят зубьев, горящие считают секунду; колесо щёлкает раз в секунду.
    const double left = -t;
    const float frac = (float)(left - (double)(i64)left);                // 1 -> 0 за секунду
    const float click = (float)((i64)left % 60) + backOut((1 - (1 - frac)) > .8f ? (1 - frac) * 5 : 1) * -1 + 1;
    const float turn = -click * (2 * PI / 60);
    const int sec = secondsLeft(left) % 60;
    const float r0 = r * .93f, r1 = r;
    for (int i = 0; i < 60; ++i) {
        const float a = turn + (float)i * (2 * PI / 60) - PI / 2, da = 2 * PI / 60;
        const bool lit = (i + 60 - sec) % 60 < 60 - sec || !sec;
        const u32 c = bright(i % 5 == 0 ? GOLD : lit ? RED : 0x4A6FB0, k * (lit ? .95f : .4f));
        const float x0 = cx + cosine(a - da * .28f) * r0, y0 = cy + sine(a - da * .28f) * r0, x1 = cx + cosine(a - da * .2f) * r1, y1 = cy + sine(a - da * .2f) * r1;
        const float x2 = cx + cosine(a + da * .2f) * r1, y2 = cy + sine(a + da * .2f) * r1, x3 = cx + cosine(a + da * .28f) * r0, y3 = cy + sine(a + da * .28f) * r0;
        const float x4 = cx + cosine(a + da * .72f) * r0, y4 = cy + sine(a + da * .72f) * r0;
        const float w = u_ * .0016f + .5f;
        prim(LINE, x0, y0, x1, y1, w, c, true); prim(LINE, x1, y1, x2, y2, w, c, true); prim(LINE, x2, y2, x3, y3, w, c, true); prim(LINE, x3, y3, x4, y4, w, c, true);
        if (lit && i % 5 == 0) prim(DOT, (x1 + x2) * .5f, (y1 + y2) * .5f, 0, 0, u_ * .012f, scale(c, 90));
    }
}

void Show::number(int value, int count, float cx, float cy, float h, int style, float pop, float alpha, float glow) {
    const float step = h * .755f, sc = h / (float)(pk_->dh * 3 / 4);
    for (int i = 0; i < count && digits_ < 12; ++i) {
        int p = 1; for (int k = i; k < count - 1; ++k) p *= 10;
        const bool turned = pop < 1 && (value % p == 0);                  // сменилась эта цифра
        const float k = turned ? pop : 1;
        Digit d;
        d.g = value / p % 10; d.cx = cx + ((float)i - (float)(count - 1) * .5f) * step; d.cy = cy;
        d.scale = sc * (turned ? mixf(1.28f, 1, smooth(0, 1, k)) : 1); d.sx = 1; d.rot = 0;
        d.extrude = style ? 14 : 9; d.glow = glow * (turned ? mixf(2.2f, 1, k) : 1); d.style = style; d.alpha = alpha;
        digit_[digits_++] = d;
    }
}
void Show::clock(double left, float cx, float cy, float h, float pop, float alpha) {
    const int s = secondsLeft(left), m = s / 60;
    const float sc = h / (float)(pk_->dh * 3 / 4), step = h * .755f;
    const int g[5] = { m / 10 % 10, m % 10, 10, s % 60 / 10, s % 10 };
    const float at[5] = { -1.9f, -.9f, 0, .9f, 1.9f };
    for (int i = 0; i < 5 && digits_ < 12; ++i) {
        const bool turned = pop < 1 && (i == 4 || (i == 3 && s % 10 == 9) || (i < 2 && s % 60 == 59));
        digit_[digits_++] = { g[i], cx + at[i] * step, cy, sc * (turned ? mixf(1.18f, 1, pop) : 1), 1, 0, 9, .8f, 0, alpha };
    }
}

void Show::burst(float x, float y, u32 c, int n, float power, int style) {
    if (quality_ == 1) n = n * 6 / 10; else if (!quality_) n /= 4;
    for (int i = 0; i < n; ++i) {
        Spark& s = spark_[sparkAt_]; sparkAt_ = (sparkAt_ + 1) % SPARKS;
        const float a = rnd(0, 2 * PI);
        float v = power * (style == 1 ? rnd(.92f, 1.05f) : style == 2 ? (float)(1 + i % 3) * .34f : root(rnd()) * 1.05f);
        s.x = x; s.y = y; s.vx = cosine(a) * v; s.vy = sine(a) * v;
        if (style == 3) { const float q = (float)i / (float)n * 2 * PI, sx = sine(q); s.vx = power * sx * sx * sx; s.vy = -power * (.8125f * cosine(q) - .3125f * cosine(2 * q) - .125f * cosine(3 * q) - .0625f * cosine(4 * q)); }
        s.life = s.max = rnd(1.1f, 2.3f); s.size = rnd(.8f, 1.5f); s.kind = (u8)(rnd() < .25f);
        s.c = rnd() < .2f ? CREAM : c;
    }
    prim(DOT, x, y, 0, 0, u_ * .16f, bright(c, .9f));
}
void Show::launch(float x, float y, u32 c, int style) {
    for (Shell& s : shell_) if (!s.on) {
        const float g = u_ * .55f, h = (float)h_ - y; const float v = root(2 * g * h);
        s = { x + rnd(-.04f, .04f) * u_, (float)h_ + 4, 0, -v, v / g * .96f, c, (u8)style, true };
        s.vx = (x - s.x) / s.fuse;
        return;
    }
}
void Show::shells(float dt) {
    for (Shell& s : shell_) {
        if (!s.on) continue;
        const float x = s.x, y = s.y;
        s.x += s.vx * dt; s.y += s.vy * dt; s.vy += u_ * .55f * dt; s.fuse -= dt;
        prim(LINE, x, y, s.x, s.y, u_ * .0022f + .6f, bright(s.c, .9f));
        prim(DOT, s.x, s.y, 0, 0, u_ * .008f, bright(CREAM, .6f));
        if (s.fuse <= 0) { s.on = false; burst(s.x, s.y, s.c, 170, u_ * rnd(.38f, .55f), s.style); }
    }
}
void Show::sparks(float dt) {
    const float drag = decay(.55f, dt), g = u_ * .16f;
    for (Spark& s : spark_) {
        if (s.life <= 0) continue;
        s.life -= dt;
        const float x = s.x, y = s.y;
        s.vx *= drag; s.vy = s.vy * drag + g * dt;
        s.x += s.vx * dt; s.y += s.vy * dt;
        float a = sat(s.life / s.max); a = a * (2 - a);
        if (s.kind && s.life < s.max * .5f) a *= rnd() < .5f ? .2f : 1.6f;        // мерцание на излёте
        const float r = u_ * .0021f * s.size + .5f;
        prim(LINE, x, y, s.x, s.y, r, bright(s.c, a * 1.25f));
    }
}

// Точки, из которых складываются год и логотипы.
void Show::gather(int what) {
    morph_ = what; grainAge_ = 0;
    const float cx = (float)w_ * .5f, cy = (float)h_ * .46f;
    const int n = quality_ == 2 ? MORPH : quality_ ? MORPH / 2 : MORPH / 5;
    for (int i = 0; i < n; ++i) {
        Grain& g = grain_[i];
        for (int tries = 0; tries < 40; ++tries) {
            if (!what) {
                const float h = u_ * .52f, step = h * .755f, sc = h / (float)(pk_->dh * 3 / 4);
                const int d = (int)(rnd() * 4), num[4] = { YEAR / 1000, YEAR / 100 % 10, YEAR / 10 % 10, YEAR % 10 };
                const int px = (int)(rnd() * (float)pk_->dw), py = (int)(rnd() * (float)pk_->dh);
                if (pk_->digits[(num[d] * pk_->dh + py) * pk_->dw + px] < 130) continue;
                g.tx = cx + ((float)d - 1.5f) * step + ((float)px - (float)pk_->dw * .5f) * sc; g.ty = cy + ((float)py - (float)pk_->dh * .5f) * sc; g.tc = rnd() < .8f ? GOLD : CREAM;
            } else {
                const Pack::Logo& l = pk_->logo[what - 1];
                const int px = (int)(rnd() * (float)l.w), py = (int)(rnd() * (float)l.h);
                const u32 c = l.px[py * l.w + px];
                if (c >> 24 < 200) continue;
                const float sc = minf(u_ * (what == 1 ? 1.3f : .95f) / (float)l.w, (float)w_ * .8f / (float)l.w);
                g.tx = cx + ((float)px - (float)l.w * .5f) * sc; g.ty = cy + ((float)py - (float)l.h * .5f) * sc; g.tc = c & 0xFFFFFF;
            }
            break;
        }
        const float a = rnd(0, 2 * PI), v = u_ * rnd(.3f, 1.5f);
        g.vx += cosine(a) * v; g.vy += sine(a) * v; g.delay = rnd(0, .7f);
    }
}
void Show::grains(double, float dt, float pull, float k) {
    if (morph_ < 0) return;
    grainAge_ += dt;
    const int n = quality_ == 2 ? MORPH : quality_ ? MORPH / 2 : MORPH / 5;
    const float mix = sat(dt * 3), r = u_ * .0017f + .5f, swirl = u_ * .7f;
    for (int i = 0; i < n; ++i) {
        Grain& g = grain_[i];
        const float p = pull * smooth(g.delay, g.delay + .9f, grainAge_);
        const float dx = g.tx - g.x, dy = g.ty - g.y;
        const float drag = decay(mixf(.5f, .075f, p), dt);
        const float d = root(dx * dx + dy * dy) + 1, s = swirl * (1 - p) / d;
        g.vx = g.vx * drag + (dx * 46 * p - dy * s * .8f) * dt; g.vy = g.vy * drag + (dy * 46 * p + dx * s * .8f) * dt;
        const float x = g.x, y = g.y;
        g.x += g.vx * dt; g.y += g.vy * dt;
        u32 c = 0; for (int b = 0; b < 24; b += 8) { const float o = (float)(g.c >> b & 255), q = (float)(g.tc >> b & 255); c |= (u32)(o + (q - o) * mix + .5f) << b; }
        g.c = c;
        prim(LINE, x, y, g.x, g.y, r, bright(c, k));
    }
}

void Show::corners(float a) {
    if (pics_ + 2 > 4 || a < .01f) return;
    const float m = u_ * .035f;
    const Pack::Logo &os = pk_->logo[0], &inc = pk_->logo[1];
    const float unit = w_ < h_ ? u_ * 1.55f : u_;
    const float s0 = unit * .235f / (float)os.w, s1 = unit * .165f / (float)inc.w;
    pic_[pics_++] = { 0, m + (float)os.w * s0 * .5f, (float)h_ - m - (float)os.h * s0 * .5f, s0, a };
    pic_[pics_++] = { 1, (float)w_ - m - (float)inc.w * s1 * .5f, (float)h_ - m - (float)inc.h * s1 * .5f, s1, a };
}

void Show::before(double t, float dt) {
    const double left = -t;
    const float W = (float)w_, H = (float)h_, cx = W * .5f;
    const bool music = t > -(double)pk_->drop;
    const bool portrait = H > W;
    const float captionY = H * (portrait ? .80f : .905f);
    const float low = env(t, 0), mid = env(t, 1);
    const float dark = smooth(-.72f, -.6f, (float)t);                       // тишина перед полночью
    const int sec = secondsLeft(left);
    const float into = (float)((double)sec - left);                         // сколько идёт эта секунда
    const float tension = smooth(-60, 0, (float)t);
    const int year = YEAR - sec;

    fade_ = .86f + .05f * tension; zoom_ = 1 + .006f + .03f * tension * (.4f + low); turn_ = .0006f + (music ? .004f * sine((float)t * .8f) : 0);
    skyDim_ = (1 - dark) * (1 - .35f * smooth(-60, -35, (float)t) * (music ? .4f : 1));
    light_ = (float)(t - (double)(i64)(t / 60) * 60) * .7f;
    const float beat = music ? low : 0;
    if (second_ != sec) {
        second_ = sec;
        if (sec <= 10 && sec > 0) {
            const u32 c = sec % 2 ? RED : GOLD;
            burst(cx, H * .44f, c, 260, u_ * 1.15f, 1);
        }
    }
    const float pop = sat(into / .22f);
    const float grow = (float)(1 - left / LEAD_S) < 0 ? 0 : (float)(1 - left / LEAD_S);
    if (dark < 1) {
        stars(dt, .05f + .22f * grow * grow + .9f * tension * tension + beat * .8f * tension, (1 - dark) * (.55f + .5f * tension));
        snow(t, (1 - smooth(-60, -30, (float)t)) * (1 - dark));
        const float last = sec <= 10 ? sat(into * 3) : 0;
        if (role_ == 0) {
            const float h = u_ * mixf(.24f, .47f, smooth(0, 1, grow)) * (1 + .05f * beat) * (sec <= 10 ? 1 + .06f * (1 - last) : 1);
            const float cy = H * .43f;
            gear(t, cx, cy, minf(H * .405f, W * .49f) * (1 + .02f * beat), (1 - dark) * .9f);
            number(year < 0 ? 0 : year, year < 1000 ? 3 : 4, cx, cy, h, 0, pop, 1 - dark, .55f + .6f * beat + .5f * tension);
            // Строка истории: держится, пока не придёт следующая, но не дольше семи секунд.
            const Story* st = nullptr;
            for (const Story& s : STORY) if (s.year <= year) st = &s;
            if (st && sec > 14) {
                const float age = (float)(year - st->year) + into;
                const float a = smooth(0, .35f, age) * (1 - smooth(6.2f, 7, age));
                label(st->text, cx, cy + h * .5f + u_ * .095f, u_ * (portrait ? .063f : .044f), GOLD, a);
            }
            if (sec > 10) {
                const int m = sec / 60, s = sec % 60; char* o = small_;
                const char* w = "До Нового года "; while (*w) *o++ = *w++;
                if (m >= 10) *o++ = (char)('0' + m / 10);
                *o++ = (char)('0' + m % 10); *o++ = ':'; *o++ = (char)('0' + s / 10); *o++ = (char)('0' + s % 10); *o = 0;
                label(small_, cx, captionY, u_ * (portrait ? .078f : mixf(.036f, .052f, grow)), CREAM, (1 - dark) * .92f);
            } else if (sec > 0) {
                int k = 0; if (sec == 10) { small_[k++] = '1'; small_[k++] = '0'; } else small_[k++] = (char)('0' + sec); small_[k] = 0;
                label(small_, cx, captionY, u_ * (portrait ? 2 : 1) * mixf(.19f, .11f, sat(into * 4)), sec <= 3 ? RED : GOLD, 1 - dark);
            }
        } else {
            const float h = u_ * mixf(.27f, .34f, grow) * (1 + .05f * beat);
            gear(t, cx, H * .44f, minf(H * .41f, W * .49f), (1 - dark) * .7f);
            if (sec > 10) { clock(left, cx, H * .44f, h, pop, 1 - dark); label("До Нового года", cx, captionY, u_ * (portrait ? .078f : .052f), CREAM, (1 - dark) * .92f); }
            else number(sec, sec == 10 ? 2 : 1, cx, H * .44f, u_ * .62f * mixf(1.25f, 1, sat(into * 4)), sec <= 3 ? 0 : 1, 1, 1 - dark, 1.2f);
        }
        corners((1 - dark) * .95f);
        if (music && mid > .35f) for (int i = 0; i < 3; ++i) prim(DOT, rnd(0, W), rnd(0, H), 0, 0, u_ * rnd(.004f, .02f), bright(PARTY[(int)(rnd() * 4)], mid));
        sparks(dt);
    } else {
        fade_ = .72f;
        // Одиночный удар за полсекунды: год вспыхивает последний раз и пропадает.
        const float hit = (float)t + .51f;
        if (hit >= 0) {
            const float a = hit < .05f ? 1 : maxf(0, 1 - (hit - .05f) * 3.2f);
            flash_ = (u32)(sat(1 - hit * 9) * 200);
            number(role_ ? 1 : YEAR - 1, role_ ? 1 : 4, cx, H * .43f, u_ * (.47f + hit * .1f), 0, 1, a, 1.4f * a);
        }
    }
    const float jolt = sec <= 10 ? (1 - sat(into * 5)) * .004f : 0;
    shakeX_ = rnd(-1, 1) * u_ * (jolt + beat * .0016f * tension); shakeY_ = rnd(-1, 1) * u_ * (jolt + beat * .0016f * tension);
}

void Show::after(double t, float dt) {
    const float W = (float)w_, H = (float)h_, cx = W * .5f, cy = H * .46f, f = (float)t;
    const float low = env(t, 0), high = env(t, 2);
    const bool music = t < (double)(pk_->envN / pk_->envHz) - (double)pk_->drop;
    light_ = f * 1.1f;
    fade_ = .885f; zoom_ = 1.012f + .02f * low; turn_ = .0025f * sine(f * .4f);
    skyDim_ = smooth(.05f, 1.6f, f);
    flash_ = (u32)(255 * (f < .06f ? 1 : maxf(0, 1 - (f - .06f) * 2.4f)));

    const int beat = floori(f * 2);                                          // 120 ударов в минуту
    if (beat != beat_) {
        beat_ = beat;
        if (beat == 0) {
            gather(0);
            for (Grain& g : grain_) { const float a = rnd(0, 2 * PI), v = u_ * rnd(.2f, 3.4f); g.x = cx; g.y = cy; g.vx = cosine(a) * v; g.vy = sine(a) * v; g.c = 0xFFFFFF; g.delay = rnd(.8f, 2.2f); }
            for (int i = 0; i < 5; ++i) burst(cx, cy, PARTY[i], 420, u_ * (1 + (float)i * .55f), i & 1);
        } else {
            const bool strong = music ? low > .55f || beat % 2 == 0 : beat % 3 == 0;
            const int many = !strong ? 0 : beat < 8 ? 3 : music && beat % 8 == 0 ? 4 : 1;
            for (int i = 0; i < many; ++i) {
                const u32 c = PARTY[(u32)(beat * 3 + i * 5) % 8];
                const float side = (beat + i) & 1 ? rnd(.04f, .34f) : rnd(.66f, .96f);
                burst(W * (many > 2 && i == 0 ? rnd(.3f, .7f) : side), H * rnd(.1f, .5f), c, 200, u_ * rnd(.4f, .7f), beat % 16 == 0 ? 3 : (beat + i) % 3);
            }
            if (beat % 2) launch(W * rnd(.08f, .92f), H * rnd(.12f, .36f), PARTY[(u32)beat * 7 % 8], beat % 3);
        }
    }
    // Кольца от взрыва и на сильную долю.
    for (int i = 0; i < 4; ++i) { const float a = f - (float)i * .09f; if (a > 0 && a < 1.5f) prim(RING, cx, cy, a * (2.1f - a * .5f) * u_ * 1.15f, 0, u_ * (.03f - .015f * a / 1.5f), bright(i & 1 ? GOLD : CREAM, (1.5f - a) * .5f)); }
    const float bar = f - (float)floori(f / 2) * 2;
    if (music && f > 2 && bar < .9f) prim(RING, cx, cy, bar * u_ * 1.25f, 0, u_ * .010f, bright(PARTY[floori(f / 2) & 7], (.9f - bar) * .5f));

    // Сцены по 12 секунд: год, ЫвакОС, Ывак Inc. Второй монитор идёт на одну вперёд.
    const float part = 12, own = f + (role_ ? part : 0);
    const int scene = floori(own / part) % 3; const float in = own - (float)floori(own / part) * part;
    const bool opening = f < part;
    if (opening && role_ == 0) {
        if (morph_ < 0) gather(0);
    } else if (morph_ != scene || beat_ == 0) {
        if (!(role_ && f < .9f)) gather(scene);
    }
    const float arrive = opening ? (role_ ? smooth(1.9f, 2.6f, f) : 1) : smooth(1.7f, 2.4f, in), leave = 1 - smooth(part - .35f, part, in);
    const float solid = arrive * leave;
    stars(dt, .1f + .35f * low, .7f);
    if (scene == 0 && !opening) grains(t, dt, 1, .55f + .5f * high - .4f * solid);
    else if (role_ == 0 && opening) grains(t, dt, .12f, .75f * (1 - smooth(5, 8, f)));
    else grains(t, dt, 1, .9f - .55f * solid);
    shells(dt); sparks(dt);

    const float slam = opening && !role_ ? f : in - 1.7f;
    if (scene == 0) {
        const float k = sat(slam / .42f), h = u_ * .52f * (opening ? mixf(3.4f, 1, backOut(k)) : mixf(1.12f, 1, backOut(k))) * (1 + .045f * low);
        number(YEAR, 4, cx, cy + sine(f * 1.3f) * u_ * .008f, h, 1, 1, solid * (opening ? sat(f * 8) : 1), 1 + 1.1f * low);
        for (int i = digits_ - 4; i < digits_; ++i) if (i >= 0) { digit_[i].cy += sine(f * 2.2f + (float)i * .8f) * u_ * .010f; digit_[i].rot = sine(f * 1.7f + (float)i) * .02f; }
    } else {
        const Pack::Logo& l = pk_->logo[scene - 1];
        const float sc = minf(u_ * (scene == 1 ? 1.3f : .95f) / (float)l.w, W * .8f / (float)l.w) * (1 + .03f * low);
        if (solid > .01f && pics_ < 4) pic_[pics_++] = { scene - 1, cx, cy, sc, solid };
        prim(DOT, cx, cy, 0, 0, u_ * .62f, bright(scene == 1 ? GOLD : NAVY, .035f + .05f * low));
    }
    const float hello = smooth(1.4f, 2.2f, f);
    label("С Новым годом!", cx, H * (H > W ? .80f : .885f) - (1 - hello) * u_ * .05f, u_ * ((H > W ? .12f : .082f) + .006f * low), CREAM, hello);
    corners(smooth(2.2f, 3.2f, f) * .95f);
    snow(t, smooth(3, 8, f) * .8f);
    const float jolt = maxf(0, 1 - f * .7f) * .02f + (music ? low * .0022f : 0);
    shakeX_ = rnd(-1, 1) * u_ * jolt; shakeY_ = rnd(-1, 1) * u_ * jolt;
}

void Show::update(double t, float dt) {
    prims_ = sharps_ = digits_ = labels_ = pics_ = 0; flash_ = 0; shakeX_ = shakeY_ = 0;
    if (t < 0) before(t, dt); else after(t, dt);
    for (int i = 0; i < digits_; ++i) { digit_[i].cx += shakeX_; digit_[i].cy += shakeY_; }
    sweep_ = (float)(t - (double)(i64)(t / 4) * 4) * .5f;
    if (sweep_ < 0) sweep_ += 2;
    sky(t);
}

void Show::frame(const Target& out, double t, Run run) {
    float dt = last_ > 1e8 ? .016f : (float)(t - last_);
    if (dt < 0 || dt > .5f) { dt = .016f; if (t < last_) { beat_ = second_ = -1000000; morph_ = -1; } }
    if (dt > .06f) dt = .06f;
    if (last_ < 0 && t >= 0) beat_ = -1000000;
    last_ = t; out_ = out;
    update(t, dt);
    u32* s = glow_; glow_ = prev_; prev_ = s;
    // След гаснет по времени, а не по кадрам: на медленной машине та же картинка.
    const float k = dt * 60; fade_ = 1 - (1 - fade_) * k; if (fade_ < .3f) fade_ = .3f;
    zoom_ = 1 + (zoom_ - 1) * k; turn_ *= k;
    run(glowJob, this, pieces_);
    run(finalJob, this, pieces_);
}

// --- картинка ------------------------------------------------------------

void Show::glowJob(int i, void* self) { Show* s = (Show*)self; s->glowRows(s->gh_ * i / s->pieces_, s->gh_ * (i + 1) / s->pieces_); }
void Show::finalJob(int i, void* self) { Show* s = (Show*)self; s->finalRows(s->h_ * i / s->pieces_, s->h_ * (i + 1) / s->pieces_); }

void Show::glowRows(int y0, int y1) {
    // Прошлый кадр чуть крупнее, повёрнут и темнее: отсюда хвосты и туннель.
    const float cx = (float)gw_ * .5f, cy = (float)gh_ * .46f, z = 1 / zoom_;
    const float ca = z * (1 - turn_ * turn_ * .5f), sa = z * turn_;
    const u32 k = (u32)(fade_ * 256);
    const i32 ux = (i32)(ca * 65536), uy = (i32)(sa * 65536);
    for (int y = y0; y < y1; ++y) {
        u32* d = glow_ + y * gw_;
        const float dy = (float)y - cy;
        i32 u = (i32)((cx - cx * ca - dy * sa) * 65536), v = (i32)((cy - cx * sa + dy * ca) * 65536);
        for (int x = 0; x < gw_; ++x, u += ux, v += uy) {
            const int px = u >> 16, py = v >> 16;
            if ((u32)px >= (u32)(gw_ - 1) || (u32)py >= (u32)(gh_ - 1)) { d[x] = 0; continue; }
            const u32* p = prev_ + py * gw_ + px;
            const u32 a = p[0], b = p[1], c = p[gw_], e = p[gw_ + 1];
            if (!(a | b | c | e)) { d[x] = 0; continue; }
            const u32 q = scale(lerp2(a, b, c, e, (u32)u >> 8 & 255, (u32)v >> 8 & 255), k);
            // Вычитаем единицу: иначе слабый след не гаснет никогда.
            d[x] = q - (((q | (q >> 1) | (q >> 2) | (q >> 3) | (q >> 4) | (q >> 5) | (q >> 6) | (q >> 7)) & 0x010101));
        }
    }
    for (int i = 0; i < digits_; ++i) glowDigit(y0, y1, digit_[i]);
    for (int i = 0; i < prims_; ++i) paintPrim(glow_, gw_, gw_, y0, y1, prim_[i], .5f);
}

void Show::paintPrim(u32* px, int w, int stride, int y0, int y1, const Prim& p, float k) const {
    const float x = p.x * k, y = p.y * k, r = maxf(p.r * k, .7f), ir = 1 / (r * r);
    if (!(p.c & 0xFFFFFF)) return;
    if (p.kind == RING) {
        const float R = p.x1 * k, out = R + r, in = maxf(0, R - r);
        int a = floori(y - out), b = floori(y + out) + 1; if (a < y0) a = y0; if (b > y1) b = y1;
        for (int yy = a; yy < b; ++yy) {
            const float dy = (float)yy - y, o2 = out * out - dy * dy; if (o2 <= 0) continue;
            const float hx = root(o2), i2 = in * in - dy * dy, gap = i2 > 0 ? root(i2) : -1;
            u32* d = px + yy * stride;
            auto span = [&](float l, float q) {
                int xa = floori(l), xb = floori(q) + 1; if (xa < 0) xa = 0; if (xb > w) xb = w;
                for (int xx = xa; xx < xb; ++xx) { const float dx = (float)xx - x, e = (root(dx * dx + dy * dy) - R) / r, v = 1 - e * e; if (v > 0) d[xx] = addSat(d[xx], scale(p.c, (u32)(v * v * 256))); }
            };
            if (gap < 0) span(x - hx, x + hx); else { span(x - hx, x - gap); span(x + gap, x + hx); }
        }
        return;
    }
    if (p.kind == DOT) {
        int a = floori(y - r), b = floori(y + r) + 2; if (a < y0) a = y0; if (b > y1) b = y1;
        int xa = floori(x - r), xb = floori(x + r) + 2; if (xa < 0) xa = 0; if (xb > w) xb = w;
        for (int yy = a; yy < b; ++yy) {
            const float dy = (float)yy - y; u32* d = px + yy * stride;
            for (int xx = xa; xx < xb; ++xx) { const float dx = (float)xx - x, v = 1 - (dx * dx + dy * dy) * ir; if (v > 0) d[xx] = addSat(d[xx], scale(p.c, (u32)(v * v * 256))); }
        }
        return;
    }
    const float x1 = p.x1 * k, y1f = p.y1 * k, vx = x1 - x, vy = y1f - y, len2 = vx * vx + vy * vy;
    int a = floori(minf(y, y1f) - r), b = floori(maxf(y, y1f) + r) + 2; if (a < y0) a = y0; if (b > y1) b = y1;
    if (a >= b) return;
    const float il = len2 > 1e-4f ? 1 / len2 : 0, wide = r * (absf(vy) > 1e-3f ? root(len2) / absf(vy) : 1e6f);
    const float lo = minf(x, x1) - r, hi = maxf(x, x1) + r;
    for (int yy = a; yy < b; ++yy) {
        const float py = (float)yy - y;
        float l = lo, q = hi;
        if (wide < 1e5f) { const float m = x + vx * py / vy; l = maxf(lo, m - wide - 1); q = minf(hi, m + wide + 1); }
        int xa = floori(l), xb = floori(q) + 2; if (xa < 0) xa = 0; if (xb > w) xb = w;
        u32* d = px + yy * stride;
        for (int xx = xa; xx < xb; ++xx) {
            const float qx = (float)xx - x, s = sat((qx * vx + py * vy) * il), ex = qx - vx * s, ey = py - vy * s, v = 1 - (ex * ex + ey * ey) * ir;
            if (v > 0) d[xx] = addSat(d[xx], scale(p.c, (u32)(v * v * 256)));
        }
    }
}

namespace {
// Поле расстояний с точкой между пикселями. Снаружи - далеко.
inline float take(const u8* f, int w, int h, float x, float y) {
    const int ix = floori(x), iy = floori(y);
    if (ix < 0 || iy < 0 || ix >= w - 1 || iy >= h - 1) return -1;
    const float fx = x - (float)ix, fy = y - (float)iy; const u8* p = f + iy * w + ix;
    const float a = p[0] + ((float)p[1] - p[0]) * fx, b = p[w] + ((float)p[w + 1] - p[w]) * fx;
    return (a + (b - a) * fy - 128) * (1 / 127.f);
}
struct Box { int x0, x1, y0, y1; float ia, ib, ic, id; };
Box place(float cx, float cy, float w, float h, float sc, float rot, float extra, int y0, int y1, int lim) {
    const float c = cosine(rot), s = sine(rot), hw = (w * absf(c) + h * absf(s)) * sc * .5f + extra, hh = (w * absf(s) + h * absf(c)) * sc * .5f + extra;
    Box b{ floori(cx - hw), floori(cx + hw) + 2, floori(cy - hh), floori(cy + hh) + 2, c / sc, s / sc, -s / sc, c / sc };
    if (b.x0 < 0) b.x0 = 0;
    if (b.x1 > lim) b.x1 = lim;
    if (b.y0 < y0) b.y0 = y0;
    if (b.y1 > y1) b.y1 = y1;
    return b;
}
}

void Show::glowDigit(int y0, int y1, const Digit& d) const {
    const float k = d.glow * d.alpha * (d.style ? .20f : .17f);
    if (k < .01f) return;
    const int w = pk_->dw, h = pk_->dh; const u8* f = pk_->digits + d.g * w * h;
    const Box b = place(d.cx * .5f, d.cy * .5f, (float)w, (float)h, d.scale * .5f, d.rot, 0, y0, y1, gw_);
    const u32 c = d.style ? 0xFF6A12 : 0xE83A24;
    for (int y = b.y0; y < b.y1; ++y) for (int x = b.x0; x < b.x1; ++x) {
        const float qx = (float)x - d.cx * .5f, qy = (float)y - d.cy * .5f;
        const float v = take(f, w, h, qx * b.ia + qy * b.ib + (float)w * .5f, qx * b.ic + qy * b.id + (float)h * .5f);
        if (v <= -1) continue;
        const float g = v > 0 ? 1 : 1 + v; const float a = g * g * k * 256;
        if (a >= 1) { u32& o = glow_[y * gw_ + x]; o = addSat(o, scale(c, a > 256 ? 256 : (u32)a)); }
    }
}

// Рубленая цифра: грань видно по тому, куда смотрит поле расстояний. За ней тело вглубь.
void Show::paintDigit(int y0, int y1, const Digit& d) const {
    if (d.alpha < .01f) return;
    const int w = pk_->dw, h = pk_->dh; const u8* f = pk_->digits + d.g * w * h;
    const int deep = quality_ == 2 ? d.extrude : quality_ ? d.extrude * 2 / 3 : d.extrude / 2;
    const float reach = d.scale * (float)h * (d.style ? .075f : .05f);
    const Box b = place(d.cx, d.cy, (float)w, (float)h, d.scale, d.rot, reach, y0, y1, w_);
    const float lx = cosine(light_ * .35f) * .8f, ly = -.75f, soft = (float)pk_->dspread * d.scale;      // точек экрана на единицу поля
    // Тело уходит к середине экрана и вниз.
    float ex = ((float)w_ * .5f - d.cx) / (float)w_ * 1.3f, ey = 1; { const float n = reach / root(ex * ex + ey * ey); ex *= n; ey *= n; }
    const float kx = ex * b.ia + ey * b.ib, ky = ex * b.ic + ey * b.id;
    const u32 al = (u32)(d.alpha * 256);
    // Цвет точки и её плотность 0..256. edge - рядом край, где соседние точки разные.
    // skip - на сколько точек вокруг заведомо пусто.
    struct Dot { u32 c, a; bool edge; float skip = 0; };
    constexpr float CLOSE = 2;
    auto shade = [&](int x, int y) -> Dot {
        const float qx = (float)x - d.cx, qy = (float)y - d.cy;
        const float u = qx * b.ia + qy * b.ib + (float)w * .5f, v = qx * b.ic + qy * b.id + (float)h * .5f;
        const float s = take(f, w, h, u, v), cover = s * soft + .5f;
        if (cover > 0) {
            float gx = take(f, w, h, u + 1.5f, v) - take(f, w, h, u - 1.5f, v), gy = take(f, w, h, u, v + 1.5f) - take(f, w, h, u, v - 1.5f);
            const float n = gx * gx + gy * gy; float lit = 0;
            if (n > 1e-5f) { const float q = 1 / root(n); lit = (-gx * lx - gy * ly) * -q; }
            lit = lit * .5f + .5f;
            const float vert = v / (float)h;
            float shine = (u + v * .45f) / (float)w * .5f + (d.cx / (float)w_) * 2 - sweep_ * 2.2f; shine = 1 - absf(shine) * 5; if (shine < 0) shine = 0;
            u32 c;
            if (d.style) { c = blend(0xA8540C, 0xFFE27A, (u32)(sat(lit) * 256)); c = blend(c, 0xFFF6D0, (u32)(sat(1 - vert * 1.6f) * 90)); }
            else c = blend(0xB52A1C, 0xFBF3E2, (u32)(sat(lit) * 256));
            if (s * (float)pk_->dspread < 1.6f) c = blend(c, d.style ? 0xFFF9E0 : 0xFFE9D8, 150);     // кромка
            if (shine > 0) c = addSat(c, scale(0xFFFFFF, (u32)(shine * 120)));
            if (cover >= 1) return { c, al, s * soft < CLOSE };
            // Край грани: тёмное подмешиваем только там, где за ним тело, иначе по верху идут чёрные чёрточки.
            const float q = 1 / (float)deep, body = sat(take(f, w, h, u - kx * q, v - ky * q) * soft + .5f);
            const float full = cover + (1 - cover) * body;
            c = blend(d.style ? 0x5A2406 : 0x10203A, c, (u32)(cover / full * 256));
            return { c, (u32)(full * (float)al), true };
        }
        // Ближе чем на s до цифры не подойти: дальние точки отпадают сразу, остальным не с начала.
        const float far0 = -s * soft - .5f;
        if (far0 > reach) return { 0, 0, false, far0 - reach };
        int k = (int)(far0 / reach * (float)deep); if (k < 1) k = 1;
        float best = 0, was = s;
        for (; k <= deep; ++k) {
            const float q = (float)k / (float)deep, e = take(f, w, h, u - kx * q, v - ky * q);
            if (e * soft + .5f > 0) { best = minf(1, e * soft + .5f); was = e > was ? sat(e / (e - was + 1e-4f)) : 0; break; }
            was = e;
        }
        if (k > deep) return { 0, 0, far0 < CLOSE };
        // Луч задел край слоя: тело сплошное, поэтому смотрим и следующий слой. Иначе между слоями просвечивает фон.
        if (best < 1 && k < deep) { const float q = (float)(k + 1) / (float)deep; best = maxf(best, minf(1, take(f, w, h, u - kx * q, v - ky * q) * soft + .5f)); }
        const float depth = sat(((float)k - was) / (float)deep);
        const u32 near = d.style ? 0xB4570F : 0x274A78, far = d.style ? 0x3A1404 : 0x0A1426;
        return { blend(near, far, (u32)(depth * 256)), (u32)(best * (float)al), far0 < CLOSE || best < 1 };
    };
    // Внутри грани цвет меняется плавно: считаем углы клетки, остальное между ними. Клетку с краем
    // или ребром считаем по точкам. Сетка общая для всех кусков кадра, швов нет.
    constexpr int GRID = 1024;
    Dot line[2][GRID];
    const int gx0 = b.x0 / CELL, cols = (b.x1 + CELL - 1) / CELL - gx0;
    if (cols + 1 > GRID || b.x0 >= b.x1 || b.y0 >= b.y1) return;
    Dot *top = line[0], *low = line[1];
    auto fillLine = [&](Dot* o, int y) {
        for (int i = 0; i <= cols;) {
            o[i] = shade((gx0 + i) * CELL, y);
            int n = (int)(o[i].skip * (1.f / CELL));
            for (++i; n > 0 && i <= cols; --n, ++i) o[i] = { 0, 0, false };
        }
    };
    auto apart = [](u32 a, u32 q) {
        for (int k = 0; k < 24; k += 8) { const int e = (int)(a >> k & 255) - (int)(q >> k & 255); if (e > 14 || e < -14) return true; }
        return false;
    };
    fillLine(low, b.y0 / CELL * CELL);
    for (int cy = b.y0 / CELL * CELL; cy < b.y1; cy += CELL) {
        Dot* t = top; top = low; low = t;
        fillLine(low, cy + CELL);
        const int ya = cy < b.y0 ? b.y0 : cy, yb = cy + CELL > b.y1 ? b.y1 : cy + CELL;
        for (int i = 0; i < cols; ++i) {
            const Dot &p = top[i], &q = top[i + 1], &r = low[i], &e = low[i + 1];
            const bool edge = p.edge || q.edge || r.edge || e.edge;
            if (!edge && !(p.a | q.a | r.a | e.a)) continue;
            const int cx = (gx0 + i) * CELL, xa = cx < b.x0 ? b.x0 : cx, xb = cx + CELL > b.x1 ? b.x1 : cx + CELL;
            const bool flat = !edge && p.a == q.a && p.a == r.a && p.a == e.a && !apart(p.c, q.c) && !apart(p.c, r.c) && !apart(p.c, e.c) && !apart(q.c, r.c);
            for (int y = ya; y < yb; ++y) {
                u32* o = out_.px + y * out_.stride;
                if (flat) {
                    const u32 k = (u32)(y - cy) * (256 / CELL), l = blend(p.c, r.c, k), m = blend(q.c, e.c, k);
                    for (int x = xa; x < xb; ++x) { const u32 c = blend(l, m, (u32)(x - cx) * (256 / CELL)); o[x] = p.a >= 256 ? c : blend(o[x], c, p.a); }
                } else for (int x = xa; x < xb; ++x) { const Dot z = shade(x, y); if (z.a) o[x] = blend(o[x], z.c, z.a); }
            }
        }
    }
}

void Show::paintLabel(int y0, int y1, const Label& l) const {
    const float sc = l.size / (float)pk_->em, soft = (float)pk_->tspread * sc;
    float x = l.cx - textWidth(l.s, l.size) * .5f; const float top = l.cy - (float)pk_->ascent * sc * .5f - l.size * .06f;
    if ((float)y1 < top - l.size || (float)y0 > top + l.size * 2) return;
    const char* s = l.s;
    while (*s) {
        const u32 cp = nextCp(s);
        const Pack::Glyph* g = nullptr;
        for (int i = 0; i < pk_->glyphs; ++i) if (pk_->glyph[i].cp == cp) { g = &pk_->glyph[i]; break; }
        if (!g) continue;
        if (g->w) {
            const float gx = x + (float)g->x * sc, gy = top + (float)g->y * sc, inv = 1 / sc;
            int a = floori(gy), b = floori(gy + (float)g->h * sc) + 1, xa = floori(gx), xb = floori(gx + (float)g->w * sc) + 1;
            if (a < y0) a = y0;
            if (b > y1) b = y1;
            if (xa < 0) xa = 0;
            if (xb > w_) xb = w_;
            const u8* f = pk_->text + g->off;
            for (int y = a; y < b; ++y) {
                u32* o = out_.px + y * out_.stride;
                for (int xx = xa; xx < xb; ++xx) {
                    const float v = take(f, g->w, g->h, ((float)xx - gx) * inv - .5f, ((float)y - gy) * inv - .5f);
                    if (v <= -1) continue;
                    const float in = sat(v * soft + .5f), halo = sat(1 + v * 1.15f); // тёмная подложка: буквы читаются и поверх салюта
                    u32 c = o[xx];
                    if (halo > 0) c = scale(c, (u32)(256 - 170 * halo * halo * l.alpha));
                    if (in > 0) c = blend(c, l.c, (u32)(in * l.alpha * 256));
                    o[xx] = c;
                }
            }
        }
        x += g->adv * sc;
    }
}

void Show::paintPic(int y0, int y1, const Pic& p) const {
    if (p.alpha < .01f) return;
    const Pack::Logo& l = pk_->logo[p.which];
    const Box b = place(p.cx, p.cy, (float)l.w, (float)l.h, p.scale, 0, 0, y0, y1, w_);
    const float inv = 1 / p.scale; const u32 al = (u32)(p.alpha * 256);
    // Уменьшенную картинку берём с усреднением: мелкий логотип в углу иначе рябит.
    const int step = inv > 1.5f ? (int)(inv + .5f) : 1;
    for (int y = b.y0; y < b.y1; ++y) {
        u32* o = out_.px + y * out_.stride;
        for (int x = b.x0; x < b.x1; ++x) {
            const float u = ((float)x - p.cx) * inv + (float)l.w * .5f, v = ((float)y - p.cy) * inv + (float)l.h * .5f;
            const int ix = floori(u), iy = floori(v);
            if (ix < 0 || iy < 0 || ix + step >= l.w || iy + step >= l.h) continue;
            u32 c, a;
            if (step == 1) {
                const u32* q = l.px + iy * l.w + ix; const u32 fx = (u32)((u - (float)ix) * 256), fy = (u32)((v - (float)iy) * 256);
                c = lerp2(q[0], q[1], q[l.w], q[l.w + 1], fx, fy);
                a = ((q[0] >> 24) * (256 - fx) + (q[1] >> 24) * fx) * (256 - fy) + ((q[l.w] >> 24) * (256 - fx) + (q[l.w + 1] >> 24) * fx) * fy; a >>= 16;
            } else {
                u32 r = 0, g = 0, bl = 0, aa = 0;
                for (int j = 0; j < step; ++j) for (int i = 0; i < step; ++i) { const u32 q = l.px[(iy + j) * l.w + ix + i]; aa += q >> 24; r += q >> 16 & 255; g += q >> 8 & 255; bl += q & 255; }
                const u32 n = (u32)(step * step); c = r / n << 16 | g / n << 8 | bl / n; a = aa / n;
            }
            if (!a) continue;
            o[x] = addSat(scale(o[x], 256 - ((a + (a >> 7)) * al >> 8)), scale(c, al));
        }
    }
}

void Show::finalRows(int y0, int y1) {
    static const u16 DITHER[4][4] = { { 0, 128, 32, 160 }, { 192, 64, 224, 96 }, { 48, 176, 16, 144 }, { 240, 112, 208, 80 } };
    const u32 flash = flash_ > 255 ? 0xFFFFFF : flash_ * 0x010101;
    const int sx = (int)shakeX_ / 2, sy = (int)shakeY_ / 2;
    for (int y = y0; y < y1; ++y) {
        u32* o = out_.px + y * out_.stride;
        // строка неба
        const float fy = (float)y * SH / (float)h_; int iy = (int)fy; if (iy >= SH) iy = SH - 1;
        const float ty = fy - (float)iy;
        float row[SW + 1][3];
        for (int i = 0; i <= SW; ++i) for (int c = 0; c < 3; ++c) row[i][c] = mixf(sky_[iy * (SW + 1) + i][c], sky_[(iy + 1) * (SW + 1) + i][c], ty);
        int gy = (y >> 1) + sy; if (gy < 0) gy = 0; if (gy > gh_ - 2) gy = gh_ - 2;
        const u32 *g0 = glow_ + gy * gw_, *g1 = g0 + gw_; const bool vy = y & 1;
        const u16* di = DITHER[y & 3];
        for (int i = 0; i < SW; ++i) {
            const int xa = w_ * i / SW, xb = w_ * (i + 1) / SW; if (xa == xb) continue;
            const float inv = 1 / (float)(xb - xa);
            i32 at[3], by[3];
            for (int c = 0; c < 3; ++c) { at[c] = (i32)row[i][c] << 8; by[c] = (i32)((row[i + 1][c] - row[i][c]) * inv * 256); }
            // Простые проходы без ветвлений: компилятор раскладывает их на векторы.
            for (int x = xa; x < xb; ++x) {
                const i32 n = x - xa, q = di[x & 3];
                i32 r = (((at[0] + by[0] * n) >> 8) + q) >> 8, g = (((at[1] + by[1] * n) >> 8) + q) >> 8, bl = (((at[2] + by[2] * n) >> 8) + q) >> 8;
                r = r > 255 ? 255 : r; g = g > 255 ? 255 : g; bl = bl > 255 ? 255 : bl;
                o[x] = (u32)r << 16 | (u32)g << 8 | (u32)bl;
            }
        }
        // Свечение ровно вдвое мельче: хватает полусумм соседей. Кусками, чтобы не держать строку в памяти.
        constexpr int PART = 256;
        for (int x0 = 0; x0 < w_; x0 += PART * 2) {
            u32 near[PART + 1];
            const int n = w_ - x0 < PART * 2 ? w_ - x0 : PART * 2, m = (n + 1) / 2, from = (x0 >> 1) + sx;
            u32 any = 0;
            if (from >= 0 && from + m < gw_) {
                const u32 *a = g0 + from, *b = vy ? g1 + from : a;
                for (int k = 0; k <= m; ++k) { near[k] = half(a[k], b[k]); any |= near[k]; }
            } else for (int k = 0; k <= m; ++k) {
                int gx = from + k; if (gx < 0) gx = 0; if (gx > gw_ - 1) gx = gw_ - 1;
                near[k] = vy ? half(g0[gx], g1[gx]) : g0[gx]; any |= near[k];
            }
            if (!any) continue;
            u32 wide[PART * 2];
            for (int k = 0; k < m; ++k) { wide[k * 2] = near[k]; wide[k * 2 + 1] = half(near[k], near[k + 1]); }
            u32* q = o + x0;
            for (int k = 0; k < n; ++k) q[k] = addSat(q[k], wide[k]);
        }
    }
    for (int i = 0; i < sharps_; ++i) paintPrim(out_.px, w_, out_.stride, y0, y1, sharp_[i], 1);
    for (int i = 0; i < pics_; ++i) paintPic(y0, y1, pic_[i]);
    for (int i = 0; i < digits_; ++i) paintDigit(y0, y1, digit_[i]);
    for (int i = 0; i < labels_; ++i) paintLabel(y0, y1, label_[i]);
    if (flash_) for (int y = y0; y < y1; ++y) { u32* o = out_.px + y * out_.stride; for (int x = 0; x < w_; ++x) o[x] = addSat(o[x], flash); }
    for (int y = y0; y < y1; ++y) { u32* o = out_.px + y * out_.stride; for (int x = 0; x < w_; ++x) o[x] |= 0xFF000000; }
}
}
