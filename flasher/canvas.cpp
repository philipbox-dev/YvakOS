#include "canvas.hpp"
#include <algorithm>
#include <cmath>
#include <cstring>

namespace {
const uint8_t ATLAS[] = {
#embed "atlas.bin"
};
#pragma pack(push, 1)
struct Record { uint16_t scale; uint8_t face, pad; uint32_t code; uint16_t w, h; int16_t x, y; uint32_t adv, at; };
#pragma pack(pop)

std::vector<uint32_t> decode(const std::string& s) {
    std::vector<uint32_t> v;
    for (size_t i = 0; i < s.size();) {
        uint8_t c = uint8_t(s[i]);
        int n = c < 0x80 ? 1 : c >> 5 == 6 ? 2 : c >> 4 == 14 ? 3 : c >> 3 == 30 ? 4 : 1;
        uint32_t cp = n == 1 ? c : c & (0xFF >> (n + 1));
        for (int k = 1; k < n && i + k < s.size(); ++k) cp = cp << 6 | (uint8_t(s[i + k]) & 0x3F);
        v.push_back(cp); i += size_t(n);
    }
    return v;
}
}

int Canvas::nearestScale(int p) { return p >= 190 ? 200 : p >= 145 ? 150 : p >= 120 ? 125 : 100; }

Canvas::Canvas(int w, int h, int sc) : scale(sc), width(w * sc / 100), height(h * sc / 100), px(size_t(width) * size_t(height)) {
    unclip();
    uint32_t n;
    memcpy(&n, ATLAS, 4);
    const uint8_t* data = ATLAS + 4 + n * sizeof(Record);
    for (uint32_t i = 0; i < n; ++i) {
        Record r;
        memcpy(&r, ATLAS + 4 + i * sizeof r, sizeof r);
        if (r.scale != sc) continue;
        glyphs[r.face].push_back({ r.w, r.h, r.x, r.y, int(r.adv), data + r.at });
        codes[r.face].push_back(r.code);
    }
}
void Canvas::clear(uint32_t c) { std::fill(px.begin(), px.end(), c); }
void Canvas::clip(Rect r) { cx0 = std::max(0, s(r.x)); cy0 = std::max(0, s(r.y)); cx1 = std::min(width, s(r.right())); cy1 = std::min(height, s(r.bottom())); }
void Canvas::unclip() { cx0 = cy0 = 0; cx1 = width; cy1 = height; }

void Canvas::blend(int x, int y, uint32_t c, int a) {
    if (x < cx0 || y < cy0 || x >= cx1 || y >= cy1 || a <= 0) return;
    uint32_t& d = px[size_t(y) * size_t(width) + size_t(x)];
    if (a >= 255) { d = c; return; }
    auto mix = [&](int sh) { int from = d >> sh & 255, to = c >> sh & 255; return uint32_t(from + (to - from) * a / 255) << sh; };
    d = mix(16) | mix(8) | mix(0);
}

void Canvas::fill(Rect r, int radius, uint32_t c, int alpha) {
    int x0 = s(r.x), y0 = s(r.y), x1 = s(r.right()), y1 = s(r.bottom());
    float rad = std::min(float(radius * scale) / 100.f, float(std::min(x1 - x0, y1 - y0)) / 2);
    for (int y = std::max(y0, cy0); y < std::min(y1, cy1); ++y)
        for (int x = std::max(x0, cx0); x < std::min(x1, cx1); ++x) {
            float fx = float(x) + .5f, fy = float(y) + .5f;
            float dx = std::max({ float(x0) + rad - fx, fx - float(x1) + rad, 0.f }), dy = std::max({ float(y0) + rad - fy, fy - float(y1) + rad, 0.f });
            float cover = dx > 0 && dy > 0 ? std::clamp(rad - std::hypot(dx, dy) + .5f, 0.f, 1.f) : 1.f;
            blend(x, y, c, int(cover * float(alpha)));
        }
}
void Canvas::frame(Rect r, int radius, uint32_t f, uint32_t line, int thick) { fill(r, radius, line); fill(r.in(thick), std::max(0, radius - thick), f); }

const Canvas::Glyph* Canvas::glyph(Face f, uint32_t cp) const {
    for (size_t i = 0; i < codes[f].size(); ++i) if (codes[f][i] == cp) return &glyphs[f][i];
    return nullptr;
}
void Canvas::draw(const Glyph& g, int x, int y, uint32_t c) {
    for (int j = 0; j < g.h; ++j) for (int i = 0; i < g.w; ++i) blend(x + g.x + i, y + g.y + j, c, g.px[j * g.w + i]);
}
int Canvas::run(int x, int y, const std::vector<uint32_t>& t, Face f, uint32_t c, bool paint) {
    int pen = 0;
    for (uint32_t cp : t) {
        if (cp == 0) continue;
        if (cp == 0xA0) cp = ' ';
        const Glyph* g = glyph(f, cp);
        if (!g && !(g = glyph(f, '?'))) continue;
        if (paint) draw(*g, x + (pen + 32) / 64, y, c);
        pen += g->adv;
    }
    return (pen + 63) / 64;
}
int Canvas::measure(const std::string& t, Face f) { return run(0, 0, decode(t), f, 0, false) * 100 / scale; }
int Canvas::text(int x, int y, const std::string& t, Face f, uint32_t c, int maxW) {
    auto v = decode(t);
    if (maxW && run(0, 0, v, f, 0, false) > s(maxW)) {
        while (!v.empty()) {
            v.back() = 0x2026;
            if (run(0, 0, v, f, 0, false) <= s(maxW)) break;
            v.pop_back();
        }
    }
    return run(s(x), s(y), v, f, c, true) * 100 / scale;
}
void Canvas::textIn(Rect r, const std::string& t, Face f, uint32_t c, int align) {
    int w = std::min(measure(t, f), r.w), h = glyph(f, 0)->y * 100 / scale;
    text(align == 1 ? r.x + (r.w - w) / 2 : align == 2 ? r.right() - w : r.x, r.y + (r.h - h) / 2, t, f, c, r.w);
}
int Canvas::wrap(Rect r, const std::string& t, Face f, uint32_t c, int lineH) {
    int y = r.y;
    std::string line;
    auto flush = [&] { if (!line.empty()) text(r.x, y, line, f, c); line.clear(); y += lineH; };
    for (size_t i = 0; i <= t.size();) {
        size_t e = t.find_first_of(" \n", i);
        if (e == std::string::npos) e = t.size();
        std::string w = t.substr(i, e - i), next = line.empty() ? w : line + " " + w;
        if (!line.empty() && measure(next, f) > r.w) { flush(); next = w; }
        line = next;
        if (e >= t.size()) break;
        if (t[e] == '\n') flush();
        i = e + 1;
    }
    flush();
    return y - r.y;
}
void Canvas::icon(Rect r, Icon i, bool big, uint32_t c) {
    const Glyph* g = glyph(big ? F_ICON_BIG : F_ICON, uint32_t(i));
    draw(*g, s(r.x) + (s(r.w) - g->w) / 2, s(r.y) + (s(r.h) - g->h) / 2, c);
}
