// Проверка Bluetooth. Без аргументов: шифры сопряжения против образцов и разбор испорченных пакетов.
// С путём сокета: живой хост, байты HCI (H4) идут в чужой адаптер, см. tests/test_bt.py.
#include <cstdio>
#include <cstdlib>
#include <string>
#include <vector>
#include <deque>
#include <poll.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <time.h>
#include <unistd.h>
#include "net/bt/host.hpp"
#include "net/bt/crypt.hpp"
#include "net/bt/loader.hpp"
#include "net/bt/ath3k.hpp"
#include "net/bt/profiles.hpp"
#include <cmath>
using namespace yvak;
using namespace yvak::net::bt;

static int bad = 0;
#define CHECK(x) do { if (!(x)) { printf("провал: %d %s\n", __LINE__, #x); ++bad; } } while (0)
static bool eq(const u8* a, const u8* b, int n) { for (int i = 0; i < n; ++i) if (a[i] != b[i]) return false; return true; }
// Образцы записаны старшим байтом вперёд, как в стандарте, у нас всё наоборот.
template <int N> struct Hex {
    u8 b[N];
    Hex(const char* s) { for (int i = 0; i < N; ++i) b[N - 1 - i] = (u8)strtoul(std::string(s + i * 2, 2).c_str(), nullptr, 16); }
};

static void vectors() {
    u8 o[32], o2[16];
    // Core, том 3, часть H: 2.2.3, 2.2.4
    c1(Hex<16>("00000000000000000000000000000000").b, Hex<16>("5783D52156AD6F0E6388274EC6702EE0").b, Hex<7>("07071000000101").b, Hex<7>("05000800000302").b,
       1, Hex<6>("A1A2A3A4A5A6").b, 0, Hex<6>("B1B2B3B4B5B6").b, o);
    CHECK(eq(o, Hex<16>("1e1e3fef878988ead2a74dc5bef13b86").b, 16));
    s1(Hex<16>("00000000000000000000000000000000").b, Hex<16>("000F0E0D0C0B0A091122334455667788").b, Hex<16>("010203040506070899AABBCCDDEEFF00").b, o);
    CHECK(eq(o, Hex<16>("9a1fe1f0e8b0f49b5b4216ae796da062").b, 16));
    // Приложение D: общий ключ, f4, f5, f6, g2, ah
    const Hex<32> u("20b003d2f297be2c5e2c83a7e9f9a5b9eff49111acf4fddbcc0301480e359de6"), v("55188b3d32f6bb9a900afcfbeed4e72a59cb9ac2f19d7cfb6b4fdd49f47fc5fd");
    const Hex<32> uy("dc809c49652aeb6d63329abf5a52155c766345c28fed3024741c8ed01589d28b"), a("3f49f6d4a3c55f3874c9b3e3d2103f504aff607beb40b7995899b8a6cd3c1abd");
    const Hex<32> pbx("1ea1f0f01faf1d9609592284f19e4c0047b58afd8615a69f559077b22faaa190"), pby("4c55f33e429dad377356703a9ab85160472d1130e28e36765f89aff915b1214a");
    const Hex<32> dh("ec0234a357c8ad05341010a60a397d9b99796b13b4f866f1868d34f373bfa698");
    CHECK(p256Shared(a.b, pbx.b, pby.b, o) && eq(o, dh.b, 32));
    Hex<32> off = uy; off.b[0] ^= 1;
    CHECK(!p256Shared(a.b, u.b, off.b, o));                                  // точка не на кривой
    const Hex<16> x("d5cb8454d177733effffb2ec712baeab"), y("a6e8e7cc25a75f6e216583f7ff3dc4cf");
    f4(u.b, v.b, x.b, 0, o);
    CHECK(eq(o, Hex<16>("f2c916f107a9bd1cf1eda1bea974872d").b, 16));
    CHECK(g2(u.b, v.b, x.b, y.b) == 0x2f9ed5bau % 1000000u);
    const Hex<6> a1("56123737bfce"), a2("a713702dcfc1");
    f5(dh.b, x.b, y.b, 0, a1.b, 0, a2.b, o, o2);
    CHECK(eq(o, Hex<16>("2965f176a1084a02fd3f6a20ce636e20").b, 16));
    CHECK(eq(o2, Hex<16>("6986791169d7cd23980522b594750a38").b, 16));
    f6(Hex<16>("2965f176a1084a02fd3f6a20ce636e20").b, x.b, y.b, Hex<16>("12a3343bb453bb5408da42d20c2d0fc8").b, Hex<3>("010102").b, 0, a1.b, 0, a2.b, o);
    CHECK(eq(o, Hex<16>("e3c473989cd0e8c5d26c0b09da958f61").b, 16));
    CHECK(resolves(Hex<16>("ec0234a357c8ad05341010a60a397d9b").b, Hex<6>("7081940dfbaa").b));
    CHECK(!resolves(Hex<16>("ec0234a357c8ad05341010a60a397d9b").b, Hex<6>("7081940dfbab").b));
}

