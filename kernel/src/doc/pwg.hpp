// ЫвакОС - PWG-растр (PWG 5102.4): страницы картинкой, как их принимают сетевые принтеры.
// Строки сжаты повторами. Чистая логика, проверяется на хосте (tests/test_print.cpp).
#pragma once
#include "../types.h"
#include "../lib/string.h"

namespace yvak::doc {
using PwgSink = bool (*)(void* ctx, const u8* d, u64 n);

struct PwgPage {
    int width = 0, height = 0, dpi = 300;        // в точках принтера
    int points[2] = { 595, 842 };                // лист в пунктах
    const char* sizeName = "iso_a4_210x297mm";
    bool color = false;                          // sRGB, иначе серый
    bool inkBlack = false;                       // серый, где 255 - чёрный (black_8)
    bool duplex = false;
    bool flipX = false, flipY = false;           // так принтер ждёт оборот листа
    int pages = 0;
};

class PwgWriter {
public:
    PwgWriter(PwgSink sink, void* ctx) : sink_(sink), ctx_(ctx) {}
    bool start() { return out((const u8*)"RaS2", 4); }

    bool beginPage(const PwgPage& p) {
        u8 h[1796]; memset(h, 0, sizeof(h));
        auto text = [&](int at, const char* s) { for (int i = 0; s[i] && i < 63; ++i) h[at + i] = (u8)s[i]; };
        auto num = [&](int at, u32 v) { h[at] = (u8)(v >> 24); h[at + 1] = (u8)(v >> 16); h[at + 2] = (u8)(v >> 8); h[at + 3] = (u8)v; };
        bpp_ = p.color ? 3 : 1;
        line_ = p.width * bpp_;
        text(0, "PwgRaster");
        num(272, p.duplex); num(276, (u32)p.dpi); num(280, (u32)p.dpi); num(340, 1);
        num(352, (u32)p.points[0]); num(356, (u32)p.points[1]);
        num(372, (u32)p.width); num(376, (u32)p.height);
        num(384, 8); num(388, (u32)bpp_ * 8); num(392, (u32)line_);
        num(400, p.color ? 19 : p.inkBlack ? 3 : 18);
        num(420, (u32)bpp_);
        num(452, (u32)p.pages); num(456, p.flipX ? (u32)-1 : 1); num(460, p.flipY ? (u32)-1 : 1);
        num(464 + 8, (u32)p.width); num(464 + 12, (u32)p.height);      // где на листе есть картинка
        text(1732, p.sizeName);
        same_ = 0;
        return out(h, sizeof(h));
    }

    // Строка картинки. prev и cur - два буфера хозяина: одинаковые строки уходят одним разом.
    bool row(const u8* cur, u8* prev) {
        if (same_ && same_ < 256 && !memcmp(cur, prev, (u64)line_)) { ++same_; return true; }
        if (same_ && !flush(prev)) return false;
        memcpy(prev, cur, (u64)line_);
        same_ = 1;
        return true;
    }
    bool endPage(const u8* prev) { bool ok = !same_ || flush(prev); same_ = 0; return ok; }

private:
    PwgSink sink_; void* ctx_;
    int bpp_ = 1, line_ = 0, same_ = 0;

    bool out(const u8* d, u64 n) { return sink_(ctx_, d, n); }
    bool eq(const u8* a, const u8* b) const { for (int i = 0; i < bpp_; ++i) if (a[i] != b[i]) return false; return true; }
    bool flush(const u8* d) {
        u8 b[1 + 128 * 3];
        b[0] = (u8)(same_ - 1);
        if (!out(b, 1)) return false;
        const int n = line_ / bpp_;
        for (int i = 0; i < n;) {
            int k = 1;
            while (i + k < n && k < 128 && eq(d + (i + k) * bpp_, d + i * bpp_)) ++k;
            if (k > 1 || i + 1 == n) {
                b[0] = (u8)(k - 1); memcpy(b + 1, d + i * bpp_, (u64)bpp_);
                if (!out(b, 1 + (u64)bpp_)) return false;
                i += k;
                continue;
            }
            // Разные точки подряд: до первой пары одинаковых.
            while (i + k < n && k < 128 && !(i + k + 1 < n && eq(d + (i + k) * bpp_, d + (i + k + 1) * bpp_))) ++k;
            if (k == 1) { b[0] = 0; memcpy(b + 1, d + i * bpp_, (u64)bpp_); }
            else { b[0] = (u8)(257 - k); memcpy(b + 1, d + i * bpp_, (u64)k * (u64)bpp_); }
            if (!out(b, 1 + (u64)k * (u64)bpp_)) return false;
            i += k;
        }
        return true;
    }
};
}
