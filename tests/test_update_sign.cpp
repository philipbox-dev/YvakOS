// Подпись списка обновления (kernel/src/update/sign.hpp). Ключ и подпись сделаны openssl для теста.
#include "update/sign.hpp"
#include <cstdio>
#include <string>
using namespace yvak;
using namespace yvak::update;

static int fails = 0;
#define CHECK(c) do { if (!(c)) { printf("ПРОВАЛ %s:%d %s\n", __FILE__, __LINE__, #c); ++fails; } } while (0)

static const std::string PUB = "048c802d39e68ec0c18e19ae1d75c73ed2ea6199d0a013caea1cbff3c46202a91e4df7af0d18192f26f70843cfdfea557c67b6da651fba0f71c5d9e5e78bd7348c";
static const std::string SIG = "3045022100b1745d343488b6e215a4fb3a494e57899da06e3b3f167933aa7b1d2dce7c02be022002ccf5933bf7854dee19418c89a025db29ed99c4fea5b5b810db1c64604660dd";
static u8 g_key[65];
static bool ok(const std::string& s) { return signedBy(s.data(), s.size(), g_key); }

int main() {
    for (int i = 0; i < 65; ++i) g_key[i] = (u8)(hexDigit(PUB[i * 2]) << 4 | hexDigit(PUB[i * 2 + 1]));
    const std::string top = "YVAK-UPDATE 1\n", rest = "version 2.1\nbuild 5\nend\n", sig = "sig " + SIG + "\n";
    CHECK(ok(top + rest + sig));
    CHECK(ok(top + "url https://yvak.ru/a.iso\nnews Новое\n" + rest + sig));      // дописал сайт
    CHECK(!ok(top + "version 2.2\nbuild 5\nend\n" + sig));
    CHECK(!ok(top + "file x\n" + rest + sig));
    CHECK(!ok(top + " url подделка\n" + rest + sig));                             // разбор такую строку примет
    CHECK(!ok(top + rest));
    CHECK(!ok(top + rest + "sig \n"));
    CHECK(!ok(top + rest + "sig zz\n"));
    CHECK(!ok(top + rest + "sig " + std::string(400, 'a') + "\n"));
    CHECK(!ok(top + "version 2.1\nbuild 5\nend"));
    CHECK(!ok(""));
    for (size_t i = 0; i < SIG.size(); i += 9) {
        std::string s = SIG;
        s[i] = s[i] == '0' ? '1' : '0';
        CHECK(!ok(top + rest + "sig " + s + "\n"));
    }
    std::string all = top + rest + sig;
    CHECK(!signedBy(all.data(), all.size(), RELEASE_KEY));                         // чужой ключ
    puts(fails ? "подпись обновления: ПРОВАЛ" : "подпись обновления: ok");
    return fails != 0;
}
