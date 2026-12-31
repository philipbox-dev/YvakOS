// ЫвакОС - Bluetooth: интернет телефона (PAN, кадры Ethernet внутри BNEP). Модуль чистый.
#pragma once
#include "../../types.h"

namespace yvak::net::bt {
struct Port;
class Bnep {
public:
    enum class State : u8 { OFF, OPENING, ASKING, UP, REFUSED };
    void start(Port* p, u64 now);                            // подключиться к телефону
    void stop();
    void reset() { port_ = nullptr; cid_ = 0; st_ = State::OFF; }
    bool owns(u16 cid) const { return cid && cid == cid_; }
    void opened(u64 now);
    void closed();
    void tick(u64 now);
    // Кадр Ethernet из пакета: длина, 0 - кадра нет. me - наш адрес, he - телефона, старшим байтом вперёд.
    int  data(const u8* p, int n, const u8* me, const u8* he, u8* frame, int cap);
    bool send(const u8* frame, int n);
    State state() const { return st_; }
private:
    void ask(u64 now);
    Port* port_ = nullptr;
    u16 cid_ = 0;
    State st_ = State::OFF;
    u64 at_ = 0;
    int tries_ = 0;
};
}
