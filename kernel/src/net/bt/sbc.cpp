// ЫвакОС - Bluetooth: кодек SBC (см. sbc.hpp).
#include "sbc.hpp"
#include "../../lib/string.h"

namespace yvak::net::bt::sbc {
namespace {
constexpr double PROTO8[80] = {
    0, 1.56575398E-04, 3.43256425E-04, 5.54620202E-04, 8.23919506E-04, 1.13992507E-03, 1.47640169E-03, 1.78371725E-03,
    2.01182542E-03, 2.10371989E-03, 1.99454554E-03, 1.61656283E-03, 9.02154502E-04, -1.78805361E-04, -1.64973098E-03, -3.49717454E-03,
    5.65949473E-03, 8.02941163E-03, 1.04584443E-02, 1.27472335E-02, 1.46525263E-02, 1.59045603E-02, 1.62208471E-02, 1.53184106E-02,
    1.29371806E-02, 8.85757540E-03, 2.92408442E-03, -4.91578024E-03, -1.46404076E-02, -2.61098752E-02, -3.90751381E-02, -5.31873032E-02,
    6.79989431E-02, 8.29847578E-02, 9.75753918E-02, 1.11196689E-01, 1.23264548E-01, 1.33264415E-01, 1.40753505E-01, 1.45389847E-01,
    1.46955068E-01, 1.45389847E-01, 1.40753505E-01, 1.33264415E-01, 1.23264548E-01, 1.11196689E-01, 9.75753918E-02, 8.29847578E-02,
    -6.79989431E-02, -5.31873032E-02, -3.90751381E-02, -2.61098752E-02, -1.46404076E-02, -4.91578024E-03, 2.92408442E-03, 8.85757540E-03,
    1.29371806E-02, 1.53184106E-02, 1.62208471E-02, 1.59045603E-02, 1.46525263E-02, 1.27472335E-02, 1.04584443E-02, 8.02941163E-03,
    -5.65949473E-03, -3.49717454E-03, -1.64973098E-03, -1.78805361E-04, 9.02154502E-04, 1.61656283E-03, 1.99454554E-03, 2.10371989E-03,
    2.01182542E-03, 1.78371725E-03, 1.47640169E-03, 1.13992507E-03, 8.23919506E-04, 5.54620202E-04, 3.43256425E-04, 1.56575398E-04 };
constexpr double PROTO4[40] = {
    0, 5.36548976E-04, 1.49188357E-03, 2.73370904E-03, 3.83720193E-03, 3.89205149E-03, 1.86581691E-03, -3.06012286E-03,
    1.09137620E-02, 2.04385087E-02, 2.88757392E-02, 3.21939290E-02, 2.58767811E-02, 6.13245186E-03, -2.88217274E-02, -7.76463494E-02,
    1.35593274E-01, 1.94987841E-01, 2.46636662E-01, 2.81828203E-01, 2.94315332E-01, 2.81828203E-01, 2.46636662E-01, 1.94987841E-01,
    -1.35593274E-01, -7.76463494E-02, -2.88217274E-02, 6.13245186E-03, 2.58767811E-02, 3.21939290E-02, 2.88757392E-02, 2.04385087E-02,
    -1.09137620E-02, -3.06012286E-03, 1.86581691E-03, 3.89205149E-03, 3.83720193E-03, 2.73370904E-03, 1.49188357E-03, 5.36548976E-04 };

constexpr double PI = 3.14159265358979323846;
constexpr double cosine(double x) {
    while (x > PI) x -= 2 * PI;
    while (x < -PI) x += 2 * PI;
    double t = 1, s = 1;
    for (int i = 1; i < 16; ++i) { t *= -x * x / ((2 * i - 1) * (2 * i)); s += t; }
    return s;
}
constexpr i32 fix(double v, int bits) { const double x = v * (double)(1ll << bits); return (i32)(x < 0 ? x - 0.5 : x + 0.5); }

// Все таблицы считает компилятор, в ядре остаются целые.
constexpr int WIN = 18, COS = 15;                                  // дробных бит у окна и у косинусов
template <int M> struct Tables {
    i32 win[10 * M] = {};
    i32 in[M][2 * M] = {};                                         // анализ: полоса, отсчёт
    i32 out[2 * M][M] = {};                                        // синтез: отсчёт, полоса
    constexpr Tables() {
        for (int i = 0; i < 10 * M; ++i) win[i] = fix(M == 8 ? PROTO8[i] : PROTO4[i % 40], WIN);
        for (int k = 0; k < M; ++k) for (int i = 0; i < 2 * M; ++i) {
            in[k][i] = fix(cosine((2 * k + 1) * (i - M / 2) * PI / (2 * M)), COS);
            out[i][k] = fix(cosine((2 * k + 1) * (i + M / 2) * PI / (2 * M)), COS);
        }
    }
};
constexpr Tables<8> T8;
constexpr Tables<4> T4;

constexpr u32 RATES[4] = { 16000, 32000, 44100, 48000 };
constexpr i8 OFF4[4][4] = { { -1, 0, 0, 0 }, { -2, 0, 0, 1 }, { -2, 0, 0, 1 }, { -2, 0, 0, 1 } };
constexpr i8 OFF8[4][8] = { { -2, 0, 0, 0, 0, 0, 0, 1 }, { -3, 0, 0, 0, 0, 0, 1, 2 }, { -4, 0, 0, 0, 0, 0, 1, 2 }, { -4, 0, 0, 0, 0, 0, 1, 2 } };

int rateIndex(u32 r) { for (int i = 0; i < 4; ++i) if (RATES[i] == r) return i; return -1; }

struct Bits {
    u8* p; int cap, at = 0;                                        // счёт в битах
    u32 get(int n) { u32 v = 0; while (n-- > 0) { v = v << 1 | (at < cap ? (p[at >> 3] >> (7 - (at & 7))) & 1u : 0u); ++at; } return v; }
    void put(u32 v, int n) { while (n-- > 0) { if (at < cap && ((v >> n) & 1)) p[at >> 3] = (u8)(p[at >> 3] | (0x80 >> (at & 7))); ++at; } }
};

// CRC-8 (0x1D, начало 0x0F) по битам: заголовок без синхробайта и самой суммы, флаги, масштабы.
u8 crcBits(u8 c, u32 v, int n) { while (n-- > 0) { const bool b = ((v >> n) & 1) ^ (c >> 7); c = (u8)(c << 1); if (b) c ^= 0x1D; } return c; }

// Сколько бит кому досталось. Каналы делят запас вместе (стерео) или порознь.
void allocate(const Format& f, const u8 scale[2][8], u8 bits[2][8]) {
    const int M = f.bands, C = f.channels(), fr = rateIndex(f.rate);
    const bool together = f.mode == STEREO || f.mode == JOINT;
    int need[2][8] = {};
    for (int c = 0; c < C; ++c) for (int s = 0; s < M; ++s) {
        const int k = scale[c][s];
        if (f.snr) { need[c][s] = k; continue; }
        const int l = k ? k - (M == 4 ? OFF4[fr][s] : OFF8[fr][s]) : -5;
        need[c][s] = l > 0 ? l / 2 : l;
    }
    for (int from = 0; from < C; from += together ? 2 : 1) {
        const int to = together ? C : from + 1;
        int most = 0;
        for (int c = from; c < to; ++c) for (int s = 0; s < M; ++s) if (need[c][s] > most) most = need[c][s];
        int count = 0, slice = most + 1, cut = 0;
        do {
            --slice; count += cut; cut = 0;
            for (int c = from; c < to; ++c) for (int s = 0; s < M; ++s) {
                if (need[c][s] > slice + 1 && need[c][s] < slice + 16) ++cut;
                else if (need[c][s] == slice + 1) cut += 2;
            }
        } while (count + cut < f.pool && slice > -40);
        if (count + cut == f.pool) { count += cut; --slice; }
        for (int c = from; c < to; ++c) for (int s = 0; s < M; ++s) {
            const int b = need[c][s] - slice;
            bits[c][s] = (u8)(need[c][s] < slice + 2 ? 0 : b > 16 ? 16 : b);
        }
        for (int s = 0; s < M && count < f.pool; ++s) for (int c = from; c < to && count < f.pool; ++c) {
            if (bits[c][s] >= 2 && bits[c][s] < 16) { ++bits[c][s]; ++count; }
            else if (need[c][s] == slice + 1 && f.pool > count + 1) { bits[c][s] = 2; count += 2; }
        }
        for (int s = 0; s < M && count < f.pool; ++s) for (int c = from; c < to && count < f.pool; ++c)
            if (bits[c][s] < 16) { ++bits[c][s]; ++count; }
    }
}

i16 clip(i64 v) { return (i16)(v > 32767 ? 32767 : v < -32768 ? -32768 : v); }

template <int M> void synth(const Tables<M>& T, i32* v, int& at, const i32* s, i16* out, int step) {
    constexpr int N = 20 * M;
    at = (at + N - 2 * M) % N;
    for (int i = 0; i < 2 * M; ++i) { i64 a = 0; for (int k = 0; k < M; ++k) a += (i64)T.out[i][k] * s[k]; v[at + i] = (i32)(a >> COS); }
    for (int j = 0; j < M; ++j) {
        i64 a = 0;
        for (int i = 0; i < 5; ++i) {
            a -= (i64)T.win[j + 2 * M * i] * v[(at + 4 * M * i + j) % N];
            a -= (i64)T.win[j + M + 2 * M * i] * v[(at + 4 * M * i + 3 * M + j) % N];
        }
        // отсчёты полос несут 4 дробных бита, D = -M * C
        out[j * step] = clip((a * M + (1ll << (WIN + 3))) >> (WIN + 4));
    }
}

template <int M> void analyse(const Tables<M>& T, i16* x, const i16* in, int step, i32* s) {
    memmove(x + M, x, sizeof(i16) * 9 * M);
    for (int i = 0; i < M; ++i) x[M - 1 - i] = in[i * step];
    i64 y[2 * M];
    for (int i = 0; i < 2 * M; ++i) { y[i] = 0; for (int k = 0; k < 5; ++k) y[i] += (i64)T.win[i + 2 * M * k] * x[i + 2 * M * k]; y[i] >>= WIN - 12; }
    for (int k = 0; k < M; ++k) { i64 a = 0; for (int i = 0; i < 2 * M; ++i) a += y[i] * T.in[k][i]; s[k] = (i32)(a >> (COS + 12 - 4)); }
}
}

int Format::bytes() const {
    const int head = 4 + bands * channels() / 2;
    const int bits = mode == MONO || mode == DUAL ? blocks * channels() * pool : (mode == JOINT ? bands : 0) + blocks * pool;
    return head + (bits + 7) / 8;
}

bool parse(const u8* p, int n, Format& f) {
    if (n < 4 || p[0] != 0x9C) return false;
    f.rate = RATES[p[1] >> 6]; f.blocks = (u8)(4 * (((p[1] >> 4) & 3) + 1));
    f.mode = (Mode)((p[1] >> 2) & 3); f.snr = p[1] & 2; f.bands = p[1] & 1 ? 8 : 4; f.pool = p[2];
    const int most = (f.mode == MONO || f.mode == DUAL ? 16 : 32) * f.bands;
    return f.pool >= 2 && f.pool <= (most > 250 ? 250 : most);
}

int Decoder::decode(const u8* p, int n, i16* pcm, Format& f) {
    if (!parse(p, n, f) || f.bytes() > n) return 0;
    const int M = f.bands, C = f.channels();
    Bits b{ const_cast<u8*>(p), f.bytes() * 8, 32 };
    u8 crc = crcBits(crcBits(0x0F, p[1], 8), p[2], 8);
    u32 join = 0;
    if (f.mode == JOINT) { const u32 v = b.get(M); crc = crcBits(crc, v, M); for (int s = 0; s < M; ++s) if (v >> (M - 1 - s) & 1) join |= 1u << s; join &= ~(1u << (M - 1)); }
    u8 scale[2][8] = {}, bits[2][8] = {};
    for (int c = 0; c < C; ++c) for (int s = 0; s < M; ++s) { scale[c][s] = (u8)b.get(4); crc = crcBits(crc, scale[c][s], 4); }
    if (crc != p[3]) return 0;
    allocate(f, scale, bits);
    for (int k = 0; k < f.blocks; ++k) {
        i32 s[2][8] = {};
        for (int c = 0; c < C; ++c) for (int j = 0; j < M; ++j) {
            const int w = bits[c][j];
            if (!w) continue;
            const i64 levels = (1 << w) - 1, q = b.get(w);
            s[c][j] = (i32)(((((q * 2 + 1) << (scale[c][j] + 1 + 4)) / levels)) - (1ll << (scale[c][j] + 1 + 4)));
        }
        if (join) for (int j = 0; j < M; ++j) if (join >> j & 1) { const i32 a = s[0][j], d = s[1][j]; s[0][j] = a + d; s[1][j] = a - d; }
        for (int c = 0; c < C; ++c) {
            i16* o = pcm + (k * M) * C + c;
            if (M == 8) synth<8>(T8, v_[c], at_[c], s[c], o, C); else synth<4>(T4, v_[c], at_[c], s[c], o, C);
        }
    }
    return f.bytes();
}

int Encoder::encode(const i16* pcm, const Format& f, u8* out) {
    const int M = f.bands, C = f.channels(), size = f.bytes();
    i32 s[16][2][8];
    for (int k = 0; k < f.blocks; ++k) for (int c = 0; c < C; ++c) {
        const i16* in = pcm + k * M * C + c;
        if (M == 8) analyse<8>(T8, x_[c], in, C, s[k][c]); else analyse<4>(T4, x_[c], in, C, s[k][c]);
    }
    auto most = [&](int c, int j) { i64 m = 0; for (int k = 0; k < f.blocks; ++k) { const i64 v = s[k][c][j] < 0 ? -(i64)s[k][c][j] : s[k][c][j]; if (v > m) m = v; } return m; };
    auto factor = [](i64 m) { int k = 0; while (k < 15 && m >= (2ll << (k + 4))) ++k; return (u8)k; };     // модуль меньше 2^(k+1)
    u8 scale[2][8] = {}, bits[2][8] = {};
    for (int c = 0; c < C; ++c) for (int j = 0; j < M; ++j) scale[c][j] = factor(most(c, j));
    u32 join = 0;
    // Середина и разность вместо левого и правого, где так выходит короче.
    if (f.mode == JOINT) for (int j = 0; j < M - 1; ++j) {
        i64 a = 0, d = 0;
        for (int k = 0; k < f.blocks; ++k) { i64 x = ((i64)s[k][0][j] + s[k][1][j]) / 2, y = ((i64)s[k][0][j] - s[k][1][j]) / 2; if (x < 0) x = -x; if (y < 0) y = -y; if (x > a) a = x; if (y > d) d = y; }
        const u8 fa = factor(a), fd = factor(d);
        if (fa + fd >= scale[0][j] + scale[1][j]) continue;
        join |= 1u << j; scale[0][j] = fa; scale[1][j] = fd;
        for (int k = 0; k < f.blocks; ++k) { const i32 x = s[k][0][j], y = s[k][1][j]; s[k][0][j] = (x + y) / 2; s[k][1][j] = (x - y) / 2; }
    }
    memset(out, 0, (usize)size);
    out[0] = 0x9C;
    out[1] = (u8)(rateIndex(f.rate) << 6 | (f.blocks / 4 - 1) << 4 | f.mode << 2 | (f.snr ? 2 : 0) | (M == 8));
    out[2] = f.pool;
    u8 crc = crcBits(crcBits(0x0F, out[1], 8), out[2], 8);
    Bits b{ out, size * 8, 32 };
    if (f.mode == JOINT) { u32 v = 0; for (int j = 0; j < M; ++j) v = v << 1 | (join >> j & 1); b.put(v, M); crc = crcBits(crc, v, M); }
    for (int c = 0; c < C; ++c) for (int j = 0; j < M; ++j) { b.put(scale[c][j], 4); crc = crcBits(crc, scale[c][j], 4); }
    out[3] = crc;
    allocate(f, scale, bits);
    for (int k = 0; k < f.blocks; ++k) for (int c = 0; c < C; ++c) for (int j = 0; j < M; ++j) {
        const int w = bits[c][j];
        if (!w) continue;
        const int sh = scale[c][j] + 1 + 4;
        const i64 levels = (1 << w) - 1;
        i64 q = (((i64)s[k][c][j] + (1ll << sh)) * levels) >> (sh + 1);
        b.put((u32)(q < 0 ? 0 : q > levels - 1 ? levels - 1 : q), w);
    }
    return size;
}
}
