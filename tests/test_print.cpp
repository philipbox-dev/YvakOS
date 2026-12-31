// Печать: PWG-растр туда и обратно, IPP, ответ HTTP, mDNS, список страниц. Аргумент - файл,
// куда сложить пробный растр (проверить ippeveprinter или cups).
#include <cstdio>
#include <cstdlib>
#include <string>
#include <vector>
#include "doc/pwg.hpp"
#include "net/ipp.hpp"
using namespace yvak;
namespace yvak::heap { void* kmalloc(u64 n) { return malloc(n ? n : 1); } void kfree(void* p) { free(p); } }
static int g_bad = 0;
#define CHECK(x) do { if (!(x)) { printf("ПРОВАЛ %d: %s\n", __LINE__, #x); ++g_bad; } } while (0)
using Bytes = std::vector<u8>;
static bool sink(void* c, const u8* d, u64 n) { auto& b = *(Bytes*)c; b.insert(b.end(), d, d + n); return true; }

static void raster(const char* save) {
    for (bool color : { false, true }) {
        const int W = 331, H = 700, B = color ? 3 : 1;
        std::vector<Bytes> img(H, Bytes(W * B, 255));
        for (int y = 0; y < H; ++y) for (int x = 0; x < W * B; ++x)
            if (y > 400 || (y > 50 && y < 60)) img[y][x] = y % 3 == 0 ? (u8)rand() : y % 3 == 1 ? (u8)(x / 40) : (u8)(rand() % 2);
        Bytes f; doc::PwgWriter w(sink, &f); doc::PwgPage p; p.width = W; p.height = H; p.color = color; p.pages = 1;
        w.start(); w.beginPage(p); Bytes prev(W * B);
        for (auto& r : img) w.row(r.data(), prev.data());
        w.endPage(prev.data());
        size_t at = 4 + 1796; int y = 0;
        while (at < f.size() && y < H) {
            int rep = f[at++] + 1; Bytes line;
            while ((int)line.size() < W * B) {
                int c = f[at++];
                if (c < 128) { for (int i = 0; i <= c; ++i) line.insert(line.end(), &f[at], &f[at] + B); at += B; }
                else { int k = (257 - c) * B; CHECK(c > 128); line.insert(line.end(), &f[at], &f[at] + k); at += k; }
            }
            CHECK((int)line.size() == W * B);
            for (int i = 0; i < rep && y < H; ++i) CHECK(line == img[y++]);
        }
        CHECK(y == H && at == f.size());
        if (save && !color) { FILE* o = fopen(save, "wb"); fwrite(f.data(), 1, f.size(), o); fclose(o); }
    }
}

static void ippTest() {
    net::ipp::Request q(net::ipp::OP_PRINT_JOB, "ipp://a/ipp/print");
    q.group(net::ipp::T_JOB); q.number(net::ipp::T_INTEGER, "copies", 3);
    q.value(net::ipp::T_BEGIN_COLLECTION, "media-col", "", 0); q.text(net::ipp::T_KEYWORD, "", "x"); q.value(net::ipp::T_END_COLLECTION, "", "", 0);
    q.text(net::ipp::T_KEYWORD, "sides", "one-sided"); q.text(net::ipp::T_KEYWORD, "", "two"); q.end();
    std::string log; u16 st = 0;
    auto cb = [&](const char* n, u8, const u8* v, int k) { log += std::string(n) + "=" + (std::string(n) == "copies" ? std::to_string(net::ipp::num(v, k)) : std::string((const char*)v, k)) + ";"; };
    CHECK(net::ipp::parse((const u8*)q.data(), q.size(), st, cb) && st == 2);
    CHECK(log.find("copies=3;sides=one-sided;sides=two;") != std::string::npos);
    for (u64 n = 0; n < q.size(); ++n) { Bytes b(q.data(), q.data() + n); CHECK(!net::ipp::parse(b.data(), n, st, cb)); }
    for (int i = 0; i < 20000; ++i) { Bytes b(q.data(), q.data() + q.size()); for (int k = 0; k < 4; ++k) b[rand() % b.size()] = (u8)rand(); log.clear(); net::ipp::parse(b.data(), b.size(), st, cb); }
}

