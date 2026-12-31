// ЫвакОС - клиент Wi-Fi поверх любого радио (см. station.hpp).
#include "station.hpp"
#include "ccmp.hpp"
#include "tls.hpp"
#include "../lib/klog.hpp"
#include "../lib/string.h"

namespace yvak::net {
namespace {
constexpr int HEADER = 24, LLC = 8, ANSWER_MS = 700, ANSWER_TRIES = 4, KEYS_MS = 10000, LOST_MS = 30000, ALIVE_MS = 20000;
// Ответ с неверным паролем точка просто не принимает: тишина или отключение посреди рукопожатия.
constexpr const char* WRONG_PASSWORD = "Точка не приняла пароль";
constexpr u8 SNAP[6] = { 0xaa, 0xaa, 3, 0, 0, 0 };
constexpr u16 PROTECTED = 0x4000, MORE_FRAGMENTS = 0x0400, QOS = 0x80, EAPOL = 0x888e;

u16 le16(const u8* p) { return (u16)(p[0] | p[1] << 8); }
void put16(u8* p, u16 v) { p[0] = (u8)v; p[1] = (u8)(v >> 8); }

// Сеть годится, если в ней есть CCMP и вход по паролю, а защита служебных кадров не обязательна.
bool goodRsn(const u8* p, int n) {
    if (n < 8 || le16(p) != 1 || memcmp(p + 2, "\x00\x0f\xac\x04", 4)) return false;
    int count = le16(p + 6), at = 8;
    bool cipher = false, psk = false;
    if (count < 1 || count > (n - at) / 4) return false;
    for (int i = 0; i < count; ++i, at += 4) if (!memcmp(p + at, "\x00\x0f\xac\x04", 4)) cipher = true;
    if (at + 2 > n) return false;
    count = le16(p + at); at += 2;
    if (count < 1 || count > (n - at) / 4) return false;
    for (int i = 0; i < count; ++i, at += 4) if (!memcmp(p + at, "\x00\x0f\xac\x02", 4)) psk = true;
    if (at + 2 <= n && (le16(p + at) & 0x40)) return false;
    return cipher && psk;
}
}

bool Station::Queue::put(const u8* d, int n) {
    if (count == QUEUE || n > FRAME) return false;
    Packet& k = p[(head + count++) % QUEUE];
    k.length = n;
    memcpy(k.data, d, (usize)n);
    return true;
}

void Station::begin(const Radio& radio) {
    radio_ = radio;
    on_ = wifi::radioOn();
    command_ = on_ ? NONE : DISCONNECT;
    phase_ = IDLE; scanAt_ = -1;
    state_ = "Не подключён";
}

bool Station::hasChannel(int channel) const {
    for (int i = 0; i < radio_.channelCount; ++i) if (radio_.channels[i] == channel) return true;
    return false;
}

// ---------------- Команды ----------------
bool Station::setRadio(bool on) { Guard g(lock_); on_ = on; command_ = DISCONNECT; return true; }
bool Station::scan() { Guard g(lock_); if (!on_ || nif_.link) return false; command_ = SCAN; return true; }
bool Station::connect(const wifi::Ap& ap, const u8 pmk[32]) {
    Guard g(lock_);
    if (!on_ || !hasChannel(ap.channel) || (ap.secure && (!ap.wpa2 || ap.groupCipher != 4))) return false;
    requested_ = ap;
    memcpy(requestedPmk_, pmk, 32);
    command_ = CONNECT;
    return true;
}
void Station::disconnect() { Guard g(lock_); command_ = DISCONNECT; }

bool Station::send(const u8* f, int n) {
    Guard g(lock_);
    return nif_.link && n >= 14 && n <= 1518 && tx_.put(f, n);
}
int Station::poll(u8* f, int cap) {
    Guard g(lock_);
    if (!rx_.count) return 0;
    Packet& p = rx_.p[rx_.head];
    int n = p.length <= cap ? p.length : 0;
    memcpy(f, p.data, (usize)n);
    rx_.head = (rx_.head + 1) % QUEUE; --rx_.count;
    return n;
}

// ---------------- Состояние ----------------
void Station::clearKeys() {
    keys_ = false; txPn_ = 0;
    memset(pairKey_, 0, sizeof pairKey_); memset(groupKeys_, 0, sizeof groupKeys_);
    memset(haveGroup_, 0, sizeof haveGroup_);
    memset(rxPn_, 0, sizeof rxPn_); memset(groupPn_, 0, sizeof groupPn_);
    handshake_ = wpa::Handshake{};
}

void Station::down(const char* error) {
    if (error) klog::f("wifi: %s\n", error);
    nif_.link = false;
    phase_ = IDLE; scanAt_ = -1;
    clearKeys();
    state_ = error ? error : "Не подключён";
    wifi::reportState(error ? wifi::ST_FAILED : on_ ? wifi::ST_IDLE : wifi::ST_OFF, error);
}

void Station::forget() {
    nif_.link = false;
    clearKeys();
    Guard g(lock_);
    tx_.clear(); rx_.clear();
    command_ = NONE; phase_ = IDLE; scanAt_ = -1;
    memset(requestedPmk_, 0, 32);
    state_ = "Отключён";
}

void Station::link() {
    phase_ = LINKED;
    lastRx_ = lastTx_ = nowMs();
    nif_.link = true;
    state_ = "Подключён";
    wifi::reportState(wifi::ST_CONNECTED);
}

// ---------------- Передача ----------------
void Station::header(u8* f, u16 control, const u8* receiver, const u8* third) {
    memset(f, 0, HEADER);
    put16(f, control);
    memcpy(f + 4, receiver, 6); memcpy(f + 10, nif_.mac, 6); memcpy(f + 16, third, 6);
    put16(f + 22, (u16)((sequence_++ & 0xfff) << 4));
}

void Station::sendAuth() {
    u8 f[HEADER + 6];
    header(f, 0x00b0, ap_.bssid, ap_.bssid);
    put16(f + 24, 0); put16(f + 26, 1); put16(f + 28, 0);
    radio_.transmit(f, sizeof f, false);
}

void Station::sendAssoc() {
    static constexpr u8 RATES_2G[] = { 1, 8, 0x82, 0x84, 0x8b, 0x96, 12, 18, 24, 36, 50, 4, 48, 72, 96, 108 };
    static constexpr u8 RATES_5G[] = { 1, 8, 0x8c, 18, 0x98, 36, 0xb0, 72, 96, 108 };
    u8 f[256];
    header(f, 0, ap_.bssid, ap_.bssid);
    put16(f + 24, ap_.secure ? 0x11 : 1); put16(f + 26, 3);
    int n = 28, ssid = (int)strlen(ap_.ssid);
    f[n++] = 0; f[n++] = (u8)ssid; memcpy(f + n, ap_.ssid, (usize)ssid); n += ssid;
    const bool five = ap_.channel > 14;
    const int rates = five ? (int)sizeof RATES_5G : (int)sizeof RATES_2G;
    memcpy(f + n, five ? RATES_5G : RATES_2G, (usize)rates); n += rates;
    if (ap_.secure) n += wpa::rsnIe(f + n, 4);
    radio_.transmit(f, n, false);
}

Sent Station::sendData(const u8* e, int length, bool protect) {
    if (length < 14 || length > 1518 || (protect && !keys_)) return Sent::FAILED;
    u8 f[1664];
    header(f, 0x0108, ap_.bssid, e);
    memcpy(f + HEADER, SNAP, 6);
    memcpy(f + HEADER + 6, e + 12, 2);
    memcpy(f + HEADER + LLC, e + 14, (usize)(length - 14));
    int n = length - 14 + HEADER + LLC;
    if (protect && (n = ccmp::seal(pairKey_, ++txPn_, 0, f, n, sizeof f)) < 0) return Sent::FAILED;
    Sent r = radio_.transmit(f, n, true);
    if (r == Sent::OK) lastTx_ = nowMs();
    return r;
}

// ---------------- Приём ----------------
void Station::onBeacon(const u8* f, int len, int dbm) {
    if (len < 36) return;
    wifi::Ap a;
    memcpy(a.bssid, f + 16, 6);
    a.channel = now_; a.rssi = dbm;
    a.secure = (le16(f + 34) & 0x10) != 0;
    for (int at = 36; at + 2 <= len;) {
        int id = f[at++], n = f[at++];
        if (n > len - at) return;
        if (id == 0 && n <= 32) { memcpy(a.ssid, f + at, (usize)n); a.ssid[n] = 0; }
        else if (id == 3 && n == 1) a.channel = f[at];
        else if (id == 48) a.wpa2 = goodRsn(f + at, n);
        at += n;
    }
    if (hasChannel(a.channel) && a.ssid[0]) wifi::reportAp(a);
    if (phase_ >= ASSOC && !memcmp(f + 16, ap_.bssid, 6)) lastRx_ = nowMs();
}

void Station::heard(u8* f, int len, int dbm) {
    if (len < HEADER || (f[0] & 3)) return;
    const u16 fc = le16(f);
    const int type = fc & 0xfc;
    if (type == 0x80 || type == 0x50) { onBeacon(f, len, dbm); return; }
    if (phase_ == IDLE || memcmp(f + 10, ap_.bssid, 6) || (memcmp(f + 4, nif_.mac, 6) && !(f[4] & 1))) return;
    if (type == 0xb0) {
        if (phase_ != AUTH || len < 30) return;
        if (le16(f + 24) || le16(f + 26) != 2 || le16(f + 28)) { klog::f("wifi: код отказа %d\n", le16(f + 28)); down("Отказ авторизации"); return; }
        phase_ = ASSOC; tries_ = 1;
        sendAssoc();
        deadline_ = nowMs() + ANSWER_MS;
        return;
    }
    if (type == 0x10) {
        if (phase_ != ASSOC || len < 30) return;
        if (le16(f + 26)) { klog::f("wifi: код отказа %d\n", le16(f + 26)); down("Отказ подключения"); return; }
        if (radio_.associate) radio_.associate(ap_.bssid, le16(f + 28) & 0x3fff);
        phase_ = KEYS;
        lastRx_ = nowMs();
        deadline_ = lastRx_ + KEYS_MS;
        if (!ap_.secure) link();
        return;
    }
    if (type == 0xc0 || type == 0xa0) {
        if (phase_ < ASSOC) return;
        if (len >= 26) klog::f("wifi: точка отключила нас, причина %d\n", le16(f + 24));
        down(phase_ == KEYS && handshake_.havePtk ? WRONG_PASSWORD : "Соединение прервано");
        return;
    }
    if ((fc & 0xc) == 8 && (fc & 0x300) == 0x200 && !(fc & MORE_FRAGMENTS) && !(le16(f + 22) & 15)) onData(f, len, dbm);
}

void Station::onData(u8* f, int len, int dbm) {
    const u16 fc = le16(f);
    if (fc & 0x40) return;                               // кадр без данных
    const int h = fc & QOS ? 26 : HEADER;
    if (len < h || (h == 26 && (f[24] & 0x80))) return;  // склейку A-MSDU не согласуем
    const bool encrypted = (fc & PROTECTED) != 0;
    if (encrypted) {
        if (!keys_ || len < h + 16) return;
        const int id = f[h + 3] >> 6, tid = h == 26 ? f[24] & 15 : 16;
        const bool group = (f[4] & 1) != 0;
        if (group && !haveGroup_[id]) return;
        u64 pn = 0;
        len = ccmp::open(group ? groupKeys_[id] : pairKey_, f, len, pn);
        if (len < 0) return;
        u64& previous = group ? groupPn_[id][tid] : rxPn_[tid];
        if (pn <= previous) return;
        previous = pn;
    }
    if (len < h + LLC || memcmp(f + h, SNAP, 6)) return;
    const u8* payload = f + h + LLC;
    const int size = len - h - LLC;
    const u16 protocol = rd16(f + h + 6);
    if (protocol == EAPOL && ap_.secure && phase_ >= KEYS) { onEapol(payload, size, encrypted); return; }
    if (phase_ != LINKED || (ap_.secure && !encrypted) || size > 1500) return;
    u8 e[FRAME];
    memcpy(e, f + 4, 6); memcpy(e + 6, f + 16, 6);
    wr16(e + 12, protocol);
    memcpy(e + 14, payload, (usize)size);
    { Guard g(lock_); if (!rx_.put(e, size + 14)) ++nif_.rxDrops; }
    lastRx_ = nowMs();
    wifi::reportSignal(dbm);
}

void Station::onEapol(const u8* payload, int size, bool encrypted) {
    if (keys_ && !encrypted) return;    // ключи уже есть: открытый кадр мог прислать кто угодно рядом
    const bool hadKeys = keys_;
    u8 answer[512], e[540];
    int n = wpa::onEapol(handshake_, payload, size, answer, sizeof answer);
    if (n < 0) { klog::f("wifi: %s\n", handshake_.err); down("Ошибка WPA2"); return; }
    if (!n) return;
    memcpy(e, ap_.bssid, 6); memcpy(e + 6, nif_.mac, 6);
    wr16(e + 12, EAPOL);
    memcpy(e + 14, answer, (usize)n);
    // Четвёртое сообщение уходит до смены парного ключа, ответы на смену группового уже шифруются.
    if (sendData(e, n + 14, hadKeys && encrypted) != Sent::OK) { down("Ошибка передачи WPA2"); return; }
    if (handshake_.state != wpa::S_DONE) return;
    if (!keys_ || memcmp(pairKey_, handshake_.ptk + 32, 16)) {
        memcpy(pairKey_, handshake_.ptk + 32, 16);
        txPn_ = 0;
        memset(rxPn_, 0, sizeof rxPn_);
    }
    if (handshake_.installGtk && handshake_.gtkLen == 16) {
        const int id = handshake_.gtkIdx & 3;
        if (!haveGroup_[id] || memcmp(groupKeys_[id], handshake_.gtk, 16)) {
            memcpy(groupKeys_[id], handshake_.gtk, 16);
            memset(groupPn_[id], 0, sizeof groupPn_[id]);
        }
        haveGroup_[id] = true;
    }
    keys_ = true;
    if (phase_ != LINKED) link();
}

// ---------------- Ход работы ----------------
void Station::startConnect() {
    u8 pmk[32], nonce[32];
    { Guard g(lock_); ap_ = requested_; memcpy(pmk, requestedPmk_, 32); memset(requestedPmk_, 0, 32); }
    if (ap_.secure) {
        tls::randomBytes(nonce, 32);
        wpa::start(handshake_, pmk, ap_.bssid, nif_.mac, nonce, 4);
    }
    memset(pmk, 0, 32); memset(nonce, 0, 32);
    now_ = ap_.channel;
    if (!radio_.tune(now_, false)) { down("Радио не перешло на канал сети"); return; }
    if (radio_.associate) radio_.associate(ap_.bssid, 0);
    state_ = "Подключение";
    phase_ = AUTH; tries_ = 1;
    sendAuth();
    deadline_ = nowMs() + ANSWER_MS;
}

void Station::run(Command command) {
    if (command == CONNECT) { nif_.link = false; phase_ = IDLE; scanAt_ = -1; clearKeys(); } else down();
    { Guard g(lock_); tx_.clear(); rx_.clear(); }
    if (radio_.power) radio_.power(on_ && command != DISCONNECT);
    if (!on_) return;
    if (command == SCAN) {
        scanAt_ = 0; now_ = channel();
        wifi::reportScanStart();
        radio_.tune(now_, true);
        deadline_ = nowMs() + (u64)radio_.dwellMs;
        state_ = "Поиск сетей";
    } else if (command == CONNECT) startConnect();
}

void Station::service() {
    Command command;
    { Guard g(lock_); command = command_; command_ = NONE; }
    if (command != NONE) run(command);
    const u64 now = nowMs();
    if (scanning() && now >= deadline_) {
        if (++scanAt_ >= radio_.channelCount) { scanAt_ = -1; state_ = "Не подключён"; wifi::reportScanDone(); }
        else { now_ = channel(); radio_.tune(now_, true); deadline_ = nowMs() + (u64)radio_.dwellMs; }
    }
    if (phase_ > IDLE && phase_ < LINKED && now > deadline_) {
        // Первый кадр легко теряется, поэтому вход повторяем.
        if (phase_ == KEYS) down(handshake_.havePtk ? WRONG_PASSWORD : "Точка не начала обмен ключами");
        else if (++tries_ > ANSWER_TRIES) down("Нет ответа от сети");
        else { if (phase_ == AUTH) sendAuth(); else sendAssoc(); deadline_ = now + ANSWER_MS; }
    }
    if (phase_ != LINKED) return;
    if (now - lastRx_ > LOST_MS) { down("Сеть недоступна"); return; }
    for (int i = 0; i < 8; ++i) {
        Packet p;
        { Guard g(lock_); if (!tx_.count) break; const Packet& q = tx_.p[tx_.head]; p.length = q.length; memcpy(p.data, q.data, (usize)q.length); }
        Sent r = sendData(p.data, p.length, ap_.secure);
        if (r == Sent::BUSY) break;
        if (r == Sent::FAILED) ++nif_.txErrors;
        Guard g(lock_);
        if (tx_.count) { tx_.head = (tx_.head + 1) % QUEUE; --tx_.count; }
    }
    // Молчащих клиентов точки отключают: напоминаем о себе пустым кадром.
    if (now - lastTx_ > ALIVE_MS) {
        u8 f[HEADER];
        header(f, 0x0148, ap_.bssid, ap_.bssid);
        radio_.transmit(f, sizeof f, false);
        lastTx_ = now;
    }
}
}
