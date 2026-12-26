// ЫвакОС - масштаб кадра по строкам: сверка с точным билинейным масштабом, края, SSE.
#include <cassert>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <vector>
#include "lib/scale_row.hpp"

using namespace yvak;
using namespace yvak::scale;

static int chan(u32 p, int sh) { return (int)((p >> sh) & 255); }

// Точный билинейный масштаб в плавающей точке, теми же центрами точек.
static u32 reference(const std::vector<u32>& img, int w, int h, int outW, int outH, int u, int v) {
    double fx = (u + 0.5) * w / outW - 0.5, fy = (v + 0.5) * h / outH - 0.5;
    fx = fx < 0 ? 0 : fx > w - 1 ? w - 1 : fx;
    fy = fy < 0 ? 0 : fy > h - 1 ? h - 1 : fy;
    int x0 = (int)fx, y0 = (int)fy, x1 = x0 + 1 < w ? x0 + 1 : x0, y1 = y0 + 1 < h ? y0 + 1 : y0;
    double tx = fx - x0, ty = fy - y0;
    u32 r = 0;
    for (int sh = 0; sh <= 16; sh += 8) {
        double top = chan(img[y0 * w + x0], sh) * (1 - tx) + chan(img[y0 * w + x1], sh) * tx;
        double bot = chan(img[y1 * w + x0], sh) * (1 - tx) + chan(img[y1 * w + x1], sh) * tx;
        r |= (u32)std::lround(top * (1 - ty) + bot * ty) << sh;
    }
    return r;
}

static void scaleImage(const std::vector<u32>& img, int w, int h, int outW, int outH, std::vector<u32>& out) {
    std::vector<u32> tab(outW), tmp(w);
    buildColumns(tab.data(), outW, w);
    out.assign((size_t)outW * outH, 0);
    for (int v = 0; v < outH; ++v) {
        int sy; u32 ty;
        rowOf(v, outH, h, sy, ty);
        const u32* row = &img[(size_t)sy * w];
        if (ty) { lerpRows(tmp.data(), row, &img[(size_t)(sy + 1) * w], ty, w); row = tmp.data(); }
        scaleColumns(&out[(size_t)v * outW], row, 0, tab.data(), outW);
    }
}

static void matchesReference(int w, int h, int outW, int outH) {
    std::vector<u32> img((size_t)w * h);
    srand(w * 31 + outW);
    for (u32& p : img) p = (u32)rand() & 0xFFFFFF;
    std::vector<u32> out;
    scaleImage(img, w, h, outW, outH, out);
    int worst = 0;
    for (int v = 0; v < outH; ++v)
        for (int u = 0; u < outW; ++u) {
            u32 a = out[(size_t)v * outW + u], b = reference(img, w, h, outW, outH, u, v);
            for (int sh = 0; sh <= 16; sh += 8) worst = std::max(worst, std::abs(chan(a, sh) - chan(b, sh)));
        }
    printf("  %dx%d -> %dx%d: расхождение до %d\n", w, h, outW, outH, worst);
    assert(worst <= 3);
}

static void sameSizeIsCopy() {
    std::vector<u32> img(64 * 8);
    for (size_t i = 0; i < img.size(); ++i) img[i] = (u32)(i * 2654435761u) & 0xFFFFFF;
    std::vector<u32> out;
    scaleImage(img, 64, 8, 64, 8, out);
    for (size_t i = 0; i < img.size(); ++i) assert(out[i] == img[i]);
}

static void columnsStayInsideRow() {
    std::vector<u32> tab(37);
    buildColumns(tab.data(), 37, 5);
    for (u32 e : tab) assert((int)(e >> 9) <= 3);   // соседка справа - не дальше 4
    buildColumns(tab.data(), 3, 2000);
    for (int i = 0; i < 3; ++i) assert((int)(tab[i] >> 9) <= 1998);
}

static void lerpMatchesScalar() {
    u32 a[13], b[13], o[13];
    for (int i = 0; i < 13; ++i) { a[i] = 0xFF00FF00u ^ (u32)(i * 0x010203); b[i] = 0x00FFFF10u + (u32)i * 7; }
    for (u32 t : {0u, 1u, 128u, 255u}) {
        lerpRows(o, a, b, t, 13);
        for (int i = 0; i < 13; ++i) assert((o[i] & 0xFFFFFF) == (mix(a[i], b[i], t) & 0xFFFFFF));
    }
}

static void chunkMatchesScalar() {
    const int w = 300, outW = 190;
    std::vector<u32> r0(w), r1(w), tab(outW), a(outW), b(outW), mixed(w);
    for (int i = 0; i < w; ++i) { r0[i] = (u32)rand() & 0xFFFFFF; r1[i] = (u32)rand() & 0xFFFFFF; }
    buildColumns(tab.data(), outW, w);
    for (u32 ty : {0u, 77u, 200u}) {
        for (int u = 0; u < outW; u += 50) {
            int k = outW - u < 50 ? outW - u : 50;
            scaleChunk(a.data() + u, r0.data(), r1.data(), ty, tab.data() + u, k, mixed.data());
            scaleChunkScalar(b.data() + u, r0.data(), r1.data(), ty, tab.data() + u, k);
        }
        for (int u = 0; u < outW; ++u)
            for (int sh = 0; sh <= 16; sh += 8) assert(std::abs(chan(a[u], sh) - chan(b[u], sh)) <= 1);
    }
}

// SSE-горизонталь обязана совпадать со скалярной до бита: обе режут дробь одинаково.
static void columnsMatchScalar() {
    const int w = 4388, outW = 3840;
    std::vector<u32> row(w + 1), tab(outW), a(outW), b(outW);
    for (u32& p : row) p = (u32)rand() & 0xFFFFFF;
    buildColumns(tab.data(), outW, w);
    for (int base : {0, 7}) {
        int off = base ? (int)(tab[base] >> 9) : 0;
        scaleColumns(a.data() + base, row.data() + off, off, tab.data() + base, outW - base - 3);
        scaleColumnsScalar(b.data() + base, row.data() + off, off, tab.data() + base, outW - base - 3);
        for (int u = base; u < outW - 3; ++u) assert(a[u] == b[u]);
    }
}

int main() {
    columnsMatchScalar();
    chunkMatchesScalar();
    sameSizeIsCopy();
    columnsStayInsideRow();
    lerpMatchesScalar();
    matchesReference(400, 225, 250, 140);     // 160%: BenQ 2048x1152@2 -> 2560x1440
    matchesReference(439, 292, 384, 256);     // 175%: MateView
    matchesReference(100, 60, 157, 93);       // увеличение
    puts("test_scale_row: ok");
    return 0;
}
