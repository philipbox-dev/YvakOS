// ЫвакОС - строки пикселей на SSE2: смешивание, копирование в видеопамять, уменьшение вдвое.
// SSE2 есть на любом x86-64, поэтому отдельной ветки для старых процессоров не нужно.
// Результат смешивания обязан совпадать с over() до бита: тест сверяет их на случайных точках.
#pragma once
#include <emmintrin.h>
#include "core.hpp"

namespace yvak::ui::blit {
constexpr u32 OPAQUE = 0xFF000000u;

inline __m128i over4(__m128i dst, __m128i src) {
    __m128i a = _mm_srli_epi32(src, 24);
    __m128i inv32 = _mm_sub_epi32(_mm_sub_epi32(_mm_set1_epi32(256), a), _mm_srli_epi32(a, 7));
    __m128i inv = _mm_or_si128(inv32, _mm_slli_epi32(inv32, 16));
    __m128i mask = _mm_set1_epi32(0x00FF00FF);
    __m128i rb = _mm_srli_epi16(_mm_mullo_epi16(_mm_and_si128(dst, mask), inv), 8);
    __m128i ag = _mm_andnot_si128(mask, _mm_mullo_epi16(_mm_and_si128(_mm_srli_epi32(dst, 8), mask), inv));
    __m128i blended = _mm_add_epi32(src, _mm_or_si128(rb, ag));
    __m128i none = _mm_cmpeq_epi32(a, _mm_setzero_si128());
    return _mm_or_si128(_mm_and_si128(none, dst), _mm_andnot_si128(none, blended));
}

inline bool allZero(__m128i v) { return _mm_movemask_epi8(_mm_cmpeq_epi32(v, _mm_setzero_si128())) == 0xFFFF; }
inline bool allOpaque(__m128i v) {
    __m128i full = _mm_set1_epi32((int)OPAQUE);
    return _mm_movemask_epi8(_mm_cmpeq_epi32(_mm_and_si128(v, full), full)) == 0xFFFF;
}

// Буфер приложения может быть полупрозрачным. Здесь сохраняю альфу,
// в отличие от blendRow, который пишет в непрозрачный кадр монитора.
inline void compositeRow(u32* dst, const u32* src, int n) {
    int i = 0;
    for (; i + 4 <= n; i += 4) {
        __m128i s = _mm_loadu_si128(reinterpret_cast<const __m128i*>(src + i));
        __m128i* d = reinterpret_cast<__m128i*>(dst + i);
        _mm_storeu_si128(d, allOpaque(s) ? s : over4(_mm_loadu_si128(d), s));
    }
    for (; i < n; ++i) dst[i] = over(dst[i], src[i]);
}

// Масштабирование видео ближайшим пикселем. В начале строки fx уже
// учитывает отсечение слева. Шаг 16.16 совпадает с Painter::blitScaled.
inline void nearestRow(u32* dst, const u32* src, int n, i64 fx, i64 step) {
    int i = 0;
    for (; i+4 <= n; i+=4, fx+=4*step) {
        __m128i s = _mm_setr_epi32(src[fx>>16], src[(fx+step)>>16],
                                   src[(fx+2*step)>>16], src[(fx+3*step)>>16]);
        __m128i* d = reinterpret_cast<__m128i*>(dst+i);
        _mm_storeu_si128(d, allOpaque(s) ? s : over4(_mm_loadu_si128(d), s));
    }
    for (; i<n; ++i, fx+=step) dst[i] = over(dst[i], src[fx>>16]);
}

// Пустые точки оставляют то, что уже лежит: так рабочий стол не гоняет холст впустую.
inline void blendRow(u32* dst, const u32* src, int n) {
    int i = 0;
    __m128i full = _mm_set1_epi32((int)OPAQUE);
    for (; i + 4 <= n; i += 4) {
        __m128i s = _mm_loadu_si128(reinterpret_cast<const __m128i*>(src + i));
        if (allZero(s)) continue;
        __m128i* d = reinterpret_cast<__m128i*>(dst + i);
        __m128i keep = _mm_cmpeq_epi32(s, _mm_setzero_si128());
        __m128i old = _mm_loadu_si128(d);
        __m128i mixed = allOpaque(s) ? s : over4(_mm_or_si128(old, full), s);
        _mm_storeu_si128(d, _mm_or_si128(_mm_and_si128(keep, old), _mm_andnot_si128(keep, _mm_or_si128(mixed, full))));
    }
    for (; i < n; ++i) if (src[i]) dst[i] = over(dst[i] | OPAQUE, src[i]) | OPAQUE;
}

// То же поверх подложки темы: всё, что под окном, заменяется материалом.
inline void blendRowOn(u32* dst, const u32* src, const u32* under, int n) {
    int i = 0;
    __m128i full = _mm_set1_epi32((int)OPAQUE);
    for (; i + 4 <= n; i += 4) {
        __m128i s = _mm_loadu_si128(reinterpret_cast<const __m128i*>(src + i));
        if (allZero(s)) continue;
        __m128i u = _mm_or_si128(_mm_loadu_si128(reinterpret_cast<const __m128i*>(under + i)), full);
        __m128i* d = reinterpret_cast<__m128i*>(dst + i);
        __m128i keep = _mm_cmpeq_epi32(s, _mm_setzero_si128());
        __m128i mixed = _mm_or_si128(over4(u, s), full);
        _mm_storeu_si128(d, _mm_or_si128(_mm_and_si128(keep, _mm_loadu_si128(d)), _mm_andnot_si128(keep, mixed)));
    }
    for (; i < n; ++i) if (src[i]) dst[i] = over(under[i] | OPAQUE, src[i]) | OPAQUE;
}

inline void blendSolid(u32* dst, u32 color, int n) {
    if (!color) return;
    int i = 0;
    __m128i full = _mm_set1_epi32((int)OPAQUE), c = _mm_set1_epi32((int)color);
    for (; i + 4 <= n; i += 4) {
        __m128i* d = reinterpret_cast<__m128i*>(dst + i);
        _mm_storeu_si128(d, _mm_or_si128(over4(_mm_or_si128(_mm_loadu_si128(d), full), c), full));
    }
    for (; i < n; ++i) dst[i] = over(dst[i] | OPAQUE, color) | OPAQUE;
}

// В видеопамять, отображённую как WC, быстрее всего пишут movntdq целыми строками.
inline void streamRow(volatile u32* dst, const u32* src, u64 n) {
    u64 i = 0;
    for (; i < n && ((u64)(dst + i) & 15); ++i) dst[i] = src[i];
    for (; i + 4 <= n; i += 4) {
        __m128i v = _mm_loadu_si128(reinterpret_cast<const __m128i*>(src + i));
        _mm_stream_si128(reinterpret_cast<__m128i*>(const_cast<u32*>(dst + i)), v);
    }
    for (; i < n; ++i) dst[i] = src[i];
    _mm_sfence();
}

// Две строки исходника в одну строку экрана, среднее четырёх точек.
inline void halveRow(volatile u32* dst, const u32* row0, const u32* row1, u64 n) {
    u64 i = 0;
    constexpr u32 HIGH = 0xFCFCFC, LOW = 0x030303;
    auto one = [&](u64 k) {
        u32 p = row0[k * 2], q = row0[k * 2 + 1], r = row1[k * 2], s = row1[k * 2 + 1];
        u32 high = ((p & HIGH) >> 2) + ((q & HIGH) >> 2) + ((r & HIGH) >> 2) + ((s & HIGH) >> 2);
        u32 low = (((p & LOW) + (q & LOW) + (r & LOW) + (s & LOW)) >> 2) & LOW;
        dst[k] = high + low;
    };
    for (; i < n && ((u64)(dst + i) & 15); ++i) one(i);
    for (; i + 4 <= n; i += 4) {
        const __m128i* a = reinterpret_cast<const __m128i*>(row0 + i * 2);
        const __m128i* b = reinterpret_cast<const __m128i*>(row1 + i * 2);
        __m128i low = _mm_avg_epu8(_mm_loadu_si128(a), _mm_loadu_si128(b));
        __m128i high = _mm_avg_epu8(_mm_loadu_si128(a + 1), _mm_loadu_si128(b + 1));
        __m128 l = _mm_castsi128_ps(low), h = _mm_castsi128_ps(high);
        __m128i even = _mm_castps_si128(_mm_shuffle_ps(l, h, _MM_SHUFFLE(2, 0, 2, 0)));
        __m128i odd = _mm_castps_si128(_mm_shuffle_ps(l, h, _MM_SHUFFLE(3, 1, 3, 1)));
        _mm_stream_si128(reinterpret_cast<__m128i*>(const_cast<u32*>(dst + i)), _mm_avg_epu8(even, odd));
    }
    for (; i < n; ++i) one(i);
    _mm_sfence();
}
}
