// ЫвакОС - Bluetooth и звук системы: музыка телефона идёт в микшер, звук компьютера в наушники.
#pragma once
#include "profiles.hpp"

namespace yvak::net::bt {
class Sound : public ProfileEvents {
public:
    void tick(u64 now);                                      // отдаёт наушникам очередную порцию
    Music* active() const { return m_; }
    void setOurs(const char* title, bool playing);
    bool sounding() const { return m_ && m_->playing() && !quiet_; }

    void streamOpen(Music& m) override;
    void streamPlay(Music& m, bool on) override;
    void streamData(Music& m, const u8* p, int n) override;
    void streamClosed(Music& m) override;
    void key(Music& m, u8 k) override;
    void track(Music& m) override;
    void volume(Music& m, int v) override;
    volatile bool changed = false;

private:
    void closeStream();
    Music* m_ = nullptr;                                     // звук ведёт одно устройство
    sbc::Decoder dec_;
    sbc::Encoder enc_;
    int stream_ = -1, volume_ = 127;
    u32 rate_ = 0;
    int channels_ = 0;
    bool warm_ = false, quiet_ = true, oursPlaying_ = false;
    u64 next_ = 0, heard_ = 0;
};
}
