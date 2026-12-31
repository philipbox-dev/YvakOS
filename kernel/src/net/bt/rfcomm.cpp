// ЫвакОС - Bluetooth: RFCOMM (см. rfcomm.hpp).
#include "rfcomm.hpp"
#include "wire.hpp"

namespace yvak::net::bt::rfcomm {
namespace {
constexpr u8 SABM = 0x2F, UA = 0x63, DM = 0x0F, DISC = 0x43, UIH = 0xEF, PF = 0x10;
constexpr u8 PN = 0x20, MSC = 0x38, RPN = 0x24, RLS = 0x14, TEST = 0x08, FCON = 0x28, FCOFF = 0x18, NSC = 0x04;

u8 fcs(const u8* p, int n) {
    u8 c = 0xFF;
    for (int i = 0; i < n; ++i) { c ^= p[i]; for (int k = 0; k < 8; ++k) c = (u8)(c & 1 ? c >> 1 ^ 0xE0 : c >> 1); }
    return (u8)(0xFF - c);
}
}

void Mux::open(Wire* w, bool initiator, int mtu) {
    shut();
    w_ = w; first_ = initiator; up_ = false; mtu_ = mtu;
    if (initiator) frame(0, SABM | PF, true, nullptr, 0);
}
void Mux::shut() {
    if (!w_) return;
    for (Port& p : port_) if (p.st != FREE) drop(p);
    w_ = nullptr; up_ = false;
}
void Mux::drop(Port& p) {
    if (p.st == FREE) return;
    p.st = FREE; p.used = p.head = 0;
    if (w_) w_->rfClosed(index(p));
}
Mux::Port* Mux::find(u8 dlci) { for (Port& p : port_) if (p.st != FREE && p.dlci == dlci) return &p; return nullptr; }

// credit >= 0 - вместе с данными отдаём разрешение прислать ещё столько кадров.
bool Mux::frame(u8 dlci, u8 ctl, bool command, const u8* p, int n, int credit) {
    if (!w_) return false;
    u8 b[FRAME + 8];
    int k = 0;
    b[k++] = (u8)(dlci << 2 | (command == first_ ? 2 : 0) | 1);
    b[k++] = credit >= 0 ? (u8)(ctl | PF) : ctl;
    if (n > 127) { b[k++] = (u8)(n << 1); b[k++] = (u8)(n >> 7); } else b[k++] = (u8)(n << 1 | 1);
    const int head = k;
    if (credit >= 0) b[k++] = (u8)credit;
    if (n) memcpy(b + k, p, (usize)n);
    k += n;
    b[k++] = fcs(b, (ctl & ~PF) == UIH ? 2 : head);
    return w_->rfSend(b, k);
}
void Mux::control(u8 type, bool command, const u8* p, int n) {
    u8 b[64];
    if (n > 60) return;
    b[0] = (u8)(type << 2 | (command ? 2 : 0) | 1); b[1] = (u8)(n << 1 | 1);
    memcpy(b + 2, p, (usize)n);
    frame(0, UIH, true, b, n + 2);
}
void Mux::ask(Port& p) {
    int size = mtu_ - 6 < FRAME ? mtu_ - 6 : FRAME;
    p.size = size; p.st = ASKED;
    const u8 d[8] = { p.dlci, 0xF0, 7, 0, (u8)size, (u8)(size >> 8), 0, 7 };
    control(PN, true, d, 8);
}
void Mux::modem(Port& p, bool command) { const u8 d[2] = { (u8)(p.dlci << 2 | 3), 0x8D }; control(MSC, command, d, 2); }

int Mux::connect(int channel) {
    if (!w_ || channel < 1 || channel > 30) return -1;
    const u8 dlci = (u8)(channel << 1 | (first_ ? 0 : 1));
    if (find(dlci)) return -1;
    for (Port& p : port_) if (p.st == FREE) {
        p.st = WAIT; p.ours = true; p.dlci = dlci; p.credit = 0; p.owed = 0; p.used = p.head = 0;
        if (up_) ask(p);
        return index(p);
    }
    return -1;
}
void Mux::close(int i) {
    if (i < 0 || i >= MAX_PORTS || port_[i].st == FREE) return;
    if (port_[i].st >= CALLING) frame(port_[i].dlci, DISC | PF, true, nullptr, 0);
    port_[i].st = FREE; port_[i].used = 0;
}
bool Mux::send(int i, const u8* d, int n) {
    if (i < 0 || i >= MAX_PORTS || port_[i].st != OPEN || port_[i].used + n > TX) return false;
    Port& p = port_[i];
    for (int k = 0; k < n; ++k) p.tx[(p.head + p.used + k) % TX] = d[k];
    p.used += n;
    flush();
    return true;
}
void Mux::flush() {
    for (Port& p : port_) {
        while (p.st == OPEN && p.used && p.credit > 0) {
            u8 b[FRAME];
            int n = p.used < p.size - 1 ? p.used : p.size - 1;         // место под байт разрешений
            for (int k = 0; k < n; ++k) b[k] = p.tx[(p.head + k) % TX];
            const int give = p.owed;
            if (!frame(p.dlci, UIH, true, b, n, give ? give : -1)) return;
            p.owed = 0; --p.credit;
            p.head = (p.head + n) % TX; p.used -= n;
        }
    }
}

void Mux::feed(const u8* p, int n) {
    if (n < 4 || !w_) return;
    const u8 dlci = p[0] >> 2, ctl = p[1] & ~PF;
    int len = p[2] >> 1, head = 3;
    if (!(p[2] & 1)) { len |= p[3] << 7; head = 4; }
    const bool credits = ctl == UIH && (p[1] & PF) && dlci;
    if (head + (credits ? 1 : 0) + len + 1 != n || p[n - 1] != fcs(p, ctl == UIH ? 2 : head)) return;
    Port* x = dlci ? find(dlci) : nullptr;
    switch (ctl) {
        case SABM: {
            if (!dlci) { frame(0, UA | PF, false, nullptr, 0); up_ = true; for (Port& q : port_) if (q.st == WAIT) ask(q); return; }
            const int channel = dlci >> 1;
            const bool toUs = (dlci & 1) == (first_ ? 1 : 0);
            if (!x && toUs && w_->rfAccepts(channel)) for (Port& q : port_) if (q.st == FREE) { x = &q; q.dlci = dlci; q.size = 127; q.credit = 0; q.owed = 0; q.used = q.head = 0; q.st = CALLING; break; }
            if (!x || !toUs) { frame(dlci, DM | PF, false, nullptr, 0); return; }
            x->ours = false; x->st = OPEN;
            frame(dlci, UA | PF, false, nullptr, 0);
            modem(*x, true);
            w_->rfOpened(index(*x), channel, false);
            return;
        }
        case UA:
            if (!dlci) { if (!up_) { up_ = true; for (Port& q : port_) if (q.st == WAIT) ask(q); } return; }
            if (x && x->st == CALLING) { x->st = OPEN; modem(*x, true); w_->rfOpened(index(*x), dlci >> 1, true); }
            return;
        case DM: if (!dlci) { Wire* w = w_; shut(); w->rfClose(); } else if (x) drop(*x); return;
        case DISC:
            frame(dlci, UA | PF, false, nullptr, 0);
            if (!dlci) { Wire* w = w_; shut(); w->rfClose(); } else if (x) drop(*x);
            return;
        case UIH: {
            const u8* d = p + head;
            if (credits) { if (x) x->credit += *d; ++d; }
            if (!dlci) { onControl(d, len); return; }
            if (!x || x->st != OPEN) return;
            if (len) {
                if (++x->owed >= CREDITS / 2) { const int give = x->owed; x->owed = 0; if (!frame(dlci, UIH, true, nullptr, 0, give)) x->owed = give; }
                w_->rfData(index(*x), d, len);
            }
            flush();
            return;
        }
        default: return;
    }
}

void Mux::onControl(const u8* p, int n) {
    if (n < 2 || !(p[1] & 1)) return;
    const u8 type = p[0] >> 2; const bool command = p[0] & 2;
    const u8* d = p + 2; const int len = p[1] >> 1;
    if (len > n - 2) return;
    switch (type) {
        case PN: {
            if (len < 8) return;
            Port* x = find(d[0]);
            const int size = d[4] | d[5] << 8;
            if (!command) {
                if (!x || x->st != ASKED) return;
                if ((d[1] & 0xF0) != 0xE0 || size < 23) { drop(*x); return; }          // без разрешений не умеем
                if (size < x->size) x->size = size;
                x->credit = d[7]; x->st = CALLING;
                frame(x->dlci, SABM | PF, true, nullptr, 0);
                return;
            }
            const bool toUs = (d[0] & 1) == (first_ ? 1 : 0);
            if (!x && toUs && size >= 23 && w_->rfAccepts(d[0] >> 1)) for (Port& q : port_) if (q.st == FREE) { x = &q; q = Port(); q.dlci = d[0]; q.st = CALLING; break; }
            if (!x) { frame(d[0], DM | PF, false, nullptr, 0); return; }
            int s = mtu_ - 6 < FRAME ? mtu_ - 6 : FRAME;
            if (size < s) s = size;
            x->size = s; x->credit = d[7]; x->owed = 0;
            const u8 r[8] = { d[0], (u8)((d[1] & 0xF0) == 0xF0 ? 0xE0 : 0), d[2], 0, (u8)s, (u8)(s >> 8), 0, 7 };
            control(PN, false, r, 8);
            return;
        }
        case MSC: if (command && len >= 2) control(MSC, false, d, len); return;
        case RPN: {
            if (!command || !len) return;
            const u8 r[8] = { d[0], 7, 3, 0, 0x11, 0x13, 0, 0 };
            if (len == 1) control(RPN, false, r, 8); else control(RPN, false, d, len);
            return;
        }
        case RLS: case TEST: case FCON: case FCOFF: if (command) control(type, false, d, len); return;
        case NSC: return;
        default: if (command) { const u8 r = p[0]; control(NSC, false, &r, 1); }
    }
}
}
