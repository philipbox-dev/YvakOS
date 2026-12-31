// Проверка SMB на хосте: криптография по эталонам из стандартов, чужие данные, и по желанию
// живой сервер (SMB_PORT, SMB_USER, SMB_PASS, SMB_SHARE).
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>
#include <ctime>
#include <chrono>
#include <sys/socket.h>
#include <netinet/in.h>
#include <arpa/inet.h>
#include <netinet/tcp.h>
#include <unistd.h>
#include "net/smb.hpp"
#include "net/smb_find.hpp"
using namespace yvak;
using namespace yvak::net::smb;
static int bad = 0;
#define CHECK(x) do { if (!(x)) { printf("ПРОВАЛ %s:%d %s\n", __FILE__, __LINE__, #x); ++bad; } } while (0)
static std::string hex(const u8* d, int n) { std::string s; char b[3]; for (int i = 0; i < n; ++i) { snprintf(b, 3, "%02x", d[i]); s += b; } return s; }
static std::vector<u8> un(const char* h) { std::vector<u8> v; for (; h[0] && h[1]; h += 2) { char b[3] = { h[0], h[1], 0 }; v.push_back((u8)strtol(b, 0, 16)); } return v; }

struct Net : Wire {
    int s = -1;
    bool dial(int port) {
        s = socket(AF_INET, SOCK_STREAM, 0);
        sockaddr_in a{}; a.sin_family = AF_INET; a.sin_port = htons((uint16_t)port); a.sin_addr.s_addr = inet_addr("127.0.0.1");
        int one = 1; setsockopt(s, IPPROTO_TCP, TCP_NODELAY, &one, sizeof one);
        return !connect(s, (sockaddr*)&a, sizeof a);
    }
    ~Net() { if (s >= 0) ::close(s); }
    std::vector<u8> log;
    bool send(const u8* d, int n) override { while (n) { ssize_t k = ::send(s, d, (size_t)n, MSG_NOSIGNAL); if (k <= 0) return false; d += k; n -= (int)k; } return true; }
    bool recv(u8* d, int n) override { u8* b = d; int all = n; while (n) { ssize_t k = ::recv(s, d, (size_t)n, 0); if (k <= 0) return false; d += k; n -= (int)k; } log.insert(log.end(), b, b + all); return true; }
    void random(u8* d, int n) override { while (n--) *d++ = (u8)rand(); }
    u64 stamp() override { return ((u64)time(nullptr) + 11644473600ull) * 10000000ull; }
};
// Чужие данные вместо сервера: записанный разговор с порчей.
struct Tape : Wire {
    std::vector<u8> d; size_t at = 0;
    bool send(const u8*, int) override { return true; }
    bool recv(u8* o, int n) override { if (at + (size_t)n > d.size()) return false; memcpy(o, &d[at], (size_t)n); at += (size_t)n; return true; }
    void random(u8* o, int n) override { memset(o, 7, (size_t)n); }
    u64 stamp() override { return 1; }
};

static void vectors() {
    u8 o[64];
    md4((const u8*)"", 0, o); CHECK(hex(o, 16) == "31d6cfe0d16ae931b73c59d7e0c089c0");
    md4((const u8*)"message digest", 14, o); CHECK(hex(o, 16) == "d9130a8164549fe818874806e1c7014b");
    md4((const u8*)"12345678901234567890123456789012345678901234567890123456789012345678901234567890", 80, o);
    CHECK(hex(o, 16) == "e33b4ddc9c38f2199c3e7b164fcc0536");
    CHECK(ntlmKey("User", "Domain", "Password", o) && hex(o, 16) == "0c868a403bfd7a93a3001ef22ef02e3f");     // MS-NLMP 4.2.4.1.1
    auto k = un("2b7e151628aed2a6abf7158809cf4f3c"), m = un("6bc1bee22e409f96e93d7e117393172aae2d8a571e03ac9c9eb76fac45af8e5130c81c46a35ce411e5fbc1191a0a52eff69f2445df4f9b17ad2b417be66c3710");
    cmac(k.data(), m.data(), 0, o); CHECK(hex(o, 16) == "bb1d6929e95937287fa37d129b756746");
    cmac(k.data(), m.data(), 16, o); CHECK(hex(o, 16) == "070a16b46b4d4144f79bdd9dd04a287c");
    cmac(k.data(), m.data(), 40, o); CHECK(hex(o, 16) == "dfa66747de9ae63030ca32611497c827");
    cmac(k.data(), m.data(), 64, o); CHECK(hex(o, 16) == "51f0bebf7e3b9d92fc49741779363cfe");
    u8 w[64]; char t[64];
    int n = utf16("Папка \xF0\x9F\x90\x9F", w, 64); CHECK(n == 16 && utf8(w, n, t, 64) > 0 && !strcmp(t, "Папка \xF0\x9F\x90\x9F"));
    CHECK(utf16("\xD0", w, 64) == -1 && utf8(w, 16, t, 5) == -1);
    CHECK(upper(0x444) == 0x424 && upper(0x451) == 0x401 && upper('z') == 'Z' && upper('1') == '1');
    for (bool g : { false, true }) {
        u8 key[16] = { 1 }, nonce[16] = { 2 }, aad[32] = { 3 }, tag[16], d[100]; for (int i = 0; i < 100; ++i) d[i] = (u8)i;
        CHECK(crypt(g, true, key, nonce, aad, 32, d, 100, tag) && d[50] != 50);
        u8 e[100]; memcpy(e, d, 100);
        CHECK(crypt(g, false, key, nonce, aad, 32, d, 100, tag) && d[50] == 50);
        e[3] ^= 1; CHECK(!crypt(g, false, key, nonce, aad, 32, e, 100, tag));
    }
}

