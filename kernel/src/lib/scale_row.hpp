// ЫвакОС - билинейный масштаб кадра по строкам: для экранов с дробным масштабом (125%,
// 175%), где холст рисуется вдвое подробнее и ужимается под родное разрешение. Раньше
// это шло по точке с пересчётом координат и записью в видеопамять по одной точке:
// 79 мс вывода на кадр на двух мониторах. Тест tests/test_scale_row.cpp.
// SSE2-часть (lerpRows, scaleChunk) годится только для файлов, собранных с SSE (ui/);
// framebuffer.cpp берёт отсюда скалярные функции, а кусок строки получает указателем.
#pragma once
#include <emmintrin.h>
#include "../types.h"

namespace yvak::scale {
// Столбец экрана -> (точка холста << 9) | вес правой соседки 0..256. Точка холста всегда
// не дальше предпоследней, чтобы соседка справа была в той же строке: последний столбец
// берёт её же с весом 256.
inline void buildColumns(u32* tab, int outW, int srcW) {
    if (srcW < 2) { for (int u = 0; u < outW; ++u) tab[u] = 0; return; }
    i64 step = ((i64)srcW << 16) / outW, maxX = (i64)(srcW - 1) << 16;
    for (int u = 0; u < outW; ++u) {
        i64 fx = u * step + step / 2 - 32768;
        fx = fx < 0 ? 0 : fx > maxX ? maxX : fx;
        int sx = (int)(fx >> 16);
        u32 tx = (u32)(fx >> 8) & 255;
        if (sx >= srcW - 1) { sx = srcW - 2; tx = 256; }
        tab[u] = ((u32)sx << 9) | tx;
    }
}

// Строка экрана v -> строка холста и вес нижней соседки (0 - соседка не нужна).
inline void rowOf(int v, int outH, int srcH, int& sy, u32& ty) {
    i64 step = ((i64)srcH << 16) / outH, maxY = (i64)(srcH - 1) << 16;
    i64 fy = v * step + step / 2 - 32768;
    fy = fy < 0 ? 0 : fy > maxY ? maxY : fy;
    sy = (int)(fy >> 16);
    ty = (u32)(fy >> 8) & 255;
    if (sy >= srcH - 1) { sy = srcH - 1; ty = 0; }
}

inline u32 mix(u32 a, u32 b, u32 t) {
    u32 it = 256 - t;
    u32 rb = (((a & 0xFF00FFu) * it + (b & 0xFF00FFu) * t) >> 8) & 0xFF00FFu;
    u32 g = (((a & 0x00FF00u) * it + (b & 0x00FF00u) * t) >> 8) & 0x00FF00u;
    return rb | g;
}

// out = row0 * (256 - t) + row1 * t по каналам, 4 точки за раз.
inline void lerpRows(u32* out, const u32* row0, const u32* row1, u32 t, int n) {
    int i = 0;
    __m128i w1 = _mm_set1_epi16((short)t), w0 = _mm_set1_epi16((short)(256 - t)), z = _mm_setzero_si128();
    for (; i + 4 <= n; i += 4) {
        __m128i a = _mm_loadu_si128(reinterpret_cast<const __m128i*>(row0 + i));
        __m128i b = _mm_loadu_si128(reinterpret_cast<const __m128i*>(row1 + i));
        __m128i lo = _mm_srli_epi16(_mm_add_epi16(_mm_mullo_epi16(_mm_unpacklo_epi8(a, z), w0),
                                                  _mm_mullo_epi16(_mm_unpacklo_epi8(b, z), w1)), 8);
        __m128i hi = _mm_srli_epi16(_mm_add_epi16(_mm_mullo_epi16(_mm_unpackhi_epi8(a, z), w0),
                                                  _mm_mullo_epi16(_mm_unpackhi_epi8(b, z), w1)), 8);
        _mm_storeu_si128(reinterpret_cast<__m128i*>(out + i), _mm_packus_epi16(lo, hi));
    }
    for (; i < n; ++i) out[i] = mix(row0[i], row1[i], t);
}

// out[k] = смесь src[x] и src[x + 1] по таблице, src начинается с точки холста base.
inline void scaleColumnsScalar(u32* out, const u32* src, int base, const u32* tab, int n) {
    for (int k = 0; k < n; ++k) {
        u32 e = tab[k];
        const u32* p = src + ((int)(e >> 9) - base);
        out[k] = mix(p[0], p[1], e & 511);
    }
}

// То же на SSE2, по 4 точки: пары соседок холста 8-байтовыми чтениями, веса (256 - t)
// на левую соседку и t на правую. Это была главная часть вывода на MateView: 9,8 млн
// точек по одной, горизонталь съедала 15 мс из 18. Совпадает со скалярной до бита.
inline void scaleColumns(u32* out, const u32* src, int base, const u32* tab, int n) {
    const __m128i z = _mm_setzero_si128(), c256 = _mm_set1_epi16(256), rgb = _mm_set1_epi32(0x00FFFFFF);
    auto pair = [&](u32 e) { return _mm_loadl_epi64(reinterpret_cast<const __m128i*>(src + ((int)(e >> 9) - base))); };
    int k = 0;
    for (; k + 4 <= n; k += 4) {
        u32 e0 = tab[k], e1 = tab[k + 1], e2 = tab[k + 2], e3 = tab[k + 3];
        __m128i p01 = _mm_unpacklo_epi64(pair(e0), pair(e1)), p23 = _mm_unpacklo_epi64(pair(e2), pair(e3));
        __m128i t = _mm_set_epi32((int)(e3 & 511), (int)(e2 & 511), (int)(e1 & 511), (int)(e0 & 511));
        t = _mm_packs_epi32(t, t);
        __m128i tt = _mm_unpacklo_epi16(t, t);
        __m128i t01 = _mm_unpacklo_epi32(tt, tt), t23 = _mm_unpackhi_epi32(tt, tt);   // t0 x4 t1 x4, t2 x4 t3 x4
        __m128i u01 = _mm_sub_epi16(c256, t01), u23 = _mm_sub_epi16(c256, t23);
        __m128i m0 = _mm_mullo_epi16(_mm_unpacklo_epi8(p01, z), _mm_unpacklo_epi64(u01, t01));
        __m128i m1 = _mm_mullo_epi16(_mm_unpackhi_epi8(p01, z), _mm_unpackhi_epi64(u01, t01));
        __m128i m2 = _mm_mullo_epi16(_mm_unpacklo_epi8(p23, z), _mm_unpacklo_epi64(u23, t23));
        __m128i m3 = _mm_mullo_epi16(_mm_unpackhi_epi8(p23, z), _mm_unpackhi_epi64(u23, t23));
        __m128i s01 = _mm_add_epi16(_mm_unpacklo_epi64(m0, m1), _mm_unpackhi_epi64(m0, m1));
        __m128i s23 = _mm_add_epi16(_mm_unpacklo_epi64(m2, m3), _mm_unpackhi_epi64(m2, m3));
        __m128i px = _mm_packus_epi16(_mm_srli_epi16(s01, 8), _mm_srli_epi16(s23, 8));
        _mm_storeu_si128(reinterpret_cast<__m128i*>(out + k), _mm_and_si128(px, rgb));
    }
    scaleColumnsScalar(out + k, src, base, tab + k, n - k);
}

// Кусок строки экрана из k столбцов: строки холста row0/row1 с весом ty, буфер mixed
// вмещает все задетые точки холста. Без SSE - то же самое по точке, медленнее.
inline void scaleChunkScalar(u32* out, const u32* row0, const u32* row1, u32 ty, const u32* tab, int k) {
    for (int j = 0; j < k; ++j) {
        u32 e = tab[j];
        int x = (int)(e >> 9);
        u32 a = row0[x], b = row0[x + 1];
        if (ty) { a = mix(a, row1[x], ty); b = mix(b, row1[x + 1], ty); }
        out[j] = mix(a, b, e & 511);
    }
}

inline void scaleChunk(u32* out, const u32* row0, const u32* row1, u32 ty, const u32* tab, int k, u32* mixed) {
    int s0 = (int)(tab[0] >> 9), s1 = (int)(tab[k - 1] >> 9) + 2;
    const u32* src = row0 + s0;
    if (ty) { lerpRows(mixed, row0 + s0, row1 + s0, ty, s1 - s0); src = mixed; }
    scaleColumns(out, src, s0, tab, k);
}
}
