// ЫвакОС - JPEG: baseline и progressive, оттенки серого / YCbCr / CMYK (Adobe),

#include "image.hpp"
#include "../lib/string.h"

namespace yvak::ui {
namespace {
const u8 ZZ[64] = {
    0, 1, 8, 16, 9, 2, 3, 10, 17, 24, 32, 25, 18, 11, 4, 5, 12, 19, 26, 33, 40, 48, 41, 34, 27, 20, 13, 6, 7, 14, 21, 28,
    35, 42, 49, 56, 57, 50, 43, 36, 29, 22, 15, 23, 30, 37, 44, 51, 58, 59, 52, 45, 38, 31, 39, 46, 53, 60, 61, 54, 47, 55, 62, 63 };

struct Huff {
    u8 vals[256];
    i32 mincode[17], maxcode[18], valptr[17];
    bool ok = false;

    u16 fast[512];
};

void buildHuff(Huff& h, const u8* counts, const u8* vals, int nv) {
    memcpy(h.vals, vals, (u64)nv);
    int code = 0, k = 0;
    for (int l = 1; l <= 16; ++l) {
        h.valptr[l] = k;
        h.mincode[l] = code;
        code += counts[l - 1];
        k += counts[l - 1];
        h.maxcode[l] = counts[l - 1] ? code - 1 : -1;
        code <<= 1;
    }
    h.maxcode[17] = 0x7FFFFFFF;

    for (int i = 0; i < 512; ++i) h.fast[i] = 0xFFFF;
    code = 0; k = 0;
    for (int l = 1; l <= 9; ++l) {
        for (int i = 0; i < counts[l - 1]; ++i, ++k, ++code) {
            int shift = 9 - l;
            for (int j = 0; j < (1 << shift); ++j) h.fast[(code << shift) | j] = (u16)((l << 8) | h.vals[k]);
        }
        code <<= 1;
    }
    h.ok = true;
}

struct Comp {
    int id, h, v, tq;
    int td, ta;
    int bw, bh;
    i16* coef;
    int pred;
    u8* pix;
};

class Jpeg {
public:
    const u8* d; u64 n; u64 p = 0;
    u16 q[4][64];
    Huff hdc[4], hac[4];
    Comp c[4];
    int nc = 0, W = 0, H = 0, hmax = 1, vmax = 1, mcux = 0, mcuy = 0;
    bool progressive = false;
    int restart = 0;
    int adobe = -1;
    int orientation = 1;

    u32 acc = 0; int nbits = 0; bool marker = false;
    int eobrun = 0;

    ~Jpeg() { for (int i = 0; i < nc; ++i) { if (c[i].coef) freeBytes(c[i].coef); if (c[i].pix) freeBytes(c[i].pix); } }

    u16 rd16() { u16 v = p + 1 < n ? (u16)(d[p] << 8 | d[p + 1]) : 0; p += 2; return v; }

    void resetBits() { acc = 0; nbits = 0; marker = false; }
    void fillBits() {
        while (nbits <= 24) {
            u32 b = 0;
            if (!marker && p < n) {
                b = d[p];
                if (b == 0xFF) {
                    u8 nx = p + 1 < n ? d[p + 1] : 0;
                    if (nx == 0) p += 2;
                    else { marker = true; b = 0; }
                } else ++p;
            }
            acc |= b << (24 - nbits);
            nbits += 8;
        }
    }
    u32 bits(int k) {
        if (k <= 0) return 0;
        if (k > 16) k = 16;
        fillBits(); u32 v = acc >> (32 - k); acc <<= k; nbits -= k; return v; }
    u32 bit() { return bits(1); }
    int extend(u32 v, int s) { if (s > 16) s = 16; return s && v < (1u << (s - 1)) ? (int)v - (1 << s) + 1 : (int)v; }
    int decode(Huff& h) {
        fillBits();
        u16 f = h.fast[acc >> 23];
        if (f != 0xFFFF) { int l = f >> 8; acc <<= l; nbits -= l; return f & 0xFF; }
        int code = 0;
        for (int l = 1; l <= 16; ++l) {
            code = (code << 1) | (int)bit();
            if (h.maxcode[l] >= 0 && code <= h.maxcode[l] && code >= h.mincode[l]) return h.vals[h.valptr[l] + code - h.mincode[l]];
        }
        return 0;
    }