static bool nothing(void*, const u8*, int) { return true; }
static void rnd(u8* d, int n) { for (int i = 0; i < n; ++i) d[i] = (u8)rand(); }

// Мусор с эфира и от адаптера: стек не выходит за край буферов и не сходит с ума.
static void garbage() {
    static Host h;
    static Events ev;
    static ProfileEvents pev;
    static Profiles prof;
    prof.begin(&h, &pev);
    h.setUpper(&prof);
    Io io; io.command = nothing; io.acl = nothing; io.random = rnd;
    srand(7);
    u64 now = 0;
    for (int round = 0; round < 60; ++round) {
        h.begin(io, &ev, "ЫвакОС", now);
        auto done = [&](u16 op, std::vector<u8> d) { std::vector<u8> e{ 0x0E, (u8)(d.size() + 3), 1, (u8)op, (u8)(op >> 8) }; e.insert(e.end(), d.begin(), d.end()); h.event(e.data(), (int)e.size(), now); };
        for (u16 op : { 0x0C03, 0x1009, 0x1003, 0x1005, 0x0C01, 0x0C13, 0x0C24, 0x0C56, 0x0C45, 0x0C18, 0x0C6D, 0x2001, 0x2002, 0x0C1A })
            done(op, op == 0x1005 ? std::vector<u8>{ 0, 0, 4, 64, 8, 0, 8, 0 } : op == 0x1003 ? std::vector<u8>{ 0, 255, 255, 255, 255, 255, 255, 255, 255 } : op == 0x2002 ? std::vector<u8>{ 0, 27, 0, 4 } : std::vector<u8>(9, 0));
        CHECK(h.ready());
        const bool le = round & 1;
        Addr a; a.kind = le ? LE_PUBLIC : CLASSIC; for (u8& b : a.b) b = 9;
        Bond bd; bd.a = a; bd.cls = 0x540;
        if (round & 2) h.loadBond(bd);
        h.connect(a);
        const u8 up[] = { 0x03, 11, 0, 1, 0, 9, 9, 9, 9, 9, 9, 1, 0 }, upLe[] = { 0x3E, 19, 1, 0, 1, 0, 0, 0, 9, 9, 9, 9, 9, 9, 24, 0, 0, 0, 44, 1, 0 };
        if (le) h.event(upLe, sizeof(upLe), now); else h.event(up, sizeof(up), now);
        for (int i = 0; i < 4000; ++i) {
            std::vector<u8> d((size_t)(rand() % 90) + 1);
            rnd(d.data(), (int)d.size());
            now += 3;
            if (rand() % 3) {
                // Правдоподобный пакет: верная длина и настоящий канал, внутри мусор.
                static const u16 CID[] = { 1, 4, 5, 6, 0x40, 0x41, 0x42 };
                const int n = (int)d.size(); const u16 cid = CID[rand() % 7];
                std::vector<u8> q{ 1, 0x20, (u8)(n + 4), 0, (u8)n, 0, (u8)cid, 0 };
                if (n > 4 && cid == 1) { d[0] = (u8)(rand() % 13); d[2] = (u8)(n - 4); d[3] = 0; }
                if (cid == 4) d[0] = (u8)(rand() % 0x20);
                if (cid == 6) d[0] = (u8)(rand() % 14);
                q.insert(q.end(), d.begin(), d.end());
                h.acl(std::vector<u8>(q).data(), (int)q.size(), now);
            } else {
                static const u8 CODE[] = { 0x02, 0x06, 0x08, 0x0E, 0x0F, 0x13, 0x16, 0x17, 0x18, 0x22, 0x2F, 0x30, 0x31, 0x32, 0x33, 0x34, 0x36, 0x3B, 0x3E, 0x04, 0x07 };
                std::vector<u8> e{ CODE[rand() % 21], (u8)d.size() };
                e.insert(e.end(), d.begin(), d.end());
                h.event(e.data(), (int)e.size(), now);
            }
            if (i % 50 == 0) { h.tick(now); prof.tick(now); }
            if (i % 700 == 0) h.answer(rand() & 1, 123456);
        }
        h.stop();
    }
}

