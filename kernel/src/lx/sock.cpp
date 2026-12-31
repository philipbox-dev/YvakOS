// ЫвакОС - сокеты программ Linux.
// AF_UNIX: потоковые, SOCK_SEQPACKET и датаграммы целиком в ядре, с передачей
// дескрипторов (SCM_RIGHTS) - на этом стоят IPC WebKit и Wayland. AF_INET: TCP-клиент
// и UDP поверх сетевого стека ЫвакОС (net::). Ожидание - уступая процессор (waitTick).
#include "internal.hpp"
#include "../net/tls.hpp"
#include "path.hpp"
#include "sock.hpp"
#include "netlink_msg.hpp"
#include "../fs/ramfs.hpp"
#include "../mem/heap.hpp"
#include "../net/net.hpp"
#include "../lib/string.h"
#include "../lib/new.hpp"
#include "../lib/klog.hpp"

namespace yvak::lx {
extern bool g_ttyToLog;
namespace {
constexpr int AF_UNIX = 1, AF_INET = 2, AF_INET6 = 10, AF_NETLINK = 16;
constexpr int NETLINK_ROUTE = 0;
constexpr int ST_STREAM = 1, ST_DGRAM = 2, ST_RAW = 3, ST_SEQPACKET = 5;
constexpr int SOCK_NONBLOCK = 0x800, SOCK_CLOEXEC = 0x80000, O_NONBLOCK = 0x800;
constexpr int MSG_PEEK = 2, MSG_TRUNC = 0x20, MSG_DONTWAIT = 0x40, MSG_NOSIGNAL = 0x4000,
              MSG_CTRUNC = 8, MSG_CMSG_CLOEXEC = 0x40000000;
constexpr int E_NOTSOCK = 88, E_MSGSIZE = 90, E_PROTOTYPE = 91, E_PROTONOSUPPORT = 93, E_AFNOSUPPORT = 97, E_ADDRINUSE = 98,
              E_NETUNREACH = 101, E_CONNRESET = 104, E_ISCONN = 106, E_NOTCONN = 107, E_CONNREFUSED = 111,
              E_INPROGRESS = 115, E_ALREADY = 114;
constexpr int POLLIN = 1, POLLOUT = 4, POLLERR = 8, POLLHUP = 16, POLLRDHUP = 0x2000;
constexpr u32 UNIX_CAP = 256 * 1024;
constexpr int MAX_MSG_FDS = 32;
constexpr int UDP_QUEUE = 32;
constexpr int MAX_UDP = 64;
constexpr u16 UDP_FIRST = 32768, UDP_LAST = 40959;
constexpr u64 CONNECT_US = 30ull * 1000000;

struct Msg {
    Msg* next = nullptr;
    u32 len = 0, off = 0;
    Fd* fds[MAX_MSG_FDS];
    int nfds = 0;
    u8* data = nullptr;
    char from[110];                  // имя отправителя (датаграммы)
    int fromLen = 0;
    int credPid = 0;                 // SCM_CREDENTIALS: pid отправителя, 0 - не слали
};

enum UState : u8 { US_NEW, US_LISTEN, US_CONNECTED };

struct USock {
    int type = ST_STREAM;
    UState state = US_NEW;
    USock* peer = nullptr;
    bool peerGone = false, rdShut = false, wrShut = false;
    Msg* head = nullptr;
    Msg* tail = nullptr;
    u32 queued = 0;
    char name[110] = {};             // ключ: путь Linux или "\0абстрактное"
    int nameLen = 0;
    USock* backlog[64] = {};
    int nback = 0, backMax = 0;
    USock* nextBound = nullptr;
    int ownerPid = 0;
    bool passCred = false;           // SO_PASSCRED: к каждому сообщению - pid отправителя
    u32 seq = 0;                     // поступлений: новое сообщение или подключение (EPOLLET)
};

struct Dgram { u32 ip; u16 port; u16 len; u8 data[1500]; };

// NETLINK_ROUTE: ответы ядра лежат готовыми датаграммами (см. netlink_msg.hpp).
struct NlSock {
    static constexpr u32 CAP = 64 * 1024, DGRAM = 4096;
    static constexpr int MAX_D = 64;
    u8 buf[CAP];
    u32 len = 0;
    u32 dlen[MAX_D] = {};
    int nd = 0;
    u32 pid = 0, groups = 0;
};

struct Sock {
    int family = AF_UNIX, type = ST_STREAM;
    USock* u = nullptr;
    NlSock* nl = nullptr;
    // AF_INET и AF_INET6 (IPv6 - адреса, отображённые на IPv4: ::ffff:a.b.c.d, ::1, ::)
    int tcp = -1;
    int lis = -1;                    // слушающий TCP (net::tcpListen)
    u32 lip = 0;                     // адрес из bind
    bool connecting = false;
    int connErr = 0;
    u64 connStart = 0;
    u64 bytesIn = 0, bytesOut = 0, lastIn = 0;   // для linux debug
    u32 rip = 0;
    u16 rport = 0, lport = 0;
    Lock qlk;
    Dgram* q = nullptr;              // UDP: кольцо входящих
    int qh = 0, qn = 0;
    bool chosen = false;             // UDP: порт выбрала сама программа, это сервер
    u32 told[8] = {};                // UDP: кому писали сами, от тех ответ и ждём
    u8 toldAt = 0;
    u32 qin = 0;                     // UDP: сколько датаграмм пришло (EPOLLET)
};

Lock g_ulk;                          // все AF_UNIX под одним замком: проще и без взаимных блокировок
USock* g_bound = nullptr;
Lock g_udpLk;
Sock* g_udp[MAX_UDP];

template <class T> T* make() { void* m = heap::kmalloc(sizeof(T)); return m ? new (m) T() : nullptr; }
Sock* sockOf(Fd* f) { return f && f->kind == FD_SOCK ? static_cast<Sock*>(f->obj) : nullptr; }
bool nonblock(Fd* f, int flags) { return (f->flags & O_NONBLOCK) || (flags & MSG_DONTWAIT); }

void freeMsgs(Msg* m) {
    while (m) {
        Msg* n = m->next;
        for (int i = 0; i < m->nfds; ++i) fdPut(m->fds[i]);
        if (m->data) heap::kfree(m->data);
        heap::kfree(m);
        m = n;
    }
}

// ---- AF_UNIX ----
// Имя из sockaddr_un. Путь - в абсолютный путь Linux, абстрактное - как есть.
int unixName(Proc* p, u64 uaddr, u64 alen, char* out, int& outLen) {
    if (alen < 3 || alen > 110) return -E_INVAL;
    u8 sa[110];
    if (!copyIn(p, sa, uaddr, alen)) return -E_FAULT;
    u16 fam; memcpy(&fam, sa, 2);
    if (fam != AF_UNIX) return -E_AFNOSUPPORT;
    int n = (int)alen - 2;
    if (sa[2] == 0) { memcpy(out, sa + 2, (u64)n); outLen = n; return 0; }
    char path[110];
    int l = 0;
    while (l < n && sa[2 + l]) { path[l] = (char)sa[2 + l]; ++l; }
    path[l] = 0;
    char abs[PATH_CAP];
    int r = linuxPathOf(p, AT_FDCWD, path, abs);
    if (r) return r;
    outLen = (int)strlen(abs);
    if (outLen >= 110) return -E_RANGE;
    memcpy(out, abs, (u64)outLen + 1);
    return 0;
}

USock* findBound(const char* name, int len) {
    for (USock* u = g_bound; u; u = u->nextBound)
        if (u->nameLen == len && !memcmp(u->name, name, (u64)len)) return u;
    return nullptr;
}

void unbind(USock* u) {
    for (USock** pp = &g_bound; *pp; pp = &(*pp)->nextBound)
        if (*pp == u) { *pp = u->nextBound; break; }
    u->nameLen = 0;
}

// Закрыть AF_UNIX: соседу - конец, очередь и необработанные подключения - прочь.
void unixClose(USock* u) {
    Msg* drop = nullptr;
    USock* pend[64];
    int npend = 0;
    {
        Guard g(g_ulk);
        if (u->nameLen) unbind(u);
        if (u->peer) { u->peer->peer = nullptr; u->peer->peerGone = true; }
        drop = u->head; u->head = u->tail = nullptr;
        for (int i = 0; i < u->nback; ++i) {
            USock* s = u->backlog[i];
            if (s->peer) { s->peer->peer = nullptr; s->peer->peerGone = true; }
            pend[npend++] = s;
        }
        u->nback = 0;
    }
    freeMsgs(drop);
    for (int i = 0; i < npend; ++i) { freeMsgs(pend[i]->head); heap::kfree(pend[i]); }
    heap::kfree(u);
    lxKick();
}

i64 unixSend(Task* t, Fd* f, USock* u, const u8* data, u64 n, Fd** fds, int nfds, const char* to, int toLen, int flags, int credPid = 0) {
    bool msgType = u->type != ST_STREAM;
    if (msgType && n > UNIX_CAP) return -E_MSGSIZE;
    int spins = 0;
    for (;;) {
        {
            Guard g(g_ulk);
            USock* dst = u->peer;
            if (toLen && u->type == ST_DGRAM) dst = findBound(to, toLen);
            if (!dst) {
                if (toLen) return -E_CONNREFUSED;
                if (u->peerGone || u->wrShut) { if (!(flags & MSG_NOSIGNAL) && t) sendSignal(t->proc, t, 13); return -E_PIPE; }
                return -E_NOTCONN;
            }
            if (dst->rdShut) { if (!(flags & MSG_NOSIGNAL) && t) sendSignal(t->proc, t, 13); return -E_PIPE; }
            u64 room = UNIX_CAP > dst->queued ? UNIX_CAP - dst->queued : 0;
            u64 take = msgType ? (room >= n ? n : 0) : (n < room ? n : room);
            if (take || (!n && room)) {
                Msg* m = make<Msg>();
                u8* buf = take ? static_cast<u8*>(heap::kmalloc(take)) : nullptr;
                if (!m || (take && !buf)) { if (m) heap::kfree(m); return -E_NOMEM; }
                if (take) memcpy(buf, data, take);
                m->data = buf; m->len = (u32)take;
                for (int i = 0; i < nfds; ++i) { fdRef(fds[i]); m->fds[m->nfds++] = fds[i]; }
                if (u->nameLen) { memcpy(m->from, u->name, (u64)u->nameLen); m->fromLen = u->nameLen; }
                m->credPid = credPid ? credPid : (dst->passCred && t ? t->proc->pid : 0);
                if (dst->tail) dst->tail->next = m; else dst->head = m;
                dst->tail = m;
                dst->queued += (u32)take;
                ++dst->seq;
                lxKick();
                return (i64)take;
            }
        }
        if (nonblock(f, flags)) return -E_AGAIN;
        if (waitTick(t, spins)) return -E_INTR;
    }
}

// Принять: данные в buf, дескрипторы в fds (с новой ссылкой каждая).
i64 unixRecv(Task* t, Fd* f, USock* u, u8* buf, u64 n, Fd** fds, int& nfds, int flags, int& outFlags, char* from, int& fromLen, int* cred = nullptr) {
    nfds = 0; outFlags = 0; fromLen = 0;
    if (cred) *cred = 0;
    int spins = 0;
    for (;;) {
        Msg* freeList = nullptr;
        i64 result = 0;
        bool have = false;
        {
            Guard g(g_ulk);
            if (u->head) {
                have = true;
                u64 got = 0;
                bool peek = flags & MSG_PEEK;
                Msg* m = u->head;
                if (m->fromLen) { memcpy(from, m->from, (u64)m->fromLen); fromLen = m->fromLen; }
                if (cred && m->credPid) *cred = m->credPid;
                if (u->type != ST_STREAM) {
                    u64 avail = m->len;
                    got = avail < n ? avail : n;
                    memcpy(buf, m->data, got);
                    if (avail > n) outFlags |= MSG_TRUNC;
                    for (int i = 0; i < m->nfds; ++i) { fds[nfds++] = m->fds[i]; if (peek) fdRef(m->fds[i]); }
                    if (!peek) {
                        m->nfds = 0;
                        u->head = m->next; if (!u->head) u->tail = nullptr;
                        u->queued -= m->len;
                        if (u->peer) ++u->peer->seq;   // у писателя освободилось место
                        m->next = nullptr; freeList = m;
                    }
                    if (flags & MSG_TRUNC) got = avail;
                } else {
                    // Поток: склеиваем сообщения, но не через границу с дескрипторами.
                    while (m && got < n) {
                        // Дескрипторы берём только из одного сообщения за раз: пустые сообщения
                        // с SCM_RIGHTS не двигают got, и массив fds на стеке переполнялся.
                        if (m->nfds && (got || nfds)) break;
                        u64 avail = m->len - m->off;
                        u64 k = avail < n - got ? avail : n - got;
                        memcpy(buf + got, m->data + m->off, k);
                        got += k;
                        for (int i = 0; i < m->nfds; ++i) { fds[nfds++] = m->fds[i]; if (peek) fdRef(m->fds[i]); }
                        if (!peek) {
                            m->nfds = 0;
                            m->off += (u32)k;
                            u->queued -= (u32)k;
                            if (u->peer) ++u->peer->seq;
                            if (m->off == m->len) {
                                u->head = m->next; if (!u->head) u->tail = nullptr;
                                m->next = freeList; freeList = m;
                                m = u->head;
                            } else break;
                        } else { m = m->next; }
                    }
                }
                result = (i64)got;
            } else if (u->peerGone || u->rdShut || (u->type != ST_DGRAM && u->state == US_CONNECTED && !u->peer)) return 0;
            else if (u->state != US_CONNECTED && u->type != ST_DGRAM) return -E_NOTCONN;
        }
        freeMsgs(freeList);                  // вне замка: среди дескрипторов могут быть сокеты
        if (have) { lxKick(); return result; }
        if (nonblock(f, flags)) return -E_AGAIN;
        if (waitTick(t, spins)) return -E_INTR;
    }
}

int unixPoll(USock* u) {
    Guard g(g_ulk);
    if (u->state == US_LISTEN) return u->nback ? POLLIN : 0;
    int m = 0;
    if (u->head) m |= POLLIN;
    if (u->peerGone) m |= POLLIN | POLLHUP | POLLRDHUP;
    if (u->rdShut) m |= POLLIN | POLLRDHUP;
    if (u->peer && !u->peer->rdShut && u->peer->queued < UNIX_CAP) m |= POLLOUT;
    if (u->type == ST_DGRAM && !u->peer && !u->peerGone) m |= POLLOUT;
    if (u->state == US_NEW && u->type != ST_DGRAM) m |= POLLOUT | POLLHUP;
    return m;
}

// ---- AF_INET ----
void dnsLog(const char* dir, u16 lport, const u8* d, int len) {
    if (!g_ttyToLog || len < 13) return;
    char name[96]; int o = 0, i = 12;
    while (i < len && d[i] && o < 90) {
        int l = d[i++];
        for (int k = 0; k < l && i < len && o < 90; ++k) name[o++] = (char)d[i++];
        name[o++] = '.';
    }
    name[o] = 0;
    u16 qt = i + 2 < len ? (u16)(d[i + 1] << 8 | d[i + 2]) : 0;
    klog::f("lx: dns %s id %u порт %u %s тип %u ответов %u код %u\n", dir, (unsigned)(d[0] << 8 | d[1]), (unsigned)lport,
            name, (unsigned)qt, (unsigned)(d[6] << 8 | d[7]), (unsigned)(d[3] & 15));
}

bool udpHook(u32 src, u32 dst, u16 sport, u16 dport, const u8* data, int len) {
    if (sport == 53) dnsLog("<-", dport, data, len);
    Guard g(g_udpLk);
    for (Sock* s : g_udp) {
        if (!s || s->lport != dport) continue;
        // Как в Linux: сокет на 127.0.0.1 из сети не слышен, а после connect говорит только со своим.
        if (s->lip && s->lip != dst && dst != 0xFFFFFFFFu) continue;
        if (s->rport && (s->rport != sport || (s->rip != src && (s->rip >> 24) != 127))) return true;
        if (s->chosen && !net::guestLan() && (src >> 24) != 127 && src != dst) {
            bool asked = false;
            for (u32 a : s->told) if (a == src) asked = true;
            if (!asked) return true;
        }
        Guard q(s->qlk);
        if (s->qn < UDP_QUEUE && len <= 1500) {
            Dgram& d = s->q[(s->qh + s->qn) % UDP_QUEUE];
            d.ip = src; d.port = sport; d.len = (u16)len;
            memcpy(d.data, data, (u64)len);
            ++s->qn;
            ++s->qin;
            lxKick();
        }
        return true;
    }
    return false;
}

bool udpBind(Sock* s, u16 port) {
    static bool hooked = false;
    if (!hooked) { net::setUdpHook(udpHook); hooked = true; }
    if (!s->q) { s->q = static_cast<Dgram*>(heap::kmalloc(sizeof(Dgram) * UDP_QUEUE)); if (!s->q) return false; }
    Guard g(g_udpLk);
    if (!port) {
        for (int tries = 0; tries < 8192 && !port; ++tries) {
            u16 c;                                  // случайный: по нему угадывают ответ DNS
            net::tls::randomBytes(&c, sizeof(c));
            c = (u16)(UDP_FIRST + c % (UDP_LAST - UDP_FIRST + 1));
            bool used = false;
            for (Sock* o : g_udp) if (o && o->lport == c) used = true;
            if (!used) port = c;
        }
    } else for (Sock* o : g_udp) if (o && o->lport == port) return false;
    if (!port) return false;
    for (Sock*& slot : g_udp) if (!slot) { slot = s; s->lport = port; return true; }
    return false;
}

void udpUnbind(Sock* s) {
    Guard g(g_udpLk);
    for (Sock*& slot : g_udp) if (slot == s) slot = nullptr;
}

bool isInet(const Sock* s) { return s->family == AF_INET || s->family == AF_INET6; }

// Адрес из sockaddr_in или sockaddr_in6. IPv6 своего у стека нет: годятся адреса,
// отображённые на IPv4 (::ffff:a.b.c.d), ::1 (это 127.0.0.1) и :: (любой). Остальное -
// ENETUNREACH: программа (WebKit, glib) тогда сразу пробует IPv4 того же сервера.
int sockIn(Proc* p, u64 uaddr, u64 alen, u32& ip, u16& port) {
    u8 sa[28];
    if (alen < 8 || !copyIn(p, sa, uaddr, 8)) return -E_INVAL;
    u16 fam = (u16)(sa[0] | (sa[1] << 8));
    port = (u16)((sa[2] << 8) | sa[3]);
    if (fam == AF_INET) {
        ip = ((u32)sa[4] << 24) | ((u32)sa[5] << 16) | ((u32)sa[6] << 8) | sa[7];
        return 0;
    }
    if (fam != AF_INET6) return -E_AFNOSUPPORT;
    if (alen < 24 || !copyIn(p, sa, uaddr, 24)) return -E_INVAL;
    const u8* a = sa + 8;
    bool zero10 = true;
    for (int i = 0; i < 10; ++i) if (a[i]) zero10 = false;
    u32 tail = ((u32)a[12] << 24) | ((u32)a[13] << 16) | ((u32)a[14] << 8) | a[15];
    if (zero10 && a[10] == 0xFF && a[11] == 0xFF) { ip = tail; return 0; }       // ::ffff:a.b.c.d
    if (zero10 && !a[10] && !a[11] && (tail == 0 || tail == 1)) { ip = tail ? 0x7F000001 : 0; return 0; }   // :: и ::1
    return -101;                                                                 // ENETUNREACH
}
bool inetAddr(Proc* p, u64 uaddr, u64 alen, u32& ip, u16& port) { return sockIn(p, uaddr, alen, ip, port) == 0; }

// Адрес для программы в виде семейства сокета. Длина записанного.
u32 putAddr(const Sock* s, u8* sa, u32 ip, u16 port) {
    if (s->family == AF_INET6) {
        memset(sa, 0, 28);
        sa[0] = AF_INET6; sa[2] = (u8)(port >> 8); sa[3] = (u8)port;
        u8* a = sa + 8;
        if (ip == 0x7F000001) a[15] = 1;                                         // ::1
        else if (ip) { a[10] = a[11] = 0xFF; a[12] = (u8)(ip >> 24); a[13] = (u8)(ip >> 16); a[14] = (u8)(ip >> 8); a[15] = (u8)ip; }
        return 28;
    }
    memset(sa, 0, 16);
    sa[0] = AF_INET; sa[2] = (u8)(port >> 8); sa[3] = (u8)port;
    sa[4] = (u8)(ip >> 24); sa[5] = (u8)(ip >> 16); sa[6] = (u8)(ip >> 8); sa[7] = (u8)ip;
    return 16;
}

void netLog(const char* what, Sock* s, int v) {
    if (!g_ttyToLog) return;
    char ip[20]; net::ipStr(s->rip, ip);
    klog::f("lx: tcp %s %s:%u (%d) за %u мс\n", what, ip, (unsigned)s->rport, v, (unsigned)((monoUs() - s->connStart) / 1000));
}

// Состояние неблокирующего connect: 1 готово, 0 ждём, <0 ошибка.
int tcpProgress(Sock* s) {
    if (!s->connecting) return s->tcp >= 0 ? 1 : (s->connErr ? -s->connErr : -E_NOTCONN);
    int st = net::tcpConnectState(s->tcp);
    if (st == 1) { s->connecting = false; netLog("есть", s, s->tcp); return 1; }
    if (st < 0 || monoUs() - s->connStart > CONNECT_US) {
        netLog(st < 0 ? "отказ" : "срок вышел", s, st);
        net::tcpConnectAbort(s->tcp);
        s->tcp = -1; s->connecting = false;
        s->connErr = st < 0 ? E_CONNREFUSED : E_TIMEDOUT;
        return -s->connErr;
    }
    return 0;
}

i64 inetConnect(Task* t, Fd* f, Sock* s, u32 ip, u16 port) {
    if (s->type == ST_DGRAM) {
        if (!s->lport && !udpBind(s, 0)) return -E_AGAIN;
        s->rip = ip; s->rport = port;
        return 0;
    }
    if (s->tcp >= 0) return s->connecting ? -E_ALREADY : -E_ISCONN;
    bool local = (ip >> 24) == 127;
    if (!local && !net::online()) return -E_NETUNREACH;
    bool direct = t && t->proc && t->proc->vpnDirect;
    s->tcp = direct ? net::tcpConnectStartDirect(ip, port) : net::tcpConnectStart(ip, port);
    s->rip = ip; s->rport = port; s->connStart = monoUs();
    if (s->tcp < 0) { netLog("нет места", s, s->tcp); return -E_NETUNREACH; }
    s->connecting = true; s->connStart = monoUs();
    s->rip = ip; s->rport = port; s->connErr = 0;
    if (f->flags & O_NONBLOCK) return -E_INPROGRESS;
    int spins = 0;
    for (;;) {
        int r = tcpProgress(s);
        if (r == 1) return 0;
        if (r < 0) { s->connErr = 0; return r; }
        if (waitTick(t, spins)) return -E_INTR;
    }
}

i64 inetSend(Task* t, Fd* f, Sock* s, const u8* data, u64 n, u32 ip, u16 port, bool haveAddr, int flags) {
    if (s->type == ST_DGRAM) {
        if (!haveAddr) { if (!s->rport) return -89; ip = s->rip; port = s->rport; }   // EDESTADDRREQ
        if (!s->lport && !udpBind(s, 0)) return -E_AGAIN;
        if (n > 1472) return -E_MSGSIZE;
        { bool was = false; for (u32 a : s->told) if (a == ip) was = true; if (!was) s->told[s->toldAt++ & 7] = ip; }
        if (port == 53) dnsLog("->", s->lport, data, (int)n);
        return net::udpSendTo(ip, s->lport, port, data, (int)n) ? (i64)n : -E_NETUNREACH;
    }
    int spins = 0;
    for (;;) {
        int pr = tcpProgress(s);
        if (pr < 0) return pr == -E_NOTCONN ? -E_NOTCONN : -E_PIPE;
        if (pr == 1) {
            int m = net::tcpPoll(s->tcp);
            if (m & net::TCP_POLL_ERR) { if (!(flags & MSG_NOSIGNAL) && t) sendSignal(t->proc, t, 13); return -E_PIPE; }
            if (m & net::TCP_POLL_OUT) {
                int r = net::tcpSend(s->tcp, data, (int)(n > (1u << 30) ? (1u << 30) : n), 0);
                if (r > 0) { s->bytesOut += (u64)r; return r; }
                if (r < 0) return -E_CONNRESET;
            }
        }
        if (nonblock(f, flags)) return -E_AGAIN;
        if (waitTick(t, spins)) return -E_INTR;
    }
}

i64 inetRecv(Task* t, Fd* f, Sock* s, u8* buf, u64 n, int flags, u32& ip, u16& port) {
    int spins = 0;
    for (;;) {
        if (s->type == ST_DGRAM) {
            if (s->q) {
                Guard g(s->qlk);
                if (s->qn) {
                    Dgram& d = s->q[s->qh];
                    u64 k = d.len < n ? d.len : n;
                    memcpy(buf, d.data, k);
                    ip = d.ip; port = d.port;
                    if (!(flags & MSG_PEEK)) { s->qh = (s->qh + 1) % UDP_QUEUE; --s->qn; }
                    return (flags & MSG_TRUNC) ? d.len : (i64)k;
                }
            }
        } else {
            int pr = tcpProgress(s);
            if (pr < 0) return pr == -E_NOTCONN ? -E_NOTCONN : -E_CONNRESET;
            if (pr == 1) {
                int m = net::tcpPoll(s->tcp);
                if (m & net::TCP_POLL_IN) {
                    int r = net::tcpRecv(s->tcp, buf, (int)(n > (1u << 30) ? (1u << 30) : n), 0);
                    if (r >= 0) { ip = s->rip; port = s->rport; s->bytesIn += (u64)r; if (r) s->lastIn = monoUs(); return r; }
                    if (r == -1) return (m & net::TCP_POLL_HUP) ? 0 : -E_CONNRESET;
                }
            }
        }
        if (nonblock(f, flags)) return -E_AGAIN;
        if (waitTick(t, spins)) return -E_INTR;
    }
}

int inetPoll(Sock* s) {
    if (s->type == ST_DGRAM) {
        int m = POLLOUT;
        if (s->q) { Guard g(s->qlk); if (s->qn) m |= POLLIN; }
        return m;
    }
    if (s->lis >= 0) return net::tcpListenPending(s->lis) ? POLLIN : 0;
    int pr = tcpProgress(s);
    if (pr == 0) return 0;
    if (pr < 0) return s->connErr ? POLLOUT | POLLERR | POLLHUP : POLLOUT | POLLHUP;
    int t = net::tcpPoll(s->tcp), m = 0;
    if (t & net::TCP_POLL_IN) m |= POLLIN;
    if (t & net::TCP_POLL_OUT) m |= POLLOUT;
    if (t & net::TCP_POLL_HUP) m |= POLLRDHUP;
    if (t & net::TCP_POLL_ERR) m |= POLLERR | POLLHUP;
    return m;
}
// ---- AF_NETLINK (NETLINK_ROUTE, только чтение) ----
Lock g_nlLk;
u32 g_nlNextPid = 0x40000000;

int nlSnapshot(nl::Iface* ifs, int cap, nl::Route* rs, int rcap, int& nr) {
    int n = 0;
    nr = 0;
    if (n < cap) {
        nl::Iface& lo = ifs[n++];
        lo = nl::Iface{};
        lo.index = 1; memcpy(lo.name, "lo", 3); lo.mtu = 65536; lo.up = true; lo.loopback = true;
        lo.ip = 0x7F000001; lo.prefix = 8;
    }
    for (int i = 0; i < net::ifCount() && n < cap; ++i) {
        net::Netif* x = net::ifAt(i);
        nl::Iface& f = ifs[n++];
        f = nl::Iface{};
        f.index = (u32)i + 2;
        for (int k = 0; k < 15 && x->name[k]; ++k) f.name[k] = x->name[k];
        memcpy(f.mac, x->mac, 6);
        f.mtu = (u32)x->mtu;
        f.up = x->link;
        if (x->configured) {
            f.ip = x->ip;
            u8 bits = 0;
            for (u32 m = x->mask; m & 0x80000000u; m <<= 1) ++bits;
            f.prefix = bits;
            if (nr < rcap && x->mask) rs[nr++] = nl::Route{ x->ip & x->mask, bits, 0, f.index };
            if (nr < rcap && x->gw && x == net::primary()) rs[nr++] = nl::Route{ 0, 0, x->gw, f.index };
        }
    }
    return n;
}

i64 nlSend(NlSock* q, const u8* data, u64 n) {
    static nl::Iface ifs[16];
    static nl::Route rs[32];
    static u8 out[32 * 1024];
    Guard g(g_nlLk);
    int nr = 0;
    int nifs = nlSnapshot(ifs, 16, rs, 32, nr);
    for (u64 off = 0; off + 16 <= n;) {
        u32 len = nl::detail::get32(data + off);
        if (len < 16 || off + len > n) break;
        u32 got = nl::answer(data + off, len, q->pid, ifs, nifs, rs, nr, out, sizeof out);
        // Ответ режем на датаграммы не длиннее страницы: Go читает буфером в 4096 байт.
        for (u32 at = 0; at < got;) {
            u32 k = nl::chunk(out + at, got - at, NlSock::DGRAM);
            if (q->nd >= NlSock::MAX_D || q->len + k > NlSock::CAP) break;
            memcpy(q->buf + q->len, out + at, k);
            q->len += k;
            q->dlen[q->nd++] = k;
            at += k;
        }
        off += (len + 3) & ~3u;
    }
    return (i64)n;
}

i64 nlRecv(Task* t, Fd* f, NlSock* q, u8* buf, u64 n, int flags, int& outFlags) {
    int spins = 0;
    for (;;) {
        {
            Guard g(g_nlLk);
            if (q->nd) {
                u32 d = q->dlen[0];
                u64 k = d < n ? d : n;
                memcpy(buf, q->buf, k);
                if (d > n) outFlags |= MSG_TRUNC;
                if (!(flags & MSG_PEEK)) {
                    memmove(q->buf, q->buf + d, q->len - d);
                    q->len -= d;
                    for (int i = 1; i < q->nd; ++i) q->dlen[i - 1] = q->dlen[i];
                    --q->nd;
                }
                return (flags & MSG_TRUNC) ? (i64)d : (i64)k;
            }
        }
        // Событий нет: подписчик ждёт вечно, но сигнал его будит.
        if (nonblock(f, flags)) return -E_AGAIN;
        if (waitTick(t, spins)) return -E_INTR;
    }
}

u32 nlAddr(const NlSock* q, u8* sa, bool kernel) {
    memset(sa, 0, 12);
    u16 fam = AF_NETLINK;
    memcpy(sa, &fam, 2);
    u32 pid = kernel ? 0 : q->pid;
    memcpy(sa + 4, &pid, 4);
    if (!kernel) memcpy(sa + 8, &q->groups, 4);
    return 12;
}
}  // namespace

// ---- общее для fdRead/fdWrite/poll/close ----
Fd* sockNew(int family, int type, int flags) {
    Fd* f = fdNew(FD_SOCK);
    Sock* s = make<Sock>();
    if (!f || !s) { if (f) heap::kfree(f); if (s) heap::kfree(s); return nullptr; }
    s->family = family; s->type = type;
    if (family == AF_UNIX) {
        s->u = make<USock>();
        if (!s->u) { heap::kfree(s); heap::kfree(f); return nullptr; }
        s->u->type = type;
    }
    if (family == AF_NETLINK) {
        s->nl = make<NlSock>();
        if (!s->nl) { heap::kfree(s); heap::kfree(f); return nullptr; }
        Guard g(g_nlLk);
        s->nl->pid = g_nlNextPid++;
    }
    f->obj = s;
    f->flags = 2 | (flags & SOCK_NONBLOCK);
    return f;
}

void sockClose(Fd* f) {
    Sock* s = sockOf(f);
    if (!s) return;
    if (s->u) unixClose(s->u);
    if (s->nl) heap::kfree(s->nl);
    if (s->tcp >= 0 && g_ttyToLog) {
        char ip[20]; net::ipStr(s->rip, ip);
        u64 now = monoUs();
        klog::f("lx: tcp закрыт %s:%u, отдано %u, принято %u, жил %u мс, тишина %u мс, в буфере %d, poll %x\n", ip, (unsigned)s->rport,
                (unsigned)s->bytesOut, (unsigned)s->bytesIn, (unsigned)((now - s->connStart) / 1000),
                (unsigned)((now - (s->lastIn ? s->lastIn : s->connStart)) / 1000),
                net::tcpAvailable(s->tcp), (unsigned)net::tcpPoll(s->tcp));
        u32 ua, qd, sw, st; net::tcpDebug(s->tcp, &ua, &qd, &sw, &st);
        klog::f("lx:   не подтверждено %u, в очереди %u, окно %u, состояние %u\n", ua, qd, sw, st);
    }
    if (s->tcp >= 0) { if (s->connecting) net::tcpConnectAbort(s->tcp); else net::tcpClose(s->tcp); }
    if (s->lis >= 0) net::tcpUnlisten(s->lis);
    if (s->lport && s->type == ST_DGRAM) udpUnbind(s);
    if (s->q) heap::kfree(s->q);
    heap::kfree(s);
}

int sockPollMask(Fd* f) {
    Sock* s = sockOf(f);
    if (!s) return POLLERR;
    if (s->nl) { Guard g(g_nlLk); return POLLOUT | (s->nl->nd ? POLLIN : 0); }
    return s->u ? unixPoll(s->u) : inetPoll(s);
}

i64 sockRead(Task* t, Fd* f, char* data, u64 n) {
    Sock* s = sockOf(f);
    if (s->u) {
        Fd* fds[MAX_MSG_FDS]; int nf, of, fl; char from[110];
        i64 r = unixRecv(t, f, s->u, reinterpret_cast<u8*>(data), n, fds, nf, 0, of, from, fl);
        for (int i = 0; i < nf; ++i) fdPut(fds[i]);         // read() дескрипторы не принимает
        return r;
    }
    if (s->nl) { int of = 0; return nlRecv(t, f, s->nl, reinterpret_cast<u8*>(data), n, 0, of); }
    u32 ip; u16 port;
    return inetRecv(t, f, s, reinterpret_cast<u8*>(data), n, 0, ip, port);
}

i64 sockWrite(Task* t, Fd* f, const char* data, u64 n) {
    Sock* s = sockOf(f);
    if (s->u) return unixSend(t, f, s->u, reinterpret_cast<const u8*>(data), n, nullptr, 0, nullptr, 0, 0);
    if (s->nl) return nlSend(s->nl, reinterpret_cast<const u8*>(data), n);
    return inetSend(t, f, s, reinterpret_cast<const u8*>(data), n, 0, 0, false, 0);
}

// ---- вызовы ----
namespace {
constexpr u64 IO_MAX = 256 * 1024;

i64 doSocket(Proc* p, int domain, int type, int proto) {
    int st = type & 0xF;
    if (domain == AF_NETLINK) {
        // Только маршруты и интерфейсы; аудит, uevent и прочие семейства - нет.
        if (proto != NETLINK_ROUTE) return -E_PROTONOSUPPORT;
        if (st != ST_RAW && st != ST_DGRAM) return -E_PROTOTYPE;
        Fd* f = sockNew(AF_NETLINK, st, type);
        if (!f) return -E_NOMEM;
        int fd = fdInstall(p, f, (type & SOCK_CLOEXEC) != 0);
        if (fd < 0) fdPut(f);
        return fd;
    }
    if (domain != AF_UNIX && domain != AF_INET && domain != AF_INET6) return -E_AFNOSUPPORT;
    if (st != ST_STREAM && st != ST_DGRAM && st != ST_SEQPACKET) return -E_PROTOTYPE;
    if (domain != AF_UNIX && st == ST_SEQPACKET) return -E_PROTOTYPE;
    Fd* f = sockNew(domain, st, type);
    if (!f) return -E_NOMEM;
    if (USock* u = static_cast<Sock*>(f->obj)->u) u->ownerPid = p->pid;
    int fd = fdInstall(p, f, (type & SOCK_CLOEXEC) != 0);
    if (fd < 0) fdPut(f);
    return fd;
}

i64 doSocketpair(Proc* p, int domain, int type, u64 usv) {
    if (domain != AF_UNIX) return -E_AFNOSUPPORT;
    int st = type & 0xF;
    Fd* a = sockNew(AF_UNIX, st, type);
    Fd* b = sockNew(AF_UNIX, st, type);
    if (!a || !b) { if (a) fdPut(a); if (b) fdPut(b); return -E_NOMEM; }
    USock* ua = sockOf(a)->u;
    USock* ub = sockOf(b)->u;
    ua->peer = ub; ub->peer = ua;
    ua->state = ub->state = US_CONNECTED;
    ua->ownerPid = ub->ownerPid = p->pid;
    bool ce = (type & SOCK_CLOEXEC) != 0;
    int fa = fdInstall(p, a, ce);
    if (fa < 0) { fdPut(a); fdPut(b); return fa; }
    int fb = fdInstall(p, b, ce);
    if (fb < 0) { { Guard g(p->fds->lk); p->fds->f[fa] = nullptr; } fdPut(a); fdPut(b); return fb; }
    int v[2] = { fa, fb };
    return copyOut(p, usv, v, 8) ? 0 : -E_FAULT;
}

i64 doBind(Proc* p, Sock* s, u64 uaddr, u64 alen) {
    if (s->nl) {
        u8 sa[12] = {};
        if (alen < 12 || !copyIn(p, sa, uaddr, 12)) return -E_INVAL;
        Guard g(g_nlLk);
        memcpy(&s->nl->groups, sa + 8, 4);   // подписка принимается, событий не будет
        return 0;
    }
    if (isInet(s)) {
        u32 ip; u16 port;
        int e = sockIn(p, uaddr, alen, ip, port);
        if (e) return e == -101 ? -99 : e;                      // EADDRNOTAVAIL
        if (s->type == ST_DGRAM) { if (!udpBind(s, port)) return -E_ADDRINUSE; s->lip = ip; s->chosen = port != 0; return 0; }
        if (s->lport || s->lis >= 0 || s->tcp >= 0) return -E_INVAL;
        if (port && net::tcpPortInUse(port)) return -E_ADDRINUSE;
        s->lip = ip; s->lport = port;                           // слушать начнём в listen
        return 0;
    }
    char name[110]; int len;
    int r = unixName(p, uaddr, alen, name, len);
    if (r) return r;
    Guard g(g_ulk);
    if (s->u->nameLen) return -E_INVAL;
    if (findBound(name, len)) return -E_ADDRINUSE;
    memcpy(s->u->name, name, (u64)len); s->u->nameLen = len;
    s->u->nextBound = g_bound; g_bound = s->u;
    if (name[0]) {
        // Файл-метка, чтобы путь был виден (stat, unlink). Не вышло - не беда.
        const char* leaf;
        if (!lookupLinux(p, name, false)) if (fs::Node* d = static_cast<fs::Node*>(parentOf(p, name, leaf))) fs::createFile(d, leaf);
    }
    return 0;
}

i64 doConnect(Proc* p, Task* t, Fd* f, Sock* s, u64 uaddr, u64 alen) {
    if (isInet(s)) {
        u32 ip; u16 port;
        int e = sockIn(p, uaddr, alen, ip, port);
        if (e) return e;
        if (!ip) ip = 0x7F000001;                               // connect на :: и 0.0.0.0 - к себе
        return inetConnect(t, f, s, ip, port);
    }
    char name[110]; int len;
    int r = unixName(p, uaddr, alen, name, len);
    if (r) return r;
    Guard g(g_ulk);
    USock* u = s->u;
    USock* l = findBound(name, len);
    if (u->type == ST_DGRAM) {
        if (!l || l->type != ST_DGRAM) return -E_CONNREFUSED;
        u->peer = l; u->state = US_CONNECTED;
        return 0;
    }
    if (u->state == US_CONNECTED) return -E_ISCONN;
    if (!l || l->state != US_LISTEN || l->type != u->type) return name[0] && !lookupLinux(p, name, true) ? -E_NOENT : -E_CONNREFUSED;
    if (l->nback >= l->backMax || l->nback >= 64) return -E_AGAIN;
    USock* sv = make<USock>();
    if (!sv) return -E_NOMEM;
    sv->type = u->type; sv->state = US_CONNECTED; sv->peer = u; sv->ownerPid = l->ownerPid;
    memcpy(sv->name, l->name, (u64)l->nameLen); sv->nameLen = 0;
    u->peer = sv; u->state = US_CONNECTED;
    l->backlog[l->nback++] = sv;
    ++l->seq;
    lxKick();
    return 0;
}

i64 inetAccept(Proc* p, Task* t, Fd* f, Sock* s, u64 uaddr, u64 ulen, int flags) {
    if (s->lis < 0) return -E_INVAL;
    int spins = 0, idx;
    u32 ip = 0; u16 port = 0;
    for (;;) {
        idx = net::tcpAccept(s->lis, &ip, &port);
        if (idx >= 0) break;
        if (f->flags & O_NONBLOCK) return -E_AGAIN;
        if (waitTick(t, spins)) return -E_INTR;
    }
    Fd* nf = fdNew(FD_SOCK);
    Sock* ns = make<Sock>();
    if (!nf || !ns) { if (nf) heap::kfree(nf); if (ns) heap::kfree(ns); net::tcpClose(idx); return -E_NOMEM; }
    ns->family = s->family; ns->type = ST_STREAM;
    ns->tcp = idx; ns->rip = ip; ns->rport = port; ns->lport = s->lport; ns->connStart = monoUs();
    nf->obj = ns;
    nf->flags = 2 | (flags & SOCK_NONBLOCK);
    if (uaddr && ulen) {
        u32 len;
        if (copyIn(p, &len, ulen, 4)) {
            u8 sa[28];
            u32 full = putAddr(ns, sa, ip, port);
            copyOut(p, uaddr, sa, len < full ? len : full);
            copyOut(p, ulen, &full, 4);
        }
    }
    int fd = fdInstall(p, nf, (flags & SOCK_CLOEXEC) != 0);
    if (fd < 0) fdPut(nf);
    return fd;
}

i64 doAccept(Proc* p, Task* t, Fd* f, Sock* s, u64 uaddr, u64 ulen, int flags) {
    if (isInet(s)) return inetAccept(p, t, f, s, uaddr, ulen, flags);
    if (!s->u || s->u->state != US_LISTEN) return s->u ? -E_INVAL : -E_OPNOTSUPP;
    int spins = 0;
    USock* got = nullptr;
    for (;;) {
        {
            Guard g(g_ulk);
            if (s->u->nback) {
                got = s->u->backlog[0];
                for (int i = 1; i < s->u->nback; ++i) s->u->backlog[i - 1] = s->u->backlog[i];
                --s->u->nback;
            }
        }
        if (got) break;
        if (f->flags & O_NONBLOCK) return -E_AGAIN;
        if (waitTick(t, spins)) return -E_INTR;
    }
    Fd* nf = fdNew(FD_SOCK);
    Sock* ns = make<Sock>();
    if (!nf || !ns) { if (nf) heap::kfree(nf); if (ns) heap::kfree(ns); unixClose(got); return -E_NOMEM; }
    ns->family = AF_UNIX; ns->type = got->type; ns->u = got;
    got->ownerPid = p->pid;
    nf->obj = ns;
    nf->flags = 2 | (flags & SOCK_NONBLOCK);
    if (uaddr && ulen) {
        u32 len;
        if (copyIn(p, &len, ulen, 4)) {
            u16 fam = AF_UNIX;
            if (len >= 2) copyOut(p, uaddr, &fam, 2);
            u32 two = 2; copyOut(p, ulen, &two, 4);
        }
    }
    int fd = fdInstall(p, nf, (flags & SOCK_CLOEXEC) != 0);
    if (fd < 0) fdPut(nf);
    return fd;
}

i64 doName(Proc* p, Sock* s, u64 uaddr, u64 ulen, bool peer) {
    u32 len;
    if (!copyIn(p, &len, ulen, 4)) return -E_FAULT;
    u8 sa[112] = {};
    u32 full;
    if (s->nl) full = nlAddr(s->nl, sa, peer);
    else if (isInet(s)) {
        if (peer) { if (!s->rport) return -E_NOTCONN; full = putAddr(s, sa, s->rip, s->rport); }
        else {
            u32 ip = s->lip; u16 port = s->lport;
            if (s->tcp >= 0) net::tcpLocal(s->tcp, &ip, &port);
            full = putAddr(s, sa, ip, port);
        }
    } else {
        Guard g(g_ulk);
        USock* u = peer ? s->u->peer : s->u;
        if (peer && !u) return -E_NOTCONN;
        u16 fam = AF_UNIX; memcpy(sa, &fam, 2);
        memcpy(sa + 2, u->name, (u64)u->nameLen);
        full = 2 + (u32)u->nameLen + (u->nameLen && u->name[0] ? 1 : 0);
    }
    if (!copyOut(p, uaddr, sa, len < full ? len : full) || !copyOut(p, ulen, &full, 4)) return -E_FAULT;
    return 0;
}

i64 doGetsockopt(Proc* p, Sock* s, int level, int opt, u64 uval, u64 ulen) {
    u32 len;
    if (!copyIn(p, &len, ulen, 4)) return -E_FAULT;
    u8 v[16] = {};
    u32 n = 4;
    int iv = 0;
    if (level == 0 && opt == 80 && isInet(s)) {                                       // SO_ORIGINAL_DST
        u32 ip; u16 port;
        if (!net::tcpOriginalDst(s->rport, &ip, &port)) return -2;                   // ENOENT, как у Linux
        u8 sa[16] = {};
        putAddr(s, sa, ip, port);
        u32 full = 16;
        if (!copyOut(p, uval, sa, len < full ? len : full) || !copyOut(p, ulen, &full, 4)) return -E_FAULT;
        return 0;
    }
    if (level == 1) {
        switch (opt) {
            case 4: iv = s->connErr; s->connErr = 0;                                   // SO_ERROR
                    if (s->connecting) { int pr = tcpProgress(s); if (pr < 0) iv = -pr; s->connErr = 0; }
                    break;
            case 3: iv = s->type; break;                                                // SO_TYPE
            case 39: iv = s->family; break;                                             // SO_DOMAIN
            case 7: case 8: iv = 212992; break;                                         // SO_SNDBUF, SO_RCVBUF
            case 30: iv = (s->u && s->u->state == US_LISTEN) || s->lis >= 0; break;   // SO_ACCEPTCONN
            case 17: {                                                                  // SO_PEERCRED
                int cred[3] = { s->u && s->u->peer ? s->u->peer->ownerPid : p->pid, 0, 0 };
                memcpy(v, cred, 12); n = 12;
                break;
            }
            default: iv = 0;
        }
    }
    if (n == 4) memcpy(v, &iv, 4);
    if (len < n) n = len;
    if (!copyOut(p, uval, v, n) || !copyOut(p, ulen, &n, 4)) return -E_FAULT;
    return 0;
}

// sendmsg/recvmsg: msghdr { name, namelen, iov, iovlen, control, controllen, flags }.
struct MsgHdr { u64 name; u32 namelen, pad0; u64 iov, iovlen, control, controllen; u32 flags, pad1; };

i64 doSendmsg(Proc* p, Task* t, Fd* f, Sock* s, const MsgHdr& mh, int flags) {
    if (mh.iovlen > 1024) return -E_INVAL;
    u64 total = 0;
    for (u64 i = 0; i < mh.iovlen; ++i) { u64 v[2]; if (!copyIn(p, v, mh.iov + i * 16, 16)) return -E_FAULT; total += v[1]; }
    if (total > IO_MAX) total = IO_MAX;
    u8* buf = static_cast<u8*>(heap::kmalloc(total ? total : 1));
    if (!buf) return -E_NOMEM;
    u64 pos = 0;
    for (u64 i = 0; i < mh.iovlen && pos < total; ++i) {
        u64 v[2]; copyIn(p, v, mh.iov + i * 16, 16);
        u64 k = v[1] < total - pos ? v[1] : total - pos;
        if (!copyIn(p, buf + pos, v[0], k)) { heap::kfree(buf); return -E_FAULT; }
        pos += k;
    }
    // SCM_RIGHTS из управляющих данных.
    Fd* fds[MAX_MSG_FDS];
    int nfds = 0, credPid = 0;
    if (mh.control && mh.controllen >= 16 && mh.controllen <= 4096) {
        u8 ctl[4096];
        if (!copyIn(p, ctl, mh.control, mh.controllen)) { heap::kfree(buf); return -E_FAULT; }
        for (u64 off = 0; off + 16 <= mh.controllen;) {
            u64 clen; int level, type;
            memcpy(&clen, ctl + off, 8); memcpy(&level, ctl + off + 8, 4); memcpy(&type, ctl + off + 12, 4);
            if (clen < 16 || off + clen > mh.controllen) break;
            if (level == 1 && type == 2) credPid = p->pid;   // SCM_CREDENTIALS: ядро ставит правду
            if (level == 1 && type == 1)
                for (u64 k = 16; k + 4 <= clen && nfds < MAX_MSG_FDS; k += 4) {
                    int fd; memcpy(&fd, ctl + off + k, 4);
                    FdHold xHold(p, fd);
                    Fd* x = xHold.f;
                    if (!x) { heap::kfree(buf); return -E_BADF; }
                    fds[nfds++] = x;
                }
            off += (clen + 7) & ~7ull;
        }
    }
    i64 r;
    if (s->nl) r = nlSend(s->nl, buf, total);
    else if (s->u) {
        char to[110]; int toLen = 0;
        if (mh.name && mh.namelen) { int e = unixName(p, mh.name, mh.namelen, to, toLen); if (e) { heap::kfree(buf); return e; } }
        r = unixSend(t, f, s->u, buf, total, fds, nfds, to, toLen, flags, credPid);
    } else {
        u32 ip = 0; u16 port = 0;
        bool have = mh.name && mh.namelen && inetAddr(p, mh.name, mh.namelen, ip, port);
        r = inetSend(t, f, s, buf, total, ip, port, have, flags);
    }
    heap::kfree(buf);
    return r;
}

i64 doRecvmsg(Proc* p, Task* t, Fd* f, Sock* s, u64 umh, MsgHdr& mh, int flags) {
    if (mh.iovlen > 1024) return -E_INVAL;
    u64 total = 0;
    for (u64 i = 0; i < mh.iovlen; ++i) { u64 v[2]; if (!copyIn(p, v, mh.iov + i * 16, 16)) return -E_FAULT; total += v[1]; }
    if (total > IO_MAX) total = IO_MAX;
    u8* buf = static_cast<u8*>(heap::kmalloc(total ? total : 1));
    if (!buf) return -E_NOMEM;
    Fd* fds[MAX_MSG_FDS];
    int nfds = 0, outFlags = 0, credPid = 0;
    i64 r;
    u8 sa[112] = {};
    u32 saLen = 0;
    if (s->nl) {
        r = nlRecv(t, f, s->nl, buf, total, flags, outFlags);
        saLen = nlAddr(s->nl, sa, true);
    } else if (s->u) {
        char from[110]; int fromLen = 0;
        r = unixRecv(t, f, s->u, buf, total, fds, nfds, flags, outFlags, from, fromLen, &credPid);
        if (fromLen) { u16 fam = AF_UNIX; memcpy(sa, &fam, 2); memcpy(sa + 2, from, (u64)fromLen); saLen = 2 + (u32)fromLen; }
    } else {
        u32 ip = 0; u16 port = 0;
        r = inetRecv(t, f, s, buf, total, flags, ip, port);
        if (r >= 0) { saLen = putAddr(s, sa, ip, port); }
    }
    if (r < 0) { heap::kfree(buf); return r; }
    u64 got = (u64)r < total ? (u64)r : total, pos = 0;
    for (u64 i = 0; i < mh.iovlen && pos < got; ++i) {
        u64 v[2]; copyIn(p, v, mh.iov + i * 16, 16);
        u64 k = v[1] < got - pos ? v[1] : got - pos;
        if (!copyOut(p, v[0], buf + pos, k)) { r = -E_FAULT; break; }
        pos += k;
    }
    heap::kfree(buf);
    // Управляющие данные: сначала учётные данные (SCM_CREDENTIALS), потом дескрипторы
    // (SCM_RIGHTS); пришедшие дескрипторы - в таблицу получателя.
    const u64 ctlBase = mh.control, ctlCap = mh.controllen;
    u64 ctlUsed = 0;
    if (credPid) {
        if (ctlCap >= 32) {
            u8 c[32] = {};
            u64 clen = 16 + 12;
            int lvl = 1, typ = 2, cr[3] = { credPid, 0, 0 };
            memcpy(c, &clen, 8); memcpy(c + 8, &lvl, 4); memcpy(c + 12, &typ, 4); memcpy(c + 16, cr, 12);
            copyOut(p, ctlBase, c, 32);
            ctlUsed = 32;
        } else if (ctlCap) outFlags |= MSG_CTRUNC;
    }
    if (nfds) {
        u64 left = ctlCap - ctlUsed;
        int room = left >= 16 ? (int)((left - 16) / 4) : 0;
        int put = nfds < room ? nfds : room;
        u8 ctl[16 + MAX_MSG_FDS * 4] = {};
        int installed = 0;
        for (int i = 0; i < nfds; ++i) {
            if (i < put) {
                int fd = fdInstall(p, fds[i], (flags & MSG_CMSG_CLOEXEC) != 0);
                if (fd >= 0) { memcpy(ctl + 16 + installed * 4, &fd, 4); ++installed; continue; }
            }
            fdPut(fds[i]);
        }
        if (put < nfds) outFlags |= MSG_CTRUNC;
        if (installed) {
            u64 clen = 16 + (u64)installed * 4;
            int one = 1;
            memcpy(ctl, &clen, 8); memcpy(ctl + 8, &one, 4); memcpy(ctl + 12, &one, 4);
            copyOut(p, ctlBase + ctlUsed, ctl, clen);
            u64 aligned = (clen + 7) & ~7ull;
            ctlUsed += ctlUsed + aligned <= ctlCap ? aligned : clen;
        }
    }
    mh.controllen = ctlUsed;
    mh.flags = (u32)outFlags;
    if (mh.name && mh.namelen) {
        u32 n = saLen < mh.namelen ? saLen : mh.namelen;
        if (n) copyOut(p, mh.name, sa, n);
        mh.namelen = saLen;
    } else mh.namelen = 0;
    copyOut(p, umh, &mh, sizeof(mh));
    return r;
}
}  // namespace

bool sockSyscall(Proc* p, Task* t, u64 nr, const u64* a, i64& ret) {
    if (nr == 41) { ret = doSocket(p, (int)a[0], (int)a[1], (int)a[2]); return true; }
    if (nr == 53) { ret = doSocketpair(p, (int)a[0], (int)a[1], a[3]); return true; }
    if (nr < 42 || (nr > 55 && nr != 288 && nr != 299 && nr != 307)) return false;
    FdHold fHold(p, (int)a[0]);
    Fd* f = fHold.f;
    if (!f) { ret = -E_BADF; return true; }
    Sock* s = sockOf(f);
    if (!s) { ret = -E_NOTSOCK; return true; }
    fdRef(f);
    switch (nr) {
        case 49: ret = doBind(p, s, a[1], a[2]); break;
        case 50:                                                        // listen
            if (isInet(s)) {
                if (s->type != ST_STREAM) { ret = -E_OPNOTSUPP; break; }
                if (s->lis >= 0) { ret = 0; break; }
                if (s->tcp >= 0) { ret = -E_INVAL; break; }
                if (!s->lport) {                                // listen без bind: свободный порт
                    for (u16 c = 40000; c < 49000 && !s->lport; ++c) if (!net::tcpPortInUse(c)) s->lport = c;
                }
                int backlog = (int)a[1] > 0 ? (int)a[1] : 1;
                s->lis = net::tcpListen(s->lip, s->lport, backlog, true);
                ret = s->lis >= 0 ? 0 : s->lis == -1 ? -E_ADDRINUSE : -E_NOMEM;
                break;
            }
            if (!s->u) { ret = -E_OPNOTSUPP; break; }
            { Guard g(g_ulk); s->u->state = US_LISTEN; s->u->backMax = (int)a[1] > 0 && (int)a[1] < 64 ? (int)a[1] : 64; }
            ret = 0;
            break;
        case 42: ret = doConnect(p, t, f, s, a[1], a[2]); break;
        case 43: ret = doAccept(p, t, f, s, a[1], a[2], 0); break;
        case 288: ret = doAccept(p, t, f, s, a[1], a[2], (int)a[3]); break;
        case 44: case 45: {                                             // sendto, recvfrom
            u8* buf = static_cast<u8*>(heap::kmalloc(a[2] < IO_MAX ? (a[2] ? a[2] : 1) : IO_MAX));
            if (!buf) { ret = -E_NOMEM; break; }
            u64 n = a[2] < IO_MAX ? a[2] : IO_MAX;
            if (nr == 44) {
                if (!copyIn(p, buf, a[1], n)) { ret = -E_FAULT; heap::kfree(buf); break; }
                if (s->nl) ret = nlSend(s->nl, buf, n);
                else if (s->u) {
                    char to[110]; int toLen = 0;
                    int e = a[4] && a[5] ? unixName(p, a[4], a[5], to, toLen) : 0;
                    ret = e ? e : unixSend(t, f, s->u, buf, n, nullptr, 0, to, toLen, (int)a[3]);
                } else {
                    u32 ip = 0; u16 port = 0;
                    bool have = a[4] && a[5] && inetAddr(p, a[4], a[5], ip, port);
                    ret = inetSend(t, f, s, buf, n, ip, port, have, (int)a[3]);
                }
            } else {
                u8 sa[112] = {}; u32 saLen = 0;
                if (s->nl) {
                    int of = 0;
                    ret = nlRecv(t, f, s->nl, buf, n, (int)a[3], of);
                    saLen = nlAddr(s->nl, sa, true);
                } else if (s->u) {
                    Fd* fds[MAX_MSG_FDS]; int nf, of; char from[110]; int fl = 0;
                    ret = unixRecv(t, f, s->u, buf, n, fds, nf, (int)a[3], of, from, fl);
                    for (int i = 0; i < nf; ++i) fdPut(fds[i]);
                    if (fl) { u16 fam = AF_UNIX; memcpy(sa, &fam, 2); memcpy(sa + 2, from, (u64)fl); saLen = 2 + (u32)fl; }
                } else {
                    u32 ip = 0; u16 port = 0;
                    ret = inetRecv(t, f, s, buf, n, (int)a[3], ip, port);
                    if (ret >= 0) { saLen = putAddr(s, sa, ip, port); }
                }
                if (ret > 0 && !copyOut(p, a[1], buf, (u64)ret < n ? (u64)ret : n)) ret = -E_FAULT;
                if (ret >= 0 && a[4] && a[5]) {
                    u32 len = 0;
                    if (copyIn(p, &len, a[5], 4)) { copyOut(p, a[4], sa, saLen < len ? saLen : len); copyOut(p, a[5], &saLen, 4); }
                }
            }
            heap::kfree(buf);
            break;
        }
        case 46: case 47: {                                             // sendmsg, recvmsg
            MsgHdr mh;
            if (!copyIn(p, &mh, a[1], sizeof(mh))) { ret = -E_FAULT; break; }
            ret = nr == 46 ? doSendmsg(p, t, f, s, mh, (int)a[2]) : doRecvmsg(p, t, f, s, a[1], mh, (int)a[2]);
            break;
        }
        case 48:                                                        // shutdown
            if (s->u) {
                Guard g(g_ulk);
                if (a[1] == 0 || a[1] == 2) s->u->rdShut = true;
                if (a[1] == 1 || a[1] == 2) { s->u->wrShut = true; if (s->u->peer) s->u->peer->peerGone = true; }
            } else if (s->tcp >= 0 && !s->connecting && (a[1] == 1 || a[1] == 2)) {
                net::tcpShutdownWrite(s->tcp);
            } else if (s->tcp < 0 && s->lis < 0 && s->type == ST_STREAM) {
                ret = -E_NOTCONN;
                break;
            }
            ret = 0;
            break;
        case 51: ret = doName(p, s, a[1], a[2], false); break;
        case 52: ret = doName(p, s, a[1], a[2], true); break;
        case 54:                                                        // setsockopt: всё "принято"
            if (s->u && a[1] == 1 && a[2] == 16) { int v = 0; copyIn(p, &v, a[3], 4); s->u->passCred = v != 0; }   // SO_PASSCRED
            ret = 0;
            break;
        case 55: ret = doGetsockopt(p, s, (int)a[1], (int)a[2], a[3], a[4]); break;
        case 307: case 299: {                                           // sendmmsg, recvmmsg: по одному
            int vlen = (int)a[2] < 64 ? (int)a[2] : 64, done = 0;
            ret = 0;
            for (int i = 0; i < vlen; ++i) {
                u64 at = a[1] + (u64)i * 64;
                MsgHdr mh;
                if (!copyIn(p, &mh, at, sizeof(mh))) { ret = -E_FAULT; break; }
                int fl = (int)a[3];
                if (nr == 299 && done) fl |= MSG_DONTWAIT;   // после первого - что уже пришло
                i64 r = nr == 307 ? doSendmsg(p, t, f, s, mh, fl) : doRecvmsg(p, t, f, s, at, mh, fl);
                if (r < 0) { if (!done) ret = r; break; }
                u32 len = (u32)r;
                copyOut(p, at + 56, &len, 4);
                ++done;
            }
            if (done) ret = done;
            break;
        }
        default: ret = -E_NOSYS; break;
    }
    fdPut(f);
    return true;
}

u32 sockSeq(Fd* f) {
    Sock* s = sockOf(f);
    if (!s) return 0;
    if (s->u) return s->u->seq;
    // TCP: по событиям стека, а не по прочитанным байтам. Иначе новое подключение к
    // слушателю и освободившееся место для записи не будили Go (sing-box вставал).
    if (s->lis >= 0) return net::tcpListenEvents(s->lis) * 2654435761u;
    if (s->tcp >= 0) return net::tcpEvents(s->tcp) + (u32)s->bytesIn;
    if (s->type == ST_DGRAM && s->q) return __atomic_load_n(&s->qin, __ATOMIC_RELAXED) + (u32)s->bytesIn;
    return (u32)s->bytesIn;
}
}
