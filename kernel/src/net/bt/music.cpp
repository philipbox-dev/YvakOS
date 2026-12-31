// ЫвакОС - Bluetooth: музыка и кнопки плеера (см. music.hpp).
#include "music.hpp"
#include "wire.hpp"

namespace yvak::net::bt {
namespace {
constexpr u16 PSM_AVCTP = 0x17, PSM_AVDTP = 0x19;
constexpr u8 DISCOVER = 1, GET_CAPS = 2, SET_CONFIG = 3, GET_CONFIG = 4, RECONFIG = 5, OPEN = 6, START = 7, CLOSE = 8, SUSPEND = 9, ABORT = 10, ALL_CAPS = 12, DELAY = 13;
constexpr u8 COMMAND = 0, UNKNOWN = 1, ACCEPT = 2, REJECT = 3;
constexpr u8 END_IN = 1, END_OUT = 2;                            // наши концы: принимаем и отдаём
constexpr u8 BAD_END = 0x12, BAD_STATE = 0x31, BAD_CODEC = 0xC3, IN_USE = 0x13;
constexpr u64 CALL_MS = 1500, CTL_MS = 2500, ANSWER_MS = 6000;
// AV/C
constexpr u8 A_CONTROL = 0, A_STATUS = 1, A_NOTIFY = 3, A_NO = 8, A_OK = 9, A_REJECT = 10, A_STABLE = 12, A_CHANGED = 13, A_INTERIM = 15;
constexpr u8 P_CAPS = 0x10, P_ATTRS = 0x20, P_STATUS = 0x30, P_REGISTER = 0x31, P_MORE = 0x40, P_ABORT = 0x41, P_VOLUME = 0x50;
constexpr u8 E_STATE = 1, E_TRACK = 2, E_VOLUME = 13;
int slot(u8 event) { return event == E_STATE ? 0 : event == E_TRACK ? 1 : event == E_VOLUME ? 2 : -1; }
bool one(int v) { return v && !(v & (v - 1)); }
}

void Music::start(Port* p, MusicEvents* e, int link) { *this = Music(); port_ = p; ev_ = e; link_ = link; }
void Music::stop() { if (!port_) return; idle(); port_ = nullptr; sig_ = med_ = ctl_ = 0; ctlUp_ = sigUp_ = false; }
void Music::idle() {
    const bool was = st_ >= St::OPEN || role_ != Role::NONE;
    st_ = St::IDLE;
    if (was && ev_) ev_->streamClosed(*this);
    role_ = Role::NONE; sent_ = 0;
}
void Music::known(const sdp::Services& s, u64 now) {
    peer_ = s; known_ = true;
    if (s.sink || s.source) callAt_ = now + CALL_MS;             // многие открывают канал сами: дадим им время
    if (s.sink || s.source || s.target) ctlAt_ = now + CTL_MS;
}

void Music::opened(u16 cid, u16 psm, bool ours, int mtu, u64 now) {
    now_ = now;
    if (psm == PSM_AVCTP) {
        if (ctl_ && ctl_ != cid) { if (ctlUp_) { port_->close(cid); return; } port_->close(ctl_); }
        ctl_ = cid; ctlUp_ = true; ctlMtu_ = mtu;
        if (!known_ || peer_.target || peer_.source) { ask(E_STATE); ask(E_TRACK); askTrack(); asked_ = true; }
        return;
    }
    if (psm != PSM_AVDTP) return;
    if (cid == med_ || (!ours && sigUp_ && st_ == St::MEDIA && !med_)) {
        med_ = cid; mtu_ = mtu > 1000 ? 1000 : mtu;
        st_ = St::OPEN;
        if (ev_) ev_->streamOpen(*this);
        if (role_ == Role::SEND && wantPlay_) play(true);
        return;
    }
    // Оба позвали друг друга сразу: остаётся чужой канал.
    if (!ours && sig_ && !sigUp_) { const u16 old = sig_; sig_ = 0; port_->close(old); }
    if (sigUp_) { port_->close(cid); return; }
    sig_ = cid; sigUp_ = true; sigOurs_ = ours;
    if (ours) { st_ = St::ASK; signal(DISCOVER, nullptr, 0); }
    else if (known_) callAt_ = now + CALL_MS * 2;
}
void Music::closed(u16 cid) {
    if (!cid) return;
    if (cid == ctl_) { ctl_ = 0; ctlUp_ = false; for (i8& w : wants_) w = -1; asked_ = false; if (track_.title[0]) { track_ = avrcp::Track(); if (ev_) ev_->track(*this); } }
    else if (cid == med_) { med_ = 0; idle(); }
    else if (cid == sig_) { sig_ = 0; sigUp_ = false; const u16 m = med_; med_ = 0; if (m && port_) port_->close(m); idle(); }
}

void Music::tick(u64 now) {
    now_ = now;
    if (!port_) return;
    if (callAt_ && now >= callAt_) {
        callAt_ = 0;
        if (st_ == St::IDLE && !tried_) {
            tried_ = true;
            if (!sig_) sig_ = port_->open(PSM_AVDTP);
            else if (sigUp_) { st_ = St::ASK; signal(DISCOVER, nullptr, 0); }
        }
    }
    if (ctlAt_ && now >= ctlAt_) { ctlAt_ = 0; if (!ctl_) ctl_ = port_->open(PSM_AVCTP); }
    if (sent_ && now - sentAt_ > ANSWER_MS) {                    // молчит: начинать заново должен человек
        sent_ = 0;
        if (st_ < St::OPEN) { const u16 s = sig_; sig_ = 0; sigUp_ = false; idle(); if (s) port_->close(s); }
    }
}

// --- AVDTP ---------------------------------------------------------------

void Music::signal(u8 id, const u8* p, int n) {
    u8 b[64];
    if (n > 60 || !port_) return;
    label_ = (u8)((label_ + 1) & 15);
    b[0] = (u8)(label_ << 4 | COMMAND); b[1] = id;
    if (n) memcpy(b + 2, p, (usize)n);
    sent_ = id; sentLabel_ = label_; sentAt_ = now_;
    port_->send(sig_, b, n + 2);
}
void Music::reply(const u8* cmd, u8 kind, const u8* p, int n) {
    u8 b[64];
    b[0] = (u8)((cmd[0] & 0xF0) | kind); b[1] = cmd[1] & 0x3F;
    if (n) memcpy(b + 2, p, (usize)n);
    port_->send(sig_, b, n + 2);
}
int Music::caps(u8* o, int seid) const {
    // Отдаём всегда 48 кГц: столько выдаёт микшер. Принимаем любое.
    const u8 c[] = { 1, 0, 7, 6, 0, 0, (u8)(seid == END_OUT ? 0x1F : 0xFF), 0xFF, 2, 53 };
    memcpy(o, c, sizeof(c));
    return (int)sizeof(c);
}
// Разбирает выбранный формат: в каждом поле должен стоять ровно один бит.
bool Music::configure(const u8* p, int n, u8& what, u8& why) {
    what = 7; why = BAD_CODEC;
    bool found = false;
    for (int i = 0; i + 2 <= n && i + 2 + p[i + 1] <= n; i += 2 + p[i + 1]) {
        if (p[i] != 7) continue;
        const u8* c = p + i + 2;
        if (p[i + 1] < 6 || c[0] || c[1]) return false;
        const int rate = c[2] >> 4, mode = c[2] & 15, blocks = c[3] >> 4, bands = c[3] >> 2 & 3, alloc = c[3] & 3;
        if (!one(rate) || !one(mode) || !one(blocks) || !one(bands) || !one(alloc) || c[4] < 2 || c[5] < c[4]) return false;
        if (role_ == Role::SEND && rate != 1) return false;
        fmt_.rate = rate == 8 ? 16000 : rate == 4 ? 32000 : rate == 2 ? 44100 : 48000;
        fmt_.mode = mode == 8 ? sbc::MONO : mode == 4 ? sbc::DUAL : mode == 2 ? sbc::STEREO : sbc::JOINT;
        fmt_.blocks = (u8)(blocks == 8 ? 4 : blocks == 4 ? 8 : blocks == 2 ? 12 : 16);
        fmt_.bands = bands == 2 ? 4 : 8;
        fmt_.snr = alloc == 2;
        fmt_.pool = c[5] < 53 ? c[5] : 53;
        memcpy(codec_, c + 2, 4);
        found = true;
    }
    return found;
}

void Music::command(const u8* p, int n) {
    const u8 id = p[1] & 0x3F, end = n > 2 ? p[2] >> 2 : 0;
    const bool mine = st_ >= St::CONFIG && ((role_ == Role::RECEIVE && end == END_IN) || (role_ == Role::SEND && end == END_OUT));
    u8 e = BAD_END;
    switch (id) {
        case DISCOVER: {
            const u8 busyIn = role_ == Role::RECEIVE ? 2 : 0, busyOut = role_ == Role::SEND ? 2 : 0;
            const u8 r[4] = { (u8)(END_IN << 2 | busyIn), 0x08, (u8)(END_OUT << 2 | busyOut), 0x00 };
            reply(p, ACCEPT, r, 4);
            return;
        }
        case GET_CAPS: case ALL_CAPS: {
            u8 r[16];
            if (end != END_IN && end != END_OUT) { reply(p, REJECT, &e, 1); return; }
            reply(p, ACCEPT, r, caps(r, end));
            return;
        }
        case SET_CONFIG: {
            u8 r[2] = { 0, BAD_END };
            if (n < 4 || (end != END_IN && end != END_OUT)) { reply(p, REJECT, r, 2); return; }
            // Наш собственный выбор ещё не принят - уступаем.
            if (st_ >= St::OPENING) { r[1] = IN_USE; reply(p, REJECT, r, 2); return; }
            role_ = end == END_IN ? Role::RECEIVE : Role::SEND;
            if (!configure(p + 4, n - 4, r[0], r[1])) { role_ = Role::NONE; st_ = St::IDLE; reply(p, REJECT, r, 2); return; }
            theirs_ = p[3] >> 2; sent_ = 0; callAt_ = 0; tried_ = true;
            st_ = St::CONFIG;
            reply(p, ACCEPT, nullptr, 0);
            return;
        }
        case GET_CONFIG: {
            if (!mine) { reply(p, REJECT, &e, 1); return; }
            u8 r[10] = { 1, 0, 7, 6, 0, 0 }; memcpy(r + 6, codec_, 4);
            reply(p, ACCEPT, r, 10);
            return;
        }
        case RECONFIG: {
            u8 r[2] = { 0, BAD_STATE };
            if (!mine || st_ != St::OPEN || !configure(p + 3, n - 3, r[0], r[1])) { reply(p, REJECT, r, 2); return; }
            reply(p, ACCEPT, nullptr, 0);
            if (ev_) ev_->streamOpen(*this);
            return;
        }
        case OPEN:
            if (!mine || st_ != St::CONFIG) { e = mine ? BAD_STATE : BAD_END; reply(p, REJECT, &e, 1); return; }
            st_ = St::MEDIA;
            reply(p, ACCEPT, nullptr, 0);
            return;
        case START: {
            const u8 r[2] = { (u8)(n > 2 ? p[2] : 0), (u8)(mine ? BAD_STATE : BAD_END) };
            if (!mine || (st_ != St::OPEN && st_ != St::PLAY)) { reply(p, REJECT, r, 2); return; }
            reply(p, ACCEPT, nullptr, 0);
            if (st_ != St::PLAY) { st_ = St::PLAY; if (ev_) ev_->streamPlay(*this, true); }
            return;
        }
        case SUSPEND: {
            const u8 r[2] = { (u8)(n > 2 ? p[2] : 0), (u8)(mine ? BAD_STATE : BAD_END) };
            if (!mine || st_ != St::PLAY) { reply(p, REJECT, r, 2); return; }
            reply(p, ACCEPT, nullptr, 0);
            st_ = St::OPEN;
            if (ev_) ev_->streamPlay(*this, false);
            return;
        }
        case CLOSE: case ABORT:
            if (!mine) { if (id == CLOSE) reply(p, REJECT, &e, 1); return; }
            reply(p, ACCEPT, nullptr, 0);
            idle();                                              // канал данных закроет тот, кто просил
            return;
        case DELAY: if (mine) reply(p, ACCEPT, nullptr, 0); else reply(p, REJECT, &e, 1); return;
        default: { u8 r = 0x19; if (id < 1 || id > 13) reply(p, UNKNOWN, nullptr, 0); else reply(p, REJECT, &r, 1); }
    }
}

void Music::nextEnd() {
    if (endAt_ >= endN_) { st_ = St::IDLE; role_ = Role::NONE; return; }
    theirs_ = ends_[endAt_] & 0x3F;
    role_ = ends_[endAt_++] & 0x80 ? Role::SEND : Role::RECEIVE;
    st_ = St::CAPS;
    const u8 s = (u8)(theirs_ << 2);
    signal(GET_CAPS, &s, 1);
}
void Music::choose(const u8* p, int n) {
    for (int i = 0; i + 2 <= n && i + 2 + p[i + 1] <= n; i += 2 + p[i + 1]) {
        const u8* c = p + i + 2;
        if (p[i] != 7 || p[i + 1] < 6 || c[0] || c[1]) continue;
        const int rate = c[2] >> 4, mode = c[2] & 15, blocks = c[3] >> 4;
        const int r = role_ == Role::SEND ? rate & 1 : rate & 2 ? 2 : rate & 1 ? 1 : rate & 4 ? 4 : 8;
        const int m = mode & 1 ? 1 : mode & 2 ? 2 : mode & 4 ? 4 : 8, b = blocks & 1 ? 1 : blocks & 2 ? 2 : blocks & 4 ? 4 : 8;
        const int lo = c[4] < 2 ? 2 : c[4], hi = c[5] < 53 ? c[5] : 53;
        const u8 s[] = { (u8)(theirs_ << 2), (u8)((role_ == Role::SEND ? END_OUT : END_IN) << 2), 1, 0, 7, 6, 0, 0,
            (u8)(r << 4 | m), (u8)(b << 4 | (c[3] & 4 ? 4 : 8) | (c[3] & 1 ? 1 : 2)), (u8)lo, (u8)(hi < lo ? lo : hi) };
        u8 what, why;
        if (!r || !configure(s + 2, (int)sizeof(s) - 2, what, why)) continue;
        st_ = St::CONFIG;
        signal(SET_CONFIG, s, (int)sizeof(s));
        return;
    }
    nextEnd();
}
void Music::answer(const u8* p, int n, bool ok) {
    const u8 id = p[1] & 0x3F, s = (u8)(theirs_ << 2);
    if (!sent_ || id != sent_ || p[0] >> 4 != sentLabel_) return;
    sent_ = 0;
    if (id == DISCOVER) {
        endN_ = endAt_ = 0;
        // Сначала приёмники (наушники), потом источники: у телефона есть только источник.
        for (int pass = 0; ok && pass < 2; ++pass)
            for (int i = 2; i + 2 <= n && endN_ < 8; i += 2)
                if (!(p[i] & 2) && !(p[i + 1] >> 4) && (p[i + 1] >> 3 & 1) == !pass) ends_[endN_++] = (u8)(p[i] >> 2 | (pass ? 0 : 0x80));
        nextEnd();
    } else if (id == GET_CAPS) { if (ok) choose(p + 2, n - 2); else nextEnd(); }
    else if (id == SET_CONFIG) { if (ok) { st_ = St::OPENING; signal(OPEN, &s, 1); } else nextEnd(); }
    else if (id == OPEN) { if (!ok) { idle(); return; } st_ = St::MEDIA; med_ = port_->open(PSM_AVDTP); }
    else if (id == START) { if (ok && st_ == St::OPEN) { st_ = St::PLAY; if (ev_) ev_->streamPlay(*this, true); } }
    else if (id == SUSPEND) { if (st_ == St::PLAY) { st_ = St::OPEN; if (ev_) ev_->streamPlay(*this, false); } }
}
void Music::play(bool on) {
    wantPlay_ = on;
    if (role_ != Role::SEND || sent_) return;
    const u8 s = (u8)(theirs_ << 2);
    if (on && st_ == St::OPEN) signal(START, &s, 1);
    if (!on && st_ == St::PLAY) signal(SUSPEND, &s, 1);
}
bool Music::sendFrames(const u8* d, int bytes, int frames) {
    u8 b[1100];
    if (st_ != St::PLAY || role_ != Role::SEND || bytes + 13 > (int)sizeof(b) || frames > 15) return false;
    const u8 h[13] = { 0x80, 0x60, (u8)(seq_ >> 8), (u8)seq_, (u8)(stamp_ >> 24), (u8)(stamp_ >> 16), (u8)(stamp_ >> 8), (u8)stamp_, 0, 0, 0, 1, (u8)frames };
    memcpy(b, h, 13); memcpy(b + 13, d, (usize)bytes);
    ++seq_; stamp_ += (u32)(frames * fmt_.samples());
    return port_->send(med_, b, bytes + 13);
}

void Music::data(u16 cid, const u8* p, int n, u64 now) {
    now_ = now;
    if (cid == med_) {
        if (role_ != Role::RECEIVE || st_ != St::PLAY || n < 14 || p[0] >> 6 != 2) return;
        int at = 12 + (p[0] & 15) * 4;
        if (p[0] & 0x10) { if (at + 4 > n) return; at += 4 + be16(p + at + 2) * 4; }
        if (p[0] & 0x20) n -= p[n - 1];
        if (at + 1 >= n || p[at] & 0x80) return;                 // кадр, разрезанный на куски, телефоны не шлют
        if (ev_) ev_->streamData(*this, p + at + 1, n - at - 1);
        return;
    }
    if (cid == sig_) {
        if (n < 2) return;
        if (p[0] >> 2 & 3) return;                               // длинные сигналы по частям нам не нужны
        const u8 kind = p[0] & 3;
        if (kind == COMMAND) command(p, n); else answer(p, n, kind == ACCEPT);
        return;
    }
    if (cid == ctl_) {
        if (n < 3 || (p[0] >> 2 & 3)) return;
        const bool response = p[0] & 2;
        if (be16(p + 1) != 0x110E) { if (!response) { const u8 r[3] = { (u8)(p[0] | 3), p[1], p[2] }; port_->send(ctl_, r, 3); } return; }
        if (n >= 6) avc(p[0] >> 4, response, p + 3, n - 3);
    }
}

// --- AVRCP ---------------------------------------------------------------

void Music::send(u8 label, bool response, const u8* p, int n) {
    u8 b[512];
    if (!ctlUp_ || n + 3 > (int)sizeof(b)) return;
    b[0] = (u8)(label << 4 | (response ? 2 : 0)); b[1] = 0x11; b[2] = 0x0E;
    memcpy(b + 3, p, (usize)n);
    port_->send(ctl_, b, n + 3);
}
void Music::vendor(u8 label, bool response, u8 type, u8 pdu, const u8* p, int n) {
    u8 b[480] = { type, 0x48, 0x00, 0x00, 0x19, 0x58, pdu, 0, (u8)(n >> 8), (u8)n };
    if (n > 460) return;
    if (n) memcpy(b + 10, p, (usize)n);
    send(label, response, b, n + 10);
}
void Music::ask(u8 event) { const u8 d[5] = { event, 0, 0, 0, 0 }; ctlLabel_ = (u8)((ctlLabel_ + 1) & 15); vendor(ctlLabel_, false, A_NOTIFY, P_REGISTER, d, 5); }
void Music::askTrack() {
    const u8 d[17] = { 0, 0, 0, 0, 0, 0, 0, 0, 2, 0, 0, 0, 1, 0, 0, 0, 2 };
    ctlLabel_ = (u8)((ctlLabel_ + 1) & 15);
    vendor(ctlLabel_, false, A_STATUS, P_ATTRS, d, 17);
}
bool Music::press(u8 key) {
    if (!controls()) return false;
    for (int up = 0; up < 2; ++up) {
        const u8 b[5] = { A_CONTROL, 0x48, 0x7C, (u8)(key | (up ? 0x80 : 0)), 0 };
        ctlLabel_ = (u8)((ctlLabel_ + 1) & 15);
        send(ctlLabel_, false, b, 5);
    }
    return true;
}
void Music::setOurs(const char* title, bool playing) {
    const bool other = strcmp(title, ours_), turn = playing != oursPlaying_;
    copyText(ours_, title, avrcp::TEXT);
    oursPlaying_ = playing;
    if (turn && wants_[0] >= 0) { const u8 d[2] = { E_STATE, (u8)(playing ? 1 : 2) }; vendor((u8)wants_[0], true, A_CHANGED, P_REGISTER, d, 2); wants_[0] = -1; }
    if (other && wants_[1] >= 0) { const u8 d[9] = { E_TRACK }; vendor((u8)wants_[1], true, A_CHANGED, P_REGISTER, d, 9); wants_[1] = -1; }
}
void Music::setVolume(int v) {
    v = v < 0 ? 0 : v > 127 ? 127 : v;
    if (v == volume_) return;
    volume_ = v;
    if (wants_[2] >= 0) { const u8 d[2] = { E_VOLUME, (u8)v }; vendor((u8)wants_[2], true, A_CHANGED, P_REGISTER, d, 2); wants_[2] = -1; }
}

void Music::avc(u8 label, bool response, const u8* p, int n) {
    const u8 type = p[0] & 15, op = p[2];
    if (op == 0x00 && n >= 10 && p[3] == 0 && p[4] == 0x19 && p[5] == 0x58) {
        const int len = be16(p + 8);
        if (len > n - 10) return;
        if (response && (p[7] & 3)) {                            // длинное название приходит по частям
            const u8 part = p[7] & 3;
            if (part == 1) { partN_ = 0; partPdu_ = p[6]; }
            if (partPdu_ != p[6] || partN_ + len > (int)sizeof(part_)) { partN_ = 0; return; }
            memcpy(part_ + partN_, p + 10, (usize)len); partN_ += len;
            if (part != 3) { ctlLabel_ = (u8)((ctlLabel_ + 1) & 15); vendor(ctlLabel_, false, A_CONTROL, P_MORE, p + 6, 1); return; }
            vendorIn(label, type, true, p[6], part_, partN_);
            partN_ = 0;
            return;
        }
        vendorIn(label, type, response, p[6], p + 10, len);
        return;
    }
    if (response) return;
    u8 r[16];
    const int k = n < 16 ? n : 16;
    memcpy(r, p, (usize)k);
    if (op == 0x7C && n >= 5) {
        r[0] = A_OK; send(label, true, r, k);
        if (!(p[3] & 0x80) && ev_) ev_->key(*this, p[3] & 0x7F);
    } else if (op == 0x30) { const u8 u[8] = { A_STABLE, 0xFF, 0x30, 7, 0x48, 0, 0x19, 0x58 }; send(label, true, u, 8); }
    else if (op == 0x31) { const u8 u[8] = { A_STABLE, 0xFF, 0x31, 7, 0x48, 0xFF, 0xFF, 0xFF }; send(label, true, u, 8); }
    else { r[0] = A_NO; send(label, true, r, k); }
}

void Music::attributes(const u8* p, int n) {
    avrcp::Track t; t.playing = track_.playing;
    if (n < 1) return;
    int at = 1;
    for (int k = p[0]; k > 0 && at + 8 <= n; --k) {
        const int id = p[at + 3], len = be16(p + at + 6);
        if (at + 8 + len > n) break;
        if (id == 1) copyText(t.title, reinterpret_cast<const char*>(p + at + 8), avrcp::TEXT, len);
        if (id == 2) copyText(t.artist, reinterpret_cast<const char*>(p + at + 8), avrcp::TEXT, len);
        at += 8 + len;
    }
    track_ = t;
    if (ev_) ev_->track(*this);
}

void Music::vendorIn(u8 label, u8 type, bool response, u8 pdu, const u8* p, int n) {
    if (response) {
        if (type == A_REJECT || type == A_NO) return;
        if (pdu == P_ATTRS) { attributes(p, n); return; }
        if (pdu != P_REGISTER || n < 1) return;
        if (p[0] == E_STATE && n >= 2) { const bool on = p[1] == 1; if (on != track_.playing) { track_.playing = on; if (ev_) ev_->track(*this); } }
        if (type == A_CHANGED) { ask(p[0]); if (p[0] == E_TRACK || p[0] == E_STATE) askTrack(); }
        return;
    }
    switch (pdu) {
        case P_CAPS: {
            if (n >= 1 && p[0] == 2) { const u8 r[5] = { 2, 1, 0, 0x19, 0x58 }; vendor(label, true, A_STABLE, pdu, r, 5); return; }
            const u8 r[5] = { 3, 3, E_STATE, E_TRACK, E_VOLUME };
            vendor(label, true, A_STABLE, pdu, r, 5);
            return;
        }
        case P_REGISTER: {
            const int s = n >= 1 ? slot(p[0]) : -1;
            if (s < 0) break;
            wants_[s] = (i8)label;
            u8 r[9] = { p[0], (u8)(s == 0 ? (oursPlaying_ ? 1 : 2) : s == 2 ? volume_ : 0) };
            vendor(label, true, A_INTERIM, pdu, r, s == 1 ? 9 : 2);
            return;
        }
        case P_VOLUME:
            if (n < 1) break;
            volume_ = p[0] & 0x7F;
            { const u8 v = (u8)volume_; vendor(label, true, A_OK, pdu, &v, 1); }
            if (ev_) ev_->volume(*this, volume_);
            return;
        case P_STATUS: { const u8 r[9] = { 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, (u8)(oursPlaying_ ? 1 : 2) }; vendor(label, true, A_STABLE, pdu, r, 9); return; }
        case P_ATTRS: {
            u8 r[9 + avrcp::TEXT] = { 1, 0, 0, 0, 1, 0, 106 };
            const char* t = ours_[0] ? ours_ : "ЫвакОС";
            const int len = (int)strlen(t);
            wrBe16(r + 7, (u32)len); memcpy(r + 9, t, (usize)len);
            vendor(label, true, A_STABLE, pdu, r, 9 + len);
            return;
        }
        case P_ABORT: vendor(label, true, A_OK, pdu, nullptr, 0); return;
        default: break;
    }
    const u8 bad = 0;
    vendor(label, true, A_REJECT, pdu, &bad, 1);
}
}