static void names() {
    Address a;
    CHECK(net::smb::parseAddress("\\\\nas\\Общая папка\\a\\b", a) && !strcmp(a.host, "nas") && !strcmp(a.share, "Общая папка") && !strcmp(a.dir, "a/b") && a.port == 445);
    CHECK(net::smb::parseAddress("smb://10.0.0.5:4455/docs/", a) && a.port == 4455 && !strcmp(a.share, "docs") && !a.dir[0]);
    CHECK(net::smb::parseAddress("nas ", a) && !strcmp(a.host, "nas") && !a.share[0]);
    for (const char* s : { "", "\\\\", "a b", "me@nas/x", "nas:0/x", "nas:99999/x", "nas:x", "nas/docs/../../x" }) CHECK(!net::smb::parseAddress(s, a));
    u8 q[1500]; int n = nbQuery("Nas", q);
    CHECK(n == 50 && q[13] == 'E' && q[14] == 'O' && q[43] == 'C' && q[44] == 'A' && q[47] == 0x20);
    // Ответ на "как тебя зовут": группа, потом имя службы файлов.
    std::vector<u8> r(q, q + 12); r[2] = 0x84; r[5] = 0; r[7] = 1; r.insert(r.end(), q + 12, q + 46);
    for (int v : { 0, 0x21, 0, 1, 0, 0, 0, 0, 0, 37, 2 }) r.push_back((u8)v);
    auto one = [&](const char* s, u8 kind, u8 fl) { char t[16]; snprintf(t, 16, "%-15s", s); r.insert(r.end(), t, t + 15); r.push_back(kind); r.push_back(fl); r.push_back(0); };
    one("WORKGROUP", 0x20, 0x84); one("HOMEPC", 0x20, 4);
    char nm[16]; CHECK(nbName(r.data(), (int)r.size(), nm) && !strcmp(nm, "HOMEPC"));
    for (int i = 0; i < 200000; ++i) {
        auto z = r; z[(size_t)rand() % z.size()] = (u8)rand(); z.resize(1 + (size_t)rand() % z.size());
        u32 ip; std::vector<u8> x(z);
        nbName(x.data(), (int)x.size(), nm); nbAddress(x.data(), (int)x.size(), ip); localAddress(x.data(), (int)x.size(), "a.local", ip);
    }
    n = localQuery("nas.local", q, 1500); CHECK(n == 27);
    std::vector<u8> l(q, q + n); l[2] = 0x84; l[5] = 0; l[7] = 1;
    for (int v : { 0, 0, 0, 9, 0, 4, 192, 168, 1, 7 }) l.push_back((u8)v);
    u32 ip = 0; CHECK(localAddress(l.data(), (int)l.size(), "NAS.local", ip) && ip == 0xC0A80107);
    u8 rnd[16] = { 1 };
    CHECK(wsdProbe(rnd, (char*)q, 1400) < 1300 && strstr((char*)q, "urn:uuid:01000000-0000-0000-0000-000000000000<") && !wsdComputer(q, 900));
}

static bool count(void* c, const char* n, const Info& i) { auto* v = static_cast<std::vector<std::string>*>(c); v->push_back(std::string(n) + (isDir(i.attr) ? "/" : ":" + std::to_string(i.size))); return true; }
static void share(void*, const char* n, const char* note, u32 kind) { printf("  папка %s (%s) %x\n", n, note, kind); }

