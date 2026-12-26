// ЫвакОС - движок заставок загрузки (см. bootanim.hpp). Только целые числа.
#include "bootanim.hpp"
#include "gearframe.hpp"
#include "pit.hpp"
#include "../framebuffer.hpp"

namespace yvak::bootanim {
namespace {
constexpr int FRAME_MS = 16;
constexpr int FLAP_MS = 28;            // шаг перекидной пластинки
constexpr int FLAP_PHASES = 4;
constexpr int STRIP_PIXELS = 24000;    // столько точек рисуется между проверками времени
constexpr int MAX_BOXES = 48;

Scene g_s;
bool g_active = false;
volatile bool g_running = false;
volatile int g_held = 0;

// Состояние кадра. Меняется только в advance(), поэтому полосы одного кадра согласованы.
u32 g_ms = 0;
int g_target = 0, g_shown = 0, g_creep = 0;
u32 g_inkDone = 0;
u32 g_flapMs = 0;
int g_wave[4][AURORA_COLS + 1];        // нижний край и яркость двух занавесей

Box g_box[MAX_BOXES];
int g_nbox = 0, g_curBox = 0, g_curRow = 0;
Box g_oldHead, g_oldRot[MAX_ROTORS];
u64 g_lastFrame = 0;
u64 g_lastTsc = 0, g_tickTsc = 0;

inline u64 rdtsc() { u32 lo, hi; asm volatile("rdtsc" : "=a"(lo), "=d"(hi)); return ((u64)hi << 32) | lo; }
inline int lo(int a, int b) { return a < b ? a : b; }
inline int hi(int a, int b) { return a > b ? a : b; }
inline int sinT(u32 turn) { return gear::sinStep((int)((turn >> 4) & 4095)); }
inline int cosT(u32 turn) { return gear::sinStep((int)(((turn >> 4) + 1024) & 4095)); }

inline u32 lerp(u32 a, u32 b, u32 t) {
    u32 rb = (((a & 0x00FF00FFu) * (256 - t) + (b & 0x00FF00FFu) * t) >> 8) & 0x00FF00FFu;
    u32 ag = (((a >> 8) & 0x00FF00FFu) * (256 - t) + ((b >> 8) & 0x00FF00FFu) * t) & 0xFF00FF00u;
    return rb | ag;
}

inline u32 over(u32 top, u32 under) {
    u32 a = top >> 24;
    if (!a) return under;
    u32 keep = 256 - (a + (a >> 7));
    u32 rb = (((under & 0x00FF00FFu) * keep) >> 8) & 0x00FF00FFu;
    u32 g = (((under & 0x0000FF00u) * keep) >> 8) & 0x0000FF00u;
    return (top + rb + g) | 0xFF000000u;
}

inline u32 addLight(u32 a, u32 b) {     // сложение света с упором в 255
    u32 r = ((a >> 16) & 255) + ((b >> 16) & 255), g = ((a >> 8) & 255) + ((b >> 8) & 255), l = (a & 255) + (b & 255);
    return 0xFF000000u | ((r > 255 ? 255 : r) << 16) | ((g > 255 ? 255 : g) << 8) | (l > 255 ? 255 : l);
}

bool cut(const Box& a, const Box& b, Box& r) {
    r = { hi(a.x0, b.x0), hi(a.y0, b.y0), lo(a.x1, b.x1), lo(a.y1, b.y1) };
    return r.x0 < r.x1 && r.y0 < r.y1;
}

Box screenBox() { return { 0, 0, g_s.w, g_s.h }; }

void addBox(const Box& b) {
    Box r;
    if (g_nbox < MAX_BOXES && cut(b, screenBox(), r)) g_box[g_nbox++] = r;
}

inline u32* dstRow(int y) { return g_s.dst + (i64)y * g_s.dstStride; }
inline const u32* underRow(int y) { return g_s.under + (i64)y * g_s.underStride; }

void blit(const Sprite& s, int x, int y, const Box& clip, u32 alpha = 256) {
    Box r;
    if (!s.px || !cut({ x, y, x + s.w, y + s.h }, clip, r)) return;
    for (int yy = r.y0; yy < r.y1; ++yy) {
        const u32* src = s.px + (i64)(yy - y) * s.stride - x;
        u32* out = dstRow(yy);
        if (alpha >= 256) { for (int xx = r.x0; xx < r.x1; ++xx) out[xx] = over(src[xx], out[xx]); continue; }
        for (int xx = r.x0; xx < r.x1; ++xx) out[xx] = over(lerp(0, src[xx], alpha), out[xx]);
    }
}

inline u32 sample(const Sprite& s, i64 u, i64 v) {
    int ix = (int)(u >> 16), iy = (int)(v >> 16);
    if (u < 0 || v < 0 || ix >= s.w - 1 || iy >= s.h - 1) return 0;
    const u32* a = s.px + (i64)iy * s.stride + ix;
    const u32* b = a + s.stride;
    // Сплошная заливка и пустота встречаются чаще всего, смешивать там нечего.
    if (a[0] == a[1] && a[0] == b[0] && a[0] == b[1]) return a[0];
    u32 fx = (u32)(u >> 8) & 255, fy = (u32)(v >> 8) & 255;
    return lerp(lerp(a[0], a[1], fx), lerp(b[0], b[1], fx), fy);
}

void rotated(const Sprite& s, int cx, int cy, int radius, int axisX, int axisY, u32 turn, const Box& clip) {
    Box r;
    if (!s.px || !cut({ cx - radius - 1, cy - radius - 1, cx + radius + 2, cy + radius + 2 }, clip, r)) return;
    i64 sn = sinT(turn), cs = cosT(turn);
    i64 r2 = (i64)(radius + 1) * (radius + 1);
    for (int y = r.y0; y < r.y1; ++y) {
        u32* out = dstRow(y);
        i64 dy = y - cy, dx = r.x0 - cx;
        i64 u = cs * dx - sn * dy + axisX, v = sn * dx + cs * dy + axisY;
        for (int x = r.x0; x < r.x1; ++x, ++dx, u += cs, v += sn) {
            if (dx * dx + dy * dy > r2) continue;
            u32 c = sample(s, u, v);
            if (c >> 24) out[x] = over(c, out[x]);
        }
    }
}

int rotorX(const Rotor& r) { return r.cx + (int)((i64)r.travel * g_shown / FULL); }
u32 rotorTurn(const Rotor& r) {
    u32 ms = r.stepMs ? g_ms / (u32)r.stepMs * (u32)r.stepMs : g_ms;
    i64 roll = ((i64)r.travel * g_shown / 256) * r.turnPerPx / (FULL);   // пиксели 24.8 на долю 24.8
    return r.phase + (u32)((i64)r.speed * ms / 1000) - (u32)roll;
}
Box rotorBox(const Rotor& r) {
    int x = rotorX(r);
    return { hi(x - r.radius - 1, r.clipLeft), r.cy - r.radius - 1, x + r.radius + 2, r.cy + r.radius + 2 };
}

int headStep() { return lo(g_shown / (FULL / STEPS), STEPS); }
Box headBox() {
    if (!g_s.head.px || !g_s.headX) return {};
    int k = headStep(), x = g_s.headX[k], y = g_s.headY[k];
    if (!g_s.headTurn) return { x - g_s.headHotX, y - g_s.headHotY, x - g_s.headHotX + g_s.head.w, y - g_s.headHotY + g_s.head.h };
    int r = g_s.head.w / 2 + 2;
    return { x - r, y - r, x + r, y + r };
}

// Проявить штрихи до текущей доли загрузки. Они ложатся прямо в фон.
void revealInk() {
    if (!g_s.ink) return;
    u32 end = g_s.inkAt[headStep()];
    if (end <= g_inkDone) return;
    int x0 = g_s.w, y0 = g_s.h, x1 = 0, y1 = 0;
    for (u32 i = g_inkDone; i < end; ++i) {
        const Ink& p = g_s.ink[i];
        g_s.under[p.at] = over(p.color, g_s.under[p.at]);
        int y = (int)(p.at / (u32)g_s.underStride), x = (int)(p.at % (u32)g_s.underStride);
        x0 = lo(x0, x); y0 = lo(y0, y); x1 = hi(x1, x + 1); y1 = hi(y1, y + 1);
    }
    g_inkDone = end;
    addBox({ x0, y0, x1, y1 });
}

// Занавеси сияния: у каждого столбца свой нижний край и своя яркость.
void auroraWaves() {
    int h = g_s.aurora.box.y1 - g_s.aurora.box.y0;
    for (int i = 0; i <= AURORA_COLS; ++i) {
        u32 x = (u32)i * TURN / AURORA_COLS;
        for (int b = 0; b < 2; ++b) {
            u32 t = g_ms * (b ? 3 : 4);
            int e = sinT(x + t + (u32)b * 21000) * 5 + sinT(x * 2 - t * 2 + 9000) * 3 + sinT(x * 5 + t) ;
            g_wave[b * 2][i] = h * (b ? 58 : 76) / 100 + (int)((i64)e * h / (FULL * 60));
            int l = 130 + (sinT(x * 3 + t * 3 + (u32)b * 30000) * 60 >> 16) + (sinT(x * 11 - t * 5) * 38 >> 16) + (sinT(x * 23 + t * 7) * 24 >> 16);
            g_wave[b * 2 + 1][i] = hi(0, lo(255, l));
        }
    }
}

void drawAurora(const Box& clip) {
    const Aurora& a = g_s.aurora;
    Box r;
    if (!cut(a.box, clip, r)) return;
    int w = a.box.x1 - a.box.x0, h = a.box.y1 - a.box.y0;
    int tail = h * 68 / 100, foot = h * 7 / 100 + 1;
    for (int y = r.y0; y < r.y1; ++y) {
        u32* out = dstRow(y);
        int ry = y - a.box.y0;
        // Яркость в узлах, между ними по прямой. 8 бит дроби.
        int node[2][AURORA_COLS + 1];
        bool any = false;
        for (int b = 0; b < 2; ++b)
            for (int i = 0; i <= AURORA_COLS; ++i) {
                int up = g_wave[b * 2][i] - ry;      // насколько выше нижнего края
                int v = 0;
                if (up >= 0 && up < tail) { int k = 256 - up * 256 / tail; v = k * k / 256; }
                else if (up < 0 && up > -foot) v = 256 + up * 256 / foot;
                node[b][i] = v * g_wave[b * 2 + 1][i];
                any = any || node[b][i];
            }
        if (!any) continue;
        // Снизу зелёное, выше уходит в бирюзу и фиолет.
        int mixv = hi(0, lo(256, 256 - ry * 256 / (h * 7 / 10)));
        u32 colA = lerp(0x0028E08Cu, 0x008A4DFFu, (u32)mixv), colB = lerp(0x0018A8C8u, 0x00C040D0u, (u32)mixv);
        for (int i = 0; i < AURORA_COLS; ++i) {
            int xa = a.box.x0 + (int)((i64)w * i / AURORA_COLS), xb = a.box.x0 + (int)((i64)w * (i + 1) / AURORA_COLS);
            int s0 = hi(xa, r.x0), s1 = lo(xb, r.x1);
            if (s0 >= s1 || !(node[0][i] | node[0][i + 1] | node[1][i] | node[1][i + 1])) continue;
            int len = xb - xa;
            int da = (node[0][i + 1] - node[0][i]) / len, db = (node[1][i + 1] - node[1][i]) / len;
            int va = node[0][i] + da * (s0 - xa), vb = node[1][i] + db * (s0 - xa);
            for (int x = s0; x < s1; ++x, va += da, vb += db)
                out[x] = addLight(out[x], (lerp(0, colA, (u32)va >> 8) & 0xFFFFFFu) + ((lerp(0, colB, (u32)vb >> 8) >> 1) & 0x7F7F7Fu));
        }
    }
}

Box flapRowBox(int row) {
    const Flaps& f = g_s.flaps;
    int y = f.y + row * (f.ch + f.gapY);
    return { f.x, y, f.x + FLAP_COLS * (f.cw + f.gapX), y + f.ch };
}

// Пластинки, которым ещё листать, делают шаг.
void stepFlaps(int ms) {
    Flaps& f = g_s.flaps;
    g_flapMs += (u32)ms;
    int steps = (int)(g_flapMs / FLAP_MS);
    if (!steps) return;
    g_flapMs %= FLAP_MS;
    if (steps > 8) steps = 8;
    for (int r = 0; r < FLAP_ROWS; ++r) {
        bool moved = false;
        for (int c = 0; c < FLAP_COLS; ++c)
            for (int k = 0; k < steps && (f.now[r][c] != f.want[r][c] || f.phase[r][c]); ++k) {
                moved = true;
                if (++f.phase[r][c] < FLAP_PHASES) continue;
                f.phase[r][c] = 0;
                // Настоящее табло листает все знаки подряд, но так вышло бы долго: до
                // нужного остаётся не больше четырёх.
                int gap = (f.want[r][c] - f.now[r][c] + f.count) % f.count;
                f.now[r][c] = (u8)(gap > 4 ? (f.want[r][c] - 4 + f.count) % f.count : (f.now[r][c] + 1) % f.count);
            }
        if (moved) addBox(flapRowBox(r));
    }
}

void flapPart(int glyph, int from, int to, int x, int y, int top, int height, u32 shade, const Box& clip) {
    // Строки from..to картинки ложатся в полосу top..top+height экрана.
    const Flaps& f = g_s.flaps;
    Box r;
    if (height <= 0 || !cut({ x, y + top, x + f.cw, y + top + height }, clip, r)) return;
    for (int yy = r.y0; yy < r.y1; ++yy) {
        int sy = from + (yy - y - top) * (to - from) / height;
        const u32* src = f.glyphs.px + (i64)(glyph * f.ch + sy) * f.glyphs.stride - x;
        u32* out = dstRow(yy);
        for (int xx = r.x0; xx < r.x1; ++xx) {
            u32 c = src[xx];
            if (shade < 256) c = lerp(c & 0xFF000000u, c, shade);
            out[xx] = over(c, out[xx]);
        }
    }
}

void drawFlaps(const Box& clip) {
    const Flaps& f = g_s.flaps;
    int half = f.ch / 2;
    for (int r = 0; r < FLAP_ROWS; ++r) {
        Box rb;
        if (!cut(flapRowBox(r), clip, rb)) continue;
        int y = f.y + r * (f.ch + f.gapY);
        for (int c = 0; c < FLAP_COLS; ++c) {
            int x = f.x + c * (f.cw + f.gapX);
            if (x >= rb.x1 || x + f.cw <= rb.x0) continue;
            int now = f.now[r][c], ph = f.phase[r][c];
            if (!ph) { flapPart(now, 0, f.ch, x, y, 0, f.ch, 256, rb); continue; }
            int next = (now + 1) % f.count;
            flapPart(next, 0, half, x, y, 0, half, 256, rb);
            flapPart(now, half, f.ch, x, y, half, f.ch - half, 256, rb);
            // Падающая створка: сначала верх старого знака сжимается, потом растёт низ нового.
            if (ph == 1) flapPart(now, 0, half, x, y, half / 3, half - half / 3, 190, rb);
            else if (ph == 2) flapPart(next, half, f.ch, x, y, half, half / 3, 130, rb);
            else flapPart(next, half, f.ch, x, y, half, half * 4 / 5, 210, rb);
        }
    }
}

void drawEye(const Box& clip) {
    const Eye& e = g_s.eye;
    Box r;
    if (!cut({ e.x, e.y, e.x + e.lit.w, e.y + e.lit.h }, clip, r)) return;
    // Тень дышит и сужается, чем ближе конец настройки.
    int shut = 96 - (int)((i64)70 * g_shown / FULL) + (sinT(g_ms * 60) * 9 >> 16) + (sinT(g_ms * 141) * 6 >> 16);
    if (shut < 6) shut = 6;
    for (int y = r.y0; y < r.y1; ++y) {
        u32* out = dstRow(y);
        i64 row = (i64)(y - e.y) * e.lit.stride - e.x;
        for (int x = r.x0; x < r.x1; ++x) {
            int k = ((int)e.angle[row + x] - shut) * 24;
            out[x] = over(lerp(e.dark.px[row + x], e.lit.px[row + x], (u32)hi(0, lo(256, k))), out[x]);
        }
    }
}

void drawLamps(const Box& clip) {
    const Lamps& l = g_s.lamps;
    for (int r = 0; r < l.rows; ++r)
        for (int c = 0; c < l.cols; ++c) {
            u32 n = (u32)(r * 31 + c * 17 + 5);
            u32 tick = (g_ms + n * 53) / (140 + n * 37 % 260);
            u32 v = (tick * 1103515245u + n * 12345u) >> 16;
            if ((v & 7) < 4) continue;
            blit(l.on[(r + c * 2 + (int)(n % 5)) % 3], l.x + c * l.stepX, l.y + r * l.stepY, clip);
        }
}

Box lampsBox() {
    const Lamps& l = g_s.lamps;
    return { l.x, l.y, l.x + l.cols * l.stepX + l.on[0].w, l.y + l.rows * l.stepY + l.on[0].h };
}

bool pulseAt(const Pulse& p, u32 ms, int& x, int& y, u32& a) {
    if (g_shown < p.from) return false;
    u32 t = (ms + (u32)p.delay) % (u32)p.period;
    int k = (int)(t * 1024 / (u32)p.period);
    if (k > 700) return false;                       // пауза между пробегами
    k = k * 1024 / 700;
    x = p.x0 + (p.x1 - p.x0) * k / 1024;
    y = p.y0 + (p.y1 - p.y0) * k / 1024;
    int e = lo(k, 1024 - k);
    a = (u32)lo(256, e * 3);
    return true;
}

void drawPulses(const Box& clip) {
    const Pulses& q = g_s.pulses;
    for (int i = 0; i < q.n; ++i) {
        int x, y; u32 a;
        if (pulseAt(q.p[i], g_ms, x, y, a)) blit(q.s, x - q.s.w / 2, y - q.s.h / 2, clip, a);
    }
}

void pulseBoxes(u32 ms) {
    const Pulses& q = g_s.pulses;
    for (int i = 0; i < q.n; ++i) {
        int x, y; u32 a;
        if (pulseAt(q.p[i], ms, x, y, a))
            addBox({ x - q.s.w / 2, y - q.s.h / 2, x - q.s.w / 2 + q.s.w, y - q.s.h / 2 + q.s.h });
    }
}

// Всё, что попадает в прямоугольник: фон и потом движущееся, по порядку.
void render(const Box& clip) {
    for (int y = clip.y0; y < clip.y1; ++y) {
        u32* out = dstRow(y);
        const u32* in = underRow(y);
        for (int x = clip.x0; x < clip.x1; ++x) out[x] = in[x];
    }
    if (g_s.hasAurora) drawAurora(clip);
    if (g_s.hasLamps) drawLamps(clip);
    if (g_s.hasEye) drawEye(clip);
    if (g_s.hasFlaps) drawFlaps(clip);
    for (int i = 0; i < g_s.nrot; ++i) {
        const Rotor& r = g_s.rot[i];
        Box c = clip;
        c.x0 = hi(c.x0, r.clipLeft);
        rotated(r.s, rotorX(r), r.cy, r.radius, r.axisX, r.axisY, rotorTurn(r), c);
    }
    if (g_s.hasPulses) drawPulses(clip);
    if (g_s.head.px && g_s.headX) {
        int k = headStep();
        if (g_s.headTurn) rotated(g_s.head, g_s.headX[k], g_s.headY[k], g_s.head.w / 2, g_s.head.w << 15, g_s.head.h << 15, g_s.headTurn[k], clip);
        else blit(g_s.head, g_s.headX[k] - g_s.headHotX, g_s.headY[k] - g_s.headHotY, clip);
    }
}

void show(const Box& b) { fb::presentRect((u64)b.x0, (u64)b.y0, (u64)(b.x1 - b.x0), (u64)(b.y1 - b.y0)); }

// Полоса загрузки догоняет стадию плавно, а пока стадия идёт, чуть ползёт вперёд сама.
void advanceProgress(int ms) {
    constexpr int CREEP_PER_S = 900, CREEP_MAX = 3300, CATCH_MS = 260;
    g_creep = lo(g_creep + ms * CREEP_PER_S / 1000 + 1, CREEP_MAX);
    int goal = lo(FULL, g_target + (g_target >= FULL ? 0 : g_creep));
    if (goal <= g_shown) return;
    int step = (int)((i64)(goal - g_shown) * lo(ms, CATCH_MS) / CATCH_MS) + 1;
    g_shown = lo(goal, g_shown + step);
}

// Начать кадр: сдвинуть время и собрать список того, что перерисовать.
void advance(int ms) {
    g_nbox = g_curBox = 0; g_curRow = 0;
    if (g_s.hasPulses) pulseBoxes(g_ms);
    g_ms += (u32)ms;
    advanceProgress(ms);
    revealInk();
    if (g_s.hasAurora) { auroraWaves(); addBox(g_s.aurora.box); }
    if (g_s.hasLamps) addBox(lampsBox());
    if (g_s.hasEye) addBox({ g_s.eye.x, g_s.eye.y, g_s.eye.x + g_s.eye.lit.w, g_s.eye.y + g_s.eye.lit.h });
    if (g_s.hasFlaps) stepFlaps(ms);
    if (g_s.hasPulses) pulseBoxes(g_ms);
    for (int i = 0; i < g_s.nrot; ++i) {
        Box b = rotorBox(g_s.rot[i]);
        Box& o = g_oldRot[i];
        if (g_s.rot[i].travel && o.x1) b = { lo(b.x0, o.x0), lo(b.y0, o.y0), hi(b.x1, o.x1), hi(b.y1, o.y1) };
        addBox(b);
        o = rotorBox(g_s.rot[i]);
    }
    if (g_s.head.px && g_s.headX) {
        addBox(g_oldHead);
        g_oldHead = headBox();
        addBox(g_oldHead);
    }
}

// Следующая полоса кадра. false - кадр готов.
bool strip() {
    if (g_curBox >= g_nbox) return false;
    const Box& b = g_box[g_curBox];
    int rows = hi(1, STRIP_PIXELS / (b.x1 - b.x0));
    int y0 = b.y0 + g_curRow, y1 = lo(b.y1, y0 + rows);
    Box part{ b.x0, y0, b.x1, y1 };
    render(part);
    show(part);
    g_curRow += rows;
    if (y1 >= b.y1) { ++g_curBox; g_curRow = 0; }
    return g_curBox < g_nbox;
}

// После wm::init кадр выводится через SSE, а прерывание регистры XMM не сохраняет.
struct KeepSse {
    alignas(16) u8 area[512];
    KeepSse() { asm volatile("fxsave %0" : "=m"(area)); }
    ~KeepSse() { asm volatile("fxrstor %0" :: "m"(area)); }
};

void onTick(u64 now) {
    u64 t0 = rdtsc();
    if (g_lastTsc) { u64 d = t0 - g_lastTsc; if (!g_tickTsc || d < g_tickTsc) g_tickTsc = d; }
    g_lastTsc = t0;
    if (!g_running || g_held || !g_active) return;
    if (g_curBox >= g_nbox) {
        if (!g_lastFrame) g_lastFrame = now;
        int ms = (int)(now - g_lastFrame);
        if (ms < FRAME_MS) return;
        g_lastFrame = now;
        advance(ms > 200 ? 200 : ms);
    }
    KeepSse sse;
    // Не больше двух пятых тика: остальное загрузке.
    u64 budget = g_tickTsc * 2 / 5;
    while (strip()) if (rdtsc() - t0 > budget) break;
}
}

void set(const Scene& scene, bool keep) {
    gear::init();
    Flaps old = g_s.flaps;
    bool flaps = keep && g_s.hasFlaps && scene.hasFlaps;
    g_active = false;
    g_s = scene;
    if (flaps)
        for (int r = 0; r < FLAP_ROWS; ++r)
            for (int c = 0; c < FLAP_COLS; ++c) { g_s.flaps.now[r][c] = old.now[r][c]; g_s.flaps.want[r][c] = old.want[r][c]; }
    if (!keep) { g_ms = 0; g_shown = g_target = g_creep = 0; }
    g_inkDone = 0;
    g_nbox = g_curBox = g_curRow = 0;
    // Первый показ рисует всё на текущих местах: их же и стирать следующему кадру.
    g_oldHead = headBox();
    for (int i = 0; i < MAX_ROTORS; ++i) g_oldRot[i] = i < g_s.nrot ? rotorBox(g_s.rot[i]) : Box{};
    g_active = true;
    revealInk();
    if (g_s.hasAurora) auroraWaves();
    g_nbox = 0;
}

void clear() { g_active = false; g_s = Scene{}; }
bool active() { return g_active; }

void percent(int value) {
    int t = hi(0, lo(100, value)) * (FULL / 100) + (value >= 100 ? FULL % 100 : 0);
    if (t <= g_target) return;
    g_target = t;
    g_creep = 0;
}

void flapText(int row, const u8* glyphs, int n) {
    if (row < 0 || row >= FLAP_ROWS) return;
    for (int c = 0; c < FLAP_COLS; ++c) g_s.flaps.want[row][c] = c < n ? glyphs[c] : 0;
}

void start() {
    g_lastFrame = 0; g_lastTsc = 0;
    g_running = true;
    pit::setHook(onTick);
}
void stop() { g_running = false; pit::setHook(nullptr); }
void hold(bool on) { g_held = g_held + (on ? 1 : -1); }

void frame(int ms) {
    if (!g_active) return;
    while (g_curBox < g_nbox) strip();      // дорисовать начатый таймером
    advance(ms);
    while (strip()) {}
}

void refresh(Box b) {
    Box r;
    if (!g_active || !cut(b, screenBox(), r)) return;
    render(r);
    show(r);
}
}
