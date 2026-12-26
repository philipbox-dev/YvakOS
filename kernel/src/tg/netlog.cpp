// ЫвакОС - журнал соединений Телеграма (см. netlog.hpp).
#include "netlog.hpp"
#include "io.hpp"

namespace yvak::tg::netlog {
namespace {
constexpr u32 PORT = 443;
constexpr int LINE = 256;
constexpr u64 FIRST_SILENCE_MS = 30000;

PeerStats g_peers[MAX_PEERS];
int g_count = 0;
u32 g_nextId = 1;

// Строка без переполнения: всё, что не влезло, просто отбрасывается.
struct Text {
    char* out;
    int cap, len = 0;
    Text(char* o, int c) : out(o), cap(c) { if (cap > 0) out[0] = 0; }
    Text& s(const char* t) {
        while (t && *t && len < cap - 1) out[len++] = *t++;
        if (cap > 0) out[len] = 0;
        return *this;
    }
    Text& u(u64 v) {
        char d[24];
        int n = 0;
        do { d[n++] = (char)('0' + v % 10); v /= 10; } while (v);
        char r[24];
        for (int i = 0; i < n; ++i) r[i] = d[n - 1 - i];
        r[n] = 0;
        return s(r);
    }
    // Миллисекунды как секунды с одной цифрой после запятой: "34,0 с".
    Text& sec(u64 ms) { return u(ms / 1000).s(",").u(ms % 1000 / 100).s(" с"); }
    Text& ip(u32 a) {
        for (int k = 3; k >= 0; --k) { u((a >> (k * 8)) & 0xFF); if (k) s("."); }
        return *this;
    }
};

void head(Text& t, const Trace& tr) { t.s("tg #").u(tr.id).s(" DC").u((u64)tr.dc).s(" "); }

PeerStats* peerFor(u32 ip, int dc, u64 now) {
    for (int i = 0; i < g_count; ++i)
        if (g_peers[i].ip == ip && g_peers[i].dc == dc) return &g_peers[i];
    int slot = g_count;
    if (g_count < MAX_PEERS) ++g_count;
    else {
        // Места нет: уходит тот, о ком дольше всего ничего не слышно.
        slot = 0;
        for (int i = 1; i < g_count; ++i) if (g_peers[i].lastAt < g_peers[slot].lastAt) slot = i;
    }
    g_peers[slot] = PeerStats{};
    g_peers[slot].ip = ip;
    g_peers[slot].dc = dc;
    g_peers[slot].lastAt = now;
    return &g_peers[slot];
}

PeerStats* existing(const Trace& t) {
    for (int i = 0; i < g_count; ++i)
        if (g_peers[i].ip == t.ip && g_peers[i].dc == t.dc) return &g_peers[i];
    return nullptr;
}

void emit(Text& t) { io::log(t.out); }
}

int formatIp(char* out, int cap, u32 ip) {
    Text t(out, cap);
    t.ip(ip);
    return t.len;
}

void begin(Trace& t, u32 ip, int dc, u64 now) {
    t = Trace{};
    t.id = g_nextId++;
    t.ip = ip;
    t.dc = dc;
    t.startAt = now;
    t.open = true;
    PeerStats* p = peerFor(ip, dc, now);
    ++p->tries;
    p->lastAt = now;
    char b[LINE];
    Text l(b, sizeof b);
    head(l, t);
    l.ip(ip).s(":").u(PORT).s(" соединяюсь, попытка ").u(p->tries);
    emit(l);
}

void tcpUp(Trace& t, u64 now) {
    if (!t.open || t.upAt) return;
    t.upAt = now;
    if (PeerStats* p = existing(t)) { ++p->tcpUp; p->lastAt = now; }
    char b[LINE];
    Text l(b, sizeof b);
    head(l, t);
    l.s("TCP за ").u(now - t.startAt).s(" мс");
    emit(l);
}

void sent(Trace& t, u32 n, u64 now) {
    if (!t.open) return;
    t.bytesOut += n;
    t.lastTxAt = now;
    if (PeerStats* p = existing(t)) p->bytesOut += n;
}

void received(Trace& t, u32 n, u64 now) {
    if (!t.open || !n) return;
    t.bytesIn += n;
    t.lastRxAt = now;
    t.silenceNoted = 0;
    PeerStats* p = existing(t);
    if (p) { p->bytesIn += n; p->lastAt = now; }
    if (t.firstRxAt) return;
    t.firstRxAt = now;
    if (p) ++p->answered;
    char b[LINE];
    Text l(b, sizeof b);
    head(l, t);
    l.s("первый ответ через ").u(now - t.startAt).s(" мс");
    emit(l);
}

void idle(Trace& t, u64 now) {
    if (!t.open || !t.upAt) return;
    u64 since = t.lastRxAt ? t.lastRxAt : t.upAt;
    u64 quiet = now - since;
    u64 next = t.silenceNoted ? t.silenceNoted * 2 : FIRST_SILENCE_MS;
    if (quiet < next) return;
    t.silenceNoted = next;
    char b[LINE];
    Text l(b, sizeof b);
    head(l, t);
    l.s("сервер молчит ").sec(quiet).s(", TCP открыт, принято всего ").u(t.bytesIn).s(" Б");
    emit(l);
}

void note(const Trace& t, const char* what, u64 now) {
    if (!t.open) return;
    char b[LINE];
    Text l(b, sizeof b);
    head(l, t);
    l.s(what).s(", на ").sec(now - t.startAt);
    emit(l);
}

void end(Trace& t, const char* why, u64 now) {
    if (!t.open) return;
    t.open = false;
    u64 life = now - t.startAt;
    if (PeerStats* p = existing(t)) {
        ++p->ended;
        if (life > p->longestMs) p->longestMs = life;
        p->lastAt = now;
        Text w(p->lastWhy, sizeof p->lastWhy);
        w.s(why);
    }
    char b[LINE];
    Text l(b, sizeof b);
    head(l, t);
    l.s("конец: ").s(why).s(", жило ").sec(life);
    l.s(", принято ").u(t.bytesIn).s(" Б, отправлено ").u(t.bytesOut).s(" Б");
    // Сколько сервер молчал перед концом: заморозка провайдером выглядит как
    // долгая тишина при живом TCP.
    if (t.upAt) l.s(", тишина ").sec(now - (t.lastRxAt ? t.lastRxAt : t.upAt));
    emit(l);
}

int peers(PeerStats* out, int cap) {
    int n = g_count < cap ? g_count : cap;
    for (int i = 0; i < n; ++i) out[i] = g_peers[i];
    return n;
}

int summary(char* out, int cap, u64 now) {
    Text t(out, cap);
    if (!g_count) return t.s("соединений с Телеграмом ещё не было\n").len;
    for (int i = 0; i < g_count; ++i) {
        const PeerStats& p = g_peers[i];
        t.s("DC").u((u64)p.dc).s(" ").ip(p.ip).s(": попыток ").u(p.tries).s(", TCP ").u(p.tcpUp)
         .s(", ответил ").u(p.answered).s(", принято ").u(p.bytesIn).s(" Б, дольше всего ").sec(p.longestMs);
        if (p.lastWhy[0]) t.s(", последнее: ").s(p.lastWhy);
        t.s(", было ").sec(now - p.lastAt).s(" назад\n");
    }
    return t.len;
}

void reset() {
    g_count = 0;
    g_nextId = 1;
}
}
