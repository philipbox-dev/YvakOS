// ЫвакОС - Bluetooth: RFCOMM, последовательные порты поверх L2CAP. На них живут сообщения и контакты.
// Модуль чистый: пакеты уходят через Wire. Один объект - одна связь с устройством.
#pragma once
#include "../../types.h"

namespace yvak::net::bt::rfcomm {
constexpr int MAX_PORTS = 8, TX = 4096, FRAME = 990;        // FRAME - самый большой кусок данных
constexpr int CREDITS = 8;

struct Wire {
    virtual bool rfSend(const u8* p, int n) = 0;            // пакет L2CAP
    virtual void rfClose() = 0;                             // закрыть канал L2CAP
    virtual bool rfAccepts(int channel) = 0;                // пускать ли к нам
    virtual void rfOpened(int port, int channel, bool ours) = 0;
    virtual void rfData(int port, const u8* p, int n) = 0;
    virtual void rfClosed(int port) = 0;
};

class Mux {
public:
    void open(Wire* w, bool initiator, int mtu);            // канал L2CAP открылся
    void shut();                                            // закрылся
    bool active() const { return w_; }
    void feed(const u8* p, int n);
    int  connect(int channel);                              // номер порта или -1, готов по rfOpened
    bool send(int port, const u8* p, int n);                // всё или ничего
    void close(int port);
    void flush();                                           // дослать, что ждало места
private:
    enum St : u8 { FREE, WAIT, ASKED, CALLING, OPEN };
    struct Port { St st = FREE; bool ours = false; u8 dlci = 0; int size = 127, credit = 0, owed = 0, head = 0, used = 0; u8 tx[TX]; };
    bool frame(u8 dlci, u8 ctl, bool command, const u8* p, int n, int credit = -1);
    void control(u8 type, bool command, const u8* p, int n);
    void onControl(const u8* p, int n);
    void ask(Port& p);
    void modem(Port& p, bool command);
    void drop(Port& p);
    Port* find(u8 dlci);
    int index(const Port& p) const { return (int)(&p - port_); }
    Wire* w_ = nullptr;
    bool first_ = false, up_ = false;
    int mtu_ = 0;
    Port port_[MAX_PORTS];
};
}
