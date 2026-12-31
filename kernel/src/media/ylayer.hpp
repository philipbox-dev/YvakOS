// ЫвакЛейер - свой звуковой кодек. Общая часть кодера и декодера: таблицы, косинусное
// преобразование, арифметическое кодирование, запись спектра. Формат описан в docs/ylayer.md.
//
// Всё в целых числах: второй слой хранит разницу с тем, что даст первый, и она сойдётся
// только если первый слой на любой машине распакуется одинаково до бита.
#pragma once
#include "../types.h"

namespace yvak::media::yl {
constexpr int FRAME = 2048;                 // отсчётов в кадре
constexpr int GROUP = 32;                   // кадров в пачке: пачка распаковывается сама по себе
constexpr int SPLITS = 5;                   // кадр делится на 1, 2, 4, 8 или 16 блоков
constexpr int FRAC = 8;                     // дробных битов у отсчётов и спектра
constexpr int MAX_BANDS = 56, MAX_CH = 2;
constexpr int HEADER = 48, GROUP_HEADER = 16;
constexpr u32 VERSION = 1, MAX_RATE = 192000, MIN_RATE = 8000;
constexpr u32 GROUP_BYTES_MAX = 4u << 20;
constexpr u8 MAGIC[4] = { 'Y', 'L', 'Y', 'R' };
constexpr i64 SPEC_MAX = i64(1) << 28;      // предел спектра: порченый файл не переполнит счёт
constexpr u8 F_EXACT = 1;                   // есть второй слой

inline i64 clampTo(i64 v, i64 m) { return v > m ? m : v < -m ? -m : v; }
inline i16 sat16(i64 v) { return (i16)(v > 32767 ? 32767 : v < -32768 ? -32768 : v); }
inline u32 get32(const u8* p) { return p[0] | (u32)p[1] << 8 | (u32)p[2] << 16 | (u32)p[3] << 24; }
inline u64 get64(const u8* p) { return get32(p) | (u64)get32(p + 4) << 32; }
inline void set32(u8* p, u32 v) { for (int i = 0; i < 4; ++i) p[i] = (u8)(v >> (8 * i)); }
inline void set64(u8* p, u64 v) { set32(p, (u32)v); set32(p + 4, (u32)(v >> 32)); }

inline u32 crc32(const void* data, u64 n, u32 crc = 0) {
    struct Table {
        u32 t[256] = {};
        constexpr Table() { for (u32 i = 0; i < 256; ++i) { u32 c = i; for (int k = 0; k < 8; ++k) c = c & 1 ? 0xEDB88320u ^ c >> 1 : c >> 1; t[i] = c; } }
    };
    static constexpr Table T;
    const u8* p = static_cast<const u8*>(data);
    crc = ~crc;
    while (n--) crc = T.t[(crc ^ *p++) & 255] ^ crc >> 8;
    return ~crc;
}

// ---------------- Синус: sin(pi*m/8192), 28 дробных битов ----------------
constexpr int TRIG = 28, QUARTER = 4096;
struct Sine {
    i32 t[QUARTER + 1] = {};
    constexpr Sine() {
        constexpr i64 ONE = i64(1) << 30, PI = 3373259426;      // pi * 2^30
        for (int m = 0; m <= QUARTER; ++m) {
            // Ряд Тейлора. От половины четверти считаем косинус: оба ряда там короткие.
            const bool far = m > QUARTER / 2;
            const i64 x = (PI * (far ? QUARTER - m : m) + 4096) / 8192, xx = (x * x) >> 30;
            i64 term = far ? ONE : x, sum = term;
            for (int k = 1; k < 7; ++k) {
                const int a = far ? 2 * k - 1 : 2 * k;
                term = -((term * xx) >> 30) / (a * (a + 1));
                sum += term;
            }
            t[m] = (i32)((sum + 2) >> 2);
        }
    }
};
inline constexpr Sine SINE;
// Угол в долях pi/8192, от 0 до 2*pi.
inline i64 sinOf(int a) {
    const bool minus = a >= 2 * QUARTER;
    if (minus) a -= 2 * QUARTER;
    const i64 v = a <= QUARTER ? SINE.t[a] : SINE.t[2 * QUARTER - a];
    return minus ? -v : v;
}
inline i64 cosOf(int a) { a += QUARTER; return sinOf(a >= 4 * QUARTER ? a - 4 * QUARTER : a); }
inline i64 mulT(i64 v) { return (v + (i64(1) << (TRIG - 1))) >> TRIG; }

// ---------------- Косинусное преобразование DCT-IV ----------------
// Само себе обратное и сохраняет энергию: кодер и декодер зовут одно и то же. n от 128 до 2048.
class Dct {
public:
    void run(i64* x, int n) {
        const int m = n / 2, unit = FRAME / n;
        for (int i = 0; i < m; ++i) {
            const i64 a = x[2 * i], b = x[n - 1 - 2 * i], c = cosOf((4 * i + 1) * unit), s = sinOf((4 * i + 1) * unit);
            a_[i] = { mulT(a * c + b * s), mulT(b * c - a * s) };
        }
        const Cplx* y = fft(m);
        for (int i = 0; i < m; ++i) {
            const i64 c = cosOf(4 * i * unit), s = sinOf(4 * i * unit);
            x[2 * i] = mulT(y[i].r * c + y[i].i * s);
            x[n - 1 - 2 * i] = mulT(y[i].r * s - y[i].i * c);
        }
    }
private:
    struct Cplx { i64 r, i; };
    Cplx a_[FRAME / 2], b_[FRAME / 2];