// Музыка, интернет и сообщения разбирают чужие байты: сопряжённый телефон тоже может прислать что угодно.
static void profileGarbage() {
    struct Hole : net::bt::Port {
        u16 next = 0x40;
        u16 open(u16) override { return ++next; }
        bool send(u16, const u8*, int n) override { CHECK(n > 0 && n <= 1691); return true; }
        void close(u16) override {}
    } hole;
    static MusicEvents mev;
    static Music m; static Messages box; static Bnep net; static rfcomm::Mux mux;
    srand(11);
    sdp::Services sv; sv.boxes = 1; sv.box[0].channel = 9; sv.box[0].types = 2; sv.source = sv.sink = sv.target = true;
    std::vector<u8> d;
    auto random = [&](int max) { d.assign((size_t)(rand() % max) + 1, 0); rnd(d.data(), (int)d.size()); return d.data(); };
    static const char* BITS[] = { "<msg handle=\"", "\" subject='", "&amp;", "&#x", "&#1114112;", "read=\"no\"", ">", "BEGIN:MSG\r\n", "\r\nEND:MSG", "sender_name=\"\xD0", "\xF0\x9F", "<msg ", "=" };
    for (int round = 0; round < 40; ++round) {
        u64 now = 0;
        m.start(&hole, &mev, 0); m.known(sv, 0); m.opened(0x100, 0x19, round & 1, 672, 0); m.opened(0x101, 0x17, false, 672, 0);
        for (int i = 0; i < 6000; ++i) {
            random(80); now += 7;
            if (d.size() > 2 && rand() % 4) d[1] = (u8)(rand() % 14);
            if (d.size() > 2 && rand() % 2) { d[0] = (u8)((d[0] & 0xF0) | rand() % 4); d[2] = (u8)((1 + rand() % 2) << 2); }
            if (d.size() > 14 && rand() % 2) { static const u8 CFG[] = { 1, 0, 7, 6, 0, 0, 0x21, 0x15, 2, 53 }; std::copy(CFG, CFG + 10, d.begin() + 4); d[1] = 3; d[0] &= 0xF0; }
            m.data(0x100, d.data(), (int)d.size(), now);
            if (rand() % 40 == 0) m.opened(0x102, 0x19, false, 672, now);
            random(200); if (d.size() > 14) { d[0] = 0x80 | (d[0] & 0x3F); }
            m.data(0x102, d.data(), (int)d.size(), now);
            random(300);
            if (d.size() > 16) { static const u8 AV[] = { 0x11, 0x0E, 0, 0x48, 0, 0, 0x19, 0x58 }; std::copy(AV, AV + 8, d.begin() + 1); d[0] &= 0xF2; d[3] = (u8)(rand() % 16);
                static const u8 P[] = { 0x10, 0x20, 0x30, 0x31, 0x40, 0x50 }; d[9] = P[rand() % 6]; d[10] = (u8)(rand() % 4); const int left = (int)d.size() - 13; if (left >= 0) { d[11] = (u8)(left >> 8); d[12] = (u8)left; } if (d[9] == 0x20 && left > 9) { d[13] = 2; d[14] = d[15] = d[16] = 0; d[17] = 1; } }
            m.data(0x101, d.data(), (int)d.size(), now);
            m.tick(now);
        }
        m.stop();
        box.start(&hole, sv, 0); box.opened(0x41, true, 1000, 0); box.rfOpened(0, 9, true); box.rfOpened(1, sdp::MNS_CHANNEL, false);
        for (int i = 0; i < 6000; ++i) {
            std::vector<u8> o{ (u8)(rand() % 3 ? 0xA0 : 0x90), 0, 0 };
            if (round & 1) o[0] = (u8)rand();
            if (i < 1) o.insert(o.end(), { 0x10, 0, 4, 0, 0xCB, 0, 0, 0, 1 });
            std::string body;
            for (int k = rand() % 60; k > 0; --k) { if (rand() % 2) body += BITS[rand() % 13]; else body += (char)rand(); }
            const size_t hl = body.size() + 3;
            o.push_back(rand() % 2 ? 0x49 : 0x48); o.push_back((u8)(hl >> 8)); o.push_back((u8)hl); o.insert(o.end(), body.begin(), body.end());
            if (rand() % 20 == 0) { random(30); o.insert(o.end(), d.begin(), d.end()); }
            o[1] = (u8)(o.size() >> 8); o[2] = (u8)o.size();
            box.rfData(rand() % 10 ? 0 : 1, std::vector<u8>(o).data(), (int)o.size());
            if (rand() % 9 == 0) box.open("A1");
            if (rand() % 9 == 0) box.send("+7900", "привет");
            for (int k = 0; k < box.count(); ++k) CHECK(memchr(box.sms(k).text, 0, sizeof(Sms::text)) && memchr(box.sms(k).name, 0, sizeof(Sms::name)));
            if (box.state() == Messages::State::REFUSED || box.state() == Messages::State::OFF) { box.start(&hole, sv, 0); box.opened(0x41, true, 1000, 0); box.rfOpened(0, 9, true); box.rfOpened(1, sdp::MNS_CHANNEL, false); }
        }
        box.stop();
        struct Dull : rfcomm::Wire { bool rfSend(const u8*, int) override { return true; } void rfClose() override {} bool rfAccepts(int c) override { return c & 1; } void rfOpened(int, int, bool) override {} void rfData(int, const u8*, int) override {} void rfClosed(int) override {} } dull;
        mux.open(&dull, round & 1, 900); mux.connect(5);
        net.start(&hole, 0); net.opened(0);
        const u8 yes[4] = { 1, 2, 0, 0 }; u8 a[6] = {}, f[1514];
        net.data(yes, 4, a, a, f, sizeof(f));
        for (int i = 0; i < 8000; ++i) {
            random(120);
            static const u8 CTL[] = { 0x2F, 0x63, 0x0F, 0x43, 0xEF, 0xFF };
            if (d.size() >= 4) {                                 // верная длина и контрольная сумма, внутри мусор
                d[1] = CTL[rand() % 6] | (rand() % 2 ? 0x10 : 0); if (rand() % 2) d[0] = 3;
                const bool cr = (d[1] & ~0x10) == 0xEF && (d[1] & 0x10) && d[0] >> 2;
                const int len = (int)d.size() - 4 - cr;
                if (len >= 0) d[2] = (u8)(len << 1 | 1);
                u8 c = 0xFF; for (int q = 0; q < ((d[1] & ~0x10) == 0xEF ? 2 : 3); ++q) { c ^= d[(size_t)q]; for (int k = 0; k < 8; ++k) c = (u8)(c & 1 ? c >> 1 ^ 0xE0 : c >> 1); }
                d.back() = (u8)(0xFF - c);
            }
            mux.feed(d.data(), (int)d.size());
            if (!mux.active()) mux.open(&dull, rand() & 1, 900);
            random(60); if (rand() % 2) d[0] = (u8)(rand() % 5) | (rand() % 2 ? 0x80 : 0);
            const int k = net.data(d.data(), (int)d.size(), a, a, f, sizeof(f)); CHECK(k >= 0 && k <= 1514);
            if (net.state() != Bnep::State::UP) { net.reset(); net.start(&hole, 0); net.opened(0); net.data(yes, 4, a, a, f, sizeof(f)); }
        }
        mux.shut(); net.reset();
        // Ответы справочника служб и вопросы к нему.
        static sdp::Query q; u8 out[sdp::MAX_ANSWER];
        for (int i = 0; i < 3000; ++i) {
            q.start(out);
            random(200); if (d.size() > 8) { d[0] = 7; d[2] = out[2]; const int n = (int)d.size() - 8; d[5] = 0; d[6] = (u8)n; d[7] = 0x36; d.back() = 0; if (n > 8) { d[8] = 0; d[9] = (u8)(n - 3); d[10] = 0x35; d[11] = (u8)(n - 5); } }
            q.feed(d.data(), (int)d.size(), out);
            random(50); if (d.size() > 8) { static const u8 K[] = { 2, 4, 6 }; d[0] = K[rand() % 3]; d[3] = 0; d[4] = (u8)(d.size() - 5); d[5] = 0x35; d[6] = 3; d[7] = 0x19; }
            CHECK(sdp::answer(d.data(), (int)d.size(), out, sizeof(out)) <= (int)sizeof(out));
        }
    }
}

