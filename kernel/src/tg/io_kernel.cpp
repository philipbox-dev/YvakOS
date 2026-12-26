// ЫвакОС - клиент Telegram на настоящей сети ядра.
#include "client.hpp"
#include "io.hpp"
#include "../drivers/rtc.hpp"
#include "../mem/heap.hpp"
#include "../net/internal.hpp"
#include "../net/net.hpp"
#include "../net/tls.hpp"
#include "../sched/sched.hpp"
#include "../ui/image.hpp"
#include "../lib/string.h"
#include "../lib/klog.hpp"

extern "C" const yvak::u8 yvak_tl_start[];
extern "C" const yvak::u8 yvak_tl_end[];

namespace yvak::tg::io {
void* alloc(u64 size) { return heap::kmalloc(size); }
void  release(void* p) { heap::kfree(p); }

int connect(u32 ip, u16 port, int timeoutMs) { return net::tcpConnect(ip, port, timeoutMs); }
int connectStart(u32 ip, u16 port) { return net::tcpConnectStart(ip, port); }
int connectState(int s) { return net::tcpConnectState(s); }
void connectAbort(int s) { net::tcpConnectAbort(s); }
int send(int s, const void* data, int len, int timeoutMs) { return net::tcpSend(s, data, len, timeoutMs); }

int recv(int s, void* buf, int cap, int timeoutMs) {
    u64 stop = nowMs() + (u64)timeoutMs;
    do {
        // Спим, а не крутимся в yield: поток живёт всё время, пока открыт Телеграм,
        // и ноутбук не должен греться от пустого опроса.
        if (net::tcpAvailable(s) > 0) {
            int n = net::tcpRecv(s, buf, cap, 1);
            return n > 0 ? n : -1;
        }
        int n = net::tcpRecv(s, buf, cap, 0);
        if (n > 0) return n;
        if (n != -2) return -1;
        sched::nap();
    } while (nowMs() < stop);
    return 0;
}

void close(int s) { net::tcpClose(s); }
void log(const char* line) { klog::f("%s\n", line); }
u64  nowMs() { return net::nowMs(); }
u32  unixTime() { return (u32)rtc::epoch(); }
u64  netVersion() { return net::version(); }
void sleepMs(int ms) { sched::nap((u32)ms); }
void yield() { sched::yield(); }
void random(void* out, int n) { net::tls::randomBytes(out, n); }

bool gunzip(const u8* in, u32 n, u8* out, u32 cap, u32& got) {
    constexpr u32 HEADER = 10;
    if (n < HEADER + 8 || in[0] != 0x1F || in[1] != 0x8B) return false;
    u8 fl = in[3];
    u32 p = HEADER;
    if (fl & 4) { if (p + 2 > n) return false; p += 2u + (in[p] | (u32)in[p + 1] << 8); }
    if (fl & 8) { while (p < n && in[p]) ++p; ++p; }
    if (fl & 16) { while (p < n && in[p]) ++p; ++p; }
    if (fl & 2) p += 2;
    if (p >= n) return false;
    u64 w = 0;
    if (!ui::inflateRaw(in + p, n - p, out, cap, w)) return false;
    got = (u32)w;
    return true;
}
}

namespace yvak::tg {
namespace {
bool g_started = false;

[[noreturn]] void thread() {
    for (;;) workerStep();
}
}

void start(const u8* blob, u32 size) {
    if (g_started) return;
    g_started = true;
    tlInit(yvak_tl_start, (u64)(yvak_tl_end - yvak_tl_start));
    workerInit(blob, size);
    int id = sched::create(thread, 512 * 1024);
    sched::setName(id, "Телеграм");
    sched::setAnyCpu(id);    // шифрование файлов не должно мешать интерфейсу
}
}
