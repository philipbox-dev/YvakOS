// ЫвакОС - Bluetooth: всё, что живёт над каналами, кроме ввода. Раздаёт каналы музыке и справочнику.
#pragma once
#include "host.hpp"
#include "bnep.hpp"
#include "messages.hpp"
#include "music.hpp"
#include "sdp.hpp"

namespace yvak::net::bt {
struct ProfileEvents : MusicEvents {
    virtual void servicesKnown(int, const sdp::Services&) {}
    virtual void frame(int, const u8*, int) {}                   // кадр Ethernet из телефона
};

class Profiles : public Upper {
public:
    void begin(Host* h, ProfileEvents* e);
    void tick(u64 now);
    Music* music(int link) { return side_[link].on ? &side_[link].music : nullptr; }
    const sdp::Services* services(int link) const { return side_[link].on && side_[link].asked ? &side_[link].query.services() : nullptr; }

    Bnep* net(int link) { return side_[link].on ? &side_[link].net : nullptr; }
    Messages* sms(int link) { return side_[link].on ? &side_[link].sms : nullptr; }
    bool startNet(int link);                                     // false - устройство этого не умеет
    bool startSms(int link);

    bool accepts(int link, u16 psm) override;
    void up(int link) override;
    void down(int link) override;
    void opened(int link, u16 cid, u16 psm, bool ours, u16 mtu) override;
    void data(int link, u16 cid, const u8* p, int n) override;
    void closed(int link, u16 cid, u16 psm) override;

private:
    struct Side : Port {
        Host* host = nullptr;
        int link = 0;
        bool on = false, asked = false;                          // связь зашифрована, справочник прочитан
        u16 book = 0;                                            // канал нашего вопроса к справочнику
        sdp::Query query;
        Music music;
        Bnep net;
        Messages sms;
        struct Asker { u16 cid = 0; int mtu = 0; } asker[3];     // кто спрашивает нас
        u16  open(u16 psm) override { return host->openChannel(link, psm); }
        bool send(u16 cid, const u8* p, int n) override { return host->sendTo(link, cid, p, n); }
        void close(u16 cid) override { host->closeChannel(link, cid); }
    };
    void wake(int link);                                         // заводит музыку, как только она понадобилась
    void learned(Side& s);
    Host* host_ = nullptr;
    ProfileEvents* ev_ = nullptr;
    u64 now_ = 0;
    Side side_[MAX_LINKS];
};
}