    void restartMarker() {
        resetBits();
        while (p + 1 < n && !(d[p] == 0xFF && d[p + 1] >= 0xD0 && d[p + 1] <= 0xD7)) ++p;
        if (p + 1 < n) p += 2;
        for (int i = 0; i < nc; ++i) c[i].pred = 0;
        eobrun = 0;
    }

    bool parseExif(u64 at, u64 len) {
        if (len < 14 || memcmp(d + at, "Exif\0\0", 6)) return false;
        const u8* t = d + at + 6;
        u64 tl = len - 6;
        bool le = t[0] == 'I';
        auto r16 = [&](u64 o) -> u32 { return o + 2 <= tl ? (le ? (u32)(t[o] | t[o + 1] << 8) : (u32)(t[o] << 8 | t[o + 1])) : 0; };
        auto r32 = [&](u64 o) -> u32 { return o + 4 <= tl ? (le ? (u32)(t[o] | t[o + 1] << 8 | t[o + 2] << 16 | (u32)t[o + 3] << 24) : ((u32)t[o] << 24 | t[o + 1] << 16 | t[o + 2] << 8 | t[o + 3])) : 0; };
        u32 ifd = r32(4);
        u32 cnt = r16(ifd);
        for (u32 i = 0; i < cnt && i < 64; ++i) {
            u64 e = ifd + 2 + i * 12;
            if (r16(e) == 0x0112) { orientation = (int)r16(e + 8); if (orientation < 1 || orientation > 8) orientation = 1; }
        }
        return true;
    }

    bool parse() {
        if (n < 4 || d[0] != 0xFF || d[1] != 0xD8) return false;
        p = 2;
        while (p + 4 <= n) {
            if (d[p] != 0xFF) { ++p; continue; }
            u8 m = d[p + 1];
            p += 2;
            if (m == 0xD8 || (m >= 0xD0 && m <= 0xD7) || m == 0x01 || m == 0xFF) { if (m == 0xFF) --p; continue; }
            if (m == 0xD9) break;
            u64 len = rd16();
            if (len < 2 || p + len - 2 > n) return false;
            u64 seg = p, end = p + len - 2;
            switch (m) {
                case 0xDB:
                    while (p < end) {
                        u8 pq = d[p] >> 4, tq = d[p] & 3; ++p;
                        if (p + (pq ? 128 : 64) > end) return false;
                        for (int i = 0; i < 64; ++i) q[tq][ZZ[i]] = pq ? rd16() : d[p++];
                    }
                    break;
                case 0xC4:
                    while (p + 17 <= end) {
                        u8 tc = d[p] >> 4, th = d[p] & 3; ++p;
                        const u8* counts = d + p; p += 16;
                        int tot = 0; for (int i = 0; i < 16; ++i) tot += counts[i];
                        if (tot > 256 || p + tot > end) return false;
                        buildHuff(tc ? hac[th] : hdc[th], counts, d + p, tot);
                        p += tot;
                    }
                    break;
                case 0xC0: case 0xC1: case 0xC2: {
                    progressive = m == 0xC2;
                    if (nc || len < 8 || d[p] != 8) return false;
                    H = rd16_at(p + 1); W = rd16_at(p + 3);
                    nc = d[p + 5];
                    if (!W || !H || (nc != 1 && nc != 3 && nc != 4) || W > 16384 || H > 16384) { nc = 0; return false; }
                    if (len < 8 + (u64)nc * 3) { nc = 0; return false; }
                    for (int i = 0; i < nc; ++i) {
                        const u8* s = d + p + 6 + i * 3;
                        c[i].id = s[0]; c[i].h = s[1] >> 4; c[i].v = s[1] & 15; c[i].tq = s[2] & 3;
                        if (!c[i].h || !c[i].v || c[i].h > 4 || c[i].v > 4) return false;
                        if (c[i].h > hmax) hmax = c[i].h;
                        if (c[i].v > vmax) vmax = c[i].v;
                    }
                    mcux = (W + 8 * hmax - 1) / (8 * hmax);
                    mcuy = (H + 8 * vmax - 1) / (8 * vmax);
                    for (int i = 0; i < nc; ++i) {
                        c[i].bw = mcux * c[i].h; c[i].bh = mcuy * c[i].v;
                        u64 sz = (u64)c[i].bw * c[i].bh * 64 * sizeof(i16);
                        c[i].coef = static_cast<i16*>(allocBytes(sz));
                        if (!c[i].coef) return false;
                        memset(c[i].coef, 0, sz);
                    }
                    break;
                }
                case 0xC3: case 0xC5: case 0xC6: case 0xC7: case 0xC9: case 0xCA: case 0xCB: case 0xCD: case 0xCE: case 0xCF:
                    return false;
                case 0xDD: restart = rd16_at(p); break;
                case 0xEE: if (len >= 14 && !memcmp(d + p, "Adobe", 5)) adobe = d[p + 11]; break;
                case 0xE1: if (orientation == 1) parseExif(p, len - 2); break;
                case 0xDA: {
                    if (!nc) return false;
                    int ns = d[p];
                    if (ns < 1 || ns > 4 || len < 6 + (u64)ns * 2) return false;
                    int idx[4];
                    for (int i = 0; i < ns; ++i) {
                        int cid = d[p + 1 + i * 2], tbl = d[p + 2 + i * 2];
                        idx[i] = 0;
                        for (int k = 0; k < nc; ++k) if (c[k].id == cid) idx[i] = k;
                        c[idx[i]].td = (tbl >> 4) & 3; c[idx[i]].ta = tbl & 3;
                    }
                    const u8* t = d + p + 1 + ns * 2;
                    int ss = t[0], se = t[1], ah = t[2] >> 4, al = t[2] & 15;
                    if (se > 63 || ss > se || al > 13) return false;
                    p = end;
                    scan(idx, ns, ss, se, ah, al);
                    continue;
                }
                default: break;
            }
            p = end;
            (void)seg;
        }
        return nc > 0;
    }
    u16 rd16_at(u64 o) { return o + 1 < n ? (u16)(d[o] << 8 | d[o + 1]) : 0; }