    static Cplx turn(i64 r, i64 i, int w) { const i64 c = cosOf(w), s = sinOf(w); return { mulT(r * c + i * s), mulT(i * c - r * s) }; }
    // Преобразование Фурье без перестановок (Стокхем). Четвёрка делит на 2, пара - на корень из 2.
    const Cplx* fft(int n) {
        Cplx *x = a_, *y = b_;
        int stride = 1;
        for (; n >= 4; n /= 4, stride *= 4) {
            const int m = n / 4, unit = 4 * QUARTER / n;
            for (int p = 0; p < m; ++p) for (int q = 0; q < stride; ++q) {
                const Cplx a = x[q + stride * p], b = x[q + stride * (p + m)], c = x[q + stride * (p + 2 * m)], d = x[q + stride * (p + 3 * m)];
                const i64 er = a.r + c.r, ei = a.i + c.i, fr = a.r - c.r, fi = a.i - c.i;
                const i64 gr = b.r + d.r, gi = b.i + d.i, hr = b.r - d.r, hi = b.i - d.i;
                Cplx* o = y + q + stride * 4 * p;
                o[0] = { (er + gr + 1) >> 1, (ei + gi + 1) >> 1 };
                o[stride] = turn((fr + hi + 1) >> 1, (fi - hr + 1) >> 1, p * unit);
                o[2 * stride] = turn((er - gr + 1) >> 1, (ei - gi + 1) >> 1, 2 * p * unit);
                o[3 * stride] = turn((fr - hi + 1) >> 1, (fi + hr + 1) >> 1, 3 * p * unit);
            }
            Cplx* t = x; x = y; y = t;
        }
        if (n == 2) {
            const i64 h = SINE.t[QUARTER / 2];
            for (int q = 0; q < stride; ++q) {
                const Cplx a = x[q], b = x[q + stride];
                y[q] = { mulT((a.r + b.r) * h), mulT((a.i + b.i) * h) };
                y[q + stride] = { mulT((a.r - b.r) * h), mulT((a.i - b.i) * h) };
            }
            x = y;
        }
        return x;
    }
};

// ---------------- Перекрытие блоков ----------------
// На границе блоков соседние отсчёты поворачиваются парами, перекрытие не длиннее меньшего блока.
// edge указывает на первый отсчёт правого блока.
inline void overlap(i64* edge, int length, bool back) {
    const int half = length / 2, unit = 2 * FRAME / length;
    for (int i = 0; i < half; ++i) {
        const int w = QUARTER / 2 + (2 * i + 1) * unit / 2;     // от pi/4 до pi/2
        const i64 c = sinOf(w), s = back ? -cosOf(w) : cosOf(w), l = edge[-1 - i], r = edge[i];
        edge[-1 - i] = mulT(l * c - r * s);
        edge[i] = mulT(r * c + l * s);
    }
}

// ---------------- Полосы частот ----------------
// Примерно по половине барка: так устроен слух, и шум в полосе прячется за её же звуком.
struct Bands {
    int n = 0;
    u16 at[MAX_BANDS + 1] = {};
    u16 hz[MAX_BANDS] = {};                 // середина полосы, в десятках герц

