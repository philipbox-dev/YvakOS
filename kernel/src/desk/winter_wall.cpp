// ЫвакОС - живые зимние обои: домик в лесу и северное сияние над озером.
// Неподвижная часть считается один раз, дальше обновляются только огни, дым, звёзды и небо
// с сиянием. Под окном во весь экран всё останавливается.
#include "winter_desk.hpp"
#include "applist.hpp"
#include "../framebuffer.hpp"
#include "../ui/parallel.hpp"
#include "../ui/winter_sim.hpp"

namespace yvak::desk {
namespace {
using ui::winter::Rng;
constexpr float TAU = 6.2831853f;

u32 mix(u32 a, u32 b, float t) {
    u32 k = (u32)(fclamp(t, 0, 1) * 256), i = 256 - k;
    return ((((a & 0xFF00FFu) * i + (b & 0xFF00FFu) * k) >> 8) & 0xFF00FFu) | ((((a & 0x00FF00u) * i + (b & 0x00FF00u) * k) >> 8) & 0x00FF00u);
}
u32 noise2(int x, int y) { u32 h = (u32)x * 374761393u + (u32)y * 668265263u; h = (h ^ (h >> 13)) * 1274126177u; return h ^ (h >> 16); }
float smoothNoise(float x, float y) {
    int ix = ifloor(x), iy = ifloor(y);
    float fx = x - (float)ix, fy = y - (float)iy;
    fx = fx * fx * (3 - 2 * fx); fy = fy * fy * (3 - 2 * fy);
    auto v = [](int a, int b) { return (float)(noise2(a, b) & 0xFFFF) / 65535.0f; };
    return (v(ix, iy) * (1 - fx) + v(ix + 1, iy) * fx) * (1 - fy) + (v(ix, iy + 1) * (1 - fx) + v(ix + 1, iy + 1) * fx) * fy;
}
float ridge(float x, float seed, int octaves) {
    float s = 0, a = 0.5f, f = 1;
    for (int i = 0; i < octaves; ++i) { s += a * smoothNoise(x * f + seed, seed * 3 + (float)i * 17); a *= 0.5f; f *= 2.1f; }
    return s;
}

// Один монитор: кусок обоев и его неподвижная копия.
struct View { Surface out, base; Rect logical; float u; int w, h; u32* curtain = nullptr; };
View g_view[fb::MAX_OUTPUTS];
int g_views = 0;
int g_scene = SCENE_NONE;
u64 g_t0 = 0, g_last = 0;
int g_frame = 0;

float horizon(const View& v) { return (float)v.h * (g_scene == SCENE_AURORA ? 0.60f : 0.64f); }

void gradientSky(View& v, const u32* stops, const float* at, int n) {
    int k = v.out.scale;
    for (int y = 0; y < v.out.h; ++y) {
        float f = (float)y / (float)v.out.h;
        int i = 0; while (i < n - 2 && f > at[i + 1]) ++i;
        float t = (f - at[i]) / (at[i + 1] - at[i]);
        u32* row = v.out.row(y);
        // Мелкий шум вместо полос: переход тёмного неба в восьми битах иначе ступеньками.
        for (int x = 0; x < v.out.w; ++x) row[x] = 0xFF000000u | mix(stops[i], stops[i + 1], t + ((float)(noise2(x / k, y / k) & 255) / 255.0f - 0.5f) * 0.018f);
    }
}

// Гряда: всё ниже линии закрашено, цвет к низу уходит в дымку.
// even - дымка по высоте экрана, а не от гребня: у дальних гор иначе видны вертикальные полосы.
template <class Line> void fillBelow(View& v, Line line, u32 top, u32 bottom, float fade, float to, float even = -1) {
    Surface& s = v.out;
    float k = (float)s.scale;
    for (int x = 0; x < s.w; ++x) {
        float y0 = line((float)x / k) * k;
        for (int y = imax(0, ifloor(y0)); y < imin(s.h, (int)(to * k)); ++y) {
            float a = fclamp((float)y + 1 - y0, 0, 1);
            u32& d = s.row(y)[x];
            d = 0xFF000000u | mix(d & 0xFFFFFFu, mix(top, bottom, ((float)y - (even >= 0 ? even * k : y0)) / (fade * k)), a);
        }
    }
}

void fir(Painter& p, float x, float y, float h, u32 dark, u32 light, float snow, Rng& g) {
    p.fillRound(Rect((int)(x - h * 0.02f), (int)(y - h * 0.09f), imax(2, (int)(h * 0.045f)), (int)(h * 0.1f)), 1, rgb(mix(dark, 0x3A2A22, 0.5f)));
    constexpr int TIERS = 7;
    for (int t = 0; t < TIERS; ++t) {
        float f = (float)t / TIERS, yb = y - h * (0.07f + 0.78f * f), half = h * 0.215f * (1 - f * 0.86f) * g.in(0.9f, 1.1f), yt = yb - h * 0.235f * (1 - f * 0.3f);
        float lean = g.in(-0.02f, 0.02f) * h;
        float body[14] = { x, yt, x + half * 0.55f, yb - h * 0.045f, x + half, yb + lean * 0.3f, x + half * 0.3f, yb - h * 0.012f, x - half * 0.25f, yb + h * 0.004f, x - half, yb - lean * 0.3f, x - half * 0.5f, yb - h * 0.05f };
        p.polygon(body, 7, rgb(dark));
        float side[6] = { x, yt, x - half * 0.92f, yb - h * 0.004f, x - half * 0.12f, yb - h * 0.012f };
        p.polygon(side, 3, withAlpha(rgb(light), 90));
        if (snow <= 0) continue;
        float cap[8] = { x + half * 0.08f, yt + h * 0.02f, x - half * 0.95f, yb - h * 0.004f, x - half * 0.45f, yb - h * 0.028f, x - half * 0.2f, yb - h * 0.062f };
        p.polygon(cap, 4, withAlpha(rgb(0xE8F0FF), (u32)(snow * 205)));
        float cap2[6] = { x + half * 0.98f, yb, x + half * 0.42f, yb - h * 0.062f, x + half * 0.5f, yb - h * 0.022f };
        p.polygon(cap2, 3, withAlpha(rgb(0xBFD0F0), (u32)(snow * 170)));
    }
}

void glow(Painter& p, float x, float y, float r, u32 c, float power) {
    Surface& s = p.surface();
    int k = s.scale;
    float ir2 = 1 / (r * r);
    for (int py = imax(0, (int)((y - r) * k)); py < imin(s.h, (int)((y + r) * k)); ++py)
        for (int px = imax(0, (int)((x - r) * k)); px < imin(s.w, (int)((x + r) * k)); ++px) {
            float dx = ((float)px + 0.5f) / k - x, dy = ((float)py + 0.5f) / k - y, q = 1 - (dx * dx + dy * dy) * ir2;
            if (q <= 0) continue;
            u32& d = s.row(py)[px];
            d = 0xFF000000u | mix(d & 0xFFFFFFu, c, q * q * power);
        }
}

// --- домик ---

struct Cabin { float x, y, w, h; };
Cabin cabinOf(const View& v) { float u = v.u; return { (float)v.w * 0.69f, (float)v.h * 0.79f, 250 * u, 118 * u }; }
constexpr int WINDOWS = 3;
Rect windowOf(const Cabin& c, int i, float u) { return Rect((int)(c.x - c.w * 0.40f + (float)i * c.w * 0.30f + (i == 2 ? c.w * 0.06f : 0)), (int)(c.y - c.h * 0.66f), (int)(38 * u), (int)(42 * u)); }
constexpr int HOUSE_LEDS = 18, TREE_LEDS = 30;
Point houseLed(const Cabin& c, int i) {
    float q = 2 * (float)i / (HOUSE_LEDS - 1) - 1;
    return Point{ (int)(c.x + q * c.w * 0.62f), (int)(c.y - c.h * 1.02f - (1 - fabsf_(q)) * c.h * 0.86f + 5) };
}
Point treeLed(const View& v, int i) {
    float f = ((float)i + 0.5f) / TREE_LEDS, u = v.u, a = f * 31;
    return Point{ (int)((float)v.w * 0.505f + sinf_(a) * f * 47 * u), (int)((float)v.h * 0.865f - 218 * u + f * 192 * u) };
}

void paintCabin(View& v, Painter& p) {
    Cabin c = cabinOf(v);
    float u = v.u;
    glow(p, c.x, c.y - c.h * 0.3f, 330 * u, 0xFFB35C, 0.42f);
    p.fill(Rect((int)(c.x - c.w / 2), (int)(c.y - c.h), (int)c.w, (int)c.h), rgb(0x4A2F28));
    for (float y = c.y - c.h; y < c.y; y += 13 * u) {
        p.fill(Rect((int)(c.x - c.w / 2), (int)y, (int)c.w, imax(1, (int)(2 * u))), rgb(0x2E1C1A));
        p.fill(Rect((int)(c.x - c.w / 2), (int)(y + 4 * u), (int)c.w, imax(1, (int)(2 * u))), rgba(0x9A6A50, 110));
    }
    p.fill(Rect((int)(c.x + c.w * 0.22f), (int)(c.y - c.h * 2.0f), (int)(28 * u), (int)(70 * u)), rgb(0x5A3A36));
    p.fillRound(Rect((int)(c.x + c.w * 0.22f - 4 * u), (int)(c.y - c.h * 2.0f - 9 * u), (int)(36 * u), (int)(14 * u)), 7 * u, rgb(0xF2F6FF));
    float gable[6] = { c.x - c.w * 0.5f, c.y - c.h, c.x, c.y - c.h * 1.86f, c.x + c.w * 0.5f, c.y - c.h };
    p.polygon(gable, 3, rgb(0x54362D));
    // Снег на крыше лежит толстым одеялом и свисает с края.
    float roof[14] = { c.x - c.w * 0.66f, c.y - c.h * 0.95f, c.x - c.w * 0.62f, c.y - c.h * 1.10f, c.x - 8 * u, c.y - c.h * 2.02f, c.x + 8 * u, c.y - c.h * 2.02f,
                       c.x + c.w * 0.62f, c.y - c.h * 1.10f, c.x + c.w * 0.66f, c.y - c.h * 0.95f, c.x, c.y - c.h * 1.80f };
    float left[8] = { roof[0], roof[1], roof[2], roof[3], roof[4], roof[5], roof[12], roof[13] }, right[8] = { roof[12], roof[13], roof[6], roof[7], roof[8], roof[9], roof[10], roof[11] };
    p.polygon(left, 4, rgb(0xE9F0FF)); p.polygon(right, 4, rgb(0xB9C9EA));
    float cap[8] = { roof[4], roof[5], roof[6], roof[7], c.x + 14 * u, c.y - c.h * 1.82f, c.x - 14 * u, c.y - c.h * 1.82f };
    p.polygon(cap, 4, rgb(0xDCE6FC));
    for (int i = 0; i < 26; ++i) {
        float q = 2 * ((float)i + 0.5f) / 26 - 1, x = c.x + q * c.w * 0.655f, y = c.y - c.h * 0.97f - (1 - fabsf_(q)) * c.h * 0.85f, l = (float)(6 + noise2(i, 5) % 13) * u;
        float ice[6] = { x - 2.4f * u, y, x + 2.4f * u, y, x, y + l };
        p.polygon(ice, 3, rgba(0xDDEBFF, 200));
    }
    Rect door((int)(c.x + c.w * 0.26f), (int)(c.y - c.h * 0.72f), (int)(40 * u), (int)(c.h * 0.72f));
    p.fillRound4(door, 8 * u, 8 * u, 0, 0, rgb(0x6E2F2A));
    p.strokeRound(Rect(door.x + door.w / 4, door.y + door.h / 5, door.w / 2, door.w / 2), (float)door.w / 4, 4 * u, rgb(0x2F7A4C));
    p.fillCircle((float)door.x + (float)door.w * 0.5f, (float)door.y + (float)door.h * 0.2f + 2 * u, 3 * u, rgb(0xE04A33));
    // Снег навалило под стены.
    float bank[2 * 20];
    for (int i = 0; i < 18; ++i) {
        float q = 2 * (float)i / 17 - 1;
        bank[2 * i] = c.x + q * c.w * 0.6f;
        bank[2 * i + 1] = c.y + 12 * u - (1 - q * q * q * q) * (20 + 5 * sinf_((float)i * 1.3f)) * u;
    }
    bank[36] = c.x + c.w * 0.6f; bank[37] = c.y + 16 * u; bank[38] = c.x - c.w * 0.6f; bank[39] = c.y + 16 * u;
    p.polygon(bank, 20, rgb(0xE3EAFC));
}

void paintWindows(View& v, Painter& p, float t) {
    Cabin c = cabinOf(v);
    float u = v.u;
    for (int i = 0; i < WINDOWS - 1; ++i) {
        Rect r = windowOf(c, i, u);
        float f = 0.82f + 0.18f * smoothNoise(t * 2.6f, (float)i * 9);
        glow(p, (float)r.x + (float)r.w / 2, (float)r.y + (float)r.h / 2, 52 * u, 0xFFBE6A, f * 0.35f);
        p.fillRound(r.inset(-(int)(3 * u)), 3 * u, rgb(0x2E1C1A));
        p.gradientV(r, rgb(mix(0xE08A3A, 0xFFE2A0, f)), rgb(mix(0xC8662A, 0xFFC46A, f)));
        p.fill(Rect(r.x + r.w / 2 - 1, r.y, imax(2, (int)(3 * u)), r.h), rgb(0x3A2420));
        p.fill(Rect(r.x, r.y + r.h / 2 - 1, r.w, imax(2, (int)(3 * u))), rgb(0x3A2420));
        p.fillRound(Rect(r.x - (int)(6 * u), r.bottom(), r.w + (int)(12 * u), (int)(7 * u)), 3 * u, rgb(0xEEF4FF));
    }
}

void paintLed(Painter& p, Point at, float u, int i, float t, int mode) {
    float l = ui::winter::led(mode, i, t);
    u32 c = ui::winter::ledColor(0, mode, i, t, 0);
    glow(p, (float)at.x, (float)at.y, 13 * u, c, 0.2f + l * 0.6f);
    p.fillCircle((float)at.x, (float)at.y, 2.7f * u, rgb(mix(mix(c, 0x20242C, 0.4f), 0xFFFFFF, l * 0.45f)));
}
Rect ledBox(Point at, float u) { int r = (int)(13 * u) + 2; return Rect(at.x - r, at.y - r, 2 * r + 1, 2 * r + 1); }

Rect smokeBox(const View& v) { Cabin c = cabinOf(v); float u = v.u; return Rect((int)(c.x + c.w * 0.22f - 60 * u), (int)(c.y - c.h * 2.0f - 270 * u), (int)(260 * u), (int)(268 * u)); }
void paintSmoke(View& v, Painter& p, float t) {
    Cabin c = cabinOf(v);
    float u = v.u, x0 = c.x + c.w * 0.22f + 14 * u, y0 = c.y - c.h * 2.0f - 12 * u;
    for (int i = 0; i < 13; ++i) {
        float a = t * 0.075f + (float)i / 13; a -= (float)ifloor(a);
        float x = x0 + a * a * 120 * u + sinf_(a * 9 + (float)i * 2 + t * 0.3f) * 9 * u * a, y = y0 - a * 215 * u, r = (7 + 25 * a) * u;
        glow(p, x, y, r * 1.5f, 0xD9DDF0, (1 - a) * fclamp(a * 7, 0, 1) * 0.4f);
    }
}

void paintSnowman(View& v, Painter& p) {
    float u = v.u, x = (float)v.w * 0.815f, y = (float)v.h * 0.888f;
    auto ball = [&](float cy, float r) { p.fillCircle(x, cy, r, rgb(0xB9C9EA)); p.fillCircle(x - r * 0.12f, cy - r * 0.1f, r * 0.9f, rgb(0xE6EEFF)); p.fillCircle(x - r * 0.28f, cy - r * 0.28f, r * 0.5f, rgba(0xFFFFFF, 160)); };
    p.fillRound(Rect((int)(x - 40 * u), (int)(y - 8 * u), (int)(95 * u), (int)(16 * u)), 8 * u, rgba(0x33426B, 70));
    p.line(x - 20 * u, y - 58 * u, x - 48 * u, y - 80 * u, 3 * u, rgb(0x4A332A)); p.line(x + 20 * u, y - 58 * u, x + 46 * u, y - 72 * u, 3 * u, rgb(0x4A332A));
    ball(y - 24 * u, 30 * u); ball(y - 62 * u, 22 * u); ball(y - 93 * u, 16 * u);
    float nose[6] = { x - 2 * u, y - 95 * u, x - 2 * u, y - 89 * u, x - 22 * u, y - 90 * u };
    p.polygon(nose, 3, rgb(0xF08A3C));
    p.fillCircle(x - 7 * u, y - 98 * u, 2 * u, rgb(0x1C2130)); p.fillCircle(x + 4 * u, y - 98 * u, 2 * u, rgb(0x1C2130));
    p.fillRound(Rect((int)(x - 17 * u), (int)(y - 81 * u), (int)(34 * u), (int)(8 * u)), 4 * u, rgb(0xD93636));
    p.fillRound(Rect((int)(x + 6 * u), (int)(y - 78 * u), (int)(8 * u), (int)(24 * u)), 3 * u, rgb(0xB82B2B));
    p.fill(Rect((int)(x - 17 * u), (int)(y - 109 * u), (int)(34 * u), (int)(4 * u)), rgb(0x222838)); p.fill(Rect((int)(x - 11 * u), (int)(y - 129 * u), (int)(22 * u), (int)(21 * u)), rgb(0x222838));
    for (int i = 0; i < 3; ++i) p.fillCircle(x - 3 * u, y - (70 - (float)i * 11) * u, 2 * u, rgb(0x1C2130));
}

void buildEvening(View& v) {
    static const u32 SKY[5] = { 0x0E1838, 0x2A3468, 0x6A5C93, 0xD58F92, 0xF7C79A };
    static const float AT[5] = { 0, 0.24f, 0.42f, 0.57f, 0.68f };
    gradientSky(v, SKY, AT, 5);
    Painter p(v.out);
    float u = v.u, W = (float)v.w, H = (float)v.h, hz = horizon(v);
    Rng g; g.s = 77;
    for (int i = 0; i < 170; ++i) { float x = g.in(0, W), y = g.in(0, H * 0.4f); p.fillCircle(x, y, g.in(0.5f, 1.3f) * u, withAlpha(rgb(0xFFFFFF), (u32)(g.in(60, 210) * (1 - y / (H * 0.42f))))); }
    float mx = W * 0.22f, my = H * 0.2f, mr = 43 * u;
    glow(p, mx, my, mr * 6, 0xC9D4FF, 0.34f);
    p.fillCircle(mx, my, mr, rgb(0xF6F3E6));
    p.fillCircle(mx - mr * 0.3f, my - mr * 0.2f, mr * 0.2f, rgba(0xC9C6C4, 120)); p.fillCircle(mx + mr * 0.28f, my + mr * 0.3f, mr * 0.26f, rgba(0xC9C6C4, 105)); p.fillCircle(mx + mr * 0.2f, my - mr * 0.45f, mr * 0.12f, rgba(0xC9C6C4, 110));
    fillBelow(v, [&](float x) { return hz - 235 * u * ridge(x / (330 * u), 3, 6) - 40 * u; }, 0x7F78AE, 0xE0A3A4, 235 * u, H, hz - 200 * u);
    fillBelow(v, [&](float x) { return hz - 170 * u * ridge(x / (240 * u), 11, 5) + 5 * u; }, 0x5A5F98, 0xB58CA6, 190 * u, H, hz - 125 * u);
    for (int row = 0; row < 3; ++row) {
        static const u32 DARK[3] = { 0x4A5688, 0x2F3C68, 0x1C2A4C };
        float y = hz + (18 + 38 * (float)row) * u;
        for (float x = g.in(-20, 10) * u; x < W + 40 * u; x += g.in(17, 34) * u * (1 + (float)row * 0.5f)) fir(p, x, y + g.in(-6, 10) * u, g.in(62, 112) * u * (1 + (float)row * 0.42f), DARK[row], mix(DARK[row], 0xA8B8E8, 0.4f), 0.25f + (float)row * 0.25f, g);
        fillBelow(v, [&](float x) { return y + 2 * u + 12 * u * sinf_(x / (210 * u) + (float)row * 2); }, mix(0xB9BEE6, 0xD2DBF6, (float)row / 2), 0xAFBDE4, 130 * u, H);
    }
    fillBelow(v, [&](float x) { return H * 0.775f + 26 * u * sinf_(x / (420 * u) + 0.6f) + 7 * u * sinf_(x / (130 * u)); }, 0xE3EAFC, 0x93A6D6, 300 * u, H);
    // Наст: длинные мягкие волны света и редкие искры.
    Surface& s = v.out; int k = s.scale;
    for (int y = (int)(H * 0.75f) * k; y < s.h; ++y) for (int x = 0; x < s.w; ++x) {
        u32& d = s.row(y)[x];
        if ((d & 255) < 0xC0) continue;
        float n = smoothNoise((float)x / (150 * u * k), (float)y / (26 * u * k));
        d = 0xFF000000u | mix(d & 0xFFFFFFu, n > 0.5f ? 0xFFFFFFu : 0x8094CAu, fabsf_(n - 0.5f) * 0.5f);
        if (noise2(x / k, y / k) % 2100 == 0) d = 0xFFFFFFFFu;
    }
    paintCabin(v, p);
    Cabin c = cabinOf(v);
    // Свет из окон на снегу и тропинка к двери.
    for (int i = 0; i < WINDOWS - 1; ++i) { Rect r = windowOf(c, i, u); glow(p, (float)r.x + (float)r.w * 0.5f - 6 * u, c.y + 34 * u, 62 * u, 0xFFCF8A, 0.5f); }
    for (int i = 0; i < 22; ++i) { float f = (float)i / 22; p.fillRound(Rect((int)(c.x + c.w * 0.33f - f * f * 260 * u + (i % 2 ? 11 : -11) * u), (int)(c.y + (16 + f * 215) * u), (int)((9 + 9 * f) * u), (int)((4 + 5 * f) * u)), 3 * u, rgba(0x6B7DB4, 125)); }
    fir(p, W * 0.505f, H * 0.865f, 250 * u, 0x174A3A, 0x3C8A66, 0.95f, g);
    paintSnowman(v, p);
    float FX[5] = { 0.03f, 0.115f, 0.93f, 0.985f, 0.2f }, FH[5] = { 520, 400, 470, 600, 290 };
    for (int i = 0; i < 5; ++i) fir(p, W * FX[i], H * (0.93f + 0.02f * (float)(i % 3)), FH[i] * u, 0x12203E, 0x34507E, 0.9f, g);
}

// --- сияние ---

constexpr int CW = 256, CH = 72;
u32 g_curtain[CW * CH];

void curtain(float t) {
    for (int x = 0; x < CW; ++x) {
        float fx = (float)x / CW, acc[CH][3];
        for (int y = 0; y < CH; ++y) acc[y][0] = acc[y][1] = acc[y][2] = 0;
        for (int layer = 0; layer < 3; ++layer) {
            float L = (float)layer, sway = fx * (5.2f + L * 1.7f) + t * (0.11f - L * 0.05f) + L * 2.1f;
            float foot = 0.62f - L * 0.13f + 0.15f * sinf_(sway) + 0.06f * sinf_(sway * 2.3f + t * 0.17f);
            float rays = 0.45f + 0.55f * smoothNoise(fx * (34 + L * 11) + t * 0.42f + 3 * sinf_(sway), L * 7 + t * 0.12f);
            float body = fclamp(0.35f + 0.9f * sinf_(fx * 3.1f + L * 1.9f + t * 0.07f), 0.05f, 1) * rays * (0.95f - L * 0.2f), tall = 0.30f + 0.2f * rays;
            for (int y = 0; y < CH; ++y) {
                float up = foot - (float)y / CH;
                float a = up < 0 ? fmaxf_(0, 1 + up * 16) : fmaxf_(0, 1 - up / tall);
                a = a * a * body;
                float v = fclamp(up / tall, 0, 1);
                acc[y][0] += a * (50 + 260 * v * v); acc[y][1] += a * (300 - 215 * v); acc[y][2] += a * (165 + 120 * v);
            }
        }
        for (int y = 0; y < CH; ++y) {
            auto c = [&](int i) { return (u32)iclamp((int)acc[y][i], 0, 255); };
            g_curtain[y * CW + x] = c(0) << 16 | c(1) << 8 | c(2);
        }
    }
}

struct SkyJob { View* v; int top, bottom, left, right; bool mirror; };
void skyRows(int piece, int, void* ctx) {
    SkyJob& j = *static_cast<SkyJob*>(ctx);
    Surface &o = j.v->out, &b = j.v->base;
    int k = o.scale, n = par::pieces(), y0 = j.top + (j.bottom - j.top) * piece / n, y1 = j.top + (j.bottom - j.top) * (piece + 1) / n;
    float hz = horizon(*j.v) * (float)k;
    for (int y = y0; y < y1; ++y) {
        float f, power;
        if (j.mirror) { float d = ((float)y - hz) / ((float)o.h - hz); f = 1 - d * 0.95f; power = 0.55f * (1 - d * 0.6f); }
        else { f = (float)y / hz; power = 1; }
        float cy = fclamp(f, 0, 0.999f) * (CH - 1);
        int iy = (int)cy; u32 fy = (u32)((cy - (float)iy) * 256);
        const u32 *r0 = j.v->curtain + iy * CW, *r1 = j.v->curtain + imin(iy + 1, CH - 1) * CW;
        const u32* src = b.row(y); u32* dst = o.row(y);
        u32 step = (u32)(((u64)(CW - 1) << 16) / (u32)o.w), pos = 0, pw = (u32)(power * 256);
        if (j.mirror) pos = (u32)(fclamp(1.5f + 1.5f * sinf_((float)y * 0.21f / (float)k), 0, 3) * 65536);
        pos += step * (u32)j.left;
        for (int x = j.left; x < j.right; ++x, pos += step) {
            u32 ix = pos >> 16; if (ix > CW - 2) ix = CW - 2;
            u32 fx = (pos >> 8) & 255, s = src[x];
            if (!(s >> 24)) { dst[x] = s | 0xFF000000u; continue; }          // горы и деревья: метка в альфе
            auto bl = [&](u32 m, int sh) {
                u32 a = (r0[ix] >> sh & 255) * (256 - fx) + (r0[ix + 1] >> sh & 255) * fx, c = (r1[ix] >> sh & 255) * (256 - fx) + (r1[ix + 1] >> sh & 255) * fx;
                u32 v = ((a >> 8) * (256 - fy) + (c >> 8) * fy) >> 8;
                v = (s >> sh & 255) + (v * pw >> 8);
                return (v > 255 ? 255 : v) & m;
            };
            dst[x] = 0xFF000000u | bl(255, 16) << 16 | bl(255, 8) << 8 | bl(255, 0);
        }
    }
}

void buildAurora(View& v) {
    static const u32 SKY[4] = { 0x050B1E, 0x0A1A38, 0x12304E, 0x1D4A60 };
    static const float AT[4] = { 0, 0.3f, 0.5f, 0.62f };
    gradientSky(v, SKY, AT, 4);
    Painter p(v.out);
    float u = v.u, W = (float)v.w, H = (float)v.h, hz = horizon(v);
    Rng g; g.s = 4242;
    for (int i = 0; i < 520; ++i) p.fillCircle(g.in(0, W), g.in(0, hz * 0.95f), g.in(0.4f, 1.25f) * u, withAlpha(rgb(i % 9 ? 0xFFFFFF : 0xBFD8FF), (u32)g.in(50, 230)));
    // Озеро: отражение неба, рябь считается вместе с сиянием.
    Surface& s = v.out; int k = s.scale;
    for (int y = (int)(hz * (float)k); y < s.h; ++y) {
        float d = ((float)y / (float)k - hz) / (H - hz);
        const u32* from = s.row(imax(0, (int)((hz - (float)((float)y / (float)k - hz) * 1.3f) * (float)k)));
        for (int x = 0; x < s.w; ++x) s.row(y)[x] = 0xFF000000u | mix(mix(from[x] & 0xFFFFFFu, 0x0C2136u, 0.45f), 0x040A18u, d * 0.6f);
    }
    // Всё, что дальше, стоит поверх неба: сияние за ним. Для skyRows это нулевая альфа.
    Surface sky;
    if (!sky.alloc(s.w, s.h)) return;
    for (int y = 0; y < s.h; ++y) for (int x = 0; x < s.w; ++x) sky.row(y)[x] = s.row(y)[x];
    auto range = [&](float x) { return hz - 215 * u * ridge(x / (300 * u), 21, 6) + 28 * u; };
    fillBelow(v, range, 0x27405E, 0x14283F, 170 * u, hz, hz - 150 * u);
    for (int x = 0; x < s.w; ++x) {
        float lx = (float)x / (float)k, top = range(lx), snow = 26 * u + 34 * u * smoothNoise(lx / (22 * u), 4);
        for (int y = imax(0, (int)(top * (float)k)); y < imin(s.h, (int)((top + snow) * (float)k)); ++y)
            s.row(y)[x] = 0xFF000000u | mix(s.row(y)[x] & 0xFFFFFFu, 0x9FC3D6u, 0.62f * (1 - ((float)y / (float)k - top) / snow));
        // Горы в воде: тёмная мягкая полоса.
        for (int y = (int)(hz * (float)k); y < imin(s.h, (int)((hz + (hz - top) * 0.75f) * (float)k)); ++y) { float f = ((float)y / (float)k - hz) / ((hz - top) * 0.75f); s.row(y)[x] = 0xFF000000u | mix(s.row(y)[x] & 0xFFFFFFu, 0x0B1A2Cu, 0.75f * (1 - f * f)); }
    }
    for (float x = 0; x < W; x += g.in(9, 20) * u) fir(p, x, hz + 4 * u, g.in(20, 48) * u, 0x0B1828, 0x20405A, 0, g);
    auto shore = [&](float x) { float q = fabsf_(x / W - 0.5f) * 2; return H * (1.0f - 0.20f * q * q * q) + 10 * u * sinf_(x / (90 * u)); };
    fillBelow(v, shore, 0x7FA6BC, 0x24435C, 170 * u, H);
    float FX[9] = { 0.02f, 0.075f, 0.13f, 0.19f, 0.80f, 0.86f, 0.915f, 0.965f, 1.0f }, FH[9] = { 640, 470, 360, 250, 230, 350, 520, 430, 660 };
    for (int i = 0; i < 9; ++i) fir(p, W * FX[i], shore(W * FX[i]) + 26 * u, FH[i] * u, 0x071220, 0x1D3E54, 0.55f, g);
    for (int y = 0; y < s.h; ++y) for (int x = 0; x < s.w; ++x) if (s.row(y)[x] != sky.row(y)[x] && (float)y < hz * (float)k) s.row(y)[x] &= 0xFFFFFFu;
    for (int y = (int)(hz * (float)k); y < s.h; ++y) for (int x = 0; x < s.w; ++x) {
        u32 d = s.row(y)[x];
        if ((float)y > (shore((float)x / (float)k) - 1) * (float)k || (d & 0xFFFFFF) == 0x071220) s.row(y)[x] = d & 0xFFFFFFu;
    }
    sky.release();
}

void restore(View& v, Rect r) {
    int k = v.out.scale;
    r = r.intersect(Rect(0, 0, v.w, v.h));
    for (int y = r.y * k; y < r.bottom() * k; ++y) for (int x = r.x * k; x < r.right() * k; ++x) v.out.row(y)[x] = v.base.row(y)[x] | 0xFF000000u;
}
void changed(const View& v, Rect r) {
    Rect d = r.intersect(Rect(0, 0, v.w, v.h)).offset(v.logical.x, v.logical.y);
    if (d.empty()) return;
    desktopDamage(d);
    wm::damage(d);
}

// Сияние обновляется плитками. Раньше двенадцать раз в секунду пересчитывался и уходил на
// монитор весь экран: на двух 4K это съедало больше двух ядер, и тормозило всё остальное.
// Теперь у монитора своя копия занавеса, и за раз в неё переносятся только плитки, которые
// разошлись с настоящим сильнее всех. Небо рисуется по копии, поэтому швов нет.
constexpr int TILE_X = 16, TILE_Y = 9, TILES = TILE_X * TILE_Y, TILE_W = CW / TILE_X, TILE_H = CH / TILE_Y;
constexpr int TILES_PER_TICK = 14, TILE_DIFF = 5;

void drawSky(View& v, Rect px, bool mirror) {
    px = px.intersect(Rect(0, 0, v.out.w, v.out.h));
    if (px.empty()) return;
    SkyJob j{ &v, px.y, px.bottom(), px.x, px.right(), mirror };
    par::run(skyRows, &j, par::pieces());
}

void redrawAurora(View& v) {
    if (!v.curtain) return;
    memcpy(v.curtain, g_curtain, sizeof(g_curtain));
    int hz = (int)(horizon(v) * (float)v.out.scale);
    drawSky(v, Rect(0, 0, v.out.w, hz), false);
    drawSky(v, Rect(0, hz, v.out.w, v.out.h - hz), true);
}

int tileDiff(const View& v, int tx, int ty) {
    int worst = 0;
    for (int y = ty * TILE_H; y < (ty + 1) * TILE_H; ++y) for (int x = tx * TILE_W; x < (tx + 1) * TILE_W; ++x) {
        u32 a = v.curtain[y * CW + x], b = g_curtain[y * CW + x];
        if (a == b) continue;
        for (int sh = 0; sh < 24; sh += 8) worst = imax(worst, iabs((int)(a >> sh & 255) - (int)(b >> sh & 255)));
    }
    return worst;
}

// Где плитка видна: кусок неба и его отражение, в точках монитора (px) с запасом на соседние узлы.
Rect tileSky(const View& v, int tx, int ty) {
    float hz = horizon(v) * (float)v.out.scale, sx = (float)v.out.w / (CW - 1), sy = hz / (CH - 1);
    int x0 = ifloor((float)(tx * TILE_W - 1) * sx), x1 = iceil((float)((tx + 1) * TILE_W) * sx) + 1;
    int y0 = ifloor((float)(ty * TILE_H - 1) * sy), y1 = ty == TILE_Y - 1 ? (int)hz : iceil((float)((ty + 1) * TILE_H) * sy) + 1;
    return Rect(x0, y0, x1 - x0, y1 - y0).intersect(Rect(0, 0, v.out.w, (int)hz));
}
Rect tileWater(const View& v, int tx, int ty) {
    float hz = horizon(v) * (float)v.out.scale, sx = (float)v.out.w / (CW - 1), deep = ((float)v.out.h - hz) / 0.95f;
    // Рябь сдвигает отражение на три узла занавеса влево.
    int x0 = ifloor((float)(tx * TILE_W - 5) * sx), x1 = iceil((float)((tx + 1) * TILE_W) * sx) + 1;
    float f0 = (float)(ty * TILE_H - 1) / (CH - 1), f1 = (float)((ty + 1) * TILE_H) / (CH - 1);
    int y0 = ty == TILE_Y - 1 ? (int)hz : ifloor(hz + (1 - f1) * deep) - 1, y1 = ty == 0 ? v.out.h : iceil(hz + (1 - f0) * deep) + 1;
    return Rect(x0, y0, x1 - x0, y1 - y0).intersect(Rect(0, (int)hz, v.out.w, v.out.h - (int)hz));
}

Rect tileOnScreen(const View& v, Rect px) {
    int k = v.out.scale, x = px.x / k, y = px.y / k;
    return Rect(x, y, (px.right() + k - 1) / k - x, (px.bottom() + k - 1) / k - y);
}
bool underWindow(const View& v, Rect r) {
    r = r.offset(v.logical.x, v.logical.y);
    for (int i = 0; i < wm::count(); ++i) {
        const Window* w = wm::at(i);
        if (!w->dead && w->visible && !w->minimized && !(w->flags & (WF_DESKTOP | WF_SHELL)) && wm::onWorkspace(w) && w->frame.intersect(r) == r) return true;
    }
    return false;
}

void stepAurora(View& v) {
    if (!v.curtain) return;
    int diff[TILES];
    for (int i = 0; i < TILES; ++i) diff[i] = tileDiff(v, i % TILE_X, i / TILE_X);
    for (int n = 0; n < TILES_PER_TICK;) {
        int best = 0;
        for (int i = 1; i < TILES; ++i) if (diff[i] > diff[best]) best = i;
        if (diff[best] < TILE_DIFF) break;
        diff[best] = 0;
        int tx = best % TILE_X, ty = best / TILE_X;
        Rect sky = tileSky(v, tx, ty), water = tileWater(v, tx, ty);
        bool noSky = underWindow(v, tileOnScreen(v, sky)), noWater = underWindow(v, tileOnScreen(v, water));
        if (noSky && noWater) continue;          // за окном: догонит, когда окно уйдёт
        for (int y = ty * TILE_H; y < (ty + 1) * TILE_H; ++y) memcpy(v.curtain + y * CW + tx * TILE_W, g_curtain + y * CW + tx * TILE_W, TILE_W * sizeof(u32));
        drawSky(v, sky, false);
        drawSky(v, water, true);
        if (!noSky) changed(v, tileOnScreen(v, sky));
        if (!noWater) changed(v, tileOnScreen(v, water));
        ++n;
    }
}

// Кадр оживших частей. all - нарисовать всё (первый раз), иначе по очереди, чтобы кадр был лёгким.
void animate(View& v, float t, bool all) {
    if (g_scene == SCENE_AURORA) { if (all) { curtain(t); redrawAurora(v); } else stepAurora(v); return; }
    float u = v.u;
    Painter p(v.out);
    auto part = [&](Rect r, auto draw) { restore(v, r); p.clipRect(Rect(0, 0, v.w, v.h)); draw(); if (!all) changed(v, r); };
    Cabin c = cabinOf(v);
    if (all || g_frame % 2 == 0) part(smokeBox(v), [&]() { paintSmoke(v, p, t); });
    if (all || g_frame % 3 == 1) {
        Rect a = windowOf(c, 0, u), b = windowOf(c, 1, u);
        part(a.unite(b).inset(-(int)(54 * u)), [&]() { paintWindows(v, p, t); });
    }
    if (all || g_frame % 2 == 1) {
        for (int i = 0; i < HOUSE_LEDS; ++i) restore(v, ledBox(houseLed(c, i), u));
        for (int i = 0; i < TREE_LEDS; ++i) restore(v, ledBox(treeLed(v, i), u));
        for (int i = 0; i < HOUSE_LEDS; ++i) paintLed(p, houseLed(c, i), u, i, t, ui::winter::LED_WAVE);
        for (int i = 0; i < TREE_LEDS; ++i) paintLed(p, treeLed(v, i), u, i, t, ui::winter::LED_TWINKLE);
        if (!all) for (int i = 0; i < HOUSE_LEDS; ++i) changed(v, ledBox(houseLed(c, i), u));
        if (!all) for (int i = 0; i < TREE_LEDS; ++i) changed(v, ledBox(treeLed(v, i), u));
    }
}

void dropViews() {
    for (int i = 0; i < g_views; ++i) {
        g_view[i].base.release();
        if (g_view[i].curtain) { freeBytes(g_view[i].curtain); g_view[i].curtain = nullptr; }
    }
    g_views = 0;
}

bool addView(Surface& s, Rect px, int k, Rect logical) {
    View& v = g_view[g_views];
    v.out = Surface();
    v.out.px = s.row(px.y) + px.x; v.out.w = px.w; v.out.h = px.h; v.out.stride = s.stride; v.out.scale = k;
    v.logical = logical; v.w = logical.w; v.h = logical.h; v.u = (float)logical.h / 1080.0f;
    if (!v.base.alloc(px.w, px.h)) return false;
    v.base.scale = k;
    v.curtain = g_scene == SCENE_AURORA ? static_cast<u32*>(allocBytes(sizeof(g_curtain))) : nullptr;
    if (g_scene == SCENE_AURORA) buildAurora(v); else buildEvening(v);
    for (int y = 0; y < px.h; ++y) { const u32* a = v.out.row(y); u32* b = v.base.row(y); for (int x = 0; x < px.w; ++x) b[x] = a[x]; }
    ++g_views;
    animate(v, 0, true);
    return true;
}

bool hiddenByWindow(Rect scr) {
    for (int i = 0; i < wm::count(); ++i) {
        const Window* w = wm::at(i);
        if (!w->dead && w->visible && !w->minimized && !(w->flags & (WF_DESKTOP | WF_SHELL)) && wm::onWorkspace(w) && w->frame.intersect(scr) == scr) return true;
    }
    return false;
}
}

bool wallSceneOn() { return iclamp(cfgInt("wall.scene", 0), 0, SCENE_COUNT - 1) != SCENE_NONE; }

void paintWallScene(Surface& s, int scene) {
    dropViews();
    g_scene = scene;
    if (fb::outputCount() <= 1) { addView(s, Rect(0, 0, s.w, s.h), s.scale, Rect(0, 0, s.w / s.scale, s.h / s.scale)); }
    else for (int i = 0; i < fb::outputCount(); ++i) {
        const auto& c = fb::output(i)->config;
        if (!c.enabled) continue;
        auto a = fb::outputPixels(i);
        addView(s, Rect(a.x, a.y, c.width * a.k, c.height * a.k), a.k, Rect(c.x, c.y, c.width, c.height));
    }
    g_t0 = wm::nowMs();
}

void applyWallScene() {
    int want = iclamp(cfgInt("wall.scene", 0), 0, SCENE_COUNT - 1);
    if (want == g_scene) return;
    if (want == SCENE_NONE) { dropViews(); g_scene = SCENE_NONE; }
    wallpaperRedraw();
    desktopDamage(Rect(0, 0, wm::screenW(), wm::screenH()));
}

void wallSceneTick() {
    if (!g_views || wm::lowPower()) return;
    u64 now = wm::nowMs();
    if (now - g_last < (g_scene == SCENE_AURORA ? 80u : 50u)) return;
    g_last = now;
    if (sessionActive()) return;
    ++g_frame;
    float t = (float)(now - g_t0) / 1000.0f;
    if (g_scene == SCENE_AURORA) curtain(t);
    for (int i = 0; i < g_views; ++i) if (!hiddenByWindow(g_view[i].logical)) animate(g_view[i], t, false);
}
}