static void live(int port) {
    const char* user = getenv("SMB_USER"); const char* pass = getenv("SMB_PASS"); const char* sh = getenv("SMB_SHARE");
    std::vector<u8> mem(Client::BUF), page(1 << 20);
    { Net n; CHECK(n.dial(port)); Client c(n, mem.data()); CHECK(!c.login(user, "", "не тот") && c.why == BAD_LOGIN); }
    { Net n; CHECK(n.dial(port)); Client c(n, mem.data()); CHECK(!c.login("nikto-takoi", "", "x") && c.why == BAD_LOGIN); }
    { Net n; CHECK(n.dial(port)); Client c(n, mem.data()); bool ok = c.login("", "", "") && c.openShare("\\\\127.0.0.1\\open"); std::vector<std::string> v;
      ok = ok && c.list("", count, &v, page.data(), 1 << 16); printf("без имени: %s, файлов %zu, только чтение %d (%x)\n", ok ? "да" : whyText(c.why), v.size(), c.readOnly, c.lastStatus); CHECK(ok); }
    Net n; CHECK(n.dial(port));
    Client c(n, mem.data());
    bool ok = c.login(user, "", pass);
    printf("вход: %d %s, версия %x, имя %s, статус %x\n", ok, whyText(c.why), c.dialect, c.computer, c.lastStatus);
    CHECK(ok); if (!ok) return;
    if (c.openShare("\\\\127.0.0.1\\IPC$")) { bool r = c.shares("\\\\127.0.0.1", share, nullptr, page.data(), (u32)page.size()); printf("список папок: %s %x\n", r ? "есть" : whyText(c.why), c.lastStatus); }
    CHECK(!c.openShare("\\\\127.0.0.1\\net-takoi") && c.why == NO_SHARE && c.alive);
    ok = c.openShare((std::string("\\\\127.0.0.1\\") + sh).c_str());
    printf("папка: %d %s, шифрование %d, только чтение %d\n", ok, whyText(c.why), c.encrypted, c.readOnly); CHECK(ok); if (!ok) return;
    std::vector<std::string> v;
    CHECK(c.list("", count, &v, page.data(), 1 << 16) && v.size() >= 3);
    v.clear(); CHECK(c.list("Папка", count, &v, page.data(), 1 << 16)); printf("в большой папке %zu\n", v.size()); CHECK(v.size() == 1501);
    CHECK(!c.list("нет", count, &v, page.data(), 1 << 16) && c.why == NOT_FOUND);
    u64 tot = 0, fr = 0; CHECK(c.space(tot, fr) && tot > fr && fr);
    std::vector<u8> big(9000001), back(big.size() + 10); for (size_t i = 0; i < big.size(); ++i) big[i] = (u8)(i * 31 + (i >> 9));
    FileId id; Info inf;
    c.remove("проба.bin"); c.remove("новое имя.bin"); c.remove("каталог");
    CHECK(c.open("проба.bin", Client::NEW_FILE, id));
    auto t0 = std::chrono::steady_clock::now();
    CHECK(c.write(id, 0, big.data(), big.size()) && c.close(id));
    auto t1 = std::chrono::steady_clock::now();
    CHECK(!c.open("проба.bin", Client::NEW_FILE, id) && c.why == EXISTS);
    CHECK(c.open("проба.bin", Client::READING, id, &inf) && inf.size == big.size());
    u64 at = 0; for (;;) { i64 r = c.read(id, at, back.data() + at, Client::STEP); if (r <= 0) { CHECK(!r); break; } at += (u64)r; }
    auto t2 = std::chrono::steady_clock::now();
    auto sp = [&](auto a, auto b) { return 9.0 / std::chrono::duration<double>(b - a).count(); };
    printf("запись %.0f МБ/с, чтение %.0f МБ/с\n", sp(t0, t1), sp(t1, t2));
    CHECK(at == big.size() && !memcmp(back.data(), big.data(), at) && c.close(id));
    CHECK(c.rename("проба.bin", "новое имя.bin", false));
    CHECK(c.open("каталог", Client::NEW_DIR, id) && c.close(id));
    CHECK(c.rename("новое имя.bin", "каталог\\внутри", false));
    CHECK(!c.remove("каталог") && c.why == NOT_EMPTY);
    CHECK(c.remove("каталог\\внутри") && c.remove("каталог") && c.ping() && c.alive);
}

static void fuzz(int port) {
    // Запись честного разговора без имени: у него нет подписи, и порча доходит до разбора.
    std::vector<u8> mem(Client::BUF), page(1 << 16), tape;
    auto talk = [&](Wire& w) { Client c(w, mem.data()); std::vector<std::string> v; u64 a, b; FileId id; u8 d[64];
        if (!c.login("", "", "") || !c.openShare("\\\\127.0.0.1\\open")) return;
        if (!c.list("", count, &v, page.data(), 1 << 16)) return;
        c.space(a, b); if (c.open("open.txt", Client::READING, id)) c.read(id, 0, d, 64); };
    { Net n; if (!n.dial(port)) return; talk(n); tape = n.log; }
    printf("порча: запись %zu байт\n", tape.size());
    for (int i = 0; i < 60000; ++i) {
        Tape t; t.d = tape;
        for (int k = 1 + rand() % 3; k--;) { size_t p = (size_t)rand() % t.d.size(); t.d[p] = rand() & 1 ? (u8)rand() : (u8)(rand() & 1 ? 0xFF : 0); }
        talk(t);
    }
}

int main() {
    vectors();
    names();
    if (const char* p = getenv("SMB_PORT")) { live(atoi(p)); fuzz(atoi(p)); }
    printf(bad ? "smb: провалов %d\n" : "smb: всё сошлось\n", bad);
    return bad != 0;
}
