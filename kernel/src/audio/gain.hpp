// ЫвакОС - шкала громкости. Проценты на ползунке не амплитуда: слух логарифмический,
// и при прямой шкале 20% это всего -14 дБ, а вся тихая часть зажата в первые 2-3%.
// Как в PipeWire и PulseAudio: усиление = (проценты/100)^3, 20% = -42 дБ, 50% = -18 дБ.
// Множитель в Q24: при 1% он ещё не ноль (16 из 2^24).
#pragma once
#include "../types.h"

namespace yvak::audio {

constexpr int GAIN_SHIFT = 24;

// Общую громкость можно поднять выше 100% ("Громче 100%" в окне звука), как в
// PulseAudio: та же кривая, 150% это +10,6 дБ. Громкость плеера выше 100% не бывает.
constexpr int MAX_VOLUME = 150;

inline int clampPct(int p) { return p < 0 ? 0 : p > 100 ? 100 : p; }
inline int clampMaster(int p) { return p < 0 ? 0 : p > MAX_VOLUME ? MAX_VOLUME : p; }

// Общая громкость системы.
inline i64 masterGain(int pct) {
    const i64 v = clampMaster(pct);
    return v * v * v * (i64(1) << GAIN_SHIFT) / 1000000;
}

// Поток плеера: своя громкость (квадрат, как и раньше) поверх общей.
inline i64 streamGain(int streamPct, int masterPct) {
    const i64 s = clampPct(streamPct), m = clampMaster(masterPct);
    return s * s * m * m * m * (i64(1) << GAIN_SHIFT) / 10000000000;
}

// Те же проценты в новой шкале для громкости, сохранённой при прямой: на слух не меняется.
// Наименьшее n, при котором n^3 / 100^3 не тише old / 100.
inline int linearToPerceptual(int oldPct) {
    const i64 want = (i64)clampPct(oldPct) * 10000;
    int n = 0;
    while (n < 100 && (i64)n * n * n < want) ++n;
    return n;
}

inline i32 scaled(i32 sample, i64 gain) { return (i32)((i64)sample * gain >> GAIN_SHIFT); }

// После усиления выше 100% отсчёт может не влезть в 16 бит: упираю в край.
inline i16 sat16(i32 v) { return (i16)(v > 32767 ? 32767 : v < -32768 ? -32768 : v); }

}  // namespace yvak::audio
