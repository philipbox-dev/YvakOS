// ЫвакОС - SSH: вход (RFC 4252) и один канал (RFC 4254), стороны клиента и сервера.
// Перенаправления портов, агент и X11 не поддержаны нарочно: через нас в чужую сеть не ходят.
#pragma once
#include "transport.hpp"

namespace yvak::net::ssh {
constexpr u32 WINDOW = 2 * 1024 * 1024, CHUNK = 32 * 1024;

class Connection : public Transport {
public:
    // Сколько байт сейчас возьмёт канал. Больше не примет: окно другой стороны или своя очередь.
    u64  writable() const;
    u64  write(const void* d, u64 n, bool err = false);     // сколько взял
    void sendEof();
    void closeChannel();
    bool channelOpen() const { return open_ && !closeSent_; }
    bool channelDone() const { return closeGot_ && closeSent_; }
    // Дать другой стороне прислать ещё, если её данные разобрали. Звать, когда held() уменьшился.
    void topUp();
    void keepAlive();                             // пустой запрос, чтобы заметить обрыв

protected:
    explicit Connection(bool server) : Transport(server) {}
    virtual void onData(const u8* d, u64 n, bool err) = 0;
    virtual u64  held() const { return 0; }       // сколько принятого ещё не разобрано: придержит отправителя
    virtual void onEof() {}
    virtual void onOpen() {}
    virtual void onClosed() {}
    virtual void onRequest(Span name, bool reply, Reader r) = 0;
    virtual void onReply(bool ok) { (void)ok; }

    bool channelPacket(u8 type, Reader& r);       // false - не про канал
    void openWith(u32 remote, u32 window, u32 maxPacket);
    void answer(bool ok);
    void beginRequest(Buf& b, const char* name, bool reply);

    u32  remote_ = 0;
private:
    bool open_ = false, eofSent_ = false, closeSent_ = false, closeGot_ = false;
    u64  sendWin_ = 0;
    u32  maxPacket_ = 0, recvWin_ = 0;
};

// ---- клиент ----
struct Key { u8 pub[32]; u8 secret[64]; char note[80]; };

class Client : public Connection {
public:
    enum Goal { SHELL, EXEC, SFTP };
    struct Setup {
        char user[64] = {}, term[32] = "xterm-256color";
        char command[1024] = {};
        Goal goal = SHELL;
        bool pty = true;
        int  cols = 80, rows = 24;
        const Key* keys = nullptr;
        int  nkeys = 0;
    } setup;
    int  exitCode = -1;                           // -1 - сервер не сказал
    char exitSignal[32] = {};
    bool authed() const { return authed_; }
    bool started() const { return started_; }     // оболочка или команда запущена
    void resize(int cols, int rows);

    Client() : Connection(false) {}
protected:
    // Вопрос человеку. false - отказался или спросить некого.
    virtual bool ask(const char* question, bool echo, char* out, int cap) = 0;
    virtual void notice(const char* text) { (void)text; }
    void onReady() override;
    void onPacket(u8 type, Reader r, Span whole) override;
    void onOpen() override;
    void onReply(bool ok) override;
    void onRequest(Span name, bool reply, Reader r) override;
private:
    enum Method { NONE, PUBKEY, KEYBOARD, PASSWORD };
    Method method_ = NONE;
    int  nextKey_ = 0, tries_ = 0, kbd_ = 0;
    bool authed_ = false, started_ = false, asked_ = false;
    void nextAuth(Span methods, bool partial);
    void beginAuth(Buf& b, const char* method);
    void tryKey(const Key& k);
    void infoRequest(Reader r);
    void askStart();
};

// ---- сервер ----
class Server : public Connection {
public:
    struct Setup {
        const u8* hostSecret = nullptr;
        bool passwords = false;
        char banner[200] = {};
    } setup;
    bool authed() const { return authed_; }
    const char* user() const { return user_; }
    int  cols = 80, rows = 24;
    bool pty = false;
    void exit(int code);                          // программа кончилась: код, конец, закрыть

    Server() : Connection(true) {}
protected:
    virtual bool allowKey(const char* user, Span key) = 0;
    virtual bool allowPassword(const char* user, const char* pass) = 0;
    virtual void onLogin(const char* how) { (void)how; }
    virtual bool onShell() = 0;
    virtual bool onExec(const char* command) = 0;
    virtual bool onSftp() = 0;
    virtual void onResize() {}
    virtual void onSignal(Span name) { (void)name; }

    const u8* hostSecret() override { return setup.hostSecret; }
    void onReady() override {}
    void onPacket(u8 type, Reader r, Span whole) override;
    void onRequest(Span name, bool reply, Reader r) override;
private:
    static constexpr int MAX_PASSWORDS = 3, MAX_TRIES = 20;
    char user_[64] = {};
    bool authed_ = false, service_ = false, running_ = false;
    int  passTries_ = 0, tries_ = 0;
    void auth(Reader r, Span whole);
    void refuse(bool password);
    void accept(const char* how);
};
}
