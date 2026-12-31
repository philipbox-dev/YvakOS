// ЫвакОС - Bluetooth: команды и события HCI, поиск, соединения, ключи.
#include "host.hpp"
#include "crypt.hpp"
#include "wire.hpp"

namespace yvak::net::bt {
namespace {
constexpr u16 INQUIRY = 0x0401, INQUIRY_CANCEL = 0x0402, CREATE_CONN = 0x0405, DISCONNECT = 0x0406, CANCEL_CONN = 0x0408,
    ACCEPT_CONN = 0x0409, REJECT_CONN = 0x040A, KEY_REPLY = 0x040B, KEY_NO = 0x040C, PIN_REPLY = 0x040D, PIN_NO = 0x040E,
    AUTH = 0x0411, ENCRYPT = 0x0413, REMOTE_NAME = 0x0419, IO_REPLY = 0x042B, CONFIRM_YES = 0x042C, CONFIRM_NO = 0x042D,
    PASSKEY_REPLY = 0x042E, PASSKEY_NO = 0x042F, IO_NO = 0x0434, EVENT_MASK = 0x0C01, RESET = 0x0C03, LOCAL_NAME = 0x0C13,
    PAGE_TIMEOUT = 0x0C18, SCAN_ENABLE = 0x0C1A, DEVICE_CLASS = 0x0C24, INQUIRY_MODE = 0x0C45, SSP_MODE = 0x0C56,
    LE_HOST = 0x0C6D, FEATURES = 0x1003, BUFFERS = 0x1005, BD_ADDR = 0x1009, KEY_SIZE = 0x1408, LE_EVENT_MASK = 0x2001,
    LE_BUFFERS = 0x2002, LE_SCAN_PARAMS = 0x200B, LE_SCAN = 0x200C, LE_CREATE = 0x200D, LE_CANCEL = 0x200E, LE_ENCRYPT = 0x2019, LE_KEY_NO = 0x201B;

constexpr u64 CMD_MS = 5000, SEARCH_MS = 30000, LE_DIAL_MS = 12000, STEP_MS = 60000, NO_PROFILE_MS = 4000;
constexpr int MIN_KEY = 7;                    // короче ключ подбирается (KNOB)

const char* reasonText(u8 r) {
    switch (r) {
        case 0x04: case 0x3C: return "Устройство не отвечает. Включите его и поднесите ближе";
        case 0x05: case 0x18: return "Устройство отказалось сопрягаться";
        case 0x06: return "Устройство забыло этот компьютер. Уберите его из списка и подключите заново";
        case 0x08: case 0x22: return "Связь пропала";
        case 0x0B: return "Устройство уже подключено";
        case 0x3E: return "Не удалось соединиться";
    }
    return "Соединиться не вышло";
}

What classic(u32 c) {
    const u32 major = (c >> 8) & 0x1F;
    if (major == 1) return What::COMPUTER;
    if (major == 2) return What::PHONE;
    if (major == 4) return What::AUDIO;
    if (major != 5) return What::OTHER;
    if (c & 0x40) return What::KEYBOARD;
    if (c & 0x80) return What::MOUSE;
    return (c & 0x3C) == 0x04 || (c & 0x3C) == 0x08 ? What::GAMEPAD : What::OTHER;
}
What appearance(u32 a) {
    if (a == 0x03C1) return What::KEYBOARD;
    if (a == 0x03C2) return What::MOUSE;
    if (a == 0x03C3 || a == 0x03C4) return What::GAMEPAD;
    if ((a >> 6) == 0x25 || (a >> 6) == 0x21) return What::AUDIO;
    if ((a >> 6) == 1) return What::PHONE;
    if ((a >> 6) == 2) return What::COMPUTER;
    return What::OTHER;
}
}

bool same(const Addr& a, const Addr& b) { return a.kind == b.kind && !memcmp(a.b, b.b, 6); }
What Found::what() const { return a.le() ? appearance(cls) : classic(cls); }
What Bond::what() const { return a.le() ? appearance(cls) : classic(cls); }

void Host::say(const char* t) { if (io_.log) io_.log(t); }

// --- команды -------------------------------------------------------------

void Host::cmd(u16 op, const u8* p, int n) {
    if (!on_ || cCount_ >= CMDS || n > 255) { if (on_) say("очередь команд переполнена"); return; }
    Cmd& c = cmds_[(cHead_ + cCount_++) % CMDS];
    wr16(c.d, op); c.d[2] = (u8)n;
    if (n) memcpy(c.d + 3, p, (usize)n);
    c.len = (u16)(n + 3);
    pump();
}

void Host::pump() {
    while (on_ && cCount_ && cCredit_ > 0 && !cWait_) {
        Cmd& c = cmds_[cHead_];
        cWait_ = rd16(c.d); cSince_ = now_; --cCredit_;
        cHead_ = (cHead_ + 1) % CMDS; --cCount_;
        if (!io_.command(io_.ctx, c.d, c.len)) { cWait_ = 0; cCredit_ = 1; say("команда не ушла в адаптер"); return; }
    }
    while (on_ && oCount_) {
        Out& o = outs_[oHead_];
        Link* l = linkBy(o.handle);
        if (!l) { oHead_ = (oHead_ + 1) % OUTS; --oCount_; continue; }       // соединения уже нет
        const bool le = l->a.le() && !leShared_;
        int& free = le ? leFree_ : aclFree_;
        const int max = le ? leLen_ : aclLen_;
        if (free <= 0 || max <= 0) return;
        const int n = o.len - o.sent < max ? o.len - o.sent : max;
        u8 pkt[MAX_PDU + 4];
        wr16(pkt, (u32)o.handle | (o.sent ? 0x1000u : l->a.le() ? 0u : 0x2000u));
        wr16(pkt + 2, (u32)n);
        memcpy(pkt + 4, o.d + o.sent, (usize)n);
        if (!io_.acl(io_.ctx, pkt, n + 4)) return;
        --free; ++l->inFlight;
        o.sent = (u16)(o.sent + n);
        if (o.sent >= o.len) { oHead_ = (oHead_ + 1) % OUTS; --oCount_; }
    }
}

void Host::begin(const Io& io, Events* ev, const char* name, u64 now) {
    stop();
    io_ = io; ev_ = ev; now_ = now;
    copyText(name_, name, NAME);
    on_ = true; ready_ = leOk_ = ssp_ = false;
    cHead_ = cCount_ = 0; cCredit_ = 1; cWait_ = 0;
    oHead_ = oCount_ = 0;
    aclLen_ = aclFree_ = leLen_ = leFree_ = 0; leShared_ = true;
    search_ = inquiry_ = scanning_ = scanActive_ = scanWanted_ = false;
    nFound_ = 0; ask_ = Question(); error_[0] = 0;
    cmd(RESET);
}

void Host::stop() {
    for (Link& l : links_) if (l.used) drop(l);
    on_ = ready_ = search_ = false;
    cCount_ = oCount_ = 0;
    if (ask_.kind != Ask::NONE) setAsk(Ask::NONE, Addr(), 0);
}

void Host::commandDone(u16 op, const u8* p, int n) {
    if (n < 1) return;
    if (p[0]) { commandFailed(op, p[0]); return; }
    const u8 one = 1;
    switch (op) {
        case RESET: {
            cmd(BD_ADDR); cmd(FEATURES); cmd(BUFFERS);
            break;
        }
        case BD_ADDR: if (n >= 7) memcpy(me_, p + 1, 6); break;
        case FEATURES: if (n >= 9) { leOk_ = p[5] & 0x40; ssp_ = p[7] & 0x08; } break;
        case BUFFERS: {
            if (n >= 8) { aclLen_ = rd16(p + 1); aclFree_ = rd16(p + 4); }
            static const u8 MASK[8] = { 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xBF, 0x3D };
            cmd(EVENT_MASK, MASK, 8);
            u8 nm[248] = {};
            memcpy(nm, name_, strlen(name_));
            cmd(LOCAL_NAME, nm, 248);
            const u8 cls[3] = { 0x0C, 0x01, (u8)(up_ ? 0x26 : 0) };        // ноутбук; звук, прием музыки, сеть
            cmd(DEVICE_CLASS, cls, 3);
            if (ssp_) cmd(SSP_MODE, &one, 1);
            const u8 mode = 2, pt[2] = { 0x00, 0x30 };
            cmd(INQUIRY_MODE, &mode, 1);
            cmd(PAGE_TIMEOUT, pt, 2);
            if (leOk_) {
                const u8 host[2] = { 1, 0 }, mask[8] = { 0x1F };
                cmd(LE_HOST, host, 2); cmd(LE_EVENT_MASK, mask, 8); cmd(LE_BUFFERS);
            }
            const u8 page = 2;                                             // отвечать знакомым, в поиске не видны
            cmd(SCAN_ENABLE, &page, 1);
            break;
        }
        case LE_BUFFERS:
            if (n >= 4 && rd16(p + 1) && p[3]) { leLen_ = rd16(p + 1); leFree_ = p[3]; leShared_ = false; }
            break;
        case SCAN_ENABLE:
            if (!ready_) { ready_ = true; say("адаптер готов"); background();
                for (int i = 0; i < MAX_BONDS; ++i) later(i, false);
                if (ev_) ev_->changed(); }
            break;
        case KEY_SIZE: {
            Link* l = n >= 4 ? linkBy((u16)(rd16(p + 1) & 0xFFF)) : nullptr;
            if (!l) break;
            if (p[3] < MIN_KEY) fail(*l, "Слишком короткий ключ шифрования, связь небезопасна");
            else onEncrypted(*l, true);
            break;
        }
        default: break;
    }
}

void Host::commandFailed(u16 op, u8 status) {
    Text t; t.s("команда ").hex(op, 4).s(" не принята, ошибка ").hex(status, 2);
    if (op != LE_CANCEL && op != INQUIRY_CANCEL && op != LE_SCAN) say(t.b);
    if (op == RESET || op == BD_ADDR) { copyText(error_, "Адаптер не отвечает", sizeof(error_)); if (ev_) ev_->changed(); return; }
    if (op == BUFFERS || (op == SCAN_ENABLE && !ready_)) { const u8 ok[9] = {}; commandDone(op, ok, 1); return; }
    if (op == INQUIRY) inquiry_ = true;                                    // не умеет - в этом поиске больше не просим
    if (op == CREATE_CONN || op == LE_CREATE) {
        for (Link& l : links_) if (l.used && l.step == Step::CONNECTING && !l.incoming && l.a.le() == (op == LE_CREATE)) { if (l.byUser) fail(l, reasonText(status)); else drop(l); break; }
    }
    if (op == AUTH || op == ENCRYPT)
        for (Link& l : links_) if (l.used && !l.a.le() && l.step == Step::SECURING && l.byUser) { fail(l, reasonText(status)); break; }
    if (op == KEY_SIZE && status == 0x01)                                  // старый адаптер такой команды не знает
        for (Link& l : links_) if (l.used && !l.a.le() && !l.encrypted && l.handle != 0xFFFF && l.step != Step::CONNECTING) { onEncrypted(l, true); break; }
}

// --- события -------------------------------------------------------------

void Host::event(const u8* p, int n, u64 now) {
    now_ = now;
    if (!on_ || n < 2 || n < 2 + p[1]) return;
    const u8 code = p[0];
    n = p[1]; p += 2;
    switch (code) {
        case 0x0E:
            if (n < 3) break;
            cCredit_ = p[0] ? 1 : 0;
            if (rd16(p + 1) == cWait_) cWait_ = 0;
            if (rd16(p + 1)) commandDone(rd16(p + 1), p + 3, n - 3);
            break;
        case 0x0F:
            if (n < 4) break;
            cCredit_ = p[1] ? 1 : 0;
            if (rd16(p + 2) == cWait_) cWait_ = 0;
            if (p[0]) commandFailed(rd16(p + 2), p[0]);
            break;
        case 0x01: inquiry_ = false; break;
        case 0x02: case 0x22: case 0x2F: onInquiry(code, p, n); break;
        case 0x03: if (n >= 11) onConnected(p, n, false); break;
        case 0x04: {
            if (n < 10) break;
            Addr a; memcpy(a.b, p, 6);
            u8 r[7]; memcpy(r, p, 6);
            const int b = bondOf(a);
            if (p[9] != 1 || b < 0 || linkBy(a)) { r[6] = p[9] != 1 ? 0x0D : 0x0F; cmd(p[9] != 1 ? 0x042A : REJECT_CONN, r, 7); break; }
            Link* l = newLink(a);
            if (!l) { r[6] = 0x0D; cmd(REJECT_CONN, r, 7); break; }
            l->incoming = true; l->bond = b;
            r[6] = 0;
            cmd(ACCEPT_CONN, r, 7);
            break;
        }
        case 0x05: if (n >= 4 && !p[0]) onDisconnected((u16)(rd16(p + 1) & 0xFFF), p[3]); break;
        case 0x07: {
            if (n < 7) break;
            Addr a; memcpy(a.b, p + 1, 6);
            if (p[0]) break;
            for (int i = 0; i < nFound_; ++i) if (same(found_[i].a, a)) copyText(found_[i].name, (const char*)p + 7, NAME, n - 7);
            for (Link& l : links_) if (l.used && same(l.a, a)) copyText(l.name, (const char*)p + 7, NAME, n - 7);
            if (ev_) ev_->changed();
            break;
        }
        case 0x06: case 0x08: case 0x30: case 0x16: case 0x17: case 0x18: case 0x31: case 0x32: case 0x33: case 0x34: case 0x36: case 0x3B:
            onSecurity(code, p, n); break;
        case 0x13:
            for (int i = 0, k = 1; i < p[0] && k + 4 <= n; ++i, k += 4) {
                Link* l = linkBy((u16)(rd16(p + k) & 0xFFF));
                if (!l) continue;                                          // буферы ушедшей связи вернул onDisconnected
                int c = rd16(p + k + 2);
                if (c > l->inFlight) c = l->inFlight;
                l->inFlight -= c;
                (l->a.le() && !leShared_ ? leFree_ : aclFree_) += c;
            }
            break;
        case 0x3E: onLeMeta(p, n); break;
        default: break;
    }
    pump();
}

Found* Host::note(const Addr& a) {
    for (int i = 0; i < nFound_; ++i) if (same(found_[i].a, a)) { found_[i].seen = now_; return &found_[i]; }
    int at = nFound_;
    if (nFound_ < MAX_FOUND) ++nFound_;
    else { at = 0; for (int i = 1; i < MAX_FOUND; ++i) if (found_[i].seen < found_[at].seen) at = i; }
    found_[at] = Found();
    found_[at].a = a; found_[at].seen = now_;
    return &found_[at];
}

namespace {
// Поля EIR и рекламы LE: длина, тип, данные. true - что-то изменилось.
bool readFields(Found& f, const u8* p, int n) {
    bool ch = false;
    for (int i = 0; i + 1 < n && p[i];) {
        const int len = p[i] - 1; const u8 t = p[i + 1]; const u8* d = p + i + 2;
        if (i + 2 + len > n) break;
        if ((t == 9 || (t == 8 && !f.name[0])) && len > 0) {
            char nm[NAME]; copyText(nm, (const char*)d, NAME, len);
            if (strcmp(nm, f.name)) { copyText(f.name, nm, NAME); ch = true; }
        }
        if (t == 2 || t == 3) for (int k = 0; k + 1 < len; k += 2) { const u16 u = rd16(d + k); if ((u == 0x1812 || u == 0x1124) && !f.hid) { f.hid = true; ch = true; } }
        if (t == 0x19 && len >= 2 && f.cls != rd16(d)) { f.cls = rd16(d); ch = true; }
        i += p[i] + 1;
    }
    return ch;
}
}

void Host::onInquiry(u8 code, const u8* p, int n) {
    const int count = n ? p[0] : 0;
    if (1 + count * 14 > n || (code == 0x2F && count != 1)) return;
    for (int i = 0; i < count; ++i) {
        // Три вида ответа: поля лежат по столбцам, но при одном ответе (а шлют по одному) это просто подряд.
        const u8* r = p + 1;
        Addr a; memcpy(a.b, r + i * 6, 6);
        const int before = nFound_;
        Found* f = note(a);
        bool ch = nFound_ != before;
        f->repeat = r[count * 6 + i];
        const int cls = code == 0x02 ? count * 9 + i * 3 : count * 8 + i * 3;
        const int clk = count * (code == 0x02 ? 12 : 11) + i * 2;
        f->cls = rd24(r + cls); f->clock = rd16(r + clk);
        if (code != 0x02) f->rssi = (i8)r[count * 13 + i];
        if (code == 0x2F) ch |= readFields(*f, p + 15, n - 15);
        if (ch && ev_) ev_->changed();
    }
}

void Host::onAdvert(const u8* p, int n) {
    int i = 2;
    for (int k = 0; k < p[1] && i + 9 <= n; ++k) {
        const u8 type = p[i];
        Addr a; a.kind = (p[i + 1] & 1) ? LE_RANDOM : LE_PUBLIC;
        memcpy(a.b, p + i + 2, 6);
        const int len = p[i + 8];
        const u8* d = p + i + 9;
        if (i + 10 + len > n) return;
        i += 10 + len;
        const int b = bondOf(a);
        if (b >= 0) {
            bool up = false;
            for (Link& l : links_) up |= l.used && l.bond == b;
            if (!up && type <= 1 && !dialing_) { dial(a, false); }
            continue;
        }
        if (!search_) continue;
        const int before = nFound_;
        Found* f = note(a);
        f->rssi = (i8)d[len];
        if ((readFields(*f, d, len) || nFound_ != before) && ev_) ev_->changed();
    }
}

void Host::onLeMeta(const u8* p, int n) {
    if (n < 2) return;
    if (p[0] == 0x01 && n >= 19) onConnected(p + 1, n - 1, true);
    else if (p[0] == 0x02) onAdvert(p, n);
    else if (p[0] == 0x05 && n >= 3) cmd(LE_KEY_NO, p + 1, 2);              // мы всегда главные, ключ у нас не просят
}

// --- соединения ----------------------------------------------------------

Link* Host::linkBy(u16 handle) { for (Link& l : links_) if (l.used && l.handle == handle) return &l; return nullptr; }
Link* Host::linkBy(const Addr& a) { return const_cast<Link*>(static_cast<const Host*>(this)->linkBy(a)); }
const Link* Host::linkBy(const Addr& a) const {
    for (const Link& l : links_) if (l.used && (same(l.a, a) || (l.bond >= 0 && same(bonds_[l.bond].a, a)))) return &l;
    return nullptr;
}

Link* Host::newLink(const Addr& a) {
    for (Link& l : links_) if (!l.used) {
        l = Link();
        l.used = true; l.a = a; l.since = now_; l.step = Step::CONNECTING;
        l.bond = bondOf(a);
        for (int i = 0; i < nFound_; ++i) if (same(found_[i].a, a)) { copyText(l.name, found_[i].name, NAME); l.cls = found_[i].cls; }
        if (l.bond >= 0) { copyText(l.name, bonds_[l.bond].name, NAME); l.cls = bonds_[l.bond].cls; }
        return &l;
    }
    return nullptr;
}

void Host::dial(const Addr& a, bool byUser) {
    if (linkBy(a)) return;
    Link* l = newLink(a);
    if (!l) { copyText(error_, "Слишком много подключений", sizeof(error_)); return; }
    l->byUser = byUser;
    if (a.le()) {
        dialing_ = true;
        background();                                                      // поиск и соединение разом умеют не все адаптеры
        u8 p[25] = { 0x60, 0, 0x30, 0, 0, (u8)(a.kind == LE_RANDOM) };
        memcpy(p + 6, a.b, 6);
        p[12] = 0;
        wr16(p + 13, 0x18); wr16(p + 15, 0x28); wr16(p + 17, 0); wr16(p + 19, 300); wr16(p + 21, 0); wr16(p + 23, 0);
        cmd(LE_CREATE, p, 25);
    } else {
        u8 p[13] = {};
        memcpy(p, a.b, 6);
        wr16(p + 6, 0xCC18); p[8] = 1; p[12] = 1;
        for (int i = 0; i < nFound_; ++i) if (same(found_[i].a, a)) { p[8] = found_[i].repeat; wr16(p + 10, found_[i].clock | 0x8000u); }
        cmd(CREATE_CONN, p, 13);
    }
    if (ev_) ev_->changed();
}

void Host::onConnected(const u8* p, int n, bool le) {
    Addr a;
    if (le) { a.kind = (p[4] & 1) ? LE_RANDOM : LE_PUBLIC; memcpy(a.b, p + 5, 6); } else memcpy(a.b, p + 3, 6);
    (void)n;
    if (le) dialing_ = false;
    Link* l = linkBy(a);
    if (p[0]) {
        if (le && !l) for (Link& x : links_) if (x.used && x.a.le() && x.step == Step::CONNECTING) l = &x;
        if (l && l->step == Step::CONNECTING) { if (l->byUser) fail(*l, reasonText(p[0])); else drop(*l); }
        background();
        return;
    }
    const u16 h = (u16)(rd16(p + 1) & 0xFFF);
    if (!le && p[9] != 1) return;                                          // голосовой канал
    if (!l || (le && p[3])) { u8 d[3]; wr16(d, h); d[2] = 0x13; cmd(DISCONNECT, d, 3); if (l) drop(*l); return; }
    l->handle = h; l->step = Step::SECURING; l->since = now_;
    if (le) {
        if (l->bond >= 0) { const Bond& b = bonds_[l->bond]; leEncrypt(*l, b.key, b.rand, b.ediv); }
        else if (l->byUser) smpStart(*l);
        else hangUp(*l);
        background();
    } else {
        u8 d[2]; wr16(d, h);
        cmd(AUTH, d, 2);
        if (!l->name[0]) { u8 r[10] = {}; memcpy(r, a.b, 6); r[6] = 1; cmd(REMOTE_NAME, r, 10); }
    }
    if (ev_) ev_->changed();
}

void Host::onDisconnected(u16 handle, u8 reason) {
    Link* l = linkBy(handle);
    if (!l) return;
    if (l->byUser && l->step != Step::READY && !error_[0]) copyText(error_, reasonText(reason == 0x13 ? 0x18 : reason), sizeof(error_));
    const int b = l->bond;
    // Связь пропала сама - зовём обратно. Попрощались - ждём, пока попросят.
    const bool lost = reason == 0x08 || reason == 0x22;
    drop(*l);
    if (b >= 0 && lost) later(b, true);
    background();
}

// Телефоны и наушники сами возвращаются не всегда. Зовём их при запуске и после потери связи,
// каждый раз реже: вызов занимает эфир на несколько секунд.
void Host::later(int b, bool lost) {
    const Bond& x = bonds_[b];
    redialAt_[b] = 0;
    if (!x.used || x.a.le() || (x.what() != What::PHONE && x.what() != What::AUDIO)) return;
    if (lost) tries_[b] = 0;
    static const u32 WAIT[] = { 2, 10, 30, 120, 300 };
    if (tries_[b] < 24) redialAt_[b] = now_ + WAIT[tries_[b] < 4 ? tries_[b] : 4] * 1000ull;
}
void Host::redial() {
    if (!ready_ || search_ || dialing_ || !up_) return;
    for (const Link& l : links_) if (l.used && l.step != Step::READY) return;
    for (int i = 0; i < MAX_BONDS; ++i) {
        if (!redialAt_[i] || now_ < redialAt_[i]) continue;
        ++tries_[i];
        later(i, false);
        if (!linkBy(bonds_[i].a)) { dial(bonds_[i].a, false); return; }
        tries_[i] = 0; redialAt_[i] = 0;
    }
}
void Host::setBondNet(int b, bool on) {
    if (b < 0 || b >= MAX_BONDS || !bonds_[b].used || bonds_[b].net == on) return;
    bonds_[b].net = on;
    if (ev_) ev_->bondsChanged();
}
void Host::setBondSms(int b, bool on) {
    if (b < 0 || b >= MAX_BONDS || !bonds_[b].used || bonds_[b].sms == on) return;
    bonds_[b].sms = on;
    if (ev_) ev_->bondsChanged();
}

void Host::drop(Link& l) {
    (l.a.le() && !leShared_ ? leFree_ : aclFree_) += l.inFlight;
    if (l.a.le() && l.step == Step::CONNECTING) dialing_ = false;
    const bool up = l.hidUp;
    const int i = index(l);
    if (ask_.kind != Ask::NONE && same(ask_.a, l.a)) ask_ = Question();
    if (l.asked && up_) up_->down(i);
    for (Channel& c : l.ch) c = Channel();
    l.used = false; l.hidUp = false; l.asked = false; l.handle = 0xFFFF;
    if (up && ev_) ev_->hidClosed(i);
    if (ev_) ev_->changed();
}

void Host::hangUp(Link& l, u8 reason) {
    if (l.handle == 0xFFFF) {
        if (l.a.le()) cmd(LE_CANCEL); else cmd(CANCEL_CONN, l.a.b, 6);
        drop(l);
        return;
    }
    u8 d[3]; wr16(d, l.handle); d[2] = reason;
    cmd(DISCONNECT, d, 3);
}

void Host::fail(Link& l, const char* why) {
    copyText(error_, why, sizeof(error_));
    Text t; t.s(l.name[0] ? l.name : "устройство").s(": ").s(why); say(t.b);
    if (l.handle == 0xFFFF) drop(l); else hangUp(l, 0x05);
}

// --- ключи ---------------------------------------------------------------

void Host::setAsk(Ask k, const Addr& a, u32 digits) {
    ask_.kind = k; ask_.a = a; ask_.digits = digits;
    if (Link* l = k == Ask::NONE ? nullptr : linkBy(a)) l->step = Step::ASKING;
    if (ev_) ev_->changed();
}

void Host::onSecurity(u8 code, const u8* p, int n) {
    if (code == 0x06 || code == 0x08 || code == 0x30) {
        if (n < 3) return;
        Link* l = linkBy((u16)(rd16(p + 1) & 0xFFF));
        if (!l) return;
        if (p[0]) {
            if (p[0] == 0x23 || p[0] == 0x2A) return;                       // вторая сторона начала то же самое
            if (l->a.le() || l->byUser) fail(*l, reasonText(p[0])); else hangUp(*l, 0x05);
            return;
        }
        if (code == 0x06) {
            if (l->encrypted) return;
            u8 d[3]; wr16(d, l->handle); d[2] = 1;
            cmd(ENCRYPT, d, 3);
        } else if (code == 0x08 && n >= 4) {
            if (!p[3]) { l->encrypted = false; hangUp(*l, 0x05); return; }  // без шифра не работаем
            if (l->a.le()) onEncrypted(*l, true);
            else { u8 d[2]; wr16(d, l->handle); cmd(KEY_SIZE, d, 2); }
        }
        return;
    }
    if (code == 0x36) { if (n >= 7) { Addr a; memcpy(a.b, p + 1, 6); if (ask_.kind != Ask::NONE && same(ask_.a, a)) setAsk(Ask::NONE, a, 0); } return; }
    if (n < 6) return;
    Addr a; memcpy(a.b, p, 6);
    Link* l = linkBy(a);
    u8 r[24] = {};
    memcpy(r, p, 6);
    // Сопряжение начинает только человек за компьютером: чужое устройство само ключ не получит.
    const bool may = l && l->byUser;
    const int b = bondOf(a);
    switch (code) {
        case 0x17:
            if (b >= 0) { memcpy(r + 6, bonds_[b].key, 16); cmd(KEY_REPLY, r, 22); } else cmd(KEY_NO, r, 6);
            break;
        case 0x16:
            if (!may) { cmd(PIN_NO, r, 6); break; }
            if (Bond t; t.a = a, t.cls = l->cls, t.what() == What::KEYBOARD) {
                u8 rnd[4]; io_.random(rnd, 4);
                u32 v = rd32(rnd) % 1000000u;
                setAsk(Ask::SHOW, a, v);
                r[6] = 6;
                for (int i = 12; i > 6; --i) { r[i] = (u8)('0' + v % 10); v /= 10; }
            } else { r[6] = 4; memcpy(r + 7, "0000", 4); }                  // гарнитуры старше 2.1
            cmd(PIN_REPLY, r, 23);
            break;
        case 0x18:
            if (!may || n < 23 || p[22] == 3) break;                        // 3 - отладочный ключ, он всем известен
            {
                const int k = keepBond(*l, a);
                if (k < 0) { fail(*l, "Список устройств полон, уберите лишнее"); break; }
                memcpy(bonds_[k].key, p + 6, 16); bonds_[k].keyType = p[22];
                l->bond = k; l->fresh = true;
                if (ev_) ev_->bondsChanged();
            }
            break;
        case 0x31:
            if (!may) { r[6] = 0x18; cmd(IO_NO, r, 7); break; }
            r[6] = 1; r[7] = 0; r[8] = 5;                                   // экран и "да или нет", с проверкой цифр
            cmd(IO_REPLY, r, 9);
            break;
        case 0x32: if (l && n >= 7) l->peerNoIo = p[6] == 3; break;
        case 0x33:
            if (!may) cmd(CONFIRM_NO, r, 6);
            else if (l->peerNoIo) cmd(CONFIRM_YES, r, 6);
            else if (n >= 10) setAsk(Ask::CONFIRM, a, rd32(p + 6));
            break;
        case 0x34: if (may) setAsk(Ask::ENTER, a, 0); else cmd(PASSKEY_NO, r, 6); break;
        case 0x3B: if (may && n >= 10) setAsk(Ask::SHOW, a, rd32(p + 6)); break;
        default: break;
    }
}

void Host::answer(bool yes, u32 digits) {
    const Question q = ask_;
    if (q.kind == Ask::NONE) return;
    Link* l = linkBy(q.a);
    ask_ = Question();
    if (!l) { if (ev_) ev_->changed(); return; }
    l->step = Step::SECURING; l->since = now_;
    if (q.kind == Ask::SHOW) { if (!yes) fail(*l, "Сопряжение отменено"); return; }
    if (l->a.le()) { smpAnswer(*l, yes, digits); return; }
    u8 r[10]; memcpy(r, q.a.b, 6); wr32(r + 6, digits);
    if (q.kind == Ask::CONFIRM) cmd(yes ? CONFIRM_YES : CONFIRM_NO, r, 6);
    else cmd(yes ? PASSKEY_REPLY : PASSKEY_NO, r, yes ? 10 : 6);
    if (ev_) ev_->changed();
}

void Host::leEncrypt(Link& l, const u8 key[16], const u8 rand[8], u16 ediv) {
    u8 d[28]; wr16(d, l.handle); memcpy(d + 2, rand, 8); wr16(d + 10, ediv); memcpy(d + 12, key, 16);
    cmd(LE_ENCRYPT, d, 28);
}

void Host::onEncrypted(Link& l, bool on) {
    if (l.encrypted) return;
    l.encrypted = on;
    l.step = Step::OPENING; l.since = now_;
    if (ask_.kind != Ask::NONE && same(ask_.a, l.a)) setAsk(Ask::NONE, l.a, 0);
    if (l.a.le()) { if (l.smp.step && l.smp.waitKeys) return; if (l.smp.step) smpDone(l); else gattStart(l); return; }
    // Не ввод - ждать, что устройство само откроет канал клавиш, незачем.
    if (!l.incoming || ((l.cls >> 8) & 0x1F) != 5) startProfiles(l);
    releaseHeld(l);
    if (ev_) ev_->changed();
}

// --- список знакомых -----------------------------------------------------

int Host::bondOf(const Addr& a) const {
    for (int i = 0; i < MAX_BONDS; ++i) {
        if (!bonds_[i].used) continue;
        if (same(bonds_[i].a, a)) return i;
        if (a.kind == LE_RANDOM && bonds_[i].hasIrk && resolves(bonds_[i].irk, a.b)) return i;
    }
    return -1;
}

int Host::keepBond(Link& l, const Addr& a) {
    int k = bondOf(a);
    for (int i = 0; k < 0 && i < MAX_BONDS; ++i) if (!bonds_[i].used) k = i;
    if (k < 0) return -1;
    // Заново сопряжённое устройство помнит, что ему разрешали, но сообщения видит только тот, кто сопрягал.
    const bool net = bonds_[k].used && bonds_[k].net, sms = bonds_[k].used && bonds_[k].sms && bonds_[k].owner == owner_;
    bonds_[k] = Bond();
    bonds_[k].net = net; bonds_[k].sms = sms; bonds_[k].owner = owner_;
    bonds_[k].used = true; bonds_[k].a = a; bonds_[k].cls = l.cls;
    copyText(bonds_[k].name, l.name, NAME);
    return k;
}

void Host::loadBond(const Bond& b) { for (Bond& x : bonds_) if (!x.used) { x = b; x.used = true; return; } }

void Host::search(bool on) {
    if (!ready_ || on == search_) { if (on) searchEnd_ = now_ + SEARCH_MS; return; }
    search_ = on; searchEnd_ = now_ + SEARCH_MS;
    if (on) { nFound_ = 0; error_[0] = 0; }
    else if (inquiry_) cmd(INQUIRY_CANCEL);
    if (!on) inquiry_ = false;
    background();
    tick(now_);
    if (ev_) ev_->changed();
}

void Host::connect(const Addr& a) {
    if (!ready_) return;
    error_[0] = 0;
    search(false);
    dial(a, true);
}
void Host::disconnect(const Addr& a) {
    if (const int b = bondOf(a); b >= 0) redialAt_[b] = 0;
    if (Link* l = linkBy(a)) hangUp(*l);
}
void Host::forget(const Addr& a) {
    const int b = bondOf(a);
    if (Link* l = linkBy(a)) hangUp(*l);
    if (b < 0) return;
    for (Link& l : links_) if (l.bond == b) l.bond = -1;
    bonds_[b] = Bond(); redialAt_[b] = 0;
    if (ev_) { ev_->bondsChanged(); ev_->changed(); }
}
Step Host::step(const Addr& a) const { const Link* l = linkBy(a); return l ? l->step : Step::DOWN; }

// --- время ---------------------------------------------------------------

void Host::scanLe(bool on, bool active) {
    if (scanning_) { const u8 off[2] = {}; cmd(LE_SCAN, off, 2); scanning_ = false; }
    if (!on) return;
    u8 p[7] = { active };
    wr16(p + 1, active ? 0x60 : 0x120); wr16(p + 3, 0x30);                 // в фоне слушаем шестую часть времени
    cmd(LE_SCAN_PARAMS, p, 7);
    const u8 go[2] = { 1, 0 };
    cmd(LE_SCAN, go, 2);
    scanning_ = true; scanActive_ = active;
}

void Host::background() {
    if (!ready_ || !leOk_) return;
    bool want = search_;
    for (int i = 0; i < MAX_BONDS && !want; ++i) {
        if (!bonds_[i].used || !bonds_[i].a.le()) continue;
        bool up = false;
        for (Link& l : links_) up |= l.used && l.bond == i;
        want = !up;
    }
    if (dialing_) want = false;
    if (want != scanning_ || (want && scanActive_ != search_)) scanLe(want, search_);
}

void Host::tick(u64 now) {
    now_ = now;
    if (!on_) return;
    if (cWait_ && now_ - cSince_ > CMD_MS) {
        Text t; t.s("на команду ").hex(cWait_, 4).s(" нет ответа"); say(t.b);
        const u16 op = cWait_;
        cWait_ = 0; cCredit_ = 1;
        commandFailed(op, 0x1F);
    }
    if (search_ && now_ > searchEnd_) search(false);
    if (search_ && !inquiry_) {
        // Сначала имена тех, кто не назвался сам, потом новый круг поиска.
        Found* f = nullptr;
        for (int i = 0; i < nFound_ && !f; ++i) if (!found_[i].a.le() && !found_[i].name[0] && !found_[i].asked) f = &found_[i];
        if (f) { f->asked = true; u8 r[10] = {}; memcpy(r, f->a.b, 6); r[6] = f->repeat; wr16(r + 8, f->clock | 0x8000u); cmd(REMOTE_NAME, r, 10); }
        const u8 q[5] = { 0x33, 0x8B, 0x9E, 6, 0 };
        if (!f) { inquiry_ = true; cmd(INQUIRY, q, 5); }
    }
    for (Link& l : links_) {
        if (!l.used || l.step == Step::READY) continue;
        const u64 age = now_ - l.since;
        if (l.a.le() && l.step == Step::CONNECTING && age > LE_DIAL_MS) { if (l.byUser) copyText(error_, reasonText(0x04), sizeof(error_)); hangUp(l); background(); }
        else if (l.incoming && l.encrypted && l.step == Step::OPENING && age > NO_PROFILE_MS && !byPsm(l, 0x11, false)) { l.incoming = false; startProfiles(l); }
        else if (l.step != Step::ASKING && age > STEP_MS) { l.since = now_; fail(l, "Устройство замолчало"); }
    }
    redial();
    pump();
}
}
