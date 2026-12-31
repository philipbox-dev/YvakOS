// ЫвакОС - сцены заставок (см. bootscene.hpp).
//
// Тут только подготовка: фон, спрайты, порядок штрихов. Двигает всё это движок из cpu/.
// Размеры считаются от высоты экрана (U - одна тысячная), поэтому на 4K и на 768 строках
// композиция одна и та же.
#include "bootscene.hpp"
#include "bootlogo.hpp"
#include "gfx.hpp"
#include "glow.hpp"
#include "image.hpp"
#include "../cpu/bootanim.hpp"
#include "../lib/string.h"

extern "C" const yvak::u8 yvak_boot_sign_start[], yvak_boot_sign_end[];
extern "C" const yvak::u8 yvak_boot_gear_start[], yvak_boot_gear_end[];
extern "C" const yvak::u8 yvak_boot_text_start[], yvak_boot_text_end[];
extern "C" const yvak::u8 yvak_boot_os_start[], yvak_boot_os_end[];

namespace yvak::ui::bootscene {
namespace logo = splash::logo;
namespace {
using namespace bootanim;
constexpr float PI = 3.14159265f;
constexpr int MAX_SPRITES = 12;

Surface g_paper, g_clean;                 // фон и чистый кусок фона под подписью
Surface g_spr[MAX_SPRITES];
int g_nspr = 0;
Ink* g_ink = nullptr;
u32 g_inkAt[STEPS + 1];
int g_headX[STEPS + 1], g_headY[STEPS + 1];
u16 g_headTurn[STEPS + 1];
u8* g_eyeMap = nullptr;
Scene g_scene;
profile::Id g_id = profile::FULL;
Rect g_text;                              // куда пишется подпись
float U = 1;

int px(float v) { return iround(v * U); }

u32 g_seed = 1;
u32 rnd() { g_seed = g_seed * 1664525u + 1013904223u; return g_seed >> 8; }
float rnd01() { return (float)(rnd() & 0xFFFF) / 65536.0f; }

Surface* newSprite(int w, int h) {
    if (g_nspr >= MAX_SPRITES || !g_spr[g_nspr].alloc(w, h)) return nullptr;
    g_spr[g_nspr].clear(0);
    return &g_spr[g_nspr++];
}
Sprite spriteOf(const Surface* s) { return s ? Sprite{ s->px, s->w, s->h, s->stride } : Sprite{}; }

// Букв крупнее 96 точек в шрифте нет, на 4K слово рисуется в 96 и плавно увеличивается.
void bigWord(Painter& p, Rect r, const char* text, int size, int weight, Color c) {
    constexpr int TOP = 96;
    const Face* f = font(size < TOP ? size : TOP, weight);
    Surface small, big;
    int w = textWidth(f, text) + 8, h = lineHeight(f);
    if (size <= TOP || !small.alloc(w, h) || !big.alloc(w * size / TOP, h * size / TOP)) {
        small.release();
        p.textIn(r, text, f, c, AL_CENTER | AL_VCENTER);
        return;
    }
    small.clear(0);
    {
        Painter q(small);
        q.textIn(small.rect(), text, f, c, AL_CENTER | AL_VCENTER);
    }
    scaleInto(small, big, false);
    p.blit(big, r.x + (r.w - big.w) / 2, r.y + (r.h - big.h) / 2);
    small.release();
    big.release();
}

u32 shade(u32 rgbHex, float k) {
    auto c = [&](int sh) { return (u32)iclamp((int)((float)((rgbHex >> sh) & 255) * k), 0, 255); };
    return 0xFF000000u | (c(16) << 16) | (c(8) << 8) | c(0);
}
u32 coverage(u32 opaque, float a) { return premul(withAlpha(opaque, (u32)iclamp((int)(a * 255 + 0.5f), 0, 255))); }

// ---------- шестерни ----------

struct GearLook {
    int teeth = 24;
    float hub = 0.14f;          // отверстие вала, доля радиуса
    int holes = 6;              // облегчающие отверстия
    float holeAt = 0.55f, holeR = 0.15f;
    float ring = 0;             // светлая канавка, доля радиуса, 0 - нет
    u32 color = 0x203C54;
    bool outline = false;       // только контур, как мелом
    float line = 2.0f;
};

float toothDepth(float r, int teeth) { return r * 5.2f / (float)teeth; }

// Расстояние до края шестерни: плюс внутри металла.
float gearInside(const GearLook& g, float R, float depth, float x, float y) {
    float r = sqrtf_(x * x + y * y), a = atan2f_(y, x);
    float t = a * (float)g.teeth / (2 * PI);
    t -= (float)ifloor(t);                            // 0..1 внутри шага
    float tri = fabsf_(t - 0.5f) * 2;                 // 1 посередине зуба, 0 во впадине
    float k = fclamp((tri - 0.36f) / 0.28f, 0, 1);    // скошенный бок
    float d = R - depth + depth * k - r;
    d = fminf_(d, r - R * g.hub);
    for (int i = 0; i < g.holes; ++i) {
        float b = 2 * PI * (float)i / (float)g.holes;
        float hx = x - cosf_(b) * R * g.holeAt, hy = y - sinf_(b) * R * g.holeAt;
        d = fminf_(d, sqrtf_(hx * hx + hy * hy) - R * g.holeR);
    }
    return d;
}

Surface* gearSprite(float R, const GearLook& g) {
    int side = iceil(R) * 2 + 6;
    Surface* s = newSprite(side, side);
    if (!s) return nullptr;
    float c = (float)side / 2, depth = toothDepth(R, g.teeth);
    for (int y = 0; y < side; ++y)
        for (int x = 0; x < side; ++x) {
            float fx = (float)x - c, fy = (float)y - c;
            float d = gearInside(g, R, depth, fx, fy);
            if (g.outline) {
                float a = fclamp(g.line - fabsf_(d - g.line), 0, 1);
                if (a <= 0) continue;
                a *= 0.62f + 0.38f * rnd01();         // крошка мела
                s->row(y)[x] = coverage(0xFF000000u | g.color, a);
                continue;
            }
            if (d <= -0.5f) continue;
            float r = sqrtf_(fx * fx + fy * fy) / R, k = 1;
            if (g.ring > 0) { float q = fabsf_(r - g.ring) * R; if (q < 1.6f * U) k = 1.35f; }
            if (d < 2.2f * U) k *= 1.22f;             // фаска по кромке
            s->row(y)[x] = coverage(shade(g.color, k), fclamp(d + 0.5f, 0, 1));
        }
    return s;
}

int addRotor(const Surface* s, float cx, float cy, float radius, int speed, u32 phase = 0) {
    if (!s || g_scene.nrot >= MAX_ROTORS) return -1;
    Rotor& r = g_scene.rot[g_scene.nrot];
    r = Rotor{};
    r.s = spriteOf(s);
    r.cx = iround(cx); r.cy = iround(cy); r.radius = iceil(radius) + 1;
    r.axisX = s->w << 15; r.axisY = s->h << 15;
    r.speed = speed; r.phase = phase;
    return g_scene.nrot++;
}

// Вторая шестерня в зацеплении с первой: зуб попадает во впадину. angle - направление
// от первой ко второй (по часовой, экранные оси).
void meshGear(int first, int teeth1, const Surface* s, float r1, float r2, int teeth2, float angle) {
    if (first < 0) return;
    const Rotor a = g_scene.rot[first];
    float dist = r1 + r2 - toothDepth(r1 < r2 ? r1 : r2, r1 < r2 ? teeth1 : teeth2) * 0.92f;
    // Угол поворота против часовой, поэтому на экране он вычитается.
    float th1 = -(float)a.phase * 2 * PI / (float)TURN;
    float th2 = angle + PI - (PI - (angle - th1) * (float)teeth1) / (float)teeth2;
    float turns = -th2 / (2 * PI);
    turns -= (float)ifloor(turns);
    addRotor(s, (float)a.cx + cosf_(angle) * dist, (float)a.cy + sinf_(angle) * dist, r2,
             -a.speed * teeth1 / teeth2, (u32)(turns * (float)TURN));
}

// ---------- штрихи, которые появляются по ходу загрузки ----------

class InkPen {
public:
    bool begin(Rect r) {
        area_ = r;
        r.x = 0;
        n_ = (u64)area_.w * (u64)area_.h;
        cov_ = static_cast<u8*>(allocBytes(n_));
        when_ = static_cast<u16*>(allocBytes(n_ * 2));
        col_ = static_cast<u32*>(allocBytes(n_ * 4));
        if (!cov_ || !when_ || !col_) { drop(); return false; }
        memset(cov_, 0, n_);
        return true;
    }
    // Отрезок кистью радиуса r. t0, t1 - доли загрузки от 0 до STEPS, grain - зернистость.
    void line(float x0, float y0, float x1, float y1, float r, u32 color, float t0, float t1, float grain = 0, float r1 = -1) {
        float dx = x1 - x0, dy = y1 - y0, len = sqrtf_(dx * dx + dy * dy);
        float gap = fmaxf_(r * 0.3f, 0.6f);
        int n = imax(1, iceil(len / gap));
        for (int i = 0; i <= n; ++i) {
            float k = (float)i / (float)n;
            dab(x0 + dx * k, y0 + dy * k, r1 < 0 ? r : r + (r1 - r) * k, color, t0 + (t1 - t0) * k, grain);
        }
    }
    void dab(float x, float y, float r, u32 color, float t, float grain = 0) {
        int a = iclamp((int)t, 0, STEPS);
        if (tail_ < a) tail_ = a;
        int x0 = imax(area_.x, ifloor(x - r - 1)), x1 = imin(area_.right() - 1, iceil(x + r + 1));
        int y0 = imax(area_.y, ifloor(y - r - 1)), y1 = imin(area_.bottom() - 1, iceil(y + r + 1));
        for (int yy = y0; yy <= y1; ++yy)
            for (int xx = x0; xx <= x1; ++xx) {
                float ex = (float)xx - x, ey = (float)yy - y;
                float c = fclamp(r + 0.5f - sqrtf_(ex * ex + ey * ey), 0, 1);
                if (c <= 0) continue;
                put(xx, yy, color, c, a, grain);
            }
    }
    void put(int x, int y, u32 color, float c, int t, float grain = 0) {
        if (!area_.contains(x, y)) return;
        if (cover_) {
            int cx = x - coverX_, cy = y - coverY_;
            if (cx >= 0 && cy >= 0 && cx < cover_->w && cy < cover_->h) c *= 1 - (float)(cover_->row(cy)[cx] >> 24) / 255.0f;
        }
        u64 i = (u64)(y - area_.y) * (u64)area_.w + (u64)(x - area_.x);
        if (grain > 0) {
            // Зерно привязано к точке экрана: соседние мазки кистью его не закрашивают.
            u32 h = (u32)(x * 374761393 + y * 668265263); h = (h ^ (h >> 13)) * 1274126177u;
            c *= 1 - grain * (float)((h >> 16) & 255) / 255.0f;
        }
        u8 v = (u8)(c * 255);
        if (v <= cov_[i]) return;
        if (!cov_[i]) when_[i] = (u16)t;
        cov_[i] = v;
        col_[i] = color;
    }
    // Картинка, под которую уходят следующие штрихи.
    void behind(const Surface* cover, int x, int y) { cover_ = cover; coverX_ = x; coverY_ = y; }
    // Готовую картинку (печать, надпись) вписать целиком в долю t.
    void stamp(const Surface& s, int x, int y, int t) {
        for (int yy = 0; yy < s.h; ++yy)
            for (int xx = 0; xx < s.w; ++xx) {
                u32 c = s.row(yy)[xx], a = c >> 24;
                if (!a) continue;
                u32 full = 0xFF000000u | (imin(255, (int)(((c >> 16) & 255) * 255 / a)) << 16)
                         | (imin(255, (int)(((c >> 8) & 255) * 255 / a)) << 8) | imin(255, (int)((c & 255) * 255 / a));
                put(x + xx, y + yy, full, (float)a / 255.0f, t);
            }
    }
    // Разложить точки по порядку появления.
    bool finish(Scene& sc) {
        for (u32& v : g_inkAt) v = 0;
        for (u64 i = 0; i < n_; ++i) if (cov_[i]) ++g_inkAt[when_[i]];
        u32 total = 0;
        for (u32& v : g_inkAt) { total += v; v = total; }        // граница после доли
        if (g_ink) freeBytes(g_ink);
        g_ink = total ? static_cast<Ink*>(allocBytes((u64)total * sizeof(Ink))) : nullptr;
        if (g_ink) {
            for (u64 i = n_; i-- > 0;) {
                if (!cov_[i]) continue;
                u32 at = 0;
                u16 w = when_[i];
                at = --g_inkAt[w];
                u32 y = (u32)(i / (u64)area_.w) + (u32)area_.y, x = (u32)(i % (u64)area_.w) + (u32)area_.x;
                g_ink[at] = { y * (u32)g_paper.stride + x, premul(withAlpha(col_[i], cov_[i])) };
            }
            // Счётчики ушли на начало своей доли, а нужна граница после неё.
            for (int k = 0; k < STEPS; ++k) g_inkAt[k] = g_inkAt[k + 1];
            g_inkAt[STEPS] = total;
            sc.ink = g_ink; sc.inkAt = g_inkAt;
        }
        drop();
        return g_ink != nullptr;
    }
private:
    void drop() {
        if (cov_) freeBytes(cov_);
        if (when_) freeBytes(when_);
        if (col_) freeBytes(col_);
        cov_ = nullptr; when_ = nullptr; col_ = nullptr;
    }
    const Surface* cover_ = nullptr;
    int coverX_ = 0, coverY_ = 0;
    Rect area_;
    u64 n_ = 0;
    int tail_ = 0;
    u8* cov_ = nullptr; u16* when_ = nullptr; u32* col_ = nullptr;
};

void useHead(const Surface* s, int hotX, int hotY, bool turns) {
    g_scene.head = spriteOf(s);
    g_scene.headX = g_headX; g_scene.headY = g_headY;
    g_scene.headTurn = turns ? g_headTurn : nullptr;
    g_scene.headHotX = hotX; g_scene.headHotY = hotY;
}

// ---------- общие куски ----------

bool decodeTo(const u8* a, const u8* b, int w, int h, Surface& out) {
    Surface src;
    if (!decodeImage(a, (u64)(b - a), src)) return false;
    bool ok = out.alloc(w, h);
    if (ok) scaleInto(src, out, false);
    src.release();
    return ok;
}

void gradient(u32 top, u32 bottom, int grain) {
    Surface& s = g_paper;
    for (int y = 0; y < s.h; ++y) {
        u32 c = mix(rgb(top), rgb(bottom), (u32)(255 * y / imax(1, s.h - 1)));
        u32* row = s.row(y);
        for (int x = 0; x < s.w; ++x) {
            int n = grain ? (int)(rnd() % (u32)(grain * 2 + 1)) - grain : 0;
            auto k = [&](int sh) { return (u32)iclamp((int)((c >> sh) & 255) + n, 0, 255); };
            row[x] = 0xFF000000u | (k(16) << 16) | (k(8) << 8) | k(0);
        }
    }
}

void vignette(int depth) {
    Surface& s = g_paper;
    i64 hw = s.w / 2 + 1, hh = s.h / 2 + 1;
    for (int y = 0; y < s.h; ++y) {
        i64 ky = (i64)(y - hh) * (y - hh) * 256 / (hh * hh);
        u32* row = s.row(y);
        for (int x = 0; x < s.w; ++x) {
            i64 d = (i64)(x - hw) * (x - hw) * 256 / (hw * hw) + ky - 90;
            if (d <= 0) continue;
            u32 k = 256 - (u32)(d * depth / 422);
            u32 c = row[x];
            row[x] = 0xFF000000u | ((((c & 0xFF00FF) * k) >> 8) & 0xFF00FF) | ((((c & 0xFF00) * k) >> 8) & 0xFF00);
        }
    }
}

// Надпись в разрядку: у заставок крупный мелкокегельный титул держится именно на ней.
int spaced(Painter& p, float cx, int y, int h, const char* s, const Face* f, Color c, float gap) {
    int len = (int)strlen(s), w = 0, n = 0;
    u32 cp;
    for (int i = 0; i < len;) { i += utf8Decode(s + i, len - i, cp); ++n; }
    float g = gap * U;
    w = textWidth(f, s) + (int)(g * (float)(n - 1));
    float x = cx - (float)w / 2;
    for (int i = 0; i < len;) {
        int k = utf8Decode(s + i, len - i, cp);
        int cw = textWidth(f, s + i, k);
        p.textIn(Rect(iround(x), y, cw + 8, h), s + i, f, c, AL_LEFT | AL_VCENTER, k);
        x += (float)cw + g;
        i += k;
    }
    return w;
}

void upper(const char* s, char* out, int cap) {
    int o = 0, len = (int)strlen(s);
    for (int i = 0; i < len && o < cap - 5;) {
        u32 cp;
        i += utf8Decode(s + i, len - i, cp);
        if ((cp >= 'a' && cp <= 'z') || (cp >= 0x430 && cp <= 0x44F)) cp -= 32;
        else if (cp == 0x451) cp = 0x401;
        o += utf8Encode(cp, out + o);
    }
    out[o] = 0;
}

void number(int v, char* out) { int i = 0; if (v >= 100) out[i++] = '1'; if (v >= 10) out[i++] = (char)('0' + v / 10 % 10); out[i++] = (char)('0' + v % 10); out[i] = 0; }

float smooth(float t) { t = fclamp(t, 0, 1); return t * t * (3 - 2 * t); }

// ---------- полная: знак на чертёжном листе ----------

// Знак Ывак Inc.: буква "Ы" и её шестерня. Вокруг по ходу загрузки проступает чертёж.
// Координаты чертежа - в единицах логотипа (bootlogo.hpp), как и сам знак.
struct SignFrame {
    float x = 0, y = 0, k = 1;
    float X(float v) const { return x + v * k; }
    float Y(float v) const { return y + v * k; }
};
constexpr float LETTER_L = 307, LETTER_R = 706, LETTER_T = 25, LETTER_B = 450;

class Draft {
public:
    Draft(InkPen& pen, const SignFrame& f) : pen_(pen), f_(f) {}
    // Доли загрузки, за которые штрих ложится на лист: от a до b.
    void line(float x0, float y0, float x1, float y1, float a, float b, u32 color = PENCIL, float w = 0.9f) {
        pen_.line(f_.X(x0), f_.Y(y0), f_.X(x1), f_.Y(y1), w * U, color, a * STEPS, b * STEPS, GRAIN);
    }
    void dashes(float x0, float y0, float x1, float y1, float a, float b) {
        float len = sqrtf_((x1 - x0) * (x1 - x0) + (y1 - y0) * (y1 - y0));
        int n = imax(1, (int)(len / 22));
        for (int i = 0; i < n; ++i) {
            float p = (float)i / (float)n, q = p + 0.6f / (float)n, t = a + (b - a) * p;
            line(x0 + (x1 - x0) * p, y0 + (y1 - y0) * p, x0 + (x1 - x0) * q, y0 + (y1 - y0) * q, t, t, RED_PENCIL);
        }
    }
    void arc(float cx, float cy, float r, float from, float to, float a, float b, bool dashed) {
        constexpr int N = 144;
        for (int i = 0; i < N; ++i) {
            if (dashed && i % 4 == 3) continue;
            float p = (float)i / N, q = (float)(i + 1) / N;
            float u = from + (to - from) * p, v = from + (to - from) * q;
            line(cx + cosf_(u) * r, cy + sinf_(u) * r, cx + cosf_(v) * r, cy + sinf_(v) * r, a + (b - a) * p, a + (b - a) * q,
                 dashed ? RED_PENCIL : PENCIL);
        }
    }
    void arrow(float x, float y, float dx, float dy, float at) {
        for (int side = -1; side <= 1; side += 2)
            line(x, y, x - dx * 18 + dy * 6 * (float)side, y - dy * 18 + dx * 6 * (float)side, at, at + 0.02f);
    }
private:
    static constexpr u32 PENCIL = rgb(0x8FA3B5), RED_PENCIL = rgb(0xCB8A80);
    static constexpr float GRAIN = 0.45f;
    InkPen& pen_;
    const SignFrame& f_;
};

void draftSign(InkPen& pen, const SignFrame& f) {
    constexpr float GX = (float)logo::GEAR_CX / 256, GY = (float)logo::GEAR_CY / 256, GR = logo::GEAR_RADIUS;
    Draft d(pen, f);
    // Линии построения буквы: по ним она и стоит.
    d.line(-150, LETTER_B, 1150, LETTER_B, 0.02f, 0.20f);
    d.line(-150, LETTER_T, 1150, LETTER_T, 0.12f, 0.30f);
    d.line(LETTER_L, 492, LETTER_L, -60, 0.24f, 0.34f);
    d.line(LETTER_R, 492, LETTER_R, -60, 0.30f, 0.40f);
    // Шестерня: делительная окружность, осевая и деления по зубьям.
    d.arc(GX, GY, GR + 26, -PI / 2, PI / 2, 0.36f, 0.56f, false);
    d.arc(GX, GY, GR + 58, -PI / 2, PI / 2, 0.46f, 0.66f, true);
    d.dashes(GX, GY, 1110, GY, 0.52f, 0.64f);
    constexpr int MARKS = 18;
    for (int i = 0; i <= MARKS; ++i) {
        float u = -PI / 2 + PI * (float)i / MARKS, r0 = GR + 32, r1 = GR + (i % 3 ? 42 : 50), t = 0.58f + 0.2f * (float)i / MARKS;
        d.line(GX + cosf_(u) * r0, GY + sinf_(u) * r0, GX + cosf_(u) * r1, GY + sinf_(u) * r1, t, t + 0.01f);
    }
    // Высота буквы: размерная линия с засечками.
    constexpr float DIM = 196;
    d.line(DIM, LETTER_T, DIM, LETTER_B, 0.66f, 0.80f);
    d.arrow(DIM, LETTER_T, 0, -1, 0.80f);
    d.arrow(DIM, LETTER_B, 0, 1, 0.82f);
    constexpr int TICKS = 20;
    for (int i = 1; i < TICKS; ++i) {
        float y = LETTER_T + (LETTER_B - LETTER_T) * (float)i / TICKS, t = 0.80f + 0.14f * (float)i / TICKS;
        d.line(DIM, y, DIM - (i % 5 ? 9.0f : 18.0f), y, t, t + 0.01f);
    }
}

// Полоса загрузки - чертёжная линейка: деления проявлены сразу, красное доезжает.
void ruler(Painter& p, InkPen& pen, float x0, float y, float len) {
    constexpr int MARKS = 50;
    p.fill(Rect(iround(x0), iround(y), iround(len), px(4)), rgb(0xD5CCBC));
    for (int i = 0; i <= MARKS; ++i) {
        float x = x0 + len * (float)i / MARKS, h = (i % 10 ? i % 5 ? 7.0f : 11.0f : 17.0f) * U;
        int w = imax(1, px(1.6f)), left = iround(x) - w / 2;
        p.fill(Rect(left, iround(y - h), w, iceil(h)), rgb(0xCFC5B4));
        for (int yy = iround(y - h); yy < iround(y); ++yy)
            for (int xx = left; xx < left + w; ++xx) pen.put(xx, yy, rgb(0xA7322B), 1, i * STEPS / MARKS);
    }
    for (int yy = iround(y); yy < iround(y) + px(4); ++yy)
        for (int xx = iround(x0); xx < iround(x0 + len); ++xx)
            pen.put(xx, yy, rgb(0xA7322B), 1, iclamp((int)(((float)xx - x0) / len * STEPS), 0, STEPS));
}

// Огонёк, который бегает по линиям построения, пока идёт загрузка.
void sparks(const SignFrame& f) {
    int side = px(20) | 1;
    Surface* dot = newSprite(side, side);
    if (!dot) return;
    float c = (float)side / 2;
    for (int y = 0; y < side; ++y)
        for (int x = 0; x < side; ++x) {
            float ex = (float)x + 0.5f - c, ey = (float)y + 0.5f - c, r = sqrtf_(ex * ex + ey * ey) / c;
            float v = fclamp(1 - r, 0, 1);
            dot->row(y)[x] = coverage(rgb(0xC8402F), fclamp(v * v * 0.55f + fclamp(1.5f - r * 5, 0, 1), 0, 1));
        }
    Pulses& q = g_scene.pulses;
    q.s = spriteOf(dot);
    auto run = [&](float x0, float y0, float x1, float y1, int period, int delay, float from) {
        q.p[q.n++] = { iround(f.X(x0)), iround(f.Y(y0)), iround(f.X(x1)), iround(f.Y(y1)), period, delay, (int)(from * (float)FULL) };
    };
    // Бегут с внешней стороны буквы, поверх неё не заезжают.
    run(-150, LETTER_B, LETTER_L - 14, LETTER_B, 2600, 0, 0.20f);
    run(1150, LETTER_T, LETTER_R + 14, LETTER_T, 3100, 900, 0.30f);
    run(196, LETTER_B, 196, LETTER_T, 2900, 1700, 0.82f);
    g_scene.hasPulses = true;
}

bool sceneWorks() {
    Surface& s = g_paper;
    float W = (float)s.w, H = (float)s.h;
    gradient(0xF6F2EA, 0xEAE3D6, 1);
    vignette(26);
    Painter p(s);

    int lw = iround(fminf_(W * 0.42f, H * 0.68f)), lh = lw * logo::HEIGHT / logo::WIDTH;
    SignFrame f;
    f.k = (float)lw / (float)logo::WIDTH;
    f.x = (float)((s.w - lw) / 2); f.y = (float)iround(H * 0.13f);
    int lx = iround(f.x), ly = iround(f.y);
    Surface sign, word;
    if (!decodeTo(yvak_boot_sign_start, yvak_boot_sign_end, lw, lh, sign)) return false;
    InkPen pen;
    if (!pen.begin(Rect(iround(f.X(-160)), iround(f.Y(-80)), iround(1330 * f.k), iround(970 * f.k)).intersect(s.rect()))) { sign.release(); return false; }
    // Чертёж ложится под букву: где она непрозрачна, карандаш не рисует.
    pen.behind(&sign, lx, ly);
    draftSign(pen, f);
    pen.behind(nullptr, 0, 0);
    p.blit(sign, lx, ly);
    if (decodeTo(yvak_boot_text_start, yvak_boot_text_end, iround(logo::TEXT_W * f.k), iround(logo::TEXT_H * f.k), word))
        p.blit(word, iround(f.X(logo::TEXT_X)), iround(f.Y(logo::TEXT_Y)));
    word.release();
    if (g_nspr < MAX_SPRITES && decodeTo(yvak_boot_gear_start, yvak_boot_gear_end, lw, lh, g_spr[g_nspr])) {
        Surface& g = g_spr[g_nspr++];
        Rotor& r = g_scene.rot[g_scene.nrot++];
        r = Rotor{};
        r.s = spriteOf(&g);
        r.axisX = (int)(((i64)logo::GEAR_CX << 8) * lw / logo::WIDTH);
        r.axisY = (int)(((i64)logo::GEAR_CY << 8) * lw / logo::WIDTH);
        r.cx = lx + (r.axisX >> 16); r.cy = ly + (r.axisY >> 16);
        r.radius = logo::GEAR_RADIUS * lw / logo::WIDTH;
        r.speed = 30000;
        r.clipLeft = lx + logo::GEAR_CLIP * lw / logo::WIDTH + 1;
    }
    sign.release();
    float base = f.Y(770);
    ruler(p, pen, f.X(logo::TEXT_X), base, (float)logo::TEXT_W * f.k);
    pen.finish(g_scene);
    sparks(f);
    g_text = Rect(0, iround(base + 16 * U), s.w, px(40));

    Surface os, src;
    int ow = px(150);
    if (decodeImage(yvak_boot_os_start, (u64)(yvak_boot_os_end - yvak_boot_os_start), src)) {
        if (os.alloc(ow, src.h * ow / src.w)) { scaleInto(src, os, false); p.blit(os, (s.w - ow) / 2, s.h - os.h - px(40)); }
        os.release();
        src.release();
    }
    return true;
}

// ---------- Aurora: ночь, горы, сияние ----------

float ridge(float x, int seed, int octaves) {
    float v = 0, a = 0.5f, f = 1;
    for (int o = 0; o < octaves; ++o) {
        v += a * sinf_(x * f * 6.1f + (float)seed * 1.7f + (float)o * 2.3f) * sinf_(x * f * 2.7f + (float)seed + (float)o);
        a *= 0.52f; f *= 2.03f;
    }
    return v;
}

bool sceneAurora() {
    Surface& s = g_paper;
    float W = (float)s.w, H = (float)s.h;
    gradient(0x050B1E, 0x12305A, 1);
    Painter p(s);
    for (int i = 0; i < 420; ++i) {
        float x = rnd01() * W, y = rnd01() * rnd01() * H * 0.72f, r = (0.4f + rnd01() * 1.1f) * U;
        p.fillCircle(x, y, r, rgba(i % 9 ? 0xDCE8FF : 0xFFE6C0, 60 + rnd() % 170));
    }
    float shore = H * 0.80f;
    // Два хребта и лес на берегу.
    struct { float at, tall; int seed, oct; u32 color; } layers[] = {
        { 0.66f, 0.20f, 3, 5, 0x0F2646 }, { 0.72f, 0.13f, 8, 5, 0x0A1B34 } };
    for (auto& l : layers)
        for (int x = 0; x < s.w; ++x) {
            float top = H * l.at - fabsf_(ridge((float)x / W * 2.2f + 0.3f, l.seed, l.oct)) * H * l.tall * 2 ;
            int y0 = imax(0, iround(top));
            for (int y = y0; y < iround(shore); ++y) s.row(y)[x] = mix(rgb(l.color), rgb(0x173557), (u32)iclamp((y - y0) * 110 / px(220), 0, 110)) | 0xFF000000u;
        }
    for (int i = 0; i < 190; ++i) {
        float x = rnd01() * W, h = (16 + rnd01() * 34) * U * (0.6f + 0.8f * fabsf_(sinf_(x / W * 9)));
        float y = shore + 2;
        for (int k = 0; k < 4; ++k) {
            float w = h * (0.30f - 0.055f * (float)k), b = y - h * 0.22f * (float)k, t = b - h * 0.42f;
            float tri[6] = { x - w, b, x + w, b, x, t };
            p.polygon(tri, 3, rgb(0x050D1C));
        }
    }
    // Озеро: отражение неба, рябь.
    for (int y = iround(shore); y < s.h; ++y) {
        int d = y - iround(shore), from = iclamp(iround(shore) - d * 2, 0, s.h - 1);
        for (int x = 0; x < s.w; ++x) {
            int sx = iclamp(x + iround(sinf_((float)d * 0.45f / U + (float)x * 0.004f / U) * 5 * U), 0, s.w - 1);
            s.row(y)[x] = mix(s.row(from)[sx], rgb(0x07142A), 150) | 0xFF000000u;
        }
    }
    p.fill(Rect(0, iround(shore) - 1, s.w, imax(1, px(1.5f))), rgba(0x7FE7D0, 46));
    g_scene.hasAurora = true;
    g_scene.aurora.box = { 0, iround(H * 0.03f), s.w, iround(H * 0.60f) };

    bigWord(p, Rect(0, iround(H * 0.385f), s.w, px(120)), "Aurora", px(96), 300, rgb(0xFFFFFF));

    // Загрузка - тонкий луч над водой, на конце у него звезда.
    float len = 520 * U, x0 = (W - len) / 2, y = H * 0.875f;
    p.fillRound(Rect(iround(x0), iround(y - U), iround(len), imax(2, px(2))), U, rgba(0xBFEBFF, 46));
    InkPen pen;
    if (!pen.begin(Rect(iround(x0) - 6, iround(y) - 8, iround(len) + 12, 18))) return false;
    for (int i = 0; i < 64; ++i) {
        float a = (float)i / 64, b = (float)(i + 1) / 64;
        pen.line(x0 + len * a, y, x0 + len * b, y, fmaxf_(1.3f * U, 0.9f), mix(rgb(0x37E6A0), rgb(0xB48CFF), (u32)(a * 255)), a * STEPS, b * STEPS);
    }
    pen.finish(g_scene);
    int side = px(56) | 1;
    Surface* star = newSprite(side, side);
    if (star) {
        float c = (float)side / 2;
        for (int yy = 0; yy < side; ++yy)
            for (int xx = 0; xx < side; ++xx) {
                float dx = fabsf_((float)xx - c) / c, dy = fabsf_((float)yy - c) / c, d = sqrtf_(dx * dx + dy * dy);
                float v = fclamp(1 - d, 0, 1); v = v * v * v * 0.8f;
                v += fclamp(1 - dx * 30, 0, 1) * fclamp(1 - dy * 1.2f, 0, 1) * 0.6f + fclamp(1 - dy * 30, 0, 1) * fclamp(1 - dx * 1.2f, 0, 1) * 0.6f;
                v += fclamp(1.6f - d * 12, 0, 1);
                star->row(yy)[xx] = coverage(rgb(0xF2FFFB), fclamp(v, 0, 1));
            }
        for (int k = 0; k <= STEPS; ++k) { g_headX[k] = iround(x0 + len * (float)k / STEPS); g_headY[k] = iround(y); }
        useHead(star, side / 2, side / 2, false);
    }
    g_text = Rect(0, iround(y + 18 * U), s.w, px(44));
    return true;
}

// ---------- Zen: круг одним движением кисти ----------

bool sceneZen() {
    Surface& s = g_paper;
    float W = (float)s.w, H = (float)s.h;
    gradient(0xF3EEE4, 0xE7DFD0, 2);
    vignette(20);
    Painter p(s);
    // Рисовая бумага: редкие волокна.
    for (int i = 0; i < 260; ++i) {
        float x = rnd01() * W, y = rnd01() * H, a = rnd01() * PI, l = (10 + rnd01() * 40) * U;
        p.line(x, y, x + cosf_(a) * l, y + sinf_(a) * l, 1, rgba(rnd() & 1 ? 0xFFFFFF : 0xB8AB94, 26));
    }
    float cx = W / 2, cy = H * 0.42f, R = 210 * U;
    InkPen pen;
    int m = px(300);
    if (!pen.begin(Rect(iround(cx) - m, iround(cy) - m, m * 2, m * 2))) return false;
    // Кисть из щетинок: у каждой свой нажим, к концу мазка краска кончается.
    constexpr int HAIRS = 46;
    float from = 2.05f, sweep = 2 * PI * 0.955f;
    for (int h = 0; h < HAIRS; ++h) {
        float off = ((float)h / (HAIRS - 1) - 0.5f) * 2;
        float dry = 0.48f + rnd01() * 0.75f, wob = rnd01() * 6;
        float fatness = (1.5f + rnd01() * 1.1f) * U;
        constexpr int SEG = 260;
        for (int i = 0; i < SEG; ++i) {
            float t = (float)i / SEG, t2 = (float)(i + 1) / SEG;
            if (t > dry && (rnd() % 100) < 78) continue;
            auto at = [&](float q, float& x, float& y) {
                float press = smooth(q * 9) * (1 - 0.62f * smooth((q - 0.45f) * 1.8f));
                float r = R + off * 25 * U * (0.30f + 0.70f * press) + sinf_(q * 7 + wob) * 1.6f * U + q * 9 * U;
                float a = from + sweep * q;
                x = cx + cosf_(a) * r; y = cy + sinf_(a) * r * 0.985f;
            };
            float ax, ay, bx, by;
            at(t, ax, ay); at(t2, bx, by);
            pen.line(ax, ay, bx, by, fatness, rgb(0x23211F), 20 + t * 960, 20 + t2 * 960, 0.12f + 0.5f * t);
        }
    }
    // Печать мастера ставится последней.
    int sd = px(58);
    Surface seal;
    if (seal.alloc(sd, sd)) {
        seal.clear(0);
        Painter q(seal);
        q.fillRound(Rect(0, 0, sd, sd), 8 * U, rgb(0xB3261E));
        q.strokeRound(Rect(px(4), px(4), sd - px(8), sd - px(8)), 5 * U, 1.5f * U, rgb(0xF6EADC));
        q.textIn(Rect(0, 0, sd, sd), "Ы", font(px(34), 800), rgb(0xF6EADC), AL_CENTER | AL_VCENTER);
        for (int i = 0; i < sd * sd / 26; ++i) { u32 k = rnd() % (u32)(sd * sd); seal.px[k / (u32)sd * (u32)seal.stride + k % (u32)sd] = 0; }
        pen.stamp(seal, iround(cx + 172 * U), iround(cy + 170 * U), 1000);
        seal.release();
    }
    pen.finish(g_scene);
    g_text = Rect(0, iround(H * 0.745f), s.w, px(70));
    p.textIn(Rect(0, s.h - px(96), s.w, px(30)), "Zen", font(px(20), 300), rgb(0x9A8F7D), AL_CENTER | AL_VCENTER);
    return true;
}

// ---------- Доска: мел ----------

struct Stroke { const float* xy; int n; };

bool sceneBoard() {
    Surface& s = g_paper;
    float W = (float)s.w, H = (float)s.h;
    gradient(0x2C4A3B, 0x243E32, 3);
    // Разводы от тряпки.
    for (int k = 0; k < 9; ++k) glow(s, iround(rnd01() * W), iround(rnd01() * H), px(240 + rnd01() * 260), 0x9FC0AC, 16);
    Painter p(s);
    int fr = px(26);
    const Rect list1[] = { Rect(0, 0, s.w, fr), Rect(0, 0, fr, s.h), Rect(s.w - fr, 0, fr, s.h) };
    for (Rect r : list1) {
        p.fill(r, rgb(0x8A5E3A));
        p.fill(Rect(r.x, r.y, r.w > r.h ? r.w : imax(1, fr / 6), r.w > r.h ? imax(1, fr / 6) : r.h), rgb(0xA9774C));
    }
    int shelf = px(54);
    p.fill(Rect(0, s.h - shelf, s.w, shelf), rgb(0x8A5E3A));
    p.fill(Rect(0, s.h - shelf, s.w, px(8)), rgb(0xB98455));
    p.fill(Rect(0, s.h - shelf + px(8), s.w, px(6)), rgba(0x000000, 60));
    p.fillRound(Rect(iround(W * 0.80f), s.h - shelf - px(20), px(120), px(30)), 5 * U, rgb(0x3C5E8E));     // губка
    p.fillRound(Rect(iround(W * 0.80f), s.h - shelf - px(6), px(120), px(16)), 3 * U, rgb(0xD8C98F));
    const u32 CH[] = { 0xF4F2E8, 0xF7D774, 0xF2A7B5, 0x9FD3F0 };
    for (int i = 0; i < 4; ++i) p.fillRound(Rect(iround(W * 0.70f) + i * px(40), s.h - shelf - px(9), px(34), px(11)), 4 * U, rgb(CH[i]));

    // Рисунок на полдоски: домик, солнце, ёлка, пример и график. Каждая ломаная - штрих.
    static const float HOUSE[] = { 60,300, 60,170, 220,170, 220,300, 60,300 }, ROOF[] = { 40,176, 140,84, 240,176 };
    static const float DOOR[] = { 120,300, 120,226, 164,226, 164,300 }, SMOKE[] = { 196,120, 196,84, 214,84, 214,134 };
    static const float TREE[] = { 330,300, 330,268, 282,268, 322,214, 298,214, 332,164, 312,164, 340,112, 368,164, 348,164, 382,214, 358,214, 398,268, 350,268, 350,300 };
    static const float GROUND[] = { 10,302, 120,304, 260,301, 430,303 };
    static const float AXES[] = { 640,96, 640,300, 900,300 }, ARROW1[] = { 630,112, 640,92, 650,112 }, ARROW2[] = { 884,290, 904,300, 884,310 };
    struct Part { const float* xy; int n; u32 color; };
    const Part parts[] = { { GROUND, 4, 0xF4F2E8 }, { HOUSE, 5, 0xF4F2E8 }, { ROOF, 3, 0xF2A7B5 }, { DOOR, 4, 0xF7D774 }, { SMOKE, 4, 0xF4F2E8 },
                           { TREE, 17, 0x9FE0A8 }, { AXES, 3, 0xF4F2E8 }, { ARROW1, 3, 0xF4F2E8 }, { ARROW2, 3, 0xF4F2E8 } };
    float ox = W / 2 - 470 * U, oy = H * 0.20f;
    InkPen pen;
    if (!pen.begin(Rect(iround(ox) - px(10), iround(oy), px(960), px(560)))) return false;
    constexpr int SUN = 24, WAVE = 60, MAXP = 200;
    static float X[MAXP], Y[MAXP]; static u32 C[MAXP]; static bool UP[MAXP];
    int n = 0;
    auto add = [&](float x, float y, u32 c, bool up) { if (n < MAXP) { X[n] = ox + x * U; Y[n] = oy + y * U; C[n] = c; UP[n] = up; ++n; } };
    for (const Part& a : parts) for (int i = 0; i < a.n; ++i) add(a.xy[i * 2], a.xy[i * 2 + 1], a.color, i == 0);
    for (int i = 0; i <= SUN; ++i) { float a = 2 * PI * (float)i / SUN; add(470 + cosf_(a) * 34, 96 + sinf_(a) * 34, 0xF7D774, i == 0); }
    for (int i = 0; i < 8; ++i) { float a = 2 * PI * (float)i / 8 + 0.2f; add(470 + cosf_(a) * 46, 96 + sinf_(a) * 46, 0xF7D774, true); add(470 + cosf_(a) * 66, 96 + sinf_(a) * 66, 0xF7D774, false); }
    for (int i = 0; i <= WAVE; ++i) { float t = (float)i / WAVE; add(640 + t * 240, 200 - sinf_(t * 2 * PI * 1.25f) * 74 * (1 - t * 0.35f), 0x9FD3F0, i == 0); }
    // Подчёркивание под подписью: последний длинный штрих, остаток загрузки.
    float total = 0;
    static float D[MAXP];
    for (int i = 0; i < n; ++i) {
        float dx = i ? X[i] - X[i - 1] : 0, dy = i ? Y[i] - Y[i - 1] : 0, d = sqrtf_(dx * dx + dy * dy);
        total += UP[i] ? d * 0.25f : d;               // перенос руки быстрее черты
        D[i] = total;
    }
    int step = 0;
    for (int i = 1; i < n; ++i) {
        float t0 = D[i - 1] / total * STEPS, t1 = D[i] / total * STEPS;
        if (!UP[i]) pen.line(X[i - 1], Y[i - 1], X[i], Y[i], 2.5f * U, rgb(C[i]), t0, t1, 0.75f);
        for (; step <= STEPS && (float)step <= t1; ++step) {
            float k = t1 > t0 ? ((float)step - t0) / (t1 - t0) : 0;
            g_headX[step] = iround(X[i - 1] + (X[i] - X[i - 1]) * k); g_headY[step] = iround(Y[i - 1] + (Y[i] - Y[i - 1]) * k);
        }
    }
    for (; step <= STEPS; ++step) { g_headX[step] = iround(X[n - 1]); g_headY[step] = iround(Y[n - 1]); }
    pen.finish(g_scene);
    // Сам мелок.
    int mw = px(64), mh = px(64);
    Surface* chalk = newSprite(mw, mh);
    if (chalk) {
        Painter q(*chalk);
        q.line(9 * U, 55 * U, 50 * U, 14 * U, 15 * U, rgba(0x000000, 70));
        q.line(7 * U, 52 * U, 48 * U, 11 * U, 14 * U, rgb(0xE7E3D4));
        q.line(6 * U, 49 * U, 45 * U, 10 * U, 5 * U, rgb(0xFFFFFF));
        useHead(chalk, px(5), px(54), false);
    }
    // Две меловые шестерни в сцеплении.
    GearLook g; g.outline = true; g.color = 0xF4F2E8; g.line = 2.0f * U; g.teeth = 18; g.holes = 5; g.holeAt = 0.52f;
    GearLook g2 = g; g2.teeth = 12; g2.holes = 4; g2.color = 0xF7D774; g2.holeR = 0.13f;
    float r1 = 78 * U, r2 = r1 * 12 / 18;
    Surface* a1 = gearSprite(r1, g);
    Surface* a2 = gearSprite(r2, g2);
    int i1 = addRotor(a1, W / 2 + 40 * U, H * 0.36f + 30 * U, r1, 9000);
    meshGear(i1, 18, a2, r1, r2, 12, -0.95f);
    for (int i = 0; i < g_scene.nrot; ++i) g_scene.rot[i].stepMs = 90;       // рисованный мультик, а не станок

    p.textIn(Rect(0, iround(H * 0.545f), s.w, px(110)), "ЫвакОС Доска", font(px(72), 600), rgba(0xF4F2E8, 235), AL_CENTER | AL_VCENTER);
    g_text = Rect(fr + px(10), iround(H * 0.665f), s.w - 2 * fr - px(20), px(90));
    return true;
}

// ---------- Табло ----------

const char* const FLAP_SET = " АБВГДЕЖЗИЙКЛМНОПРСТУФХЦЧШЩЪЫЬЭЮЯ0123456789:%.-ACDEGILNOPSTUVX";

int flapIndex(u32 cp) {
    if ((cp >= 'a' && cp <= 'z') || (cp >= 0x430 && cp <= 0x44F)) cp -= 32;
    if (cp == 0x401 || cp == 0x451) cp = 0x415;
    int len = (int)strlen(FLAP_SET), n = 0;
    for (int i = 0; i < len; ++n) { u32 c; i += utf8Decode(FLAP_SET + i, len - i, c); if (c == cp) return n; }
    return 0;
}

void flapRow(int row, const char* text) {
    u8 g[FLAP_COLS]; int n = 0, len = (int)strlen(text);
    for (int i = 0; i < len && n < FLAP_COLS;) { u32 c; i += utf8Decode(text + i, len - i, c); g[n++] = (u8)flapIndex(c); }
    flapText(row, g, n);
}

bool sceneTablo() {
    Surface& s = g_paper;
    float W = (float)s.w;
    gradient(0x1B1D20, 0x101113, 1);
    Painter p(s);
    Flaps& f = g_scene.flaps;
    f.gapX = imax(1, px(5)); f.gapY = px(20);
    f.cw = imin(px(56), (s.w - px(120)) / FLAP_COLS - f.gapX);
    f.ch = f.cw * 94 / 56;
    int tw = FLAP_COLS * (f.cw + f.gapX) - f.gapX, th = FLAP_ROWS * (f.ch + f.gapY) - f.gapY;
    f.x = (s.w - tw) / 2; f.y = (s.h - th) / 2 + px(34);
    // Корпус: шапка с часами-стрелкой и рамка.
    Rect body(f.x - px(36), f.y - px(116), tw + px(72), th + px(152));
    p.shadow(body, 14 * U, px(40), rgba(0x000000, 160), px(10));
    p.fillRound(body, 14 * U, rgb(0x26282C));
    p.strokeRound(body, 14 * U, 2 * U, rgb(0x3A3D43));
    p.fillRound4(Rect(body.x, body.y, body.w, px(88)), 14 * U, 14 * U, 0, 0, rgb(0xF2C230));
    p.textIn(Rect(f.x, body.y, tw, px(88)), "ОТПРАВЛЕНИЕ", font(px(40), 800), rgb(0x17181A), AL_LEFT | AL_VCENTER);
    p.textIn(Rect(f.x, body.y, tw, px(88)), "ЫвакОС Табло", font(px(24), 600), rgb(0x17181A), AL_RIGHT | AL_VCENTER);
    const float boltX[] = { 18.0f, (float)body.w / U - 18.0f }, boltY[] = { 104.0f, (float)body.h / U - 16.0f };
    for (float x : boltX)
        for (float y : boltY) p.fillCircle((float)body.x + x * U, (float)body.y + y * U, 4 * U, rgb(0x4A4E55));

    int len = (int)strlen(FLAP_SET), n = 0;
    for (int i = 0; i < len; ++n) { u32 c; i += utf8Decode(FLAP_SET + i, len - i, c); }
    Surface* all = newSprite(f.cw, f.ch * n);
    if (!all) return false;
    Painter q(*all);
    const Face* face = font(imin(f.cw * 11 / 10, px(58)), 700, MONO);
    int at = 0;
    for (int i = 0; i < len; ++at) {
        u32 c; int k = utf8Decode(FLAP_SET + i, len - i, c);
        int y = at * f.ch, half = f.ch / 2;
        q.fillRound(Rect(0, y, f.cw, f.ch), 5 * U, rgb(0x0C0D0E));
        q.fillRound4(Rect(1, y + 1, f.cw - 2, half - 1), 4 * U, 4 * U, 0, 0, rgb(0x2B2E33));
        q.fillRound4(Rect(1, y + half + 1, f.cw - 2, f.ch - half - 2), 0, 0, 4 * U, 4 * U, rgb(0x222428));
        if (c != ' ') q.textIn(Rect(-f.cw / 2, y, f.cw * 2, f.ch), FLAP_SET + i, face, rgb(0xF5F1E3), AL_CENTER | AL_VCENTER, k);
        q.fill(Rect(0, y + half - imax(1, px(1)), f.cw, imax(2, px(2))), rgb(0x050506));
        i += k;
    }
    f.glyphs = spriteOf(all);
    f.count = n;
    g_scene.hasFlaps = true;
    g_text = Rect();
    (void)W;
    return true;
}

// ---------- Кружок: черепашка рисует на клетчатом листе ----------

bool sceneTurtle() {
    Surface& s = g_paper;
    float W = (float)s.w, H = (float)s.h;
    gradient(0xFDFBF5, 0xF8F4EA, 1);
    Painter p(s);
    int cell = px(27);
    for (int x = cell; x < s.w; x += cell) p.vline(x, 0, s.h, rgba(0x6B9BE0, 62));
    for (int y = cell; y < s.h; y += cell) p.hline(0, y, s.w, rgba(0x6B9BE0, 62));
    p.fill(Rect(iround(W * 0.94f), 0, imax(2, px(2)), s.h), rgba(0xE0524A, 170));

    // Розетка из шести петель: черепашка обходит её за один заход.
    float cx = W * 0.665f, cy = H * 0.44f, R = 330 * U;
    InkPen pen;
    int m = px(350);
    if (!pen.begin(Rect(iround(cx) - m, iround(cy) - m, m * 2, m * 2))) return false;
    static const u32 INKS[] = { 0xE5484D, 0xF5A524, 0x30A46C, 0x3D6FE0, 0x8E4EC6 };
    float ox = 0, oy = 0;
    for (int i = 0; i <= STEPS; ++i) {
        float t = (float)i / STEPS * 2 * PI * 5;
        // Эпитрохоида 5:3 - красивая замкнутая звезда.
        float x = cx + R * (0.62f * cosf_(t) + 0.36f * cosf_(t * 8 / 5));
        float y = cy + R * (0.62f * sinf_(t) - 0.36f * sinf_(t * 8 / 5));
        if (i) {
            // Между шагами далеко: ведём кривую мелкими отрезками.
            float px0 = ox, py0 = oy;
            for (int k = 1; k <= 6; ++k) {
                float q = ((float)i - 1 + (float)k / 6) / STEPS * 2 * PI * 5;
                float nx = cx + R * (0.62f * cosf_(q) + 0.36f * cosf_(q * 8 / 5)), ny = cy + R * (0.62f * sinf_(q) - 0.36f * sinf_(q * 8 / 5));
                pen.line(px0, py0, nx, ny, 2.0f * U, rgb(INKS[(i - 1) * 5 / STEPS]), (float)(i - 1), (float)i);
                px0 = nx; py0 = ny;
            }
            float a = atan2f_(y - oy, x - ox) / (2 * PI);
            g_headTurn[i] = (u16)(int)(-(a - (float)ifloor(a)) * 65536.0f);
        }
        g_headX[i] = iround(x); g_headY[i] = iround(y);
        ox = x; oy = y;
    }
    g_headTurn[0] = g_headTurn[1];
    pen.finish(g_scene);
    int side = px(74);
    Surface* t = newSprite(side, side);
    if (t) {
        Painter q(*t);
        float c = (float)side / 2;
        u32 skin = rgb(0x6FBF73), dark = rgb(0x2F7D4F);
        const float list2[] = { 0.75f, -0.75f, 2.4f, -2.4f };
        for (float a : list2) q.fillCircle(c + cosf_(a) * 23 * U, c + sinf_(a) * 21 * U, 7 * U, skin);
        q.fillCircle(c + 27 * U, c, 9 * U, skin);
        q.fillCircle(c + 31 * U, c - 4 * U, 1.8f * U, rgb(0x17301F));
        q.fillCircle(c + 31 * U, c + 4 * U, 1.8f * U, rgb(0x17301F));
        q.fillCircle(c, c, 21 * U, dark);
        q.fillCircle(c, c, 18 * U, rgb(0x46A06A));
        for (int i = 0; i < 6; ++i) {
            float a = 2 * PI * (float)i / 6;
            q.line(c + cosf_(a) * 8 * U, c + sinf_(a) * 8 * U, c + cosf_(a) * 18 * U, c + sinf_(a) * 18 * U, 2 * U, dark);
        }
        q.strokeCircle(c, c, 8 * U, 2 * U, dark);
        useHead(t, side / 2, side / 2, true);
    }
    // Слева программа, которая это делает.
    struct { const char* t; u32 c; } code[] = {
        { "from turtle import *", 0x8E4EC6 }, { "", 0 }, { "for шаг in range(1024):", 0x3D6FE0 },
        { "    color(цвет[шаг])", 0x2B2B33 }, { "    goto(звезда(шаг))", 0x2B2B33 }, { "", 0 } };
    const Face* mono = font(px(24), 500, MONO);
    int lx = iround(W * 0.10f), ly = iround(H * 0.27f), lh = px(40);
    p.textIn(Rect(lx, ly - px(100), px(700), px(70)), "ЫвакОС Кружок", font(px(46), 800), rgb(0x2B2B33), AL_LEFT | AL_VCENTER);
    for (auto& l : code) { p.textIn(Rect(lx, ly, px(640), lh), l.t, mono, l.c ? rgb(l.c) : 0, AL_LEFT | AL_VCENTER); ly += lh; }
    g_text = Rect(lx, ly, px(640), lh * 2 + px(16));
    return true;
}

// ---------- Радиоточка: шкала настройки ----------

bool sceneRadio() {
    Surface& s = g_paper;
    float W = (float)s.w, H = (float)s.h;
    // Шпон: тёмный орех с прожилками.
    for (int y = 0; y < s.h; ++y)
        for (int x = 0; x < s.w; ++x) {
            float v = sinf_((float)y * 0.055f / U + sinf_((float)x * 0.0032f / U) * 3.2f + sinf_((float)x * 0.0011f / U + (float)y * 0.004f / U) * 5);
            float k = 0.90f + v * 0.075f + (float)(int)(rnd() % 7) * 0.006f;
            s.row(y)[x] = shade(0x4A2A18, k);
        }
    vignette(110);
    Painter p(s);
    int gw = imin(px(1240), s.w - px(120)), gh = px(330);
    Rect glass((s.w - gw) / 2, iround(H * 0.20f), gw, gh);
    p.shadow(glass.inset(-px(18)), 26 * U, px(50), rgba(0x000000, 170), px(10));
    p.fillRoundGradientV(glass.inset(-px(18)), 26 * U, rgb(0xE6C57A), rgb(0x8D6428));      // латунь
    p.fillRoundGradientV(glass, 14 * U, rgb(0x2A1A0C), rgb(0x3B240F));
    // Подсветка лампой изнутри.
    {
        Surface lit;
        if (lit.alloc(glass.w, glass.h)) {
            for (int y = 0; y < glass.h; ++y) for (int x = 0; x < glass.w; ++x) lit.row(y)[x] = s.row(glass.y + y)[glass.x + x];
            glow(lit, glass.w / 2, glass.h * 6 / 10, glass.w * 48 / 100, 0xFFB43C, 150);
            glow(lit, glass.w / 4, glass.h * 6 / 10, glass.w * 30 / 100, 0xFFC860, 90);
            glow(lit, glass.w * 3 / 4, glass.h * 6 / 10, glass.w * 30 / 100, 0xFFC860, 90);
            p.blitScaledRound(lit, glass, 14 * U);
            lit.release();
        }
    }
    float x0 = (float)glass.x + 70 * U, x1 = (float)glass.right() - 70 * U;
    u32 ink = rgb(0xFFF0C8);
    static const char* const CITY1[] = { "МОСКВА", "МИНСК", "ГОРЬКИЙ", "ОМСК", "ТОМСК", "ЧИТА" };
    static const char* const CITY2[] = { "ТВЕРЬ", "КАЗАНЬ", "ПЕРМЬ", "ИРКУТСК", "ЫВАКОВО" };
    for (int i = 0; i <= 60; ++i) {
        float x = x0 + (x1 - x0) * (float)i / 60;
        float l = (i % 10 == 0 ? 30.0f : i % 5 == 0 ? 20.0f : 11.0f) * U;
        p.fill(Rect(iround(x), iround((float)glass.y + 152 * U), imax(1, px(2)), iround(l)), withAlpha(ink, i % 5 ? 150 : 230));
    }
    for (int i = 0; i < 6; ++i)
        p.textIn(Rect(iround(x0 + (x1 - x0) * ((float)i + 0.5f) / 6) - px(120), glass.y + px(96), px(240), px(40)), CITY1[i], font(px(22), 600), ink, AL_CENTER | AL_VCENTER);
    for (int i = 0; i < 5; ++i)
        p.textIn(Rect(iround(x0 + (x1 - x0) * ((float)i + 1.0f) / 6) - px(120), glass.y + px(202), px(240), px(40)), CITY2[i], font(px(20), 500), withAlpha(ink, 190), AL_CENTER | AL_VCENTER);
    p.textIn(Rect(glass.x, glass.y + px(26), glass.w, px(44)), "РАДИОТОЧКА", font(px(30), 800), rgb(0xFFD98A), AL_CENTER | AL_VCENTER);

    // Стрелка едет по шкале вместе с загрузкой.
    int nw = px(26), nh = px(196);
    Surface* needle = newSprite(nw, nh);
    if (needle) {
        float c = (float)nw / 2;
        for (int y = 0; y < nh; ++y)
            for (int x = 0; x < nw; ++x) {
                float d = fabsf_((float)x + 0.5f - c), e = fminf_((float)y, (float)(nh - y)) / (24 * U);
                float a = fclamp(1.8f * U + 0.5f - d, 0, 1), g = fclamp(1 - d / c, 0, 1);
                a = fmaxf_(a, g * g * 0.35f) * fclamp(e, 0, 1);
                needle->row(y)[x] = coverage(rgb(0xFF4A2B), a);
            }
        for (int k = 0; k <= STEPS; ++k) { g_headX[k] = iround(x0 + (x1 - x0) * (float)k / STEPS); g_headY[k] = glass.y + px(84); }
        useHead(needle, nw / 2, 0, false);
    }

    // Зелёный глаз.
    int side = px(190);
    float ey = H * 0.70f;
    Surface* lit = newSprite(side, side);
    Surface* dark = newSprite(side, side);
    g_eyeMap = static_cast<u8*>(allocBytes((u64)side * (u64)side));
    if (lit && dark && g_eyeMap && lit->stride == side) {
        float c = (float)side / 2, R = c - 2;
        for (int y = 0; y < side; ++y)
            for (int x = 0; x < side; ++x) {
                float dx = (float)x + 0.5f - c, dy = (float)y + 0.5f - c, r = sqrtf_(dx * dx + dy * dy);
                g_eyeMap[y * side + x] = (u8)iclamp(iround(fabsf_(atan2f_(dx, dy)) / PI * 255), 0, 255);   // 0 внизу
                float edge = fclamp(R - r + 0.5f, 0, 1);
                if (edge <= 0) continue;
                float q = r / R;
                float cap = fclamp((q - 0.30f) * R + 0.5f, 0, 1);                    // чёрный колпачок посередине
                float ring = fclamp((0.90f - q) * R + 0.5f, 0, 1);
                float k = cap * ring * (0.72f + 0.28f * (1 - fabsf_(q - 0.6f) * 2.4f));
                lit->row(y)[x] = coverage(mix(rgb(0x0E120C), rgb(0x5CFF8A), (u32)(k * 255)), edge);
                dark->row(y)[x] = coverage(mix(rgb(0x0E120C), rgb(0x0B4A2A), (u32)(cap * ring * 255)), edge);
            }
        p.fillCircle(W / 2, ey, c + 10 * U, rgb(0xB88A3E));
        p.fillCircle(W / 2, ey, c + 5 * U, rgb(0x5E4218));
        g_scene.eye.lit = spriteOf(lit); g_scene.eye.dark = spriteOf(dark); g_scene.eye.angle = g_eyeMap;
        g_scene.eye.x = iround(W / 2 - c); g_scene.eye.y = iround(ey - c);
        g_scene.hasEye = true;
    }
    // Две ручки, правая крутится вместе со стрелкой.
    float kr = 92 * U;
    int ks = iround(kr) * 2 + 4;
    Surface* knob = newSprite(ks, ks);
    if (knob) {
        Painter q(*knob);
        float c = (float)ks / 2;
        for (int i = 0; i < 40; ++i) {
            float a = 2 * PI * (float)i / 40;
            q.line(c + cosf_(a) * kr * 0.80f, c + sinf_(a) * kr * 0.80f, c + cosf_(a) * kr * 0.97f, c + sinf_(a) * kr * 0.97f, 5 * U, rgb(i & 1 ? 0xF1E4C8 : 0xD9C79F));
        }
        q.fillCircle(c, c, kr * 0.84f, rgb(0xEBDCBB));
        q.strokeCircle(c, c, kr * 0.70f, 2 * U, rgb(0xC9B489));
        q.line(c, c - kr * 0.30f, c, c - kr * 0.66f, 7 * U, rgb(0x8E2A1E));
        const float list3[] = { -1.0f, 1.0f };
        for (float side2 : list3) {
            float kx = W / 2 + side2 * (float)glass.w * 0.36f;
            p.shadow(Rect(iround(kx - kr), iround(ey - kr), iround(kr * 2), iround(kr * 2)), kr, px(26), rgba(0x000000, 170), px(10));
            int i = addRotor(knob, kx, ey, kr, side2 < 0 ? 0 : -4200, side2 < 0 ? 9000 : 0);
            (void)i;
        }
    }
    g_text = Rect(0, iround(H * 0.855f), s.w, px(70));
    return true;
}

// ---------- Ывак-95: стойка ЭВМ с бобинами ----------

void bevelBox(Painter& p, Rect r, bool out, int w) {
    p.fill(Rect(r.x, r.y, r.w, w), rgb(out ? 0xFFFFFF : 0x6B6B6B));
    p.fill(Rect(r.x, r.y, w, r.h), rgb(out ? 0xFFFFFF : 0x6B6B6B));
    p.fill(Rect(r.x, r.bottom() - w, r.w, w), rgb(out ? 0x4A4A4A : 0xF4F4F4));
    p.fill(Rect(r.right() - w, r.y, w, r.h), rgb(out ? 0x4A4A4A : 0xF4F4F4));
}

bool sceneReels() {
    Surface& s = g_paper;
    float W = (float)s.w, H = (float)s.h;
    Painter p(s);
    p.fill(s.rect(), rgb(0x5E7F68));
    p.fill(Rect(0, 0, s.w, iround(H * 0.16f)), rgb(0xE4E0D0));
    p.fill(Rect(0, iround(H * 0.16f), s.w, px(6)), rgb(0x8E2A1E));
    int cw = px(980), ch = px(520), b = imax(1, px(2));
    Rect cab((s.w - cw) / 2, iround(H * 0.075f), cw, ch);
    p.fill(cab.offset(px(8), px(8)), rgba(0x000000, 70));
    p.fill(cab, rgb(0xC6C6C0));
    bevelBox(p, cab, true, b);
    Rect plate(cab.x + px(20), cab.y + px(16), cab.w - px(40), px(40));
    p.fill(plate, rgb(0x1F3F7A));
    p.textIn(plate.inset(px(12), 0), "ЭВМ Ывак-95   НАКОПИТЕЛЬ НА МАГНИТНОЙ ЛЕНТЕ", font(px(20), 700), rgb(0xFFFFFF), AL_LEFT | AL_VCENTER);
    Rect win(cab.x + px(20), cab.y + px(70), px(660), ch - px(90));
    p.fill(win, rgb(0x2B2E31));
    bevelBox(p, win, false, b);
    float R = 142 * U, ry = (float)win.y + 160 * U, lx = (float)win.x + 168 * U, rx = (float)win.right() - 168 * U;
    // Лента: с левой бобины вниз, через ролики и головку, на правую.
    float ly = (float)win.bottom() - 44 * U;
    u32 tape = rgb(0x7A4A2C);
    p.line(lx - R * 0.80f, ry, (float)win.x + 60 * U, ly, 4 * U, tape);
    p.line((float)win.x + 60 * U, ly, (float)win.right() - 60 * U, ly, 4 * U, tape);
    p.line((float)win.right() - 60 * U, ly, rx + R * 0.80f, ry, 4 * U, tape);
    const float list4[] = { (float)win.x + 60 * U, (float)win.x + 230 * U, (float)win.right() - 230 * U, (float)win.right() - 60 * U };
    for (float x : list4) {
        p.fillCircle(x, ly + 8 * U, 14 * U, rgb(0xB9BDC2)); p.fillCircle(x, ly + 8 * U, 5 * U, rgb(0x54585E));
    }
    p.fill(Rect(win.x + win.w / 2 - px(46), iround(ly) - px(34), px(92), px(44)), rgb(0x9AA0A6));
    bevelBox(p, Rect(win.x + win.w / 2 - px(46), iround(ly) - px(34), px(92), px(44)), true, b);
    int side = iround(R) * 2 + 4;
    Surface* reel = newSprite(side, side);
    if (!reel) return false;
    {
        Painter q(*reel);
        float c = (float)side / 2;
        q.fillCircle(c, c, R, rgb(0xD5D8DB));
        q.fillCircle(c, c, R * 0.95f, rgb(0xB4B9BE));
        // Окна, сквозь которые видна намотанная лента.
        for (int i = 0; i < 3; ++i) {
            float a = 2 * PI * (float)i / 3;
            for (float k = -0.42f; k <= 0.42f; k += 0.03f)
                q.line(c + cosf_(a + k) * R * 0.40f, c + sinf_(a + k) * R * 0.40f, c + cosf_(a + k) * R * 0.84f, c + sinf_(a + k) * R * 0.84f, 7 * U, rgb(0x4B2D1B));
        }
        q.strokeCircle(c, c, R * 0.62f, 1.5f * U, rgba(0xC08A5A, 90));
        q.fillCircle(c, c, R * 0.27f, rgb(0xE6E8EA));
        q.fillCircle(c, c, R * 0.13f, rgb(0x2B2E31));
        for (int i = 0; i < 3; ++i) { float a = 2 * PI * (float)i / 3 + 1; q.fillCircle(c + cosf_(a) * R * 0.20f, c + sinf_(a) * R * 0.20f, 5 * U, rgb(0x8E2A1E)); }
    }
    addRotor(reel, lx, ry, R, -26000);
    addRotor(reel, rx, ry, R, -31000, 14000);
    // Пульт с лампочками.
    Rect desk(win.right() + px(20), win.y, cab.right() - win.right() - px(40), win.h);
    p.fill(desk, rgb(0xB4B4AC));
    bevelBox(p, desk, false, b);
    Lamps& l = g_scene.lamps;
    l.cols = 6; l.rows = 8; l.stepX = (desk.w - px(28)) / 6; l.stepY = px(34);
    l.x = desk.x + px(18); l.y = desk.y + px(18);
    static const u32 LIT[] = { 0xFF5A3C, 0xFFD23C, 0x58E070 };
    int ls = px(22);
    for (int i = 0; i < 3; ++i) {
        Surface* o = newSprite(ls, ls);
        if (!o) return false;
        Painter q(*o);
        q.fillCircle((float)ls / 2, (float)ls / 2, (float)ls / 2 - 1, rgb(LIT[i]));
        q.fillCircle((float)ls / 2 - 2 * U, (float)ls / 2 - 3 * U, 3 * U, rgba(0xFFFFFF, 200));
        l.on[i] = spriteOf(o);
    }
    for (int r = 0; r < l.rows; ++r)
        for (int c = 0; c < l.cols; ++c) {
            float x = (float)(l.x + c * l.stepX) + (float)ls / 2, y = (float)(l.y + r * l.stepY) + (float)ls / 2;
            p.fillCircle(x, y, (float)ls / 2 + U, rgb(0x55574F));
            p.fillCircle(x, y, (float)ls / 2 - U, shade(LIT[(r + c * 2 + (r * 31 + c * 17 + 5) % 5) % 3], 0.34f));
        }
    g_scene.hasLamps = true;
    p.textIn(Rect(desk.x, l.y + l.rows * l.stepY + px(6), desk.w, px(30)), "РЕГИСТР", font(px(16), 700), rgb(0x33342F), AL_CENTER | AL_VCENTER);
    for (int i = 0; i < 5; ++i) {
        Rect t(desk.x + px(18) + i * (desk.w - px(28)) / 5, l.y + l.rows * l.stepY + px(44), px(28), px(50));
        p.fill(t, rgb(0x8B8B84)); bevelBox(p, t, false, b);
        p.fill(Rect(t.x + px(8), t.y + (i & 1 ? px(6) : px(24)), px(12), px(20)), rgb(0xE8E8E0));
    }
    // Окно с делениями, как положено.
    int dw = px(640), dh = px(186);
    Rect d((s.w - dw) / 2, iround(H * 0.655f), dw, dh);
    p.fill(d.offset(px(6), px(6)), rgba(0x000000, 70));
    p.fill(d, rgb(0xC6C6C6));
    bevelBox(p, d, true, b);
    Rect cap(d.x + px(5), d.y + px(5), d.w - px(10), px(34));
    p.gradientH(cap, rgb(0x0A246A), rgb(0x3A6EA5));
    p.textIn(cap.inset(px(10), 0), "Загрузка ЭВМ", font(px(18), 700), rgb(0xFFFFFF), AL_LEFT | AL_VCENTER);
    Rect bar(d.x + px(22), d.bottom() - px(58), d.w - px(44), px(36));
    p.fill(bar, rgb(0xFFFFFF)); bevelBox(p, bar, false, b);
    InkPen pen;
    if (!pen.begin(bar)) return false;
    constexpr int BLOCKS = 28;
    int step = (bar.w - px(10)) / BLOCKS;
    for (int i = 0; i < BLOCKS; ++i)
        for (int y = bar.y + px(6); y < bar.bottom() - px(6); ++y)
            for (int x = 0; x < step - px(3); ++x) pen.put(bar.x + px(6) + i * step + x, y, rgb(0x0A246A), 1, (i + 1) * STEPS / BLOCKS);
    pen.finish(g_scene);
    g_text = Rect(d.x + px(22), d.y + px(52), d.w - px(44), px(66));
    (void)W;
    return true;
}

// ---------- Лёгкая: самолётик ----------

bool scenePlane() {
    Surface& s = g_paper;
    float W = (float)s.w, H = (float)s.h;
    gradient(0xF7F9FC, 0xE4ECF6, 0);
    InkPen pen;
    float x0 = W / 2 - 480 * U, len = 960 * U, base = H * 0.50f;
    if (!pen.begin(Rect(iround(x0) - px(10), iround(base) - px(330), iround(len) + px(20), px(480)))) return false;
    static float X[STEPS + 1], Y[STEPS + 1];
    for (int i = 0; i <= STEPS; ++i) {
        float t = (float)i / STEPS;
        // Полёт с мёртвой петлёй посередине.
        float q = fclamp((t - 0.36f) / 0.30f, 0, 1), a = smooth(q) * 2 * PI;
        float run = t < 0.36f ? t / 0.36f * 0.5f : t > 0.66f ? 0.5f + (t - 0.66f) / 0.34f * 0.5f : 0.5f;
        X[i] = x0 + len * run + sinf_(a) * 130 * U;
        Y[i] = base - sinf_(run * PI) * 60 * U - (1 - cosf_(a)) * 115 * U;
    }
    float walked = 0;
    for (int i = 1; i <= STEPS; ++i) {
        float dx = X[i] - X[i - 1], dy = Y[i] - Y[i - 1], d = sqrtf_(dx * dx + dy * dy);
        int dash = (int)(walked / (13 * U));
        if (!(dash & 1)) pen.line(X[i - 1], Y[i - 1], X[i], Y[i], 1.8f * U, rgb(0x8FB2DD), (float)i, (float)i);
        walked += d;
        float a = atan2f_(dy, dx) / (2 * PI);
        g_headX[i] = iround(X[i]); g_headY[i] = iround(Y[i]);
        g_headTurn[i] = (u16)(int)(-(a - (float)ifloor(a)) * 65536.0f);
    }
    g_headX[0] = g_headX[1]; g_headY[0] = g_headY[1]; g_headTurn[0] = g_headTurn[1];
    pen.finish(g_scene);
    int side = px(110);
    Surface* plane = newSprite(side, side);
    if (plane) {
        Painter q(*plane);
        float c = (float)side / 2;
        auto tri = [&](float ax, float ay, float bx, float by, float cx, float cy, u32 col) {
            float v[6] = { c + ax * U, c + ay * U, c + bx * U, c + by * U, c + cx * U, c + cy * U };
            q.polygon(v, 3, rgb(col));
        };
        tri(48, 0, -40, -34, -24, -5, 0x4C7FC4);
        tri(48, 0, -24, -5, -30, 12, 0x2F5C9C);
        tri(48, 0, -24, -3, -40, 32, 0x7FA8DE);
        useHead(plane, side / 2, side / 2, true);
    }
    Painter p(s);
    p.textIn(Rect(0, iround(H * 0.62f), s.w, px(70)), "ЫвакОС Лёгкая", font(px(44), 700), rgb(0x2A3F5F), AL_CENTER | AL_VCENTER);
    g_text = Rect(0, iround(H * 0.69f), s.w, px(48));
    return true;
}

// ---------- Разум: сеть просыпается ----------

bool sceneNeurons() {
    Surface& s = g_paper;
    float W = (float)s.w, H = (float)s.h;
    gradient(0x0A1020, 0x101A33, 1);
    glow(s, s.w / 2, iround(H * 0.42f), px(560), 0x2B4C9C, 80);
    Painter p(s);
    constexpr int LAYERS = 6;
    static const int COUNT[LAYERS] = { 4, 7, 8, 8, 7, 3 };
    float nx[LAYERS][8], ny[LAYERS][8];
    float x0 = W / 2 - 520 * U, dx = 1040 * U / (LAYERS - 1), cy = H * 0.42f;
    for (int l = 0; l < LAYERS; ++l)
        for (int i = 0; i < COUNT[l]; ++i) {
            nx[l][i] = x0 + dx * (float)l + (rnd01() - 0.5f) * 34 * U;
            ny[l][i] = cy + ((float)i - (float)(COUNT[l] - 1) / 2) * 74 * U + (rnd01() - 0.5f) * 14 * U;
        }
    InkPen pen;
    if (!pen.begin(Rect(iround(x0) - px(50), iround(cy) - px(320), px(1140), px(640)))) return false;
    static const u32 TINT[] = { 0x5AA9FF, 0x6FD3FF, 0x9B8CFF, 0xC58CFF, 0xFFA3C4, 0xFFC46B };
    Pulses& q = g_scene.pulses;
    for (int l = 0; l + 1 < LAYERS; ++l)
        for (int i = 0; i < COUNT[l]; ++i)
            for (int j = 0; j < COUNT[l + 1]; ++j) {
                if ((i * 7 + j * 5 + l * 3) % 5 > 2) continue;
                p.line(nx[l][i], ny[l][i], nx[l + 1][j], ny[l + 1][j], 1.1f * U, rgba(0x6F8FD0, 40));
                float t0 = ((float)l + 0.25f) * STEPS / LAYERS + (float)(rnd() % 40), t1 = t0 + STEPS / LAYERS * 0.8f;
                if ((rnd() & 3) == 0) continue;
                pen.line(nx[l][i], ny[l][i], nx[l + 1][j], ny[l + 1][j], 0.9f * U, mix(rgb(TINT[l]), rgb(0x101A33), 110), t0, t1);
                if (q.n < MAX_PULSES && (rnd() % 100) < 34)
                    q.p[q.n++] = { iround(nx[l][i]), iround(ny[l][i]), iround(nx[l + 1][j]), iround(ny[l + 1][j]),
                                   1100 + (int)(rnd() % 1300), (int)(rnd() % 2000), (int)(t1 / STEPS * (float)FULL) };
            }
    for (int l = 0; l < LAYERS; ++l)
        for (int i = 0; i < COUNT[l]; ++i) {
            p.fillCircle(nx[l][i], ny[l][i], 13 * U, rgb(0x18233F));
            p.strokeCircle(nx[l][i], ny[l][i], 13 * U, 1.6f * U, rgb(0x34487A));
            int t = l * STEPS / LAYERS + (int)(rnd() % (u32)(STEPS / LAYERS / 2)) + 8;
            // Свечение рыхлое, поэтому кладётся точками с убывающей плотностью.
            float R = 30 * U;
            for (int y = iround(-R); y <= iround(R); ++y)
                for (int x = iround(-R); x <= iround(R); ++x) {
                    float r = sqrtf_((float)(x * x + y * y)) / R;
                    if (r > 1) continue;
                    float core = fclamp((0.36f - r) * R + 0.5f, 0, 1), halo = (1 - r) * (1 - r) * 0.55f;
                    pen.put(iround(nx[l][i]) + x, iround(ny[l][i]) + y, rgb(TINT[l]), fmaxf_(core, halo), imin(STEPS, t + iround(r * 26)));
                }
        }
    pen.finish(g_scene);
    int side = px(26) | 1;
    Surface* dot = newSprite(side, side);
    if (dot) {
        float c = (float)side / 2;
        for (int y = 0; y < side; ++y)
            for (int x = 0; x < side; ++x) {
                float ex = (float)x + 0.5f - c, ey = (float)y + 0.5f - c, r = sqrtf_(ex * ex + ey * ey) / c;
                float v = fclamp(1 - r, 0, 1);
                dot->row(y)[x] = coverage(rgb(0xF4FAFF), fclamp(v * v * 0.9f + fclamp(1.4f - r * 5, 0, 1), 0, 1));
            }
        q.s = spriteOf(dot);
        g_scene.hasPulses = true;
    }
    p.textIn(Rect(0, iround(H * 0.755f), s.w, px(70)), "ЫвакОС Разум", font(px(46), 600), rgb(0xF4FAFF), AL_CENTER | AL_VCENTER);
    g_text = Rect(0, iround(H * 0.83f), s.w, px(50));
    return true;
}

// ---------- подписи ----------

// Подпись у каждой сцены своя: штамп на бумаге, мел, строка кода, строка табло.
void paintStage(const char* text, int percent) {
    if (g_scene.hasFlaps) {
        char pc[96] = "ГОТОВНОСТЬ             ", num[8];
        number(percent, num);
        int n = (int)strlen(pc);
        for (int i = 0; num[i]; ++i) pc[n++] = num[i];
        pc[n++] = '%'; pc[n] = 0;
        flapRow(0, "ЫВАКОС   РЕЙС 2026  ПУТЬ 1");
        flapRow(1, "СЕЙЧАС:");
        flapRow(2, text);
        flapRow(3, percent >= 100 ? "СОСТОЯНИЕ:  ОТПРАВЛЯЕТСЯ" : "СОСТОЯНИЕ:  ПОСАДКА");
        flapRow(4, pc);
        return;
    }
    if (g_text.w <= 0) return;
    Surface& s = g_paper;
    for (int y = 0; y < g_text.h; ++y) memcpy(s.row(g_text.y + y) + g_text.x, g_clean.row(y), (u64)g_text.w * 4);
    Painter p(s);
    p.clipRect(g_text);
    float cx = (float)s.w / 2;
    char big[160], num[8];
    number(percent, num);
    switch (g_id) {
    case profile::AURORA:
        p.textIn(g_text, text, font(px(22), 300), rgba(0xE8F6FF, 225), AL_CENTER | AL_VCENTER);
        break;
    case profile::ZEN:
        p.textIn(Rect(0, g_text.y, s.w, px(40)), text, font(px(25), 300), rgb(0x4A443B), AL_CENTER | AL_VCENTER);
        break;
    case profile::MOSTECH: {
        const Face* f = font(px(34), 500);
        p.setSlant(3);
        p.textIn(g_text, text, f, rgb(0xF7D774), AL_CENTER | AL_VCENTER);
        p.setSlant(0);
        int w = textWidth(f, text);
        // Черта от руки и крошка: буквы написаны, а не напечатаны.
        for (int i = 0; i < 12; ++i) {
            float a = cx - (float)w / 2 + (float)w * (float)i / 12, y = (float)g_text.y + 74 * U;
            p.line(a, y + sinf_((float)i * 1.3f) * 1.6f * U, a + (float)w / 12, y + sinf_((float)(i + 1) * 1.3f) * 1.6f * U, 2.5f * U, rgba(0xF7D774, 200));
        }
        for (int y = g_text.y; y < g_text.bottom(); ++y)
            for (int x = iround(cx) - w / 2 - 8; x < iround(cx) + w / 2 + 8; ++x) {
                if (x < g_text.x || x >= g_text.right() || (rnd() & 7) > 2) continue;
                u32& d = s.row(y)[x];
                d = mix(d, g_clean.row(y - g_text.y)[x - g_text.x], 40 + rnd() % 130) | 0xFF000000u;
            }
        break;
    }
    case profile::KRUZHOK: {
        const Face* f = font(px(24), 500, MONO);
        int lh = px(40);
        Rect r(g_text.x, g_text.y, g_text.w, lh);
        const char* call = "загрузить(";
        p.textIn(r, call, f, rgb(0x30A46C), AL_LEFT | AL_VCENTER);
        int x = r.x + textWidth(f, call);
        char q[160] = "\"";
        int n = 1;
        for (int i = 0; text[i] && n < 150; ++i) q[n++] = text[i];
        q[n++] = '"'; q[n] = 0;
        p.textIn(Rect(x, r.y, g_text.right() - x, lh), q, f, rgb(0xC2410C), AL_LEFT | AL_VCENTER);
        p.textIn(Rect(x + textWidth(f, q), r.y, px(40), lh), ")", f, rgb(0x30A46C), AL_LEFT | AL_VCENTER);
        char c[24] = "# готово на "; n = (int)strlen(c);
        for (int i = 0; num[i]; ++i) c[n++] = num[i];
        c[n++] = '%'; c[n] = 0;
        p.textIn(Rect(r.x, r.y + lh, g_text.w, lh), c, f, rgb(0x8A8F98), AL_LEFT | AL_VCENTER);
        break;
    }
    case profile::RADIO:
        p.textIn(g_text, text, font(px(28), 600), rgb(0xFFDFA0), AL_CENTER | AL_VCENTER);
        break;
    case profile::YVAK95:
        p.textIn(Rect(g_text.x, g_text.y, g_text.w, px(30)), text, font(px(20), 500), rgb(0x101010), AL_LEFT | AL_VCENTER);
        p.textIn(Rect(g_text.x, g_text.y + px(32), g_text.w, px(26)), "Не выключайте ЭВМ. Идёт приём ленты.", font(px(16), 400), rgb(0x505050), AL_LEFT | AL_VCENTER);
        break;
    case profile::LEGKAYA:
        p.textIn(g_text, text, font(px(20), 500), rgb(0x6A7F9E), AL_CENTER | AL_VCENTER);
        break;
    case profile::RAZUM:
        p.textIn(g_text, text, font(px(21), 400), rgb(0x9DB4E0), AL_CENTER | AL_VCENTER);
        break;
    default:
        upper(text, big, sizeof(big));
        spaced(p, cx, g_text.y, px(40), big, font(px(15), 600), rgb(0x7C8794), 3.0f);
        break;
    }
}
}

void release() {
    bootanim::clear();
    g_paper.release();
    g_clean.release();
    for (int i = 0; i < g_nspr; ++i) g_spr[i].release();
    g_nspr = 0;
    if (g_ink) { freeBytes(g_ink); g_ink = nullptr; }
    if (g_eyeMap) { freeBytes(g_eyeMap); g_eyeMap = nullptr; }
}

bool build(profile::Id id, Surface screen, bool keep) {
    bool same = keep && id == g_id;
    release();
    g_id = id;
    g_scene = Scene{};
    g_text = Rect();
    g_seed = 0x2F6E2B1u;
    // Высокий и узкий экран меряем по ширине, иначе сцена не влезет.
    U = fminf_((float)screen.h / 1080.0f, (float)screen.w / 1440.0f);
    if (!g_paper.alloc(screen.w, screen.h)) return false;
    g_scene.dst = screen.px; g_scene.dstStride = screen.stride;
    g_scene.under = g_paper.px; g_scene.underStride = g_paper.stride;
    g_scene.w = screen.w; g_scene.h = screen.h;
    bool ok = false;
    switch (id) {
    case profile::AURORA:  ok = sceneAurora(); break;
    case profile::ZEN:     ok = sceneZen(); break;
    case profile::MOSTECH: ok = sceneBoard(); break;
    case profile::TABLO:   ok = sceneTablo(); break;
    case profile::KRUZHOK: ok = sceneTurtle(); break;
    case profile::RADIO:   ok = sceneRadio(); break;
    case profile::YVAK95:  ok = sceneReels(); break;
    case profile::LEGKAYA: ok = scenePlane(); break;
    case profile::RAZUM:   ok = sceneNeurons(); break;
    default:               ok = sceneWorks(); break;
    }
    g_text = g_text.intersect(g_paper.rect());
    if (ok && g_text.w > 0) {
        ok = g_clean.alloc(g_text.w, g_text.h);
        for (int y = 0; ok && y < g_text.h; ++y) memcpy(g_clean.row(y), g_paper.row(g_text.y + y) + g_text.x, (u64)g_text.w * 4);
    }
    if (!ok) { release(); return false; }
    bootanim::set(g_scene, same || keep);
    bootanim::refresh({ 0, 0, screen.w, screen.h });
    return true;
}

void stage(const char* text, int percent) {
    if (!bootanim::active()) return;
    bootanim::hold(true);
    bootanim::percent(percent);
    paintStage(text, percent);
    if (g_text.w > 0) bootanim::refresh({ g_text.x, g_text.y, g_text.right(), g_text.bottom() });
    bootanim::hold(false);
}
}
