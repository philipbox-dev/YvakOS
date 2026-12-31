// ЫвакОС - видео MPEG-1 поверх pl_mpeg: кадр в поверхность, звук в поток.

#pragma once
#include "../audio/audio.hpp"
#include "../types.h"
#include "../ui/core.hpp"
#include "media.hpp"
#include "player.hpp"
#include "resample.hpp"
#include "speed_voice.hpp"
#include "../../third_party/pl_mpeg/plmbridge.h"

namespace yvak::media::mpeg {
bool isName(const char* name);

class Movie : public Player {
public:
    ~Movie() override;
    // Забирает источник себе. nullptr, если это не MPEG-1.
    static Movie* open(Source* src);

    int width() const override { return w_; }
    int height() const override { return h_; }
    yvak::u64 durationMs() const override;
    yvak::u64 posMs() const override;
    bool ended() const override { return ended_; }
    bool paused() const override { return paused_; }
    void pause(bool p) override;
    bool seekMs(yvak::u64 ms) override;
    void setSpeed(int pct) override { speed_ = pct; if (sound_) voice_.speed(pct); }

    // Докручивает проигрывание до nowMs. true, если кадр обновился.
    bool pump(yvak::u64 nowMs) override;
    const yvak::ui::Surface& frame() const override { return surf_; }

private:
    Movie() {}
    void* plm_ = nullptr;
    yvak_plm_src* bridge_ = nullptr;
    Source* src_ = nullptr;
    yvak::u64 off_ = 0;
    int w_ = 0, h_ = 0;
    bool ended_ = false, paused_ = false, fresh_ = false;
    yvak::u64 last_ = 0;
    yvak::ui::Surface surf_;
    Resampler rs_;
    bool sound_ = false;
    SpeedVoice voice_;
    int speed_ = 100;
    yvak::u32 frames_ = 0;

    friend void onVideo(void*, void*, void*);
    friend void onAudio(void*, void*, void*);
};
}
