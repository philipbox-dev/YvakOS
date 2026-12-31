// ЫвакОС - Bluetooth: СМС телефона (см. messages.hpp).
#include "messages.hpp"
#include "music.hpp"
#include "wire.hpp"

namespace yvak::net::bt {
namespace {
constexpr u16 PSM_RFCOMM = 3, OUR_MAX = 4096, NEWS_MAX = 1024;
constexpr u8 O_CONNECT = 0x80, O_DISCONNECT = 0x81, O_PUT = 0x02, O_GET = 0x83, O_PATH = 0x85, O_ABORT = 0xFF, FINAL = 0x80;
constexpr u8 R_CONTINUE = 0x90, R_OK = 0xA0, R_NO = 0xC3, R_BAD = 0xC0;
constexpr u8 H_NAME = 0x01, H_TYPE = 0x42, H_TARGET = 0x46, H_BODY = 0x48, H_END = 0x49, H_WHO = 0x4A, H_PARAMS = 0x4C, H_CONN = 0xCB;
constexpr u8 MAS[16] = { 0xbb, 0x58, 0x2b, 0x40, 0x42, 0x0c, 0x11, 0xdb, 0xb0, 0xde, 0x08, 0x00, 0x20, 0x0c, 0x9a, 0x66 };
constexpr u8 MNS[16] = { 0xbb, 0x58, 0x2b, 0x41, 0x42, 0x0c, 0x11, 0xdb, 0xb0, 0xde, 0x08, 0x00, 0x20, 0x0c, 0x9a, 0x66 };
// Человек может искать телефон по карманам: на разрешение даём минуту, на остальное меньше.
constexpr u64 ASK_MS = 60000, STEP_MS = 20000, AGAIN_MS = 60000;

// Пакет OBEX: заголовки дописываются, длина ставится в конце.
struct Out {
    u8 d[OUR_MAX]; int n = 3;
    Out(u8 op) { d[0] = op; }
    void raw(const void* p, int k) { if (n + k <= (int)sizeof(d)) { memcpy(d + n, p, (usize)k); n += k; } }
    void head(u8 id, const void* p, int k) { u8 h[3] = { id }; wrBe16(h + 1, (u32)k + 3); raw(h, 3); raw(p, k); }
    void conn(u32 v) { const u8 h[5] = { H_CONN, (u8)(v >> 24), (u8)(v >> 16), (u8)(v >> 8), (u8)v }; raw(h, 5); }
    void name(const char* s) {                               // имена у нас только латиницей
        u8 b[128]; int k = 0;
        for (; *s && k < 120; ++s) { b[k++] = 0; b[k++] = (u8)*s; }
        b[k++] = 0; b[k++] = 0;
        head(H_NAME, b, k);
    }
    void type(const char* s) { head(H_TYPE, s, (int)strlen(s) + 1); }
    int  end() { wrBe16(d + 1, (u32)n); return n; }
};

// Перебор заголовков: вид, содержимое. false - кончились или испорчены.
bool header(const u8* p, int n, int& at, u8& id, const u8*& d, int& len) {
    if (at >= n) return false;
    id = p[at];
    if ((id >> 6) == 3) { if (at + 5 > n) return false; d = p + at + 1; len = 4; at += 5; return true; }
    if ((id >> 6) == 2) { if (at + 2 > n) return false; d = p + at + 1; len = 1; at += 2; return true; }
    if (at + 3 > n) return false;
    const int whole = be16(p + at + 1);
    if (whole < 3 || at + whole > n) return false;
    d = p + at + 3; len = whole - 3; at += whole;
    return true;
}

int utf8(u32 c, char* o) {
    if (c < 0x80) { o[0] = (char)c; return 1; }
    if (c < 0x800) { o[0] = (char)(0xC0 | c >> 6); o[1] = (char)(0x80 | (c & 63)); return 2; }
    if (c < 0x10000) { o[0] = (char)(0xE0 | c >> 12); o[1] = (char)(0x80 | (c >> 6 & 63)); o[2] = (char)(0x80 | (c & 63)); return 3; }
    if (c > 0x10FFFF) return 0;
    o[0] = (char)(0xF0 | c >> 18); o[1] = (char)(0x80 | (c >> 12 & 63)); o[2] = (char)(0x80 | (c >> 6 & 63)); o[3] = (char)(0x80 | (c & 63));
    return 4;
}
// Значение атрибута XML в строку: сущности раскрыты, лишнее отрезано по целым буквам.
void unescape(const char* s, int n, char* o, int cap) {
    int k = 0;
    for (int i = 0; i < n && k < cap - 4;) {
        if (s[i] != '&') { const char c = s[i++]; o[k++] = (u8)c < 0x20 && c != '\n' ? ' ' : c; continue; }
        int e = i + 1; while (e < n && e < i + 10 && s[e] != ';') ++e;
        if (e >= n || s[e] != ';') { o[k++] = s[i++]; continue; }
        const char* t = s + i + 1; const int len = e - i - 1;
        auto is = [&](const char* w) { return (int)strlen(w) == len && !memcmp(t, w, (usize)len); };
        u32 c = is("amp") ? '&' : is("lt") ? '<' : is("gt") ? '>' : is("quot") ? '"' : is("apos") ? '\'' : 0;
        if (!c && len > 1 && t[0] == '#') {
            const bool hex = t[1] == 'x';
            for (int q = hex ? 2 : 1; q < len; ++q) { const char x = t[q]; const u32 v = x >= '0' && x <= '9' ? (u32)(x - '0') : (u32)((x | 32) - 'a' + 10); if (v >= (hex ? 16u : 10u) || c > 0x10FFFF) { c = 0; break; } c = c * (hex ? 16 : 10) + v; }
        }
        if (c >= 0x20 || c == '\n') k += utf8(c, o + k);
        i = e + 1;
    }
    while (k > 0 && ((u8)o[k - 1] & 0xC0) == 0x80) {         // последняя буква могла остаться без хвоста
        int b = k - 1; while (b > 0 && ((u8)o[b] & 0xC0) == 0x80) --b;
        const int need = ((u8)o[b] & 0xF8) == 0xF0 ? 4 : ((u8)o[b] & 0xF0) == 0xE0 ? 3 : ((u8)o[b] & 0xE0) == 0xC0 ? 2 : 1;
        if (k - b == need) break;
        k = b;
    }
    if (k > 0 && ((u8)o[k - 1] & 0xC0) == 0xC0) --k;
    o[k] = 0;
}
const char* find(const char* s, int n, const char* w) {
    const int k = (int)strlen(w);
    for (int i = 0; i + k <= n; ++i) if (!memcmp(s + i, w, (usize)k)) return s + i;
    return nullptr;
}
// Атрибут внутри одного тега <msg ...>.
bool attribute(const char* tag, int n, const char* key, char* o, int cap) {
    const int k = (int)strlen(key);
    o[0] = 0;
    bool quoted = false; char q = 0;
    for (int i = 0; i < n; ++i) {
        if (quoted) { if (tag[i] == q) quoted = false; continue; }
        if (tag[i] == '"' || tag[i] == '\'') { quoted = true; q = tag[i]; continue; }
        if (i && (tag[i - 1] == ' ' || tag[i - 1] == '\n' || tag[i - 1] == '\t' || tag[i - 1] == '\r') && i + k + 2 <= n && !memcmp(tag + i, key, (usize)k) && tag[i + k] == '=') {
            const char c = tag[i + k + 1]; int e = i + k + 2;
            while (e < n && tag[e] != c) ++e;
            unescape(tag + i + k + 2, e - i - k - 2, o, cap);
            return true;
        }
    }
    return false;
}
}

void Messages::reset() {
    mux_.shut();
    port_ = nullptr; st_ = State::OFF; cid_ = 0; main_ = news_ = -1; op_ = Op::NONE;
    rxN_ = srxN_ = inN_ = outN_ = outAt_ = sent_ = n_ = 0; fresh_ = 0;
    hasConn_ = wantList_ = listed_ = wantSend_ = false; wantOpen_[0] = wantSeen_[0] = 0;
    for (Sms& s : sms_) s = Sms();
    memset(rx_, 0, sizeof(rx_)); memset(in_, 0, sizeof(in_)); memset(out_, 0, sizeof(out_));
    ++ver_;
}
void Messages::stop() { const u16 c = cid_; Port* p = port_; reset(); if (c && p) p->close(c); }
void Messages::fail() { stop(); st_ = State::REFUSED; }

void Messages::start(Port* p, const sdp::Services& s, u64 now) {
    if (st_ == State::OPENING || st_ == State::WAITING || st_ == State::READY) return;
    reset();
    int k = -1;                                              // ящиков бывает два: почта и СМС
    for (int i = 0; i < s.boxes; ++i) if (k < 0 && (s.box[i].types & 6 || !s.box[i].types)) k = i;
    if (k < 0) { st_ = State::REFUSED; return; }
    channel_ = s.box[k].channel; box_ = s.box[k].id; types_ = s.box[k].types;
    port_ = p; now_ = since_ = now; st_ = State::OPENING;
    cid_ = p->open(PSM_RFCOMM);
    if (!cid_) st_ = State::REFUSED;
}
void Messages::opened(u16 cid, bool ours, int mtu, u64 now) {
    now_ = since_ = now; cid_ = cid;
    mux_.open(this, ours, mtu > 1000 ? 1000 : mtu);
    main_ = mux_.connect(channel_);
}
void Messages::closed() { cid_ = 0; const bool was = st_ == State::READY; reset(); st_ = was ? State::OFF : State::REFUSED; }
void Messages::data(const u8* p, int n, u64 now) { now_ = now; mux_.feed(p, n); }

bool Messages::rfSend(const u8* p, int n) { return port_ && port_->send(cid_, p, n); }
void Messages::rfClose() { if (st_ != State::OFF) fail(); }
void Messages::rfOpened(int port, int channel, bool ours) {
    if (ours && port == main_) { st_ = State::WAITING; begin(Op::CONNECT); }
    else if (!ours && channel == sdp::MNS_CHANNEL) { news_ = port; srxN_ = 0; }
}
void Messages::rfClosed(int port) {
    if (port == news_) news_ = -1;
    else if (port == main_) { main_ = -1; if (st_ != State::OFF) { op_ = Op::NONE; st_ = State::WAITING; } }   // закроет tick: сейчас внутри mux
}
void Messages::rfData(int port, const u8* p, int n) {
    u8* b = port == main_ ? rx_ : port == news_ ? srx_ : nullptr;
    int& have = port == main_ ? rxN_ : srxN_;
    const int cap = port == main_ ? (int)sizeof(rx_) : (int)sizeof(srx_);
    if (!b) return;
    while (n > 0) {
        const int need = have < 3 ? 3 : be16(b + 1);
        if (need < 3 || need > cap) { have = 0; return; }
        const int take = need - have < n ? need - have : n;
        memcpy(b + have, p, (usize)take); have += take; p += take; n -= take;
        if (have < 3 || have < be16(b + 1)) continue;
        const int whole = have; have = 0;
        if (whole < be16(b + 1) || be16(b + 1) < 3) return;
        if (b == rx_) answer(b, whole); else server(b, whole);
        if (st_ == State::OFF || st_ == State::REFUSED) return;
    }
}

void Messages::tick(u64 now) {
    now_ = now;
    if (st_ == State::OFF || st_ == State::REFUSED) return;
    if (main_ < 0 && st_ != State::OPENING) { fail(); return; }
    if (st_ == State::OPENING ? now - since_ > STEP_MS : op_ != Op::NONE && now - since_ > (op_ == Op::CONNECT ? ASK_MS : STEP_MS)) { fail(); return; }
    mux_.flush();
    if (st_ != State::READY) return;
    // Новости приходят не со всякого телефона, поэтому изредка смотрим и сами.
    if (now >= listAt_) { listAt_ = now + AGAIN_MS; wantList_ = true; }
    if (op_ == Op::NONE) next();
}

void Messages::next() {
    if (wantSend_) { wantSend_ = false; begin(Op::SEND); }
    else if (wantOpen_[0]) begin(Op::BODY);
    else if (wantSeen_[0]) begin(Op::SEEN);
    else if (wantList_) { wantList_ = false; begin(Op::LIST); }
}

void Messages::begin(Op op) {
    static Out o(0);
    op_ = op; since_ = now_; inN_ = 0;
    o.n = 3;
    switch (op) {
        case Op::CONNECT: { o.d[0] = O_CONNECT; const u8 h[4] = { 0x10, 0, OUR_MAX >> 8, OUR_MAX & 255 }; o.raw(h, 4); o.head(H_TARGET, MAS, 16); break; }
        case Op::PATH1: case Op::PATH2: { o.d[0] = O_PATH; const u8 h[2] = { 2, 0 }; o.raw(h, 2); o.conn(conn_); o.name(op == Op::PATH1 ? "telecom" : "msg"); break; }
        case Op::NOTIFY: { o.d[0] = O_PUT | FINAL; o.conn(conn_); o.type("x-bt/MAP-NotificationRegistration"); const u8 a[6] = { 0x0E, 1, 1, 0x0F, 1, box_ }; o.head(H_PARAMS, a, 6); o.head(H_END, "0", 1); break; }
        case Op::LIST: {
            o.d[0] = O_GET; o.conn(conn_); o.type("x-bt/MAP-msg-listing"); o.name("inbox");
            const u8 a[] = { 0x01, 2, 0, KEEP, 0x03, 1, 0x04, 0x13, 1, 255 };              // сколько, без почты, длина начала
            o.head(H_PARAMS, a, (int)sizeof(a));
            break;
        }
        case Op::BODY: { o.d[0] = O_GET; o.conn(conn_); o.type("x-bt/message"); o.name(wantOpen_); const u8 a[6] = { 0x0A, 1, 0, 0x14, 1, 1 }; o.head(H_PARAMS, a, 6); break; }
        case Op::SEEN: { o.d[0] = O_PUT | FINAL; o.conn(conn_); o.type("x-bt/messageStatus"); o.name(wantSeen_); const u8 a[6] = { 0x17, 1, 0, 0x18, 1, 1 }; o.head(H_PARAMS, a, 6); o.head(H_END, "0", 1); break; }
        case Op::SEND: outAt_ = 0; push(); return;
        default: return;
    }
    const int n = o.end();
    if (main_ >= 0) mux_.send(main_, o.d, n);
}
void Messages::push() {
    static Out o(0);
    o.n = 3;
    o.conn(conn_);
    if (!outAt_) { o.type("x-bt/message"); o.name("outbox"); const u8 a[9] = { 0x0B, 1, 0, 0x0C, 1, 1, 0x14, 1, 1 }; o.head(H_PARAMS, a, 9); }
    int room = (peerMax_ < 1000 ? peerMax_ : 1000) - o.n - 3;
    if (room < 1) room = 1;
    const int take = outN_ - outAt_ < room ? outN_ - outAt_ : room;
    const bool last = outAt_ + take == outN_;
    o.d[0] = last ? O_PUT | FINAL : O_PUT;
    o.head(last ? H_END : H_BODY, out_ + outAt_, take);
    outAt_ += take; since_ = now_;
    const int n = o.end();
    if (main_ >= 0) mux_.send(main_, o.d, n);
}

void Messages::answer(const u8* p, int n) {
    if (op_ == Op::NONE) return;
    const u8 code = p[0];
    int at = op_ == Op::CONNECT ? 7 : 3;
    if (op_ == Op::CONNECT && n >= 7) { peerMax_ = be16(p + 5); if (peerMax_ < 255) peerMax_ = 255; }
    u8 id; const u8* d; int len;
    while (header(p, n, at, id, d, len)) {
        if (id == H_CONN) { conn_ = (u32)be16(d) << 16 | be16(d + 2); hasConn_ = true; }
        if (id == H_BODY || id == H_END) { const int take = len < (int)sizeof(in_) - inN_ ? len : (int)sizeof(in_) - inN_; memcpy(in_ + inN_, d, (usize)take); inN_ += take; }
    }
    if (code == R_CONTINUE) {
        since_ = now_;
        if (op_ == Op::SEND) { if (outAt_ < outN_) push(); return; }
        if (op_ != Op::LIST && op_ != Op::BODY) return;
        static Out o(O_GET);
        o.n = 3; o.conn(conn_);
        const int k = o.end();
        mux_.send(main_, o.d, k);
        return;
    }
    done(code == R_OK);
}

void Messages::done(bool ok) {
    const Op was = op_;
    op_ = Op::NONE;
    switch (was) {
        case Op::CONNECT: if (!ok || !hasConn_) { fail(); return; } begin(Op::PATH1); return;
        case Op::PATH1: if (!ok) { fail(); return; } begin(Op::PATH2); return;
        case Op::PATH2: if (!ok) { fail(); return; } begin(Op::NOTIFY); return;
        case Op::NOTIFY: st_ = State::READY; listAt_ = now_ + AGAIN_MS; begin(Op::LIST); ++ver_; return;    // без новостей тоже живём
        case Op::LIST: if (ok) list(); break;
        case Op::BODY: if (ok) { body(); memcpy(wantSeen_, wantOpen_, sizeof(wantSeen_)); } wantOpen_[0] = 0; break;
        case Op::SEEN: wantSeen_[0] = 0; break;
        case Op::SEND: sent_ = ok ? 2 : -1; memset(out_, 0, sizeof(out_)); outN_ = outAt_ = 0; ++ver_; break;
        default: break;
    }
    inN_ = 0;
    next();
}

void Messages::list() {
    static Sms got[KEEP];
    int k = 0;
    const char* s = reinterpret_cast<const char*>(in_);
    int left = inN_;
    while (k < KEEP) {
        const char* m = find(s, left, "<msg ");
        if (!m) break;
        left -= (int)(m - s); s = m;
        int e = 0; bool quoted = false; char q = 0;
        for (; e < left; ++e) { if (quoted) { if (s[e] == q) quoted = false; } else if (s[e] == '"' || s[e] == '\'') { quoted = true; q = s[e]; } else if (s[e] == '>') break; }
        if (e >= left) break;
        Sms& x = got[k];
        x = Sms();
        char flag[8], type[16];
        attribute(s, e, "handle", x.handle, sizeof(x.handle));
        attribute(s, e, "datetime", x.when, sizeof(x.when));
        attribute(s, e, "sender_name", x.name, sizeof(x.name));
        attribute(s, e, "sender_addressing", x.number, sizeof(x.number));
        attribute(s, e, "subject", x.text, sizeof(x.text));
        attribute(s, e, "read", flag, sizeof(flag));
        attribute(s, e, "type", type, sizeof(type));
        x.read = strcmp(flag, "no") != 0;
        if (x.handle[0] && strcmp(type, "EMAIL")) ++k;
        s += e; left -= e;
    }
    int added = 0;
    for (int i = 0; i < k; ++i) {
        const Sms* old = nullptr;
        for (int j = 0; j < n_ && !old; ++j) if (!strcmp(sms_[j].handle, got[i].handle)) old = &sms_[j];
        if (!old) { if (!got[i].read) ++added; continue; }
        if (strlen(old->text) > strlen(got[i].text)) memcpy(got[i].text, old->text, sizeof(old->text));
        if (old->read) got[i].read = true;
    }
    // Первый список - то, что уже лежало: новостью не считается.
    if (listed_) fresh_ += (u32)added;
    listed_ = true;
    for (int i = 0; i < KEEP; ++i) sms_[i] = i < k ? got[i] : Sms();
    for (Sms& x : got) x = Sms();
    n_ = k;
    ++ver_;
}
// Письмо приходит в обёртке bMessage, сам текст между BEGIN:MSG и END:MSG.
void Messages::body() {
    const char* s = reinterpret_cast<const char*>(in_);
    const char* b = find(s, inN_, "BEGIN:MSG");
    if (!b) return;
    b += 9;
    while (b < s + inN_ && (*b == '\r' || *b == '\n')) ++b;
    const char* e = find(b, (int)(s + inN_ - b), "END:MSG");
    if (!e) return;
    while (e > b && (e[-1] == '\r' || e[-1] == '\n')) --e;
    for (int i = 0; i < n_; ++i) if (!strcmp(sms_[i].handle, wantOpen_)) {
        int k = 0;
        for (const char* c = b; c < e && k < (int)sizeof(sms_[i].text) - 1; ++c) if (*c != '\r') sms_[i].text[k++] = (u8)*c < 0x20 && *c != '\n' ? ' ' : *c;
        if (k == (int)sizeof(sms_[i].text) - 1) { while (k > 0 && ((u8)sms_[i].text[k - 1] & 0xC0) == 0x80) --k; if (k > 0 && ((u8)sms_[i].text[k - 1] & 0xC0) == 0xC0) --k; }
        sms_[i].text[k] = 0; sms_[i].read = true;
        ++ver_;
    }
}
void Messages::open(const char* handle) { copyText(wantOpen_, handle, sizeof(wantOpen_)); }

bool Messages::send(const char* number, const char* text) {
    if (st_ != State::READY || sent_ == 1 || !number[0] || !text[0]) return false;
    const int len = (int)strlen(text);
    if (len > TEXT) return false;
    for (const char* c = number; *c; ++c) if (!((*c >= '0' && *c <= '9') || *c == '+' || *c == '*' || *c == '#')) return false;
    if (strlen(number) > 31 || find(text, len, "END:MSG")) return false;
    int k = 0;
    auto put = [&](const char* s) { while (*s && k < (int)sizeof(out_) - 1) out_[k++] = *s++; };
    char num[8]; int m = 0, v = len + 22; char rev[8]; int r = 0;
    while (v) { rev[r++] = (char)('0' + v % 10); v /= 10; }
    while (r) num[m++] = rev[--r];
    num[m] = 0;
    put("BEGIN:BMSG\r\nVERSION:1.0\r\nSTATUS:READ\r\nTYPE:"); put(types_ && !(types_ & 2) ? "SMS_CDMA" : "SMS_GSM");
    put("\r\nFOLDER:telecom/msg/outbox\r\nBEGIN:BENV\r\nBEGIN:VCARD\r\nVERSION:2.1\r\nN:\r\nTEL:"); put(number);
    put("\r\nEND:VCARD\r\nBEGIN:BBODY\r\nCHARSET:UTF-8\r\nLENGTH:"); put(num);
    put("\r\nBEGIN:MSG\r\n"); put(text); put("\r\nEND:MSG\r\nEND:BBODY\r\nEND:BENV\r\nEND:BMSG\r\n");
    outN_ = k; sent_ = 1; wantSend_ = true; ++ver_;
    return true;
}

// Телефон сам звонит с новостями. Что именно случилось, не важно: перечитываем список.
void Messages::server(const u8* p, int n) {
    u8 r[40] = { R_BAD, 0, 3 };
    int k = 3;
    switch (p[0]) {
        case O_CONNECT: {
            const u8 h[31] = { R_OK, 0, 31, 0x10, 0, NEWS_MAX >> 8, NEWS_MAX & 255, H_CONN, 0, 0, 0, 1, H_WHO, 0, 19 };
            memcpy(r, h, 15); memcpy(r + 15, MNS, 16); k = 31;
            break;
        }
        case O_PUT: r[0] = R_CONTINUE; break;
        case O_PUT | FINAL: r[0] = R_OK; wantList_ = true; break;
        case O_DISCONNECT: case O_ABORT: r[0] = R_OK; break;
        case O_GET: r[0] = R_NO; break;
        default: break;
    }
    (void)n;
    mux_.send(news_, r, k);
}
}
