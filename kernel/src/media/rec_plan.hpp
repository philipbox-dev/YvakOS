// ЫвакОС - расчёты записи экрана: когда брать кадр, сколько звука пора писать, размер
// картинки. Без ядра, проверяет test_recplan.
#pragma once
#include "../types.h"

namespace yvak::media::rec {
constexpr u32 AUDIO_RATE = 48000;
constexpr u32 SLACK_MS = 150;       // звук пишем с таким отставанием: кольцо успевает наполниться
constexpr u32 GAP_MS = 400;         // отстали сильнее - карта молчит, дописываем тишину
constexpr int MAX_SIDE = 2560;      // шире кодировщик в реальном времени не успевает

// Кадры идут по сетке от начала записи: опоздавший кадр сетку не сдвигает.
struct Pacer {
    u32 fps = 30;
    u64 next = 0;
    bool due(u64 ms) {
        if (ms < next) return false;
        u64 k = ms * fps / 1000 + 1;
        next = (k * 1000 + fps - 1) / fps;
        return true;
    }
};

struct AudioStep { u32 take = 0, silence = 0; };
// elapsedMs прошло с начала, done кадров уже записано, ready лежит в кольце.
inline AudioStep audioStep(u64 elapsedMs, u64 done, u32 ready, bool last) {
    AudioStep s;
    u64 slack = last ? 0 : SLACK_MS;
    u64 want = elapsedMs > slack ? (elapsedMs - slack) * AUDIO_RATE / 1000 : 0;
    if (want <= done) return s;
    u64 need = want - done;
    s.take = need < ready ? (u32)need : ready;
    u64 left = need - s.take;
    // Мелкую нехватку не затыкаем: щелчки слышнее, чем сдвиг на доли секунды.
    if (left && (last || left > (u64)(GAP_MS - SLACK_MS) * AUDIO_RATE / 1000)) s.silence = (u32)left;
    return s;
}

// Во сколько раз уменьшать и какой выйдет кадр: стороны чётные, как просит H.264.
struct FrameSize { int step = 1, w = 0, h = 0; };
inline FrameSize frameSize(int srcW, int srcH) {
    FrameSize f;
    while ((srcW > srcH ? srcW : srcH) / f.step > MAX_SIDE) ++f.step;
    f.w = srcW / f.step & ~1;
    f.h = srcH / f.step & ~1;
    return f;
}

// Поток экрана на телефон подстраивается под Wi-Fi: сеть не берёт кадры - сжимаем сильнее,
// несколько секунд всё уходит сразу - понемногу возвращаем качество.
class LiveRate {
public:
    static constexpr int MIN = 700000, START = 4000000, MAX = 8000000;
    static constexpr u64 STUCK_MS = 150, CALM_MS = 3000;
    int bits() const { return bits_; }
    // Кадр уходит, перед этим ждали сеть waited мс. true - поток сменился.
    bool sent(u64 now, u64 waited) {
        const int was = bits_;
        if (waited >= STUCK_MS) { bits_ = bits_ * 2 / 3; if (bits_ < MIN) bits_ = MIN; calm_ = now; }
        else if (!calm_) calm_ = now;
        else if (now - calm_ >= CALM_MS) { bits_ = bits_ * 5 / 4; if (bits_ > MAX) bits_ = MAX; calm_ = now; }
        return bits_ != was;
    }
private:
    int bits_ = START;
    u64 calm_ = 0;
};

inline int bitrate(int w, int h, int fps) {
    i64 b = (i64)w * h * fps * 8 / 100;
    return b < 800000 ? 800000 : b > 16000000 ? 16000000 : (int)b;
}
}