static void httpTest() {
    auto run = [](std::string s, bool eof, int& st, std::string& body) { doc::Text t; Bytes b(s.begin(), s.end()); b.reserve(1); int r = net::ipp::httpReply(b.data(), b.size(), eof, st, t); body.assign(t.data() ? t.data() : "", t.size()); return r; };
    int st; std::string b;
    std::string full = "HTTP/1.1 100 Continue\r\n\r\nHTTP/1.1 200 OK\r\nContent-Length: 5\r\n\r\nhello";
    for (size_t n = 0; n < full.size(); ++n) CHECK(run(full.substr(0, n), false, st, b) == 0);
    CHECK(run(full, false, st, b) == 1 && st == 200 && b == "hello");
    std::string ch = "HTTP/1.1 200 OK\r\nTransfer-Encoding: chunked\r\n\r\n3\r\nabc\r\nA\r\n0123456789\r\n0\r\n\r\n";
    CHECK(run(ch, false, st, b) == 1 && b == "abc0123456789");
    CHECK(run("HTTP/1.1 200 OK\r\n\r\nxyz", false, st, b) == 0 && run("HTTP/1.1 200 OK\r\n\r\nxyz", true, st, b) == 1 && b == "xyz");
    CHECK(run("ssh-2.0\r\n\r\n", false, st, b) == -1 && run("HTTP/1.1 200 OK\r\nTransfer-Encoding: chunked\r\n\r\nFFFFFFFFFF\r\n", false, st, b) == -1);
    for (int i = 0; i < 20000; ++i) { std::string s = i & 1 ? full : ch; for (int k = 0; k < 3; ++k) s[rand() % s.size()] = (char)rand(); run(s, i & 2, st, b); }
}

static void mdnsTest() {
    Bytes d = { 0, 7, 0x84, 0, 0, 1, 0, 1, 0, 0, 0, 3 };
    auto name = [&](std::vector<std::string> v) { for (auto& s : v) { d.push_back((u8)s.size()); d.insert(d.end(), s.begin(), s.end()); } d.push_back(0); };
    auto rr = [&](int t, Bytes v) { for (int x : { 0, t, 0, 1, 0, 0, 0, 10, 0, (int)v.size() }) d.push_back((u8)x); d.insert(d.end(), v.begin(), v.end()); };
    name({ "_ipp", "_tcp", "local" }); for (int x : { 0, 12, 128, 1 }) d.push_back((u8)x);
    d.push_back(0xC0); d.push_back(12); int inst = (int)d.size() + 10; Bytes v = { 5 }; for (char c : std::string("M.1 x")) v.push_back((u8)c); v.push_back(0xC0); v.push_back(12); rr(12, v);
    d.push_back(0xC0); d.push_back((u8)inst); rr(33, { 0, 0, 0, 0, 2, 0x77, 1, 'h', 0 });
    d.push_back(0xC0); d.push_back((u8)inst); Bytes t = { 3, 'a', '=', '1', 12 }; for (char c : std::string("rp=ipp/print")) t.push_back((u8)c); rr(16, t);
    d.push_back(0xC0); d.push_back((u8)inst); rr(1, { 1, 2, 3, 4 });
    net::ipp::Found f[4]; int n = net::ipp::mdnsParse(d.data(), (int)d.size(), f, 4);
    CHECK(n == 1 && !strcmp(f[0].name, "M.1 x") && f[0].port == 631 && !strcmp(f[0].path, "ipp/print"));
    for (int i = 0; i < 50000; ++i) { Bytes b = d; for (int k = 0; k < 4; ++k) b[rand() % b.size()] = (u8)rand(); b.resize(rand() % b.size() + 1); net::ipp::mdnsParse(b.data(), (int)b.size(), f, 4); }
    u8 q[64]; CHECK(net::ipp::mdnsQuery(q) == 33);
}

int main(int argc, char** argv) {
    srand(1); raster(argc > 1 ? argv[1] : nullptr); ippTest(); httpTest(); mdnsTest();
    int o[64]; auto pl = [&](const char* s, int p) { return net::ipp::pageList(s, p, o, 64); };
    CHECK(pl("", 5) == 5 && pl("1-3, 5", 5) == 4 && o[3] == 4 && pl("2-", 5) == 4 && pl("7", 5) == -1 && pl("3-1", 5) == -1 && pl("a", 5) == -1 && pl("0", 5) == -1 && pl("4-99", 5) == 2);
    printf(g_bad ? "печать: провалов %d\n" : "печать: ок\n", g_bad);
    return g_bad != 0;
}