    void scan(const int* idx, int ns, int ss, int se, int ah, int al) {
        resetBits();
        for (int i = 0; i < nc; ++i) c[i].pred = 0;
        eobrun = 0;
        int rcount = 0;
        if (ns == 1) {
            Comp& k = c[idx[0]];
            int bw = (W * k.h / hmax + 7) / 8, bh = (H * k.v / vmax + 7) / 8;
            for (int by = 0; by < bh; ++by)
                for (int bx = 0; bx < bw; ++bx) {
                    if (restart && rcount == restart) { restartMarker(); rcount = 0; }
                    ++rcount;
                    block(k, k.coef + ((u64)by * k.bw + bx) * 64, ss, se, ah, al);
                }
        } else {
            for (int my = 0; my < mcuy; ++my)
                for (int mx = 0; mx < mcux; ++mx) {
                    if (restart && rcount == restart) { restartMarker(); rcount = 0; }
                    ++rcount;
                    for (int s = 0; s < ns; ++s) {
                        Comp& k = c[idx[s]];
                        for (int v = 0; v < k.v; ++v)
                            for (int h = 0; h < k.h; ++h) {
                                int bx = mx * k.h + h, by = my * k.v + v;
                                block(k, k.coef + ((u64)by * k.bw + bx) * 64, ss, se, ah, al);
                            }
                    }
                }
        }

        while (p + 1 < n && !(d[p] == 0xFF && d[p + 1] != 0 && !(d[p + 1] >= 0xD0 && d[p + 1] <= 0xD7))) ++p;
    }