    void build(u32 rate, int size) {
        static constexpr u16 EDGES[] = { 0, 50, 100, 150, 200, 250, 300, 350, 400, 450, 510, 570, 630, 700, 770, 840, 920, 1000, 1080, 1170,
            1270, 1370, 1480, 1600, 1720, 1850, 2000, 2150, 2320, 2500, 2700, 2900, 3150, 3400, 3700, 4000, 4400, 4800, 5300, 5800,
            6400, 7000, 7700, 8500, 9500, 10500, 12000, 13500, 15500, 17500, 20000, 24000, 32000, 48000 };
        n = 0; at[0] = 0;
        for (u32 e : EDGES) {
            u32 k = (u32)(((u64)e * 2 * (u32)size + rate / 2) / rate) & ~3u;
            if (k > (u32)size) k = (u32)size;
            if (k >= at[n] + 4u && n < MAX_BANDS - 1) at[++n] = (u16)k;
        }
        if (at[n] < size) at[++n] = (u16)size;
        for (int b = 0; b < n; ++b) hz[b] = (u16)((u64)(at[b] + at[b + 1]) * rate / (u32)size / 40);
    }
};

// ---------------- Арифметическое кодирование ----------------
// Вероятность двоичного решения: быстрая и медленная оценки пополам, в начале учится быстрее.
struct Bit {
    u16 fast = 32768, slow = 32768;
    u8 seen = 0;
    u32 p() const { const u32 v = ((u32)fast + slow) >> 1; return v < 96 ? 96 : v > 65440 ? 65440 : v; }
    void learn(bool one) {
        const int a = seen < 4 ? seen + 1 : 5, b = seen < 7 ? seen + 1 : 7;
        if (one) { fast = (u16)(fast + ((65535 - fast) >> a)); slow = (u16)(slow + ((65535 - slow) >> b)); }
        else { fast = (u16)(fast - (fast >> a)); slow = (u16)(slow - (slow >> b)); }
        if (seen < 255) ++seen;
    }
};

// Кодер и декодер с одинаковыми вызовами: запись спектра описана ниже один раз на двоих.
class Writer {
public:
    static constexpr bool WRITES = true;
    void begin(u8* out, u64 cap) { out_ = out; cap_ = cap; at_ = 0; low_ = 0; range_ = 0xffffffffu; cache_ = 0; run_ = 1; overflow_ = false; }
    bool bit(Bit& b, bool v) {
        const u32 bound = (range_ >> 16) * b.p();
        if (v) range_ = bound; else { low_ += bound; range_ -= bound; }
        b.learn(v);
        while (range_ < 1u << 24) { range_ <<= 8; shift(); }
        return v;
    }
    u32 raw(u32 v, int n) {
        while (n--) { range_ >>= 1; if (v >> n & 1) low_ += range_; while (range_ < 1u << 24) { range_ <<= 8; shift(); } }
        return v;
    }
    u64 finish() { for (int i = 0; i < 5; ++i) shift(); return overflow_ ? 0 : at_; }
private:
    u8* out_ = nullptr;
    u64 cap_ = 0, at_ = 0, low_ = 0, run_ = 0;
    u32 range_ = 0;
    u8 cache_ = 0;
    bool overflow_ = false;
    void shift() {
        if ((u32)low_ < 0xff000000u || low_ >> 32) {
            u8 c = cache_;
            do { if (at_ < cap_) out_[at_++] = (u8)(c + (u8)(low_ >> 32)); else overflow_ = true; c = 0xff; } while (--run_);
            cache_ = (u8)(low_ >> 24);
        }
        ++run_;
        low_ = (low_ & 0x00ffffff) << 8;
    }
};

class Parser {
public:
    static constexpr bool WRITES = false;
    void begin(const u8* in, u64 n) { in_ = in; end_ = in + n; code_ = 0; range_ = 0xffffffffu; for (int i = 0; i < 5; ++i) code_ = code_ << 8 | next(); }
    bool bit(Bit& b, bool = false) {
        const u32 bound = (range_ >> 16) * b.p();
        const bool v = code_ < bound;
        if (v) range_ = bound; else { code_ -= bound; range_ -= bound; }
        b.learn(v);
        while (range_ < 1u << 24) { range_ <<= 8; code_ = code_ << 8 | next(); }
        return v;
    }
    u32 raw(u32, int n) {
        u32 v = 0;
        while (n--) {
            range_ >>= 1;
            const bool one = code_ >= range_;
            if (one) code_ -= range_;
            v = v << 1 | (u32)one;
            while (range_ < 1u << 24) { range_ <<= 8; code_ = code_ << 8 | next(); }
        }
        return v;
    }
private:
    const u8 *in_ = nullptr, *end_ = nullptr;
    u32 code_ = 0, range_ = 0;
    u32 next() { return in_ < end_ ? *in_++ : 0; }          // после конца - нули, за память не выходим
};

// Число без знака: единицы по контекстам, хвост - код Элиаса.
template <class C, int N> u32 number(C& c, Bit (&ctx)[N], u32 v) {
    u32 k = 0;
    while (k < (u32)N && c.bit(ctx[k], v > k)) ++k;
    if (k < (u32)N) return k;
    v = v - (u32)N + 1;
    int bits = 0;
    if (C::WRITES) while (v >> bits > 1) ++bits;
    int n = 0;
    while (n < 20 && c.raw(n < bits, 1)) ++n;
    return ((1u << n) | c.raw(v & ((1u << n) - 1), n)) + (u32)N - 1;
}

// ---------------- Шаги квантования ----------------
constexpr int STEP_MAX = 80, NOISE_MAX = 60;
inline i64 stepOf(int v) {                                  // v от 1: 32 * 2^((v-1)/4)
    static constexpr u32 Q[4] = { 65536, 77936, 92682, 110218 };
    return ((i64)Q[(v - 1) & 3] << ((v - 1) >> 2)) >> 11;
}
inline i64 noiseOf(int v) { return stepOf(1 + (v - 1) * 2 % 4) << ((v - 1) >> 1) >> 1; }   // 16 * 2^((v-1)/2)

// ---------------- Запись спектра ----------------
struct Model {
    Bit split[SPLITS][SPLITS], ms[3];
    Bit zero[2][9], moved[2][3], up[2][3], far[2][6];
    Bit noisy[2][3], noiseMoved[2], noiseUp[2], noiseFar[2][6];
    Bit some[4][16], more[4][16][2], unary[16][14];
};

struct Block {                                             // то, что записано про один блок одного канала
    u8 step[MAX_BANDS];                                    // 0 - полоса пустая
    u8 noise[MAX_BANDS];                                   // шум вместо пустой полосы, 0 - тишина
    i32 q[FRAME];
};

struct Memory {                                            // что канал помнит о прошлом блоке
    u8 level[MAX_BANDS], noise[MAX_BANDS], empty[MAX_BANDS];
    i32 mag[FRAME];
    int bands = 0, size = 0;
};

inline int classOf(u32 t) {
    static constexpr u8 SMALL[24] = { 0, 1, 2, 3, 4, 5, 5, 6, 6, 7, 7, 7, 8, 8, 8, 8, 9, 9, 9, 9, 9, 9, 9, 9 };
    return t < 24 ? SMALL[t] : t < 36 ? 10 : t < 56 ? 11 : t < 90 ? 12 : t < 160 ? 13 : t < 320 ? 14 : 15;
}

// Один блок одного канала. other - модули первого канала, если это второй.
template <class C> void codeBlock(C& c, Model& m, Memory& mem, Block& k, const Bands& B, int size, int ch, const i32* other) {
    // Память о прошлом блоке приводим к нынешнему делению на полосы.
    u8 level[MAX_BANDS], noise[MAX_BANDS], empty[MAX_BANDS];
    const bool fresh = !mem.size;
    for (int b = 0; b < B.n; ++b) {
        const int from = fresh ? 0 : mem.bands == B.n ? b : (b * mem.bands + mem.bands / 2) / B.n;
        level[b] = fresh ? 24 : mem.level[from]; noise[b] = fresh ? 12 : mem.noise[from]; empty[b] = fresh ? 0 : mem.empty[from];
    }
    int drift = 0, noiseDrift = 0, wide = 0;
    bool leftEmpty = false;
    for (int b = 0; b < B.n; ++b) {
        const int e = empty[b] * 3 + (leftEmpty ? 1 : 0) + (b > B.n * 3 / 4 ? 1 : 0);
        const bool blank = c.bit(m.zero[ch][e], C::WRITES && !k.step[b]);
        if (!blank) {
            int guess = level[b] + drift; guess = guess < 1 ? 1 : guess > STEP_MAX ? STEP_MAX : guess;
            int d = C::WRITES ? k.step[b] - guess : 0;
            if (c.bit(m.moved[ch][wide], d != 0)) {
                const bool up = c.bit(m.up[ch][drift > 0 ? 2 : drift < 0 ? 1 : 0], d > 0);
                const int a = (int)number(c, m.far[ch], (u32)((d < 0 ? -d : d) - 1)) + 1;
                d = up ? a : -a;
            } else d = 0;
            int v = guess + d; v = v < 1 ? 1 : v > STEP_MAX ? STEP_MAX : v;
            wide = d ? (d > 2 || d < -2 ? 2 : 1) : 0;
            drift = (v - level[b]) * 3 / 4;
            level[b] = k.step[b] = (u8)v; k.noise[b] = 0;
        } else {
            k.step[b] = 0;
            if (c.bit(m.noisy[ch][leftEmpty ? 1 : 0], C::WRITES && k.noise[b])) {
                int guess = noise[b] + noiseDrift; guess = guess < 1 ? 1 : guess > NOISE_MAX ? NOISE_MAX : guess;
                int d = C::WRITES ? k.noise[b] - guess : 0;
                if (c.bit(m.noiseMoved[ch], d != 0)) {
                    const bool up = c.bit(m.noiseUp[ch], d > 0);
                    const int a = (int)number(c, m.noiseFar[ch], (u32)((d < 0 ? -d : d) - 1)) + 1;
                    d = up ? a : -a;
                } else d = 0;
                int v = guess + d; v = v < 1 ? 1 : v > NOISE_MAX ? NOISE_MAX : v;
                noiseDrift = (v - noise[b]) / 2;
                noise[b] = k.noise[b] = (u8)v;
            } else k.noise[b] = 0;
        }
        empty[b] = blank ? 2 : (leftEmpty ? 1 : 0);
        leftEmpty = blank;
    }
    for (int b = 0; b < B.n; ++b) { mem.level[b] = level[b]; mem.noise[b] = noise[b]; mem.empty[b] = empty[b] > 1 ? 1 : 0; }

    // Модули прошлого блока на сетке нынешнего.
    const int ratio = fresh ? 0 : mem.size;
    auto before = [&](int i) -> u32 {
        if (!ratio || i < 0 || i >= size) return 0;
        const int j = ratio == size ? i : ratio > size ? i * (ratio / size) : i / (size / ratio);
        return (u32)mem.mag[j];
    };
    static_assert(FRAME == 2048);
    i32 mags[FRAME];
    for (int b = 0; b < B.n; ++b) {
        if (!k.step[b]) { for (int i = B.at[b]; i < B.at[b + 1]; ++i) { mags[i] = 0; k.q[i] = 0; } continue; }
        for (int i = B.at[b]; i < B.at[b + 1]; ++i) {
            const u32 near = (i ? 2 * (u32)mags[i - 1] : 0) + (i > 1 ? (u32)mags[i - 2] : 0);
            const u32 past = before(i - 1) + 2 * before(i) + before(i + 1);
            const u32 sum = 2 * near + past;
            const int cl = classOf(sum);
            const int set = !other ? 0 : other[i] == 0 ? 1 : other[i] < 3 ? 2 : 3;
            // Где соседи крупные, младшие биты уже не угадать: они идут как есть.
            int low = 0;
            if (cl >= 11) for (u32 mean = sum / 10; mean > 3 && low < 18; mean >>= 1) ++low;
            const i32 v = C::WRITES ? k.q[i] : 0;
            const u32 a = (u32)(v < 0 ? -v : v);
            u32 high = 0;
            if (c.bit(m.some[set][cl], a >> low != 0)) {
                high = 1;
                if (c.bit(m.more[set][cl][0], a >> low > 1)) {
                    high = 2;
                    if (c.bit(m.more[set][cl][1], a >> low > 2)) high = 3 + number(c, m.unary[cl], (a >> low) - 3);
                }
            }
            u32 r = high;
            if (low) r = (high << low) | c.raw(a & ((1u << low) - 1), low);
            if (r > 1u << 24) r = 1u << 24;
            const bool minus = r && c.raw(v < 0, 1);
            mags[i] = (i32)r;
            k.q[i] = minus ? -(i32)r : (i32)r;
        }
    }
    for (int i = 0; i < size; ++i) mem.mag[i] = mags[i];
    mem.bands = B.n; mem.size = size;
}

// Из записанного обратно в спектр. Пустые полосы заполняются шумом нужной громкости.
inline void restore(const Block& k, const Bands& B, i64* x, u32& seed) {
    for (int b = 0; b < B.n; ++b) {
        if (k.step[b]) {
            const i64 step = stepOf(k.step[b]);
            for (int i = B.at[b]; i < B.at[b + 1]; ++i) {
                const i64 q = k.q[i], a = q < 0 ? -q : q;
                const i64 v = !a ? 0 : clampTo(a * step - (a == 1 ? step >> 4 : step >> 6), SPEC_MAX);
                x[i] = q < 0 ? -v : v;
            }
        } else {
            const i64 amp = k.noise[b] ? noiseOf(k.noise[b]) : 0;
            for (int i = B.at[b]; i < B.at[b + 1]; ++i) {
                seed = seed * 1664525u + 1013904223u;
                x[i] = amp ? (i64)(i32)seed * clampTo(amp, SPEC_MAX) * 7 / (i64(4) << 31) : 0;    // равномерный шум, 7/4 ~ корень из 3
            }
        }
    }
}

inline void unMidSide(i64* a, i64* b, int from, int to) {
    const i64 h = SINE.t[QUARTER / 2];
    for (int i = from; i < to; ++i) { const i64 m = a[i], s = b[i]; a[i] = mulT((m + s) * h); b[i] = mulT((m - s) * h); }
}

// ---------------- Первый слой: распаковка ----------------
class Core {
public:
    void open(u32 rate, int channels) { ch_ = channels; for (int s = 0; s < SPLITS; ++s) bands[s].build(rate, FRAME >> s); reset(false); }
    // inside - начинаем не с начала файла: первый готовый кадр выйдет испорченным, его выбрасывают.
    void reset(bool inside) { have_ = inside; last_ = 0; for (auto& t : time_) for (i64& v : t) v = 0; }
    void group(const u8* data, u64 n) {
        in_.begin(data, n);
        model_ = Model{};
        for (Memory& m : mem_) m.size = 0;
        split_ = 0; seed_ = 1;
        for (u8& f : side_) f = 0;
    }
    // Разбирает кадр. Готов при этом становится предыдущий: его правый край ждал соседа.
    // true - в out лежит FRAME отсчётов предыдущего кадра.
    bool frame(i16* out) {
        int s = readSplit(in_, model_, split_, 0);
        split_ = s;
        const int size = FRAME >> s;
        for (int c = 0; c < ch_; ++c) for (int i = 0; i < FRAME; ++i) time_[c][i] = time_[c][FRAME + i];
        for (int k = 0; k < 1 << s; ++k) {
            readSides(in_, model_, side_, bands[s].n, ch_);
            for (int c = 0; c < ch_; ++c) {
                codeBlock(in_, model_, mem_[c], block_, bands[s], size, c, c ? mem_[0].mag : nullptr);
                restore(block_, bands[s], &time_[c][FRAME + k * size], seed_);
            }
            if (ch_ == 2) for (int b = 0; b < bands[s].n; ++b) if (side_[b])
                unMidSide(&time_[0][FRAME + k * size], &time_[1][FRAME + k * size], bands[s].at[b], bands[s].at[b + 1]);
            for (int c = 0; c < ch_; ++c) dct_.run(&time_[c][FRAME + k * size], size);
        }
        for (int c = 0; c < ch_; ++c) {
            for (int k = 1; k < 1 << s; ++k) overlap(&time_[c][FRAME + k * size], size, true);
            if (have_) overlap(&time_[c][FRAME], size < FRAME >> last_ ? size : FRAME >> last_, true);
        }
        last_ = s;
        const bool ready = have_;
        have_ = true;
        if (ready) emit(out, 0);
        return ready;
    }
    void tail(i16* out) { emit(out, FRAME); have_ = false; }        // последний кадр: ждать некого

