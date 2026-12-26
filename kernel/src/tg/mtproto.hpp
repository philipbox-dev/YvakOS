// ЫвакОС - MTProto 2.0: транспорт, выработка ключа и зашифрованная сессия.
#pragma once
#include "crypto.hpp"
#include "tl.hpp"
#include "netlog.hpp"

namespace yvak::tg {
constexpr int ERR_LEN = 96;
constexpr int MAX_PENDING = 64;

// Обфусцированный intermediate. Первые 64 байта выглядят случайными, дальше
// поток AES-CTR, и на проводе нет ни одного признака Telegram. Простой транспорт
// провайдеры режут.
class Conn {
public:
    ~Conn() { close(); }
    bool open(u32 ip, u16 port, int dc, int timeoutMs = 10000);
    // Сокет уже соединён. started - журнал попытки, начатой до соединения.
    bool adopt(int sock, int dc, int timeoutMs = 8000, const netlog::Trace* started = nullptr);
    // why попадает в журнал соединений.
    void close(const char* why = "закрыто клиентом");
    void note(const char* what);
    bool isOpen() const { return s_ >= 0; }
    bool send(const u8* d, u32 n);
    // Один пакет целиком в *out (живёт до следующего вызова). 1 - есть, 0 - таймаут,
    // -1 - соединение умерло.
    int  recv(const u8** out, u32* n, int timeoutMs);
private:
    bool pull(int timeoutMs, int* got);
    netlog::Trace trace_;
    char why_[48] = {};
    int s_ = -1;
    AesCtr enc_, dec_;
    u8* rx_ = nullptr;
    u32 rxLen_ = 0, rxCap_ = 0, skip_ = 0;
};

struct AuthKey {
    u8  key[256];
    u64 id;
    i64 salt;
};

bool createAuthKey(Conn& c, int dc, AuthKey& out, int& timeDelta, char* err);

class Handler {
public:
    virtual ~Handler() = default;
    // o == nullptr: запрос пропал или ответ не разобрался.
    virtual void onResult(u64 req, const Obj* o) = 0;
    virtual void onUpdate(const Obj* o) = 0;
};

class Session {
public:
    ~Session();
    void bind(Conn* c, const AuthKey& k, int timeDelta);
    // Запрос копируется и живёт, пока не придёт ответ: при смене соли или обрыве
    // его надо отправить ещё раз.
    u64  call(const Out& q);
    bool poll(int timeoutMs, Handler& h);
    bool resendAll();
    void failAll(Handler& h);
    i64  salt() const { return k_.salt; }
    // Сколько от сервера ничего не приходило. Пинг уходит раз в 30 с, ответ на него
    // приходит сразу: долгая тишина значит, что соединение умерло без RST.
    u64  quietMs() const;
    const AuthKey& key() const { return k_; }
private:
    struct Pending { u64 req, msgId; u8* body; u32 n; };
    u64  nextId();
    bool sendMsg(const u8* body, u32 n, bool content, u64* idOut);
    void dispatch(u64 msgId, const u8* body, u32 n, Handler& h, int depth);
    void flushAcks();
    void forget(int i);
    Pending* findPending(u64 msgId);
    void resend(u64 msgId);
    void rpcResult(const u8* body, u32 n, Handler& h);
    Conn* c_ = nullptr;
    AuthKey k_{};
    u64 session_ = 0, last_ = 0, nextReq_ = 1;
    int delta_ = 0, seq_ = 0;
    Pending pend_[MAX_PENDING]{};
    int npend_ = 0;
    u64 acks_[32];
    int nacks_ = 0;
    u64 lastPing_ = 0;
    u64 lastRx_ = 0;
};
}
