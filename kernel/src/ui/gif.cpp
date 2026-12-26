// ЫвакОС - GIF (87a/89a): первый кадр, прозрачность, чересстрочность.

#include "image.hpp"
#include "../lib/string.h"
#include "../mem/heap.hpp"

namespace yvak::ui {
namespace {
inline u16 rd16le(const u8* p) { return (u16)(p[0] | (p[1] << 8)); }
inline u32 packc(u32 r, u32 g, u32 b, u32 a) { return premul((a << 24) | (r << 16) | (g << 8) | b); }
}

bool gifSize(const u8* d, u64 n, int& w, int& h) {
    if (n < 13 || memcmp(d, "GIF8", 4)) return false;
    w = rd16le(d + 6); h = rd16le(d + 8);
    return w > 0 && h > 0;
}

bool decodeGif(const u8* d, u64 n, Surface& out) {
    int sw, sh;
    if (!gifSize(d, n, sw, sh) || sw > 8192 || sh > 8192) return false;
    u64 p = 13;
    u8 flags = d[10];
    u32 gct[256];
    int gctN = 0;
    if (flags & 0x80) {
        gctN = 2 << (flags & 7);
        if (p + (u64)gctN * 3 > n) return false;
        for (int i = 0; i < gctN; ++i) gct[i] = ((u32)d[p + i * 3] << 16) | ((u32)d[p + i * 3 + 1] << 8) | d[p + i * 3 + 2];
        p += (u64)gctN * 3;
    }
    int transparent = -1;
    while (p < n) {
        u8 b = d[p++];
        if (b == 0x3B) return false;
        if (b == 0x21) {
            if (p >= n) return false;
            u8 label = d[p++];
            if (label == 0xF9 && p + 5 < n && d[p] == 4) {
                if (d[p + 1] & 1) transparent = d[p + 4];
            }
            while (p < n && d[p]) p += (u64)d[p] + 1;
            ++p;
            continue;
        }
        if (b != 0x2C) return false;
        if (p + 9 > n) return false;
        int ix = rd16le(d + p), iy = rd16le(d + p + 2), iw = rd16le(d + p + 4), ih = rd16le(d + p + 6);
        u8 iflags = d[p + 8];
        p += 9;
        u32 lct[256];
        const u32* ct = gct;
        int ctN = gctN;
        if (iflags & 0x80) {
            ctN = 2 << (iflags & 7);
            if (p + (u64)ctN * 3 > n) return false;
            for (int i = 0; i < ctN; ++i) lct[i] = ((u32)d[p + i * 3] << 16) | ((u32)d[p + i * 3 + 1] << 8) | d[p + i * 3 + 2];
            p += (u64)ctN * 3;
            ct = lct;
        }
        bool interlace = iflags & 0x40;
        if (p >= n) return false;
        int minCode = d[p++];
        if (minCode < 2 || minCode > 11) return false;

        u64 dataLen = 0;
        for (u64 q = p; q < n && d[q]; q += (u64)d[q] + 1) dataLen += d[q];
        u8* data = static_cast<u8*>(heap::kmalloc(dataLen + 4));
        u16* prefix = static_cast<u16*>(heap::kmalloc(4096 * sizeof(u16)));
        u8* suffix = static_cast<u8*>(heap::kmalloc(4096));
        u8* stack = static_cast<u8*>(heap::kmalloc(4097));
        u8* idx = static_cast<u8*>(heap::kmalloc((u64)iw * ih + 1));
        bool ok = data && prefix && suffix && stack && idx && out.alloc(sw, sh);
        if (ok) {
            u64 k = 0;
            for (u64 q = p; q < n && d[q]; q += (u64)d[q] + 1) { u64 l = d[q]; if (q + 1 + l > n) l = n - q - 1; memcpy(data + k, d + q + 1, l); k += l; }
            dataLen = k;
            memset(idx, 0, (u64)iw * ih);
            int clear = 1 << minCode, eoi = clear + 1;
            int codeSize = minCode + 1, next = eoi + 1;
            int old = -1;
            u8 first = 0;
            u64 bitPos = 0;
            u64 outPos = 0, total = (u64)iw * ih;
            for (int i = 0; i < clear; ++i) { prefix[i] = 0xFFFF; suffix[i] = (u8)i; }
            while (outPos < total) {
                if ((bitPos + (u64)codeSize) > dataLen * 8) break;
                u32 code = 0;
                for (int bit = 0; bit < codeSize; ++bit, ++bitPos) code |= (u32)((data[bitPos >> 3] >> (bitPos & 7)) & 1) << bit;
                if ((int)code == clear) { codeSize = minCode + 1; next = eoi + 1; old = -1; continue; }
                if ((int)code == eoi) break;
                int sp = 0;
                int cur = (int)code;
                if (old < 0) {
                    if (cur >= clear) break;
                    idx[outPos++] = (u8)cur; old = cur; first = (u8)cur;
                    continue;
                }
                if (cur >= next) {
                    stack[sp++] = first;
                    cur = old;
                }
                while (cur >= clear && sp < 4096) { stack[sp++] = suffix[cur]; cur = prefix[cur]; }
                if (cur >= clear) break;
                stack[sp++] = (u8)cur;
                first = (u8)cur;
                while (sp && outPos < total) idx[outPos++] = stack[--sp];
                if (next < 4096) { prefix[next] = (u16)old; suffix[next] = first; ++next; if (next == (1 << codeSize) && codeSize < 12) ++codeSize; }
                old = (int)code;
            }

            out.clear(0);
            static const int START[4] = { 0, 4, 2, 1 }, STEP[4] = { 8, 8, 4, 2 };
            int row = 0, pass = 0;
            for (int y = 0; y < ih; ++y) {
                int dy;
                if (interlace) {
                    while (pass < 4 && START[pass] + row * STEP[pass] >= ih) { ++pass; row = 0; }
                    if (pass >= 4) break;
                    dy = START[pass] + row * STEP[pass];
                    ++row;
                } else dy = y;
                int ty = iy + dy;
                if (ty < 0 || ty >= sh) continue;
                u32* r = out.row(ty);
                const u8* src = idx + (u64)y * iw;
                for (int x = 0; x < iw; ++x) {
                    int tx = ix + x;
                    if (tx < 0 || tx >= sw) continue;
                    int ci = src[x];
                    if (ci == transparent || ci >= ctN) continue;
                    u32 c = ct[ci];
                    r[tx] = packc((c >> 16) & 255, (c >> 8) & 255, c & 255, 255);
                }
            }
        }
        if (data) heap::kfree(data);
        if (prefix) heap::kfree(prefix);
        if (suffix) heap::kfree(suffix);
        if (stack) heap::kfree(stack);
        if (idx) heap::kfree(idx);
        return ok;
    }
    return false;
}
}
