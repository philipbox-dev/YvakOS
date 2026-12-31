// ЫвакОС - SSH: транспорт (см. transport.hpp).
#include "transport.hpp"

namespace yvak::net::ssh {
namespace {
constexpr const char* VERSION = "SSH-2.0-YvakSSH_1.0";
constexpr const char* HYBRID = "mlkem768x25519-sha256";
constexpr const char* KEX = "mlkem768x25519-sha256,curve25519-sha256,curve25519-sha256@libssh.org";
constexpr const char* STRICT_C = "kex-strict-c-v00@openssh.com";
constexpr const char* STRICT_S = "kex-strict-s-v00@openssh.com";
constexpr int VERSION_MAX = 255, PREAMBLE_MAX = 8192;

Span span(const char* s) { return { reinterpret_cast<const u8*>(s), len(s) }; }

// Первое имя клиента, которое есть у сервера.
Span choose(Span client, Span server) {
    for (u64 at = 0; at < client.n;) {
        u64 e = at;
        while (e < client.n && client.p[e] != ',') ++e;
        Span one{ client.p + at, e - at };
        if (inList(server, one)) return one;
        at = e + 1;
    }
    return {};
}
Span firstOf(Span l) { u64 e = 0; while (e < l.n && l.p[e] != ',') ++e; return { l.p, e }; }
bool equal(Span a, Span b) { return a.n == b.n && (!a.n || !__builtin_memcmp(a.p, b.p, a.n)); }
Cipher cipherOf(Span s) {
    return s.is("chacha20-poly1305@openssh.com") ? Cipher::CHACHA : s.is("aes256-ctr") ? Cipher::AES256
         : s.is("aes128-ctr") ? Cipher::AES128 : Cipher::NONE;
}

struct Lists { Span kex, host, enc[2], mac[2], comp[2]; bool follows; };
bool lists(Reader r, Lists& l) {
    r.take(16);
    l.kex = r.str(); l.host = r.str();
    for (Span& s : l.enc) s = r.str();
    for (Span& s : l.mac) s = r.str();
    for (Span& s : l.comp) s = r.str();
    r.str(); r.str();
    l.follows = r.flag();
    r.num();
    return r.ok;
}
}

Transport::~Transport() { wipe(dh_, sizeof(dh_)); wipe(session_, sizeof(session_)); }

void Transport::start() { out.text(VERSION); out.text("\r\n"); }

void Transport::fail(const char* why) {
    if (!error_[0]) scopy(error_, why, sizeof(error_));
    dead_ = true;
}
void Transport::disconnect(u32 code, const char* why) {
    if (dead_) return;
    Buf b;
    b.byte(M_DISCONNECT); b.num(code); b.str(why); b.str("");
    if (gotVer_) emit(b.p(), b.size());
    fail(why);
}

// Пакет на провод: длина, набивка, данные, метка.
void Transport::emit(const u8* p, u64 n) {
    int block = send_.block();
    u64 aligned = n + 1 + (send_.lengthOutside() ? 0 : 4);
    int pad = block - (int)(aligned % (u64)block);
    if (pad < 4) pad += block;
    u64 body = 1 + n + (u64)pad;
    u8* t = out.room(4 + body + (u64)send_.tag());
    if (!t) { fail("не хватило памяти"); return; }
    be32(t, (u32)body);
    t[4] = (u8)pad;
    copy(t + 5, p, n);
    randomBytes(t + 5 + n, pad);
    send_.seal(t, body);
    out.n += 4 + body + (u64)(t ? (send_.tag()) : 0);
}

void Transport::send(const Buf& b) {
    if (dead_) return;
    if (b.bad) { fail("не хватило памяти"); return; }
    // Пока меняются ключи, обычные пакеты ждут (RFC 4253, 7.1).
    if (sentInit_ && !sentKeys_) { queue_.str(b); if (queue_.bad) fail("не хватило памяти"); return; }
    emit(b.p(), b.size());
    if (ready_ && !sentInit_ && (send_.bytes > rekeyAfter || recv_.bytes > rekeyAfter || send_.packets > REKEY_PACKETS || recv_.packets > REKEY_PACKETS)) sendInit();
}
void Transport::flushQueue() {
    while (queue_.size() >= 4 && !dead_) {
        u32 n = rd32(queue_.p());
        emit(queue_.p() + 4, n);
        queue_.drop(4 + (u64)n);
    }
    queue_.clear();
}

void Transport::sendInit() {
    myInit_.clear();
    Buf& b = myInit_;
    b.byte(M_KEXINIT);
    u8 cookie[16];
    randomBytes(cookie, 16);
    b.put(cookie, 16);
    char kex[200];
    scopy(kex, KEX, sizeof(kex));
    if (first_) {
        if (!server_) scat(kex, ",ext-info-c", sizeof(kex));
        scat(kex, ",", sizeof(kex));
        scat(kex, server_ ? STRICT_S : STRICT_C, sizeof(kex));
    }
    b.str(kex);
    b.str(server_ ? "ssh-ed25519" : hostAlgs());
    b.str(CIPHERS); b.str(CIPHERS);
    b.str(MACS); b.str(MACS);
    b.str("none"); b.str("none");
    b.str(""); b.str("");
    b.flag(false); b.num(0);
    if (b.bad) { fail("не хватило памяти"); return; }
    emit(b.p(), b.size());
    sentInit_ = true;
    sentKeys_ = false;
}
void Transport::rekey() { if (ready_ && !sentInit_ && !dead_) sendInit(); }

bool Transport::version() {
    const u8* p = in_.p();
    u64 n = in_.size(), e = 0;
    while (e < n && p[e] != '\n') ++e;
    if (e == n) {
        if (n > PREAMBLE_MAX) fail("собеседник не говорит по SSH");
        return false;
    }
    u64 k = e;
    if (k && p[k - 1] == '\r') --k;
    bool ssh = k >= 4 && !__builtin_memcmp(p, "SSH-", 4);
    if (!ssh) {
        // До своей версии сервер вправе прислать несколько строк текста.
        preamble_ += (int)e + 1;
        in_.drop(e + 1);
        if (server_ || preamble_ > PREAMBLE_MAX) fail("собеседник не говорит по SSH");
        return !dead_;
    }
    if (k > VERSION_MAX) { fail("слишком длинная строка версии"); return false; }
    copy(peerVer_, p, k);
    peerVer_[k] = 0;
    for (u64 i = 0; i < k; ++i) if (peerVer_[i] < 32 || peerVer_[i] > 126) { fail("непонятная строка версии"); return false; }
    if (__builtin_memcmp(peerVer_, "SSH-2.0-", 8) && __builtin_memcmp(peerVer_, "SSH-1.99", 8)) { fail("сервер знает только старый SSH 1, он небезопасен"); return false; }
    in_.drop(e + 1);
    gotVer_ = true;
    sendInit();
    return !dead_;
}

bool Transport::packet() {
    u64 have = in_.size();
    if (!headDone_) {
        if (have < (u64)recv_.headBytes()) return false;
        plen_ = recv_.length(in_.p());
        headDone_ = true;
        u32 whole = plen_ + (recv_.lengthOutside() ? 0 : 4);
        if (plen_ < 5 || plen_ > PACKET_MAX || whole % (u32)recv_.block()) { fail("испорченный пакет"); return false; }
        if (4 + plen_ < (u32)recv_.headBytes()) { fail("испорченный пакет"); return false; }
    }
    u64 need = 4 + (u64)plen_ + (u64)recv_.tag();
    if (have < need) return false;
    u8* p = in_.p();
    if (!recv_.open(p, plen_)) { fail("пакет не прошёл проверку: данные испорчены по дороге"); return false; }
    headDone_ = false;
    u8 pad = p[4];
    if (pad < 4 || (u32)pad + 2 > plen_) { fail("испорченный пакет"); return false; }
    Span whole{ p + 5, (u64)plen_ - pad - 1 };
    Reader r(whole);
    u8 type = r.byte();
    handle(type, r, whole);
    in_.drop(need);
    return !dead_;
}

bool Transport::feed(const void* d, u64 n) {
    if (dead_) return false;
    in_.put(d, n);
    if (in_.bad) fail("не хватило памяти");
    while (!dead_ && !gotVer_ && version()) {}
    while (!dead_ && gotVer_ && packet()) {}
    return !dead_;
}

void Transport::handle(u8 type, Reader r, Span whole) {
    if (type == M_DISCONNECT) {
        r.num();
        char why[160];
        Span s = r.str();
        if (s.n >= sizeof(why)) s.n = sizeof(why) - 1;
        if (!s.text(why, sizeof(why)) || !why[0]) scopy(why, "без объяснения", sizeof(why));
        for (char* c = why; *c; ++c) if ((u8)*c < 32 || *c == 127) *c = ' ';
        char t[200] = "другая сторона закрыла соединение: ";
        scat(t, why, sizeof(t));
        fail(t);
        return;
    }
    // Строгий порядок: в первом обмене ключами ничего постороннего быть не может.
    if (first_ && strict_ && type != M_KEXINIT && type != M_NEWKEYS && (type < 30 || type > 49)) { fail("лишний пакет во время обмена ключами"); return; }
    if (type == M_IGNORE || type == M_DEBUG || type == M_UNIMPLEMENTED) return;
    if (type == M_KEXINIT) { gotInit(r, whole); return; }
    if (gotInit_) {
        if (skipNext_ && type >= 30 && type <= 49) { skipNext_ = false; return; }
        if (type == M_KEX_INIT && server_ && !sentKeys_) { gotDhInit(r); return; }
        if (type == M_KEX_REPLY && !server_ && !sentKeys_) { gotDhReply(r); return; }
        if (type == M_NEWKEYS && sentKeys_) { newKeys(); return; }
        fail("неожиданный пакет во время обмена ключами");
        return;
    }
    if (!ready_ || (type >= 20 && type <= 49)) { fail("неожиданный пакет"); return; }
    onPacket(type, r, whole);
}

void Transport::gotInit(Reader r, Span whole) {
    if (gotInit_) { fail("неожиданный пакет во время обмена ключами"); return; }
    if (!sentInit_) sendInit();
    peerInit_.clear();
    peerInit_.put(whole.p, whole.n);
    if (dead_ || peerInit_.bad || myInit_.bad) { fail("не хватило памяти"); return; }
    (void)r;
    Lists mine, his;
    if (!lists(Reader(myInit_.p() + 1, myInit_.size() - 1), mine) || !lists(Reader(peerInit_.p() + 1, peerInit_.size() - 1), his)) { fail("испорченный пакет"); return; }
    const Lists& c = server_ ? his : mine;
    const Lists& s = server_ ? mine : his;
    if (first_) {
        strict_ = inList(his.kex, span(server_ ? STRICT_C : STRICT_S));
        peerExt_ = server_ && inList(his.kex, span("ext-info-c"));
        // При строгом порядке первым пакетом соединения должен быть именно KEXINIT.
        if (strict_ && recv_.seq != 1) { fail("лишний пакет во время обмена ключами"); return; }
    }
    Span kex = choose(c.kex, s.kex);
    hostAlg_ = choose(c.host, s.host);
    hybrid_ = kex.is(HYBRID);
    if (!inList(span(KEX), kex)) { fail("нет общего способа обмена ключами: у другой стороны слишком старый SSH"); return; }
    if (!hostAlg_.n) { fail("у сервера нет ключа понятного вида"); return; }
    for (int d = 0; d < 2; ++d) {                 // 0 - от клиента, 1 - от сервера
        Direction& to = (d == 0) == server_ ? nextRecv_ : nextSend_;
        Span enc = choose(c.enc[d], s.enc[d]);
        to.cipher = cipherOf(enc);
        if (to.cipher == Cipher::NONE) { fail("нет общего шифра: у другой стороны слишком старый SSH"); return; }
        if (to.cipher != Cipher::CHACHA) {
            Span mac = choose(c.mac[d], s.mac[d]);
            if (!mac.n) { fail("нет общей проверки целостности: у другой стороны слишком старый SSH"); return; }
            to.etm = mac.is("hmac-sha2-256-etm@openssh.com");
        }
        if (!choose(c.comp[d], s.comp[d]).is("none")) { fail("другая сторона требует сжатие"); return; }
    }
    skipNext_ = his.follows && (!equal(firstOf(mine.kex), firstOf(his.kex)) || !equal(firstOf(mine.host), firstOf(his.host)));
    gotInit_ = true;
    if (!server_) {
        randomBytes(dh_, 32);
        dhPublic(dhPub_, dh_);
        mine_.clear();
        if (hybrid_) {
            u8 seed[64], *pk = mine_.room(mlkem::PUBLIC);
            kem_.clear();
            u8* sk = kem_.room(mlkem::SECRET);
            if (!pk || !sk) { fail("не хватило памяти"); return; }
            randomBytes(seed, 64);
            mlkem::keypair(seed, pk, sk);
            mine_.n += mlkem::PUBLIC; kem_.n += mlkem::SECRET;
            wipe(seed, 64);
        }
        mine_.put(dhPub_, 32);
        Buf b;
        b.byte(M_KEX_INIT); b.str(mine_);
        if (b.bad || mine_.bad) { fail("не хватило памяти"); return; }
        emit(b.p(), b.size());
    }
}

// Хеш обмена и ключи обоих направлений.
void Transport::finish(Span hostKey, Span qc, Span qs, const u8* shared, u8 h[HASH]) {
    Buf b;
    const char* peer = peerVersion();
    b.str(server_ ? peer : VERSION);
    b.str(server_ ? VERSION : peer);
    b.str(server_ ? peerInit_ : myInit_);
    b.str(server_ ? myInit_ : peerInit_);
    b.str(hostKey.p, hostKey.n);
    b.str(qc.p, qc.n);
    b.str(qs.p, qs.n);
    if (hybrid_) b.str(shared, 32); else b.mpint(shared, 32);
    if (b.bad) { fail("не хватило памяти"); return; }
    sha256(b.p(), b.size(), h);
    if (first_) copy(session_, h, HASH);
    derive(server_ ? nextRecv_ : nextSend_, 'A', shared, h);
    derive(server_ ? nextSend_ : nextRecv_, 'B', shared, h);
}
void Transport::derive(Direction& d, char base, const u8* shared, const u8* h) {
    auto make = [&](char letter, u8* to, u64 n) {
        u8 t[HASH * 2];
        for (u64 at = 0; at < sizeof(t); at += HASH) {
            Buf b;
            if (hybrid_) b.str(shared, 32); else b.mpint(shared, 32);
            b.put(h, HASH);
            if (at) b.put(t, at); else { b.byte((u8)letter); b.put(session_, HASH); }
            if (b.bad) { fail("не хватило памяти"); return; }
            sha256(b.p(), b.size(), t + at);
        }
        copy(to, t, n);
        wipe(t, sizeof(t));
    };
    make(base, d.iv, 16);
    make((char)(base + 2), d.key, 64);
    make((char)(base + 4), d.mac, 32);
    d.bytes = d.packets = 0;
}

void Transport::gotDhInit(Reader r) {
    Span qc = r.str();
    const u8* sk = hostSecret();
    u64 pq = hybrid_ ? mlkem::PUBLIC : 0;
    if (!r.ok || qc.n != pq + 32 || !sk) { fail("испорченный обмен ключами"); return; }
    u8 shared[32], h[HASH], sig[64];
    randomBytes(dh_, 32);
    dhPublic(dhPub_, dh_);
    if (!dhShared(shared, dh_, qc.p + pq)) { fail("испорченный обмен ключами"); return; }
    mine_.clear();
    if (hybrid_) {
        u8 m[32], both[64], *ct = mine_.room(mlkem::CIPHER);
        randomBytes(m, 32);
        if (!ct || !mlkem::encapsulate(qc.p, m, ct, both)) { fail("испорченный обмен ключами"); return; }
        mine_.n += mlkem::CIPHER;
        copy(both + 32, shared, 32);
        sha256(both, 64, shared);
        wipe(both, 64); wipe(m, 32);
    }
    mine_.put(dhPub_, 32);
    Buf key, s, b;
    key.str("ssh-ed25519"); key.str(sk + 32, 32);
    finish({ key.p(), key.size() }, qc, { mine_.p(), mine_.size() }, shared, h);
    wipe(shared, 32); wipe(dh_, 32);
    if (dead_ || !edSign(sig, h, HASH, sk)) { fail("не хватило памяти"); return; }
    s.str("ssh-ed25519"); s.str(sig, 64);
    b.byte(M_KEX_REPLY); b.str(key); b.str(mine_); b.str(s);
    if (b.bad || s.bad || key.bad || mine_.bad) { fail("не хватило памяти"); return; }
    emit(b.p(), b.size());
    u8 nk = M_NEWKEYS;
    emit(&nk, 1);
    u32 seq = strict_ ? 0 : send_.seq;
    send_ = nextSend_;
    send_.seq = seq;
    sentKeys_ = true;
    if (!first_) flushQueue();                    // раньше всего, что пошлют дальше
}
void Transport::gotDhReply(Reader r) {
    Span key = r.str(), qs = r.str(), sig = r.str();
    u64 pq = hybrid_ ? mlkem::CIPHER : 0;
    if (!r.ok || r.n || qs.n != pq + 32) { fail("испорченный обмен ключами"); return; }
    u8 shared[32], h[HASH];
    if (!dhShared(shared, dh_, qs.p + pq)) { fail("испорченный обмен ключами"); return; }
    if (hybrid_) {
        u8 both[64];
        mlkem::decapsulate(kem_.p(), qs.p, both);
        copy(both + 32, shared, 32);
        sha256(both, 64, shared);
        wipe(both, 64);
        kem_.free();
    }
    finish(key, { mine_.p(), mine_.size() }, qs, shared, h);
    wipe(shared, 32); wipe(dh_, 32);
    if (dead_) return;
    if (!verify(key, hostAlg_, sig, h, HASH)) { fail("сервер не смог доказать, что ключ его"); return; }
    if (first_) {
        if (!trustHost(key)) { if (!dead_) disconnect(9, "ключ сервера не принят"); return; }
        hostKey_.clear();
        hostKey_.put(key.p, key.n);
    } else if (hostKey_.size() != key.n || !same(hostKey_.p(), key.p, key.n)) { fail("сервер сменил ключ посреди разговора"); return; }
    u8 nk = M_NEWKEYS;
    emit(&nk, 1);
    u32 seq = strict_ ? 0 : send_.seq;
    send_ = nextSend_;
    send_.seq = seq;
    sentKeys_ = true;
    if (!first_) flushQueue();                    // раньше всего, что пошлют дальше
}

void Transport::newKeys() {
    u32 seq = strict_ ? 0 : recv_.seq;
    recv_ = nextRecv_;
    recv_.seq = seq;
    wipe(nextRecv_.key, 64); wipe(nextRecv_.mac, 32);
    wipe(nextSend_.key, 64); wipe(nextSend_.mac, 32);
    bool was = first_;
    first_ = false;
    sentInit_ = gotInit_ = false;
    ready_ = true;
    if (was) {
        if (peerExt_) {
            Buf b;
            b.byte(M_EXT_INFO); b.num(1); b.str("server-sig-algs"); b.str(SIG_ALGS);
            emit(b.p(), b.size());
        }
        onReady();
    } else ++rekeys;
}
}
