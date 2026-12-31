// Данные под паролем (lib/sealed.hpp) и записи хранилища паролей (desk/vault_data.hpp).
#include "lib/sealed.hpp"
#include "desk/vault_data.hpp"
#include <chrono>
#include <cstdio>
#include <cstring>
#include <random>
#include <string>
#include <vector>
using namespace yvak;
using namespace yvak::desk;

static int fails = 0;
#define CHECK(c) do { if (!(c)) { printf("ПРОВАЛ %s:%d %s\n", __FILE__, __LINE__, #c); ++fails; } } while (0)

static std::string hex(const u8* p, int n) { std::string s; char b[3]; while (n--) { snprintf(b, 3, "%02x", *p++); s += b; } return s; }
static void rnd(void* p, int n) { static std::mt19937 g(7); for (int i = 0; i < n; ++i) static_cast<u8*>(p)[i] = (u8)g(); }

static void key(const char* pass, const sealed::Params& a, u8* out, int n) {
    std::vector<u32> w(sealed::workSize(a) / 4 + 1);
    CHECK(sealed::scrypt(pass, strlen(pass), a, reinterpret_cast<u8*>(w.data()), out, (u64)n));
}

static void crypto() {
    // Соль здесь всегда 16 байт, поэтому сверено с hashlib.scrypt (OpenSSL), а не с примером из RFC.
    sealed::Params a;
    a.logN = 10; a.r = 8; a.p = 2;
    memcpy(a.salt, "0123456789abcdef", 16);
    u8 k[64];
    key("password", a, k, 64);
    CHECK(hex(k, 64) == "6c4682022c91603011b8d5c695013b3e5cb3fbf25595fa084342814372ad3f02a8f70cc20dd772eedbb12efa0b97ce14609492bceba43058fb5a03ed4a59befc");
    a = sealed::Params();
    memcpy(a.salt, "0123456789abcdef", 16);
    auto t0 = std::chrono::steady_clock::now();
    key("пароль", a, k, 32);
    printf("  ключ из пароля за %.0f мс\n", std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count());

    std::string text = "Секрет, который никто не прочтёт";
    std::vector<u8> f(sealed::HEAD + text.size());
    memcpy(f.data() + sealed::HEAD, text.data(), text.size());
    u8 nonce[12] = { 1, 2, 3 };
    sealed::seal(f.data(), text.size(), a, k, nonce);
    CHECK(memcmp(f.data() + sealed::HEAD, text.data(), 8));
    sealed::Params b;
    CHECK(sealed::readParams(f.data(), f.size(), b) && b.logN == a.logN && !memcmp(a.salt, b.salt, 16));
    CHECK(!sealed::readParams(f.data(), f.size() - 1, b) && !sealed::readParams(f.data(), 10, b));
    for (size_t i = 0; i < f.size(); i += 3) {               // любой изменённый байт
        auto g = f;
        g[i] ^= 1;
        CHECK(!sealed::open(g.data(), g.size(), k));
        CHECK(memcmp(g.data() + sealed::HEAD, text.data(), 8));
    }
    auto g = f;
    k[0] ^= 1;
    CHECK(!sealed::open(g.data(), g.size(), k));
    k[0] ^= 1;
    CHECK(sealed::open(f.data(), f.size(), k) && !memcmp(f.data() + sealed::HEAD, text.data(), text.size()));
    f[8] = 40;
    CHECK(!sealed::readParams(f.data(), f.size(), b));
}

static void entries() {
    static vault::Entry e[4], o[4];
    vault::put(vault::field(e[0], 0), "Почта", 10);
    vault::put(vault::field(e[0], 3), "a,b\"c", 5);
    vault::put(vault::field(e[1], 2), "phil", 4);
    std::string buf(sizeof(e), 0);
    u64 n = vault::render(e, 2, buf.data());
    CHECK(vault::parse(buf.data(), n, o, 4) == 2 && !strcmp(o[0].title, "Почта") && !strcmp(o[0].pass, "a,b\"c") && !strcmp(o[1].login, "phil"));
    CHECK(vault::parse("", 0, o, 4) == 0 && vault::parse("\x1E", 1, o, 1) == 1);
    std::string big(300, 'x');
    big.insert(94, "я");                                     // граница поля приходится на середину буквы
    vault::put(vault::field(e[2], 0), big.data(), (int)big.size());
    CHECK(strlen(e[2].title) == 94);

    std::string chrome = "name,url,username,password,note\r\nyvak.ru,https://yvak.ru/,phil,\"p,\"\"q\",\r\n\"a\nb\",https://x/,u,p,n\r\n";
    CHECK(vault::fromCsv(chrome.data(), chrome.size(), o, 4) == 2 && !strcmp(o[0].pass, "p,\"q") && !strcmp(o[1].title, "a\nb") && !strcmp(o[1].note, "n"));
    std::string fox = "\"url\",\"username\",\"password\",\"httpRealm\"\n\"https://a.ru/x\",\"u\",\"p\",\"\"";
    CHECK(vault::fromCsv(fox.data(), fox.size(), o, 4) == 1 && !strcmp(o[0].title, "a.ru"));
    CHECK(vault::fromCsv("a,b\n1,2\n", 8, o, 4) == -1 && vault::fromCsv("", 0, o, 4) == -1);

    // RFC 6238, секрет "12345678901234567890", последние шесть цифр.
    const char* s = "GEZDGNBVGY3TQOJQGEZDGNBVGY3TQOJQ";
    CHECK(vault::totp(s, 59) == 287082 && vault::totp(s, 1111111109) == 81804 && vault::totp(s, 20000000000ull) == 353130);
    CHECK(vault::totp("otpauth://totp/a?secret=gezdgnbvgy3tqojqgezdgnbvgy3tqojq&issuer=x", 59) == 287082);
    CHECK(vault::totp("", 59) == -1 && vault::totp("привет", 59) == -1);

    char p[65];
    for (int i = 0; i < 200; ++i) {
        vault::generate(p, 8 + i % 50, i & 1, rnd);
        CHECK((int)strlen(p) == 8 + i % 50 && !strpbrk(p, "loIO01"));
    }
}

int main() {
    crypto();
    entries();
    puts(fails ? "под паролем: ПРОВАЛ" : "под паролем: ok");
    return fails != 0;
}
