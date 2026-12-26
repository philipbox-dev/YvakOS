// ЫвакОС - процессорный бэкенд кадра: быстрые пути (копирование строк, SSE2, заливка тени)
// обязаны рисовать ровно то же, что формула, посчитанная для каждой точки отдельно.
#include <cassert>
#include <cstdio>
#include <cstdlib>
#include <vector>
#include "ui/backend_cpu.hpp"
#include "ui/blit.hpp"
#include "ui/liquid.hpp"

using namespace yvak;
using namespace yvak::ui;

constexpr int W = 160, H = 120;

struct Buf {
    std::vector<u32> px;
    Surface s;
    Buf(int w, int h) : px((size_t)w * h) { s.px = px.data(); s.w = w; s.h = h; s.stride = w; }
};

static u32 premulRandom(bool opaque) {
    u32 a = opaque ? 255 : rand() % 5 == 0 ? 0 : rand() % 3 == 0 ? 255 : rand() & 255;
    u32 r = (rand() & 255) * a / 255, g = (rand() & 255) * a / 255, b = (rand() & 255) * a / 255;
    return (a << 24) | (r << 16) | (g << 8) | b;
}

static u32 lerpRef(u32 a, u32 b, u32 t) {
    u32 out = 0;
    for (int sh = 0; sh < 32; sh += 8) {
        u32 ca = (a >> sh) & 255, cb = (b >> sh) & 255;
        out |= (((ca * (256 - t) + cb * t) >> 8) & 255) << sh;
    }
    return out;
}

// Покрытие скругления в точке слоя: 255 вне углов.
static u32 coverage(const Layer& l, int x, int y) {
    const u8* ct = cpu::cornerTable(l.radius);
    if (!ct) return 255;
    int r = l.radius, sx = x - l.frame.x, sy = y - l.frame.y;
    bool cx = sx < r || sx >= l.frame.w - r, cy = sy < r || sy >= l.frame.h - r;
    if (!cx || !cy) return 255;
    int ix = sx < r ? sx : l.frame.w - 1 - sx, iy = sy < r ? sy : l.frame.h - 1 - sy;
    return ct[iy * LAYER_MAX_RADIUS + ix];
}

// Окно чужой плотности: ближайшая точка, без углов. 0 - точки нет.
static u32 foreignSource(const LayerTarget& t, const Layer& l, int x, int y) {
    const Surface& s = *l.surf;
    int sx = (x - l.frame.x) * s.scale / t.k, sy = (y - l.frame.y) * s.scale / t.k;
    if (sx < 0 || sy < 0 || sx >= s.w || sy >= s.h) return 0;
    return s.row(sy)[sx];
}

// Окно в лампе: строка экрана берёт строку окна и растягивает её между краями.
static u32 warpSource(const LayerTarget& t, const Layer& l, int x, int y) {
    const Warp& wp = *l.warp;
    const Surface& s = *l.surf;
    int ly = y / t.k + t.logical.y - wp.bounds.y;
    if (ly < 0 || ly >= wp.count || wp.rows[ly].src < 0) return 0;
    const WarpRow& r = wp.rows[ly];
    int sy = r.src * s.scale + (y % t.k) * s.scale / t.k;
    int px0 = (r.x0 - t.logical.x) * t.k, px1 = (r.x1 - t.logical.x) * t.k;
    if (sy >= s.h || x < px0 || x >= px1) return 0;
    return s.row(sy)[(int)((i64)(x - px0) * s.w / (px1 - px0))];
}

static void reference(const LayerTarget& t, const Layer* ls, int n, std::vector<u32>& out) {
    for (int i = 0; i < n; ++i) {
        const Layer& l = ls[i];
        for (int y = l.clip.y; y < l.clip.bottom(); ++y)
            for (int x = l.clip.x; x < l.clip.right(); ++x) {
                u32& d = out[(size_t)y * W + x];
                if (l.kind == LAYER_WALL) { d = t.hasWall ? t.wall.row(y)[x] : l.color; continue; }
                if (l.kind == LAYER_WARP || (l.kind == LAYER_WINDOW && l.surf->scale != t.k)) {
                    u32 s = l.kind == LAYER_WARP ? warpSource(t, l, x, y) : foreignSource(t, l, x, y);
                    if (!s) continue;
                    u32 under = l.kind == LAYER_WINDOW && l.material && t.hasMica ? t.mica.row(y)[x] : d;
                    u32 o = (s >> 24) == 255 ? s : over(under | blit::OPAQUE, s);
                    if (l.opacity != 255) o = lerpRef(d, o, l.opacity + (l.opacity >> 7));
                    d = o | blit::OPAQUE;
                    continue;
                }
                u32 cov = coverage(l, x, y);
                if (!cov) continue;
                if (l.kind == LAYER_SHADOW) {
                    d = over(d | blit::OPAQUE, cov == 255 ? l.color : scalePx(l.color, cov + (cov >> 7))) | blit::OPAQUE;
                    continue;
                }
                u32 s = l.surf->row(y - l.frame.y)[x - l.frame.x];
                if (!s) continue;
                u32 under = l.material && t.hasMica ? t.mica.row(y)[x] : d;
                u32 o = (s >> 24) == 255 ? s : over(under | blit::OPAQUE, s);
                u32 k = cov * l.opacity;
                if (k < 255 * 255) {
                    k = (k + 127) / 255;
                    o = lerpRef(d, o, k + (k >> 7));
                }
                d = o | blit::OPAQUE;
            }
    }
}

