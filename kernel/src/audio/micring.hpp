// ЫвакОС - кольцо микрофона: один пишет, читателей несколько, у каждого своя позиция.
// Отдельно от железа, чтобы проверить тестом на хосте (tests/test_micring.cpp).
#pragma once
#include "../types.h"

namespace yvak::audio {
// Моно, 16 бит, 48 кГц. Позиции - сквозные счётчики отсчётов, кольцо их режет по модулю.
template <u32 N>
struct MicRing {
    i16 buf[N] = {};
    volatile u64 written = 0;

    void push(const i16* s, u32 n) {
        u64 w = written;
        for (u32 i = 0; i < n; ++i) buf[(w + i) % N] = s[i];
        written = w + n;
    }
    // Читатель отстал больше, чем на кольцо: старое пропало, догоняет до свежего.
    u32 read(u64& pos, i16* out, u32 max) const {
        u64 w = written;
        if (w - pos > N) pos = w - N;
        u64 avail = w - pos;
        u32 n = avail < max ? (u32)avail : max;
        for (u32 i = 0; i < n; ++i) out[i] = buf[(pos + i) % N];
        pos += n;
        return n;
    }
    u32 available(u64 pos) const { u64 w = written; u64 a = w - pos; return a > N ? N : (u32)a; }
};

// Кадры с устройства (1-2 канала, 16 или 24 бита, любая частота) в моно 48 кГц.
// frac - дробная позиция пересчёта между вызовами (16.16), last - последний отсчёт.
struct MicConvert {
    u32 frac = 0;
    i32 last = 0;
    // Возвращает число отсчётов в out (не больше cap).
    u32 run(const u8* in, u32 frames, int ch, int bytes, u32 rate, i16* out, u32 cap) {
        if (!rate || ch < 1 || (bytes != 2 && bytes != 3)) return 0;
        u32 step = (u32)((((u64)rate << 16) + 24000) / 48000);   // шаг по входу на выходной отсчёт
        u32 o = 0;
        for (u32 f = 0; f < frames; ++f) {
            i32 sum = 0;
            for (int c = 0; c < ch; ++c) {
                const u8* p = in + ((u64)f * ch + c) * bytes;
                i32 v = bytes == 2 ? (i16)(p[0] | (p[1] << 8)) : (i16)(p[1] | (p[2] << 8));
                sum += v;
            }
            i32 cur = sum / ch;
            // Линейный пересчёт: выдаём отсчёты, пока позиция внутри этого входного кадра.
            while (frac < 65536 && o < cap) {
                out[o++] = (i16)(last + (((i64)(cur - last) * frac) >> 16));
                frac += step;
            }
            if (frac < 65536) break;        // буфер кончился: остаток кадров теряем, а не портим
            frac -= 65536;
            last = cur;
        }
        return o;
    }
};
}
