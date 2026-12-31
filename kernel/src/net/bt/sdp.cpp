// ЫвакОС - Bluetooth: справочник служб (см. sdp.hpp).
#include "sdp.hpp"
#include "wire.hpp"

namespace yvak::net::bt::sdp {
namespace {
constexpr u16 U_L2CAP = 0x0100, U_RFCOMM = 3, U_OBEX = 8, U_BNEP = 0x0F, U_AVCTP = 0x17, U_AVDTP = 0x19, U_BROWSE = 0x1002,
    U_SOURCE = 0x110A, U_SINK = 0x110B, U_TARGET = 0x110C, U_AVRCP = 0x110E, U_CONTROL = 0x110F, U_PANU = 0x1115, U_NAP = 0x1116,
    U_PSE = 0x112F, U_MAS = 0x1132, U_MNS = 0x1133, U_MAP = 0x1134;
constexpr u32 FIRST = 0x10001;
constexpr int RECORDS = 6;

struct Record { u16 cls, cls2, psm, proto, protoVer, profile, profileVer, features; const char* name; };
const Record OURS[RECORDS] = {
    { U_SINK, 0, 0x19, U_AVDTP, 0x0103, 0x110D, 0x0103, 1, "Music in" },
    { U_SOURCE, 0, 0x19, U_AVDTP, 0x0103, 0x110D, 0x0103, 1, "Music out" },
    { U_AVRCP, U_CONTROL, 0x17, U_AVCTP, 0x0104, U_AVRCP, 0x0105, 1, "Player control" },
    { U_TARGET, 0, 0x17, U_AVCTP, 0x0104, U_AVRCP, 0x0105, 3, "Player" },
    { U_MNS, 0, 0, U_RFCOMM, 0, U_MAP, 0x0102, 0, "Messages" },
    { U_PANU, 0, 0x0F, U_BNEP, 0x0100, U_PANU, 0x0100, 0, "Network" },
};

struct Writer {
    u8* b; int cap, n = 0;
    void p1(u8 v) { if (n < cap) b[n] = v; ++n; }
    void p2(u16 v) { p1((u8)(v >> 8)); p1((u8)v); }
    void uuid(u16 v) { p1(0x19); p2(v); }
    void num2(u16 v) { p1(0x09); p2(v); }
    void num4(u32 v) { p1(0x0A); p2((u16)(v >> 16)); p2((u16)v); }
    int  open() { p1(0x36); p2(0); return n; }
    void close(int at) { if (n <= cap) wrBe16(b + at - 2, (u32)(n - at)); }
};

bool wants(const u8* p, int n, u16 attr) {                  // p - список атрибутов из запроса
    for (int i = 0; i < n;) {
        if (p[i] == 0x09 && i + 3 <= n) { if (be16(p + i + 1) == attr) return true; i += 3; }
        else if (p[i] == 0x0A && i + 5 <= n) { if (attr >= be16(p + i + 1) && attr <= be16(p + i + 3)) return true; i += 5; }
        else return false;
    }
    return false;
}

void protocol(Writer& w, const Record& r) {
    const int all = w.open();
    int s = w.open(); w.uuid(U_L2CAP); if (r.psm) w.num2(r.psm); w.close(s);
    s = w.open(); w.uuid(r.proto);
    if (r.proto == U_RFCOMM) { w.p1(0x08); w.p1(MNS_CHANNEL); } else w.num2(r.protoVer);
    w.close(s);
    if (r.proto == U_RFCOMM) { s = w.open(); w.uuid(U_OBEX); w.close(s); }
    w.close(all);
}
void record(Writer& w, int k, const u8* want, int wantLen) {
    const Record& r = OURS[k];
    const int all = w.open();
    if (wants(want, wantLen, 0)) { w.num2(0); w.num4(FIRST + (u32)k); }
    if (wants(want, wantLen, 1)) { w.num2(1); const int s = w.open(); w.uuid(r.cls); if (r.cls2) w.uuid(r.cls2); w.close(s); }
    if (wants(want, wantLen, 4)) { w.num2(4); protocol(w, r); }
    if (wants(want, wantLen, 5)) { w.num2(5); const int s = w.open(); w.uuid(U_BROWSE); w.close(s); }
    if (wants(want, wantLen, 6)) { w.num2(6); const int s = w.open(); w.num2(0x656E); w.num2(106); w.num2(0x100); w.close(s); }
    if (wants(want, wantLen, 9)) { w.num2(9); const int s = w.open(), t = w.open(); w.uuid(r.profile); w.num2(r.profileVer); w.close(t); w.close(s); }
    if (wants(want, wantLen, 0x100)) { w.num2(0x100); const int n = strlen(r.name); w.p1(0x25); w.p1((u8)n); for (int i = 0; i < n; ++i) w.p1((u8)r.name[i]); }
    if (r.cls == U_PANU && wants(want, wantLen, 0x30A)) { w.num2(0x30A); w.num2(1); }       // нужна защищённая связь
    if (r.features && wants(want, wantLen, 0x311)) { w.num2(0x311); w.num2(r.features); }
    if (r.cls == U_MNS && wants(want, wantLen, 0x317)) { w.num2(0x317); w.num4(0x7F); }
    w.close(all);
}

// Элемент данных: вид, длина содержимого, где оно. false - испорчен.
struct Item { u8 type = 0; const u8* d = nullptr; int n = 0, whole = 0; };
bool item(const u8* p, int left, Item& x) {
    if (left < 1) return false;
    x.type = p[0] >> 3;
    const int size = p[0] & 7;
    int head = 1;
    if (size < 5) x.n = x.type ? 1 << size : 0;
    else if (size == 5 && left >= 2) { x.n = p[1]; head = 2; }
    else if (size == 6 && left >= 3) { x.n = be16(p + 1); head = 3; }
    else if (size == 7 && left >= 5) { if (p[1] || p[2]) return false; x.n = be16(p + 3); head = 5; }
    else return false;
    x.d = p + head; x.whole = head + x.n;
    return x.whole <= left;
}
u32 number(const Item& x) { u32 v = 0; for (int i = 0; i < x.n && i < 4; ++i) v = v << 8 | x.d[i]; return v; }
// Короткий номер UUID, 0 - не из справочника.
u32 shortUuid(const Item& x) {
    static const u8 BASE[12] = { 0, 0, 0x10, 0, 0x80, 0, 0, 0x80, 0x5F, 0x9B, 0x34, 0xFB };
    if (x.type != 3 || (x.n == 16 && memcmp(x.d + 4, BASE, 12))) return 0;
    return number(x);
}

bool matches(int k, const u8* p, int n) {                   // подходит ли запись: все UUID запроса в ней есть
    const Record& r = OURS[k];
    for (int i = 0; i < n;) {
        Item x;
        if (!item(p + i, n - i, x)) return false;
        const u32 u = shortUuid(x);
        if (u != r.cls && (!r.cls2 || u != r.cls2) && u != r.proto && u != r.profile && u != U_L2CAP && u != U_BROWSE && !(u == U_OBEX && r.proto == U_RFCOMM)) return false;
        i += x.whole;
    }
    return n > 0;
}
int refuse(const u8* req, u8* out, u16 why) { out[0] = 1; out[1] = req[1]; out[2] = req[2]; wrBe16(out + 3, 2); wrBe16(out + 5, why); return 7; }
}

int answer(const u8* req, int n, u8* out, int mtu) {
    if (n < 5 || mtu < 48) return 0;
    const u8 kind = req[0];
    if (kind != 2 && kind != 4 && kind != 6) return kind & 1 ? 0 : refuse(req, out, 3);
    const u8* p = req + 5;
    int left = n - 5;
    if (be16(req + 3) != left) return refuse(req, out, 4);
    Item pattern, want;
    u32 handle = 0;
    if (kind == 4) { if (left < 4) return refuse(req, out, 3); handle = (u32)be16(p) << 16 | be16(p + 2); p += 4; left -= 4; }
    else { if (!item(p, left, pattern) || pattern.type != 6) return refuse(req, out, 3); p += pattern.whole; left -= pattern.whole; }
    if (left < 2) return refuse(req, out, 3);
    int limit = be16(p); p += 2; left -= 2;
    if (kind != 2) { if (!item(p, left, want) || want.type != 6) return refuse(req, out, 3); p += want.whole; left -= want.whole; }
    int from = 0;
    if (left < 1 || p[0] > left - 1) return refuse(req, out, 5);
    if (p[0] == 2) from = be16(p + 1); else if (p[0]) return refuse(req, out, 5);

    static u8 all[2048];                                    // весь ответ, режем на куски по mtu
    Writer w{ all, (int)sizeof(all) };
    out[0] = (u8)(kind + 1); out[1] = req[1]; out[2] = req[2];
    if (kind == 2) {
        u8* q = out + 9; int found = 0;
        for (int k = 0; k < RECORDS && found < limit; ++k) if (matches(k, pattern.d, pattern.n)) { wrBe16(q, 1); wrBe16(q + 2, (u32)(k + 1)); q += 4; ++found; }
        *q++ = 0;
        wrBe16(out + 3, (u32)(q - out - 5)); wrBe16(out + 5, (u32)found); wrBe16(out + 7, (u32)found);
        return (int)(q - out);
    }
    if (kind == 4) {
        if (handle < FIRST || handle >= FIRST + RECORDS) return refuse(req, out, 2);
        record(w, (int)(handle - FIRST), want.d, want.n);
    } else {
        const int s = w.open();
        for (int k = 0; k < RECORDS; ++k) if (matches(k, pattern.d, pattern.n)) record(w, k, want.d, want.n);
        w.close(s);
    }
    if (w.n > w.cap || from > w.n) return refuse(req, out, 5);
    int part = w.n - from;
    if (part > limit) part = limit;
    if (part > mtu - 10) part = mtu - 10;
    memcpy(out + 7, all + from, (usize)part);
    int k = 7 + part;
    if (from + part < w.n) { out[k++] = 2; wrBe16(out + k, (u32)(from + part)); k += 2; } else out[k++] = 0;
    wrBe16(out + 3, (u32)k - 5); wrBe16(out + 5, (u32)part);
    return k;
}

// --- вопрос --------------------------------------------------------------

int Query::start(u8* out) { have_ = 0; cont_[0] = 0; s_ = Services(); return request(out); }

int Query::request(u8* out) {
    static const u8 Q[] = { 0x35, 3, 0x19, 0x01, 0x00, 0x03, 0x80,          // все записи с L2CAP, не больше 896 байт за раз
        0x35, 18, 0x09, 0, 1, 0x09, 0, 4, 0x09, 3, 0x15, 0x09, 3, 0x16, 0x09, 0, 9, 0x09, 3, 0x17 };
    out[0] = 6; out[1] = 0; out[2] = ++tid_;
    memcpy(out + 5, Q, sizeof(Q));
    int k = 5 + (int)sizeof(Q);
    memcpy(out + k, cont_, cont_[0] + 1u); k += cont_[0] + 1;
    wrBe16(out + 3, (u32)k - 5);
    return k;
}

int Query::feed(const u8* p, int n, u8* out) {
    if (n < 8 || p[0] != 7 || p[2] != tid_) { parse(); return 0; }
    const int len = be16(p + 5);
    const u8* c = p + 7 + len;
    if (7 + len >= n || c[0] > 16 || 8 + len + c[0] > n) { parse(); return 0; }
    const int take = len < (int)sizeof(d_) - have_ ? len : (int)sizeof(d_) - have_;
    memcpy(d_ + have_, p + 7, (usize)take); have_ += take;
    memcpy(cont_, c, c[0] + 1u);
    if (c[0] && len && take == len) return request(out);
    parse();
    return 0;
}

void Query::parse() {
    Item all;
    if (have_ < 3) return;
    // Ответ мог не поместиться целиком: берём те записи, что дошли.
    const int head = d_[0] == 0x35 ? 2 : d_[0] == 0x36 ? 3 : d_[0] == 0x37 ? 5 : 0;
    if (!head) return;
    for (int i = head; i < have_;) {
        Item rec;
        if (!item(d_ + i, have_ - i, rec) || rec.type != 6) return;
        i += rec.whole;
        u32 cls = 0, channel = 0, id = 0, types = 0;
        for (int k = 0; k < rec.n;) {
            Item a, v;
            if (!item(rec.d + k, rec.n - k, a) || !item(rec.d + k + a.whole, rec.n - k - a.whole, v)) break;
            k += a.whole + v.whole;
            const u32 attr = number(a);
            if (attr == 1) {
                for (int m = 0; m < v.n;) {
                    Item u; if (!item(v.d + m, v.n - m, u)) break; m += u.whole;
                    const u32 x = shortUuid(u);
                    if (x == U_SOURCE) s_.source = true;
                    if (x == U_SINK) s_.sink = true;
                    if (x == U_TARGET) s_.target = true;
                    if (x == U_NAP) s_.net = true;
                    if (x == U_MAS || x == U_PSE) cls = x;
                }
            } else if (attr == 4) {
                for (int m = 0; m < v.n;) {
                    Item pr, u, c; if (!item(v.d + m, v.n - m, pr)) break; m += pr.whole;
                    if (pr.type == 6 && item(pr.d, pr.n, u) && shortUuid(u) == U_RFCOMM && item(pr.d + u.whole, pr.n - u.whole, c)) channel = number(c);
                }
            } else if (attr == 0x315) id = number(v);
            else if (attr == 0x316) types = number(v);
        }
        if (channel < 1 || channel > 30) continue;
        if (cls == U_PSE) s_.contacts = (u8)channel;
        if (cls == U_MAS && s_.boxes < MAX_BOXES) { Services::Box& b = s_.box[s_.boxes++]; b.channel = (u8)channel; b.id = (u8)id; b.types = (u8)types; }
    }
}
}