static Rect randomRect(int maxW, int maxH) {
    int w = 1 + rand() % maxW, h = 1 + rand() % maxH;
    return Rect(rand() % (W - 1) - w / 3, rand() % (H - 1) - h / 3, w, h);
}

// Таблица деформации на весь монитор: случайные строки окна и края в логических точках.
struct WarpScene {
    std::vector<WarpRow> rows;
    Warp warp;
    WarpScene(const LayerTarget& t, Rect fr) : rows(H) {
        int srcH = imax(1, fr.h / t.k);
        warp.bounds = t.logical;
        warp.rows = rows.data();
        warp.cap = warp.count = t.logical.h;
        for (int i = 0; i < warp.count; ++i) {
            WarpRow& r = rows[i];
            if (rand() % 4 == 0) continue;
            r.src = rand() % srcH;
            r.x0 = t.logical.x + rand() % t.logical.w - 10;
            r.x1 = r.x0 + rand() % 60 - 5;
        }
    }
};

static void randomScenesMatchReference() {
    Buf wall(W, H), mica(W, H), back(W, H);
    std::vector<Buf*> surfs;
    std::vector<WarpScene*> warps;
    for (int round = 0; round < 400; ++round) {
        for (auto& p : wall.px) p = premulRandom(true);
        for (auto& p : mica.px) p = premulRandom(true);
        LayerTarget t;
        t.back = back.s; t.wall = wall.s; t.mica = mica.s;
        t.hasWall = rand() & 1; t.hasMica = rand() & 1;
        t.k = 1 + rand() % 2;
        t.logical = Rect(rand() % 50, rand() % 50, W / t.k, H / t.k);
        Layer ls[24];
        int n = 0;
        ls[n].kind = LAYER_WALL; ls[n].clip = Rect(0, 0, W, H); ls[n].color = premulRandom(true); ++n;
        while (n < 24) {
            Rect fr = randomRect(100, 80).intersect(Rect(-20, -20, W + 40, H + 40));
            if (fr.empty()) continue;
            Layer l;
            l.frame = fr;
            l.clip = fr.intersect(randomRect(W, H)).intersect(Rect(0, 0, W, H));
            if (l.clip.empty()) continue;
            int maxR = imin(LAYER_MAX_RADIUS, imin(fr.w, fr.h) / 2);
            l.radius = rand() % 3 == 0 ? 0 : rand() % (maxR + 1);
            l.opacity = rand() % 2 ? 255 : rand() & 255;
            if (rand() % 3 == 0) {
                l.kind = LAYER_SHADOW;
                l.color = scalePx(0xFF000000u | (rand() & 0xFFFFFF), 1 + rand() % 256);
            } else {
                auto* b = new Buf(fr.w, fr.h);
                surfs.push_back(b);
                l.opaque = rand() % 3 == 0;
                for (auto& p : b->px) p = premulRandom(l.opaque);
                l.kind = LAYER_WINDOW;
                l.surf = &b->s;
                l.material = rand() & 1;
                int kind = rand() % 4;
                if (kind == 0) {
                    b->s.scale = t.k == 1 ? 2 : 1;      // окно заехало с соседнего монитора
                } else if (kind == 1) {
                    b->s.scale = t.k;                   // лампа: строки по таблице
                    auto* w = new WarpScene(t, fr);
                    warps.push_back(w);
                    l.kind = LAYER_WARP;
                    l.warp = &w->warp;
                    l.clip = Rect(0, 0, W, H).intersect(randomRect(W, H));
                } else {
                    b->s.scale = t.k;
                }
            }
            ls[n++] = l;
        }
        std::vector<u32> want(back.px.size());
        for (auto& p : back.px) p = 0xDEADBEEF;
        for (auto& p : want) p = 0xDEADBEEF;
        cpu::run(t, ls, n);
        reference(t, ls, n, want);
        for (size_t i = 0; i < want.size(); ++i) {
            if (back.px[i] == want[i]) continue;
            printf("кадр %d, точка %zu,%zu: %08x вместо %08x\n", round, i % W, i / W, back.px[i], want[i]);
            assert(false);
        }
        for (auto* b : surfs) delete b;
        surfs.clear();
        for (auto* w : warps) delete w;
        warps.clear();
    }
}

