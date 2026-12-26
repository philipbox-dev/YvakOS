// ЫвакОС - звуки эффектов закрытия окна: звон стекла, всплеск, треск огня, взрыв.
// Синтез из шума и тонов в целых числах (звук собран без SSE), стерео 48 кГц.
// Чистая функция без кучи и устройств, её проверяет tests/test_fxsound.cpp.
#pragma once
#include "../types.h"

namespace yvak::audio::fxsound {
enum Kind { GLASS, WATER, FIRE, BOOM, KIND_COUNT };
constexpr u32 RATE = 48000;

inline u32 lengthMs(int k) {
    switch (k) {
        case GLASS: return 1150;
        case WATER: return 950;
        case FIRE:  return 1400;
        case BOOM:  return 1700;
        default:    return 0;
    }
}
inline u32 frames(int k) { return RATE * lengthMs(k) / 1000; }

namespace detail {
struct Rng {
    u32 s;
    u32 next() { s ^= s << 13; s ^= s >> 17; s ^= s << 5; return s; }
    i32 noise() { return (i32)(next() >> 16) - 32768; }          // -32768..32767
    u32 below(u32 n) { return n ? next() % n : 0; }
};

// Синус по фазе (u32 на оборот): парабола 4x(1-|x|), значения около +-32768.
inline i32 sine(u32 phase) {
    i32 x = (i32)(phase >> 16) - 32768;                       // -1..1 в Q15
    x = x < 0 ? x + 32768 : x - 32768;                        // сдвиг на полоборота, чтобы sine(0) = 0
    i32 ax = x < 0 ? -x : x;
    return (i32)(((i64)4 * x * (32768 - ax)) >> 15);
}
inline u32 step(u32 hz) { return (u32)(((u64)hz << 32) / RATE); }

// Однополюсный фильтр: a в Q15 (больше - выше срез).
struct Low {
    i32 y = 0;
    i32 run(i32 x, i32 a) { y += (i32)(((i64)(x - y) * a) >> 15); return y; }
};

// Затухание: множитель на каждую выборку, чтобы громкость падала в e раз за ms.
inline i32 decayFor(u32 ms) {
    // 1 - 1/(ms*48): в Q15 это 32768 - 32768/(ms*48); при малых ms не меньше половины.
    u32 n = ms * (RATE / 1000);
    i32 d = 32768 - (i32)(32768 / (n ? n : 1));
    return d < 16384 ? 16384 : d;
}

inline void addSample(i32* acc, u32 i, i32 l, i32 r) { acc[2 * i] += l; acc[2 * i + 1] += r; }

// Звенящий осколок: тон с быстрым затуханием, панорама от -256 до 256.
inline void ping(i32* acc, u32 total, u32 at, u32 hz, i32 amp, u32 decayMs, i32 pan) {
    // Основной тон и негармоничный обертон в 2,7 раза выше: так звенит стекло, а не флейта.
    u32 ph = 0, ph2 = 0, st = step(hz), st2 = step(hz * 27 / 10);
    i32 env = amp, d = decayFor(decayMs);
    for (u32 i = at; i < total && env > 8; ++i) {
        i32 v = (i32)(((i64)(sine(ph) + sine(ph2) / 3) * env) >> 15);
        ph += st; ph2 += st2;
        addSample(acc, i, v * (256 - pan) >> 8, v * (256 + pan) >> 8);
        env = (i32)(((i64)env * d) >> 15);
    }
}

inline void glass(i32* acc, u32 total, Rng& rng) {
    // Удар: короткий яркий шум, срезанный снизу.
    Low lo;
    i32 env = 30000, d = decayFor(18);
    for (u32 i = 0; i < total && env > 8; ++i) {
        i32 n = rng.noise();
        i32 hi = n - lo.run(n, 6000);
        i32 v = (i32)(((i64)hi * env) >> 15);
        addSample(acc, i, v, v);
        env = (i32)(((i64)env * d) >> 15);
    }
    // Осколки: первые звенят сразу, остальные падают на пол позже и тише.
    for (int k = 0; k < 26; ++k) {
        u32 at = k < 6 ? rng.below(RATE / 25) : RATE / 8 + rng.below(RATE * 7 / 10);
        u32 hz = 2600 + rng.below(5200);
        i32 amp = k < 6 ? 9000 + (i32)rng.below(5000) : 3000 + (i32)rng.below(6000);
        ping(acc, total, at, hz, amp, 40 + rng.below(110), (i32)rng.below(400) - 200);
    }
}

inline void water(i32* acc, u32 total, Rng& rng) {
    // Всплеск: шум через фильтр, быстрая атака и спад.
    Low a, b;
    for (u32 i = 0; i < total; ++i) {
        u32 ms = i / (RATE / 1000);
        i32 env = ms < 25 ? (i32)(ms * 26000 / 25) : (i32)(26000 * 450 / (ms + 425)) - 9000;
        if (env <= 0) break;
        i32 n = rng.noise();
        i32 v = b.run(a.run(n, 9000), 12000);
        v = (i32)(((i64)v * env) >> 14);
        addSample(acc, i, v, v * 7 / 8);
    }
    // Пузырьки: короткие тона, которые быстро уходят вверх.
    for (int k = 0; k < 14; ++k) {
        u32 at = RATE / 20 + rng.below(RATE * 6 / 10);
        u32 len = RATE * (25 + rng.below(50)) / 1000;
        u32 f0 = 250 + rng.below(500), f1 = f0 * 3;
        i32 pan = (i32)rng.below(360) - 180, amp = 5000 + (i32)rng.below(5000);
        u32 ph = 0;
        for (u32 j = 0; j < len && at + j < total; ++j) {
            u32 hz = f0 + (f1 - f0) * j / len;
            ph += step(hz);
            i32 env = (i32)((i64)amp * (len - j) / len);
            i32 v = (i32)(((i64)sine(ph) * env) >> 15);
            addSample(acc, at + j, v * (256 - pan) >> 8, v * (256 + pan) >> 8);
        }
    }
}

inline void fire(i32* acc, u32 total, Rng& rng) {
    // Гул пламени: низкий шум, нарастает и уходит.
    Low a, b;
    for (u32 i = 0; i < total; ++i) {
        u32 pos = (u32)((u64)i * 1000 / total);              // 0..999
        i32 env = pos < 250 ? (i32)(pos * 14000 / 250) : (i32)((1000 - pos) * 14000 / 750);
        i32 v = b.run(a.run(rng.noise(), 1800), 2600);
        v = (i32)(((i64)v * env) >> 13);
        addSample(acc, i, v, v);
    }
    // Треск: щелчки шума по 1-4 мс, гуще в середине.
    for (int k = 0; k < 70; ++k) {
        u32 at = rng.below(total * 9 / 10);
        u32 len = RATE * (1 + rng.below(4)) / 1000;
        i32 amp = 6000 + (i32)rng.below(16000), pan = (i32)rng.below(400) - 200;
        Low lo;
        for (u32 j = 0; j < len && at + j < total; ++j) {
            i32 n = rng.noise();
            i32 hi = n - lo.run(n, 9000);
            i32 v = (i32)((i64)hi * amp / 32768 * (i32)(len - j) / (i32)len);
            addSample(acc, at + j, v * (256 - pan) >> 8, v * (256 + pan) >> 8);
        }
    }
}

inline void boom(i32* acc, u32 total, Rng& rng) {
    Low a, b, c;
    u32 ph = 0;
    for (u32 i = 0; i < total; ++i) {
        u32 ms = i / (RATE / 1000);
        // Удар и долгий раскат: срез фильтра опускается, громкость падает медленно.
        i32 cut = ms < 40 ? 16000 : ms < 300 ? 5200 - (i32)ms * 10 : 2200;
        i32 env = ms < 6 ? (i32)(ms * 32000 / 6) : (i32)(32000LL * 260 / (ms + 254));
        env -= 4000;
        if (env <= 0) break;
        i32 n = rng.noise();
        i32 v = c.run(b.run(a.run(n, cut), cut), cut + 2000);
        v = (i32)(((i64)v * env) >> 13);
        // Низ: 60 -> 28 Гц.
        u32 hz = ms < 500 ? 60 - ms * 32 / 500 : 28;
        ph += step(hz);
        i32 sub = (i32)(((i64)sine(ph) * env) >> 15);
        i32 l = v + sub, r = v * 15 / 16 + sub;
        addSample(acc, i, l, r);
    }
    // Обломки: несколько глухих ударов после раската.
    for (int k = 0; k < 8; ++k) {
        u32 at = RATE / 4 + rng.below(RATE);
        i32 env = 5000 + (i32)rng.below(5000), d = decayFor(30);
        Low lo;
        i32 pan = (i32)rng.below(400) - 200;
        for (u32 j = at; j < total && env > 8; ++j) {
            i32 v = (i32)(((i64)lo.run(rng.noise(), 3000) * env) >> 13);
            addSample(acc, j, v * (256 - pan) >> 8, v * (256 + pan) >> 8);
            env = (i32)(((i64)env * d) >> 15);
        }
    }
}
}

// Нарисовать звук в out (стерео, frames(k) кадров). acc - рабочий буфер на 2*frames(k) i32.
inline bool render(int k, i16* out, i32* acc, u32 seed) {
    u32 n = frames(k);
    if (!n || !out || !acc) return false;
    for (u32 i = 0; i < 2 * n; ++i) acc[i] = 0;
    detail::Rng rng{ seed ? seed : 0x9E3779B9u };
    switch (k) {
        case GLASS: detail::glass(acc, n, rng); break;
        case WATER: detail::water(acc, n, rng); break;
        case FIRE:  detail::fire(acc, n, rng); break;
        case BOOM:  detail::boom(acc, n, rng); break;
        default: return false;
    }
    // Мягкий потолок вместо обрезки: громкие места сжимаются, тихие не трогаются.
    for (u32 i = 0; i < 2 * n; ++i) {
        i32 v = acc[i];
        i32 a = v < 0 ? -v : v;
        if (a > 24000) a = 24000 + (a - 24000) / 4;
        if (a > 32000) a = 32000;
        out[i] = (i16)(v < 0 ? -a : a);
    }
    return true;
}
}
