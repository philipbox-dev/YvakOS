// ЫвакОС - TCP (клиент и сервер): RFC 793 + 5681 (Reno) + 6298 (RTO) + 7323 (масштаб окна) + 2018 (SACK на приём).

#include "internal.hpp"
#include "tcp_ranges.hpp"
#include "vpn_route.hpp"
#include "tls.hpp"
#include "../lib/klog.hpp"
#include "../lib/string.h"
#include "../mem/pmm.hpp"
#include "../sched/sched.hpp"

namespace yvak::net {
namespace {
enum State { CLOSED = 0, SYN_SENT, ESTABLISHED, FIN_WAIT_1, FIN_WAIT_2, CLOSING, TIME_WAIT, CLOSE_WAIT, LAST_ACK, SYN_RCVD };
enum Flag : u8 { FIN = 1, SYN = 2, RST = 4, PSH = 8, ACK = 16 };

// Окно считал от пинга до дома, а через VPN пинг 71 мс: при 256 КБ потолок выходил
// 29 Мбит/с, а любая потеря забивала 16 слотов вне порядка, и сервер ждал таймаута.
// Отсюда скорость "то бешеная, то крошечная". Отдача при 64 КБ упиралась в 7 Мбит/с.
constexpr u32 SBUF = 512 * 1024;
constexpr u32 RBUF = 1024 * 1024;
constexpr int  RCV_SHIFT = 5;
constexpr int  SACK_MAX = 4;
constexpr u32  LOOPBACK_IP = 0x7F000001;
constexpr int  MAX_SOCK = 80;   // буферы заводятся при соединении; браузеру Linux нужно много
// Дальше этого номера только гости из домашней сети: VPN с браузером занимают всё, что дают,
// и телефону с Ывак Connect или ssh не оставалось места.
constexpr int  MAX_OWN = 64;

struct Tcb {
    bool used = false;
    bool appClosed = false;
    int  state = CLOSED;
    const char* err = nullptr;
    u32  lip = 0, rip = 0;
    u16  lport = 0, rport = 0;
    u16  mss = 536;

    u32  iss = 0, sndUna = 0, sndNxt = 0, sndMax = 0, sndWnd = 0, sndWl1 = 0, sndWl2 = 0;
    int  sndShift = 0;
    int  rcvShift = RCV_SHIFT;
    u8*  sbuf = nullptr;
    u32  shead = 0, sbufLen = 0;
    bool finQueued = false, finSent = false;
    u32  finSeq = 0;
    u32  cwnd = 0, ssthresh = 0;
    int  dupAcks = 0;
    bool inRec = false; u32 recover = 0;   // быстрое восстановление (RFC 6582): до какого номера

    u32  rto = 1000, srtt = 0, rttvar = 0;
    u64  rtoAt = 0;
    int  retries = 0;
    bool rttRun = false; u32 rttSeq = 0; u64 rttStart = 0;