// Загрузчик Intel: притворяемся адаптером и смотрим, что прошивка дошла байт в байт.
static struct Boot {
    Loader l; bool tlv = false; int variant = 0x14, rev = 1, fwRev = 3; u32 cnvi = 0, cnvr = 0; u8 sbe = 0, state = 0;
    std::vector<u8> part[4], queue; std::vector<std::vector<u8>> out; int refuse = -1, cuts = 0; u32 boot = 0; bool ddc = false, mask = false;
    std::string log;
} g_boot;
static void reply(u16 op, std::vector<u8> d) { std::vector<u8> e{ 0x0E, (u8)(d.size() + 3), 1, (u8)op, (u8)(op >> 8) }; e.insert(e.end(), d.begin(), d.end()); g_boot.out.push_back(e); }
static bool bootBulk(const u8* p, int n) {
    CHECK(p[0] == 0x09 && p[1] == 0xFC && p[2] == n - 3 && n <= 256 && p[3] < 4);
    if (p[3] == 1) CHECK((n - 4) % 4 == 0);
    auto& v = g_boot.part[p[3]]; v.insert(v.end(), p + 4, p + n);
    reply(0xFC09, { (u8)(g_boot.cuts++ == g_boot.refuse) });
    return true;
}
static bool bootCommand(const u8* p, int n) {
    const u16 op = (u16)(p[0] | p[1] << 8);
    auto& b = g_boot;
    CHECK(p[2] == n - 3);
    if (op == 0xFC05 && !b.tlv) reply(op, { 0, 0x37, (u8)b.variant, (u8)b.rev, (u8)(b.state ? 0x23 : 6), (u8)b.fwRev, 1, 2, 3, 0 });
    else if (op == 0xFC05) {
        std::vector<u8> d{ 0 };
        auto four = [&](u8 t, u32 v) { d.insert(d.end(), { t, 4, (u8)v, (u8)(v >> 8), (u8)(v >> 16), (u8)(v >> 24) }); };
        four(0x10, b.cnvi); four(0x11, b.cnvr); four(0x12, 0x00173700); d.insert(d.end(), { 0x1C, 1, (u8)(b.state ? 3 : 1), 0x2F, 1, b.sbe });
        reply(op, d);
    } else if (op == 0xFC01) { b.boot = (u32)(p[7] | p[8] << 8 | p[9] << 16 | p[10] << 24); b.out.push_back({ 0xFF, 7, 2, 0, 0, 0, 0, 0, 0 }); }
    else if (op == 0xFC8B) { b.ddc = true; reply(op, { 0 }); }
    else if (op == 0xFC52) { b.mask = true; reply(op, { 0 }); }
    return true;
}
static bool runBoot(size_t body) {
    auto& b = g_boot;
    const Loader::Io io{ bootCommand, bootBulk, [](const char* t) { g_boot.log += t; g_boot.log += '\n'; } };
    b.l.begin(0x8087, 0x0029, io, 0);
    u64 now = 0; bool said = false;
    for (int i = 0; i < 20000 && b.l.busy(); ++i) {
        ++now;
        if (!b.out.empty()) { auto e = b.out.front(); b.out.erase(b.out.begin()); b.l.event(e.data(), (int)e.size(), now); }
        else if (body && b.part[1].size() == body && !said) { said = true; b.out.push_back({ 0xFF, 5, 6, 0, 0, 0, 0 }); }
        else now += 1000;
        b.l.tick(now);
    }
    return b.l.ok();
}
static void intel() {
    const Blob f = firmware("ibt-20-1-3.sfi"), g = firmware("ibt-0040-0041.sfi");
    CHECK(f.n > 700000 && g.n > 700000);
    auto part = [](const Blob& x, int at, int n) { return std::vector<u8>(x.d + at, x.d + at + n); };
    g_boot = {};
    CHECK(runBoot((size_t)f.n - 644));
    CHECK(g_boot.part[0] == part(f, 0, 128) && g_boot.part[3] == part(f, 128, 256) && g_boot.part[2] == part(f, 388, 256));
    CHECK(g_boot.part[1] == part(f, 644, f.n - 644) && g_boot.ddc && g_boot.mask && g_boot.boot);
    for (u8 sbe : { 0, 1 }) {
        g_boot = {}; g_boot.tlv = true; g_boot.sbe = sbe;
        g_boot.cnvi = 0x400; g_boot.cnvr = 0x410;                       // ibt-0040-0041
        CHECK(runBoot((size_t)g.n - 964));
        CHECK(g_boot.part[1] == part(g, 964, g.n - 964));
        CHECK(g_boot.part[0] == part(g, sbe ? 644 : 0, 128) && g_boot.part[3] == part(g, sbe ? 772 : 128, sbe ? 96 : 256) && g_boot.part[2] == part(g, sbe ? 868 : 388, sbe ? 96 : 256));
    }
    g_boot = {}; g_boot.state = 1; CHECK(runBoot(0) && g_boot.part[0].empty());                 // уже прошит
    g_boot = {}; g_boot.refuse = 9; CHECK(!runBoot(0));
    g_boot = {}; g_boot.fwRev = 77; CHECK(!runBoot(0) && strstr(g_boot.l.status(), "ibt-20-1-77.sfi"));
    g_boot = {}; CHECK(!runBoot(0) && g_boot.part[1].size() == (size_t)f.n - 644);              // не подтвердил
    Loader other; other.begin(0x0a5c, 0x4500, {}, 0); CHECK(other.ok());
}

