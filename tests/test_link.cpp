// Протокол Ывак Connect (kernel/src/net/link_proto.hpp). Образец для второй стороны: те же входы и
// итоги проверяет тест приложения (connect/app/src/test).
#include "net/link_proto.hpp"
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>
using namespace yvak;
using namespace yvak::link;

static int fails = 0;
#define CHECK(c) do { if (!(c)) { printf("ПРОВАЛ %s:%d %s\n", __FILE__, __LINE__, #c); ++fails; } } while (0)
static std::string hex(const u8* p, int n) { std::string s((size_t)n * 2 + 1, 0); hexOf(p, n, s.data()); s.pop_back(); return s; }

int main(int argc, char**) {
    u8 psk[32], cs[32], rnd[48], hello[HELLO], ans[ANSWER], mac[32];
    for (int i = 0; i < 32; ++i) { psk[i] = (u8)i; cs[i] = (u8)(i * 7 + 1); }
    for (int i = 0; i < 48; ++i) rnd[i] = (u8)(i * 5 + 3);
    memcpy(hello, "YVC1", 4);
    hello[4] = K_KNOWN;
    for (int i = 0; i < 16; ++i) { hello[5 + i] = (u8)(0xA0 + i); hello[HELLO - 16 + i] = (u8)(0x50 + i); }
    CHECK(publicKey(cs, hello + 21));
    Keys k;
    CHECK(answer(hello, psk, rnd, ans, mac, k));

    // Телефон считает то же самое со своей стороны.
    u8 shared[32], want[32];
    CHECK(sharedKey(cs, ans + 5, shared));
    Part s[] = { { "srv", 3 }, { hello, HELLO }, { ans, ANSWER - MAC } };
    hmac(psk, 32, s, 3, want);
    CHECK(same(want, ans + ANSWER - MAC, 32));
    Keys p;
    derive(psk, shared, hello, ans, p);
    CHECK(!memcmp(&p, &k, sizeof(p)) && memcmp(k.toServer, k.toClient, 32));

    u8 bad[HELLO];
    memcpy(bad, hello, HELLO);
    bad[40] ^= 1;                                            // точка не на кривой
    u8 a2[ANSWER], m2[32];
    Keys k2;
    CHECK(!answer(bad, psk, rnd, a2, m2, k2));

    Cipher tx, rx;
    memcpy(tx.key, k.toServer, 32);
    memcpy(rx.key, k.toServer, 32);
    std::vector<u8> first;
    for (int i = 0; i < 3; ++i) {
        std::string text = "запись " + std::to_string(i);
        std::vector<u8> b(4 + text.size() + TAG);
        memcpy(b.data() + 4, text.data(), text.size());
        CHECK(tx.seal(b.data(), (u32)text.size()) == b.size());
        if (!i) { first = b; if (argc > 1) printf("rec %s\n", hex(b.data(), (int)b.size()).c_str()); }
        CHECK(get32(b.data()) == text.size());
        CHECK(rx.open(b.data(), b.data() + 4, (u32)text.size()) && !memcmp(b.data() + 4, text.data(), text.size()));
    }
    CHECK(!rx.open(first.data(), first.data() + 4, get32(first.data())));      // повтор старой записи
    if (argc > 1) printf("ans %s\nmac %s\nc2s %s\ns2c %s\n", hex(ans, ANSWER).c_str(), hex(mac, 32).c_str(), hex(k.toServer, 32).c_str(), hex(k.toClient, 32).c_str());
    CHECK(hex(k.toServer, 32) == "dee2c0d9f9118548cf7a31143bb4c76fe8cd3170d06a904d43b684e8879d9f02");

    u8 back[16];
    CHECK(unhex(hex(psk, 16).c_str(), 16, back) && !memcmp(back, psk, 16) && !unhex("zz", 1, back) && !unhex("", 1, back));
    u8 b8[8];
    put64(b8, 0x1122334455667788ull);
    CHECK(get64(b8) == 0x1122334455667788ull && b8[0] == 0x88);
    CHECK(isProbe(reinterpret_cast<const u8*>("YVC?"), 4) && !isProbe(reinterpret_cast<const u8*>("YVC"), 3));
    puts(fails ? "Ывак Connect: ПРОВАЛ" : "Ывак Connect: ok");
    return fails != 0;
}
