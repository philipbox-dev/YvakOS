// ЫвакОС - Bluetooth: музыка в обе стороны (A2DP поверх AVDTP) и кнопки плеера (AVRCP).
// Модуль чистый. Один объект - одна связь, каналы L2CAP даёт Port.
#pragma once
#include "../../types.h"
#include "sbc.hpp"
#include "sdp.hpp"

namespace yvak::net::bt {
struct Port {
    virtual u16  open(u16 psm) = 0;                              // номер канала или 0
    virtual bool send(u16 cid, const u8* p, int n) = 0;
    virtual void close(u16 cid) = 0;
};

namespace avrcp {
enum Key : u8 { VOL_UP = 0x41, VOL_DOWN = 0x42, MUTE = 0x43, PLAY = 0x44, STOP = 0x45, PAUSE = 0x46, REWIND = 0x48, FORWARD = 0x49, NEXT = 0x4B, PREV = 0x4C };
constexpr int TEXT = 128;
struct Track { char title[TEXT] = {}, artist[TEXT] = {}; bool playing = false; };
}

class Music;
struct MusicEvents {
    virtual void streamOpen(Music&) {}                           // договорились о формате
    virtual void streamPlay(Music&, bool) {}
    virtual void streamData(Music&, const u8*, int) {}           // кадры SBC подряд
    virtual void streamClosed(Music&) {}
    virtual void key(Music&, u8) {}                              // нажали кнопку на устройстве
    virtual void track(Music&) {}
    virtual void volume(Music&, int) {}                          // 0..127, просит телефон
};

class Music {
public:
    enum class Role : u8 { NONE, RECEIVE, SEND };
    void start(Port* p, MusicEvents* e, int link);
    void stop();
    void known(const sdp::Services& s, u64 now);                 // узнали, что умеет устройство
    void opened(u16 cid, u16 psm, bool ours, int mtu, u64 now);
    void data(u16 cid, const u8* p, int n, u64 now);
    void closed(u16 cid);
    bool owns(u16 cid) const { return cid && (cid == sig_ || cid == med_ || cid == ctl_); }
    void tick(u64 now);

    Role role() const { return role_; }
    int  link() const { return link_; }
    bool ready() const { return st_ >= St::OPEN; }               // поток открыт, можно играть
    bool playing() const { return st_ == St::PLAY; }
    const sbc::Format& format() const { return fmt_; }
    int  frameRoom() const { return (mtu_ - 13) / fmt_.bytes(); }   // кадров SBC в одном пакете
    void play(bool on);                                          // только когда шлём мы
    bool sendFrames(const u8* sbc, int bytes, int frames);
    bool controls() const { return ctl_ && ctlUp_; }
    bool press(u8 key);
    const avrcp::Track& track() const { return track_; }
    void setOurs(const char* title, bool playing);               // что играет у нас: видно на наушниках
    void setVolume(int v);                                       // 0..127, сообщить телефону

private:
    enum class St : u8 { IDLE, ASK, CAPS, CONFIG, OPENING, MEDIA, OPEN, PLAY };
    void signal(u8 id, const u8* p, int n);
    void reply(const u8* cmd, u8 kind, const u8* p, int n);
    void command(const u8* p, int n);
    void answer(const u8* p, int n, bool ok);
    void nextEnd();
    void choose(const u8* caps, int n);
    void idle();
    int  caps(u8* o, int seid) const;
    bool configure(const u8* p, int n, u8& what, u8& why);
    void avc(u8 label, bool response, const u8* p, int n);
    void send(u8 label, bool response, const u8* p, int n);
    void vendor(u8 label, bool response, u8 type, u8 pdu, const u8* p, int n);
    void vendorIn(u8 label, u8 type, bool response, u8 pdu, const u8* p, int n);
    void attributes(const u8* p, int n);
    void ask(u8 event);
    void askTrack();

    Port* port_ = nullptr;
    MusicEvents* ev_ = nullptr;
    int link_ = -1;
    sdp::Services peer_;
    bool known_ = false, tried_ = false, wantPlay_ = false, asked_ = false;
    u64 callAt_ = 0, ctlAt_ = 0, sentAt_ = 0, now_ = 0;
    u16 sig_ = 0, med_ = 0, ctl_ = 0;
    bool sigUp_ = false, ctlUp_ = false, sigOurs_ = false;
    int mtu_ = 672, ctlMtu_ = 672;
    Role role_ = Role::NONE;
    St st_ = St::IDLE;
    u8 label_ = 0, sent_ = 0, sentLabel_ = 0, theirs_ = 0, ends_[8] = {};
    int endN_ = 0, endAt_ = 0;
    u8 codec_[4] = {};
    sbc::Format fmt_;
    u16 seq_ = 0;
    u32 stamp_ = 0;
    // AVRCP
    avrcp::Track track_;
    char ours_[avrcp::TEXT] = {};
    bool oursPlaying_ = false;
    int volume_ = 127;
    u8 ctlLabel_ = 0;
    i8 wants_[3] = { -1, -1, -1 };                               // кто ждёт вестей: состояние, песня, громкость
    u8 part_[1024];
    int partN_ = 0; u8 partPdu_ = 0;
};
}
