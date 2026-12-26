// ЫвакОС - звуки Aurora и Zen. Считаются на месте, файлов на диске у них нет.
// Zen: поющая чаша - негармоничные призвуки и медленные биения между ушами.
// Aurora: стеклянные колокольчики над мягким аккордом.
// Без железа и кучи: собирается и на хосте (tests/test_edition_sound.cpp).
#pragma once
#include "../types.h"

namespace yvak::audio::edition {
constexpr int RATE = 48000, MAX_NOTES = 7;

struct Note { u16 hz; u16 atMs; u16 level; };       // level в тысячных
struct Score { u16 ms; u16 pad; Note n[MAX_NOTES]; };   // pad - громкость подложки

// Порядок как у audio::Event от SND_START до SND_SHOT.
constexpr int EVENTS = 14;
constexpr Score AURORA[EVENTS] = {
    { 2600, 300, { { 311, 0, 500 }, { 466, 140, 460 }, { 622, 300, 440 }, { 932, 480, 400 }, { 1397, 700, 260 }, { 1865, 940, 150 } } },
    { 1900, 260, { { 466, 0, 460 }, { 622, 110, 440 }, { 932, 240, 400 }, { 1244, 400, 240 } } },
    { 70, 0, { { 2093, 0, 200 } } },
    { 320, 0, { { 932, 0, 170 }, { 1397, 60, 150 } } },
    { 320, 0, { { 1397, 0, 150 }, { 932, 60, 170 } } },
    { 800, 120, { { 311, 0, 620 }, { 294, 150, 560 } } },
    { 1100, 0, { { 932, 0, 420 }, { 1397, 120, 380 }, { 1865, 240, 240 } } },
    { 1000, 0, { { 1244, 0, 400 }, { 1661, 130, 340 } } },
    { 2400, 300, { { 1397, 0, 380 }, { 932, 200, 400 }, { 622, 400, 440 }, { 466, 620, 460 }, { 311, 860, 500 } } },
    { 900, 100, { { 622, 0, 520 }, { 587, 170, 460 } } },
    { 650, 0, { { 622, 0, 420 }, { 932, 110, 400 } } },
    { 650, 0, { { 932, 0, 400 }, { 622, 110, 420 } } },
    { 700, 0, { { 740, 0, 260 }, { 587, 60, 260 }, { 466, 130, 240 }, { 349, 210, 220 } } },
    { 420, 0, { { 1865, 0, 340 }, { 2489, 70, 240 } } },
};
constexpr Score ZEN[EVENTS] = {
    { 5200, 0, { { 174, 0, 760 }, { 261, 900, 420 } } },
    { 4200, 0, { { 220, 0, 780 } } },
    { 90, 0, { { 880, 0, 130 } } },
    { 520, 0, { { 440, 0, 160 } } },
    { 520, 0, { { 330, 0, 160 } } },
    { 1700, 0, { { 147, 0, 700 } } },
    { 2600, 0, { { 294, 0, 480 }, { 440, 260, 340 } } },
    { 2400, 0, { { 392, 0, 460 } } },
    { 5200, 0, { { 261, 0, 480 }, { 174, 800, 740 } } },
    { 2000, 0, { { 196, 0, 600 }, { 196, 380, 420 } } },
    { 1300, 0, { { 330, 0, 380 }, { 440, 150, 340 } } },
    { 1300, 0, { { 440, 0, 340 }, { 330, 150, 380 } } },
    { 900, 0, { { 262, 0, 260 }, { 220, 110, 260 }, { 196, 230, 240 } } },
    { 500, 0, { { 784, 0, 260 } } },
};

struct Voice { float ratio, level, tau; };           // призвук: отношение частот, громкость, затухание в секундах
constexpr Voice BELL[4] = { { 1.0f, 1.0f, 0.55f }, { 2.0f, 0.34f, 0.32f }, { 3.01f, 0.22f, 0.16f }, { 5.4f, 0.10f, 0.05f } };
constexpr Voice BOWL[5] = { { 1.0f, 1.0f, 1.9f }, { 2.71f, 0.42f, 1.1f }, { 5.15f, 0.16f, 0.5f }, { 8.1f, 0.06f, 0.18f }, { 0.5f, 0.18f, 1.6f } };

inline u32 frames(const Score& s) { return (u32)s.ms * (RATE / 1000); }

// Синус через поворот вектора: два умножения на отсчёт, без таблиц и без sinf.
struct Osc {
    float re, im, c, s;
    static float rootOf(float x) { float g = x > 1 ? x : 1; for (int i = 0; i < 12; ++i) g = (g + x / g) / 2; return g; }
    explicit Osc(float hz) {
        float w = 6.2831853f * hz / RATE, w2 = w * w;
        s = w * (1 - w2 / 6 * (1 - w2 / 20 * (1 - w2 / 42)));
        c = 1 - w2 / 2 * (1 - w2 / 12 * (1 - w2 / 30));
        float n = 1 / rootOf(c * c + s * s); c *= n; s *= n;
        re = 1; im = 0;
    }
    float next() { float r = re * c - im * s; im = re * s + im * c; re = r; return im; }
};

// acc - черновик на 2 * frames чисел, out - столько же готовых отсчётов.
inline void render(const Score& sc, bool zen, float* acc, i16* out) {
    int n = (int)frames(sc);
    for (int i = 0; i < 2 * n; ++i) acc[i] = 0;
    const Voice* v = zen ? BOWL : BELL;
    int nv = zen ? 5 : 4;
    for (const Note& note : sc.n) {
        if (!note.hz) break;
        int from = note.atMs * (RATE / 1000);
        for (int k = 0; k < nv; ++k) {
            float hz = note.hz * v[k].ratio;
            if (hz > 15000) continue;
            // Правое ухо чуть выше: у чаши от этого слышны биения, у колокольчика ширина.
            float split = zen ? 0.55f + 0.25f * k : hz * 0.0012f;
            Osc l(hz), r(hz + split);
            float env = note.level / 1000.0f * v[k].level, fall = 1 - 1 / (v[k].tau * RATE);
            int attack = zen ? RATE / 125 : RATE / 400;
            for (int i = from; i < n; ++i) {
                int age = i - from;
                float a = age < attack ? env * age / attack : env;
                acc[2 * i] += l.next() * a;
                acc[2 * i + 1] += r.next() * a;
                env *= fall;
            }
        }
        // Подложка: та же нота октавой ниже, входит медленно и держится до конца.
        if (sc.pad) {
            Osc l(note.hz * 0.5f), r(note.hz * 0.5f + 0.7f);
            float top = sc.pad / 1000.0f * 0.5f;
            for (int i = from; i < n; ++i) {
                float u = (float)(i - from) / (n - from), a = top * u * (1 - u) * 4;
                acc[2 * i] += l.next() * a;
                acc[2 * i + 1] += r.next() * a;
            }
        }
    }
    int tail = n / 6 < RATE / 8 ? n / 6 : RATE / 8;       // конец без щелчка
    for (int i = 0; i < n; ++i) {
        float g = i >= n - tail ? (float)(n - i) / tail : 1;
        for (int c = 0; c < 2; ++c) {
            float x = acc[2 * i + c] * g * 0.62f;
            // Мягкий потолок: аккорд из шести нот не хрипит, а слегка сжимается.
            x = x / (1 + (x < 0 ? -x : x) * 0.45f);
            out[2 * i + c] = (i16)(x * 21000);
        }
    }
}
// То же самое для кода без плавающей точки (edition.cpp).
void synthesize(const Score& s, bool zen, float* acc, i16* out);
}
