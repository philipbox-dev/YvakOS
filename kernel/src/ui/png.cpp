// ЫвакОС - PNG и BMP.

#include "image.hpp"
#include "deflate.hpp"
#include "inflate.hpp"
#include "../lib/string.h"

namespace yvak::ui {
namespace {
inline u32 rd32be(const u8* p) { return ((u32)p[0] << 24) | ((u32)p[1] << 16) | ((u32)p[2] << 8) | p[3]; }
inline u32 rd32le(const u8* p) { return (u32)p[0] | ((u32)p[1] << 8) | ((u32)p[2] << 16) | ((u32)p[3] << 24); }
inline u32 rd16le(const u8* p) { return (u32)p[0] | ((u32)p[1] << 8); }
inline u32 pack(u32 r, u32 g, u32 b, u32 a) { return premul((a << 24) | (r << 16) | (g << 8) | b); }

bool inflateCore(const u8* src, u64 n, u8* out, u64 cap, u64& written) { return inflate::run(src, n, out, cap, written); }

bool inflateZ(const u8* src, u64 n, u8* out, u64 cap, u64& written) {
    if (n < 2 || (src[0] & 15) != 8 || ((src[0] << 8) | src[1]) % 31) return false;
    return inflateCore(src + 2, n - 2, out, cap, written);
}

struct PngInfo { int w, h, depth, ctype, interlace; };

bool pngHeader(const u8* d, u64 n, PngInfo& pi) {
    static const u8 SIG[8] = { 137, 80, 78, 71, 13, 10, 26, 10 };
    if (n < 33 || memcmp(d, SIG, 8) != 0 || memcmp(d + 12, "IHDR", 4) != 0) return false;
    pi.w = (int)rd32be(d + 16); pi.h = (int)rd32be(d + 20);
    pi.depth = d[24]; pi.ctype = d[25]; pi.interlace = d[28];
    return pi.w > 0 && pi.h > 0;
}

int channels(int ct) { return ct == 0 ? 1 : ct == 2 ? 3 : ct == 3 ? 1 : ct == 4 ? 2 : ct == 6 ? 4 : 0; }

inline int paeth(int a, int b, int c) {
    int p = a + b - c, pa = p - a, pb = p - b, pc = p - c;
    if (pa < 0) pa = -pa; if (pb < 0) pb = -pb; if (pc < 0) pc = -pc;
    return (pa <= pb && pa <= pc) ? a : pb <= pc ? b : c;
}

bool unfilter(u8* p, int w, int h, int bitsPP, u64 avail) {
    u64 stride = ((u64)w * bitsPP + 7) / 8;
    int bpp = (bitsPP + 7) / 8;
    if ((stride + 1) * h > avail) return false;
    u8* prev = nullptr;
    for (int y = 0; y < h; ++y) {
        u8* row = p + y * (stride + 1);
        u8 f = row[0];
        u8* c = row + 1;
        for (u64 i = 0; i < stride; ++i) {
            int a = i >= (u64)bpp ? c[i - bpp] : 0;
            int b = prev ? prev[i] : 0;
            int cc = (prev && i >= (u64)bpp) ? prev[i - bpp] : 0;
            switch (f) {
                case 0: break;
                case 1: c[i] = (u8)(c[i] + a); break;
                case 2: c[i] = (u8)(c[i] + b); break;
                case 3: c[i] = (u8)(c[i] + ((a + b) >> 1)); break;
                case 4: c[i] = (u8)(c[i] + paeth(a, b, cc)); break;
                default: return false;
            }
        }
        prev = c;
    }
    return true;
}

struct Pal { u8 r[256], g[256], b[256], a[256]; int n = 0; int tr = -1, tg = -1, tb = -1; };

inline u32 sample(const u8* row, int i, int depth) {
    if (depth == 8) return row[i];
    if (depth == 16) return row[i * 2];
    int per = 8 / depth;
    u32 v = (row[i / per] >> ((per - 1 - i % per) * depth)) & ((1u << depth) - 1);
    return v;
}
inline u32 sampleRaw(const u8* row, int i, int depth) {
    if (depth == 16) return ((u32)row[i * 2] << 8) | row[i * 2 + 1];
    return sample(row, i, depth);
}

void putRow(const PngInfo& pi, const Pal& pal, const u8* row, int w, u32* out, int x0, int dx) {
    int ch = channels(pi.ctype), d = pi.depth;
    u32 scale = d >= 8 ? 1 : 255 / ((1u << d) - 1);
    for (int x = 0; x < w; ++x) {
        u32 r, g, b, a = 255;
        switch (pi.ctype) {
        case 0: {
            u32 raw = sampleRaw(row, x, d);
            r = g = b = d == 16 ? (raw >> 8) : raw * scale;
            if ((int)raw == pal.tr) a = 0;
            break;
        }
        case 2: {
            u32 rr = sampleRaw(row, x * 3, d), gg = sampleRaw(row, x * 3 + 1, d), bb = sampleRaw(row, x * 3 + 2, d);
            if ((int)rr == pal.tr && (int)gg == pal.tg && (int)bb == pal.tb) a = 0;
            r = d == 16 ? rr >> 8 : rr; g = d == 16 ? gg >> 8 : gg; b = d == 16 ? bb >> 8 : bb;
            break;
        }
        case 3: {
            u32 i = sample(row, x, d);
            if ((int)i < pal.n) { r = pal.r[i]; g = pal.g[i]; b = pal.b[i]; a = pal.a[i]; } else r = g = b = 0;
            break;
        }
        case 4: r = g = b = sample(row, x * 2, d); a = sample(row, x * 2 + 1, d); break;
        default: r = sample(row, x * 4, d); g = sample(row, x * 4 + 1, d); b = sample(row, x * 4 + 2, d); a = sample(row, x * 4 + 3, d); break;
        }
        (void)ch;
        out[x0 + x * dx] = pack(r, g, b, a);
    }
}

bool decodePng(const u8* d, u64 n, Surface& out) {
    PngInfo pi;
    if (!pngHeader(d, n, pi)) return false;
    int ch = channels(pi.ctype);
    if (!ch || pi.w > 8192 || pi.h > 8192) return false;
    if (pi.depth != 1 && pi.depth != 2 && pi.depth != 4 && pi.depth != 8 && pi.depth != 16) return false;
    Pal pal;
    for (int i = 0; i < 256; ++i) pal.a[i] = 255;

    u64 idatLen = 0;
    for (u64 p = 8; p + 12 <= n;) {
        u32 len = rd32be(d + p);
        if (p + 12 + len > n) break;
        if (!memcmp(d + p + 4, "IDAT", 4)) idatLen += len;
        p += 12 + len;
    }
    if (!idatLen) return false;
    u8* z = (u8*)allocBytes(idatLen);
    if (!z) return false;
    u64 zl = 0;
    for (u64 p = 8; p + 12 <= n;) {
        u32 len = rd32be(d + p);
        if (p + 12 + len > n) break;
        const u8* t = d + p + 4;
        const u8* c = d + p + 8;
        if (!memcmp(t, "IDAT", 4)) { memcpy(z + zl, c, len); zl += len; }
        else if (!memcmp(t, "PLTE", 4)) {
            pal.n = (int)(len / 3 > 256 ? 256 : len / 3);
            for (int i = 0; i < pal.n; ++i) { pal.r[i] = c[i * 3]; pal.g[i] = c[i * 3 + 1]; pal.b[i] = c[i * 3 + 2]; }
        } else if (!memcmp(t, "tRNS", 4)) {
            if (pi.ctype == 3) for (u32 i = 0; i < len && i < 256; ++i) pal.a[i] = c[i];
            else if (pi.ctype == 0 && len >= 2) pal.tr = (int)((c[0] << 8) | c[1]);
            else if (pi.ctype == 2 && len >= 6) { pal.tr = (c[0] << 8) | c[1]; pal.tg = (c[2] << 8) | c[3]; pal.tb = (c[4] << 8) | c[5]; }
        } else if (!memcmp(t, "IEND", 4)) break;
        p += 12 + len;
    }
    int bitsPP = ch * pi.depth;

    static const int AX[7] = { 0, 4, 0, 2, 0, 1, 0 }, AY[7] = { 0, 0, 4, 0, 2, 0, 1 };
    static const int SX[7] = { 8, 8, 4, 4, 2, 2, 1 }, SY[7] = { 8, 8, 8, 4, 4, 2, 2 };
    u64 raw = 0;
    int passes = pi.interlace ? 7 : 1;
    int pw[7], ph[7];
    for (int k = 0; k < passes; ++k) {
        pw[k] = pi.interlace ? (pi.w - AX[k] + SX[k] - 1) / SX[k] : pi.w;
        ph[k] = pi.interlace ? (pi.h - AY[k] + SY[k] - 1) / SY[k] : pi.h;
        if (pw[k] > 0 && ph[k] > 0) raw += (((u64)pw[k] * bitsPP + 7) / 8 + 1) * ph[k];
    }
    u8* buf = (u8*)allocBytes(raw + 16);
    if (!buf) { freeBytes(z); return false; }
    u64 got = 0;
    bool ok = inflateZ(z, zl, buf, raw, got);
    freeBytes(z);
    if (!ok && got == 0) { freeBytes(buf); return false; }
    if (!out.alloc(pi.w, pi.h)) { freeBytes(buf); return false; }
    u8* p = buf;
    u64 left = got;
    for (int k = 0; k < passes; ++k) {
        if (pw[k] <= 0 || ph[k] <= 0) continue;
        u64 stride = ((u64)pw[k] * bitsPP + 7) / 8;
        u64 sz = (stride + 1) * ph[k];
        if (sz > left || !unfilter(p, pw[k], ph[k], bitsPP, left)) break;
        for (int y = 0; y < ph[k]; ++y) {
            int oy = pi.interlace ? AY[k] + y * SY[k] : y;
            putRow(pi, pal, p + y * (stride + 1) + 1, pw[k], out.row(oy), pi.interlace ? AX[k] : 0, pi.interlace ? SX[k] : 1);
        }
        p += sz; left -= sz;
    }
    freeBytes(buf);
    return true;
}

bool bmpHeader(const u8* d, u64 n, int& w, int& h, int& bpp, bool& topDown, u32& off) {
    if (n < 54 || d[0] != 'B' || d[1] != 'M') return false;
    off = rd32le(d + 10);
    i32 iw = (i32)rd32le(d + 18), ih = (i32)rd32le(d + 22);
    bpp = (int)rd16le(d + 28);
    u32 comp = rd32le(d + 30);
    if (comp != 0 && comp != 3) return false;
    topDown = ih < 0;
    w = iw; h = ih < 0 ? -ih : ih;
    return w > 0 && h > 0 && (bpp == 24 || bpp == 32 || bpp == 8);
}

bool decodeBmp(const u8* d, u64 n, Surface& out) {
    int w, h, bpp; bool td; u32 off;
    if (!bmpHeader(d, n, w, h, bpp, td, off) || w > 8192 || h > 8192) return false;
    u64 stride = (((u64)w * bpp + 31) / 32) * 4;
    if (off + stride * h > n) return false;
    u32 hdr = rd32le(d + 14);
    // Палитра 8-битной картинки обязана целиком лежать в файле до точек: иначе индекс
    // уводил чтение за конец файла (картинка из сети показывала кусок памяти ядра).
    if (bpp == 8 && (14ull + hdr + 256 * 4 > off || off > n)) return false;
    if (!out.alloc(w, h)) return false;
    const u8* pal = d + 14 + hdr;
    for (int y = 0; y < h; ++y) {
        const u8* s = d + off + stride * (td ? y : h - 1 - y);
        u32* o = out.row(y);
        for (int x = 0; x < w; ++x) {
            if (bpp == 24) o[x] = pack(s[x * 3 + 2], s[x * 3 + 1], s[x * 3], 255);
            else if (bpp == 32) o[x] = pack(s[x * 4 + 2], s[x * 4 + 1], s[x * 4], 255);
            else { const u8* c = pal + s[x] * 4; o[x] = pack(c[2], c[1], c[0], 255); }
        }
    }
    return true;
}

u64 deflateFixed(const u8* src, u64 n, u8* out, u64 cap) {
    i32* head = (i32*)allocBytes(sizeof(i32) * deflate::HASH_N);
    if (!head) return 0;
    u64 r = deflate::encode(src, n, out, cap, head);
    freeBytes(head);
    return r;
}
using deflate::crc32;

inline void wr32be(u8* p, u32 v) { p[0] = (u8)(v >> 24); p[1] = (u8)(v >> 16); p[2] = (u8)(v >> 8); p[3] = (u8)v; }
}

u8* encodePng(const Surface& s, u64& outSize) {
    outSize = 0;
    if (!s.px || s.w <= 0 || s.h <= 0) return nullptr;
    u64 stride = (u64)s.w * 4 + 1;
    u64 rawN = stride * s.h;
    u8* raw = (u8*)allocBytes(rawN);
    if (!raw) return nullptr;

    u8* rows2 = (u8*)allocBytes((u64)s.w * 8);
    if (!rows2) { freeBytes(raw); return nullptr; }
    const u64 rb = (u64)s.w * 4;
    for (int y = 0; y < s.h; ++y) {
        u8* cur = rows2 + (y & 1) * rb;
        u8* prev = y ? rows2 + ((y - 1) & 1) * rb : nullptr;
        const u32* src = s.row(y);
        for (int x = 0; x < s.w; ++x) {
            u32 v = src[x], a = v >> 24;
            u32 R = (v >> 16) & 255, G = (v >> 8) & 255, B = v & 255;
            if (a && a < 255) { R = R * 255 / a; G = G * 255 / a; B = B * 255 / a; }
            cur[x * 4] = (u8)(R > 255 ? 255 : R); cur[x * 4 + 1] = (u8)(G > 255 ? 255 : G);
            cur[x * 4 + 2] = (u8)(B > 255 ? 255 : B); cur[x * 4 + 3] = (u8)a;
        }
        u8* r = raw + y * stride;
        u8* px = r + 1;

        u64 same = 0;
        if (prev) for (u64 x = 0; x < rb; ++x) same += cur[x] == prev[x];
        if (prev && same * 2 > rb) { r[0] = 2; for (u64 x = 0; x < rb; ++x) px[x] = (u8)(cur[x] - prev[x]); }
        else { r[0] = 1; for (u64 x = 0; x < rb; ++x) px[x] = (u8)(cur[x] - (x >= 4 ? cur[x - 4] : 0)); }
    }
    freeBytes(rows2);
    u64 zcap = rawN + rawN / 8 + 1024;
    u8* z = (u8*)allocBytes(zcap);
    if (!z) { freeBytes(raw); return nullptr; }
    z[0] = 0x78; z[1] = 0x01;
    u64 zn = deflateFixed(raw, rawN, z + 2, zcap - 6);
    if (!zn) { freeBytes(raw); freeBytes(z); return nullptr; }
    u32 a = 1, b = 0;
    for (u64 i = 0; i < rawN; ++i) { a += raw[i]; if (a >= 65521) a -= 65521; b += a; if (b >= 65521) b -= 65521; }
    freeBytes(raw);
    wr32be(z + 2 + zn, (b << 16) | a);
    zn += 6;
    u64 total = 8 + 25 + 12 + zn + 12;
    u8* o = (u8*)allocBytes(total);
    if (!o) { freeBytes(z); return nullptr; }
    static const u8 SIG[8] = { 137, 80, 78, 71, 13, 10, 26, 10 };
    memcpy(o, SIG, 8);
    u64 p = 8;
    auto chunk = [&](const char* type, const u8* data, u64 len) {
        wr32be(o + p, (u32)len); memcpy(o + p + 4, type, 4);
        if (len) memcpy(o + p + 8, data, len);
        wr32be(o + p + 8 + len, crc32(o + p + 4, len + 4));
        p += 12 + len;
    };
    u8 ihdr[13];
    wr32be(ihdr, (u32)s.w); wr32be(ihdr + 4, (u32)s.h);
    ihdr[8] = 8; ihdr[9] = 6; ihdr[10] = 0; ihdr[11] = 0; ihdr[12] = 0;
    chunk("IHDR", ihdr, 13);
    chunk("IDAT", z, zn);
    chunk("IEND", nullptr, 0);
    freeBytes(z);
    outSize = p;
    return o;
}

namespace {
}

bool pngOrBmpSize(const u8* d, u64 n, int& w, int& h) {
    PngInfo pi;
    if (pngHeader(d, n, pi)) { w = pi.w; h = pi.h; return true; }
    int bpp; bool td; u32 off;
    return bmpHeader(d, n, w, h, bpp, td, off);
}

bool decodePngOrBmp(const u8* d, u64 n, Surface& out) {
    if (n >= 8 && d[0] == 137 && d[1] == 'P') return decodePng(d, n, out);
    if (n >= 2 && d[0] == 'B' && d[1] == 'M') return decodeBmp(d, n, out);
    return false;
}

bool inflateRaw(const u8* src, u64 n, u8* out, u64 cap, u64& written) { return inflateCore(src, n, out, cap, written); }
bool inflateZlib(const u8* src, u64 n, u8* out, u64 cap, u64& written) { return inflateZ(src, n, out, cap, written); }
}