    u32  irs = 0, rcvNxt = 0;
    u8*  rbuf = nullptr;
    u32  rhead = 0, rlen = 0;
    bool rfin = false;
    u32  lastAdvWnd = 0;
    SeqRange ooo[SEQ_RANGES];
    int  nooo = 0;
    bool sackOk = false;
    bool oooFin = false;
    u32  oooFinSeq = 0;
    u64  timeWaitAt = 0;
    u64  lastSeen = 0;
    int  listener = -1;              // пришло к слушателю и ещё не забрано accept
    u32  origIp = 0;                 // VPN: настоящий адрес соединения, ушедшего на sing-box
    u16  origPort = 0;
    bool peerWs = false;             // в SYN собеседника был масштаб окна
    u32  events = 0;                 // событий: сегмент, сбой. epoll по фронту (EPOLLET) смотрит сюда
};

Tcb g_tcb[MAX_SOCK];

// Слушающие порты: входящий SYN заводит соединение, готовые ждут accept в очереди.
constexpr int MAX_LISTEN = 16;
constexpr int ACCEPT_QUEUE = 32;
struct Listener {
    bool used = false;
    bool guest = false;              // программа Linux: из сети только с разрешения
    u32 ip = 0;                      // 0 - любой адрес
    u16 port = 0;
    int backlog = 0;
    int q[ACCEPT_QUEUE] = {};        // готовые соединения (номера Tcb)
    int qn = 0;
    u32 events = 0;                  // сколько соединений встало в очередь за всё время
};
Listener g_lis[MAX_LISTEN];

int pendingFor(int lid) {
    int n = 0;
    for (const Tcb& t : g_tcb) if (t.used && t.listener == lid) ++n;
    return n;
}
u16 g_nextPort = 0;
volatile bool g_guestLan = false;

// Мест под соединения нет: раз в 5 секунд в журнал, кто их занимает.
void logFull() {
    static u64 last = 0;
    u64 now = nowMs();
    if (last && now - last < 5000) return;
    last = now;
    int st[10] = {}, closedApp = 0, queued = 0;
    for (const Tcb& t : g_tcb) {
        if (!t.used) continue;
        if (t.state >= 0 && t.state < 10) ++st[t.state];
        if (t.appClosed) ++closedApp;
        if (t.listener >= 0) ++queued;
    }
    klog::f("tcp: все %d мест заняты: закр %d уст %d fw1 %d fw2 %d clg %d tw %d cw %d la %d synr %d syns %d; программа закрыла %d, ждут accept %d\n",
            MAX_SOCK, st[CLOSED], st[ESTABLISHED], st[FIN_WAIT_1], st[FIN_WAIT_2], st[CLOSING], st[TIME_WAIT],
            st[CLOSE_WAIT], st[LAST_ACK], st[SYN_RCVD], st[SYN_SENT], closedApp, queued);
}

inline bool seqLt(u32 a, u32 b) { return (i32)(a - b) < 0; }
inline bool seqLe(u32 a, u32 b) { return (i32)(a - b) <= 0; }

u32 rcvSpace(const Tcb& t) { return RBUF - t.rlen; }

u32 advWindow(Tcb& t) {
    u32 w = rcvSpace(t);

    if (w < t.mss) w = 0;
    u32 adv = w >> t.rcvShift;
    if (adv > 0xFFFF) adv = 0xFFFF;
    t.lastAdvWnd = adv << t.rcvShift;
    return adv;
}

bool sendSeg(Tcb& t, u32 seq, u8 flags, const u8* data, int len, bool syn) {
    u8 seg[1500];
    int blocks = (!syn && !len && t.sackOk) ? (t.nooo < SACK_MAX ? t.nooo : SACK_MAX) : 0;
    int optLen = syn ? 12 : blocks ? 4 + 8 * blocks : 0;
    int hl = 20 + optLen;
    wr16(seg, t.lport); wr16(seg + 2, t.rport);
    wr32(seg + 4, seq);
    wr32(seg + 8, (flags & ACK) ? t.rcvNxt : 0);
    seg[12] = (u8)((hl / 4) << 4);
    seg[13] = flags;

    u32 w = syn ? (rcvSpace(t) > 0xFFFF ? 0xFFFF : rcvSpace(t)) : advWindow(t);
    wr16(seg + 14, (u16)w);
    seg[16] = seg[17] = 0; seg[18] = seg[19] = 0;
    if (syn) {
        Netif* nif = routeFor(t.rip, nullptr);
        u16 mss = (u16)((nif ? nif->mtu : 1500) - 40);
        seg[20] = 2; seg[21] = 4; wr16(seg + 22, mss);
        seg[24] = 1; seg[25] = 3; seg[26] = 3; seg[27] = RCV_SHIFT;
        seg[28] = 1; seg[29] = 1; seg[30] = 4; seg[31] = 2;
        // Ответ на SYN: предлагать только то, что предложил собеседник.
        if (t.state == SYN_RCVD && !t.peerWs) memset(seg + 24, 1, 4);
        if (t.state == SYN_RCVD && !t.sackOk) memset(seg + 28, 1, 4);
    } else if (blocks) {
        seg[20] = 1; seg[21] = 1; seg[22] = 5; seg[23] = (u8)(2 + 8 * blocks);
        for (int i = 0; i < blocks; ++i) {
            wr32(seg + 24 + i * 8, t.ooo[i].seq);
            wr32(seg + 28 + i * 8, t.ooo[i].end);
        }
    }
    if (len) memcpy(seg + hl, data, (usize)len);
    u8 ph[12];
    wr32(ph, t.lip); wr32(ph + 4, t.rip); ph[8] = 0; ph[9] = PROTO_TCP; wr16(ph + 10, (u16)(hl + len));
    wr16(seg + 16, csumFin(csumAdd(csumAdd(0, ph, 12), seg, hl + len)));
    return ipSend(t.rip, PROTO_TCP, seg, hl + len, nullptr, t.lip);
}

void sendAck(Tcb& t) { sendSeg(t, t.sndMax, ACK, nullptr, 0, false); }

void sendRst(u32 lip, u32 rip, u16 lport, u16 rport, u32 seq, u32 ack, bool withAck) {
    u8 seg[20];
    wr16(seg, lport); wr16(seg + 2, rport);
    wr32(seg + 4, seq); wr32(seg + 8, ack);
    seg[12] = 5 << 4; seg[13] = (u8)(RST | (withAck ? ACK : 0));
    wr16(seg + 14, 0); seg[16] = seg[17] = seg[18] = seg[19] = 0;
    u8 ph[12];
    wr32(ph, lip); wr32(ph + 4, rip); ph[8] = 0; ph[9] = PROTO_TCP; wr16(ph + 10, 20);
    wr16(seg + 16, csumFin(csumAdd(csumAdd(0, ph, 12), seg, 20)));
    ipSend(rip, PROTO_TCP, seg, 20, nullptr, lip);
}

// Дома потеря это помеха Wi-Fi на секунду, а не затор: удвоенный до полуминуты таймер держал
// бы звук и пульт молчащими ещё долго после того, как сеть вернулась.
constexpr u32 RTO_MAX = 30000, RTO_MAX_HOME = 800;
constexpr int RETRIES = 10, RETRIES_HOME = 40;
bool home(const Tcb& t) {
    const u8 a = (u8)(t.rip >> 24), b = (u8)(t.rip >> 16);
    return a == 10 || (a == 192 && b == 168) || (a == 172 && b >= 16 && b < 32) || (a == 169 && b == 254);
}
void backoff(Tcb& t) {
    const u32 top = home(t) && t.state != SYN_SENT && t.state != SYN_RCVD ? RTO_MAX_HOME : RTO_MAX;
    t.rto = t.rto * 2 > top ? top : t.rto * 2;
}
void armRto(Tcb& t) { t.rtoAt = nowMs() + t.rto; }

void dequeue(Tcb& t) {
    if (t.listener < 0) return;
    Listener& l = g_lis[t.listener];
    int idx = (int)(&t - g_tcb);
    for (int i = 0; i < l.qn; ++i)
        if (l.q[i] == idx) { for (int k = i + 1; k < l.qn; ++k) l.q[k - 1] = l.q[k]; --l.qn; break; }
    t.listener = -1;
}

void freeTcb(Tcb& t) {
    dequeue(t);
    if (t.sbuf) { u64 ph = (u64)t.sbuf - pmm::hhdm(); for (u32 i = 0; i < SBUF / 4096; ++i) pmm::free(ph + i * 4096); }
    if (t.rbuf) { u64 ph = (u64)t.rbuf - pmm::hhdm(); for (u32 i = 0; i < RBUF / 4096; ++i) pmm::free(ph + i * 4096); }
    t = Tcb{};
}

void fail(Tcb& t, const char* why) {
    if (!t.err) t.err = why;
    ++t.events;
    t.state = CLOSED;
    if (t.appClosed) freeTcb(t);
}

void sbufRead(const Tcb& t, u32 off, u8* out, u32 n) {
    u32 pos = (t.shead + off) % SBUF;
    u32 first = SBUF - pos < n ? SBUF - pos : n;
    memcpy(out, t.sbuf + pos, first);
    if (n > first) memcpy(out + first, t.sbuf, n - first);
}

void output(Tcb& t) {
    if (t.state != ESTABLISHED && t.state != CLOSE_WAIT && t.state != FIN_WAIT_1 && t.state != CLOSING && t.state != LAST_ACK) return;
    u32 wnd = t.sndWnd < t.cwnd ? t.sndWnd : t.cwnd;
    for (int guard = 0; guard < 64; ++guard) {
        u32 inFlight = t.sndNxt - t.sndUna;
        u32 off = inFlight - (t.finSent && seqLe(t.finSeq + 1, t.sndNxt) ? 1 : 0);
        if (off >= t.sbufLen) {
            if (t.finQueued && !t.finSent) {
                t.finSeq = t.sndNxt;
                sendSeg(t, t.sndNxt, FIN | ACK, nullptr, 0, false);
                t.sndNxt++;
                if (seqLt(t.sndMax, t.sndNxt)) t.sndMax = t.sndNxt;
                t.finSent = true;
                if (t.state == ESTABLISHED) t.state = FIN_WAIT_1;
                else if (t.state == CLOSE_WAIT) t.state = LAST_ACK;
                if (!t.rtoAt) armRto(t);
            }
            return;
        }
        if (inFlight >= wnd) return;
        u32 n = t.sbufLen - off;
        if (n > t.mss) n = t.mss;
        if (n > wnd - inFlight) n = wnd - inFlight;
        if (!n) return;
        u8 tmp[1460];
        sbufRead(t, off, tmp, n);
        if (!t.rttRun) { t.rttRun = true; t.rttSeq = t.sndNxt; t.rttStart = nowMs(); }
        sendSeg(t, t.sndNxt, ACK | PSH, tmp, (int)n, false);
        t.sndNxt += n;
        if (seqLt(t.sndMax, t.sndNxt)) t.sndMax = t.sndNxt;
        if (!t.rtoAt) armRto(t);
    }
}

void rbufCopy(Tcb& t, u32 at, const u8* d, u32 n) {
    u32 pos = (t.rhead + t.rlen + at) % RBUF;
    u32 first = RBUF - pos < n ? RBUF - pos : n;
    memcpy(t.rbuf + pos, d, first);
    if (n > first) memcpy(t.rbuf, d + first, n - first);
}

void gotFin(Tcb& t) {
    t.rfin = true;
    t.rcvNxt++;
    if (t.state == ESTABLISHED) t.state = CLOSE_WAIT;
    else if (t.state == FIN_WAIT_1) t.state = CLOSING;
    else if (t.state == FIN_WAIT_2) { t.state = TIME_WAIT; t.timeWaitAt = nowMs() + 2000; }
}

void acceptData(Tcb& t, const u8* d, u32 n, bool fin) {
    u32 room = rcvSpace(t);
    if (n > room) { n = room; fin = false; }
    rbufCopy(t, 0, d, n);
    t.rlen += n;
    t.rcvNxt += n;
    if (fin) { gotFin(t); return; }

    u32 next = rangeDrain(t.ooo, t.nooo, t.rcvNxt);
    t.rlen += next - t.rcvNxt;
    t.rcvNxt = next;
    if (t.oooFin && t.oooFinSeq == t.rcvNxt) gotFin(t);
}

void stashOoo(Tcb& t, u32 seq, const u8* d, u32 n, bool fin) {
    u32 at = seq - t.rcvNxt, room = rcvSpace(t);
    if (at >= room) return;
    if (n > room - at) { n = room - at; fin = false; }
    if (fin) { t.oooFin = true; t.oooFinSeq = seq + n; }
    if (!n) return;
    rbufCopy(t, at, d, n);
    rangeAdd(t.ooo, t.nooo, seq, seq + n);
}

void parseSynOpts(Tcb& t, const u8* opt, int len, bool& ws, int& shift) {
    for (int i = 0; i < len;) {
        u8 k = opt[i];
        if (k == 0) break;
        if (k == 1) { ++i; continue; }
        if (i + 1 >= len) break;
        u8 l = opt[i + 1];
        if (l < 2 || i + l > len) break;
        if (k == 2 && l == 4) { u16 m = rd16(opt + i + 2); if (m >= 64 && m < t.mss) t.mss = m; }
        if (k == 4 && l == 2) t.sackOk = true;
        if (k == 3 && l == 3) { ws = true; shift = opt[i + 2] > 14 ? 14 : opt[i + 2]; }
        i += l;
    }
}

void* allocPages(u32 bytes);
// Номер не должен угадываться: иначе в чужое соединение вставляют данные вслепую.
u32 newIss() { u32 v; tls::randomBytes(&v, sizeof(v)); return v; }

// Входящий SYN на слушающий порт: завести соединение в SYN_RCVD и ответить SYN+ACK.
void passiveOpen(const Netif* from, u32 src, u32 dst, u16 sport, u16 dport, u32 seq, const u8* s, int hl) {
    int lid = -1;
    for (int i = 0; i < MAX_LISTEN; ++i)
        if (g_lis[i].used && g_lis[i].port == dport && (!g_lis[i].ip || g_lis[i].ip == dst)) { lid = i; break; }
    if (lid >= 0 && g_lis[lid].guest && !g_guestLan && !from->loop) lid = -1;      // как будто порт закрыт
    if (lid < 0) { sendRst(dst, src, dport, sport, 0, seq + 1, true); return; }
    Listener& l = g_lis[lid];
    if (pendingFor(lid) >= l.backlog) return;          // очередь полна: SYN молча теряется, клиент повторит
    int idx = -1;
    for (int i = from->loop ? MAX_OWN - 1 : MAX_SOCK - 1; i >= 0; --i) if (!g_tcb[i].used) { idx = i; break; }
    if (idx < 0) { logFull(); return; }
    Tcb& t = g_tcb[idx];
    t = Tcb{};
    t.used = true;
    t.appClosed = true;                                // программы у него ещё нет: умрёт - освободится сам
    t.sbuf = static_cast<u8*>(allocPages(SBUF));
    t.rbuf = static_cast<u8*>(allocPages(RBUF));
    if (!t.sbuf || !t.rbuf) { freeTcb(t); return; }
    Netif* nif = routeFor(src, nullptr);
    t.lip = dst; t.rip = src; t.lport = dport; t.rport = sport;
    t.mss = (u16)((nif ? nif->mtu : 1500) - 40);
    t.irs = seq; t.rcvNxt = seq + 1;
    bool ws = false; int shift = 0;
    parseSynOpts(t, s + 20, hl - 20, ws, shift);
    t.peerWs = ws;
    t.sndShift = ws ? shift : 0;
    if (!ws) t.rcvShift = 0;
    t.iss = newIss();
    t.sndUna = t.iss; t.sndNxt = t.sndMax = t.iss + 1;
    t.rto = 1000;
    t.state = SYN_RCVD;
    t.listener = lid;
    t.lastSeen = nowMs();
    sendSeg(t, t.iss, SYN | ACK, nullptr, 0, true);
    armRto(t);
}

void resendFirst(Tcb& t) {
    u32 n = t.sbufLen < t.mss ? t.sbufLen : t.mss;
    if (!n) return;
    u8 tmp[1460];
    sbufRead(t, 0, tmp, n);
    sendSeg(t, t.sndUna, ACK | PSH, tmp, (int)n, false);
}

void ackUpdate(Tcb& t, u32 ack, u32 win, u32 seq, bool bare) {
    // Сравнивать надо с самым дальним отправленным: таймер откатывает sndNxt к потере, а
    // собеседник, получив её, подтверждает и всё, что пришло раньше неё. Такой ответ
    // отбрасывался, и один и тот же кусок уходил без конца, пока связь не рвалась.
    if (seqLt(t.sndUna, ack) && seqLe(ack, t.sndMax)) {
        u32 acked = ack - t.sndUna;
        if (t.finQueued && !t.finSent && acked == t.sbufLen + 1) { t.finSent = true; t.finSeq = ack - 1; }
        if (seqLt(t.sndNxt, ack)) t.sndNxt = ack;
        u32 dataAcked = acked;
        if (t.finSent && seqLe(t.finSeq + 1, ack)) dataAcked--;
        if (dataAcked > t.sbufLen) dataAcked = t.sbufLen;
        t.sbufLen -= dataAcked;

        t.shead = (t.shead + dataAcked) % SBUF;
        t.sndUna = ack;
        t.dupAcks = 0;
        t.retries = 0;

        if (t.rttRun && seqLt(t.rttSeq, ack)) {
            u32 r = (u32)(nowMs() - t.rttStart);
            if (!t.srtt) { t.srtt = r; t.rttvar = r / 2; }
            else {
                u32 d = t.srtt > r ? t.srtt - r : r - t.srtt;
                t.rttvar = (3 * t.rttvar + d) / 4;
                t.srtt = (7 * t.srtt + r) / 8;
            }
            t.rttRun = false;
        }
        // Подтверждение нового снимает удвоение, даже если замера времени не было.
        if (t.srtt) {
            t.rto = t.srtt + (4 * t.rttvar > 10 ? 4 * t.rttvar : 10);
            if (t.rto < 200) t.rto = 200;
            if (t.rto > RTO_MAX) t.rto = RTO_MAX;
        }

        if (t.inRec && seqLt(ack, t.recover)) {            // потерян не один кусок: следующий шлём сразу, а не по таймеру
            resendFirst(t);
            t.cwnd = (t.cwnd > acked ? t.cwnd - acked : 0) + t.mss;
        } else if (t.inRec) { t.inRec = false; t.cwnd = t.ssthresh; }
        else if (t.cwnd < t.ssthresh) t.cwnd += acked < t.mss ? acked : t.mss;
        else t.cwnd += (u32)t.mss * t.mss / (t.cwnd ? t.cwnd : 1) + 1;
        if (t.cwnd > 4u * 1024 * 1024) t.cwnd = 4u * 1024 * 1024;
        t.rtoAt = (t.sndUna == t.sndNxt) ? 0 : nowMs() + t.rto;

        if (t.finSent && seqLe(t.finSeq + 1, ack)) {
            if (t.state == FIN_WAIT_1) t.state = FIN_WAIT_2;
            else if (t.state == CLOSING) { t.state = TIME_WAIT; t.timeWaitAt = nowMs() + 2000; }
            else if (t.state == LAST_ACK) { t.state = CLOSED; if (t.appClosed) freeTcb(t); return; }
        }
    } else if (bare && ack == t.sndUna && t.sndNxt != t.sndUna && (win << t.sndShift) == t.sndWnd) {
        // Сегмент с данными повтором не считается: собеседник просто шлёт своё.
        if (t.inRec) t.cwnd += t.mss;
        else if (++t.dupAcks == 3) {
            u32 flight = t.sndNxt - t.sndUna;
            t.ssthresh = flight / 2 > 2u * t.mss ? flight / 2 : 2u * t.mss;
            t.cwnd = t.ssthresh + 3u * t.mss;
            t.inRec = true; t.recover = t.sndMax;
            resendFirst(t);
            t.rttRun = false;
        }
    }

    if (seqLt(t.sndWl1, seq) || (t.sndWl1 == seq && seqLe(t.sndWl2, ack))) {
        t.sndWnd = win << t.sndShift;
        t.sndWl1 = seq; t.sndWl2 = ack;
    }
}
}

void tcpInput(Netif* nif, u32 src, u32 dst, const u8* s, int len) {
    if (len < 20) return;
    u8 ph[12];
    wr32(ph, src); wr32(ph + 4, dst); ph[8] = 0; ph[9] = PROTO_TCP; wr16(ph + 10, (u16)len);
    if (csumFin(csumAdd(csumAdd(0, ph, 12), s, len)) != 0) return;
    u16 sport = rd16(s), dport = rd16(s + 2);
    u32 seq = rd32(s + 4), ack = rd32(s + 8);
    int hl = (s[12] >> 4) * 4;
    u8 fl = s[13];
    u32 win = rd16(s + 14);
    if (hl < 20 || hl > len) return;
    const u8* data = s + hl;
    u32 dlen = (u32)(len - hl);

    Tcb* tp = nullptr;
    for (auto& t : g_tcb)
        if (t.used && t.state != CLOSED && t.lport == dport && t.rport == sport && t.rip == src && t.lip == dst) { tp = &t; break; }
    if (!tp) {
        if ((fl & SYN) && !(fl & (ACK | RST))) { passiveOpen(nif, src, dst, sport, dport, seq, s, hl); return; }
        if (!(fl & RST)) {
            if (fl & ACK) sendRst(dst, src, dport, sport, ack, 0, false);
            else sendRst(dst, src, dport, sport, 0, seq + dlen + ((fl & SYN) ? 1 : 0), true);
        }
        return;
    }
    Tcb& t = *tp;
    t.lastSeen = nowMs();
    ++t.events;

    if (t.state == SYN_SENT) {
        if ((fl & ACK) && ack != t.iss + 1) { if (!(fl & RST)) sendRst(dst, src, dport, sport, ack, 0, false); return; }
        if (fl & RST) { if (fl & ACK) fail(t, "соединение отклонено"); return; }
        if (!(fl & SYN)) return;
        t.irs = seq;
        t.rcvNxt = seq + 1;
        bool ws = false; int shift = 0;
        parseSynOpts(t, s + 20, hl - 20, ws, shift);

        t.sndShift = ws ? shift : 0;
        if (!ws) t.rcvShift = 0;
        if (fl & ACK) {
            t.sndUna = ack;
            t.sndWnd = win;
            t.sndWl1 = seq; t.sndWl2 = ack;
            t.state = ESTABLISHED;
            t.retries = 0; t.rtoAt = 0;
            t.cwnd = 10u * t.mss;
            t.ssthresh = 0xFFFFFFFFu;
            sendAck(t);
            output(t);
        }
        return;
    }

    if (t.state == SYN_RCVD) {
        if (fl & RST) { t.state = CLOSED; freeTcb(t); return; }
        if (fl & SYN) { if (seq == t.irs) sendSeg(t, t.iss, SYN | ACK, nullptr, 0, true); return; }
        if (!(fl & ACK)) return;
        if (ack != t.iss + 1) { sendRst(dst, src, dport, sport, ack, 0, false); return; }
        t.sndUna = ack;
        t.sndWnd = win << t.sndShift;
        t.sndWl1 = seq; t.sndWl2 = ack;
        t.state = ESTABLISHED;
        t.retries = 0; t.rtoAt = 0;
        t.cwnd = 10u * t.mss;
        t.ssthresh = 0xFFFFFFFFu;
        Listener& l = g_lis[t.listener];
        if (l.qn < ACCEPT_QUEUE) { l.q[l.qn++] = (int)(&t - g_tcb); ++l.events; }
        if (!dlen && !(fl & FIN)) return;              // данные в том же сегменте - разберём ниже
    }

    u32 wndBytes = rcvSpace(t);
    bool ok;
    if (dlen == 0) ok = wndBytes == 0 ? seq == t.rcvNxt : (seqLe(t.rcvNxt, seq) && seqLt(seq, t.rcvNxt + wndBytes)) || seq == t.rcvNxt;
    else ok = wndBytes > 0 && (seqLt(seq, t.rcvNxt + wndBytes) && seqLt(t.rcvNxt, seq + dlen + 1));
    if (fl & RST) {
        if (seqLe(t.rcvNxt, seq) && seqLt(seq, t.rcvNxt + (wndBytes ? wndBytes : 1))) fail(t, "соединение сброшено сервером");
        return;
    }
    if (!ok) { sendAck(t); return; }
    if (fl & SYN) { sendRst(dst, src, dport, sport, t.sndNxt, 0, false); fail(t, "неожиданный SYN"); return; }
    if (!(fl & ACK)) return;

    ackUpdate(t, ack, win, seq, !dlen && !(fl & FIN));
    if (!t.used || t.state == CLOSED) return;

    bool fin = fl & FIN;
    bool needAck = false;
    if (dlen || fin) {
        if (t.state == ESTABLISHED || t.state == FIN_WAIT_1 || t.state == FIN_WAIT_2) {
            if (seqLt(seq, t.rcvNxt)) {
                u32 skip = t.rcvNxt - seq;
                if (skip >= dlen) { data += dlen; dlen = 0; seq = t.rcvNxt; }
                else { data += skip; dlen -= skip; seq = t.rcvNxt; }
            }
            if (seq == t.rcvNxt) acceptData(t, data, dlen, fin);
            else stashOoo(t, seq, data, dlen, fin);
        } else if (fin && seq + dlen == t.rcvNxt - 1) {
        }
        needAck = true;
    }
    if (needAck) sendAck(t);
    output(t);
}

void tcpTick() {
    u64 now = nowMs();
    for (auto& t : g_tcb) {
        if (!t.used) continue;
        if (t.state == TIME_WAIT && now >= t.timeWaitAt) { t.state = CLOSED; if (t.appClosed) { freeTcb(t); continue; } }
        if (t.state == CLOSED) { if (t.appClosed) freeTcb(t); continue; }

        if (t.appClosed && now - t.lastSeen > 20000) { freeTcb(t); continue; }
        if (!t.rtoAt || now < t.rtoAt) continue;
        if (t.state == SYN_RCVD) {
            if (++t.retries > 5) { t.state = CLOSED; freeTcb(t); continue; }
            backoff(t);
            sendSeg(t, t.iss, SYN | ACK, nullptr, 0, true);
            t.rtoAt = now + t.rto;
            continue;
        }
        if (++t.retries > (t.state == SYN_SENT ? 5 : home(t) ? RETRIES_HOME : RETRIES)) {
            fail(t, t.state == SYN_SENT ? "сервер не отвечает" : "соединение потеряно (нет подтверждений)");
            continue;
        }
        backoff(t);
        t.rttRun = false;
        if (t.state == SYN_SENT) {
            sendSeg(t, t.iss, SYN, nullptr, 0, true);
            t.rtoAt = now + t.rto;
            continue;
        }

        u32 flight = t.sndNxt - t.sndUna;
        t.ssthresh = flight / 2 > 2u * t.mss ? flight / 2 : 2u * t.mss;
        t.cwnd = t.mss;
        t.inRec = false; t.dupAcks = 0;
        if (t.finSent && seqLe(t.sndUna, t.finSeq)) t.finSent = false;
        t.sndNxt = t.sndUna;
        u32 saveWnd = t.sndWnd;
        if (!t.sndWnd) t.sndWnd = 1;
        output(t);
        t.sndWnd = saveWnd;
        t.rtoAt = now + t.rto;
    }
}

namespace {
void* allocPages(u32 bytes) {
    u64 ph = pmm::allocContiguous((bytes + 4095) / 4096);
    if (!ph) return nullptr;
    void* v = pmm::phys2virt(ph);
    memset(v, 0, bytes);
    return v;
}
}

namespace {
volatile u16 g_redirect = 0;
int connectStart(u32 ip, u16 port, u32 origIp, u16 origPort);
}

void tcpSetRedirect(u16 port) { g_redirect = port; }
u16 tcpRedirectPort() { return g_redirect; }

int tcpConnectStart(u32 ip, u16 port) {
    u16 r = g_redirect;
    if (r && viaVpn(ip)) return connectStart(LOOPBACK_IP, r, ip, port);
    return connectStart(ip, port, 0, 0);
}

int tcpConnectStartDirect(u32 ip, u16 port) { return connectStart(ip, port, 0, 0); }

bool tcpOriginalDst(u16 clientPort, u32* ip, u16* port) {
    Guard g(g_lock);
    for (const Tcb& t : g_tcb) {
        if (!t.used || !t.origPort || t.lport != clientPort || t.rip != LOOPBACK_IP) continue;
        *ip = t.origIp;
        *port = t.origPort;
        return true;
    }
    return false;
}

namespace {
int connectStart(u32 ip, u16 port, u32 origIp, u16 origPort) {
    g_lock.lock();
    u32 hop = 0;
    Netif* nif = routeFor(ip, &hop);
    if (!nif) { g_lock.unlock(); setError("нет маршрута (сеть не подключена)"); return -1; }
    int idx = -1;
    for (int i = 0; i < MAX_OWN; ++i) if (!g_tcb[i].used) { idx = i; break; }
    if (idx < 0) { logFull(); g_lock.unlock(); setError("слишком много соединений"); return -1; }
    Tcb& t = g_tcb[idx];
    t = Tcb{};
    t.used = true;
    t.sbuf = static_cast<u8*>(allocPages(SBUF));
    t.rbuf = static_cast<u8*>(allocPages(RBUF));
    if (!t.sbuf || !t.rbuf) { freeTcb(t); g_lock.unlock(); setError("нет памяти"); return -1; }
    t.lip = nif->ip; t.rip = ip; t.rport = port;
    t.origIp = origIp; t.origPort = origPort;
    // Порт каждый раз случайный; занятый тем же адресом пропускаем.
    for (int tries = 0; tries < 64; ++tries) {
        u16 r;
        tls::randomBytes(&r, sizeof(r));
        g_nextPort = (u16)(49200 + r % 15800);
        bool busy = false;
        for (const Tcb& o : g_tcb) if (&o != &t && o.used && o.lport == g_nextPort) busy = true;
        if (!busy) break;
    }
    t.lport = g_nextPort;
    t.iss = newIss();
    t.sndUna = t.iss; t.sndNxt = t.sndMax = t.iss + 1;
    t.mss = (u16)(nif->mtu - 40);
    t.rto = 1000;
    t.state = SYN_SENT;
    t.lastSeen = nowMs();
    sendSeg(t, t.iss, SYN, nullptr, 0, true);
    armRto(t);
    g_lock.unlock();
    return idx;
}
}

bool tcpPortInUse(u16 port) {
    Guard g(g_lock);
    for (const Listener& l : g_lis) if (l.used && l.port == port) return true;
    return false;
}

void setGuestLan(bool on) { g_guestLan = on; }
bool guestLan() { return g_guestLan; }

int tcpListen(u32 ip, u16 port, int backlog, bool guest) {
    Guard g(g_lock);
    for (const Listener& l : g_lis) if (l.used && l.port == port && (!l.ip || !ip || l.ip == ip)) return -1;
    for (int i = 0; i < MAX_LISTEN; ++i) {
        if (g_lis[i].used) continue;
        g_lis[i] = Listener{};
        g_lis[i].used = true; g_lis[i].guest = guest; g_lis[i].ip = ip; g_lis[i].port = port;
        g_lis[i].backlog = backlog < 1 ? 1 : backlog > ACCEPT_QUEUE ? ACCEPT_QUEUE : backlog;
        return i;
    }
    return -2;
}

void tcpUnlisten(int lid) {
    if (lid < 0 || lid >= MAX_LISTEN) return;
    Guard g(g_lock);
    for (Tcb& t : g_tcb) {
        if (!t.used || t.listener != lid) continue;
        if (t.state != CLOSED) sendRst(t.lip, t.rip, t.lport, t.rport, t.sndNxt, 0, false);
        freeTcb(t);
    }
    g_lis[lid] = Listener{};
}

int tcpAccept(int lid, u32* ip, u16* port) {
    if (lid < 0 || lid >= MAX_LISTEN) return -1;
    Guard g(g_lock);
    Listener& l = g_lis[lid];
    if (!l.used || !l.qn) return -1;
    int idx = l.q[0];
    Tcb& t = g_tcb[idx];
    dequeue(t);
    t.appClosed = false;
    if (ip) *ip = t.rip;
    if (port) *port = t.rport;
    return idx;
}

u32 tcpEvents(int s) { return s >= 0 && s < MAX_SOCK ? __atomic_load_n(&g_tcb[s].events, __ATOMIC_RELAXED) : 0; }
u32 tcpListenEvents(int lid) { return lid >= 0 && lid < MAX_LISTEN ? __atomic_load_n(&g_lis[lid].events, __ATOMIC_RELAXED) : 0; }

int tcpListenPending(int lid) {
    if (lid < 0 || lid >= MAX_LISTEN) return 0;
    Guard g(g_lock);
    return g_lis[lid].used ? g_lis[lid].qn : 0;
}

void tcpLocal(int s, u32* ip, u16* port) {
    if (s < 0 || s >= MAX_SOCK || !g_tcb[s].used) { *ip = 0; *port = 0; return; }
    *ip = g_tcb[s].lip; *port = g_tcb[s].lport;
}

int tcpConnectState(int s) {
    if (s < 0 || s >= MAX_SOCK) return -1;
    int st = g_tcb[s].state;
    return st == ESTABLISHED ? 1 : st == CLOSED ? -1 : 0;
}

void tcpConnectAbort(int s) {
    if (s < 0 || s >= MAX_SOCK) return;
    Tcb& t = g_tcb[s];
    g_lock.lock();
    setError(t.err ? t.err : "время ожидания соединения вышло");
    t.appClosed = true;
    if (t.state != CLOSED) sendRst(t.lip, t.rip, t.lport, t.rport, t.sndNxt, 0, false);
    freeTcb(t);
    g_lock.unlock();
}

namespace {
int waitConnected(int s, int timeoutMs);
}

int tcpConnect(u32 ip, u16 port, int timeoutMs) { return waitConnected(tcpConnectStart(ip, port), timeoutMs); }
int tcpConnectDirect(u32 ip, u16 port, int timeoutMs) { return waitConnected(tcpConnectStartDirect(ip, port), timeoutMs); }

namespace {
int waitConnected(int s, int timeoutMs) {
    if (s < 0) return -1;
    u64 t0 = nowMs();
    for (;;) {
        int st = tcpConnectState(s);
        if (st > 0) return s;
        if (st < 0 || nowMs() - t0 > (u64)timeoutMs) break;
        sched::nap();
    }
    tcpConnectAbort(s);
    return -1;
}
}

int tcpSend(int s, const void* data, int len, int timeoutMs) {
    if (s < 0 || s >= MAX_SOCK || !g_tcb[s].used) return -1;
    Tcb& t = g_tcb[s];
    const u8* p = static_cast<const u8*>(data);
    int sent = 0;
    u64 t0 = nowMs();
    while (sent < len) {
        g_lock.lock();
        if ((t.state != ESTABLISHED && t.state != CLOSE_WAIT) || t.finQueued) {
            setError(t.err ? t.err : "соединение закрыто");
            g_lock.unlock();
            return sent ? sent : -1;
        }
        u32 room = SBUF - t.sbufLen;
        u32 n = (u32)(len - sent) < room ? (u32)(len - sent) : room;
        if (n) {
            u32 pos = (t.shead + t.sbufLen) % SBUF;
            u32 first = SBUF - pos < n ? SBUF - pos : n;
            memcpy(t.sbuf + pos, p + sent, first);
            if (n > first) memcpy(t.sbuf, p + sent + first, n - first);
            t.sbufLen += n;
            sent += (int)n;
            output(t);
            t0 = nowMs();
        }
        g_lock.unlock();
        if (sent < len) {
            if (nowMs() - t0 > (u64)timeoutMs) { setError("сервер не принимает данные"); return sent ? sent : -2; }
            sched::nap();
        }
    }
    return sent;
}

int tcpPoll(int s) {
    if (s < 0 || s >= MAX_SOCK || !g_tcb[s].used) return TCP_POLL_ERR;
    Guard g(g_lock);
    Tcb& t = g_tcb[s];
    int r = 0;
    if (t.rlen || t.rfin) r |= TCP_POLL_IN;
    if (t.rfin) r |= TCP_POLL_HUP;
    if (t.state == CLOSED) r |= TCP_POLL_ERR | TCP_POLL_HUP | TCP_POLL_IN;
    if ((t.state == ESTABLISHED || t.state == CLOSE_WAIT) && t.sbufLen < SBUF && !t.finQueued) r |= TCP_POLL_OUT;
    return r;
}

// shutdown(SHUT_WR): после отправленного - FIN, читать можно дальше. Без него прокси
// (sing-box, любой Go с io.Copy в обе стороны) ждали, пока сервер закроет сам, и
// соединения копились до конца мест.
void tcpShutdownWrite(int s) {
    if (s < 0 || s >= MAX_SOCK) return;
    Guard g(g_lock);
    Tcb& t = g_tcb[s];
    if (!t.used || t.finQueued) return;
    if (t.state == ESTABLISHED || t.state == CLOSE_WAIT) {
        t.finQueued = true;
        ++t.events;
        output(t);
    }
}

void tcpDebug(int s, u32* unacked, u32* queued, u32* sndWnd, u32* state) {
    *unacked = *queued = *sndWnd = *state = 0;
    if (s < 0 || s >= MAX_SOCK || !g_tcb[s].used) return;
    Guard g(g_lock);
    const Tcb& t = g_tcb[s];
    *unacked = t.sndNxt - t.sndUna; *queued = t.sbufLen; *sndWnd = t.sndWnd; *state = (u32)t.state;
}

int tcpAvailable(int s) {
    if (s < 0 || s >= MAX_SOCK || !g_tcb[s].used) return 0;
    return (int)g_tcb[s].rlen;
}

int tcpRecv(int s, void* buf, int cap, int timeoutMs) {
    if (s < 0 || s >= MAX_SOCK || !g_tcb[s].used) return -1;
    Tcb& t = g_tcb[s];
    u8* out = static_cast<u8*>(buf);
    u64 t0 = nowMs();
    for (;;) {
        g_lock.lock();
        if (t.rlen) {
            u32 n = (u32)cap < t.rlen ? (u32)cap : t.rlen;
            for (u32 i = 0; i < n; ++i) out[i] = t.rbuf[(t.rhead + i) % RBUF];
            t.rhead = (t.rhead + n) % RBUF;
            t.rlen -= n;

            if (t.lastAdvWnd < 4u * t.mss && rcvSpace(t) >= 4u * t.mss &&
                (t.state == ESTABLISHED || t.state == FIN_WAIT_1 || t.state == FIN_WAIT_2)) sendAck(t);
            g_lock.unlock();
            return (int)n;
        }
        if (t.rfin) { g_lock.unlock(); return 0; }
        if (t.state == CLOSED) { setError(t.err ? t.err : "соединение закрыто"); g_lock.unlock(); return -1; }
        g_lock.unlock();
        if (nowMs() - t0 > (u64)timeoutMs) { setError("сервер молчит"); return -2; }
        sched::nap();
    }
}

void tcpClose(int s) {
    if (s < 0 || s >= MAX_SOCK) return;
    Guard g(g_lock);
    Tcb& t = g_tcb[s];
    if (!t.used) return;
    t.appClosed = true;
    if (t.state == ESTABLISHED || t.state == CLOSE_WAIT) {
        t.finQueued = true;
        output(t);
    } else if (t.state == SYN_SENT || t.state == CLOSED) {
        freeTcb(t);
    }
}

int sockets(Socket* out, int max) {
    static const char* const NAMES[] = { "CLOSED", "SYN-SENT", "ESTAB", "FIN-WAIT-1", "FIN-WAIT-2", "CLOSING", "TIME-WAIT", "CLOSE-WAIT", "LAST-ACK", "SYN-RECV" };
    Guard g(g_lock);
    int n = 0;
    for (const Listener& l : g_lis)
        if (l.used && n < max) out[n++] = { "LISTEN", true, l.ip, 0, l.port, 0, (u32)l.backlog, (u32)l.qn };
    for (const Tcb& t : g_tcb)
        if (t.used && n < max) out[n++] = { NAMES[t.state], false, t.lip, t.rip, t.lport, t.rport, t.sbufLen, t.rlen };
    return n;
}
}