// Atheros: ПЗУ ждёт прошивку, потом настройки, потом уходит с шины.
static void atheros() {
    static struct { std::vector<u8> got; u8 state = 0, clock = 1; u32 rom = 0x11020100; bool normal = false, moved = false; } d;
    d = {};
    ath3k::Usb u;
    u.control = [](void*, u8 type, u8 req, void* p, int n) {
        u8* b = (u8*)p;
        if (type == 0xC0 && req == 5) { b[0] = d.state; return 1; }
        if (type == 0xC0 && req == 9) { memset(b, 0, 16); memcpy(b, &d.rom, 4); b[4] = 1; b[12] = d.clock; return 16; }
        if (type == 0x40 && req == 1) { d.got.insert(d.got.end(), b, b + n); return n; }
        if (type == 0x40 && req == 7) { d.normal = true; return 0; }
        if (type == 0x40 && req == 10) { d.moved = true; return -1; }
        return -1;
    };
    u.bulk = [](void*, const u8* p, int n) { CHECK(n <= 4096); d.got.insert(d.got.end(), p, p + n); return true; };
    auto log = [](const char*) {};
    const Blob a = firmware("AthrBT_0x11020100.dfu"), r = firmware("ramps_0x11020100_40.dfu");
    CHECK(ath3k::mine(0x0cf3, 0x3121) && !ath3k::mine(0x0a5c, 0x4500));
    CHECK(ath3k::prepare(u, 2, log) == ath3k::Result::READY && d.got.empty());
    CHECK(ath3k::prepare(u, 1, log) == ath3k::Result::AGAIN && d.normal && d.moved);
    std::vector<u8> want(a.d, a.d + a.n); want.insert(want.end(), r.d, r.d + r.n);
    CHECK(d.got == want);
    d.got.clear(); d.state = 0x80; CHECK(ath3k::prepare(u, 1, log) == ath3k::Result::AGAIN && d.got == std::vector<u8>(r.d, r.d + r.n));
    d.state = 0; d.rom = 5; CHECK(ath3k::prepare(u, 1, log) == ath3k::Result::FAILED);
}

