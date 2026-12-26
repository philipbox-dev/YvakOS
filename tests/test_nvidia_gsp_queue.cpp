// ЫвакОС - очереди GSP: сторону карты изображает тест на той же общей памяти.
#include <cassert>
#include <cstdio>
#include <cstring>
#include <vector>
#include "drivers/nvidia_gsp_queue.hpp"

using namespace yvak;
using namespace yvak::nvidia;
using namespace yvak::nvidia::gspq_detail;

struct Shared {
    std::vector<u64> words = std::vector<u64>(GSPQ_TOTAL_BYTES / 8 + 1);
    u8* mem() { return reinterpret_cast<u8*>(words.data()); }
    Shared() { gspQueuesInit(mem(), 0x10000000); }
};

static u64 get64(const u8* p) {
    u64 v = 0;
    for (int i = 0; i < 8; ++i) v |= (u64)p[i] << (i * 8);
    return v;
}

// GSP читает нашу команду и двигает свой указатель чтения.
static std::vector<u8> gspTake(u8* mem) {
    u8* q = mem + GSPQ_CPU_OFFSET;
    u8* mine = mem + GSPQ_GSP_OFFSET;
    u32 rx = get32(mine + RX_READ) % GSPQ_PAGES;
    u32 tx = get32(q + TX_WRITE) % GSPQ_PAGES;
    assert(tx != rx);
    u32 pages = get32(slot(q, rx) + E_COUNT);
    std::vector<u8> m(pages * GSPQ_PAGE);
    for (u32 p = 0; p < pages; ++p) memcpy(&m[p * GSPQ_PAGE], slot(q, (rx + p) % GSPQ_PAGES), GSPQ_PAGE);
    put32(mine + RX_READ, (rx + pages) % GSPQ_PAGES);
    return m;
}

// GSP кладёт ответ в свою очередь.
static void gspPut(u8* mem, u32 function, const std::vector<u8>& payload, bool breakSum = false) {
    u32 total = GSPQ_HEADER + (u32)payload.size(), pages = (total + GSPQ_PAGE - 1) / GSPQ_PAGE;
    std::vector<u8> m(pages * GSPQ_PAGE);
    put32(&m[E_COUNT], pages);
    put32(&m[R_LENGTH], GSPQ_RPC_HEADER + (u32)payload.size());
    put32(&m[R_FUNCTION], function);
    if (!payload.empty()) memcpy(&m[GSPQ_HEADER], payload.data(), payload.size());
    put32(&m[E_CHECKSUM], gspChecksum(m.data(), total) ^ (breakSum ? 1 : 0));
    u8* q = mem + GSPQ_GSP_OFFSET;
    u32 tx = get32(q + TX_WRITE) % GSPQ_PAGES;
    for (u32 p = 0; p < pages; ++p) memcpy(slot(q, (tx + p) % GSPQ_PAGES), &m[p * GSPQ_PAGE], GSPQ_PAGE);
    put32(q + TX_WRITE, (tx + pages) % GSPQ_PAGES);
}

static std::vector<u8> g_buf(GSPQ_MAX_MESSAGE);

static void layoutMatchesNova() {
    assert(GSPQ_TOTAL_PAGES == 129 && GSPQ_CMDQ_ARG == 0x1000 && GSPQ_STATQ_ARG == 0x41000);
    Shared s;
    u8* q = s.mem() + GSPQ_CPU_OFFSET;
    assert(get32(q + 4) == 0x40000 && get32(q + 8) == 0x1000 && get32(q + 12) == 0x3F);
    assert(get32(q + 20) == 1 && get32(q + 24) == 32 && get32(q + 28) == 0x1000);
    assert(get64(s.mem() + 8) == 0x10001000ull);
}

static void commandReachesGsp() {
    Shared s;
    const u8 data[] = { 1, 2, 3, 4, 5 };
    assert(gspSend(s.mem(), 7, 72, data, sizeof data));
    auto m = gspTake(s.mem());
    assert(get32(&m[E_SEQ]) == 7 && get32(&m[E_COUNT]) == 1 && get32(&m[R_VERSION]) == 0x03000000);
    assert(get32(&m[R_SIGNATURE]) == RPC_SIGNATURE && get32(&m[R_LENGTH]) == 37 && get32(&m[R_FUNCTION]) == 72);
    assert(get32(&m[R_RESULT]) == 0xFFFFFFFFu && !memcmp(&m[GSPQ_HEADER], data, 5));
    assert(gspChecksum(m.data(), GSPQ_HEADER + 5) == 0);
}

