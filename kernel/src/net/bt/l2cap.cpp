// ЫвакОС - Bluetooth: L2CAP, сборка пакетов и каналы.
#include "host.hpp"
#include "wire.hpp"

namespace yvak::net::bt {
namespace {
constexpr u16 CID_SIGNAL = 1, CID_ATT = 4, CID_LE_SIGNAL = 5, CID_SMP = 6;
constexpr u16 PSM_SDP = 0x01, PSM_HID_CTL = 0x11, PSM_HID_INT = 0x13, PSM_NET = 0x0F;
constexpr u8 REJECT = 1, CONNECT = 2, CONNECTED = 3, CONFIG = 4, CONFIGURED = 5, CLOSE = 6, CLOSED = 7, ECHO = 8, INFO = 0x0A,
    LE_PARAMS = 0x12;
u8 nextId(u8& s) { if (!++s) s = 1; return s; }
}

bool Host::send(Link& l, u16 cid, const u8* p, int n) {
    if (oCount_ >= OUTS || n < 0 || n + 4 > MAX_PDU) { say("пакет не поместился в очередь"); return false; }
    Out& o = outs_[(oHead_ + oCount_++) % OUTS];
    o.handle = l.handle; o.sent = 0; o.len = (u16)(n + 4);
    wr16(o.d, (u32)n); wr16(o.d + 2, cid);
    if (n) memcpy(o.d + 4, p, (usize)n);
    pump();
    return true;
}

void Host::acl(const u8* p, int n, u64 now) {
    now_ = now;
    if (!on_ || n < 4) return;
    const u16 h = rd16(p);
    const int len = rd16(p + 2);
    Link* l = linkBy((u16)(h & 0xFFF));
    if (!l || len > n - 4) return;
    p += 4;
    if (((h >> 12) & 3) == 1) {
        if (!l->need || l->have + len > l->need) { l->need = l->have = 0; return; }
    } else {
        l->have = 0;
        l->need = len >= 4 ? rd16(p) + 4 : 0;
        if (l->need > MAX_PDU || len > l->need) l->need = 0;
        if (!l->need) return;
    }
    memcpy(l->rx + l->have, p, (usize)len);
    l->have += len;
    if (l->have < l->need) return;
    const int total = l->need;
    l->need = l->have = 0;
    onPdu(*l, rd16(l->rx + 2), l->rx + 4, total - 4);
    pump();
}

void Host::onPdu(Link& l, u16 cid, const u8* p, int n) {
    if (l.a.le()) {
        if (cid == CID_ATT) onAtt(l, p, n);
        else if (cid == CID_SMP) onSmp(l, p, n);
        else if (cid == CID_LE_SIGNAL) onLeSignal(l, p, n);
        return;
    }
    if (cid == CID_SIGNAL) {
        // В одном пакете может ехать несколько команд.
        while (n >= 4 && l.used) {
            const int len = rd16(p + 2);
            if (len > n - 4) return;
            onSignal(l, p, len + 4);
            p += len + 4; n -= len + 4;
        }
        return;
    }
    if (Channel* c = channel(l, cid); c && c->open()) channelData(l, *c, p, n);
}

void Host::signal(Link& l, u8 code, u8 id, const u8* p, int n) {
    u8 b[64];
    if (n > (int)sizeof(b) - 4) return;
    b[0] = code; b[1] = id; wr16(b + 2, (u32)n);
    if (n) memcpy(b + 4, p, (usize)n);
    send(l, l.a.le() ? CID_LE_SIGNAL : CID_SIGNAL, b, n + 4);
}

Channel* Host::channel(Link& l, u16 local) { for (Channel& c : l.ch) if (c.used && c.local == local) return &c; return nullptr; }
Channel* Host::byPsm(Link& l, u16 psm, bool ours) { for (Channel& c : l.ch) if (c.used && c.psm == psm && (!ours || c.ours)) return &c; return nullptr; }

Channel* Host::open(Link& l, u16 psm) {
    for (Channel& c : l.ch) if (!c.used) {
        c = Channel();
        c.used = c.ours = true; c.psm = psm; c.local = l.nextCid++;
        u8 d[4]; wr16(d, psm); wr16(d + 2, c.local);
        c.id = nextId(l.sig);
        signal(l, CONNECT, c.id, d, 4);
        return &c;
    }
    return nullptr;
}

u16 Host::openChannel(int link, u16 psm) {
    Link& l = links_[link];
    if (!l.used || (!l.encrypted && psm != PSM_SDP)) return 0;
    Channel* c = open(l, psm);
    if (!c) return 0;
    c->upper = true;
    return c->local;
}
bool Host::sendTo(int link, u16 cid, const u8* p, int n) {
    Channel* c = channel(links_[link], cid);
    return links_[link].used && c && c->open() && n <= c->mtu && send(links_[link], c->remote, p, n);
}
void Host::closeChannel(int link, u16 cid) {
    Link& l = links_[link];
    Channel* c = channel(l, cid);
    if (!l.used || !c) return;
    if (c->remote) { u8 r[4]; wr16(r, c->remote); wr16(r + 2, c->local); signal(l, CLOSE, nextId(l.sig), r, 4); }
    gone(l, *c);
}
// Канала больше нет, кто бы его ни закрыл.
void Host::gone(Link& l, Channel& c) {
    const Channel was = c;
    c = Channel();
    if (was.upper && up_) up_->closed(index(l), was.local, was.psm);
}

void Host::configure(Link& l, Channel& c) {
    u8 d[8]; wr16(d, c.remote); wr16(d + 2, 0); d[4] = 1; d[5] = 2; wr16(d + 6, c.psm == PSM_NET ? NET_MTU : OUR_MTU);
    signal(l, CONFIG, nextId(l.sig), d, 8);
}

void Host::accept(Link& l, Channel& c) {
    c.held = false;
    u8 d[8]; wr16(d, c.local); wr16(d + 2, c.remote); wr16(d + 4, 0); wr16(d + 6, 0);
    signal(l, CONNECTED, c.id, d, 8);
    configure(l, c);
}
void Host::releaseHeld(Link& l) { for (Channel& c : l.ch) if (c.used && c.held) accept(l, c); }

void Host::onSignal(Link& l, const u8* p, int n) {
    const u8 code = p[0], id = p[1];
    const u8* d = p + 4;
    n -= 4;
    switch (code) {
        case CONNECT: {
            if (n < 4) return;
            const u16 psm = rd16(d), scid = rd16(d + 2);
            u8 r[8] = {}; wr16(r + 2, scid);
            const bool hid = psm == PSM_HID_CTL || psm == PSM_HID_INT;
            const bool upper = !hid && up_ && (l.bond >= 0 || psm == PSM_SDP) && up_->accepts(index(l), psm);
            Channel* c = nullptr;
            // Ввод принимаем только от знакомых и только по шифрованной связи.
            if (psm == PSM_SDP || upper || (hid && l.bond >= 0 && !byPsm(l, psm, false))) for (Channel& x : l.ch) if (!x.used) { c = &x; break; }
            if (!c) { wr16(r + 4, psm == PSM_SDP || hid || upper ? 4 : 2); signal(l, CONNECTED, id, r, 8); return; }
            *c = Channel();
            c->used = true; c->psm = psm; c->local = l.nextCid++; c->remote = scid; c->id = id; c->upper = upper;
            if (psm != PSM_SDP && !l.encrypted) { c->held = true; wr16(r, c->local); wr16(r + 4, 1); wr16(r + 6, 1); signal(l, CONNECTED, id, r, 8); return; }
            accept(l, *c);
            break;
        }
        case CONNECTED: {
            if (n < 8) return;
            Channel* c = channel(l, rd16(d + 2));
            if (!c || !c->ours || c->remote) return;
            const u16 res = rd16(d + 4);
            if (res == 1) return;                                          // думает
            if (res && c->upper) { gone(l, *c); return; }
            if (res) { const u16 psm = c->psm; *c = Channel(); if (psm == PSM_SDP) onSdp(l, *c, nullptr, 0); else fail(l, "Устройство не открыло канал ввода"); return; }
            c->remote = rd16(d);
            configure(l, *c);
            break;
        }
        case CONFIG: {
            if (n < 4) return;
            Channel* c = channel(l, rd16(d));
            if (!c) return;
            u8 r[16]; int k = 6; u16 result = 0;
            wr16(r, c->remote); wr16(r + 2, rd16(d + 2) & 1);
            for (int i = 4; i + 2 <= n && i + 2 + d[i + 1] <= n; i += 2 + d[i + 1]) {
                const u8 type = d[i] & 0x7F, len = d[i + 1];
                if (type == 1 && len == 2) c->mtu = rd16(d + i + 2);
                if (type == 4 && len >= 1 && d[i + 2] != 0 && !result) { result = 1; r[k] = 4; r[k + 1] = 1; r[k + 2] = 0; k += 3; }   // только обычный режим
            }
            wr16(r + 4, result);
            signal(l, CONFIGURED, id, r, k);
            if (result || (rd16(d + 2) & 1)) return;
            const bool was = c->open();
            c->gotOk = true;
            if (!was && c->open()) channelOpen(l, *c);
            break;
        }
        case CONFIGURED: {
            if (n < 6) return;
            Channel* c = channel(l, rd16(d));
            if (!c) return;
            if (rd16(d + 4) == 4) return;                                  // просит подождать
            if (rd16(d + 4) && c->upper) { closeChannel(index(l), c->local); return; }
            if (rd16(d + 4)) { fail(l, "Устройство не приняло настройки канала"); return; }
            const bool was = c->open();
            c->sentOk = true;
            if (!was && c->open()) channelOpen(l, *c);
            break;
        }
        case CLOSE: {
            if (n < 4) return;
            signal(l, CLOSED, id, d, 4);
            Channel* c = channel(l, rd16(d));
            if (!c) return;
            const u16 psm = c->psm;
            gone(l, *c);
            if ((psm == PSM_HID_CTL || psm == PSM_HID_INT) && l.hidUp) hangUp(l);
            break;
        }
        case CLOSED: if (n >= 4) if (Channel* c = channel(l, rd16(d + 2))) gone(l, *c); break;
        case ECHO: signal(l, ECHO + 1, id, d, n > 40 ? 40 : n); break;
        case INFO: {
            if (n < 2) return;
            u8 r[12] = {}; const u16 type = rd16(d);
            wr16(r, type);
            int k = 4;
            if (type == 2) { r[4] = 0x80; k = 8; } else if (type == 3) { r[4] = 2; k = 12; } else wr16(r + 2, 1);
            signal(l, INFO + 1, id, r, k);
            break;
        }
        case REJECT: case ECHO + 1: case INFO + 1: break;
        default: { const u8 r[2] = {}; signal(l, REJECT, id, r, 2); }
    }
}

// У LE каналов нет, а просьбы сменить частоту опроса есть: мыши без этого разряжаются и дёргаются.
void Host::onLeSignal(Link& l, const u8* p, int n) {
    if (n < 4) return;
    const int len = rd16(p + 2);
    if (len > n - 4) return;
    if (p[0] != LE_PARAMS || len < 8) {
        if (p[0] != REJECT && !(p[0] & 1)) { const u8 r[2] = {}; signal(l, REJECT, p[1], r, 2); }
        return;
    }
    const u16 lo = rd16(p + 4), hi = rd16(p + 6), lat = rd16(p + 8), to = rd16(p + 10);
    const bool ok = lo >= 6 && lo <= hi && hi <= 3200 && lat <= 499 && to >= 10 && to <= 3200 && (u32)to * 4 > (u32)hi * (lat + 1u);
    u8 r[2]; wr16(r, ok ? 0 : 1);
    signal(l, LE_PARAMS + 1, p[1], r, 2);
    if (!ok) return;
    u8 c[14] = {}; wr16(c, l.handle); memcpy(c + 2, p + 4, 8);
    cmd(0x2013, c, 14);
}
}
