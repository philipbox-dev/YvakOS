// ЫвакОС - кодировщик JPEG: базовый режим, YCbCr 4:2:0. Нужен, чтобы отправлять
// картинки в Телеграм фотографиями: сервер ждёт именно JPEG, а PNG со снимка экрана
// весит в десятки раз больше.
#include "image.hpp"
#include "../lib/string.h"

namespace yvak::ui {
namespace {
const u8 ZIGZAG[64] = {
    0, 1, 8, 16, 9, 2, 3, 10, 17, 24, 32, 25, 18, 11, 4, 5, 12, 19, 26, 33, 40, 48, 41, 34, 27, 20, 13, 6, 7, 14, 21, 28,
    35, 42, 49, 56, 57, 50, 43, 36, 29, 22, 15, 23, 30, 37, 44, 51, 58, 59, 52, 45, 38, 31, 39, 46, 53, 60, 61, 54, 47, 55, 62, 63,
};
const u8 Q_LUMA[64] = {
    16, 11, 10, 16, 24, 40, 51, 61, 12, 12, 14, 19, 26, 58, 60, 55, 14, 13, 16, 24, 40, 57, 69, 56, 14, 17, 22, 29, 51, 87, 80, 62,
    18, 22, 37, 56, 68, 109, 103, 77, 24, 35, 55, 64, 81, 104, 113, 92, 49, 64, 78, 87, 103, 121, 120, 101, 72, 92, 95, 98, 112, 100, 103, 99,
};
const u8 Q_CHROMA[64] = {
    17, 18, 24, 47, 99, 99, 99, 99, 18, 21, 26, 66, 99, 99, 99, 99, 24, 26, 56, 99, 99, 99, 99, 99, 47, 66, 99, 99, 99, 99, 99, 99,
    99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99,
};
// Стандартные таблицы Хаффмана из приложения K спецификации.
const u8 DC_L_BITS[16] = { 0, 1, 5, 1, 1, 1, 1, 1, 1, 0, 0, 0, 0, 0, 0, 0 };
const u8 DC_C_BITS[16] = { 0, 3, 1, 1, 1, 1, 1, 1, 1, 1, 1, 0, 0, 0, 0, 0 };
const u8 DC_VALS[12] = { 0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11 };
const u8 AC_L_BITS[16] = { 0, 2, 1, 3, 3, 2, 4, 3, 5, 5, 4, 4, 0, 0, 1, 125 };
const u8 AC_L_VALS[162] = {
    0x01, 0x02, 0x03, 0x00, 0x04, 0x11, 0x05, 0x12, 0x21, 0x31, 0x41, 0x06, 0x13, 0x51, 0x61, 0x07, 0x22, 0x71, 0x14, 0x32, 0x81, 0x91, 0xa1, 0x08,
    0x23, 0x42, 0xb1, 0xc1, 0x15, 0x52, 0xd1, 0xf0, 0x24, 0x33, 0x62, 0x72, 0x82, 0x09, 0x0a, 0x16, 0x17, 0x18, 0x19, 0x1a, 0x25, 0x26, 0x27, 0x28,
    0x29, 0x2a, 0x34, 0x35, 0x36, 0x37, 0x38, 0x39, 0x3a, 0x43, 0x44, 0x45, 0x46, 0x47, 0x48, 0x49, 0x4a, 0x53, 0x54, 0x55, 0x56, 0x57, 0x58, 0x59,
    0x5a, 0x63, 0x64, 0x65, 0x66, 0x67, 0x68, 0x69, 0x6a, 0x73, 0x74, 0x75, 0x76, 0x77, 0x78, 0x79, 0x7a, 0x83, 0x84, 0x85, 0x86, 0x87, 0x88, 0x89,
    0x8a, 0x92, 0x93, 0x94, 0x95, 0x96, 0x97, 0x98, 0x99, 0x9a, 0xa2, 0xa3, 0xa4, 0xa5, 0xa6, 0xa7, 0xa8, 0xa9, 0xaa, 0xb2, 0xb3, 0xb4, 0xb5, 0xb6,
    0xb7, 0xb8, 0xb9, 0xba, 0xc2, 0xc3, 0xc4, 0xc5, 0xc6, 0xc7, 0xc8, 0xc9, 0xca, 0xd2, 0xd3, 0xd4, 0xd5, 0xd6, 0xd7, 0xd8, 0xd9, 0xda, 0xe1, 0xe2,
    0xe3, 0xe4, 0xe5, 0xe6, 0xe7, 0xe8, 0xe9, 0xea, 0xf1, 0xf2, 0xf3, 0xf4, 0xf5, 0xf6, 0xf7, 0xf8, 0xf9, 0xfa,
};
const u8 AC_C_BITS[16] = { 0, 2, 1, 2, 4, 4, 3, 4, 7, 5, 4, 4, 0, 1, 2, 119 };
const u8 AC_C_VALS[162] = {
    0x00, 0x01, 0x02, 0x03, 0x11, 0x04, 0x05, 0x21, 0x31, 0x06, 0x12, 0x41, 0x51, 0x07, 0x61, 0x71, 0x13, 0x22, 0x32, 0x81, 0x08, 0x14, 0x42, 0x91,
    0xa1, 0xb1, 0xc1, 0x09, 0x23, 0x33, 0x52, 0xf0, 0x15, 0x62, 0x72, 0xd1, 0x0a, 0x16, 0x24, 0x34, 0xe1, 0x25, 0xf1, 0x17, 0x18, 0x19, 0x1a, 0x26,
    0x27, 0x28, 0x29, 0x2a, 0x35, 0x36, 0x37, 0x38, 0x39, 0x3a, 0x43, 0x44, 0x45, 0x46, 0x47, 0x48, 0x49, 0x4a, 0x53, 0x54, 0x55, 0x56, 0x57, 0x58,
    0x59, 0x5a, 0x63, 0x64, 0x65, 0x66, 0x67, 0x68, 0x69, 0x6a, 0x73, 0x74, 0x75, 0x76, 0x77, 0x78, 0x79, 0x7a, 0x82, 0x83, 0x84, 0x85, 0x86, 0x87,
    0x88, 0x89, 0x8a, 0x92, 0x93, 0x94, 0x95, 0x96, 0x97, 0x98, 0x99, 0x9a, 0xa2, 0xa3, 0xa4, 0xa5, 0xa6, 0xa7, 0xa8, 0xa9, 0xaa, 0xb2, 0xb3, 0xb4,
    0xb5, 0xb6, 0xb7, 0xb8, 0xb9, 0xba, 0xc2, 0xc3, 0xc4, 0xc5, 0xc6, 0xc7, 0xc8, 0xc9, 0xca, 0xd2, 0xd3, 0xd4, 0xd5, 0xd6, 0xd7, 0xd8, 0xd9, 0xda,
    0xe2, 0xe3, 0xe4, 0xe5, 0xe6, 0xe7, 0xe8, 0xe9, 0xea, 0xf2, 0xf3, 0xf4, 0xf5, 0xf6, 0xf7, 0xf8, 0xf9, 0xfa,
};

struct Code { u16 bits; u8 len; };

struct Writer {
    u8* buf;
    u64 cap, n = 0;
    u32 acc = 0;
    int nbits = 0;
    bool over = false;
    void byte(u8 b) { if (n < cap) buf[n++] = b; else over = true; }
    void word(u32 v) { byte((u8)(v >> 8)); byte((u8)v); }
    void bytes(const u8* p, int c) { for (int i = 0; i < c; ++i) byte(p[i]); }
    void put(u32 bits, int len) {
        acc = acc << len | (bits & ((1u << len) - 1));
        nbits += len;
        while (nbits >= 8) {
            u8 b = (u8)(acc >> (nbits - 8));
            byte(b);
            if (b == 0xFF) byte(0);    // в потоке FF без нуля читается как маркер
            nbits -= 8;
        }
    }
    void flush() { if (nbits) put(0x7F, 8 - nbits); }
};

void buildCodes(const u8* bits, const u8* vals, Code* out) {
    u32 code = 0;
    int k = 0;
    for (int len = 1; len <= 16; ++len) {
        for (int i = 0; i < bits[len - 1]; ++i, ++k) { out[vals[k]] = Code{ (u16)code, (u8)len }; ++code; }
        code <<= 1;
    }
}

void writeQuant(Writer& w, int id, const u8* q) {
    w.word(0xFFDB); w.word(67); w.byte((u8)id);
    for (int i = 0; i < 64; ++i) w.byte(q[ZIGZAG[i]]);
}

void writeHuff(Writer& w, int tc, const u8* bits, const u8* vals, int nvals) {
    w.word(0xFFC4); w.word(19 + nvals); w.byte((u8)tc);
    w.bytes(bits, 16);
    w.bytes(vals, nvals);
}

void fdct(float* d) {
    for (int pass = 0; pass < 2; ++pass) {
        int step = pass ? 8 : 1, next = pass ? 1 : 8;
        for (int i = 0; i < 8; ++i) {
            float* p = d + i * next;
            float d0 = p[0], d1 = p[step], d2 = p[step * 2], d3 = p[step * 3], d4 = p[step * 4], d5 = p[step * 5], d6 = p[step * 6], d7 = p[step * 7];
            float t0 = d0 + d7, t7 = d0 - d7, t1 = d1 + d6, t6 = d1 - d6, t2 = d2 + d5, t5 = d2 - d5, t3 = d3 + d4, t4 = d3 - d4;
            float t10 = t0 + t3, t13 = t0 - t3, t11 = t1 + t2, t12 = t1 - t2;
            p[0] = t10 + t11;
            p[step * 4] = t10 - t11;
            float z1 = (t12 + t13) * 0.707106781f;
            p[step * 2] = t13 + z1;
            p[step * 6] = t13 - z1;
            t10 = t4 + t5; t11 = t5 + t6; t12 = t6 + t7;
            float z5 = (t10 - t12) * 0.382683433f, z2 = t10 * 0.541196100f + z5, z4 = t12 * 1.306562965f + z5, z3 = t11 * 0.707106781f;
            float z11 = t7 + z3, z13 = t7 - z3;
            p[step * 5] = z13 + z2;
            p[step * 3] = z13 - z2;
            p[step] = z11 + z4;
            p[step * 7] = z11 - z4;
        }
    }
}

struct Tables { Code dc[12], ac[256]; float q[64]; };

int bitLen(int v) { int n = 0; while (v) { ++n; v >>= 1; } return n; }

void block(Writer& w, float* d, const Tables& t, int& prevDc) {
    fdct(d);
    int z[64];
    for (int i = 0; i < 64; ++i) {
        float v = d[ZIGZAG[i]] * t.q[ZIGZAG[i]];
        z[i] = (int)(v < 0 ? v - 0.5f : v + 0.5f);
    }
    int diff = z[0] - prevDc;
    prevDc = z[0];
    int a = diff < 0 ? -diff : diff, nb = bitLen(a);
    w.put(t.dc[nb].bits, t.dc[nb].len);
    if (nb) w.put((u32)(diff < 0 ? diff + (1 << nb) - 1 : diff), nb);
    int last = 63;
    while (last > 0 && !z[last]) --last;
    int run = 0;
    for (int i = 1; i <= last; ++i) {
        if (!z[i]) { ++run; continue; }
        while (run >= 16) { w.put(t.ac[0xF0].bits, t.ac[0xF0].len); run -= 16; }
        int v = z[i], av = v < 0 ? -v : v;
        nb = bitLen(av);
        const Code& c = t.ac[run << 4 | nb];
        w.put(c.bits, c.len);
        w.put((u32)(v < 0 ? v + (1 << nb) - 1 : v), nb);
        run = 0;
    }
    if (last < 63) w.put(t.ac[0].bits, t.ac[0].len);
}

void scaledQuant(const u8* base, int quality, u8* out) {
    int s = quality < 50 ? 5000 / quality : 200 - quality * 2;
    for (int i = 0; i < 64; ++i) {
        int v = (base[i] * s + 50) / 100;
        out[i] = (u8)(v < 1 ? 1 : v > 255 ? 255 : v);
    }
}

void fillDivisors(const u8* q, float* out) {
    static const float AA[8] = { 1.0f, 1.387039845f, 1.306562965f, 1.175875602f, 1.0f, 0.785694958f, 0.541196100f, 0.275899379f };
    for (int r = 0; r < 8; ++r)
        for (int c = 0; c < 8; ++c) out[r * 8 + c] = 1.0f / (q[r * 8 + c] * AA[r] * AA[c] * 8.0f);
}

// Пиксель с прозрачностью кладём на белое: у JPEG альфы нет, а чёрный фон съел бы
// тёмный текст на снимке.
void toYcc(u32 px, float& y, float& cb, float& cr) {
    u32 a = px >> 24;
    float r = (float)((px >> 16 & 255) + 255 - a), g = (float)((px >> 8 & 255) + 255 - a), b = (float)((px & 255) + 255 - a);
    if (r > 255) r = 255;
    if (g > 255) g = 255;
    if (b > 255) b = 255;
    y = 0.299f * r + 0.587f * g + 0.114f * b - 128.0f;
    cb = -0.168736f * r - 0.331264f * g + 0.5f * b;
    cr = 0.5f * r - 0.418688f * g - 0.081312f * b;
}

void encodeMcu(Writer& w, const Surface& s, int mx, int my, const Tables& ly, const Tables& ch, int dc[3]) {
    float Y[16 * 16], Cb[16 * 16], Cr[16 * 16];
    for (int j = 0; j < 16; ++j) {
        const u32* row = s.row(imin(my + j, s.h - 1));
        for (int i = 0; i < 16; ++i) toYcc(row[imin(mx + i, s.w - 1)], Y[j * 16 + i], Cb[j * 16 + i], Cr[j * 16 + i]);
    }
    float b[64];
    for (int by = 0; by < 2; ++by)
        for (int bx = 0; bx < 2; ++bx) {
            for (int j = 0; j < 8; ++j)
                for (int i = 0; i < 8; ++i) b[j * 8 + i] = Y[(by * 8 + j) * 16 + bx * 8 + i];
            block(w, b, ly, dc[0]);
        }
    for (int c = 0; c < 2; ++c) {
        const float* src = c ? Cr : Cb;
        for (int j = 0; j < 8; ++j)
            for (int i = 0; i < 8; ++i) {
                const float* p = src + j * 2 * 16 + i * 2;
                b[j * 8 + i] = (p[0] + p[1] + p[16] + p[17]) * 0.25f;
            }
        block(w, b, ch, dc[c + 1]);
    }
}

void writeHeaders(Writer& w, int width, int height, const u8* ql, const u8* qc) {
    static const u8 JFIF[] = { 0xFF, 0xD8, 0xFF, 0xE0, 0, 16, 'J', 'F', 'I', 'F', 0, 1, 1, 0, 0, 1, 0, 1, 0, 0 };
    w.bytes(JFIF, sizeof(JFIF));
    writeQuant(w, 0, ql);
    writeQuant(w, 1, qc);
    w.word(0xFFC0); w.word(17); w.byte(8); w.word((u32)height); w.word((u32)width); w.byte(3);
    static const u8 COMP[] = { 1, 0x22, 0, 2, 0x11, 1, 3, 0x11, 1 };
    w.bytes(COMP, sizeof(COMP));
    writeHuff(w, 0x00, DC_L_BITS, DC_VALS, 12);
    writeHuff(w, 0x10, AC_L_BITS, AC_L_VALS, 162);
    writeHuff(w, 0x01, DC_C_BITS, DC_VALS, 12);
    writeHuff(w, 0x11, AC_C_BITS, AC_C_VALS, 162);
    w.word(0xFFDA); w.word(12); w.byte(3);
    static const u8 SOS[] = { 1, 0x00, 2, 0x11, 3, 0x11, 0, 63, 0 };
    w.bytes(SOS, sizeof(SOS));
}
}

u8* encodeJpeg(const Surface& s, int quality, u64& outSize) {
    outSize = 0;
    if (!s.px || s.w <= 0 || s.h <= 0 || s.w > 65535 || s.h > 65535) return nullptr;
    quality = iclamp(quality, 1, 100);
    // Даже на чистом шуме JPEG не выходит за три байта на пиксель, запас на заголовки.
    u64 cap = (u64)s.w * s.h * 3 + 4096;
    u8* buf = (u8*)allocBytes(cap);
    Tables* ly = (Tables*)allocBytes(sizeof(Tables) * 2);
    if (!buf || !ly) { if (buf) freeBytes(buf); if (ly) freeBytes(ly); return nullptr; }
    Tables* ch = ly + 1;
    u8 ql[64], qc[64];
    scaledQuant(Q_LUMA, quality, ql);
    scaledQuant(Q_CHROMA, quality, qc);
    fillDivisors(ql, ly->q);
    fillDivisors(qc, ch->q);
    buildCodes(DC_L_BITS, DC_VALS, ly->dc);
    buildCodes(AC_L_BITS, AC_L_VALS, ly->ac);
    buildCodes(DC_C_BITS, DC_VALS, ch->dc);
    buildCodes(AC_C_BITS, AC_C_VALS, ch->ac);
    Writer w{ buf, cap };
    writeHeaders(w, s.w, s.h, ql, qc);
    int dc[3] = { 0, 0, 0 };
    for (int y = 0; y < s.h; y += 16)
        for (int x = 0; x < s.w; x += 16) encodeMcu(w, s, x, y, *ly, *ch, dc);
    w.flush();
    w.word(0xFFD9);
    freeBytes(ly);
    if (w.over) { freeBytes(buf); return nullptr; }
    outSize = w.n;
    return buf;
}
}