    void block(Comp& k, i16* b, int ss, int se, int ah, int al) {
        if (!progressive) {
            int t = decode(hdc[k.td]);
            int diff = t ? extend(bits(t), t) : 0;
            k.pred += diff;
            b[0] = (i16)k.pred;
            for (int i = 1; i < 64;) {
                int rs = decode(hac[k.ta]);
                int r = rs >> 4, s = rs & 15;
                if (!s) { if (r != 15) break; i += 16; continue; }
                i += r;
                if (i > 63) break;
                b[ZZ[i]] = (i16)extend(bits(s), s);
                ++i;
            }
            return;
        }
        if (ss == 0) {
            if (ah == 0) {
                int t = decode(hdc[k.td]);
                int diff = t ? extend(bits(t), t) : 0;
                k.pred += diff;
                b[0] = (i16)(k.pred * (1 << al));
            } else if (bit()) b[0] = (i16)(b[0] | (1 << al));
            return;
        }
        if (ah == 0) {
            if (eobrun) { --eobrun; return; }
            for (int i = ss; i <= se;) {
                int rs = decode(hac[k.ta]);
                int r = rs >> 4, s = rs & 15;
                if (!s) {
                    if (r < 15) { eobrun = (1 << r) - 1; if (r) eobrun += (int)bits(r); break; }
                    i += 16; continue;
                }
                i += r;
                if (i > 63) break;
                b[ZZ[i]] = (i16)(extend(bits(s), s) * (1 << al));
                ++i;
            }
            return;
        }

        int p1 = 1 << al, m1 = -1 * (1 << al);
        int i = ss;
        if (!eobrun) {
            for (; i <= se;) {
                int rs = decode(hac[k.ta]);
                int r = rs >> 4, s = rs & 15;
                int val = 0;
                if (!s) {
                    if (r < 15) { eobrun = (1 << r); if (r) eobrun += (int)bits(r); break; }
                } else val = bit() ? p1 : m1;
                while (i <= se) {
                    i16& z = b[ZZ[i]];
                    if (z) { if (bit() && !(z & p1)) z = (i16)(z >= 0 ? z + p1 : z + m1); }
                    else { if (r == 0) { if (val) z = (i16)val; ++i; break; } --r; }
                    ++i;
                }
            }
        }
        if (eobrun) {
            for (; i <= se; ++i) {
                i16& z = b[ZZ[i]];
                if (z && bit() && !(z & p1)) z = (i16)(z >= 0 ? z + p1 : z + m1);
            }
            --eobrun;
        }
    }

    static constexpr int CB = 13, P1 = 2;
    static inline i64 descale(i64 x, int n) { return (x + ((i64)1 << (n - 1))) >> n; }

