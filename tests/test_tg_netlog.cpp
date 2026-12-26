// ЫвакОС - журнал соединений Телеграма: строки журнала и сводка по адресам.
#include <cassert>
#include <cstdio>
#include <string>
#include <vector>
#include "tg/io.hpp"
#include "tg/netlog.hpp"

static std::vector<std::string> g_lines;

namespace yvak::tg::io {
void log(const char* line) { g_lines.emplace_back(line); }
}

using namespace yvak::tg;

constexpr yvak::u32 IP = (149u << 24) | (154u << 16) | (167u << 8) | 51u;

static bool has(const std::string& s, const char* part) { return s.find(part) != std::string::npos; }

static void formatsIpDotted() {
    char b[20];
    netlog::formatIp(b, sizeof b, IP);
    assert(std::string(b) == "149.154.167.51");
    netlog::formatIp(b, sizeof b, 0);
    assert(std::string(b) == "0.0.0.0");
}

static void fullConnectionWritesEveryStep() {
    netlog::reset();
    g_lines.clear();
    netlog::Trace t;
    netlog::begin(t, IP, 2, 1000);
    assert(t.id > 0 && t.open);
    netlog::tcpUp(t, 1140);
    netlog::sent(t, 64, 1141);
    netlog::received(t, 100, 1460);
    netlog::received(t, 50, 2000);
    netlog::note(t, "сессия готова", 2001);
    netlog::end(t, "сервер закрыл соединение", 35000);
    assert(!t.open);
    assert(g_lines.size() == 5);
    assert(has(g_lines[0], "DC2") && has(g_lines[0], "149.154.167.51:443") && has(g_lines[0], "соединяюсь"));
    assert(has(g_lines[1], "TCP за 140 мс"));
    assert(has(g_lines[2], "первый ответ через 460 мс"));
    assert(has(g_lines[3], "сессия готова"));
    assert(has(g_lines[4], "сервер закрыл соединение") && has(g_lines[4], "жило 34,0 с"));
    assert(has(g_lines[4], "принято 150 Б") && has(g_lines[4], "отправлено 64 Б"));
    assert(has(g_lines[4], "тишина 33,0 с"));
    for (auto& l : g_lines) assert(l.rfind("tg #", 0) == 0);
}

static void endIsIdempotent() {
    netlog::reset();
    g_lines.clear();
    netlog::Trace t;
    netlog::begin(t, IP, 4, 0);
    netlog::end(t, "TCP не соединился", 10);
    netlog::end(t, "закрыто клиентом", 20);
    assert(g_lines.size() == 2);
    netlog::Trace never;
    netlog::end(never, "закрыто клиентом", 5);
    assert(g_lines.size() == 2);
}

static void statsCountPerAddress() {
    netlog::reset();
    g_lines.clear();
    for (int i = 0; i < 3; ++i) {
        netlog::Trace t;
        netlog::begin(t, IP, 2, 0);
        if (i == 2) { netlog::tcpUp(t, 10); netlog::received(t, 1000, 20); }
        netlog::end(t, i == 2 ? "тишина, переподключаюсь" : "TCP не соединился", 5000);
    }
    netlog::PeerStats p[netlog::MAX_PEERS];
    int n = netlog::peers(p, netlog::MAX_PEERS);
    assert(n == 1);
    assert(p[0].ip == IP && p[0].dc == 2);
    assert(p[0].tries == 3 && p[0].tcpUp == 1 && p[0].answered == 1 && p[0].ended == 3);
    assert(p[0].bytesIn == 1000 && p[0].longestMs == 5000);
    assert(std::string(p[0].lastWhy) == "тишина, переподключаюсь");
    char s[2048];
    int len = netlog::summary(s, sizeof s, 6000);
    assert(len > 0 && has(s, "149.154.167.51") && has(s, "попыток 3") && has(s, "TCP 1") && has(s, "ответил 1"));
}

static void tableKeepsNewestWhenFull() {
    netlog::reset();
    for (yvak::u32 i = 0; i < (yvak::u32)netlog::MAX_PEERS + 5; ++i) {
        netlog::Trace t;
        netlog::begin(t, IP + i, 1, i * 10);
        netlog::end(t, "x", i * 10 + 1);
    }
    netlog::PeerStats p[netlog::MAX_PEERS];
    int n = netlog::peers(p, netlog::MAX_PEERS);
    assert(n == netlog::MAX_PEERS);
    bool newest = false, oldest = false;
    for (int i = 0; i < n; ++i) {
        newest = newest || p[i].ip == IP + netlog::MAX_PEERS + 4;
        oldest = oldest || p[i].ip == IP;
    }
    assert(newest && !oldest);
}

static void summaryNeverOverflows() {
    netlog::reset();
    for (int i = 0; i < 10; ++i) { netlog::Trace t; netlog::begin(t, IP + i, 1, 0); netlog::end(t, "длинная причина отказа", 1); }
    char s[64];
    int len = netlog::summary(s, sizeof s, 10);
    assert(len < (int)sizeof s && s[len] == 0);
}

static void silenceIsReportedOnDoublingSteps() {
    netlog::reset();
    g_lines.clear();
    netlog::Trace t;
    netlog::begin(t, IP, 2, 0);
    netlog::tcpUp(t, 100);
    netlog::received(t, 10, 1000);
    netlog::idle(t, 20000);
    assert(g_lines.size() == 3);
    netlog::idle(t, 31000);
    assert(g_lines.size() == 4 && has(g_lines[3], "сервер молчит 30,0 с"));
    netlog::idle(t, 40000);
    assert(g_lines.size() == 4);
    netlog::idle(t, 61000);
    assert(g_lines.size() == 5 && has(g_lines[4], "молчит 60,0 с"));
    netlog::received(t, 10, 62000);
    netlog::idle(t, 93000);
    assert(g_lines.size() == 6 && has(g_lines[5], "молчит 31,0 с"));
}

int main() {
    silenceIsReportedOnDoublingSteps();
    formatsIpDotted();
    fullConnectionWritesEveryStep();
    endIsIdempotent();
    statsCountPerAddress();
    tableKeepsNewestWhenFull();
    summaryNeverOverflows();
    std::puts("tg netlog: OK");
}
