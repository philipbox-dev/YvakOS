// ЫвакОС - зима на рабочем столе, см. winter.hpp.
#include "winter.hpp"
#include "winter_sim.hpp"
#include "wm.hpp"
#include "theme.hpp"
#include "region.hpp"
#include "../framebuffer.hpp"
#include "../lib/string.h"
#include "../lib/klog.hpp"

namespace yvak::ui::winter {
namespace {
Config g_cfg;
Snow g_snow;
Fireworks g_fire;
void (*g_sound)(int) = nullptr;

// Летящие предметы: у каждого своё место в таблице, где он был и где теперь.
constexpr int MAX_SPLATS = 8;
constexpr int S_CLUMP = MAX_FLAKES, S_SPARK = S_CLUMP + MAX_CLUMPS, S_ROCKET = S_SPARK + Fireworks::MAX_SPARKS,
              S_BALL = S_ROCKET + Fireworks::MAX_ROCKETS, S_SPLAT = S_BALL + 1, S_CAT = S_SPLAT + MAX_SPLATS, SLOTS = S_CAT + 1;
Rect g_was[SLOTS], g_nowAt[SLOTS];
int g_topSlot = 0;              // дальше этого места таблица пуста с прошлого кадра

constexpr int MAX_RECTS = 2 * SLOTS + 512, MAX_FIXED = 512;
Rect g_rects[MAX_RECTS];
Rect g_fixed[MAX_FIXED];        // тронутые куски сугробов и гирлянд
int g_nFixed = 0;

void touch(Rect r) {
    if (r.empty()) return;
    if (g_nFixed < MAX_FIXED) { g_fixed[g_nFixed++] = r; return; }
    g_fixed[MAX_FIXED - 1] = g_fixed[MAX_FIXED - 1].unite(r);
}

// --- окна на этот кадр ---

constexpr int MAX_COVER = 64, GROUND_KEY = 1000;
struct Cover { Rect r; int z; u64 key; bool ledge, bar; int radius; };
Cover g_cover[MAX_COVER];
int g_covers = 0;
int g_activeZ = -1;             // обычное окно, стоящее выше всех: на нём горит гирлянда

bool seenOnScreen(const Window* w) { return w->visible && !w->dead && !w->minimized && wm::onWorkspace(w) && w->surf.px; }

void snapshot() {
    g_covers = 0; g_activeZ = -1;
    for (int i = 0; i < wm::count() && g_covers < MAX_COVER; ++i) {
        const Window* w = wm::at(i);
        if (!seenOnScreen(w) || (w->flags & (WF_DESKTOP | WF_BELOW)) || w->frame.empty()) continue;
        bool decor = (w->flags & WF_DECOR) != 0, still = !w->animKind && !w->fx;
        bool bar = (w->flags & WF_SHELL) && w->frame.w > w->frame.h * 3;
        Cover& c = g_cover[g_covers];
        c = { w->frame, i, (u64)w, still && !w->maximized && w->frame.y > 40 && w->frame.w >= 160 && (decor || bar), bar, w->maximized ? 0 : w->radius };
        if (decor && still && !w->maximized) g_activeZ = g_covers;
        ++g_covers;
    }
}

const Cover* coverOf(u64 key) { for (int i = 0; i < g_covers; ++i) if (g_cover[i].key == key) return &g_cover[i]; return nullptr; }

bool coveredAt(int x, int y, int aboveZ) {
    for (int i = 0; i < g_covers; ++i) if (g_cover[i].z > aboveZ && g_cover[i].r.contains(x, y)) return true;
    return false;
}

// Что от прямоугольника видно мимо окон, стоящих выше aboveZ (-1 - мимо всех).
using Pieces = Region<12>;
void visibleOf(Rect r, int aboveZ, Pieces& out) {
    out.set(r);
    for (int i = 0; i < g_covers && out.count; ++i)
        if (g_cover[i].z > aboveZ && g_cover[i].r.intersects(r) && !out.subtract(g_cover[i].r)) out.clear();
}

Rect screenOf(int i) {
    if (!fb::layoutActive()) return i == 0 ? Rect(0, 0, wm::screenW(), wm::screenH()) : Rect();
    if (i >= fb::outputCount() || !fb::output(i)->config.enabled) return Rect();
    const auto& c = fb::output(i)->config;
    return Rect(c.x, c.y, c.width, c.height);
}

// --- сугробы ---

constexpr float DEPTHS[3] = { 6, 14, 27 };
constexpr int ABOVE = 44;                       // выше полки снег не бывает
Rect ledgeBox(int x, int y, int w, int radius) { return Rect(x - 2, y - ABOVE, w + 4, ABOVE + radius + 3); }

struct Placed { u64 key; int x, y, w, radius, z; };
Placed g_placed[MAX_LEDGES];                    // где полки нарисованы
int g_nPlaced = 0;

int ledgesNow(LedgeIn* in) {
    int n = 0;
    if (!g_cfg.drifts) return 0;
    for (int i = 0; i < g_covers && n < MAX_LEDGES; ++i)
        if (g_cover[i].ledge) in[n++] = { g_cover[i].key, g_cover[i].r.x, g_cover[i].r.y, g_cover[i].r.w, g_cover[i].radius };
    // Пол: нижний край каждого монитора. Под сплошной панелью его не видно, он сам закроется.
    for (int i = 0; i < fb::MAX_OUTPUTS && n < MAX_LEDGES; ++i) {
        Rect s = screenOf(i);
        if (!s.empty()) in[n++] = { (u64)(GROUND_KEY + i), s.x, s.bottom(), s.w, 0 };
    }
    return n;
}

int zOf(u64 key) { const Cover* c = coverOf(key); return c ? c->z : -1; }

// Полка переехала, появилась или пропала - перерисовать старое место и новое.
void trackLedges() {
    Placed next[MAX_LEDGES];
    int n = 0;
    for (int i = 0; i < g_snow.nLedges; ++i) {
        const Ledge& l = g_snow.ledges[i];
        const Cover* c = coverOf(l.key);
        if (!c && l.key >= GROUND_KEY + fb::MAX_OUTPUTS) continue;
        next[n++] = c ? Placed{ l.key, c->r.x, c->r.y, l.w, l.radius, c->z } : Placed{ l.key, l.x, l.y, l.w, l.radius, -1 };
    }
    auto box = [](const Placed& p) { return ledgeBox(p.x, p.y, p.w, p.radius); };
    auto same = [](const Placed& a, const Placed& b) { return a.x == b.x && a.y == b.y && a.w == b.w && a.z == b.z; };
    for (int i = 0; i < g_nPlaced; ++i) {
        bool kept = false;
        for (int k = 0; k < n; ++k) kept = kept || (next[k].key == g_placed[i].key && same(next[k], g_placed[i]));
        if (!kept) touch(box(g_placed[i]));
    }
    for (int k = 0; k < n; ++k) {
        bool kept = false;
        for (int i = 0; i < g_nPlaced; ++i) kept = kept || (next[k].key == g_placed[i].key && same(next[k], g_placed[i]));
        if (!kept) touch(box(next[k]));
    }
    for (int k = 0; k < n; ++k) g_placed[k] = next[k];
    g_nPlaced = n;
}

constexpr int SMOOTH = 5;                       // столбиков в каждую сторону: гребень рисуется плавным

// Снег растёт медленно: обычный прирост показываем несколько раз в секунду, обвал сразу.
void refreshDrifts(bool slow) {
    for (int i = 0; i < g_snow.nLedges; ++i) {
        Ledge& l = g_snow.ledges[i];
        int z = zOf(l.key), from = -1, last = -1, high = 0;
        auto flush = [&]() {
            if (from >= 0) touch(Rect(l.x + (from - SMOOTH - 1) * COL, l.y - high / 2 - 3, (last - from + 2 * SMOOTH + 3) * COL, high / 2 + l.radius + 6));
            from = -1; high = 0;
        };
        for (int c = 0; c < l.n; ++c) {
            if (slow) {
                bool hid = coveredAt(l.x + c * COL + 1, l.y - 1, z);
                if (hid != (l.hidden[c] != 0)) { l.hidden[c] = hid; }
            }
            int q = iclamp((int)(l.h[c] * 2 + 0.5f), 0, 2 * ABOVE - 8), was = l.drawn[c];
            if (q == was || (!slow && iabs(q - was) < 4)) { if (from >= 0 && c - last > 8) flush(); continue; }
            if (from < 0) from = c;
            last = c; high = imax(high, imax(q, was));
            l.drawn[c] = (u8)q;
        }
        flush();
    }
}

u32 mix(u32 a, u32 b, float t) {
    u32 k = (u32)(fclamp(t, 0, 1) * 256), i = 256 - k;
    return ((((a & 0xFF00FFu) * i + (b & 0xFF00FFu) * k) >> 8) & 0xFF00FFu) | ((((a & 0x00FF00u) * i + (b & 0x00FF00u) * k) >> 8) & 0x00FF00u);
}

// Высота гребня в точке: колокол по соседним столбикам, иначе снег похож на битый лёд.
float crest(const Ledge& l, float col) {
    int c = ifloor(col);
    float sum = 0, weight = 0;
    for (int i = imax(0, c - SMOOTH + 1); i <= imin(l.n - 1, c + SMOOTH); ++i) {
        float d = ((float)i - col) / (float)SMOOTH, w = fmaxf_(0, 1 - d * d);
        w *= w;
        sum += (float)l.drawn[i] * w; weight += w;
    }
    return weight > 0 ? sum / weight * 0.5f : 0;
}

void paintDrift(Painter& p, const Ledge& l, const Placed& at, Rect clip) {
    Surface& s = p.surface();
    int k = p.pixelScale();
    float inv = 1.0f / (float)k;
    for (int px = clip.x * k; px < clip.right() * k; ++px) {
        int sx = px + p.originX();
        if (sx < 0 || sx >= s.w) continue;
        float lx = ((float)px + 0.5f) * inv - (float)at.x, col = lx / COL - 0.5f;
        if (lx < 0 || lx >= (float)l.n * COL) continue;
        float h = crest(l, col);
        if (h < 0.35f) continue;
        float base = (float)at.y + Snow::dropAt(l, lx) + 1, top = base - 1 - h;
        float slope = (crest(l, col + 1.5f) - crest(l, col - 1.5f)) * 0.10f;
        int y0 = imax(ifloor(top * (float)k), clip.y * k), y1 = imin(iceil(base * (float)k), clip.bottom() * k);
        for (int py = y0; py < y1; ++py) {
            int sy = py + p.originY();
            if (sy < 0 || sy >= s.h) continue;
            float y = ((float)py + 0.5f) * inv, in = y - top;
            float a = fclamp(in * (float)k + 0.5f, 0, 1) * fclamp((base - y) * (float)k + 0.5f, 0, 1) * fclamp(h * 0.7f, 0, 1);
            if (a <= 0) continue;
            // Гребень белый, к окну снег синеет, склон от света темнее.
            u32 c1 = mix(0xFFFFFFu, 0xB9CCE6u, fclamp(in / (h + 4), 0, 1) * 0.85f + fclamp(slope, 0, 0.35f));
            u32 hash = ((u32)(px - at.x * k) * 73856093u) ^ ((u32)(py - at.y * k) * 19349663u);
            hash ^= hash >> 13;
            if (hash % 97 == 0 && in > 1.5f) c1 = 0xFFFFFFu;
            u32& dst = s.row(sy)[sx];
            dst = over(dst, premul(c1 | (u32)(a * 250) << 24));
        }
    }
}

// --- гирлянды ---

struct Bulb { float x, y; u8 level; u32 color; };
constexpr int MAX_LIGHTS = 420, GLOW = 15;
Wire g_wire[fb::MAX_OUTPUTS];
Rect g_wireOn[fb::MAX_OUTPUTS];                 // монитор, на который повешен провод
Bulb g_wireBulb[fb::MAX_OUTPUTS][Wire::MAX];
struct Strip { Bulb b[MAX_LIGHTS]; int n = 0; Rect r; int z = -1; } g_barLights, g_winLights;
float g_ledTime = 0;
float (*g_level)() = nullptr;
Pulse g_pulse;
float g_flash = 0;                              // вспышка от окна или щелчка, гаснет сама
int g_beats = 0;

bool wants(int place) { return g_cfg.on && (g_cfg.garland == place || g_cfg.garland == GAR_ALL); }
Rect bulbBox(float x, float y) { return Rect(ifloor(x) - GLOW, ifloor(y) - GLOW, 2 * GLOW + 1, 2 * GLOW + 1); }

void hangWires() {
    for (int i = 0; i < fb::MAX_OUTPUTS; ++i) {
        Rect want = wants(GAR_TOP) ? screenOf(i) : Rect();
        if (want == g_wireOn[i]) continue;
        if (!g_wireOn[i].empty()) touch(Rect(g_wireOn[i].x, g_wireOn[i].y, g_wireOn[i].w, 130));
        g_wireOn[i] = want;
        g_wire[i].count = 0;
        if (want.empty()) continue;
        // Панель может стоять сверху: тогда провод висит под ней.
        int y = want.y;
        for (int c = 0; c < g_covers; ++c) if (g_cover[c].bar && g_cover[c].r.y < want.y + 40 && g_cover[c].r.intersects(want)) y = imax(y, g_cover[c].r.bottom());
        g_wire[i].hang((float)want.x - 4, (float)y - 2, (float)want.w + 8);
        for (int b = 0; b < g_wire[i].count; ++b) g_wireBulb[i][b] = { g_wire[i].n[b].x, g_wire[i].n[b].y, 0, 0 };
        touch(Rect(want.x, want.y, want.w, 130));
    }
}

// Огни вдоль рамки: у панели только верхний край, у окна верх и бока.
void placeStrip(Strip& s, const Cover* c, bool sides) {
    Rect r = c ? c->r : Rect();
    int z = c ? c->z : -1;
    if (r == s.r && z == s.z) return;
    auto touchAll = [&]() { for (int i = 0; i < s.n; ++i) touch(bulbBox(s.b[i].x, s.b[i].y)); };
    touchAll();
    int oldN = s.n;
    s.r = r; s.z = z; s.n = 0;
    if (!c) return;
    constexpr int GAP = 26;
    auto put = [&](float x, float y) { if (s.n < MAX_LIGHTS) { s.b[s.n].x = x; s.b[s.n].y = y; if (s.n >= oldN) s.b[s.n].level = 0; ++s.n; } };
    int rad = c->radius + 4, down = sides ? (r.h - rad - 6) / GAP : 0;
    for (int i = down; i > 0; --i) put((float)r.x, (float)(r.y + rad + (i - 1) * GAP));
    int across = imax(1, (r.w - 2 * rad) / GAP);
    for (int i = 0; i <= across; ++i) put((float)r.x + (float)rad + (float)(r.w - 2 * rad) * (float)i / (float)across, (float)r.y);
    for (int i = 0; i < down; ++i) put((float)r.right(), (float)(r.y + rad + i * GAP));
    touchAll();
}

void placeStrips() {
    const Cover* bar = nullptr;
    for (int i = 0; i < g_covers; ++i) if (g_cover[i].bar && !bar) bar = &g_cover[i];
    placeStrip(g_barLights, wants(GAR_PANEL) ? bar : nullptr, false);
    placeStrip(g_winLights, wants(GAR_WINDOW) && g_activeZ >= 0 ? &g_cover[g_activeZ] : nullptr, true);
}

// Лампочка перерисовывается, только когда её яркость заметно сменилась.
void light(Bulb& b, int i) {
    float power = led(g_cfg.mode, i, g_ledTime);
    if (g_pulse.loud > 0.03f) {
        // Под музыку: общий свет ходит за громкостью, на ударе вспыхивает каждая вторая, потом другие.
        float hit = (i + g_beats) % 2 ? g_pulse.beat : g_pulse.beat * 0.25f;
        power = fclamp(power * (0.30f + 0.55f * g_pulse.loud) + hit * 0.75f, 0.12f, 1);
    }
    power = fclamp(power + g_flash * 0.6f, 0, 1);
    int level = iclamp((int)(power * 24 + 0.5f), 0, 24) * 10;
    u32 color = ledColor(g_cfg.palette, g_cfg.mode, i, g_ledTime, theme().accent);
    if (g_cfg.mode == LED_RAINBOW) color &= 0xF8F8F8u;
    if (level == b.level && color == b.color) return;
    b.level = (u8)level; b.color = color;
    touch(bulbBox(b.x, b.y));
}

// Гирлянда живая: качается под музыку, вздрагивает от окон и щелчков, а в тишине
// изредка покачивается сама.
void dance(float dt) {
    static u64 seen[MAX_COVER];
    static int nSeen = -1, buttons = 0;
    static float idle = 0;
    g_flash = fmaxf_(0, g_flash - dt * 2.2f);
    if (!g_cfg.dance) { g_pulse = Pulse(); return; }
    auto kick = [](float x, float reach, float power) { for (Wire& w : g_wire) if (w.count) w.kick(x, reach, power); };
    if (g_pulse.step(g_level ? g_level() : 0, dt)) { ++g_beats; kick(0, 0, 1.5f + 1.3f * g_pulse.loud); }

    u64 now[MAX_COVER];
    int n = 0;
    for (int i = 0; i < g_covers; ++i) {
        now[n++] = g_cover[i].key;
        bool old = nSeen < 0;
        for (int k = 0; k < nSeen && !old; ++k) old = seen[k] == g_cover[i].key;
        if (!old) { kick((float)g_cover[i].r.x + (float)g_cover[i].r.w * 0.5f, 520, 3.2f); g_flash = 1; }
    }
    if (nSeen > n) { kick(0, 0, 1.4f); g_flash = fmaxf_(g_flash, 0.5f); }
    for (int i = 0; i < n; ++i) seen[i] = now[i];
    nSeen = n;

    int down = wm::mouseButtons();
    if (down & ~buttons) kick((float)wm::cursorPos().x, 220, 1.6f);
    buttons = down;

    idle -= dt;
    if (idle <= 0) { idle = g_snow.rng.in(3.5f, 7); if (g_pulse.loud < 0.03f) kick(g_snow.rng.in(0, (float)g_snow.W), 420, 0.7f); }
}

void tickLights(float dt, float wind, float mx, float my, float mvx, float mvy, bool relight) {
    for (int i = 0; i < fb::MAX_OUTPUTS; ++i) {
        Wire& w = g_wire[i];
        if (!w.count) continue;
        w.step(dt, wind, mx, my, mvx, mvy);
        for (int b = 0; b < w.count; ++b) {
            Bulb& bulb = g_wireBulb[i][b];
            if (fabsf_(w.n[b].x - bulb.x) + fabsf_(w.n[b].y - bulb.y) < 0.4f) continue;
            // Вместе с лампочкой едет провод к обеим соседкам.
            auto span = [&]() {
                Rect r = bulbBox(bulb.x, bulb.y);
                const int near[2] = { b - 1, b + 1 };
                for (int k : near) if (k >= 0 && k < w.count) r = r.unite(Rect((int)g_wireBulb[i][k].x - 2, (int)g_wireBulb[i][k].y - 2, 5, 5));
                touch(r);
            };
            span();
            bulb.x = w.n[b].x; bulb.y = w.n[b].y;
            span();
        }
    }
    if (!relight) return;
    for (int i = 0; i < fb::MAX_OUTPUTS; ++i) for (int b = 0; b < g_wire[i].count; ++b) light(g_wireBulb[i][b], b);
    for (int b = 0; b < g_barLights.n; ++b) light(g_barLights.b[b], b);
    for (int b = 0; b < g_winLights.n; ++b) light(g_winLights.b[b], b);
}

// Свечение складывается со светом кадра, а не закрашивает его: так горит настоящий диод.
void addGlow(Painter& p, float cx, float cy, float r, u32 color, float power, Rect clip) {
    Surface& s = p.surface();
    int k = p.pixelScale();
    Rect box = Rect(ifloor(cx - r), ifloor(cy - r), iceil(2 * r) + 1, iceil(2 * r) + 1).intersect(clip);
    float ir2 = 1 / (r * r), ik = 1.0f / (float)k;
    u32 cr = color >> 16 & 255, cg = color >> 8 & 255, cb = color & 255;
    for (int y = box.y * k; y < box.bottom() * k; ++y) {
        int sy = y + p.originY();
        if (sy < 0 || sy >= s.h) continue;
        u32* row = s.row(sy);
        float dy = ((float)y + 0.5f) * ik - cy;
        for (int x = box.x * k; x < box.right() * k; ++x) {
            int sx = x + p.originX();
            if (sx < 0 || sx >= s.w) continue;
            float dx = ((float)x + 0.5f) * ik - cx, q = 1 - (dx * dx + dy * dy) * ir2;
            if (q <= 0) continue;
            u32 a = (u32)(q * q * q * power * 256), d = row[sx];
            u32 R = (d >> 16 & 255) + (cr * a >> 8), G = (d >> 8 & 255) + (cg * a >> 8), B = (d & 255) + (cb * a >> 8);
            row[sx] = 0xFF000000u | (R > 255 ? 255 : R) << 16 | (G > 255 ? 255 : G) << 8 | (B > 255 ? 255 : B);
        }
    }
}

void paintBulb(Painter& p, const Bulb& b, Rect clip, bool socket) {
    if (!bulbBox(b.x, b.y).intersects(clip)) return;
    float l = (float)b.level / 240.0f;
    addGlow(p, b.x, b.y + 2, (float)GLOW - 2, b.color, l * 0.75f, clip);
    Painter::State st = p.save();
    p.clipRect(clip);
    if (socket) p.fillRound(Rect(ifloor(b.x) - 2, ifloor(b.y) - 4, 4, 5), 1, rgb(0x2C6247));
    p.fillCircle(b.x, b.y + 2.5f, 3.8f, 0xFF000000u | mix(mix(b.color, 0x20242Cu, 0.62f), b.color, l));
    p.fillCircle(b.x, b.y + 2.5f, 1.9f, withAlpha(rgb(0xFFFFFF), (u32)(l * l * 215)));
    p.restore(st);
}

void paintWire(Painter& p, int i, Rect clip) {
    const Wire& w = g_wire[i];
    if (!w.count || !clip.intersects(Rect(g_wireOn[i].x - 4, g_wireOn[i].y - 4, g_wireOn[i].w + 8, 170))) return;
    const Bulb* b = g_wireBulb[i];
    Painter::State st = p.save();
    p.clipRect(clip);
    for (int k = 0; k + 1 < w.count; ++k)
        if (Rect((int)fminf_(b[k].x, b[k + 1].x) - 2, (int)fminf_(b[k].y, b[k + 1].y) - 2, (int)fabsf_(b[k + 1].x - b[k].x) + 5, (int)fabsf_(b[k + 1].y - b[k].y) + 5).intersects(clip))
            p.line(b[k].x, b[k].y, b[k + 1].x, b[k + 1].y, 1.6f, rgb(0x2C6247));
    p.restore(st);
    for (int k = 0; k < w.count; ++k) paintBulb(p, b[k], clip, true);
}

// --- снежок ---

struct Ball { float x, y, t; bool on; } g_ball;
constexpr float BALL_TIME = 0.42f, SPLAT_LIFE = 6.5f;
struct Splat { float x, y, t; u32 seed; bool on; } g_splat[MAX_SPLATS];
int g_nextSplat = 0;

void ballAt(float& x, float& y, float& r) {
    float u = fclamp(g_ball.t / BALL_TIME, 0, 1);
    float sx = (float)g_snow.W * 0.5f + (g_ball.x - (float)g_snow.W * 0.5f) * 0.35f, sy = (float)g_snow.H + 40;
    x = sx + (g_ball.x - sx) * u;
    y = sy + (g_ball.y - sy) * u - 150 * 4 * u * (1 - u) * 0.6f;
    r = 34 - 22 * u;
}
Rect splatBox(const Splat& s) { return Rect((int)s.x - 46, (int)s.y - 46, 92, 150); }

void tickBall(float dt) {
    if (g_ball.on && (g_ball.t += dt) >= BALL_TIME) {
        g_ball.on = false;
        Splat& s = g_splat[g_nextSplat];
        g_nextSplat = (g_nextSplat + 1) % MAX_SPLATS;
        s = { g_ball.x, g_ball.y, 0, g_snow.rng.next(), true };
        g_snow.burst(g_ball.x, g_ball.y, 90);
        if (g_sound) g_sound(1);
    }
    for (Splat& s : g_splat) if (s.on && (s.t += dt) > SPLAT_LIFE) s.on = false;
}

void paintSplat(Painter& p, const Splat& s) {
    Rng g{ s.seed | 1 };
    float fade = fclamp((SPLAT_LIFE - s.t) / 2.2f, 0, 1), pop = fclamp(s.t / 0.09f, 0.3f, 1);
    auto blob = [&](float x, float y, float r) {
        p.fillCircle(x + 1, y + 2, r, withAlpha(rgb(0x7D93B5), (u32)(fade * 70)));
        p.fillCircle(x, y, r, withAlpha(rgb(0xF4F8FF), (u32)(fade * 235)));
    };
    for (int i = 0; i < 15; ++i) {
        float a = g.in(0, TAU), d = g.in(8, 38) * pop, r = g.in(1.2f, 5.5f) * (1.15f - d / 60);
        blob(s.x + cosf_(a) * d, s.y + sinf_(a) * d, r);
    }
    // Мокрый снег сползает по стеклу.
    for (int i = 0; i < 4; ++i) {
        float x = s.x + g.in(-13, 13), len = g.in(14, 74) * fclamp((s.t - 0.5f) / 4, 0, 1), r = g.in(2.2f, 4.2f);
        p.line(x, s.y + 4, x, s.y + 6 + len, r, withAlpha(rgb(0xF4F8FF), (u32)(fade * 150)));
        blob(x, s.y + 6 + len, r);
    }
    blob(s.x, s.y, 13 * pop); blob(s.x - 7, s.y + 4, 8 * pop); blob(s.x + 8, s.y - 3, 7 * pop);
}

// --- кот ---

enum CatMood { CAT_AWAY, CAT_WALK, CAT_SIT, CAT_RUN };
struct Cat { int mood; float x, dir, phase, wait; u64 key; int steps; } g_cat;
float g_catSleep = 40;          // секунд до следующего прихода

const Cover* catRoad() {
    for (int i = 0; i < g_covers; ++i) if (g_cover[i].bar && g_cover[i].ledge) return &g_cover[i];
    return nullptr;
}
float snowUnder(u64 key, float x) {
    for (int i = 0; i < g_snow.nLedges; ++i) if (g_snow.ledges[i].key == key) {
        const Ledge& l = g_snow.ledges[i];
        int c = (int)(x - (float)l.x) / COL;
        return c >= 0 && c < l.n ? (float)l.drawn[c] * 0.5f : 0;
    }
    return 0;
}
void tickCat(float dt, float mx, float my) {
    const Cover* road = catRoad();
    if (g_cat.mood == CAT_AWAY) {
        if (g_cfg.cat && road && (g_catSleep -= dt) <= 0) {
            float dir = g_snow.rng.f() < 0.5f ? -1 : 1;
            g_cat = { CAT_WALK, dir > 0 ? (float)road->r.x + 14 : (float)road->r.right() - 14, dir, 0, g_snow.rng.in(4, 9), road->key, 0 };
        }
        return;
    }
    if (!road || road->key != g_cat.key) { g_cat.mood = CAT_AWAY; g_catSleep = 90; return; }
    float y = (float)road->r.y - 14;
    // К коту потянулись курсором - кот убегает.
    if (g_cat.mood != CAT_RUN && fabsf_(mx - g_cat.x) < 46 && fabsf_(my - y) < 34) { g_cat.mood = CAT_RUN; g_cat.dir = mx > g_cat.x ? -1 : 1; }
    if (g_cat.mood == CAT_SIT) {
        g_cat.phase += dt;
        if ((g_cat.wait -= dt) <= 0) { g_cat.mood = CAT_WALK; g_cat.wait = 1e9f; }
        return;
    }
    float speed = g_cat.mood == CAT_RUN ? 270 : 46;
    g_cat.x += g_cat.dir * speed * dt;
    g_cat.phase += speed * dt / 9;
    if ((int)(g_cat.phase / 3.14159f) != g_cat.steps) {
        g_cat.steps = (int)(g_cat.phase / 3.14159f);
        g_snow.press(g_cat.key, g_cat.x + (g_cat.steps % 2 ? 10.f : -10.f), 6, 0.35f);
    }
    if (g_cat.mood == CAT_WALK && (g_cat.wait -= dt) <= 0) { g_cat.mood = CAT_SIT; g_cat.wait = g_snow.rng.in(5, 9); g_cat.phase = 0; }
    if (g_cat.x < (float)road->r.x + 10 || g_cat.x > (float)road->r.right() - 10) { g_cat.mood = CAT_AWAY; g_catSleep = g_snow.rng.in(180, 420); }
}
Rect catBox(const Cover& road) { return Rect((int)g_cat.x - 36, road.r.y - 62, 72, 66); }

// Чёрный кот на ночных обоях не виден, поэтому силуэт рисуется дважды: снизу светлый и чуть толще.
void paintFur(Painter& p, const Cover& road, Color FUR, Color DARK, float fat, float& hx, float& hy) {
    float d = g_cat.dir, x = g_cat.x, sink = fminf_(snowUnder(g_cat.key, x) * 0.6f, 9), g = (float)road.r.y - sink;
    auto X = [&](float v) { return x + v * d; };
    if (g_cat.mood == CAT_SIT) {
        float wag = sinf_(g_cat.phase * 2.2f) * 6;
        p.line(X(-8), g - 3, X(-18), g - 5, 4 + 2 * fat, FUR); p.line(X(-18), g - 5, X(-23), g - 13 + wag, 3.4f + 2 * fat, FUR);
        p.fillCircle(X(-3), g - 9, 9.5f + fat, FUR); p.fillCircle(X(2), g - 17, 7 + fat, FUR);
        p.line(X(5), g - 14, X(6), g - 1, 4 + 2 * fat, DARK);
        hx = X(5); hy = g - 27;
    } else {
        float bob = fabsf_(sinf_(g_cat.phase)) * 1.6f, gait = g_cat.mood == CAT_RUN ? 9 : 6;
        for (int i = 0; i < 4; ++i) {
            float a = g_cat.phase + (float)(i % 2) * 3.14159f + (i > 1 ? 1.1f : 0), sx = i > 1 ? 10.f : -11.f, lift = fmaxf_(0, cosf_(a)) * 3;
            p.line(X(sx), g - 12 - bob, X(sx + sinf_(a) * gait), g - 1 - lift, 3.6f + 2 * fat, i % 2 ? DARK : FUR);
        }
        p.line(X(-14), g - 17 - bob, X(-22), g - 25 - bob, 3.6f + 2 * fat, FUR);
        p.line(X(-22), g - 25 - bob, X(-24 + sinf_(g_cat.phase * 0.5f) * 4), g - 36 - bob, 3.2f + 2 * fat, FUR);
        { int f = (int)(fat + 0.5f); p.fillRound(Rect((int)fminf_(X(-16), X(15)) - f, (int)(g - 22 - bob) - f, 31 + 2 * f, 13 + 2 * f), 6.5f + (float)f, FUR); }
        hx = X(18); hy = g - 25 - bob;
    }
    p.fillCircle(hx, hy, 7.5f + fat, FUR);
    const float SIDES[2] = { -1, 1 };
    for (float side : SIDES) { float e[6] = { hx + side * (6.5f + fat), hy - 2, hx + side * (6 + fat), hy - 12 - fat * 1.6f, hx + side * 1, hy - 7 - fat }; p.polygon(e, 3, FUR); }
}

void paintCat(Painter& p, const Cover& road) {
    const Color RED = rgb(0xD93636), WHITE = rgb(0xFAFCFF), RIM = rgb(0x93A3C4);
    float d = g_cat.dir, hx = 0, hy = 0;
    const float EYES[2] = { 1, 5.2f };
    paintFur(p, road, RIM, RIM, 1.1f, hx, hy);
    paintFur(p, road, rgb(0x2B2D38), rgb(0x1D1F28), 0, hx, hy);
    bool blink = sinf_(g_cat.phase * 0.7f) > 0.97f;
    if (!blink) for (float e : EYES) p.fillCircle(hx + d * e, hy - 0.5f, 1.4f, rgb(0xFFD84A));
    // Колпак съехал на затылок.
    float hat[6] = { hx - 6, hy - 6, hx + 6, hy - 6, hx - d * 7, hy - 17 };
    p.polygon(hat, 3, RED);
    p.line(hx - 6, hy - 6.5f, hx + 6, hy - 6.5f, 3.2f, WHITE);
    p.fillCircle(hx - d * 7, hy - 17, 2.8f, WHITE);
}

// --- салют ---

u64 g_showUntil = 0, g_nextRocket = 0, g_lastBoom = 0;
int g_shots = 0;
Point g_figure[420];
int g_figureN = 0;

void makeFigure(const char* text) {
    g_figureN = 0;
    if (!text || !text[0]) return;
    Surface s;
    constexpr int W = 900, H = 260, HALF = W / 2;
    if (!s.alloc(W, H)) return;
    s.clear(0);
    { Painter p(s); p.textIn(Rect(0, 0, W, H), text, font(210, 800), rgb(0xFFFFFF), AL_CENTER | AL_VCENTER); }
    int ink = 0;
    for (int y = 0; y < H; y += 2) for (int x = 0; x < W; x += 2) ink += (s.row(y)[x] >> 24) > 128;
    Rng g;
    for (int y = 0; y < H; y += 2) for (int x = 0; x < W; x += 2)
        if ((s.row(y)[x] >> 24) > 128 && g_figureN < 420 && g.f() * (float)ink < 400) g_figure[g_figureN++] = { x - HALF, y - H / 2 };
    s.release();
}

void tickFire(float dt, u64 now) {
    if (now < g_showUntil && now >= g_nextRocket) {
        int shape = ++g_shots % 7 == 3 && g_figureN ? (int)Fireworks::FIGURE : (int)(g_snow.rng.next() % (u32)Fireworks::FIGURE);
        g_fire.launch(g_snow.rng, g_snow.W, g_snow.H, shape);
        g_nextRocket = now + (u64)g_snow.rng.in(260, 900);
    }
    int bursts = g_fire.active() ? g_fire.step(dt, g_snow.rng, g_figure, g_figureN) : 0;
    if (bursts && g_sound && now - g_lastBoom > 600) { g_lastBoom = now; g_sound(0); }
}

// --- кадр ---

float g_quality = 1;
u64 g_costSnow = 0, g_costFrom = 0;
u64 g_last = 0, g_lastSlow = 0, g_lastLed = 0;
int g_px = 0, g_py = 0;
bool g_clean = true;            // после выключения всё старое стёрто

float flakeReach(const Flake& f) { return (g_cfg.look == LOOK_CRYSTAL || (g_cfg.look == LOOK_MIXED && f.size > 2.7f) ? f.size * 2.1f : f.size) + 1.5f; }
Rect around(float x, float y, float r) { int a = ifloor(x - r), b = ifloor(y - r); return Rect(a, b, iceil(x + r) - a + 1, iceil(y + r) - b + 1); }

// Место предмета на экране; пусто, если его закрыли окна.
Rect placeFlying(int slot) {
    if (slot < S_CLUMP) {
        if (slot >= g_snow.nFlakes) return Rect();
        const Flake& f = g_snow.flakes[slot];
        Rect r = around(f.x, f.y, flakeReach(f));
        for (int i = 0; i < g_covers; ++i) if (g_cover[i].r.intersect(r) == r) return Rect();
        return r;
    }
    if (slot < S_SPARK) { const Clump& c = g_snow.clumps[slot - S_CLUMP]; return c.alive ? around(c.x, c.y, 3 + sqrtf_(c.vol)) : Rect(); }
    if (slot < S_ROCKET) { int i = slot - S_SPARK; return i < g_fire.n ? around(g_fire.s[i].x, g_fire.s[i].y, 6) : Rect(); }
    if (slot < S_BALL) { const auto& r = g_fire.r[slot - S_ROCKET]; return r.alive ? around(r.x, r.y, 9) : Rect(); }
    if (slot == S_BALL) { if (!g_ball.on) return Rect(); float x, y, r; ballAt(x, y, r); return around(x, y, r + 3); }
    if (slot < S_CAT) { const Splat& s = g_splat[slot - S_SPLAT]; return s.on ? splatBox(s) : Rect(); }
    const Cover* road = g_cat.mood != CAT_AWAY ? coverOf(g_cat.key) : nullptr;
    return road ? catBox(*road) : Rect();
}

// Снежинка: пушинка с голубоватым краем (иначе на светлых обоях её не видно) или кристалл.
void paintFlake(Painter& p, const Flake& f, Rect clip) {
    Surface& s = p.surface();
    int k = p.pixelScale();
    bool crystal = g_cfg.look == LOOK_CRYSTAL ? f.size > 1.6f : g_cfg.look == LOOK_MIXED && f.size > 2.7f;
    float r = crystal ? f.size * 2.1f : f.size, ik = 1.0f / (float)k, c = cosf_(f.phase), sn = sinf_(f.phase);
    float alpha = f.passes ? 0.62f : 0.95f;
    Rect box = around(f.x, f.y, r + 1).intersect(clip);
    for (int y = box.y * k; y < box.bottom() * k; ++y) {
        int sy = y + p.originY();
        if (sy < 0 || sy >= s.h) continue;
        u32* row = s.row(sy);
        for (int x = box.x * k; x < box.right() * k; ++x) {
            int sx = x + p.originX();
            if (sx < 0 || sx >= s.w) continue;
            float dx = ((float)x + 0.5f) * ik - f.x, dy = ((float)y + 0.5f) * ik - f.y, d2 = dx * dx + dy * dy;
            if (d2 > (r + 1) * (r + 1)) continue;
            float cover = 0, rim = 0;
            if (crystal) {
                float ax = dx * c + dy * sn, ay = dy * c - dx * sn;
                for (int arm = 0; arm < 3; ++arm) {
                    float along = fabsf_(ax), off = fabsf_(ay);
                    if (along <= r) {
                        cover = fmaxf_(cover, 1.05f - off * 0.95f);
                        cover = fmaxf_(cover, 0.95f - fabsf_(off - (along - r * 0.48f)) * 1.15f - fmaxf_(0, off - r * 0.34f) * 3);
                    }
                    float nx = ax * 0.5f + ay * 0.8660254f;      // поворот на 60 градусов
                    ay = ay * 0.5f - ax * 0.8660254f; ax = nx;
                }
                rim = fclamp(1 - sqrtf_(d2) / (r + 1), 0, 1) * 0.22f;
            } else {
                float d = sqrtf_(d2);
                cover = fclamp((r + 0.45f - d) * (r < 1.6f ? 1.0f : 0.8f), 0, 1);
                rim = fclamp((r + 1 - d) * 0.6f, 0, 1) * 0.3f;
            }
            u32 dst = row[sx];
            if (rim > 0) dst = over(dst, premul(0x6F87ABu | (u32)(rim * alpha * 255) << 24));
            if (cover > 0) dst = over(dst, premul(0xFFFFFFu | (u32)(fclamp(cover, 0, 1) * alpha * 255) << 24));
            row[sx] = dst;
        }
    }
}

bool allCovered() {
    for (int i = 0; i < fb::MAX_OUTPUTS; ++i) {
        Rect s = screenOf(i);
        if (s.empty()) continue;
        bool hid = false;
        for (int c = 0; c < g_covers; ++c) hid = hid || g_cover[c].r.intersect(s) == s;
        if (!hid) return false;
    }
    return true;
}
}

void configure(const Config& c) {
    bool regar = c.garland != g_cfg.garland || c.on != g_cfg.on;
    g_cfg = c;
    g_snow.cfg.wind = c.wind;
    g_snow.cfg.drifts = c.drifts;
    g_snow.cfg.depth = DEPTHS[iclamp(c.depth, 0, 2)];
    if (regar) { snapshot(); hangWires(); placeStrips(); }
    if (!c.on) {
        for (Clump& k : g_snow.clumps) k.alive = false;
        for (int i = 0; i < g_nPlaced; ++i) touch(ledgeBox(g_placed[i].x, g_placed[i].y, g_placed[i].w, g_placed[i].radius));
        g_snow.nFlakes = g_snow.nLedges = g_nPlaced = 0;
        g_cat.mood = CAT_AWAY; g_ball.on = false;
        for (Splat& s : g_splat) s.on = false;
        g_clean = false;
    }
}
const Config& config() { return g_cfg; }
void setSoundHook(void (*hook)(int)) { g_sound = hook; }
void setLevelHook(float (*level)()) { g_level = level; }
int quality() { return (int)(g_quality * 100 + 0.5f); }

bool active() { return g_cfg.on || !g_clean || g_fire.active() || wm::nowMs() < g_showUntil; }
bool celebrating() { return wm::nowMs() < g_showUntil; }

bool tick(u64 now) {
    if (!active()) return false;
    bool weak = wm::lowPower();
    if (now - g_last < (weak ? 33u : 15u)) return false;
    float dt = fclamp((float)(now - g_last) / 1000.0f, 0.001f, 0.05f);
    g_last = now;
    g_snow.resize(wm::screenW(), wm::screenH());
    snapshot();
    Point c = wm::cursorPos();
    float mvx = (float)(c.x - g_px) / dt, mvy = (float)(c.y - g_py) / dt;
    g_px = c.x; g_py = c.y;
    // Игра или фильм во весь экран: снега не видно, значит и считать нечего.
    bool hidden = allCovered();
    // Экран закрыт целиком (блокировка, игра): модель снега стоит, и комки, летевшие
    // в этот миг, повисли бы поверх всего.
    if (hidden) for (Clump& c : g_snow.clumps) c.alive = false;
    if (g_cfg.on && !hidden) {
        // Плотность задана для Full HD: на большом экране снежинок больше, на маленьком меньше.
        float area = (float)g_snow.W * (float)g_snow.H / (1920.0f * 1080.0f);
        g_snow.cfg.flakes = iclamp((int)((float)g_cfg.density * 8.0f * fclamp(area, 0.5f, 2.2f) * g_quality * (weak ? 0.4f : 1)), 0, MAX_FLAKES);
        LedgeIn in[MAX_LEDGES];
        g_snow.setLedges(in, ledgesNow(in), dt);
        g_snow.step(dt, (float)c.x, (float)c.y, mvx, mvy);
        bool slow = now - g_lastSlow >= 200;
        if (slow) g_lastSlow = now;
        refreshDrifts(slow);
        hangWires();
        bool relight = now - g_lastLed >= (g_quality < 0.75f ? 90u : g_pulse.loud > 0.03f || g_flash > 0 ? 33u : 60u);   // тяжело - сперва реже мигают огни
        if (relight) {
            g_ledTime += (float)imin((int)(now - g_lastLed), 200) / 1000.0f * (0.25f + (float)g_cfg.speed * 0.03f);
            g_lastLed = now;
        }
        dance(dt);
        tickLights(dt, g_snow.windAt(20), (float)c.x, (float)c.y, mvx, mvy, relight);
        tickCat(dt, (float)c.x, (float)c.y);
    }
    tickBall(dt);
    tickFire(dt, now);
    if (!g_cfg.on) { g_clean = true; return true; }
    return !hidden || g_fire.active();
}

int collect(const Rect*& out) {
    snapshot();
    if (g_cfg.on) { trackLedges(); placeStrips(); }
    int n = 0, top = 0;
    auto add = [&](Rect r) { if (!r.empty() && n < MAX_RECTS) g_rects[n++] = r; };
    int last = imax(g_topSlot, active() ? SLOTS : 0);
    for (int i = 0; i < last; ++i) {
        Rect a = g_was[i], b = placeFlying(i);
        g_nowAt[i] = b;
        if (!b.empty()) top = i + 1;
        if (a.intersects(b)) add(a.unite(b));
        else { add(a); add(b); }
        g_was[i] = b;
    }
    g_topSlot = top;
    for (int i = 0; i < g_nFixed; ++i) add(g_fixed[i]);
    g_nFixed = 0;
    out = g_rects;
    return n;
}

void paintFixed(Painter& p, Rect area) {
    if (!g_cfg.on) return;
    Pieces see;
    for (int i = 0; i < g_nPlaced; ++i) {
        const Placed& at = g_placed[i];
        Rect box = ledgeBox(at.x, at.y, at.w, at.radius).intersect(area);
        if (box.empty()) continue;
        const Ledge* l = nullptr;
        for (int k = 0; k < g_snow.nLedges; ++k) if (g_snow.ledges[k].key == at.key) l = &g_snow.ledges[k];
        if (!l) continue;
        visibleOf(box, at.z, see);
        for (int k = 0; k < see.count; ++k) paintDrift(p, *l, at, see.rects[k]);
    }
    for (int i = 0; i < fb::MAX_OUTPUTS; ++i) {
        if (!g_wire[i].count) continue;
        Rect box = Rect(g_wireOn[i].x, g_wireOn[i].y, g_wireOn[i].w, 170).intersect(area);
        if (box.empty()) continue;
        visibleOf(box, -1, see);
        for (int k = 0; k < see.count; ++k) paintWire(p, i, see.rects[k]);
    }
    Strip* const strips[2] = { &g_barLights, &g_winLights };
    for (Strip* s : strips) {
        Rect box = s->r.inset(-GLOW - 2).intersect(area);
        if (!s->n || box.empty()) continue;
        // Кусок под снежинкой обычно ни одной лампы не задевает: видимость считается, только если задел.
        bool known = false;
        for (int b = 0; b < s->n; ++b) {
            if (!bulbBox(s->b[b].x, s->b[b].y).intersects(box)) continue;
            if (!known) { visibleOf(box, s->z, see); known = true; }
            for (int k = 0; k < see.count; ++k) paintBulb(p, s->b[b], see.rects[k], false);
        }
    }
}

void paintFlying(Painter& p) {
    Pieces see;
    Rect screen = p.clipLocal();
    for (int i = 0; i < g_topSlot; ++i) {
        Rect r = g_nowAt[i].intersect(screen);
        if (r.empty()) continue;
        if (i < S_CLUMP) {
            visibleOf(r, -1, see);
            for (int k = 0; k < see.count; ++k) paintFlake(p, g_snow.flakes[i], see.rects[k]);
        } else if (i < S_SPARK) {
            const Clump& c = g_snow.clumps[i - S_CLUMP];
            float s = 0.9f + sqrtf_(c.vol) * 0.62f;
            p.fillCircle(c.x + 0.6f, c.y + 0.9f, s, rgba(0x8CA3C6, 150));
            p.fillCircle(c.x, c.y, s, rgba(0xFBFDFF, 245));
        } else if (i < S_ROCKET) {
            const auto& s = g_fire.s[i - S_SPARK];
            float l = s.life / s.max, flick = l < 0.35f ? 0.65f + 0.35f * sinf_(s.life * 70 + (float)i) : 1;
            addGlow(p, s.x, s.y, 5.5f, s.color, fclamp(l * 1.7f, 0, 1) * 1.25f * flick, screen);
            addGlow(p, s.x, s.y, 2.2f, 0xFFFFFF, fclamp(l * 1.4f - 0.2f, 0, 1) * flick, screen);
        } else if (i < S_BALL) {
            const auto& k = g_fire.r[i - S_ROCKET];
            addGlow(p, k.x, k.y, 8, 0xFFE3B0, 1, screen);
        } else if (i == S_BALL) {
            float x, y, s; ballAt(x, y, s);
            p.fillCircle(x, y, s, rgb(0xC3D3EA));
            p.fillCircle(x - s * 0.13f, y - s * 0.16f, s * 0.84f, rgb(0xF7FAFF));
        } else if (i < S_CAT) paintSplat(p, g_splat[i - S_SPLAT]);
        else if (const Cover* road = coverOf(g_cat.key)) {
            visibleOf(r, road->z, see);
            for (int k = 0; k < see.count; ++k) { Painter::State st = p.save(); p.clipRect(see.rects[k]); paintCat(p, *road); p.restore(st); }
        }
    }
}

// Раз в секунду смотрим, какую долю одного ядра съел снег. Больше шестой части - снега
// становится меньше, меньше двенадцатой - понемногу возвращается.
void frameCost(u64 snow, u64 now) {
    g_costSnow += snow;
    if (!g_costFrom) { g_costFrom = now; return; }
    static u64 lastMs = 0;
    u64 ms = wm::nowMs();
    if (ms - lastMs < 1000) return;
    u64 span = now - g_costFrom;
    float share = span ? (float)(g_costSnow >> 8) / (float)((span >> 8) + 1) : 0;
    if (ms - lastMs < 3000) {
        static int told = -100;
        if (iabs(quality() - told) >= 20) { told = quality(); klog::f("зима: снег занимает %d%% ядра, снежинок %d%% от заказанных\n", (int)(share * 100), told); }
        if (share > 0.16f) g_quality = fmaxf_(0.3f, g_quality * 0.85f);
        else if (share < 0.08f) g_quality = fminf_(1, g_quality + 0.05f);
    }
    g_costSnow = 0; g_costFrom = now; lastMs = ms;
}

bool throwBall(int x, int y) {
    if (!g_cfg.on || !g_cfg.snowballs || g_ball.on) return false;
    g_ball = { (float)x, (float)y, 0, true };
    return true;
}
void callCat() { if (g_cat.mood == CAT_AWAY) g_catSleep = 0; }
void fireworks(u32 ms, const char* text) {
    makeFigure(text);
    g_showUntil = wm::nowMs() + ms;
    g_nextRocket = 0; g_shots = 0;
}
}
