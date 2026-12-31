// ЫвакОС - Bluetooth: СМС телефона (MAP: OBEX поверх RFCOMM). Модуль чистый.
// Переписка нигде не сохраняется: связь кончилась - память вытерта.
#pragma once
#include "../../types.h"
#include "rfcomm.hpp"
#include "sdp.hpp"

namespace yvak::net::bt {
struct Port;
struct Sms {
    char handle[24] = {}, when[20] = {};                     // ГГГГММДДTЧЧММСС
    char name[64] = {}, number[32] = {}, text[512] = {};
    bool read = true;
};

class Messages : public rfcomm::Wire {
public:
    static constexpr int KEEP = 30, TEXT = 1200;
    enum class State : u8 { OFF, OPENING, WAITING, READY, REFUSED };   // WAITING - телефон спрашивает человека
    void start(Port* p, const sdp::Services& s, u64 now);
    void stop();                                             // закрыть и забыть
    void reset();                                            // связи уже нет
    bool wantsChannel() const { return st_ != State::OFF; }  // ждём ли обратный звонок с новостями
    bool owns(u16 cid) const { return cid && cid == cid_; }
    void opened(u16 cid, bool ours, int mtu, u64 now);
    void data(const u8* p, int n, u64 now);
    void closed();
    void tick(u64 now);

    State state() const { return st_; }
    int count() const { return n_; }
    const Sms& sms(int i) const { return sms_[i]; }
    u32 version() const { return ver_; }
    u32 fresh() const { return fresh_; }                     // сколько новых пришло, пока мы на связи
    void open(const char* handle);                           // прочитать целиком
    bool send(const char* number, const char* text);         // false - занято или пусто
    int  sent() const { return sent_; }                      // 0 не слали, 1 уходит, 2 ушло, -1 отказ

    bool rfSend(const u8* p, int n) override;
    void rfClose() override;
    bool rfAccepts(int channel) override { return channel == sdp::MNS_CHANNEL && st_ != State::OFF; }
    void rfOpened(int port, int channel, bool ours) override;
    void rfData(int port, const u8* p, int n) override;
    void rfClosed(int port) override;

private:
    enum class Op : u8 { NONE, CONNECT, PATH1, PATH2, NOTIFY, LIST, BODY, SEND, SEEN };
    void next();
    void begin(Op op);
    void push();                                             // очередной кусок отправляемого
    void answer(const u8* p, int n);
    void done(bool ok);
    void server(const u8* p, int n);
    void list();
    void body();
    void fail();

    Port* port_ = nullptr;
    State st_ = State::OFF;
    rfcomm::Mux mux_;
    u16 cid_ = 0;
    int main_ = -1, news_ = -1;                              // порты: разговор и новости
    u8 channel_ = 0, box_ = 0, types_ = 0;
    u32 conn_ = 0;
    bool hasConn_ = false, wantList_ = false, listed_ = false, wantSend_ = false;
    char wantOpen_[24] = {}, wantSeen_[24] = {};
    Op op_ = Op::NONE;
    u64 now_ = 0, since_ = 0, listAt_ = 0;
    int peerMax_ = 255;
    u8 rx_[4200], srx_[1100], in_[24576];
    int rxN_ = 0, srxN_ = 0, inN_ = 0;
    char out_[TEXT + 600];                                   // уходящее письмо
    int outN_ = 0, outAt_ = 0, sent_ = 0;
    Sms sms_[KEEP];
    int n_ = 0;
    u32 ver_ = 1, fresh_ = 0;
};
}