    template <class C> static int readSplit(C& c, Model& m, int was, int v) {
        for (int k = 0; k < SPLITS - 1; ++k) if (c.bit(m.split[was][k], v == k)) return k;
        return SPLITS - 1;
    }
    template <class C> static void readSides(C& c, Model& m, u8* side, int n, int channels) {
        if (channels != 2) return;
        int left = 2;
        for (int b = 0; b < n; ++b) { side[b] = c.bit(m.ms[left], C::WRITES && side[b]); left = side[b]; }
    }
    Bands bands[SPLITS];
private:
    int ch_ = 0, split_ = 0, last_ = 0;
    bool have_ = false;
    u32 seed_ = 1;
    u8 side_[MAX_BANDS] = {};
    Parser in_;
    Model model_;
    Memory mem_[MAX_CH];
    Block block_;
    Dct dct_;
    i64 time_[MAX_CH][2 * FRAME];

    void emit(i16* out, int from) {
        for (int i = 0; i < FRAME; ++i) for (int c = 0; c < ch_; ++c) out[i * ch_ + c] = sat16((time_[c][from + i] + (1 << (FRAC - 1))) >> FRAC);
    }
};

// ---------------- Второй слой: точная разница ----------------
// Последние N чисел подряд в памяти, свежие впереди: окно ползёт назад.
template <int N> struct Trail {
    static constexpr int SPARE = 512;
    i32 v[N + SPARE] = {};
    int at = SPARE;
    u64 power = 0;
    const i32* now() const { return v + at; }
    void push(i32 x) {
        const i64 old = v[at + N - 1];
        power += (u64)((i64)x * x) - (u64)(old * old);
        if (!at) { for (int i = N - 2; i >= 0; --i) v[SPARE + 1 + i] = v[i]; at = SPARE + 1; }
        v[--at] = x;
    }
};
// Веса фильтра, который учится на ходу предсказывать следующее число.
template <int N> struct Weights {
    static constexpr int SHIFT = 18;
    i32 w[N] = {};
    i64 sum(const i32* x) const { i64 s = 0; for (int i = 0; i < N; ++i) s += (i64)w[i] * x[i]; return s; }
    void learn(const i32* x, i64 k) { if (k) for (int i = 0; i < N; ++i) w[i] = (i32)clampTo(w[i] + ((k * x[i] + (1 << 13)) >> 14), 1 << 24); }
    static i64 pace(i64 error, u64 power, int slow) { return (error << (SHIFT + 14 - slow)) / (i64)(power + (u64)N * 4); }
    static i64 round(i64 s) { return clampTo((s + (i64(1) << (SHIFT - 1))) >> SHIFT, 1 << 18); }
};

// Предсказатель, чьи коэффициенты считаются по уже известному прошлому: декодер находит их
// сам, в файле их нет. Пересчёт каждые STEP чисел по окну из WINDOW последних.
class Backward {
public:
    static constexpr int ORDER = 16, WINDOW = 1536, STEP = 512;
    i64 guess() const {
        i64 s = 0;
        const i32* p = past_ + WINDOW + at_ - 1;
        for (int i = 0; i < ORDER; ++i) s += (i64)w_[i] * p[-i];
        return clampTo((s + (1 << 19)) >> 20, 1 << 18);
    }
    void push(i32 v) {
        past_[WINDOW + at_++] = v;
        if (known_ < WINDOW) ++known_;
        // В начале пачки прошлого мало: первые пересчёты чаще.
        if (at_ == STEP || known_ == 64 || known_ == 128 || known_ == 256) {
            for (int i = 0; i < WINDOW; ++i) past_[i] = past_[i + at_];
            at_ = 0;
            solve();
        }
    }
private:
    i32 past_[WINDOW + STEP] = {}, w_[ORDER] = {};
    int at_ = 0, known_ = 0;

