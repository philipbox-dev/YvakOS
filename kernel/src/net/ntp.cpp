// ЫвакОС - сверка часов. Поток спит, пока нет сети, спрашивает сервер и отдаёт поправку
// rtc::correct. Часы на плате не трогаю: на компьютере с Windows они идут по местному
// времени, и запись UTC сбила бы их.
#include "ntp.hpp"
#include "ntp_packet.hpp"
#include "net.hpp"
#include "tls.hpp"
#include "../cpu/pit.hpp"
#include "../drivers/rtc.hpp"
#include "../lib/klog.hpp"
#include "../lib/mutex.hpp"
#include "../lib/string.h"
#include "../sched/sched.hpp"

namespace yvak::net::ntp {
namespace {
constexpr const char* SERVERS[] = { "ntp.ix.ru", "time.cloudflare.com", "pool.ntp.org" };
constexpr u16 PORT = 123;
constexpr int WAIT_MS = 2500;
constexpr u32 TICK_MS = 1000, AGAIN_S = 3600, RETRY_S = 60;
constexpr i64 LOG_FROM_MS = 1000;

volatile bool g_on = true, g_kick = false;
Mutex g_lock;
State g_state = {};

u64 msNow() { u64 hz = pit::hz() ? pit::hz() : 1000; return pit::ticks() * 1000 / hz; }
void scopy(char* d, const char* s, int cap) { int i = 0; for (; s[i] && i < cap - 1; ++i) d[i] = s[i]; d[i] = 0; }

const char* askOne(const char* server, bool set, i64* offsetMs) {
    u32 ip;
    if (!resolve(server, ip)) return lastError();
    u8 req[PACKET], ans[PACKET + 32];
    u64 cookie;
    tls::randomBytes(&cookie, sizeof(cookie));
    request(req, cookie);
    u64 t0 = msNow();
    int n = udpAsk(ip, PORT, req, PACKET, ans, sizeof(ans), WAIT_MS);
    if (n < 0) return lastError();
    u64 unixMs;
    if (const char* why = reply(ans, n, cookie, msNow() - t0, &unixMs)) return why;
    u64 utc = unixMs - UNIX_2000 * 1000;
    i64 off = (i64)(utc - rtc::utcMs());
    if (set) rtc::correct(utc);
    if (offsetMs) *offsetMs = off;
    return nullptr;
}

[[noreturn]] void worker() {
    u32 left = 0;
    for (;;) {
        sched::nap(TICK_MS);
        if (g_kick) { g_kick = false; left = 0; }
        if (left) { --left; continue; }
        if (!g_on || !online()) continue;
        i64 off = 0;
        left = query(nullptr, true, &off, nullptr) ? RETRY_S : AGAIN_S;
    }
}
}

const char* query(const char* server, bool set, i64* offsetMs, const char** who) {
    const char* why = "нет сети";
    int n = server ? 1 : (int)(sizeof(SERVERS) / sizeof(SERVERS[0]));
    for (int i = 0; i < n; ++i) {
        const char* s = server ? server : SERVERS[i];
        i64 off = 0;
        why = askOne(s, set, &off);
        if (why) continue;
        if (offsetMs) *offsetMs = off;
        if (who) *who = s;
        if (!set) return nullptr;
        if (off > LOG_FROM_MS || off < -LOG_FROM_MS) klog::f("время: часы поправлены на %d с по %s\n", (int)(off / 1000), s);
        MutexGuard g(g_lock);
        g_state.synced = true;
        g_state.at = rtc::epoch();
        g_state.offsetMs = off;
        g_state.error[0] = 0;
        scopy(g_state.server, s, sizeof(g_state.server));
        return nullptr;
    }
    MutexGuard g(g_lock);
    scopy(g_state.error, why, sizeof(g_state.error));
    return why;
}

void start() {
    static bool started = false;
    if (started) return;
    int t = sched::create(worker, 64 * 1024);
    if (t < 0) { klog::f("время: нет потока\n"); return; }
    started = true;
    sched::setName(t, "точное время");
}
void setEnabled(bool on) { if (on && !g_on) g_kick = true; g_on = on; }
bool enabled() { return g_on; }
void syncNow() { g_kick = true; }
State state() { MutexGuard g(g_lock); return g_state; }
}