// Список при переполнении сбрасывает уже накопленное и продолжает: порядок слоёв сохраняется.
struct Recorder {
    std::vector<int>* got;
    void operator()(const Layer* l, int n) const { for (int i = 0; i < n; ++i) got->push_back(l[i].radius); }
};

static void listKeepsOrderWhenFull() {
    std::vector<int> got;
    LayerList<4, Recorder> list;
    list.sink.got = &got;
    for (int i = 0; i < 11; ++i) {
        Layer l;
        l.clip = i == 5 ? Rect() : Rect(0, 0, 1, 1);   // пустой слой выкидывается
        l.radius = i;
        list.add(l);
    }
    list.flush();
    list.flush();   // второй раз ничего не шлёт
    std::vector<int> want = {0, 1, 2, 3, 4, 6, 7, 8, 9, 10};
    assert(got == want);
}

// Стекло: ровный фон в середине не меняется, у кромки линия под стеклом сдвигается,
// и две полосы подряд дают ту же картинку, что один большой кусок.
static void glassKeepsFlatAndBendsEdge() {
    constexpr int W = 256, H = 128;
    liquid::Look look; look.saturation = 256; look.rim = 0; look.streaks = false;
    auto draw = [&](Rect win, int stripe, bool ramp) {
        Buf out(W, H);
        for (int y = win.y; y < win.bottom(); y += stripe) {
            Rect part = Rect(win.x, y, win.w, stripe).intersect(win);
            liquid::Pane pane;
            pane.area = liquid::paneArea(part, Rect(0, 0, W, H), 1);
            pane.cell = liquid::CELL;
            Buf raw(W, H);
            for (int yy = 0; yy < H; ++yy) for (int x = 0; x < W; ++x)
                raw.s.row(yy)[x] = 0xFF000000u | (ramp ? (u32)(x * 0x010101) : 0x406080u);
            pane.raw = raw.s; pane.raw.owned = false;
            std::vector<u32> low(2 * liquid::lowSize(pane.area, 1));
            pane.low = low.data(); pane.tmp = low.data() + low.size() / 2;
            liquid::prepare(pane, look);
            for (int yy = part.y; yy < part.bottom(); ++yy) for (int x = part.x; x < part.right(); ++x)
                out.s.row(yy)[x] = liquid::shade(pane, look, win, 8, 1, x, yy);
            pane.raw.px = nullptr;
        }
        return out.px;
    };
    Rect win(40, 20, 160, 90);
    auto near = [](u32 a, u32 b, int d) { for (int s = 0; s < 24; s += 8) if (std::abs((int)(a >> s & 255) - (int)(b >> s & 255)) > d) return false; return true; };
    auto flat = draw(win, 90, false);
    assert(near(flat[64 * W + 120], 0xFF406080u, 2));
    auto whole = draw(win, 90, true), cut = draw(win, 16, true);
    for (size_t i = 0; i < whole.size(); ++i) assert(near(whole[i], cut[i], 1));
    u32 edge = whole[64 * W + 42];
    assert(!near(edge, 0xFF000000u | 42 * 0x010101, 1));     // кромка гнёт
    assert((edge & 255) != ((edge >> 16) & 255));            // и разводит цвета
}

static void softShadowSameInPieces() {
    constexpr int W = 200, H = 160;
    auto draw = [&](int step) {
        Buf out(W, H);
        for (auto& p : out.px) p = 0xFFFFFFFFu;
        LayerTarget t = {};
        t.back = out.s; t.back.owned = false;
        t.logical = Rect(0, 0, W, H); t.k = 1;
        for (int x = 0; x < W; x += step) {
            Layer l;
            l.kind = LAYER_SHADOW; l.clip = Rect(x, 0, step, H).intersect(Rect(0, 0, W, H));
            l.frame = Rect(50, 40, 100, 70); l.radius = 8; l.soft = 24; l.color = 0x80000000u;
            cpu::run(t, &l, 1);
        }
        t.back.px = nullptr;
        return out.px;
    };
    auto a = draw(W);
    assert(a == draw(37));
    assert((a[75 * W + 100] & 255) < 160 && (a[75 * W + 45] & 255) > (a[75 * W + 55] & 255) && a[0] == 0xFFFFFFFFu);
}

int main() {
    glassKeepsFlatAndBendsEdge();
    softShadowSameInPieces();
    srand(7);
    listKeepsOrderWhenFull();
    randomScenesMatchReference();
    printf("бэкенд: ok\n");
    return 0;
}