    static inline i32 dq(i16 c, u16 q) { i32 v = (i32)c * q; return v > 16383 ? 16383 : v < -16383 ? -16383 : v; }
    void idct(const i16* in, const u16* qt, u8* out, int stride) {
        enum : i64 {
            F0298 = 2446, F0390 = 3196, F0541 = 4433, F0765 = 6270, F0899 = 7373, F1175 = 9633,
            F1501 = 12299, F1847 = 15137, F1961 = 16069, F2053 = 16819, F2562 = 20995, F3072 = 25172,
        };
        i64 ws[64];
        for (int c = 0; c < 8; ++c) {
            const i16* ip = in + c;
            const u16* q = qt + c;
            if (!ip[8] && !ip[16] && !ip[24] && !ip[32] && !ip[40] && !ip[48] && !ip[56]) {
                i64 dc = dq(ip[0], q[0]) * ((i64)1 << P1);
                for (int k = 0; k < 8; ++k) ws[c + k * 8] = dc;
                continue;
            }
            i64 z2 = dq(ip[16], q[16]), z3 = dq(ip[48], q[48]);
            i64 z1 = (z2 + z3) * F0541;
            i64 t2 = z1 - z3 * F1847, t3 = z1 + z2 * F0765;
            z2 = dq(ip[0], q[0]); z3 = dq(ip[32], q[32]);
            i64 t0 = (z2 + z3) * ((i64)1 << CB), t1 = (z2 - z3) * ((i64)1 << CB);
            i64 t10 = t0 + t3, t13 = t0 - t3, t11 = t1 + t2, t12 = t1 - t2;
            t0 = dq(ip[56], q[56]); t1 = dq(ip[40], q[40]); t2 = dq(ip[24], q[24]); t3 = dq(ip[8], q[8]);
            z1 = t0 + t3; z2 = t1 + t2; z3 = t0 + t2; i64 z4 = t1 + t3;
            i64 z5 = (z3 + z4) * F1175;
            t0 *= F0298; t1 *= F2053; t2 *= F3072; t3 *= F1501;
            z1 *= -F0899; z2 *= -F2562; z3 *= -F1961; z4 *= -F0390;
            z3 += z5; z4 += z5;
            t0 += z1 + z3; t1 += z2 + z4; t2 += z2 + z3; t3 += z1 + z4;
            ws[c + 0] = descale(t10 + t3, CB - P1); ws[c + 56] = descale(t10 - t3, CB - P1);
            ws[c + 8] = descale(t11 + t2, CB - P1); ws[c + 48] = descale(t11 - t2, CB - P1);
            ws[c + 16] = descale(t12 + t1, CB - P1); ws[c + 40] = descale(t12 - t1, CB - P1);
            ws[c + 24] = descale(t13 + t0, CB - P1); ws[c + 32] = descale(t13 - t0, CB - P1);
        }
        auto clamp = [](i64 v) -> u8 { v += 128; return (u8)(v < 0 ? 0 : v > 255 ? 255 : v); };
        constexpr int SH = CB + P1 + 3;
        for (int r = 0; r < 8; ++r) {
            const i64* w = ws + r * 8;
            u8* o = out + r * stride;
            i64 z2 = w[2], z3 = w[6];
            i64 z1 = (z2 + z3) * F0541;
            i64 t2 = z1 - z3 * F1847, t3 = z1 + z2 * F0765;
            i64 t0 = (w[0] + w[4]) * ((i64)1 << CB), t1 = (w[0] - w[4]) * ((i64)1 << CB);
            i64 t10 = t0 + t3, t13 = t0 - t3, t11 = t1 + t2, t12 = t1 - t2;
            t0 = w[7]; t1 = w[5]; t2 = w[3]; t3 = w[1];
            z1 = t0 + t3; z2 = t1 + t2; z3 = t0 + t2; i64 z4 = t1 + t3;
            i64 z5 = (z3 + z4) * F1175;
            t0 *= F0298; t1 *= F2053; t2 *= F3072; t3 *= F1501;
            z1 *= -F0899; z2 *= -F2562; z3 *= -F1961; z4 *= -F0390;
            z3 += z5; z4 += z5;
            t0 += z1 + z3; t1 += z2 + z4; t2 += z2 + z3; t3 += z1 + z4;
            o[0] = clamp(descale(t10 + t3, SH)); o[7] = clamp(descale(t10 - t3, SH));
            o[1] = clamp(descale(t11 + t2, SH)); o[6] = clamp(descale(t11 - t2, SH));
            o[2] = clamp(descale(t12 + t1, SH)); o[5] = clamp(descale(t12 - t1, SH));
            o[3] = clamp(descale(t13 + t0, SH)); o[4] = clamp(descale(t13 - t0, SH));
        }
    }

