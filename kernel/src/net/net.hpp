// ЫвакОС - сеть: интерфейсы, IPv4, ARP, ICMP, UDP, TCP, DHCP, DNS.

#pragma once
#include "../types.h"

namespace yvak::net {
using yvak::u8;
using yvak::u16;
using yvak::u32;
using yvak::u64;
using yvak::i64;

// Netif::kind
constexpr int NIF_USB = 1, NIF_BT = 3;

struct Netif {
    char name[16] = {};
    char desc[64] = {};
    u8   mac[6] = {};
    int  mtu = 1500;
    bool link = false;
    bool loop = false;   // петля: пакеты самому себе
    int  kind = 0;       // NIF_USB - сеть через USB (телефон, адаптер, плата панели)

    u32  ip = 0, mask = 0, gw = 0, dns = 0, dns2 = 0;
    bool configured = false;

    void* drv = nullptr;
    bool (*send)(Netif*, const u8* frame, int len) = nullptr;
    int  (*poll)(Netif*, u8* buf, int cap) = nullptr;
    void (*tick)(Netif*) = nullptr;

    u64  rxPackets = 0, txPackets = 0, rxBytes = 0, txBytes = 0, rxDrops = 0, txErrors = 0;

    int  dhcpState = 0;
    u32  dhcpXid = 0, dhcpServer = 0, dhcpOffer = 0, dhcpLease = 0;
    u64  dhcpNext = 0, dhcpRenewAt = 0;
    int  dhcpTries = 0;
    bool wasLink = false;
    bool linkSaved = false;
    bool down = false;    // выключен вручную (ip link set eth0 down)
};

void init();
void startThread();
int  addIf(Netif* nif);
void removeIf(Netif* nif);
int  ifCount();
Netif* ifAt(int i);
Netif* primary();
bool online();
u64  version();

bool parseIp(const char* s, u32& ip);
void ipStr(u32 ip, char* out);
void macStr(const u8* mac, char* out);
const char* lastError();

int  ping(u32 ip, int timeoutMs, int seq, int* ttl = nullptr);
// То же, но пакет живёт hops пересылок (traceroute). from - кто ответил, done - дошли до цели.
// Возвращает время в мс или -1.
int  probe(u32 ip, int hops, int timeoutMs, u32* from, bool* done);

// Для ip, ss, arp: что сейчас знает стек. Возвращают, сколько записано.
struct Neighbour { u32 ip; u8 mac[6]; const Netif* nif; bool known; u64 ageMs; };
int  neighbours(Neighbour* out, int max);
void forgetNeighbours();
struct Socket { const char* state; bool listening; u32 lip, rip; u16 lport, rport; u32 sendQ, recvQ; };
int  sockets(Socket* out, int max);
void setDown(Netif* nif, bool down);
const Netif* loopback();
void clearAddress(Netif* nif);              // убрать адрес и больше не просить его по DHCP
void setGateway(Netif* nif, u32 gw);
const Netif* route(u32 dst, u32& nextHop);  // через что пойдёт пакет
// Один ответ UDP: отправить запрос и подождать датаграмму от того же адреса. Длина или -1.
int  udpAsk(u32 ip, u16 port, const void* req, int reqLen, void* out, int cap, int timeoutMs);

// Вопрос всем (mDNS): got зовётся на каждый ответ, пришедший за ms, уже без сетевого замка.
using UdpAnswer = void (*)(void* ctx, u32 ip, const u8* data, int len);
bool udpAskAll(u32 ip, u16 port, const void* req, int reqLen, int ms, UdpAnswer got, void* ctx);

// viaTcp - спросить 1.1.1.1 по TCP, как при включённом VPN (для проверки командой host).
bool resolve(const char* host, u32& ip, int timeoutMs = 5000, bool viaTcp = false);

int  tcpConnect(u32 ip, u16 port, int timeoutMs = 10000);
// То же без ожидания: Start шлёт SYN, State даёт 1 готово, 0 ждём, -1 не вышло.
int  tcpConnectStart(u32 ip, u16 port);
// VPN: при включённом перенаправлении tcpConnect/tcpConnectStart к внешним адресам
// (net/vpn_route.hpp) уходят на 127.0.0.1:port, где их принимает sing-box и узнаёт
// настоящий адрес через tcpOriginalDst. Direct - мимо VPN (сам sing-box). 0 - выключить.
void tcpSetRedirect(u16 port);
u16  tcpRedirectPort();
int  tcpConnectStartDirect(u32 ip, u16 port);
int  tcpConnectDirect(u32 ip, u16 port, int timeoutMs = 10000);
// Куда на самом деле шло соединение, пришедшее к нам с локального порта clientPort.
bool tcpOriginalDst(u16 clientPort, u32* ip, u16* port);
int  tcpConnectState(int s);
// Сервер: слушать порт (ip 0 - любой адрес). Номер слушателя или <0 (порт занят, мест нет).
int  tcpListen(u32 ip, u16 port, int backlog, bool guest = false);
// guest - слушает программа Linux. Пока не разрешено, из сети к ней не достучаться, только с этого
// же компьютера: многие серверы открывают порт на все адреса, не спросив человека.
void setGuestLan(bool on);
bool guestLan();
void tcpUnlisten(int lid);
int  tcpAccept(int lid, u32* ip, u16* port);      // готовое соединение или -1, если очередь пуста
int  tcpListenPending(int lid);
// Счётчики событий для epoll по фронту: меняются на каждый сегмент соединения
// и на каждое новое соединение в очереди слушателя.
u32  tcpEvents(int s);
u32  tcpListenEvents(int lid);
void tcpShutdownWrite(int s);
bool tcpPortInUse(u16 port);
void tcpLocal(int s, u32* ip, u16* port);
void tcpConnectAbort(int s);
int  tcpSend(int s, const void* data, int len, int timeoutMs = 15000);
int  tcpRecv(int s, void* buf, int cap, int timeoutMs = 15000);
int  tcpAvailable(int s);
void tcpDebug(int s, u32* unacked, u32* queued, u32* sndWnd, u32* state);   // для журнала
// Готовность соединения без ожидания: биты ниже.
constexpr int TCP_POLL_IN = 1, TCP_POLL_OUT = 2, TCP_POLL_ERR = 4, TCP_POLL_HUP = 8;
int  tcpPoll(int s);

// UDP для чужих потребителей (сокеты программ Linux): перехват входящих датаграмм.
// Обработчик возвращает true, если датаграмма его (порт занят им).
using UdpHook = bool (*)(u32 src, u32 dst, u16 srcPort, u16 dstPort, const u8* data, int len);
void setUdpHook(UdpHook h);
// Датаграммы на один порт ядра (поиск компьютера телефоном), раньше сокетов программ.
void setUdpService(u16 port, UdpHook h);
bool udpSendTo(u32 dst, u16 srcPort, u16 dstPort, const void* data, int len);
void tcpClose(int s);

void setStatic(Netif* nif, u32 ip, u32 mask, u32 gw, u32 dns);
void renew(Netif* nif);
}
