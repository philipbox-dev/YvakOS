// ЫвакОС - Bluetooth: интернет телефона (см. bnep.hpp).
#include "bnep.hpp"
#include "music.hpp"
#include "wire.hpp"

namespace yvak::net::bt {
namespace {
constexpr u16 PSM = 0x0F;
constexpr u8 GENERAL = 0, CONTROL = 1, SHORT = 2, SRC_ONLY = 3, DST_ONLY = 4, MORE = 0x80;
constexpr u64 WAIT_MS = 5000;
constexpr int HEAD = 14, MAX_FRAME = 1514;
}

void Bnep::start(Port* p, u64 now) {
    if (st_ == State::OPENING || st_ == State::ASKING || st_ == State::UP) return;
    port_ = p; at_ = now; tries_ = 0;
    cid_ = p->open(PSM);
    st_ = cid_ ? State::OPENING : State::REFUSED;
}
void Bnep::stop() { const u16 c = cid_; cid_ = 0; st_ = State::OFF; if (c && port_) port_->close(c); }
void Bnep::closed() { cid_ = 0; st_ = st_ == State::UP ? State::OFF : State::REFUSED; }
void Bnep::ask(u64 now) {
    const u8 q[7] = { CONTROL, 1, 2, 0x11, 0x16, 0x11, 0x15 };       // к раздающему от пользователя
    at_ = now; ++tries_;
    port_->send(cid_, q, 7);
}
void Bnep::opened(u64 now) { st_ = State::ASKING; ask(now); }
void Bnep::tick(u64 now) {
    if (st_ != State::OPENING && st_ != State::ASKING) return;
    if (now - at_ < WAIT_MS) return;
    if (st_ == State::ASKING && tries_ < 3) { ask(now); return; }
    stop(); st_ = State::REFUSED;
}

int Bnep::data(const u8* p, int n, const u8* me, const u8* he, u8* f, int cap) {
    if (n < 1) return 0;
    const u8 type = p[0] & 0x7F; const bool more = p[0] & MORE;
    int at = 1;
    if (type == CONTROL) {
        if (n < 2) return 0;
        if (p[1] == 2 && n >= 4) {
            if (st_ != State::ASKING) return 0;
            if (be16(p + 2)) { stop(); st_ = State::REFUSED; } else st_ = State::UP;
        } else if (p[1] == 3 || p[1] == 5) { const u8 r[4] = { CONTROL, (u8)(p[1] + 1), 0, 0 }; port_->send(cid_, r, 4); }   // фильтры не держим, но соглашаемся
        else if (p[1] == 1) { const u8 r[4] = { CONTROL, 2, 0, 3 }; port_->send(cid_, r, 4); }                              // к себе не пускаем
        else if (p[1] > 6) { const u8 r[3] = { CONTROL, 0, p[1] }; port_->send(cid_, r, 3); }
        return 0;
    }
    if (st_ != State::UP || type > DST_ONLY || cap < HEAD) return 0;
    const u8 *dst = me, *src = he;
    if (type == GENERAL || type == DST_ONLY) { dst = p + at; at += 6; }
    if (type == GENERAL || type == SRC_ONLY) { src = p + at; at += 6; }
    if (at + 2 > n) return 0;
    const u8* proto = p + at; at += 2;
    for (bool ext = more; ext;) {
        if (at + 2 > n) return 0;
        ext = p[at] & MORE;
        at += 2 + p[at + 1];
    }
    if (at > n || n - at + HEAD > cap) return 0;
    memcpy(f, dst, 6); memcpy(f + 6, src, 6); memcpy(f + 12, proto, 2);
    memcpy(f + HEAD, p + at, (usize)(n - at));
    return n - at + HEAD;
}
bool Bnep::send(const u8* f, int n) {
    u8 b[1 + MAX_FRAME];
    if (st_ != State::UP || n < HEAD || n > MAX_FRAME) return false;
    b[0] = GENERAL;
    memcpy(b + 1, f, (usize)n);
    return port_->send(cid_, b, n + 1);
}
}