// --- живой хост ----------------------------------------------------------
static int g_fd = -1;
static u64 nowMs() { timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return (u64)t.tv_sec * 1000 + (u64)t.tv_nsec / 1000000; }
static bool h4(u8 type, const u8* p, int n) { std::vector<u8> b{ type }; b.insert(b.end(), p, p + n); return ::write(g_fd, b.data(), b.size()) == (ssize_t)b.size(); }
static void hex(const u8* p, int n) { for (int i = 0; i < n; ++i) printf("%02x", p[i]); }
static void addr(const Addr& a) { printf("%d/", a.kind); for (int i = 5; i >= 0; --i) printf("%02x%s", a.b[i], i ? ":" : ""); }
struct Live : Events {
    Host* h = nullptr; bool list = false; Ask was = Ask::NONE; std::string err;
    void changed() override { list = true; }
    void bondsChanged() override { printf("BOND\n"); }
    void hidOpen(int, const u8* d, int n) override { printf("OPEN "); hex(d, n); printf("\n"); }
    void hidReport(int, const u8* d, int n) override { printf("REPORT "); hex(d, n); printf("\n"); }
    void hidClosed(int) override { printf("CLOSED\n"); }
};

// Музыка: принятое декодируем и меряем громкость, отданное - чистый тон.
struct LiveMusic : ProfileEvents {
    sbc::Decoder dec; sbc::Encoder enc; Music* out = nullptr; int frames = 0, peak = 0, at = 0; u64 next = 0;
    void servicesKnown(int, const sdp::Services& s) override { printf("SERVICES source=%d sink=%d target=%d\n", s.source, s.sink, s.target); }
    void streamOpen(Music& m) override { printf("MUSIC %s %u\n", m.role() == Music::Role::SEND ? "send" : "receive", m.format().rate); if (m.role() == Music::Role::SEND) m.play(true); }
    void streamPlay(Music& m, bool on) override { printf("PLAY %d\n", on); out = on && m.role() == Music::Role::SEND ? &m : nullptr; next = 0; }
    void streamClosed(Music&) override { out = nullptr; printf("MUSICEND\n"); }
    void streamData(Music&, const u8* p, int n) override {
        i16 pcm[sbc::MAX_SAMPLES * 2]; sbc::Format f;
        while (n > 0) {
            const int k = dec.decode(p, n, pcm, f);
            if (!k) { printf("BADFRAME\n"); return; }
            for (int i = 0; i < f.samples() * f.channels(); ++i) if (abs(pcm[i]) > peak) peak = abs(pcm[i]);
            p += k; n -= k;
            if (++frames == 100) printf("SOUND %d\n", peak);
        }
    }
    void frame(int, const u8* p, int n) override { printf("FRAME "); hex(p, n); printf("\n"); }
    void key(Music&, u8 k) override { printf("KEY %02x\n", k); }
    void track(Music& m) override { printf("TRACK %d %s / %s\n", m.track().playing, m.track().title, m.track().artist); }
    void volume(Music&, int v) override { printf("VOLUME %d\n", v); }
    void pump(u64 now) {
        if (!out) return;
        if (!next) next = now;
        const sbc::Format f = out->format();
        int room = out->frameRoom(); if (room > 15) room = 15;
        while (out && next <= now) {
            u8 b[1100]; int n = 0;
            for (int k = 0; k < room; ++k) {
                i16 pcm[sbc::MAX_SAMPLES * 2];
                for (int i = 0; i < f.samples(); ++i, ++at) for (int c = 0; c < f.channels(); ++c) pcm[i * f.channels() + c] = (i16)(12000 * sin(at * 2 * M_PI * 440 / f.rate));
                n += enc.encode(pcm, f, b + n);
            }
            out->sendFrames(b, n, room);
            next += (u64)(room * f.samples()) * 1000 / f.rate;
        }
    }
};

