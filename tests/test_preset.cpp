// Предустановка (lib/preset.hpp) и сумма пароля входа (lib/passhash.hpp).
#include "lib/preset.hpp"
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>
using namespace yvak;
static int fails = 0;
#define CHECK(c) do { if (!(c)) { printf("ПРОВАЛ %s:%d %s\n", __FILE__, __LINE__, #c); ++fails; } } while (0)

static bool take(const std::string& s, preset::Preset& p) { int bad; return preset::parse(s.data(), s.size(), p, bad); }

int main() {
    std::vector<u8> work(passhash::workSize());
    u8 salt[16];
    for (int i = 0; i < 16; ++i) salt[i] = (u8)(i * 3);
    char h[passhash::CAP], h2[passhash::CAP];
    CHECK(passhash::make("пароль", salt, work.data(), h) && strlen(h) == passhash::CAP - 1);
    // hashlib.scrypt("пароль", salt=соль, n=32768, r=8, p=1, dklen=32)
    CHECK(std::string(h) == "s1$15$000306090c0f1215181b1e2124272a2d$c4704bc2ba9aa9eb64103262a5565a72b3e184bfb1c1d91e5b3623e1ed15ec90");
    CHECK(passhash::check("пароль", h, work.data()) && !passhash::check("Пароль", h, work.data()) && !passhash::check("", h, work.data()));
    salt[0] ^= 1;
    CHECK(passhash::make("пароль", salt, work.data(), h2) && strcmp(h, h2));
    CHECK(!passhash::valid("0123456789abcdef") && !passhash::valid("") && !passhash::valid("s1$20$00$00") && !passhash::valid((std::string(h) + "0").c_str()));

    preset::Preset p, q;
    strcpy(p.name, "Кабинет 12"); strcpy(p.login, "uchitel"); strcpy(p.pass, h); strcpy(p.lang, "ru");
    strcpy(p.ssid, "Школа = 5"); strcpy(p.key, "секрет=да"); strcpy(p.off, "connect,share"); p.tz = -210;
    char text[preset::TEXT_MAX];
    int n = preset::render(p, text, sizeof(text)), bad;
    CHECK(n > 0 && preset::parse(text, (u64)n, q, bad) && !bad);
    CHECK(!memcmp(&p, &q, sizeof(p)));
    CHECK(preset::listed(q.off, "connect") && preset::listed(q.off, "share") && !preset::listed(q.off, "shar") && !preset::listed("", "x"));

    CHECK(take("\xEF\xBB\xBFYVAK-SETUP 1\r\n# заметка\r\n\r\nlogin=phil\r\npassword=1234\r\ntz=180", q) && !strcmp(q.login, "phil") && !strcmp(q.password, "1234") && q.tz == 180);
    const char* M = "YVAK-SETUP 1\n";
    auto no = [&](const std::string& s) { return !take(s, q); };
    CHECK(no("") && no("YVAK-SETUP 2\n") && no("login=a\n"));
    CHECK(no(std::string(M) + "of=connect\n") && no(std::string(M) + "off=Connect\n") && no(std::string(M) + "off\n"));
    CHECK(no(std::string(M) + "tz=\n") && no(std::string(M) + "tz=9000\n") && no(std::string(M) + "tz=99999999999999\n") && no(std::string(M) + "tz=1x\n"));
    CHECK(no(std::string(M) + "lang=de\n") && no(std::string(M) + "wifikey=12345678\n") && no(std::string(M) + "wifi=a\nwifikey=1234567\n"));
    CHECK(no(std::string(M) + "pass=1234\n") && no(std::string(M) + "login=" + std::string(32, 'a') + "\n") && !no(std::string(M) + "login=" + std::string(31, 'a') + "\n"));
    for (const char* l : { "..", "a/b", "a:b", "a b", "linux", ".x" }) CHECK(no(std::string(M) + "login=" + l + "\n"));
    CHECK(no(std::string(M) + "name=a\tb\n") && no(std::string(M) + std::string(5000, '#')));
    CHECK(!preset::parse((std::string(M) + "login=a\nof=1\n").data(), 26, q, bad) && bad == 3);
    strcpy(p.name, "a\nlogin=root");
    CHECK(!preset::render(p, text, sizeof(text)));
    // Обрывки и мусор не выводят за край.
    std::string all(text, 0);
    p.name[0] = 0; n = preset::render(p, text, sizeof(text));
    for (int i = 0; i <= n; ++i) { std::vector<char> b(text, text + i); int x; preset::parse(b.data(), b.size(), q, x); }
    puts(fails ? "предустановка: ПРОВАЛ" : "предустановка: ok");
    return fails != 0;
}
