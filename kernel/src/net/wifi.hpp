// ЫвакОС - Wi-Fi со стороны системы: список сетей, подключение, пароли.

#pragma once
#include "../types.h"

namespace yvak::net::wifi {
using yvak::u8;
using yvak::u64;

struct Ap {
    char ssid[33] = {};
    u8 bssid[6] = {};
    int channel = 0;
    int rssi = -100;
    bool secure = false;
    bool wpa2 = false;
    u8 groupCipher = 4;
};

enum State { ST_NONE, ST_OFF, ST_IDLE, ST_SCANNING, ST_CONNECTING, ST_CONNECTED, ST_FAILED };

struct Driver {
    const char* name = nullptr;
    bool (*setRadio)(bool on) = nullptr;
    bool (*scan)() = nullptr;
    bool (*connect)(const Ap& ap, const u8 pmk[32]) = nullptr;
    void (*disconnect)() = nullptr;
};

bool available();
const char* cardName();
int  state();
const char* stateText();
const char* lastError();
bool radioOn();
void setRadio(bool on);
void scan();
int  apCount();
bool apAt(int i, Ap& out);
u64  version();
bool known(const char* ssid);

bool connect(const char* ssid, const char* pass);
void disconnect();
void forget(const char* ssid);
void save(const char* ssid, const char* pass);   // запомнить, не подключаясь
// Зовётся из цикла стола: сама ищет сохранённые сети и подключается к самой сильной.
void autoTick();
int  savedCount();
bool savedAt(int i, char ssid[33]);
const char* connectedSsid();
int  signalBars();

void registerDriver(const Driver& d);
void unregisterDriver(const char* name);
void reportScanStart();
void reportAp(const Ap& ap);
void reportScanDone();
void reportState(int st, const char* err = nullptr);
void reportSignal(int rssi);

void demo(bool on);
}
