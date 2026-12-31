// ЫвакОС - Bluetooth: клавиатуры и мыши обычного Bluetooth (HID) и запрос их описания (SDP).
#include "host.hpp"
#include "wire.hpp"

namespace yvak::net::bt {
namespace {
constexpr u16 PSM_SDP = 0x01, PSM_CTL = 0x11, PSM_INT = 0x13;
constexpr u8 DATA_INPUT = 0xA1, UNPLUG = 0x15;

// Описание отчётов внутри ответа SDP: атрибут 0x0206, в нём пара "вид 0x22, строка".
int findDescriptor(const u8* p, int n, const u8*& out) {
    int i = 0;
    while (i + 3 <= n && !(p[i] == 0x09 && p[i + 1] == 0x02 && p[i + 2] == 0x06)) ++i;
    for (; i + 4 <= n; ++i) {
        if (p[i] != 0x08 || p[i + 1] != 0x22) continue;
        int len = 0, at = 0;
        if (p[i + 2] == 0x25) { len = p[i + 3]; at = i + 4; }
        else if (p[i + 2] == 0x26 && i + 5 <= n) { len = be16(p + i + 3); at = i + 5; }
        else continue;
        if (at + len > n) return 0;
        out = p + at;
        return len;
    }
    return 0;
}
}

void Host::startProfiles(Link& l) {
    if (((l.cls >> 8) & 0x1F) == 5) { if (!byPsm(l, PSM_SDP, true)) open(l, PSM_SDP); return; }
    l.step = Step::READY;
    if (up_ && !l.asked) { l.asked = true; up_->up(index(l)); }
    if (ev_) ev_->changed();
}

void Host::channelOpen(Link& l, Channel& c) {
    if (c.upper) { if (up_) up_->opened(index(l), c.local, c.psm, c.ours, c.mtu); return; }
    if (c.psm == PSM_SDP) { if (c.ours) askHidDescriptor(l, c); return; }
    if (c.psm == PSM_CTL && c.ours) { open(l, PSM_INT); return; }
    Channel *ctl = byPsm(l, PSM_CTL, false), *in = byPsm(l, PSM_INT, false);
    if (!ctl || !in || !ctl->open() || !in->open()) return;
    if (l.descLen) hidReady(l); else open(l, PSM_SDP);
}

void Host::askHidDescriptor(Link& l, Channel& c) {
    u8 q[40] = { 6, 0, 1, 0, 0, 0x35, 3, 0x19, 0x11, 0x24, 0x02, 0x00, 0x35, 3, 0x09, 0x02, 0x06 };
    int k = 17;
    q[k++] = l.cont[0];
    memcpy(q + k, l.cont + 1, l.cont[0]); k += l.cont[0];
    wrBe16(q + 3, (u32)k - 5);
    send(l, c.remote, q, k);
}

void Host::onSdp(Link& l, Channel& c, const u8* p, int n) {
    if (l.hidUp) return;
    bool more = false, bad = true;
    if (n >= 8 && p[0] == 7) {
        const int len = be16(p + 5);
        const u8* cont = p + 7 + len;
        if (7 + len < n && cont[0] <= 16 && 8 + len + cont[0] <= n && l.descLen + len <= HID_DESC) {
            memcpy(l.desc + l.descLen, p + 7, (usize)len);
            l.descLen += len;
            memcpy(l.cont, cont, cont[0] + 1u);
            more = cont[0] && len; bad = false;
        }
    }
    if (more) { askHidDescriptor(l, c); return; }
    const u8* d = nullptr;
    const int len = bad ? 0 : findDescriptor(l.desc, l.descLen, d);
    if (len) memmove(l.desc, d, (usize)len);
    l.descLen = len; l.cont[0] = 0;
    if (c.used) { u8 r[4]; wr16(r, c.remote); wr16(r + 2, c.local); signal(l, 6, ++l.sig ? l.sig : ++l.sig, r, 4); }
    if (!len) { fail(l, "Устройство не рассказало, какие у него клавиши"); return; }
    Channel *ctl = byPsm(l, PSM_CTL, false), *in = byPsm(l, PSM_INT, false);
    if (ctl && in && ctl->open() && in->open()) hidReady(l);
    else if (!ctl) open(l, PSM_CTL);
}

// Кто спрашивает про нас, когда служб нет (Upper не задан): отвечаем пустыми списками.
void Host::onSdpRequest(Link& l, Channel& c, const u8* p, int n) {
    if (n < 5) return;
    u8 r[12] = { (u8)(p[0] + 1), p[1], p[2], 0, 5 };
    int k = 10;
    if (p[0] == 4 || p[0] == 6) { r[6] = 2; r[7] = 0x35; r[8] = 0; }        // пустая последовательность
    else if (p[0] != 2) { r[0] = 1; r[4] = 2; r[6] = 3; k = 7; }
    send(l, c.remote, r, k);
}

void Host::channelData(Link& l, Channel& c, const u8* p, int n) {
    if (c.upper) { if (up_ && (l.encrypted || c.psm == PSM_SDP)) up_->data(index(l), c.local, p, n); return; }
    if (c.psm == PSM_SDP) { if (c.ours) onSdp(l, c, p, n); else onSdpRequest(l, c, p, n); return; }
    if (n < 1 || !l.encrypted) return;
    if (c.psm == PSM_INT && p[0] == DATA_INPUT && n > 1 && l.hidUp && ev_) ev_->hidReport(index(l), p + 1, n - 1);
    if (c.psm == PSM_CTL && p[0] == UNPLUG) hangUp(l);
}

void Host::hidReady(Link& l) {
    if (l.hidUp) return;
    l.hidUp = true; l.step = Step::READY; l.since = now_;
    Text t; t.s(l.name[0] ? l.name : "устройство ввода").s(": подключено"); say(t.b);
    if (ev_) { ev_->hidOpen(index(l), l.desc, l.descLen); ev_->changed(); }
}
}
