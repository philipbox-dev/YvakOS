// ЫвакОС - Bluetooth LE: сопряжение (SMP). Мы всегда начинаем первыми.
#include "host.hpp"
#include "crypt.hpp"
#include "wire.hpp"

namespace yvak::net::bt {
namespace {
constexpr u16 CID = 6;
constexpr u8 REQUEST = 1, RESPONSE = 2, CONFIRM = 3, RANDOM = 4, FAILED = 5, ENC_INFO = 6, MASTER_ID = 7, ID_INFO = 8, ID_ADDR = 9, PUBLIC_KEY = 0x0C, DH_CHECK = 0x0D;
constexpr u8 M_NONE = 0, M_COMPARE = 1, M_SHOW = 2, M_ENTER = 3;
constexpr u8 KEY_ENC = 1, KEY_ID = 2;
constexpr int ROUNDS = 20;
enum : u8 { IDLE, ASKED, KEYS, CONFIRMS, CHECK, WAIT_ENC };

u8 bitOf(const Smp& s) { return (u8)(0x80 | ((s.passkey >> s.round) & 1)); }
bool equal(const u8* a, const u8* b, int n) { u8 d = 0; for (int i = 0; i < n; ++i) d |= (u8)(a[i] ^ b[i]); return !d; }
}

void Host::smpStart(Link& l) {
    l.smp = Smp();
    static const u8 REQ[7] = { REQUEST, 4, 0, 0x0D, 16, 0, KEY_ENC | KEY_ID };   // экран и клавиатура, запомнить, проверка, P-256
    memcpy(l.smp.preq, REQ, 7);
    l.smp.step = ASKED;
    send(l, CID, REQ, 7);
}

void Host::smpFail(Link& l, u8 reason, const char* why) {
    const u8 r[2] = { FAILED, reason };
    send(l, CID, r, 2);
    l.smp.step = IDLE;
    fail(l, why);
}

// Способ проверки зависит от того, что есть у устройства: экран, кнопки или ничего.
void Host::smpMethod(Link& l) {
    Smp& s = l.smp;
    switch (s.pres[1]) {
        case 0: s.method = M_ENTER; break;
        case 1: s.method = s.sc ? M_COMPARE : M_ENTER; break;
        case 2: s.method = M_SHOW; break;
        case 4: s.method = s.sc ? M_COMPARE : M_SHOW; break;
        default: s.method = M_NONE; break;
    }
    if (s.method == M_SHOW) {
        u8 r[4]; io_.random(r, 4);
        s.passkey = rd32(r) % 1000000u;
        setAsk(Ask::SHOW, l.a, s.passkey);
    }
    if (s.method == M_ENTER) { s.needEnter = true; setAsk(Ask::ENTER, l.a, 0); }
}

void Host::smpConfirm(Link& l) {
    Smp& s = l.smp;
    if (s.needEnter) return;
    u8 m[17] = { CONFIRM };
    io_.random(s.mine, 16);
    if (s.sc) f4(s.x, s.px, s.mine, bitOf(s), m + 1);
    else {
        memset(s.tk, 0, 16); wr32(s.tk, s.passkey);
        c1(s.tk, s.mine, s.preq, s.pres, 0, me_, l.a.kind == LE_RANDOM, l.a.b, m + 1);
    }
    send(l, CID, m, 17);
}

void Host::smpDhCheck(Link& l) {
    Smp& s = l.smp;
    const u8 rt = l.a.kind == LE_RANDOM;
    f5(s.dh, s.mine, s.theirs, 0, me_, rt, l.a.b, s.mac, s.ltk);
    u8 r[16] = {}, m[17] = { DH_CHECK };
    if (s.method >= M_SHOW) wr32(r, s.passkey);
    f6(s.mac, s.mine, s.theirs, r, s.preq + 1, 0, me_, rt, l.a.b, m + 1);
    s.step = CHECK;
    send(l, CID, m, 17);
}

void Host::smpAnswer(Link& l, bool yes, u32 digits) {
    Smp& s = l.smp;
    if (!yes) { smpFail(l, s.method == M_ENTER ? 1 : 0x0C, "Сопряжение отменено"); return; }
    if (s.method == M_COMPARE) { smpDhCheck(l); return; }
    if (s.method != M_ENTER) return;
    s.passkey = digits; s.needEnter = false;
    if (s.step != CONFIRMS) return;                          // ключи ещё едут, продолжим по приходу
    smpConfirm(l);
}

void Host::onSmp(Link& l, const u8* p, int n) {
    Smp& s = l.smp;
    if (n < 1) return;
    static const u8 LEN[14] = { 0, 7, 7, 17, 17, 2, 17, 11, 17, 8, 17, 2, 65, 17 };
    if (p[0] < 14 && n < LEN[p[0]]) return;
    static const u8 NONE8[8] = {};
    if (p[0] == FAILED) {
        if (s.step) { s.step = IDLE; fail(l, p[1] == 4 ? "Цифры не совпали" : "Устройство отказалось сопрягаться"); }
        return;
    }
    if (p[0] == REQUEST) { const u8 r[2] = { FAILED, 5 }; send(l, CID, r, 2); return; }
    if (!s.step) return;
    switch (p[0]) {
        case RESPONSE:
            if (s.step != ASKED) return;
            memcpy(s.pres, p, 7);
            s.sc = p[3] & 8;
            if (p[4] < 7 || (s.sc && p[4] != 16)) { smpFail(l, 6, "Слишком короткий ключ шифрования, связь небезопасна"); return; }
            smpMethod(l);
            if (!s.sc) { s.step = CONFIRMS; smpConfirm(l); return; }
            io_.random(s.secret, 32);
            if (!p256Pair(s.secret, s.x, s.y)) { smpFail(l, 8, "Ключ не создался"); return; }
            {
                u8 m[65] = { PUBLIC_KEY };
                memcpy(m + 1, s.x, 32); memcpy(m + 33, s.y, 32);
                s.step = KEYS;
                send(l, CID, m, 65);
            }
            return;
        case PUBLIC_KEY:
            if (s.step != KEYS) return;
            memcpy(s.px, p + 1, 32); memcpy(s.py, p + 33, 32);
            // Свой же ключ в ответ или точка не на кривой - подделка.
            if (equal(s.px, s.x, 32) || !p256Shared(s.secret, s.px, s.py, s.dh)) { smpFail(l, 8, "Устройство прислало негодный ключ"); return; }
            s.step = CONFIRMS;
            if (s.method >= M_SHOW) smpConfirm(l); else io_.random(s.mine, 16);
            return;
        case CONFIRM: {
            if (s.step != CONFIRMS || s.gotConfirm) return;
            memcpy(s.confirm, p + 1, 16); s.gotConfirm = true;
            u8 m[17] = { RANDOM }; memcpy(m + 1, s.mine, 16);
            send(l, CID, m, 17);
            return;
        }
        case RANDOM: {
            if (s.step != CONFIRMS || !s.gotConfirm) return;
            s.gotConfirm = false;
            memcpy(s.theirs, p + 1, 16);
            u8 c[16];
            if (s.sc) f4(s.px, s.x, s.theirs, s.method >= M_SHOW ? bitOf(s) : 0, c);
            else c1(s.tk, s.theirs, s.preq, s.pres, 0, me_, l.a.kind == LE_RANDOM, l.a.b, c);
            if (!equal(c, s.confirm, 16)) { smpFail(l, 4, "Цифры не совпали"); return; }
            if (!s.sc) {
                u8 stk[16];
                s1(s.tk, s.theirs, s.mine, stk);
                for (int i = s.pres[4]; i < 16; ++i) stk[i] = 0;
                s.waitKeys = s.pres[6] & (KEY_ENC | KEY_ID); s.step = WAIT_ENC;
                leEncrypt(l, stk, NONE8, 0);
            } else if (s.method >= M_SHOW && ++s.round < ROUNDS) smpConfirm(l);
            else if (s.method == M_COMPARE) setAsk(Ask::CONFIRM, l.a, g2(s.x, s.px, s.mine, s.theirs));
            else smpDhCheck(l);
            return;
        }
        case DH_CHECK: {
            if (s.step != CHECK) return;
            u8 r[16] = {}, c[16];
            if (s.method >= M_SHOW) wr32(r, s.passkey);
            f6(s.mac, s.theirs, s.mine, r, s.pres + 1, l.a.kind == LE_RANDOM, l.a.b, 0, me_, c);
            if (!equal(c, p + 1, 16)) { smpFail(l, 0x0B, "Проверка ключа не сошлась"); return; }
            s.waitKeys = s.pres[6] & KEY_ID; s.step = WAIT_ENC;
            leEncrypt(l, s.ltk, NONE8, 0);
            return;
        }
        default: break;
    }
    // Дальше ключи на будущее: только по шифрованной связи.
    if (s.step != WAIT_ENC || !l.encrypted || !s.waitKeys) return;
    if (p[0] == ENC_INFO && !s.sc) memcpy(s.ltk, p + 1, 16);
    else if (p[0] == MASTER_ID && !s.sc) { memcpy(s.preq, p + 1, 2); memcpy(s.theirs, p + 3, 8); s.waitKeys &= (u8)~KEY_ENC; }
    else if (p[0] == ID_INFO) memcpy(s.mine, p + 1, 16);
    else if (p[0] == ID_ADDR) { s.mac[0] = p[1]; memcpy(s.mac + 1, p + 2, 6); s.accepted = true; s.waitKeys &= (u8)~KEY_ID; }
    if (!s.waitKeys) smpDone(l);
}

// Связь зашифрована, ключи пришли. preq[0..1] - ediv, theirs - rand, mine - IRK, mac - постоянный адрес.
void Host::smpDone(Link& l) {
    Smp& s = l.smp;
    const bool keep = (s.pres[3] & 3) && (s.sc || (s.pres[6] & KEY_ENC));
    if (keep) {
        Addr id = l.a;
        // Меняющийся адрес заменяем постоянным. Если устройство и так пришло с постоянным, верим ему:
        // с ним оно и вернётся, даже когда называет другой.
        const bool changing = id.kind == LE_RANDOM && (id.b[5] >> 6) != 3;
        if (s.accepted && changing) { id.kind = s.mac[0] ? LE_RANDOM : LE_PUBLIC; memcpy(id.b, s.mac + 1, 6); }
        const int k = keepBond(l, id);
        if (k < 0) { s.step = IDLE; fail(l, "Список устройств полон, уберите лишнее"); return; }
        Bond& b = bonds_[k];
        memcpy(b.key, s.ltk, 16);
        if (!s.sc) { b.ediv = rd16(s.preq); memcpy(b.rand, s.theirs, 8); }
        if (s.accepted) { memcpy(b.irk, s.mine, 16); b.hasIrk = true; }
        l.bond = k; l.fresh = true;
        if (ev_) ev_->bondsChanged();
    }
    memset(static_cast<void*>(&s), 0, sizeof(s));
    gattStart(l);
}
}