    bool finish(Surface& outS) {
        for (int i = 0; i < nc; ++i) {
            Comp& k = c[i];
            int pw = k.bw * 8;
            k.pix = static_cast<u8*>(allocBytes((u64)pw * k.bh * 8));
            if (!k.pix) return false;
            for (int by = 0; by < k.bh; ++by)
                for (int bx = 0; bx < k.bw; ++bx)
                    idct(k.coef + ((u64)by * k.bw + bx) * 64, q[k.tq], k.pix + (u64)by * 8 * pw + bx * 8, pw);
        }
        bool swap = orientation >= 5;
        int ow = swap ? H : W, oh = swap ? W : H;
        if (!outS.alloc(ow, oh)) return false;

        auto taps = [](int x, int ratioNum, int ratioDen, int limit, int& a, int& b) -> int {
            int pos = ((2 * x + 1) * ratioNum * 128) / ratioDen - 128;
            if (pos < 0) pos = 0;
            a = pos >> 8; int w = pos & 255;
            if (a >= limit - 1) { a = limit - 1; w = 0; }
            b = a + 1 < limit ? a + 1 : a;
            return w;
        };
        for (int y = 0; y < H; ++y)
            for (int x = 0; x < W; ++x) {
                int v[4];
                for (int i = 0; i < nc; ++i) {
                    Comp& k = c[i];
                    int pw = k.bw * 8;
                    if (k.h == hmax && k.v == vmax) { v[i] = k.pix[(u64)y * pw + x]; continue; }
                    int cw = (W * k.h + hmax - 1) / hmax, ch = (H * k.v + vmax - 1) / vmax;
                    int x0, x1, y0, y1;
                    int wx = taps(x, k.h, hmax, cw, x0, x1), wy = taps(y, k.v, vmax, ch, y0, y1);
                    const u8* r0 = k.pix + (u64)y0 * pw;
                    const u8* r1 = k.pix + (u64)y1 * pw;
                    int top = r0[x0] * (256 - wx) + r0[x1] * wx;
                    int bot = r1[x0] * (256 - wx) + r1[x1] * wx;
                    v[i] = (top * (256 - wy) + bot * wy + 32768) >> 16;
                }
                int r, g, b;
                if (nc == 1) r = g = b = v[0];
                else {
                    bool ycc = nc == 3 ? adobe != 0 : adobe == 2;
                    if (ycc) {
                        int Y = v[0] << 16, Cb = v[1] - 128, Cr = v[2] - 128;
                        r = (Y + 91881 * Cr + 32768) >> 16;
                        g = (Y - 22554 * Cb - 46802 * Cr + 32768) >> 16;
                        b = (Y + 116130 * Cb + 32768) >> 16;
                    } else { r = v[0]; g = v[1]; b = v[2]; }
                    r = r < 0 ? 0 : r > 255 ? 255 : r;
                    g = g < 0 ? 0 : g > 255 ? 255 : g;
                    b = b < 0 ? 0 : b > 255 ? 255 : b;
                    if (nc == 4) {
                        int kk = v[3];
                        r = r * kk / 255; g = g * kk / 255; b = b * kk / 255;
                    }
                }

                int ox = x, oy = y;
                switch (orientation) {
                    case 2: ox = W - 1 - x; break;
                    case 3: ox = W - 1 - x; oy = H - 1 - y; break;
                    case 4: oy = H - 1 - y; break;
                    case 5: ox = y; oy = x; break;
                    case 6: ox = H - 1 - y; oy = x; break;
                    case 7: ox = H - 1 - y; oy = W - 1 - x; break;
                    case 8: ox = y; oy = W - 1 - x; break;
                    default: break;
                }
                outS.row(oy)[ox] = 0xFF000000u | ((u32)r << 16) | ((u32)g << 8) | (u32)b;
            }
        return true;
    }
};
}

bool jpegSize(const u8* d, u64 n, int& w, int& h) {
    if (n < 4 || d[0] != 0xFF || d[1] != 0xD8) return false;
    u64 p = 2;
    while (p + 9 < n) {
        if (d[p] != 0xFF) { ++p; continue; }
        u8 m = d[p + 1];
        if (m == 0xFF) { ++p; continue; }
        if (m >= 0xC0 && m <= 0xCF && m != 0xC4 && m != 0xC8 && m != 0xCC) {
            h = (d[p + 5] << 8) | d[p + 6]; w = (d[p + 7] << 8) | d[p + 8];
            return w > 0 && h > 0;
        }
        u32 len = (d[p + 2] << 8) | d[p + 3];
        p += 2 + len;
    }
    return false;
}

bool decodeJpeg(const u8* d, u64 n, Surface& out) {
    Jpeg* j = static_cast<Jpeg*>(allocBytes(sizeof(Jpeg)));
    if (!j) return false;
    memset(j, 0, sizeof(Jpeg));
    j->d = d; j->n = n; j->adobe = -1; j->orientation = 1; j->hmax = 1; j->vmax = 1;
    bool ok = j->parse() && j->finish(out);
    j->~Jpeg();
    freeBytes(j);
    return ok;
}
}
