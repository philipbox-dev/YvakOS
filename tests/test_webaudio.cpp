// Web Audio (web/webaudio.cpp): узлы, расписание параметров, источники, уборка узлов.
#include <cassert>
#include <cmath>
#include <cstdio>
#include <vector>
#include "../kernel/src/web/webaudio.hpp"

using namespace yvak::webaudio;
using yvak::i16;
using yvak::u32;

static constexpr u32 RATE = 48000;

// Отрендерить sec секунд, вернуть L/R вперемешку.
static std::vector<float> run(Graph* g, double sec) {
    int frames = (int)(sec * RATE) / BLOCK * BLOCK;
    std::vector<float> out((size_t)frames * 2);
    render(g, out.data(), frames);
    return out;
}
static float peak(const std::vector<float>& v, int ch, double t0, double t1) {
    float m = 0;
    for (size_t i = (size_t)(t0 * RATE); i < (size_t)(t1 * RATE) && i * 2 + 1 < v.size(); ++i) m = std::fmax(m, std::fabs(v[i * 2 + ch]));
    return m;
}
static float sampleAt(const std::vector<float>& v, int ch, double t) { return v[(size_t)(t * RATE) * 2 + ch]; }

// Постоянный сигнал 0.5 одним каналом: удобно мерить усиление и панораму.
static Pcm dc(u32 rate, int frames, int ch = 1) {
    Pcm p; p.rate = rate; p.channels = ch; p.frames = (u32)frames;
    p.data = new i16[(size_t)frames * ch];
    for (int i = 0; i < frames * ch; ++i) p.data[i] = 16384;
    return p;
}

class SineFeed : public Feed {
public:
    explicit SineFeed(int total) : total_(total) {}
    u32 rate() const override { return RATE; }
    int channels() const override { return 2; }
    int read(i16* st, int frames) override {
        int n = 0;
        while (n < frames && pos_ < total_) { i16 v = (i16)(10000 * std::sin(2 * M_PI * 440 * pos_ / RATE)); st[n * 2] = st[n * 2 + 1] = v; ++n; ++pos_; }
        return n;
    }
    bool rewind(yvak::u64 f) override { pos_ = (int)f; return true; }
    int pos_ = 0, total_;
};

