// ЫвакОС - общий вид проигрывателя: MPEG-1 и MP4 для окна видео одинаковы.

#pragma once
#include "../types.h"
#include "../ui/core.hpp"
#include "media.hpp"

namespace yvak::media {

class Player {
public:
    virtual ~Player() {}
    virtual int width() const = 0;
    virtual int height() const = 0;
    virtual yvak::u64 durationMs() const = 0;
    virtual yvak::u64 posMs() const = 0;
    virtual bool ended() const = 0;
    virtual bool paused() const = 0;
    virtual void pause(bool p) = 0;
    virtual bool seekMs(yvak::u64 ms) = 0;
    // Скорость в процентах, 50-200. Высота голоса не меняется.
    virtual void setSpeed(int pct) = 0;
    virtual bool pump(yvak::u64 nowMs) = 0;
    virtual const yvak::ui::Surface& frame() const = 0;
};

bool isVideoName(const char* name);
// Забирает источник себе. nullptr, если формат не наш.
Player* openVideo(Source* src, const char* name);
// Заворачивает плеер так, что кадры считает отдельный поток (videothread.cpp).
Player* threaded(Player* inner);

// Только ради кадра (миниатюры в Файлах): без звука и без своего потока, на паузе.
// Звуковой поток один на систему, его нельзя отбирать у играющей музыки.
Player* openVideoFrames(Source* src, const char* name);
// Открывается ли сейчас видео без звука (смотрят mpeg.cpp и mp4.cpp).
bool quietOpen();
}