static void answerComesBack() {
    Shared s;
    GspMessage msg;
    assert(gspReceive(s.mem(), g_buf.data(), msg) == GSP_RX_EMPTY);
    gspPut(s.mem(), 4097, { 9, 8, 7 });
    assert(gspReceive(s.mem(), g_buf.data(), msg) == GSP_RX_OK);
    assert(msg.function == 4097 && msg.payloadSize == 3 && msg.payload[2] == 7);
    assert(gspReceive(s.mem(), g_buf.data(), msg) == GSP_RX_EMPTY);
}

static void wrapsAroundRing() {
    Shared s;
    std::vector<u8> big(GSPQ_PAGE * 3, 0x5A);
    for (int i = 0; i < 40; ++i) {
        assert(gspSend(s.mem(), (u32)i, 73, big.data(), (u32)big.size()));
        auto m = gspTake(s.mem());
        assert(!memcmp(&m[GSPQ_HEADER], big.data(), big.size()));
        gspPut(s.mem(), 1, big);
        GspMessage msg;
        assert(gspReceive(s.mem(), g_buf.data(), msg) == GSP_RX_OK && msg.payloadSize == big.size());
    }
}

static void refusesWhenFull() {
    Shared s;
    std::vector<u8> big(GSPQ_PAGE * 10);
    int sent = 0;
    while (gspSend(s.mem(), 0, 1, big.data(), (u32)big.size())) ++sent;
    assert(sent == 5 && gspFreePages(s.mem()) < 11);
    assert(!gspSend(s.mem(), 0, 1, big.data(), 0xFFFFFFF0u));
}

static void rejectsBadMessages() {
    Shared s;
    GspMessage msg;
    gspPut(s.mem(), 1, { 1 }, true);
    assert(gspReceive(s.mem(), g_buf.data(), msg) == GSP_RX_BAD);
    Shared t;
    gspPut(t.mem(), 1, { 1 });
    gspPut(t.mem(), 2, { 2 });
    put32(slot(t.mem() + GSPQ_GSP_OFFSET, 0) + R_LENGTH, 0xFFFFFFF0u);
    assert(gspReceive(t.mem(), g_buf.data(), msg) == GSP_RX_BAD);
    // Следующее целое сообщение после битого заголовка должно дойти.
    assert(gspReceive(t.mem(), g_buf.data(), msg) == GSP_RX_OK && msg.function == 2);
    Shared u;
    gspPut(u.mem(), 1, { 1 });
    put32(slot(u.mem() + GSPQ_GSP_OFFSET, 0) + R_LENGTH, GSPQ_PAGE * 20);
    assert(gspReceive(u.mem(), g_buf.data(), msg) == GSP_RX_BAD);
}

static void buildsLibosArgs() {
    assert(libosId8("LOGINIT") == 0x4C4F47494E4954ull);
    assert(libosId8("RMARGS") == 0x524D41524753ull);
    u8 page[GSPQ_PAGE] = {};
    libosEntry(page, 2, "LOGRM", 0x123000, 0x10000);
    u8* e = page + 2 * LIBOS_ENTRY;
    assert(get64(e + 8) == 0x123000 && get64(e + 16) == 0x10000);
    assert(e[24] == 1 && e[25] == 1);
    u8 log[0x100] = {};
    logBufferInit(log, 0x5000);
    assert(get64(log) == 0 && get64(log + 8) == 0x5000 && get64(log + 16) == 0x6000);
    u8 args[RMARGS_SIZE];
    buildRmArgs(args, 0x900000);
    assert(get64(args) == 0x900000 && get32(args + 8) == 129);
    assert(get64(args + 16) == 0x1000 && get64(args + 24) == 0x41000 && args[48] == 1);
}

int main() {
    layoutMatchesNova(); commandReachesGsp(); answerComesBack(); wrapsAroundRing();
    refusesWhenFull(); rejectsBadMessages(); buildsLibosArgs();
    puts("тест очередей GSP пройден");
}
