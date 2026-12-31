// ЫвакОС - SSH: транспорт (RFC 4253). Без сети: байты с провода подают в feed, что отправить,
// лежит в out. Обмен ключами: X25519, по возможности вместе с ML-KEM, в том
// числе повторный. Строгий порядок пакетов (kex-strict, защита от Terrapin). Наследники получают готовые пакеты в onPacket.
#pragma once
#include "crypt.hpp"
#include "mlkem.hpp"

namespace yvak::net::ssh {
enum Msg : u8 {
    M_DISCONNECT = 1, M_IGNORE, M_UNIMPLEMENTED, M_DEBUG, M_SERVICE_REQUEST, M_SERVICE_ACCEPT, M_EXT_INFO,
    M_KEXINIT = 20, M_NEWKEYS, M_KEX_INIT = 30, M_KEX_REPLY,
    M_AUTH_REQUEST = 50, M_AUTH_FAILURE, M_AUTH_SUCCESS, M_AUTH_BANNER, M_AUTH_60 = 60, M_AUTH_61,
    M_GLOBAL_REQUEST = 80, M_REQUEST_SUCCESS, M_REQUEST_FAILURE,
    M_CH_OPEN = 90, M_CH_OPEN_OK, M_CH_OPEN_FAIL, M_CH_WINDOW, M_CH_DATA, M_CH_EXT, M_CH_EOF, M_CH_CLOSE,
    M_CH_REQUEST, M_CH_SUCCESS, M_CH_FAILURE,
};
constexpr u32 PACKET_MAX = 256 * 1024;
constexpr u64 REKEY_BYTES = 1ull << 30, REKEY_PACKETS = 1ull << 30;

class Transport {
public:
    Buf out;                                      // забрать и отправить
    virtual ~Transport();

    bool feed(const void* d, u64 n);              // false - разговор окончен, причина в error()
    void start();                                 // послать свою строку версии
    void disconnect(u32 code, const char* why);
    bool dead() const { return dead_; }
    const char* error() const { return error_; }
    const char* peerVersion() const { return reinterpret_cast<const char*>(peerVer_); }
    const char* cipherName() const { return recv_.cipher == Cipher::CHACHA ? "chacha20-poly1305" : recv_.cipher == Cipher::AES256 ? "aes256-ctr" : "aes128-ctr"; }
    void rekey();                                 // сменить ключи сейчас
    u64  rekeyAfter = REKEY_BYTES;                // меньше только в проверках
    int  rekeys = 0;

protected:
    explicit Transport(bool server) : server_(server) {}
    void send(const Buf& payload);
    void fail(const char* why);

    virtual void onReady() = 0;                   // шифр включён, первый раз
    virtual void onPacket(u8 type, Reader r, Span whole) = 0;
    // Клиент: верить ли ключу сервера. Может долго ждать ответа человека.
    virtual bool trustHost(Span key) { (void)key; return false; }
    // Клиент: алгоритм ключа, который уже знаем, чтобы сервер показал именно его.
    virtual const char* hostAlgs() { return SIG_ALGS; }
    // Сервер: свой ключ Ed25519 (64 байта).
    virtual const u8* hostSecret() { return nullptr; }

    u8 session_[HASH] = {};
    bool peerExt_ = false;                        // клиент понимает server-sig-algs

private:
    bool server_, dead_ = false, ready_ = false, strict_ = false;
    bool sentInit_ = false, gotInit_ = false, skipNext_ = false, sentKeys_ = false, first_ = true;
    char error_[200] = {};
    Buf in_, queue_, myInit_, peerInit_, hostKey_;
    u8 peerVer_[256] = {};
    int preamble_ = 0;
    bool gotVer_ = false, headDone_ = false;
    u32 plen_ = 0;
    u8 dh_[32] = {}, dhPub_[32] = {};
    bool hybrid_ = false;
    Buf mine_, kem_;                              // что послали в обмене; секрет ML-KEM
    Direction send_, recv_, nextSend_, nextRecv_;
    Span hostAlg_{};                              // указывает в peerInit_ или myInit_

    void emit(const u8* p, u64 n);
    void sendInit();
    bool version();
    bool packet();
    void handle(u8 type, Reader r, Span whole);
    void gotInit(Reader r, Span whole);
    void gotDhInit(Reader r);
    void gotDhReply(Reader r);
    void finish(Span hostKey, Span qc, Span qs, const u8* shared, u8 h[HASH]);
    void derive(Direction& d, char base, const u8* shared, const u8* h);
    void newKeys();
    void flushQueue();
};
}
