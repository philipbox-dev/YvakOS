// Время из сети: запрос, разбор ответа, отказы, переполнение счётчика в 2036 году.
#include "net/ntp_packet.hpp"
#include <cstdio>
#include <cstring>
#include <initializer_list>

using namespace yvak;
using namespace yvak::net::ntp;

static int fails = 0;
#define CHECK(c) do { if (!(c)) { printf("ПРОВАЛ %s:%d %s\n", __FILE__, __LINE__, #c); ++fails; } } while (0)

constexpr u64 COOKIE = 0x1122334455667788ull;
constexpr u32 SEC = 3991939200u;                 // 2026-07-02 00:00 от 1900 года
constexpr u64 LATE = 4007577600u;                // 2026-12-30 00:00:00 UTC от 1900 года

static void answer(u8* b, u32 recv, u32 recvFrac, u32 sent, u32 sentFrac) {
    memset(b, 0, PACKET);
    b[0] = 0x24; b[1] = 2;
    put32(b + 24, (u32)(COOKIE >> 32)); put32(b + 28, (u32)COOKIE);
    put32(b + 32, recv); put32(b + 36, recvFrac);
    put32(b + 40, sent); put32(b + 44, sentFrac);
}

int main() {
    u8 b[PACKET];
    u64 ms = 0;
    request(b, COOKIE);
    CHECK(b[0] == 0x23 && be32(b + 40) == 0x11223344u && be32(b + 44) == 0x55667788u);
    for (int i = 1; i < 40; ++i) CHECK(b[i] == 0);

    CHECK(toUnixMs((u32)NTP_UNIX, 0) == 0);
    CHECK(toUnixMs((u32)NTP_UNIX, 0x80000000u) == 500);
    // Первая секунда нового круга: 7 февраля 2036, 06:28:16.
    CHECK(toUnixMs(0, 0) == 2085978496000ull);

    u64 want = (LATE - NTP_UNIX) * 1000;
    answer(b, (u32)LATE, 0, (u32)LATE, 0);
    CHECK(!reply(b, PACKET, COOKIE, 80, &ms) && ms == want + 40);
    // Сервер сам думал полсекунды: они в дорогу не входят.
    answer(b, (u32)LATE, 0, (u32)LATE, 0x80000000u);
    CHECK(!reply(b, PACKET, COOKIE, 600, &ms) && ms == want + 500 + 50);
    // Дорога короче, чем думал сервер (часы загрубляют): вычитать не из чего.
    CHECK(!reply(b, PACKET, COOKIE, 100, &ms) && ms == want + 500);

    CHECK(reply(b, PACKET - 1, COOKIE, 0, &ms));
    CHECK(reply(b, PACKET, COOKIE + 1, 0, &ms));          // подделка: не знает нашего числа
    b[1] = 0;  CHECK(reply(b, PACKET, COOKIE, 0, &ms));
    b[1] = 16; CHECK(reply(b, PACKET, COOKIE, 0, &ms));
    b[1] = 2; b[0] = 0xE4; CHECK(reply(b, PACKET, COOKIE, 0, &ms));   // часы сервера не сверены
    b[0] = 0x23; CHECK(reply(b, PACKET, COOKIE, 0, &ms));             // свой же запрос назад
    answer(b, 0, 0, 0, 0);     CHECK(reply(b, PACKET, COOKIE, 0, &ms));
    answer(b, SEC, 0, SEC, 0); CHECK(reply(b, PACKET, COOKIE, 0, &ms));   // раньше выпуска системы

    if (fails) { printf("ntp: провалов %d\n", fails); return 1; }
    printf("ntp: ok\n");
}