int main() {
    // Генератор 1 кГц через усиление 0.5: пик 0.5 в обоих каналах (моно на оба).
    {
        Graph* g = create(RATE);
        int o = node(g, N_OSC), k = node(g, N_GAIN);
        param(g, k, 0, P_SET_BASE, 0.5, 0, 0);
        param(g, o, 0, P_SET_BASE, 1000, 0, 0);
        connect(g, o, k); connect(g, k, node(g, N_DEST));
        start(g, o, 0, 0, -1);
        auto v = run(g, 0.2);
        assert(std::fabs(peak(v, 0, 0, 0.2) - 0.5f) < 0.01f && std::fabs(peak(v, 1, 0, 0.2) - 0.5f) < 0.01f);
        destroy(g);
    }
    // Начало и конец по расписанию, onended ровно один раз.
    {
        Graph* g = create(RATE);
        int o = node(g, N_OSC);
        connect(g, o, node(g, N_DEST));
        start(g, o, 0.5, 0, -1); stop(g, o, 0.75);
        auto v = run(g, 1.0);
        assert(peak(v, 0, 0, 0.49) == 0 && peak(v, 0, 0.51, 0.74) > 0.9f && peak(v, 0, 0.76, 1.0) == 0);
        int ids[8];
        assert(takeEnded(g, ids, 8) == 1 && ids[0] == o && takeEnded(g, ids, 8) == 0);
        destroy(g);
    }
    Pcm half = dc(RATE, RATE);
    // Линейный подъём 0 -> 1 за секунду: в середине около 0.25 (0.5 сигнала * 0.5 усиления).
    {
        Graph* g = create(RATE);
        int s = node(g, N_SOURCE), k = node(g, N_GAIN);
        setPcm(g, s, &half); set(g, s, S_LOOP, 1);
        connect(g, s, k); connect(g, k, node(g, N_DEST));
        param(g, k, 0, P_SET_AT, 0, 0, 0);
        param(g, k, 0, P_LINEAR, 1, 1.0, 0);
        start(g, s, 0, 0, -1);
        auto v = run(g, 1.5);
        assert(std::fabs(sampleAt(v, 0, 0.5) - 0.25f) < 0.01f && std::fabs(sampleAt(v, 0, 1.2) - 0.5f) < 0.01f);
        // Значение параметра "сейчас" для страницы - конец подъёма.
        assert(std::fabs(paramValue(g, k, 0) - 1.0) < 1e-6);
        destroy(g);
    }
    // setTargetAtTime: через одну постоянную времени остаётся 1/e; cancel снимает расписание.
    {
        Graph* g = create(RATE);
        int s = node(g, N_SOURCE), k = node(g, N_GAIN);
        setPcm(g, s, &half); set(g, s, S_LOOP, 1);
        connect(g, s, k); connect(g, k, node(g, N_DEST));
        param(g, k, 0, P_TARGET, 0, 0.0, 0.1);
        start(g, s, 0, 0, -1);
        auto v = run(g, 0.3);
        assert(std::fabs(sampleAt(v, 0, 0.1) - 0.5f * (float)std::exp(-1.0)) < 0.01f);
        // Показательный спуск после cancel и setValueAtTime: 1 -> 0.01 за 0.2 с, в середине 0.1.
        double t = now(g);
        param(g, k, 0, P_CANCEL, 0, t, 0);
        param(g, k, 0, P_SET_AT, 1, t, 0);
        param(g, k, 0, P_EXP, 0.01, t + 0.2, 0);
        auto w = run(g, 0.3);
        assert(std::fabs(sampleAt(w, 0, 0.1) - 0.05f) < 0.005f);
        destroy(g);
    }
    // Панорама моно влево до упора: справа тишина, слева весь сигнал.
    {
        Graph* g = create(RATE);
        int s = node(g, N_SOURCE), p = node(g, N_PAN);
        setPcm(g, s, &half); set(g, s, S_LOOP, 1);
        param(g, p, 0, P_SET_BASE, -1, 0, 0);
        connect(g, s, p); connect(g, p, node(g, N_DEST));
        start(g, s, 0, 0, -1);
        auto v = run(g, 0.1);
        assert(std::fabs(sampleAt(v, 0, 0.05) - 0.5f) < 0.01f && std::fabs(sampleAt(v, 1, 0.05)) < 0.001f);
        destroy(g);
    }
    // Буфер 24 кГц длиной 1 с играет ровно секунду и на 48 кГц.
    {
        Pcm slow = dc(24000, 24000);
        Graph* g = create(RATE);
        int s = node(g, N_SOURCE);
        setPcm(g, s, &slow);
        connect(g, s, node(g, N_DEST));
        start(g, s, 0, 0, -1);
        auto v = run(g, 1.2);
        assert(peak(v, 0, 0.9, 0.99) > 0.49f && peak(v, 0, 1.01, 1.2) == 0);
        int ids[4]; assert(takeEnded(g, ids, 4) == 1);
        delete[] slow.data;
        destroy(g);
    }
    // Фильтр нижних частот 200 Гц: 5 кГц почти глушит, 50 Гц пропускает.
    for (int f : { 5000, 50 }) {
        Graph* g = create(RATE);
        int o = node(g, N_OSC), b = node(g, N_BIQUAD);
        param(g, o, 0, P_SET_BASE, f, 0, 0);
        set(g, b, S_TYPE, BQ_LOWPASS);
        param(g, b, 0, P_SET_BASE, 200, 0, 0);
        param(g, b, 1, P_SET_BASE, 0, 0, 0);
        connect(g, o, b); connect(g, b, node(g, N_DEST));
        start(g, o, 0, 0, -1);
        auto v = run(g, 0.5);
        float pk = peak(v, 0, 0.3, 0.5);
        if (f == 5000) assert(pk < 0.01f); else assert(pk > 0.9f && pk < 1.1f);
        destroy(g);
    }
    // Поток: без повтора кончается вместе с декодером, с повтором идёт дальше.
    {
        SineFeed a(4800), b(4800);
        Graph* g = create(RATE);
        int s1 = node(g, N_STREAM), s2 = node(g, N_STREAM);
        setFeed(g, s1, &a); setFeed(g, s2, &b); set(g, s2, S_LOOP, 1);
        connect(g, s1, node(g, N_DEST));
        start(g, s1, 0, 0, -1); start(g, s2, 0, 0.05, -1);
        auto v = run(g, 0.3);
        assert(peak(v, 0, 0.02, 0.09) > 0.25f && peak(v, 0, 0.11, 0.3) == 0);
        int ids[4]; int n = takeEnded(g, ids, 4);
        assert(n == 1 && ids[0] == s1);
        assert(position(g, s2) > 0.0 && position(g, s2) < 0.1);   // 0.05 + 0.3 по кругу в 0.1 с
        destroy(g);
    }
    // Уборка: отпущенные страницей узлы освобождаются, тысячи звуков не съедают места.
    {
        Graph* g = create(RATE);
        int dest = node(g, N_DEST);
        for (int i = 0; i < 3000; ++i) {
            int s = node(g, N_SOURCE), k = node(g, N_GAIN);
            assert(s >= 0 && k >= 0);
            setPcm(g, s, &half);
            connect(g, s, k); connect(g, k, dest);
            start(g, s, now(g), 0, 0.001);
            release(g, s); release(g, k);
            if (i % 50 == 0) run(g, 0.01);
        }
        run(g, 0.05);
        int s = node(g, N_SOURCE);
        assert(s >= 0 && s < 16);
        // Петля в графе не вешает рендер.
        int a = node(g, N_GAIN), b = node(g, N_GAIN);
        connect(g, a, b); connect(g, b, a); connect(g, b, dest);
        run(g, 0.01);
        destroy(g);
    }
    delete[] half.data;
    printf("webaudio: ok\n");
    return 0;
}
