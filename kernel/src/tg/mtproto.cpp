// ЫвакОС - MTProto 2.0. Порядок шагов и формулы взяты из описания протокола на
// core.telegram.org/mtproto, проверено против живых серверов (tests/tg_live.cpp).
#include "io.hpp"
#include "mtproto.hpp"
#include "../lib/string.h"

namespace yvak::tg {
namespace {
constexpr u32 TRANSPORT_TAG = 0xEEEEEEEE;
constexpr u32 MAX_PACKET = 8u << 20;
constexpr u32 RX_STEP = 64 * 1024;
constexpr int HANDSHAKE_MS = 15000;
constexpr int CHUNK_READ = 32 * 1024;
constexpr int GZIP_LIMIT = 16 << 20;
constexpr u64 PING_MS = 30000;
constexpr int PING_DISCONNECT = 75;
// Три пинга без ответа. Школьные и мобильные сети молча выкидывают соединение из своей
// таблицы: RST не приходит, наш TCP узнаёт об этом минут через пять, а до тех пор клиент
// считал себя на связи, и сообщения с уведомлениями не шли.
constexpr u64 SILENT_DROP_MS = 90000;
constexpr int MAX_NEST = 4;
constexpr int BAD_SALT = 48, TIME_LOW = 16, TIME_HIGH = 17;
constexpr int HDR_PLAIN = 32;
// В схеме их нет: у них особый двоичный вид, и разбираются они руками.
constexpr u32 C_rpc_result = 0xf35c6d01, C_msg_container = 0x73f1f8dc;

const char* copyErr(char* err, const char* s) {
    int i = 0;
    for (; s[i] && i < ERR_LEN - 1; ++i) err[i] = s[i];
    err[i] = 0;
    return s;
}

// "сервер вернул -404" в буфер для журнала.
void transportError(char* out, int cap, i32 code) {
    const char* head = "сервер вернул ошибку ";
    int k = 0;
    for (; head[k] && k < cap - 1; ++k) out[k] = head[k];
    u32 v = code < 0 ? (u32)-(i64)code : (u32)code;
    if (code < 0 && k < cap - 1) out[k++] = '-';
    char d[12];
    int n = 0;
    do { d[n++] = (char)('0' + v % 10); v /= 10; } while (v);
    while (n && k < cap - 1) out[k++] = d[--n];
    out[k] = 0;
}

bool badStart(const u8* b) {
    u32 v;
    memcpy(&v, b, 4);
    if (b[0] == 0xEF) return true;
    if (v == 0x44414548 || v == 0x54534F50 || v == 0x20544547 || v == 0x4954504F) return true;   // HEAD POST GET OPTI
    if (v == 0xDDDDDDDD || v == TRANSPORT_TAG || v == 0x02010316) return true;
    memcpy(&v, b + 4, 4);
    return v == 0;
}

void put32le(u8* p, u32 v) { memcpy(p, &v, 4); }

// Проверка из описания: g_a и g_b не должны лежать у самых краёв диапазона.
bool dhInRange(const u8* x) {
    u8 top = 0;
    for (int i = 0; i < 8; ++i) top |= x[i];
    if (!top) return false;
    u8 diff[256];
    u8 zero[256] = {};
    modSub(diff, DH_PRIME, x, zero, 256);
    if (bigCmp(x, DH_PRIME, 256) >= 0) return false;
    top = 0;
    for (int i = 0; i < 8; ++i) top |= diff[i];
    return top != 0;
}

bool plainExchange(Conn& c, const Out& q, int delta, Arena& a, const Obj*& resp) {
    Out m;
    u64 id = ((u64)(io::unixTime() + delta) << 32) | ((io::nowMs() % 1000) * 4294967ull & ~3ull);
    m.i64le(0).i64le((i64)id).u32le(q.size()).raw(q.data(), q.size());
    if (!m.ok() || !c.send(m.data(), m.size())) return false;
    const u8* p; u32 n;
    u64 stop = io::nowMs() + HANDSHAKE_MS;
    for (;;) {
        int r = c.recv(&p, &n, 1000);
        if (r < 0) return false;
        if (r > 0) break;
        if (io::nowMs() > stop) return false;
    }
    Reader rd(p, n);
    if (rd.i64le() != 0) return false;
    rd.i64le();
    u32 len = rd.u32le();
    if (!rd.ok || len > rd.left()) return false;
    Reader body(rd.p, len);
    resp = tlParse(body, a);
    return resp && body.ok;
}

void kdf(const u8* authKey, const u8 msgKey[16], int x, u8 key[32], u8 iv[32]) {
    u8 a[32], b[32];
    Part pa[2] = { { msgKey, 16 }, { authKey + x, 36 } };
    Part pb[2] = { { authKey + 40 + x, 36 }, { msgKey, 16 } };
    sha256(a, pa, 2);
    sha256(b, pb, 2);
    memcpy(key, a, 8); memcpy(key + 8, b + 8, 16); memcpy(key + 24, a + 24, 8);
    memcpy(iv, b, 8); memcpy(iv + 8, a + 8, 16); memcpy(iv + 24, b + 24, 8);
}
}

// Тестовые серверы узнают себя по номеру со сдвигом: и в заголовке транспорта, и
// внутри RSA. Забыл про второе место - сервер молча отвечал server_DH_params_fail.
#ifdef TG_TEST_DC
static int wireDc(int dc) { return dc + 10000; }
#else
static int wireDc(int dc) { return dc; }
#endif

bool Conn::open(u32 ip, u16 port, int dc, int timeoutMs) {
    close();
    netlog::Trace t;
    netlog::begin(t, ip, dc, io::nowMs());
    int s = io::connect(ip, port, timeoutMs);
    if (s < 0) { netlog::end(t, "TCP не соединился", io::nowMs()); return false; }
    return adopt(s, dc, timeoutMs, &t);
}

bool Conn::adopt(int sock, int dc, int timeoutMs, const netlog::Trace* started) {
    close();
    s_ = sock;
    if (started) trace_ = *started;
    netlog::tcpUp(trace_, io::nowMs());
    u8 init[64];
    do { io::random(init, 64); } while (badStart(init));
    put32le(init + 56, TRANSPORT_TAG);
    int tag = wireDc(dc);
    init[60] = (u8)tag;
    init[61] = (u8)(tag >> 8);

    u8 rev[48];
    for (int i = 0; i < 48; ++i) rev[i] = init[55 - i];
    enc_.init(init + 8, init + 40);
    dec_.init(rev, rev + 32);

    u8 sealed[64];
    memcpy(sealed, init, 64);
    enc_.run(sealed, 64);
    memcpy(init + 56, sealed + 56, 8);
    if (io::send(s_, init, 64, timeoutMs) != 64) { close("начало потока не ушло"); return false; }
    netlog::sent(trace_, 64, io::nowMs());
    rxLen_ = 0;
    skip_ = 0;
    return true;
}

void Conn::close(const char* why) {
    if (s_ >= 0) io::close(s_);
    netlog::end(trace_, why, io::nowMs());
    s_ = -1;
    if (rx_) io::release(rx_);
    rx_ = nullptr;
    rxLen_ = rxCap_ = skip_ = 0;
}

void Conn::note(const char* what) { netlog::note(trace_, what, io::nowMs()); }

bool Conn::send(const u8* d, u32 n) {
    if (s_ < 0) return false;
    u8* b = (u8*)io::alloc((u64)n + 4);
    if (!b) return false;
    put32le(b, n);
    memcpy(b + 4, d, n);
    enc_.run(b, (u64)n + 4);
    int sent = 0;
    while (sent < (int)n + 4) {
        int r = io::send(s_, b + sent, (int)n + 4 - sent, 15000);
        if (r <= 0) { io::release(b); close("отправка не прошла"); return false; }
        sent += r;
    }
    netlog::sent(trace_, n + 4, io::nowMs());
    io::release(b);
    return true;
}

bool Conn::pull(int timeoutMs, int* got) {
    if (rxCap_ - rxLen_ < CHUNK_READ) {
        u32 cap = rxCap_ + RX_STEP > rxLen_ + CHUNK_READ ? rxCap_ + RX_STEP : rxLen_ + CHUNK_READ;
        u8* nb = (u8*)io::alloc(cap);
        if (!nb) return false;
        if (rxLen_) memcpy(nb, rx_, rxLen_);
        if (rx_) io::release(rx_);
        rx_ = nb;
        rxCap_ = cap;
    }
    int r = io::recv(s_, rx_ + rxLen_, CHUNK_READ, timeoutMs);
    if (r < 0) return false;
    if (r > 0) { dec_.run(rx_ + rxLen_, (u64)r); rxLen_ += (u32)r; netlog::received(trace_, (u32)r, io::nowMs()); }
    *got = r;
    return true;
}

int Conn::recv(const u8** out, u32* n, int timeoutMs) {
    if (s_ < 0) return -1;
    if (skip_) {
        memmove(rx_, rx_ + skip_, rxLen_ - skip_);
        rxLen_ -= skip_;
        skip_ = 0;
    }
    u64 stop = io::nowMs() + (u64)timeoutMs;
    for (;;) {
        if (rxLen_ >= 4) {
            u32 len;
            memcpy(&len, rx_, 4);
            // Ошибка транспорта приходит одним отрицательным числом вместо пакета.
            if (len > MAX_PACKET) { close("пакет длиннее допустимого"); return -1; }
            if (rxLen_ >= len + 4) {
                if (len == 4) {
                    // Код ошибки транспорта: -404 нет ключа, -429 слишком часто и т.п.
                    i32 code;
                    memcpy(&code, rx_ + 4, 4);
                    transportError(why_, sizeof why_, code);
                    skip_ = len + 4;
                    close(why_);
                    return -1;
                }
                *out = rx_ + 4;
                *n = len;
                skip_ = len + 4;
                return 1;
            }
        }
        u64 now = io::nowMs();
        if (now >= stop) { netlog::idle(trace_, now); return 0; }
        int got = 0;
        if (!pull((int)(stop - now), &got)) { close("TCP оборвался"); return -1; }
    }
}

bool createAuthKey(Conn& c, int dc, AuthKey& out, int& timeDelta, char* err) {
    Arena a;
    u8 nonce[16], newNonce[32];
    io::random(nonce, 16);
    io::random(newNonce, 32);

    Out q1;
    q1.u32le(F_req_pq_multi).raw(nonce, 16);
    const Obj* pq = nullptr;
    if (!plainExchange(c, q1, 0, a, pq) || pq->id != C_resPQ) { copyErr(err, "сервер не ответил на req_pq"); return false; }
    Bytes n1 = pq->bytes("nonce"), srvNonce = pq->bytes("server_nonce"), pqB = pq->bytes("pq");
    if (n1.n != 16 || memcmp(n1.p, nonce, 16) || srvNonce.n != 16 || pqB.n != 8) { copyErr(err, "неверный nonce в resPQ"); return false; }
    bool haveKey = false;
    const Vec* fps = pq->vec("server_public_key_fingerprints");
    for (int i = 0; fps && i < fps->n; ++i) if ((u64)fps->items[i].i == RSA_FINGERPRINT) haveKey = true;
    if (!haveKey) { copyErr(err, "сервер не знает нашего ключа RSA"); return false; }

    u64 pqNum = 0;
    for (int i = 0; i < 8; ++i) pqNum = pqNum << 8 | pqB.p[i];
    u32 p, q;
    if (!factorPq(pqNum, p, q)) { copyErr(err, "не разложилось pq"); return false; }
    u8 pB[4] = { (u8)(p >> 24), (u8)(p >> 16), (u8)(p >> 8), (u8)p };
    u8 qB[4] = { (u8)(q >> 24), (u8)(q >> 16), (u8)(q >> 8), (u8)q };

    Out inner;
    inner.u32le(C_p_q_inner_data_dc).bytes(pqB.p, 8).bytes(pB, 4).bytes(qB, 4).raw(nonce, 16).raw(srvNonce.p, 16).raw(newNonce, 32).u32le((u32)wireDc(dc));
    u8 sealed[256];
    if (!inner.ok() || !rsaPad(sealed, inner.data(), inner.size())) { copyErr(err, "не вышло RSA_PAD"); return false; }

    Out q2;
    q2.u32le(F_req_DH_params).raw(nonce, 16).raw(srvNonce.p, 16).bytes(pB, 4).bytes(qB, 4).i64le((i64)RSA_FINGERPRINT).bytes(sealed, 256);
    const Obj* dh = nullptr;
    if (!plainExchange(c, q2, 0, a, dh) || dh->id != C_server_DH_params_ok) { copyErr(err, "сервер отверг req_DH_params"); return false; }
    Bytes enc = dh->bytes("encrypted_answer");
    if (enc.n % 16 || enc.n < 32 || memcmp(dh->bytes("nonce").p, nonce, 16) || memcmp(dh->bytes("server_nonce").p, srvNonce.p, 16)) { copyErr(err, "плохой ответ DH"); return false; }

    u8 h1[20], h2[20], h3[20], tmpKey[32], tmpIv[32];
    Part pa[2] = { { newNonce, 32 }, { srvNonce.p, 16 } };
    Part pb[2] = { { srvNonce.p, 16 }, { newNonce, 32 } };
    Part pc[2] = { { newNonce, 32 }, { newNonce, 32 } };
    sha1(h1, pa, 2); sha1(h2, pb, 2); sha1(h3, pc, 2);
    memcpy(tmpKey, h1, 20); memcpy(tmpKey + 20, h2, 12);
    memcpy(tmpIv, h2 + 12, 8); memcpy(tmpIv + 8, h3, 20); memcpy(tmpIv + 28, newNonce, 4);

    u8* ans = (u8*)a.get(enc.n);
    if (!ans) return false;
    aesIgeDecrypt(tmpKey, tmpIv, enc.p, ans, enc.n);
    Reader ar(ans + 20, enc.n - 20);
    const u8* innerStart = ar.p;
    const Obj* di = tlParse(ar, a);
    if (!di || di->id != C_server_DH_inner_data) { copyErr(err, "не разобрался ответ DH"); return false; }
    u8 check[20];
    sha1(check, innerStart, (u64)(ar.p - innerStart));
    if (memcmp(check, ans, 20)) { copyErr(err, "не сошёлся хэш ответа DH"); return false; }
    Bytes prime = di->bytes("dh_prime"), gA = di->bytes("g_a");
    // Простое у Telegram одно. Принимать чужое значит довериться тому, кто его
    // прислал, поэтому сверяем с проверенной константой.
    if (prime.n != 256 || memcmp(prime.p, DH_PRIME, 256)) { copyErr(err, "сервер прислал незнакомое простое число"); return false; }
    if (gA.n != 256 || !dhInRange(gA.p)) { copyErr(err, "g_a вне допустимых границ"); return false; }
    timeDelta = (int)((i64)(i32)di->num("server_time") - (i64)io::unixTime());

    for (int retry = 0; retry < 3; ++retry) {
        u8 b[256], gB[256], key[256];
        io::random(b, 256);
        u8 g = (u8)di->num("g");
        if (!modPow(gB, &g, 1, b, 256, DH_PRIME, 256) || !dhInRange(gB)) continue;
        if (!modPow(key, gA.p, 256, b, 256, DH_PRIME, 256)) continue;
        u8 keyHash[20];
        sha1(keyHash, key, 256);

        Out ci;
        ci.u32le(C_client_DH_inner_data).raw(nonce, 16).raw(srvNonce.p, 16).i64le(retry).bytes(gB, 256);
        Out plain;
        u8 ciHash[20];
        sha1(ciHash, ci.data(), ci.size());
        plain.raw(ciHash, 20).raw(ci.data(), ci.size());
        u8 pad[16];
        io::random(pad, 16);
        plain.raw(pad, (16 - plain.size() % 16) % 16);
        if (!plain.ok()) return false;
        u8* cipher = (u8*)a.get(plain.size());
        if (!cipher) return false;
        aesIgeEncrypt(tmpKey, tmpIv, plain.data(), cipher, plain.size());

        Out q3;
        q3.u32le(F_set_client_DH_params).raw(nonce, 16).raw(srvNonce.p, 16).bytes(cipher, plain.size());
        const Obj* res = nullptr;
        if (!plainExchange(c, q3, timeDelta, a, res)) { copyErr(err, "нет ответа на set_client_DH_params"); return false; }
        const u8 tag = res->id == C_dh_gen_ok ? 1 : res->id == C_dh_gen_retry ? 2 : 3;
        u8 hash[20];
        Part ph[3] = { { newNonce, 32 }, { &tag, 1 }, { keyHash, 8 } };
        sha1(hash, ph, 3);
        Bytes got = res->bytes(tag == 1 ? "new_nonce_hash1" : tag == 2 ? "new_nonce_hash2" : "new_nonce_hash3");
        if (got.n != 16 || memcmp(got.p, hash + 4, 16)) { copyErr(err, "не сошёлся new_nonce_hash"); return false; }
        if (res->id == C_dh_gen_retry) continue;
        if (res->id != C_dh_gen_ok) { copyErr(err, "сервер отказал в ключе"); return false; }

        memcpy(out.key, key, 256);
        memcpy(&out.id, keyHash + 12, 8);
        u8 s[8];
        for (int i = 0; i < 8; ++i) s[i] = newNonce[i] ^ srvNonce.p[i];
        memcpy(&out.salt, s, 8);
        return true;
    }
    copyErr(err, "ключ не сошёлся за три попытки");
    return false;
}

Session::~Session() { for (int i = 0; i < npend_; ++i) if (pend_[i].body) io::release(pend_[i].body); }

// Часы машины могут стоять на местном времени или просто врать. Для интерфейса
// хватает одного числа, поток сети только пишет его целиком.
static volatile int g_serverDelta = 0;
static volatile bool g_serverKnown = false;
// Часы ядра считают секунды от 2000 года, а не от 1970: до первой сверки с сервером
// поправку прибавляю сам.
constexpr i64 UNIX_2000 = 946684800;
int serverNow() { return (int)((i64)io::unixTime() + (g_serverKnown ? (i64)g_serverDelta : UNIX_2000)); }

void Session::bind(Conn* c, const AuthKey& k, int timeDelta) {
    c_ = c;
    k_ = k;
    delta_ = timeDelta;
    g_serverDelta = delta_;
    g_serverKnown = true;
    io::random(&session_, 8);
    seq_ = 0;
    nacks_ = 0;
    lastPing_ = io::nowMs();
    lastRx_ = lastPing_;
}

u64 Session::quietMs() const { return lastRx_ ? io::nowMs() - lastRx_ : 0; }

u64 Session::nextId() {
    u64 t = ((u64)(u32)((i64)io::unixTime() + delta_) << 32) | (((io::nowMs() % 1000) * 4294967ull) & 0xFFFFFFFCull);
    if (t <= last_) t = last_ + 4;
    last_ = t;
    return t;
}

bool Session::sendMsg(const u8* body, u32 n, bool content, u64* idOut) {
    // Запрос к ещё не поднятому соединению лежит в очереди до bind и resendAll.
    if (!c_) return false;
    u64 id = nextId();
    u32 seq = content ? (u32)(seq_++) * 2 + 1 : (u32)seq_ * 2;
    u32 pad = 12 + (16 - ((HDR_PLAIN + n + 12) % 16)) % 16;
    u32 total = HDR_PLAIN + n + pad;
    u8* plain = (u8*)io::alloc(total);
    u8* pkt = (u8*)io::alloc((u64)total + 24);
    if (!plain || !pkt) { if (plain) io::release(plain); if (pkt) io::release(pkt); return false; }
    memcpy(plain, &k_.salt, 8);
    memcpy(plain + 8, &session_, 8);
    memcpy(plain + 16, &id, 8);
    memcpy(plain + 24, &seq, 4);
    memcpy(plain + 28, &n, 4);
    memcpy(plain + HDR_PLAIN, body, n);
    io::random(plain + HDR_PLAIN + n, (int)pad);

    u8 large[32], key[32], iv[32];
    Part ph[2] = { { k_.key + 88, 32 }, { plain, total } };
    sha256(large, ph, 2);
    kdf(k_.key, large + 8, 0, key, iv);
    memcpy(pkt, &k_.id, 8);
    memcpy(pkt + 8, large + 8, 16);
    aesIgeEncrypt(key, iv, plain, pkt + 24, total);
    bool ok = c_->send(pkt, total + 24);
    io::release(plain);
    io::release(pkt);
    if (idOut) *idOut = id;
    return ok;
}

u64 Session::call(const Out& q) {
    if (!q.ok() || npend_ >= MAX_PENDING) return 0;
    u8* copy = (u8*)io::alloc(q.size());
    if (!copy) return 0;
    memcpy(copy, q.data(), q.size());
    Pending& p = pend_[npend_++];
    p.req = nextReq_++;
    p.body = copy;
    p.n = q.size();
    p.msgId = 0;
    // Обрыв тут не ошибка: запрос в очереди и уйдёт при переподключении.
    sendMsg(copy, q.size(), true, &p.msgId);
    return p.req;
}

Session::Pending* Session::findPending(u64 msgId) {
    for (int i = 0; i < npend_; ++i) if (pend_[i].msgId == msgId) return &pend_[i];
    return nullptr;
}

void Session::forget(int i) {
    if (pend_[i].body) io::release(pend_[i].body);
    pend_[i] = pend_[--npend_];
    pend_[npend_] = Pending{};
}

void Session::resend(u64 msgId) {
    Pending* p = findPending(msgId);
    if (p) sendMsg(p->body, p->n, true, &p->msgId);
}

bool Session::resendAll() {
    for (int i = 0; i < npend_; ++i)
        if (!sendMsg(pend_[i].body, pend_[i].n, true, &pend_[i].msgId)) return false;
    return true;
}

void Session::failAll(Handler& h) {
    while (npend_) {
        u64 r = pend_[0].req;
        forget(0);
        h.onResult(r, nullptr);
    }
}

void Session::flushAcks() {
    if (!nacks_) return;
    Out o;
    o.u32le(C_msgs_ack).vec((u32)nacks_);
    for (int i = 0; i < nacks_; ++i) o.i64le((i64)acks_[i]);
    nacks_ = 0;
    sendMsg(o.data(), o.size(), false, nullptr);
}

void Session::rpcResult(const u8* body, u32 n, Handler& h) {
    Reader r(body, n);
    r.u32le();
    u64 reqMsg = (u64)r.i64le();
    Arena a;
    const Obj* o = nullptr;
    if (r.ok && r.left() >= 4) {
        u32 id;
        memcpy(&id, r.p, 4);
        if (id == C_gzip_packed) {
            r.u32le();
            Bytes z = r.bytes();
            u8* big = r.ok ? (u8*)io::alloc(GZIP_LIMIT) : nullptr;
            u32 got = 0;
            if (big && io::gunzip(z.p, z.n, big, GZIP_LIMIT, got)) {
                Reader in(big, got);
                o = tlParse(in, a);
            }
            if (big) io::release(big);
        } else {
            o = tlParse(r, a);
        }
    }
    for (int i = 0; i < npend_; ++i) {
        if (pend_[i].msgId != reqMsg) continue;
        u64 req = pend_[i].req;
        forget(i);
        h.onResult(req, o);
        break;
    }
}

void Session::dispatch(u64 msgId, const u8* body, u32 n, Handler& h, int depth) {
    if (n < 4 || depth > MAX_NEST) return;
    u32 id;
    memcpy(&id, body, 4);
    if (id == C_msg_container) {
        Reader r(body + 4, n - 4);
        u32 count = r.u32le();
        for (u32 i = 0; i < count && r.ok; ++i) {
            u64 inner = (u64)r.i64le();
            u32 seq = r.u32le(), len = r.u32le();
            if (!r.ok || len > r.left()) return;
            if ((seq & 1) && nacks_ < 32) acks_[nacks_++] = inner;
            dispatch(inner, r.p, len, h, depth + 1);
            r.p += len;
        }
        return;
    }
    if (id == C_rpc_result) { rpcResult(body, n, h); return; }
    if (id == C_gzip_packed) {
        Reader r(body + 4, n - 4);
        Bytes z = r.bytes();
        u8* big = r.ok ? (u8*)io::alloc(GZIP_LIMIT) : nullptr;
        u32 got = 0;
        if (big && io::gunzip(z.p, z.n, big, GZIP_LIMIT, got)) dispatch(msgId, big, got, h, depth + 1);
        if (big) io::release(big);
        return;
    }
    Arena a;
    Reader r(body, n);
    const Obj* o = tlParse(r, a);
    if (!o) return;
    if (o->id == C_bad_server_salt) {
        k_.salt = o->num("new_server_salt");
        resend((u64)o->num("bad_msg_id"));
    } else if (o->id == C_bad_msg_notification) {
        int code = (int)o->num("error_code");
        u64 bad = (u64)o->num("bad_msg_id");
        if (code == TIME_LOW || code == TIME_HIGH) {
            delta_ = (int)((i64)(msgId >> 32) - (i64)io::unixTime());
            g_serverDelta = delta_;
            g_serverKnown = true;
            last_ = 0;
            resend(bad);
        } else if (code == BAD_SALT) {
            resend(bad);
        } else {
            for (int i = 0; i < npend_; ++i) {
                if (pend_[i].msgId != bad) continue;
                u64 req = pend_[i].req;
                forget(i);
                h.onResult(req, nullptr);
                break;
            }
        }
    } else if (o->id == C_new_session_created) {
        k_.salt = o->num("server_salt");
    } else if (o->id == C_msgs_ack || o->id == C_pong || o->id == C_future_salts || o->id == C_msg_detailed_info ||
               o->id == C_msg_new_detailed_info || o->id == C_msgs_state_info) {
        // Служебное, ни на что не влияет.
    } else {
        h.onUpdate(o);
    }
}

bool Session::poll(int timeoutMs, Handler& h) {
    if (!c_ || !c_->isOpen()) return false;
    u64 now = io::nowMs();
    if (lastRx_ && now - lastRx_ > SILENT_DROP_MS) {
        c_->close("сервер молчит 90 с, соединение мёртвое");
        return false;
    }
    if (now - lastPing_ > PING_MS) {
        lastPing_ = now;
        Out o;
        o.u32le(F_ping_delay_disconnect).i64le((i64)now).u32le(PING_DISCONNECT);
        sendMsg(o.data(), o.size(), false, nullptr);
    }
    const u8* p; u32 n;
    int r = c_->recv(&p, &n, timeoutMs);
    if (r < 0) return false;
    if (r == 0) return true;
    if (n < 24 + HDR_PLAIN || n % 16 != 8) return true;
    u64 keyId;
    memcpy(&keyId, p, 8);
    if (keyId != k_.id) return true;
    u32 clen = n - 24;
    u8* plain = (u8*)io::alloc(clen);
    if (!plain) return false;
    u8 key[32], iv[32], large[32];
    kdf(k_.key, p + 8, 8, key, iv);
    aesIgeDecrypt(key, iv, p + 24, plain, clen);
    Part ph[2] = { { k_.key + 96, 32 }, { plain, clen } };
    sha256(large, ph, 2);
    u64 sess, msgId;
    u32 seq, len;
    memcpy(&sess, plain + 8, 8);
    memcpy(&msgId, plain + 16, 8);
    memcpy(&seq, plain + 24, 4);
    memcpy(&len, plain + 28, 4);
    bool good = !memcmp(large + 8, p + 8, 16) && sess == session_ && (msgId & 1) &&
                len <= clen - HDR_PLAIN && clen - HDR_PLAIN - len >= 12 && clen - HDR_PLAIN - len <= 1024 + 15;
    if (good) {
        lastRx_ = io::nowMs();
        if ((seq & 1) && nacks_ < 32) acks_[nacks_++] = msgId;
        dispatch(msgId, plain + HDR_PLAIN, len, h, 0);
        flushAcks();
    }
    io::release(plain);
    return c_->isOpen();
}
}
