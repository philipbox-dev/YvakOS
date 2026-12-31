// ЫвакОС - клиент Wi-Fi поверх любого радио: поиск сетей, вход, WPA2-PSK (CCMP), кадры Ethernet.
// Драйвер карты даёт Radio и отдаёт услышанные кадры. Всё, кроме очередей и команд, живёт в
// потоке драйвера: heard() и service() зовёт только он.
#pragma once
#include "internal.hpp"
#include "wifi.hpp"
#include "wpa.hpp"

namespace yvak::net {
enum class Sent { OK, BUSY, FAILED };

struct Radio {
    // Кадр 802.11 без контрольной суммы. data: можно на высокой скорости.
    Sent (*transmit)(u8* frame, int length, bool data) = nullptr;
    bool (*tune)(int channel, bool scanning) = nullptr;
    void (*associate)(const u8 bssid[6], int aid) = nullptr;
    void (*power)(bool on) = nullptr;            // перед каждой командой и при выключении
    const u8* channels = nullptr;
    int channelCount = 0;
    int dwellMs = 220;                           // сколько слушать канал при поиске
};

class Station {
public:
    void begin(const Radio& radio);
    Netif& netif() { return nif_; }
    const char* status() const { return state_; }
    bool linked() const { return phase_ == LINKED; }
    bool scanning() const { return scanAt_ >= 0; }
    bool wantsRadio() const { return scanning() || phase_ != IDLE; }

    // Команды от системы, из любого потока.
    bool setRadio(bool on);
    bool scan();
    bool connect(const wifi::Ap& ap, const u8 pmk[32]);
    void disconnect();
    bool send(const u8* ethernet, int length);
    int  poll(u8* ethernet, int capacity);

    // Из потока драйвера.
    void heard(u8* frame, int length, int dbm);
    void service();
    void down(const char* error = nullptr);
    void forget();                               // карту вынули

private:
    enum Phase { IDLE, AUTH, ASSOC, KEYS, LINKED };
    enum Command { NONE, SCAN, CONNECT, DISCONNECT };
    static constexpr int QUEUE = 64, FRAME = 1520;
    struct Packet { int length = 0; u8 data[FRAME]; };
    struct Queue { Packet p[QUEUE]; int head = 0, count = 0; bool put(const u8* d, int n); void clear() { head = count = 0; } };

    void run(Command command);
    void startConnect();
    void header(u8* f, u16 control, const u8* receiver, const u8* third);
    void sendAuth();
    void sendAssoc();
    Sent sendData(const u8* ethernet, int length, bool protect);
    void onBeacon(const u8* f, int length, int dbm);
    void onData(u8* f, int length, int dbm);
    void onEapol(const u8* payload, int size, bool encrypted);
    void link();
    void clearKeys();
    bool hasChannel(int channel) const;
    u8 channel() const { return radio_.channels[scanAt_]; }

    Radio radio_;
    Netif nif_;
    Lock lock_;
    Queue tx_, rx_;
    const char* state_ = "Не подключён";
    bool on_ = true;
    Command command_ = NONE;
    wifi::Ap requested_, ap_;
    u8 requestedPmk_[32] = {};
    int phase_ = IDLE, scanAt_ = -1, now_ = 1, tries_ = 0;
    u64 deadline_ = 0, lastRx_ = 0, lastTx_ = 0;
    u16 sequence_ = 0;
    wpa::Handshake handshake_;
    bool keys_ = false, haveGroup_[4] = {};
    u8 pairKey_[16] = {}, groupKeys_[4][16] = {};
    u64 txPn_ = 0, rxPn_[17] = {}, groupPn_[4][17] = {};
};
}
