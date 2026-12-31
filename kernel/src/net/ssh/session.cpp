// ЫвакОС - SSH: канал, общий для клиента и сервера (см. session.hpp).
#include "session.hpp"

namespace yvak::net::ssh {
namespace {
constexpr u64 OUT_MAX = 512 * 1024;               // больше не копим: пусть сеть заберёт
}

u64 Connection::writable() const {
    if (!open_ || eofSent_ || closeSent_ || dead() || out.size() >= OUT_MAX) return 0;
    u64 room = OUT_MAX - out.size();
    return sendWin_ < room ? sendWin_ : room;
}
u64 Connection::write(const void* d, u64 n, bool err) {
    const u8* p = static_cast<const u8*>(d);
    u64 done = 0;
    while (done < n) {
        u64 k = writable();
        if (!k) break;
        if (k > n - done) k = n - done;
        if (k > maxPacket_) k = maxPacket_;
        if (k > CHUNK) k = CHUNK;
        Buf b;
        b.byte(err ? M_CH_EXT : M_CH_DATA);
        b.num(remote_);
        if (err) b.num(1);
        b.str(p + done, k);
        send(b);
        sendWin_ -= k;
        done += k;
    }
    return done;
}
void Connection::sendEof() {
    if (!open_ || eofSent_ || closeSent_) return;
    eofSent_ = true;
    Buf b;
    b.byte(M_CH_EOF); b.num(remote_);
    send(b);
}
void Connection::closeChannel() {
    if (!open_ || closeSent_) return;
    closeSent_ = true;
    Buf b;
    b.byte(M_CH_CLOSE); b.num(remote_);
    send(b);
}
void Connection::topUp() {
    if (!open_ || closeSent_ || closeGot_ || dead()) return;
    u64 h = held(), room = h < WINDOW ? WINDOW - h : 0;
    if (room < recvWin_ + WINDOW / 2) return;
    Buf b;
    b.byte(M_CH_WINDOW); b.num(remote_); b.num((u32)room - recvWin_);
    recvWin_ = (u32)room;
    send(b);
}
void Connection::keepAlive() {
    Buf b;
    b.byte(M_GLOBAL_REQUEST); b.str("keepalive@openssh.com"); b.flag(true);
    send(b);
}
void Connection::openWith(u32 remote, u32 window, u32 maxPacket) {
    remote_ = remote;
    sendWin_ = window;
    maxPacket_ = maxPacket < 64 ? 64 : maxPacket;
    recvWin_ = WINDOW;
    open_ = true;
    eofSent_ = closeSent_ = closeGot_ = false;
}
void Connection::answer(bool ok) {
    Buf b;
    b.byte(ok ? M_CH_SUCCESS : M_CH_FAILURE); b.num(remote_);
    send(b);
}
void Connection::beginRequest(Buf& b, const char* name, bool reply) {
    b.byte(M_CH_REQUEST); b.num(remote_); b.str(name); b.flag(reply);
}

bool Connection::channelPacket(u8 type, Reader& r) {
    if (type == M_GLOBAL_REQUEST) {
        r.str();
        if (r.flag()) { Buf b; b.byte(M_REQUEST_FAILURE); send(b); }
        return true;
    }
    if (type == M_REQUEST_SUCCESS || type == M_REQUEST_FAILURE) return true;
    if (type < M_CH_WINDOW || type > M_CH_FAILURE) return false;
    u32 id = r.num();
    if (!r.ok || id != 0 || !open_ || closeGot_) { disconnect(2, "пакет для чужого канала"); return true; }
    switch (type) {
        case M_CH_WINDOW: {
            sendWin_ += r.num();
            if (sendWin_ > 0xFFFFFFFFull) sendWin_ = 0xFFFFFFFFull;
            break;
        }
        case M_CH_DATA: case M_CH_EXT: {
            bool err = type == M_CH_EXT;
            if (err) r.num();
            Span s = r.str();
            if (!r.ok || s.n > recvWin_) { disconnect(2, "данных больше, чем разрешено"); break; }
            recvWin_ -= (u32)s.n;
            if (!closeSent_) onData(s.p, s.n, err);
            topUp();
            break;
        }
        case M_CH_EOF: onEof(); break;
        case M_CH_CLOSE:
            closeGot_ = true;
            closeChannel();
            open_ = false;
            onClosed();
            break;
        case M_CH_REQUEST: {
            Span name = r.str();
            bool reply = r.flag();
            if (!r.ok) { disconnect(2, "испорченный пакет"); break; }
            onRequest(name, reply, r);
            break;
        }
        case M_CH_SUCCESS: case M_CH_FAILURE: onReply(type == M_CH_SUCCESS); break;
        default: break;
    }
    return true;
}
}
