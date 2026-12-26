// ЫвакОС - разбор картинок.

#include "image.hpp"
#include "../lib/string.h"

namespace yvak::ui {
bool pngOrBmpSize(const u8* d, u64 n, int& w, int& h);
bool decodePngOrBmp(const u8* d, u64 n, Surface& out);
bool jpegSize(const u8* d, u64 n, int& w, int& h);
bool decodeJpeg(const u8* d, u64 n, Surface& out);
bool gifSize(const u8* d, u64 n, int& w, int& h);
bool decodeGif(const u8* d, u64 n, Surface& out);
bool isWebp(const u8* d, u64 n);
bool webpSize(const u8* d, u64 n, int& w, int& h);
bool decodeWebp(const u8* d, u64 n, Surface& out);

namespace {
inline u32 rd32be(const u8* p) { return ((u32)p[0] << 24) | ((u32)p[1] << 16) | ((u32)p[2] << 8) | p[3]; }
inline u32 pack(u32 r, u32 g, u32 b, u32 a) { return premul((a << 24) | (r << 16) | (g << 8) | b); }
}

bool isImageData(const u8* d, u64 n) {
    if (n >= 14 && d[0] == 'q' && d[1] == 'o' && d[2] == 'i' && d[3] == 'f') return true;
    if (n >= 8 && d[0] == 'Y' && d[1] == 'K' && d[2] == 'T' && d[3] == '2') return true;
    if (isWebp(d, n)) return true;
    int w, h;
    if (n >= 3 && d[0] == 0xFF && d[1] == 0xD8) return jpegSize(d, n, w, h);
    if (n >= 13 && d[0] == 'G' && d[1] == 'I' && d[2] == 'F') return gifSize(d, n, w, h);
    return pngOrBmpSize(d, n, w, h);
}

bool imageSize(const u8* d, u64 n, int& w, int& h) {
    if (n >= 14 && d[0] == 'q' && d[1] == 'o' && d[2] == 'i' && d[3] == 'f') {
        w = (int)rd32be(d + 4); h = (int)rd32be(d + 8); return w > 0 && h > 0;
    }
    if (n >= 8 && d[0] == 'Y' && d[1] == 'K' && d[2] == 'T' && d[3] == '2') {
        w = d[4] | (d[5] << 8); h = d[6] | (d[7] << 8); return w > 0 && h > 0;
    }
    if (isWebp(d, n)) return webpSize(d, n, w, h);
    if (n >= 3 && d[0] == 0xFF && d[1] == 0xD8) return jpegSize(d, n, w, h);
    if (n >= 13 && d[0] == 'G' && d[1] == 'I' && d[2] == 'F') return gifSize(d, n, w, h);
    return pngOrBmpSize(d, n, w, h);
}

bool decodeImage(const u8* d, u64 n, Surface& out) {
    if (n >= 13 && d[0] == 'G' && d[1] == 'I' && d[2] == 'F') return decodeGif(d, n, out);
    if (isWebp(d, n)) return decodeWebp(d, n, out);
    if (n >= 2 && ((d[0] == 137 && d[1] == 'P') || (d[0] == 'B' && d[1] == 'M'))) return decodePngOrBmp(d, n, out);
    int w, h;
    if (!imageSize(d, n, w, h)) return false;
    if (w > 8192 || h > 8192) return false;
    if (d[0] == 0xFF) return decodeJpeg(d, n, out);
    if (d[0] == 'Y') {
        if (n < 8 + (u64)w * h * 4) return false;
        if (!out.alloc(w, h)) return false;
        const u8* p = d + 8;
        for (int y = 0; y < h; ++y) {
            u32* r = out.row(y);
            for (int x = 0; x < w; ++x, p += 4) r[x] = pack(p[0], p[1], p[2], p[3]);
        }
        return true;
    }
    if (!out.alloc(w, h)) return false;
    u32 index[64];
    for (int i = 0; i < 64; ++i) index[i] = 0;
    u32 r = 0, g = 0, b = 0, a = 255;
    u64 p = 14, end = n >= 8 ? n - 8 : n;
    u64 total = (u64)w * h;
    u32* px = out.px;
    int run = 0;
    for (u64 i = 0; i < total; ++i) {
        if (run > 0) { --run; }
        else if (p < end) {
            u8 b1 = d[p++];
            if (b1 == 0xFE) { r = d[p]; g = d[p + 1]; b = d[p + 2]; p += 3; }
            else if (b1 == 0xFF) { r = d[p]; g = d[p + 1]; b = d[p + 2]; a = d[p + 3]; p += 4; }
            else if ((b1 & 0xC0) == 0x00) {
                u32 c = index[b1]; a = c >> 24; r = (c >> 16) & 255; g = (c >> 8) & 255; b = c & 255;
            } else if ((b1 & 0xC0) == 0x40) {
                r = (r + ((b1 >> 4) & 3) - 2) & 255; g = (g + ((b1 >> 2) & 3) - 2) & 255; b = (b + (b1 & 3) - 2) & 255;
            } else if ((b1 & 0xC0) == 0x80) {
                u8 b2 = d[p++];
                int vg = (b1 & 0x3F) - 32;
                r = (r + vg - 8 + ((b2 >> 4) & 15)) & 255;
                g = (g + vg) & 255;
                b = (b + vg - 8 + (b2 & 15)) & 255;
            } else {
                run = b1 & 0x3F;
            }
            index[(r * 3 + g * 5 + b * 7 + a * 11) & 63] = (a << 24) | (r << 16) | (g << 8) | b;
        }

        px[i] = pack(r, g, b, a);
    }
    return true;
}

void scaleInto(const Surface& src, Surface& dst, bool cover) {
    if (!src.px || !dst.px) return;

    int sx0 = 0, sy0 = 0, sw = src.w, sh = src.h;
    if (cover) {
        i64 a = (i64)src.w * dst.h, b = (i64)src.h * dst.w;
        if (a > b) { sw = (int)((i64)src.h * dst.w / dst.h); sx0 = (src.w - sw) / 2; }
        else if (a < b) { sh = (int)((i64)src.w * dst.h / dst.w); sy0 = (src.h - sh) / 2; }
    }
    i64 stepX = ((i64)sw << 16) / dst.w, stepY = ((i64)sh << 16) / dst.h;
    bool down = sw > dst.w * 2;
    for (int y = 0; y < dst.h; ++y) {
        i64 fy = y * stepY + (stepY >> 1) - 32768;
        if (fy < 0) fy = 0;
        int y0 = sy0 + (int)(fy >> 16);
        int y1 = imin(y0 + 1, sy0 + sh - 1);
        u32 ty = (u32)(fy >> 8) & 255;
        u32* out = dst.row(y);
        for (int x = 0; x < dst.w; ++x) {
            i64 fx = x * stepX + (stepX >> 1) - 32768;
            if (fx < 0) fx = 0;
            int x0 = sx0 + (int)(fx >> 16);
            if (down) {
                int x1e = sx0 + (int)(((x + 1) * stepX) >> 16), y1e = sy0 + (int)(((y + 1) * stepY) >> 16);
                u32 rr = 0, gg = 0, bb = 0, aa = 0, cnt = 0;
                for (int yy = y0; yy < imax(y0 + 1, y1e) && yy < src.h; yy += 1)
                    for (int xx = x0; xx < imax(x0 + 1, x1e) && xx < src.w; xx += 1) {
                        u32 c = src.row(yy)[xx];
                        aa += c >> 24; rr += (c >> 16) & 255; gg += (c >> 8) & 255; bb += c & 255; ++cnt;
                    }
                if (!cnt) cnt = 1;
                out[x] = ((aa / cnt) << 24) | ((rr / cnt) << 16) | ((gg / cnt) << 8) | (bb / cnt);
                continue;
            }
            int x1 = imin(x0 + 1, sx0 + sw - 1);
            u32 tx = (u32)(fx >> 8) & 255;
            const u32* r0 = src.row(y0);
            const u32* r1 = src.row(y1);
            auto lerp = [](u32 a, u32 b, u32 t) -> u32 {
                u32 it = 256 - t;
                u32 rb = (((a & 0xFF00FFu) * it + (b & 0xFF00FFu) * t) >> 8) & 0xFF00FFu;
                u32 ag = (((a >> 8) & 0xFF00FFu) * it + ((b >> 8) & 0xFF00FFu) * t) & 0xFF00FF00u;
                return rb | ag;
            };
            u32 a = lerp(r0[x0], r0[x1], tx + (tx >> 7));
            u32 b = lerp(r1[x0], r1[x1], tx + (tx >> 7));
            out[x] = lerp(a, b, ty + (ty >> 7));
        }
    }
}

namespace {
void boxPass(u32* px, int w, int h, int stride, int rad, bool horiz, u32* tmp) {
    int n = horiz ? w : h, lines = horiz ? h : w;
    for (int l = 0; l < lines; ++l) {
        auto at = [&](int i) -> u32& { return horiz ? px[(i64)l * stride + i] : px[(i64)i * stride + l]; };
        for (int i = 0; i < n; ++i) tmp[i] = at(i);
        u32 sa = 0, sr = 0, sg = 0, sb = 0;
        int win = rad * 2 + 1;
        for (int i = -rad; i <= rad; ++i) {
            u32 c = tmp[iclamp(i, 0, n - 1)];
            sa += c >> 24; sr += (c >> 16) & 255; sg += (c >> 8) & 255; sb += c & 255;
        }
        for (int i = 0; i < n; ++i) {
            at(i) = ((sa / win) << 24) | ((sr / win) << 16) | ((sg / win) << 8) | (sb / win);
            u32 out = tmp[iclamp(i - rad, 0, n - 1)], in = tmp[iclamp(i + rad + 1, 0, n - 1)];
            sa += (in >> 24) - (out >> 24);
            sr += ((in >> 16) & 255) - ((out >> 16) & 255);
            sg += ((in >> 8) & 255) - ((out >> 8) & 255);
            sb += (in & 255) - (out & 255);
        }
    }
}
}

void blurInto(const Surface& src, Surface& dst, int down, int radius) {
    if (!src.px || !dst.px) return;
    Surface small;
    int sw = imax(1, dst.w / down), sh = imax(1, dst.h / down);
    if (!small.alloc(sw, sh)) return;
    scaleInto(src, small, true);
    u32* tmp = (u32*)allocBytes((u64)imax(sw, sh) * 4);
    if (tmp) {
        for (int pass = 0; pass < 3; ++pass) {
            boxPass(small.px, sw, sh, small.stride, radius, true, tmp);
            boxPass(small.px, sw, sh, small.stride, radius, false, tmp);
        }
        freeBytes(tmp);
    }
    scaleInto(small, dst, false);
    small.release();
}

u8* encodeQoi(const Surface& s, u64& outSize) {
    u64 cap = 14 + (u64)s.w * s.h * 5 + 8;
    u8* out = (u8*)allocBytes(cap);
    if (!out) return nullptr;
    u64 p = 0;
    auto w32 = [&](u32 v) { out[p++] = (u8)(v >> 24); out[p++] = (u8)(v >> 16); out[p++] = (u8)(v >> 8); out[p++] = (u8)v; };
    out[p++] = 'q'; out[p++] = 'o'; out[p++] = 'i'; out[p++] = 'f';
    w32((u32)s.w); w32((u32)s.h);
    out[p++] = 4; out[p++] = 0;
    u32 index[64];
    for (int i = 0; i < 64; ++i) index[i] = 0;
    u32 pr = 0, pg = 0, pb = 0, pa = 255;
    int run = 0;
    for (int y = 0; y < s.h; ++y) {
        const u32* row = s.row(y);
        for (int x = 0; x < s.w; ++x) {
            u32 c = row[x];
            u32 a = c >> 24, r = (c >> 16) & 255, g = (c >> 8) & 255, b = c & 255;
            if (a && a < 255) { r = r * 255 / a; g = g * 255 / a; b = b * 255 / a; }
            bool last = (y == s.h - 1 && x == s.w - 1);
            if (r == pr && g == pg && b == pb && a == pa) {
                ++run;
                if (run == 62 || last) { out[p++] = (u8)(0xC0 | (run - 1)); run = 0; }
                continue;
            }
            if (run) { out[p++] = (u8)(0xC0 | (run - 1)); run = 0; }
            u32 h = (r * 3 + g * 5 + b * 7 + a * 11) & 63;
            u32 v = (a << 24) | (r << 16) | (g << 8) | b;
            if (index[h] == v) out[p++] = (u8)h;
            else {
                index[h] = v;
                if (a == pa) {
                    int dr = (int)r - (int)pr, dg = (int)g - (int)pg, db = (int)b - (int)pb;
                    int drg = dr - dg, dbg = db - dg;
                    if (dr >= -2 && dr <= 1 && dg >= -2 && dg <= 1 && db >= -2 && db <= 1)
                        out[p++] = (u8)(0x40 | ((dr + 2) << 4) | ((dg + 2) << 2) | (db + 2));
                    else if (dg >= -32 && dg <= 31 && drg >= -8 && drg <= 7 && dbg >= -8 && dbg <= 7) {
                        out[p++] = (u8)(0x80 | (dg + 32));
                        out[p++] = (u8)(((drg + 8) << 4) | (dbg + 8));
                    } else { out[p++] = 0xFE; out[p++] = (u8)r; out[p++] = (u8)g; out[p++] = (u8)b; }
                } else { out[p++] = 0xFF; out[p++] = (u8)r; out[p++] = (u8)g; out[p++] = (u8)b; out[p++] = (u8)a; }
            }
            pr = r; pg = g; pb = b; pa = a;
        }
    }
    for (int i = 0; i < 7; ++i) out[p++] = 0;
    out[p++] = 1;
    outSize = p;
    return out;
}
}
