// ЫвакОС - Bluetooth: SBC, обязательный для всех кодек музыки (A2DP 1.3, приложение B).
// Только целые числа: считается в потоке ядра, где регистры SSE не сохраняются.
#pragma once
#include "../../types.h"

namespace yvak::net::bt::sbc {
enum Mode : u8 { MONO, DUAL, STEREO, JOINT };
struct Format {
    u32 rate = 48000;
    Mode mode = JOINT;
    u8 blocks = 16, bands = 8, pool = 53;
    bool snr = false;
    int channels() const { return mode == MONO ? 1 : 2; }
    int samples() const { return blocks * bands; }        // кадров звука в одном кадре SBC
    int bytes() const;                                     // длина кадра SBC
};
constexpr int MAX_FRAME = 1030, MAX_SAMPLES = 128;

bool parse(const u8* p, int n, Format& f);                 // заголовок кадра

class Decoder {
public:
    // Один кадр. Возвращает, сколько байт съедено, 0 - кадр негодный. pcm: samples() * channels().
    int decode(const u8* p, int n, i16* pcm, Format& f);
private:
    i32 v_[2][160] = {};
    int at_[2] = {};
};
class Encoder {
public:
    int encode(const i16* pcm, const Format& f, u8* out);  // длина кадра
private:
    i16 x_[2][80] = {};
};
}