static int live(const char* path) {
    setvbuf(stdout, nullptr, _IOLBF, 0);
    g_fd = socket(AF_UNIX, SOCK_STREAM, 0);
    sockaddr_un s = {}; s.sun_family = AF_UNIX; snprintf(s.sun_path, sizeof(s.sun_path), "%s", path);
    if (connect(g_fd, (sockaddr*)&s, sizeof(s))) { perror("сокет"); return 1; }
    static Host h; static Live ev; ev.h = &h;
    Io io;
    io.command = [](void*, const u8* p, int n) { return h4(1, p, n); };
    io.acl = [](void*, const u8* p, int n) { return h4(2, p, n); };
    io.random = [](u8* d, int n) { FILE* f = fopen("/dev/urandom", "rb"); if (fread(d, 1, (size_t)n, f) != (size_t)n) abort(); fclose(f); };
    io.log = [](const char* t) { printf("LOG %s\n", t); };
    static LiveMusic mus; static Profiles prof;
    prof.begin(&h, &mus);
    h.setUpper(&prof);
    h.begin(io, &ev, "ЫвакОС", nowMs());
    std::vector<u8> in; std::string line; bool ready = false;
    for (;;) {
        pollfd p[2] = { { g_fd, POLLIN, 0 }, { 0, POLLIN, 0 } };
        poll(p, 2, 20);
        u8 b[4096];
        if (p[0].revents) { const ssize_t n = read(g_fd, b, sizeof(b)); if (n <= 0) return 0; in.insert(in.end(), b, b + n); }
        for (;;) {
            size_t need = in.empty() ? 1 : in[0] == 4 ? (in.size() < 3 ? 3 : 3u + in[2]) : in.size() < 5 ? 5 : 5u + in[3] + 256u * in[4];
            if (in.size() < need || in.empty()) break;
            if (in.size() < 3) break;
            if (in[0] == 4) { need = 3u + in[2]; if (in.size() < need) break; h.event(in.data() + 1, (int)need - 1, nowMs()); }
            else { if (in.size() < 5) break; need = 5u + in[3] + 256u * in[4]; if (in.size() < need) break; if (in[0] == 2) h.acl(in.data() + 1, (int)need - 1, nowMs()); }
            in.erase(in.begin(), in.begin() + (long)need);
        }
        if (p[1].revents) {
            const ssize_t n = read(0, b, sizeof(b)); if (n <= 0) return 0;
            line.append((char*)b, (size_t)n);
            for (size_t e; (e = line.find('\n')) != std::string::npos; line.erase(0, e + 1)) {
                const std::string c = line.substr(0, e);
                auto parse = [&](size_t at) { Addr a; a.kind = (u8)(c[at] - '0'); for (int i = 0; i < 6; ++i) a.b[5 - i] = (u8)strtoul(c.substr(at + 2 + (size_t)i * 3, 2).c_str(), nullptr, 16); return a; };
                if (c == "search") h.search(true);
                else if (c == "stop") h.search(false);
                else if (c.rfind("connect ", 0) == 0) h.connect(parse(8));
                else if (c.rfind("disconnect ", 0) == 0) h.disconnect(parse(11));
                else if (c.rfind("forget ", 0) == 0) h.forget(parse(7));
                else if (c == "yes") h.answer(true);
                else if (c == "no") h.answer(false);
                else if (c.rfind("enter ", 0) == 0) h.answer(true, (u32)atoi(c.c_str() + 6));
                else if (c.rfind("press ", 0) == 0) { for (int i = 0; i < MAX_LINKS; ++i) if (Music* m = prof.music(i)) printf("PRESSED %d\n", m->press((u8)strtoul(c.c_str() + 6, nullptr, 16))); }
                else if (c.rfind("title ", 0) == 0) { for (int i = 0; i < MAX_LINKS; ++i) if (Music* m = prof.music(i)) m->setOurs(c.c_str() + 6, true); }
                else if (c == "net") { for (int i = 0; i < MAX_LINKS; ++i) if (prof.net(i)) printf("NET %d\n", prof.startNet(i)); }
                else if (c.rfind("frame ", 0) == 0) { std::vector<u8> f; for (size_t i = 6; i + 1 < c.size(); i += 2) f.push_back((u8)strtoul(c.substr(i, 2).c_str(), nullptr, 16)); for (int i = 0; i < MAX_LINKS; ++i) if (Bnep* b = prof.net(i)) b->send(f.data(), (int)f.size()); }
                else if (c == "sms") { for (int i = 0; i < MAX_LINKS; ++i) if (prof.sms(i)) printf("SMS %d\n", prof.startSms(i)); }
                else if (c.rfind("open ", 0) == 0) { for (int i = 0; i < MAX_LINKS; ++i) if (Messages* m = prof.sms(i)) m->open(c.c_str() + 5); }
                else if (c.rfind("text ", 0) == 0) { const size_t e = c.find(' ', 5); for (int i = 0; i < MAX_LINKS; ++i) if (Messages* m = prof.sms(i)) printf("SENDING %d\n", m->send(c.substr(5, e - 5).c_str(), c.c_str() + e + 1)); }
                else if (c == "reboot") { h.stop(); h.begin(io, &ev, "ЫвакОС", nowMs()); }   // знакомые остаются, как после чтения файла
                else if (c == "quit") return 0;
            }
        }
        h.tick(nowMs());
        prof.tick(nowMs());
        mus.pump(nowMs());
        for (int i = 0; i < MAX_LINKS; ++i) {
            static int was = -1; static u32 ver = 0; static int box = -1;
            if (Bnep* b = prof.net(i); b && (int)b->state() != was) printf("NETSTATE %d\n", was = (int)b->state());
            Messages* m = prof.sms(i);
            if (!m || (m->version() == ver && (int)m->state() == box)) continue;
            ver = m->version(); box = (int)m->state();
            printf("BOX %d count=%d fresh=%u sent=%d\n", box, m->count(), m->fresh(), m->sent());
            for (int k = 0; k < m->count(); ++k) { const Sms& s = m->sms(k); printf("MSG %s|%s|%s|%s|%d|", s.handle, s.when, s.name, s.number, s.read); for (const char* t = s.text; *t; ++t) if (*t == '\n') printf("\\n"); else putchar(*t); printf("\n"); }
        }
        if (h.ready() && !ready) { ready = true; printf("READY\n"); }
        if (h.question().kind != ev.was) { ev.was = h.question().kind; printf("ASK %d %06u\n", (int)ev.was, h.question().digits); }
        if (ev.err != h.lastError()) { ev.err = h.lastError(); printf("ERROR %s\n", ev.err.c_str()); }
        if (ev.list) {
            ev.list = false;
            for (int i = 0; i < h.foundCount(); ++i) { const Found& f = h.found(i); printf("FOUND "); addr(f.a); printf(" %d hid=%d step=%d %s\n", (int)f.what(), f.hid, (int)h.step(f.a), f.name); }
        }
    }
}

int main(int argc, char** argv) {
    if (argc > 1) return live(argv[1]);
    vectors();
    garbage();
    profileGarbage();
    intel();
    atheros();
    printf(bad ? "bluetooth: провалов %d\n" : "bluetooth: ок\n", bad);
    return bad != 0;
}