    void solve() {
        // Окно: плавно от старого, круто у самого свежего.
        static constexpr int FALL = 32;
        i32 x[WINDOW];
        const int from = WINDOW - known_;
        i64 top = 1;
        for (int i = from; i < WINDOW; ++i) {
            const int age = WINDOW - 1 - i, j = i - from;
            const i64 g = age < FALL ? sinOf(QUARTER * (2 * age + 1) / (2 * FALL)) : sinOf((int)((i64)QUARTER * (2 * j + 1) / (2 * (known_ - FALL))));
            x[i] = (i32)(((i64)past_[i] * (g >> 8)) >> 14);        // 6 дробных битов
            const i64 a = x[i] < 0 ? -(i64)x[i] : x[i];
            if (a > top) top = a;
        }
        int down = 0;
        while (top >> down > 1 << 24) ++down;
        i64 r[ORDER + 1];
        for (int k = 0; k <= ORDER; ++k) {
            i64 s = 0;
            for (int i = from + k; i < WINDOW; ++i) s += (i64)(x[i] >> down) * (x[i - k] >> down);
            r[k] = s;
        }
        r[0] += (r[0] >> 24) + 4096 * known_;                      // подмешиваем каплю шума: иначе решение неустойчиво
        int bits = 0;
        while (r[0] >> bits > 1 << 30) ++bits;
        i64 n[ORDER + 1];
        const i64 den = r[0] >> (bits > 0 ? bits : 0);
        if (!den) return;
        for (int k = 0; k <= ORDER; ++k) n[k] = ((r[k] >> bits) << 30) / den;     // доли от r[0], 30 битов
        // Левинсон-Дарбин. a - 22 дробных бита, ошибка err - 30.
        i64 a[ORDER + 1] = {}, t[ORDER + 1];
        i64 err = i64(1) << 30;
        for (int m = 1; m <= ORDER; ++m) {
            i64 s = n[m] << 22;
            for (int i = 1; i < m; ++i) s -= a[i] * n[m - i];
            const i64 k = clampTo((s >> 22) * (i64(1) << 30) / err, (i64(1) << 30) - 1);
            for (int i = 1; i < m; ++i) t[i] = a[i] - ((k * a[m - i]) >> 30);
            t[m] = k >> 8;
            bool wild = false;
            for (int i = 1; i <= m; ++i) if (t[i] > i64(1) << 27 || t[i] < -(i64(1) << 27)) wild = true;
            if (wild) break;
            for (int i = 1; i <= m; ++i) a[i] = t[i];
            err -= ((k * k) >> 30) * err >> 30;
            if (err < 64) break;
        }
        for (int i = 0; i < ORDER; ++i) w_[i] = (i32)(a[i + 1] >> 2);
    }
};

// Разница предсказывается каскадом: сначала по обоим каналам, потом два фильтра подряд
// подчищают остаток.
// Остаток пишется числом битов и самими битами.
class Exact {
public:
    void reset() { for (Side& s : s_) s = Side{}; for (auto& r : length_) for (Bit& b : r) b = Bit{}; for (Bit& b : top_) b = Bit{}; }
    template <class C> i32 code(C& c, int ch, i32 v) {
        Side& s = s_[ch];
        const i64 z1 = s.back.guess();
        // Второй канал уже знает нынешнее число первого, первый - только прошлые второго.
        const i32 *mine = s.raw.now(), *other = s_[1 - ch].raw.now(), *mid = s.mid.now(), *low = s.low.now();
        using W = Weights<PAIR>;
        const i64 a1 = W::round(s.own.sum(mine) + s.pair.sum(other)), b1 = W::round(s.tone.sum(mid)), c1 = W::round(s.rest.sum(low));
        const i32 guess = (i32)clampTo(z1 + a1 + b1 + c1, 1 << 17);
        int cl = 0;                                              // сколько битов заняли последние остатки
        const u32 mean = (s.quick + s.calm) >> 1;
        for (u32 e = mean >> 5; e && cl < 39; e >>= 1) cl += 2;
        if (cl && mean >> (cl / 2 + 3) & 1) ++cl;
        const i32 r = C::WRITES ? v - guess : 0;
        const u32 a = (u32)(r < 0 ? -r : r);
        int bits = 0;
        if (C::WRITES) while (a >> bits) ++bits;
        int n = 0;
        while (n < 18 && c.bit(length_[cl][n], bits > n)) ++n;
        u32 m = n ? 1u : 0;
        if (n > 1) {
            m = 2 | (u32)c.bit(top_[n], a >> (n - 2) & 1);
            if (n > 2) m = m << (n - 2) | c.raw(a & ((1u << (n - 2)) - 1), n - 2);
        }
        const i32 e = m && c.raw(r < 0, 1) ? -(i32)m : (i32)m;
        v = (i32)clampTo((i64)guess + e, 1 << 17);
        const i64 u = clampTo(v - z1, 1 << 18), ea = u - a1, eb = ea - b1, ec = eb - c1;
        const i64 k = W::pace(ea, s.raw.power + s_[1 - ch].raw.power, 4);
        s.own.learn(mine, k); s.pair.learn(other, k);
        s.tone.learn(mid, W::pace(eb, s.mid.power, 6));
        s.rest.learn(low, W::pace(ec, s.low.power, 5));
        s.back.push(v); s.raw.push((i32)u); s.mid.push((i32)clampTo(ea, 1 << 18)); s.low.push((i32)clampTo(eb, 1 << 18));
        s.quick += (m << 4) - (s.quick >> 4);
        s.calm += (m << 1) - (s.calm >> 7);
        return v;
    }
private:
    static constexpr int PAIR = 16, TONE = 32, REST = 16;
    struct Side {
        Backward back;
        Weights<PAIR> own, pair; Weights<TONE> tone; Weights<REST> rest;
        Trail<PAIR> raw; Trail<TONE> mid; Trail<REST> low;
        u32 quick = 1 << 12, calm = 1 << 12;
    };
    Side s_[MAX_CH];
    Bit length_[42][18], top_[20];
};
}
