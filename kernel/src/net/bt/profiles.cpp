// ЫвакОС - Bluetooth: раздача каналов (см. profiles.hpp).
#include "profiles.hpp"
#include "wire.hpp"

namespace yvak::net::bt {
namespace { constexpr u16 PSM_SDP = 0x01, PSM_RFCOMM = 0x03, PSM_NET = 0x0F, PSM_AVCTP = 0x17, PSM_AVDTP = 0x19; }

void Profiles::begin(Host* h, ProfileEvents* e) {
    host_ = h; ev_ = e;
    for (int i = 0; i < MAX_LINKS; ++i) { if (side_[i].on) down(i); side_[i].host = h; side_[i].link = i; }
}
void Profiles::tick(u64 now) { now_ = now; for (Side& s : side_) if (s.on) { s.music.tick(now); s.net.tick(now); s.sms.tick(now); } }

bool Profiles::accepts(int, u16 psm) { return psm == PSM_SDP || psm == PSM_AVCTP || psm == PSM_AVDTP; }

void Profiles::wake(int link) {
    Side& s = side_[link];
    if (s.on) return;
    s.on = true; s.asked = false; s.book = 0;
    s.music.start(&s, ev_, link); s.net.reset(); s.sms.reset();
}
void Profiles::up(int link) {
    wake(link);
    Side& s = side_[link];
    if (!s.book && !s.asked) s.book = s.open(PSM_SDP);
}
void Profiles::down(int link) {
    Side& s = side_[link];
    if (s.on) { s.on = false; s.music.stop(); s.net.reset(); s.sms.reset(); }
    s.asked = false; s.book = 0;
    for (auto& a : s.asker) a = {};
}
void Profiles::learned(Side& s) {
    s.asked = true;
    s.music.known(s.query.services(), now_);
    if (ev_) ev_->servicesKnown(s.link, s.query.services());
}
bool Profiles::startNet(int i) { Side& s = side_[i]; if (!s.on || !s.asked || !s.query.services().net) return false; s.net.start(&s, now_); return true; }
bool Profiles::startSms(int i) { Side& s = side_[i]; if (!s.on || !s.asked || !s.query.services().boxes) return false; s.sms.start(&s, s.query.services(), now_); return true; }

void Profiles::opened(int link, u16 cid, u16 psm, bool ours, u16 mtu) {
    Side& s = side_[link];
    if (psm == PSM_SDP) {
        if (ours) { u8 q[sdp::MAX_REQUEST]; const int n = s.query.start(q); s.send(cid, q, n); return; }
        for (auto& a : s.asker) if (!a.cid) { a.cid = cid; a.mtu = mtu; return; }
        s.close(cid);
        return;
    }
    if (psm == PSM_NET) { if (s.net.owns(cid)) s.net.opened(now_); else s.close(cid); return; }
    if (psm == PSM_RFCOMM) { if (s.sms.owns(cid)) s.sms.opened(cid, ours, mtu, now_); else s.close(cid); return; }
    wake(link);
    s.music.opened(cid, psm, ours, mtu, now_);
}
void Profiles::data(int link, u16 cid, const u8* p, int n) {
    Side& s = side_[link];
    if (cid == s.book) {
        u8 q[sdp::MAX_REQUEST];
        const int k = s.query.feed(p, n, q);
        if (k) { s.send(cid, q, k); return; }
        s.book = 0; s.close(cid);
        learned(s);
        return;
    }
    for (auto& a : s.asker) if (a.cid == cid) {
        u8 r[sdp::MAX_ANSWER];
        const int k = sdp::answer(p, n, r, a.mtu < (int)sizeof(r) ? a.mtu : (int)sizeof(r));
        if (k) s.send(cid, r, k);
        return;
    }
    if (!s.on) return;
    if (s.net.owns(cid)) {
        static u8 f[1600];
        u8 me[6], he[6];
        for (int i = 0; i < 6; ++i) { me[i] = host_->address()[5 - i]; he[i] = host_->link(link).a.b[5 - i]; }
        const int k = s.net.data(p, n, me, he, f, (int)sizeof(f));
        if (k && ev_) ev_->frame(link, f, k);
    } else if (s.sms.owns(cid)) s.sms.data(p, n, now_);
    else s.music.data(cid, p, n, now_);
}
void Profiles::closed(int link, u16 cid, u16) {
    Side& s = side_[link];
    if (cid == s.book) { s.book = 0; if (!s.asked && s.on) learned(s); return; }
    for (auto& a : s.asker) if (a.cid == cid) { a = {}; return; }
    if (!s.on) return;
    if (s.net.owns(cid)) s.net.closed(); else if (s.sms.owns(cid)) s.sms.closed(); else s.music.closed(cid);
}
}
