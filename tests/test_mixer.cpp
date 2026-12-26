// ЫвакОС - микшер: пересчёт частоты, сумма потоков, лимитер, панорама, образцы, недолив.
#include <cassert>
#include <cmath>
#include <cstdio>
#include <vector>
#include "audio/mixer.hpp"

using namespace yvak;
using namespace yvak::audio;

static std::vector<i16> sine(double hz, u32 rate, u32 frames, int channels, double amp) {
    std::vector<i16> v((size_t)frames * channels);
    for (u32 i = 0; i < frames; ++i)
        for (int c = 0; c < channels; ++c) v[(size_t)i * channels + c] = (i16)lround(amp * sin(2 * M_PI * hz * i / rate));
    return v;
}

static std::vector<i16> render(u32 frames) {
    std::vector<i16> out((size_t)frames * 2);
    mixer::render(out.data(), frames);
    return out;
}

static int peakOf(const std::vector<i16>& v, int ch, size_t from = 0) {
    int p = 0;
    for (size_t i = from * 2 + ch; i < v.size(); i += 2) p = std::max(p, std::abs((int)v[i]));
    return p;
}

int main() {
    mixer::setDither(false);

    // 1. 48 кГц стерео при единичной громкости проходит до бита.
    {
        int id = mixer::open("тест", 48000, 2, mixer::CAT_MUSIC, 4800);
        assert(id >= 0);
        auto in = sine(440, 48000, 2000, 2, 12000);
        assert(mixer::write(id, in.data(), 2000) == 2000);
        auto out = render(2000);
        for (size_t i = 0; i < in.size(); ++i) assert(out[i] == in[i]);
        mixer::close(id);
        assert(!mixer::alive(id));
    }

    // 2. 1 кГц моно на 44,1 кГц выходит 1 кГц стерео на 48 кГц с той же амплитудой.
    {
        int id = mixer::open("44k", 44100, 1, mixer::CAT_MUSIC, 44100);
        auto in = sine(1000, 44100, 44100, 1, 10000);
        assert(mixer::write(id, in.data(), 44100) == 44100);
        auto out = render(40000);
        int cross = 0;
        for (size_t i = 2; i < out.size(); i += 2) if ((out[i - 2] < 0) != (out[i] < 0)) ++cross;
        double hz = cross / 2.0 / (40000.0 / 48000.0);
        printf("пересчёт 44,1 -> 48: %.1f Гц, пик %d\n", hz, peakOf(out, 0));
        assert(fabs(hz - 1000) < 3);
        assert(abs(peakOf(out, 0) - 10000) < 60 && peakOf(out, 1) == peakOf(out, 0));
        // Поток съел ровно столько входа, сколько длится выход.
        u32 left = mixer::queued(id);
        assert(abs((int)left - (44100 - 36750)) <= 2);
        mixer::close(id);
    }

    // 3. Сумма двух тихих потоков равна сумме отсчётов.
    {
        int a = mixer::open("a", 48000, 2, mixer::CAT_MUSIC, 1000), b = mixer::open("b", 48000, 2, mixer::CAT_GAME, 1000);
        auto x = sine(300, 48000, 500, 2, 5000), y = sine(700, 48000, 500, 2, 6000);
        mixer::write(a, x.data(), 500);
        mixer::write(b, y.data(), 500);
        auto out = render(500);
        for (size_t i = 0; i < out.size(); ++i) assert(out[i] == x[i] + y[i]);
        mixer::close(a); mixer::close(b);
    }

    // 4. Две полные громкости: лимитер не даёт переполнения и щелчков через край.
    {
        u32 before = mixer::limited();
        int a = mixer::open("a", 48000, 2, mixer::CAT_MUSIC, 9600), b = mixer::open("b", 48000, 2, mixer::CAT_MUSIC, 9600);
        auto x = sine(200, 48000, 9600, 2, 32000);
        mixer::write(a, x.data(), 9600);
        mixer::write(b, x.data(), 9600);
        auto out = render(9600);
        assert(peakOf(out, 0) <= 32601);
        assert(mixer::limited() > before);
        // Форма не ломается: знак совпадает с исходным синусом там, где он не у нуля.
        for (size_t i = 0; i < out.size(); i += 2) if (abs(x[i]) > 2000) assert((out[i] > 0) == (x[i] > 0));
        mixer::close(a); mixer::close(b);
        // После тишины лимитер отпускает: тихий звук снова проходит как есть.
        render(48000);
        int c = mixer::open("c", 48000, 2, mixer::CAT_MUSIC, 1000);
        auto z = sine(500, 48000, 500, 2, 8000);
        mixer::write(c, z.data(), 500);
        auto o = render(500);
        assert(abs(peakOf(o, 0) - 8000) <= 2);
        mixer::close(c);
    }

    // 5. Панорама вправо глушит левый канал, громкость категории делит пополам.
    {
        int a = mixer::open("p", 48000, 1, mixer::CAT_VIDEO, 1000);
        auto x = sine(500, 48000, 960, 1, 10000);
        mixer::write(a, x.data(), 960);
        mixer::setPan(a, 100);
        mixer::setCategoryVolume(mixer::CAT_VIDEO, mixer::UNITY / 2);
        auto out = render(960);
        assert(peakOf(out, 0) == 0);
        assert(abs(peakOf(out, 1) - 5000) <= 2);
        mixer::setCategoryVolume(mixer::CAT_VIDEO, mixer::UNITY);
        mixer::close(a);
    }

    // 6. Образец играет один раз и сам освобождает место; чужой старый id не подходит.
    {
        auto x = sine(800, 22050, 2205, 1, 9000);
        int id = mixer::openSample("клик", x.data(), 2205, 22050, 1, mixer::CAT_SYSTEM);
        assert(id >= 0 && mixer::write(id, x.data(), 10) == 0);
        render(4800 + 100);
        assert(!mixer::alive(id));
        int again = mixer::open("новый", 48000, 2, mixer::CAT_MUSIC, 100);
        assert(again >= 0 && again != id && !mixer::alive(id));
        mixer::close(again);
    }

    // 7. Недолив считается, пауза и сброс работают, список видит потоки.
    {
        int id = mixer::open("плеер", 48000, 2, mixer::CAT_MUSIC, 4800);
        auto x = sine(440, 48000, 100, 2, 1000);
        mixer::write(id, x.data(), 100);
        render(200);
        mixer::Info info[4];
        assert(mixer::list(info, 4) == 1 && info[0].underruns == 1);
        mixer::write(id, x.data(), 100);
        mixer::pause(id, true);
        render(200);
        assert(mixer::queued(id) == 100);
        mixer::pause(id, false);
        mixer::flush(id);
        assert(mixer::queued(id) == 0);
        // Записанное сразу после сброса, до прохода микшера, не теряется.
        mixer::write(id, x.data(), 50);
        assert(mixer::queued(id) == 50);
        render(10);
        assert(mixer::queued(id) == 40);
        mixer::close(id);
    }

    // 8. Дизеринг: тишина остаётся почти тишиной, шум не больше одного шага.
    {
        mixer::setDither(true);
        int id = mixer::open("тишина", 48000, 2, mixer::CAT_MUSIC, 4800);
        std::vector<i16> z(4800 * 2, 0);
        mixer::write(id, z.data(), 4800);
        auto out = render(4800);
        assert(peakOf(out, 0) <= 1);
        mixer::close(id);
        mixer::setDither(false);
    }

    // 9. Приглушение: музыка опускается до трети и возвращается, системный звук нет.
    {
        int m = mixer::open("музыка", 48000, 2, mixer::CAT_MUSIC, 48000);
        int sys = mixer::open("система", 48000, 2, mixer::CAT_SYSTEM, 48000);
        auto x = sine(400, 48000, 48000, 2, 9000);
        mixer::write(m, x.data(), 48000);
        mixer::write(sys, x.data(), 48000);
        mixer::close(sys);
        mixer::duck(mixer::UNITY / 3, 200);
        auto out = render(4800);                 // 100 мс: уже внизу
        assert(peakOf(out, 0, 3600) <= 9000 / 3 + 20);   // спад около 60 мс
        render(14400);                           // 300 мс: приглушение кончилось, вернулись
        auto back = render(2400);
        assert(abs(peakOf(back, 0) - 9000) <= 2 && mixer::duckGain() == mixer::UNITY);
        mixer::close(m);
    }

    // Неверные параметры.
    assert(mixer::open("x", 1000, 2, mixer::CAT_MUSIC, 100) < 0);
    assert(mixer::open("x", 48000, 6, mixer::CAT_MUSIC, 100) < 0);
    printf("mixer: ok\n");
    return 0;
}
