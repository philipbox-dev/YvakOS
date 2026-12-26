// Клиент Telegram под хостом: обычные сокеты вместо сети ядра.
#include <arpa/inet.h>
#include <cstdio>
#include <cstdlib>
#include <ctime>
#include <fcntl.h>
#include <netinet/in.h>
#include <poll.h>
#include <sys/random.h>
#include <sys/socket.h>
#include <unistd.h>
#include <zlib.h>
#include "tg/io.hpp"

namespace yvak::tg::io {
void* alloc(u64 size) { return malloc(size); }
void  release(void* p) { free(p); }

int connectStart(u32 ip, u16 port) { return connect(ip, port, 0); }
int connectState(int s) { return s >= 0 ? 1 : -1; }
void connectAbort(int s) { close(s); }
int connect(u32 ip, u16 port, int) {
    int s = socket(AF_INET, SOCK_STREAM, 0);
    sockaddr_in a{};
    a.sin_family = AF_INET;
    a.sin_port = htons(port);
    a.sin_addr.s_addr = htonl(ip);
    if (::connect(s, (sockaddr*)&a, sizeof(a))) { ::close(s); return -1; }
    return s;
}
int send(int s, const void* d, int n, int) { return (int)::send(s, d, (size_t)n, MSG_NOSIGNAL); }
int recv(int s, void* b, int cap, int ms) {
    pollfd p{ s, POLLIN, 0 };
    int r = ::poll(&p, 1, ms);
    if (r <= 0) return 0;
    long n = ::recv(s, b, (size_t)cap, 0);
    return n <= 0 ? -1 : (int)n;
}
void close(int s) { ::close(s); }
void log(const char* line) { if (getenv("TG_NETLOG")) fprintf(stderr, "%s\n", line); }
u64 nowMs() { timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return (u64)t.tv_sec * 1000 + (u64)t.tv_nsec / 1000000; }
u32 unixTime() { return (u32)time(nullptr); }
u64 netVersion() { return 0; }
void sleepMs(int ms) { usleep((useconds_t)ms * 1000); }
void yield() {}
void random(void* out, int n) { if (getrandom(out, (size_t)n, 0) != n) abort(); }
bool gunzip(const u8* in, u32 n, u8* out, u32 cap, u32& got) {
    z_stream z{};
    if (inflateInit2(&z, 16 + MAX_WBITS) != Z_OK) return false;
    z.next_in = (Bytef*)in; z.avail_in = n; z.next_out = out; z.avail_out = cap;
    int r = inflate(&z, Z_FINISH);
    got = (u32)z.total_out;
    inflateEnd(&z);
    return r == Z_STREAM_END;
}
}
