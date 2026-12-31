// ЫвакОС - проверка SSH на компьютере.
//   test_ssh                      векторы, ключи, разговор клиента с сервером, мусор на входе
//   test_ssh client порт цель ... наш клиент с настоящим sshd (tests/test_ssh.py)
//   test_ssh server порт папка    наш сервер с настоящими ssh, scp и sftp
#include "net/ssh/keyfile.hpp"
#include "net/ssh/lineedit.hpp"
#include "net/ssh/mlkem.hpp"
#include "net/ssh/sftp.hpp"
#include <arpa/inet.h>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <dirent.h>
#include <fcntl.h>
#include <poll.h>
#include <random>
#include <string>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>
#include <vector>

using namespace yvak;
using namespace yvak::net::ssh;

namespace yvak::net::ssh {
void* memAlloc(u64 n) { return malloc(n); }
void memFree(void* p) { free(p); }
static std::mt19937_64 g_rng(1);
static bool g_real = false;
void randomBytes(void* out, int n) {
    if (g_real) { FILE* f = fopen("/dev/urandom", "rb"); if (!f || fread(out, 1, (size_t)n, f) != (size_t)n) abort(); fclose(f); return; }
    for (int i = 0; i < n; ++i) static_cast<u8*>(out)[i] = (u8)g_rng();
}
}

static int g_bad = 0;
#define CHECK(x) do { if (!(x)) { ++g_bad; printf("ОШИБКА %s:%d: %s\n", __FILE__, __LINE__, #x); } } while (0)

static std::string hex(const u8* p, u64 n) { std::string s; char t[3]; for (u64 i = 0; i < n; ++i) { snprintf(t, 3, "%02x", p[i]); s += t; } return s; }
static std::string unhex(const char* h) { std::string s; for (; *h; h += 2) { unsigned v; sscanf(h, "%2x", &v); s += (char)v; } return s; }
static std::string slurp(const std::string& p) { std::string s; if (FILE* f = fopen(p.c_str(), "rb")) { char b[4096]; size_t n; while ((n = fread(b, 1, sizeof(b), f))) s.append(b, n); fclose(f); } return s; }

struct TestClient : Client {
    std::string got, err, pass, said;
    Key keys[2];
    bool trust = true, ended = false;
    int asks = 0;
    std::string hostKey;
    bool ask(const char*, bool, char* out, int cap) override { ++asks; if (pass.empty()) return false; scopy(out, pass.c_str(), cap); return true; }
    void notice(const char* t) override { said += t; }
    bool trustHost(Span k) override { hostKey.assign((const char*)k.p, k.n); return trust; }
    void onData(const u8* d, u64 n, bool e) override { (e ? err : got).append((const char*)d, n); }
    void onClosed() override { ended = true; }
};

// ---- файлы для сервера: настоящая папка ----
struct RealFiles : sftp::Files {
    std::string root;
    struct Open { int fd = -1; DIR* d = nullptr; std::string path; };
    std::vector<Open> open_;
    const char* home() override { return root.c_str(); }
    static sftp::Status err() { return errno == ENOENT ? sftp::S_NO_FILE : errno == EACCES ? sftp::S_DENIED : sftp::S_FAILURE; }
    static void fill(const struct stat& st, sftp::Attr& a) { a.size = (u64)st.st_size; a.mode = st.st_mode & 0777; a.dir = S_ISDIR(st.st_mode); a.mtime = (u32)st.st_mtime; }
    sftp::Status stat(const char* p, sftp::Attr& a) override { struct stat st; if (::stat(p, &st)) return err(); fill(st, a); return sftp::S_OK; }
    int slot(Open o) { for (size_t i = 0; i < open_.size(); ++i) if (open_[i].fd < 0 && !open_[i].d) { open_[i] = o; return (int)i; } open_.push_back(o); return (int)open_.size() - 1; }
    sftp::Status open(const char* p, u32 f, int& h) override {
        int fl = (f & sftp::F_WRITE) ? (f & sftp::F_READ ? O_RDWR : O_WRONLY) : O_RDONLY;
        fl |= (f & sftp::F_CREATE ? O_CREAT : 0) | (f & sftp::F_TRUNC ? O_TRUNC : 0) | (f & sftp::F_EXCL ? O_EXCL : 0);
        int fd = ::open(p, fl, 0644); if (fd < 0) return err(); h = slot({ fd, nullptr, p }); return sftp::S_OK;
    }
    bool good(int h) { return h >= 0 && h < (int)open_.size(); }
    sftp::Status read(int h, u64 o, u8* to, u32 w, u32& g) override { if (!good(h) || open_[(size_t)h].fd < 0) return sftp::S_FAILURE; ssize_t n = pread(open_[(size_t)h].fd, to, w, (off_t)o); if (n < 0) return err(); g = (u32)n; return n ? sftp::S_OK : sftp::S_EOF; }
    sftp::Status write(int h, u64 o, const u8* d, u32 n) override { if (!good(h) || open_[(size_t)h].fd < 0) return sftp::S_FAILURE; return pwrite(open_[(size_t)h].fd, d, n, (off_t)o) == (ssize_t)n ? sftp::S_OK : err(); }
    sftp::Status close(int h) override { if (!good(h)) return sftp::S_FAILURE; Open& o = open_[(size_t)h]; if (o.fd >= 0) ::close(o.fd); if (o.d) closedir(o.d); o = Open{}; return sftp::S_OK; }
    sftp::Status handleStat(int h, sftp::Attr& a) override { return good(h) ? stat(open_[(size_t)h].path.c_str(), a) : sftp::S_FAILURE; }
    sftp::Status openDir(const char* p, int& h) override { DIR* d = opendir(p); if (!d) return err(); h = slot({ -1, d, p }); return sftp::S_OK; }
    sftp::Status next(int h, char* name, int cap, sftp::Attr& a) override {
        if (!good(h) || !open_[(size_t)h].d) return sftp::S_FAILURE;
        dirent* e = readdir(open_[(size_t)h].d); if (!e) return sftp::S_EOF;
        scopy(name, e->d_name, cap); stat((open_[(size_t)h].path + "/" + e->d_name).c_str(), a); return sftp::S_OK;
    }
    sftp::Status remove(const char* p, bool dir) override { return (dir ? rmdir(p) : unlink(p)) ? err() : sftp::S_OK; }
    sftp::Status mkdir(const char* p) override { return ::mkdir(p, 0755) ? err() : sftp::S_OK; }
    sftp::Status rename(const char* f, const char* t, bool over) override { struct stat st; if (!over && !::stat(t, &st)) return sftp::S_FAILURE; return ::rename(f, t) ? err() : sftp::S_OK; }
    sftp::Status chmod(const char* p, u32 m) override { return ::chmod(p, m) ? err() : sftp::S_OK; }
};

struct TestServer : Server {
    u8 secret[64];
    std::string authKeys, want = "phil", pass = "secret", got, cmd, wd;
    std::string toSend;
    int mode = 0;                                 // 1 оболочка, 2 команда, 3 sftp
    bool eof = false;
    RealFiles files;
    sftp::Service sv{ files };
    TestServer() { u8 pub[32]; edKeypair(pub, secret); setup.hostSecret = secret; setup.passwords = true; }
    bool allowKey(const char* u, Span k) override { return want == u && authorized(authKeys.data(), authKeys.size(), k); }
    bool allowPassword(const char* u, const char* p) override { return want == u && pass == p; }
    bool onShell() override { mode = 1; return true; }
    bool onExec(const char* c) override { mode = 2; cmd = c; return true; }
    bool onSftp() override { mode = 3; return true; }
    void onEof() override { eof = true; }
    void onData(const u8* d, u64 n, bool) override { if (mode == 3) { if (!sv.feed(d, n)) disconnect(2, "sftp"); } else got.append((const char*)d, n); }
    void pump() {
        if (mode == 3) { sv.feed(nullptr, 0); u64 k = write(sv.out.p(), sv.out.size()); sv.out.drop(k); if (eof && !sv.out.size()) exit(0); }
        else if (toSend.size()) { u64 k = write(toSend.data(), toSend.size()); toSend.erase(0, k); }
    }
};

static bool move(Transport& a, Transport& b, u64 part) {
    u64 n = a.out.size();
    if (!n) return false;
    if (part && n > part) n = part;
    std::string s((const char*)a.out.p(), n);
    a.out.drop(n);
    b.feed(s.data(), s.size());
    return true;
}
static void run(TestClient& c, TestServer& s, u64 part = 0, int steps = 100000) {
    for (int i = 0; i < steps; ++i) { bool m = move(c, s, part); m |= move(s, c, part); if (s.mode) s.pump(); if (!m && !c.out.size() && !s.out.size()) break; }
}

static void vectors() {
    // RFC 8439, 2.5.2 и A.3
    std::string k = unhex("85d6be7857556d337f4452fe42d506a80103808afb0db2fd4abff6af4149f51b");
    const char* m = "Cryptographic Forum Research Group";
    u8 t[16];
    poly1305((const u8*)k.data(), (const u8*)m, 34, t);
    CHECK(hex(t, 16) == "a8061dc1305136c6c22b8baf0c0127a9");
    k = unhex("0200000000000000000000000000000000000000000000000000000000000000");
    std::string f(16, '\xff');
    poly1305((const u8*)k.data(), (const u8*)f.data(), 16, t);
    CHECK(hex(t, 16) == "03000000000000000000000000000000");
    k = unhex("02000000000000000000000000000000ffffffffffffffffffffffffffffffff");
    f = unhex("02000000000000000000000000000000");
    poly1305((const u8*)k.data(), (const u8*)f.data(), 16, t);
    CHECK(hex(t, 16) == "03000000000000000000000000000000");
    k = unhex("0100000000000000000000000000000000000000000000000000000000000000");
    f = unhex("fffffffffffffffffffffffffffffffff0ffffffffffffffffffffffffffffff11000000000000000000000000000000");
    poly1305((const u8*)k.data(), (const u8*)f.data(), 48, t);
    CHECK(hex(t, 16) == "05000000000000000000000000000000");
    // посчитано openssl pkeyutl -derive
    std::string a = unhex("77076d0a7318a57d3c16c17251b26645df4c2f92ebc0992ac177fba51db92c2a");
    std::string b = unhex("de9edb7d7b7dc1b4d35b61c2ece435373f8343c85b78674dadfc7e146f882b4f");
    u8 sh[32], z[32] = {};
    CHECK(dhShared(sh, (const u8*)a.data(), (const u8*)b.data()));

    CHECK(hex(sh, 32) == "ec555394277877e3ef665c2af39d396d8572f112cc8ce2af0972cb6a3989406d");
    CHECK(!dhShared(sh, (const u8*)a.data(), z));
    // RFC 8032, 7.1, проверка 2
    std::string sec = unhex("4ccd089b28ff96da9db6c346ec114e0f5b8a319f35aba624da8cf6ed4fb8a6fb3d4017c3e843895a92b70aa74d1b7ebc9c982ccf2ec4968cc0cd55f12af4660c");
    u8 sig[64], one = 0x72;
    CHECK(edSign(sig, &one, 1, (const u8*)sec.data()));
    CHECK(hex(sig, 64) == "92a009a9f0d4cab8720e820b5f642540a2b27b5416503f8fb3762223ebdb69da085ac1e43e15996e458f3613d0f11d8c387b2eaeb4302aeeb00d291612bb0c00");
    CHECK(edVerify(sig, &one, 1, (const u8*)sec.data() + 32));
    sig[5] ^= 1;
    CHECK(!edVerify(sig, &one, 1, (const u8*)sec.data() + 32));
}

static void kem() {
    u8 h[32];
    mlkem::sha3_256("abc", 3, h);
    CHECK(hex(h, 32) == "3a985da74fe225b2045c172d6bd390bd855f086e3e9d525b46bfe24511431532");
    std::vector<u8> pk(mlkem::PUBLIC), sk(mlkem::SECRET), ct(mlkem::CIPHER);
    for (int i = 0; i < 100; ++i) {
        u8 seed[64], m[32], a[32], b[32];
        randomBytes(seed, 64); randomBytes(m, 32);
        mlkem::keypair(seed, pk.data(), sk.data());
        CHECK(mlkem::encapsulate(pk.data(), m, ct.data(), a));
        mlkem::decapsulate(sk.data(), ct.data(), b);
        CHECK(!memcmp(a, b, 32));
        ct[(size_t)i * 7] ^= 4;
        mlkem::decapsulate(sk.data(), ct.data(), b);
        CHECK(memcmp(a, b, 32));
    }
    pk[0] = 0xFF; pk[1] |= 0x0F;                  // число больше модуля
    u8 m[32] = {}, a[32];
    CHECK(!mlkem::encapsulate(pk.data(), m, ct.data(), a));
}

static void keyFiles() {
    Key k, q;
    edKeypair(k.pub, k.secret);
    scopy(k.note, "phil@yvak", sizeof(k.note));
    Buf b;
    writePrivate(k, b);
    CHECK(readPrivate((const char*)b.p(), b.size(), q) == KeyRead::OK);
    CHECK(!memcmp(&k.secret, &q.secret, 64) && !strcmp(q.note, k.note));
    CHECK(readPrivate((const char*)b.p(), b.size() / 2, q) == KeyRead::BROKEN);
    CHECK(readPrivate("-----BEGIN RSA PRIVATE KEY-----\nx\n", 35, q) != KeyRead::OK);
    char line[PUBLIC_LINE];
    publicLine(k, line);
    Buf blob;
    blob.str("ssh-ed25519"); blob.str(k.pub, 32);
    Span key{ blob.p(), blob.size() };
    std::string auth = std::string("# мой ключ\n\n  ") + line + "\r\n";
    CHECK(authorized(auth.data(), auth.size(), key));
    CHECK(authorizedCount(auth.data(), auth.size()) == 1);
    std::string lim = std::string("command=\"ls\" ") + line + "\n";
    CHECK(!authorized(lim.data(), lim.size(), key));
    std::string off = std::string("#") + line + "\n";
    CHECK(!authorized(off.data(), off.size(), key));
    Buf kn;
    knownLine("Yvak.ru", 2222, key, kn);
    std::string known((const char*)kn.p(), kn.size());
    char kind[40];
    CHECK(known.rfind("[yvak.ru]:2222 ssh-ed25519 ", 0) == 0);
    CHECK(knownHost(known.data(), known.size(), "yvak.ru", 2222, key, kind, 40) == Known::SAME);
    CHECK(!strcmp(kind, "ssh-ed25519"));
    CHECK(knownHost(known.data(), known.size(), "yvak.ru", 22, key, kind, 40) == Known::NEW);
    Key other;
    edKeypair(other.pub, other.secret);
    Buf ob;
    ob.str("ssh-ed25519"); ob.str(other.pub, 32);
    CHECK(knownHost(known.data(), known.size(), "yvak.ru", 2222, { ob.p(), ob.size() }, kind, 40) == Known::CHANGED);
    std::string rev = "@revoked " + known + known;
    CHECK(knownHost(rev.data(), rev.size(), "yvak.ru", 2222, key, kind, 40) == Known::REVOKED);
    std::string wild = "*.yvak.ru,!bad.yvak.ru" + known.substr(known.find(' '));
    CHECK(knownHost(wild.data(), wild.size(), "git.yvak.ru", 22, key, kind, 40) == Known::SAME);
    CHECK(knownHost(wild.data(), wild.size(), "bad.yvak.ru", 22, key, kind, 40) == Known::NEW);
}

static void paths() {
    char o[sftp::PATH];
    auto p = [&](const char* h, const char* s) { return sftp::fullPath(h, s, o) ? std::string(o) : std::string("-"); };
    CHECK(p("/home/я", ".") == "/home/я");
    CHECK(p("/home/я", "a/../b//c/./d") == "/home/я/b/c/d");
    CHECK(p("/home/я", "../../../../etc") == "/etc");
    CHECK(p("/home/я", "/../..") == "/");
    CHECK(p("/home/я", "") == "/home/я");
    CHECK(p("/", std::string(3000, 'x').c_str()) == "-");
}

static void talk() {
    for (u64 part : { 0ull, 1ull, 7ull, 4096ull }) {
        TestClient c; TestServer s;
        c.pass = "secret";
        scopy(c.setup.user, "phil", 64);
        c.start(); s.start();
        run(c, s, part);
        CHECK(c.started() && s.authed() && s.mode == 1 && s.pty && s.cols == 80);
        CHECK(c.asks == 1);
        c.write("привет", 12);
        c.resize(120, 40);
        run(c, s, part);
        CHECK(s.got == "привет" && s.cols == 120 && s.rows == 40);
        std::string big;
        for (int i = 0; i < (part == 1 ? 3000 : 5000000); ++i) big += (char)(i * 7 + i / 251);
        s.toSend = big;
        c.rekeyAfter = s.rekeyAfter = 300000;
        run(c, s, part, 100000000);
        CHECK(c.got == big);
        if (part != 1) CHECK(c.rekeys >= 3 && c.rekeys == s.rekeys);
        s.exit(7);
        run(c, s, part);
        CHECK(c.exitCode == 7 && c.ended && !c.dead());
    }
    {   // по ключу, пароли выключены
        TestClient c; TestServer s;
        s.setup.passwords = false;
        edKeypair(c.keys[0].pub, c.keys[0].secret); edKeypair(c.keys[1].pub, c.keys[1].secret);
        char l[PUBLIC_LINE]; publicLine(c.keys[1], l); s.authKeys = l;
        c.setup.keys = c.keys; c.setup.nkeys = 2; c.setup.goal = Client::EXEC;
        scopy(c.setup.user, "phil", 64); scopy(c.setup.command, "uname", 64);
        c.start(); s.start(); run(c, s);
        CHECK(s.authed() && s.mode == 2 && s.cmd == "uname" && c.asks == 0);
    }
    {   // чужой ключ, пароль не спрашиваем
        TestClient c; TestServer s;
        s.setup.passwords = false;
        edKeypair(c.keys[0].pub, c.keys[0].secret); c.setup.keys = c.keys; c.setup.nkeys = 1; c.pass = "secret";
        scopy(c.setup.user, "phil", 64);
        c.start(); s.start(); run(c, s);
        CHECK(!s.authed() && c.dead() && c.asks == 0);
    }
    {   // пароль не тот: три раза и всё
        TestClient c; TestServer s;
        c.pass = "wrong"; scopy(c.setup.user, "phil", 64);
        c.start(); s.start(); run(c, s);
        CHECK(!s.authed() && s.dead() && c.asks == 3 && !s.mode);
    }
    {   // верный пароль, чужое имя
        TestClient c; TestServer s;
        c.pass = "secret"; scopy(c.setup.user, "root", 64);
        c.start(); s.start(); run(c, s);
        CHECK(!s.authed() && s.dead());
    }
    {   // ключ сервера не приняли: пароль не уходит
        TestClient c; TestServer s;
        c.trust = false; c.pass = "secret"; scopy(c.setup.user, "phil", 64);
        c.start(); s.start(); run(c, s);
        CHECK(c.dead() && !s.authed() && c.asks == 0);
    }
}

// Сервер до входа: пакеты канала не проходят.
struct Rude : TestClient {
    void onReady() override { Buf b; b.byte(M_CH_OPEN); b.str("session"); b.num(0); b.num(WINDOW); b.num(CHUNK); send(b); }
};
struct Rude2 : TestClient {
    void onReady() override {
        Buf b; b.byte(M_SERVICE_REQUEST); b.str("ssh-userauth"); send(b);
        Buf o; o.byte(M_CH_OPEN); o.str("session"); o.num(0); o.num(WINDOW); o.num(CHUNK); send(o);
        Buf q; q.byte(M_CH_REQUEST); q.num(0); q.str("shell"); q.flag(true); send(q);
    }
};
static void rude() {
    { Rude c; TestServer s; c.start(); s.start(); run(c, s); CHECK(s.dead() && !s.mode && !s.channelOpen()); }
    { Rude2 c; TestServer s; c.start(); s.start(); run(c, s); CHECK(s.dead() && !s.mode && !s.channelOpen()); }
}

// Портим по байту в разных местах: ни падений, ни входа. И чистый мусор.
static void noise(u32 seed) {
    std::mt19937 r(seed);
    int in = 0;
    for (int i = 0; i < 100; ++i) {
        TestClient c; TestServer s;
        c.pass = "secret"; scopy(c.setup.user, "phil", 64);
        c.start(); s.start();
        u64 at = r() % 3000, seen = 0;
        bool toServer = r() & 1, hit = false;
        for (int k = 0; k < 200; ++k) {
            for (int side = 0; side < 2; ++side) {
                Transport &a = side ? (Transport&)s : c, &b = side ? (Transport&)c : s;
                std::string d((const char*)a.out.p(), a.out.size());
                a.out.drop(d.size());
                if ((side == 0) == toServer) { if (!hit && at < seen + d.size()) { d[at - seen] ^= (char)(1 << r() % 8); hit = true; } seen += d.size(); }
                b.feed(d.data(), d.size());
            }
        }
        in += hit && c.started();
        CHECK(!hit || c.dead() || s.dead() || at < 30 || seen < 3000);
    }
    printf("порча по байту: разговор всё же состоялся %d раз из 100 (правка попала после входа или в набивку KEXINIT)\n", in);
    for (int i = 0; i < 3000; ++i) {
        TestServer s; TestClient c;
        std::string d = "SSH-2.0-x\r\n";
        int n = (int)(r() % 600);
        for (int k = 0; k < n; ++k) d += (char)r();
        if (d.size() > 16 && i % 2) { be32((u8*)&d[11], (u32)(d.size() - 15) / 8 * 8 + 4); d[15] = 4; if (d.size() > 17) d[16] = (char)(r() % 3 ? 20 : 30); }
        s.feed(d.data(), d.size()); c.feed(d.data(), d.size());
    }
    for (int i = 0; i < 3000; ++i) {              // SFTP: случайные запросы
        RealFiles f; f.root = "/nonexistent"; sftp::Service sv(f);
        Buf b, p;
        b.byte((u8)(r() % 22)); b.num(1);
        for (int k = (int)(r() % 5); k; --k) { if (r() & 1) b.num(r()); else { char t[40]; int m = (int)(r() % 40); for (int j = 0; j < m; ++j) t[j] = (char)r(); b.str(t, (u64)m); } }
        if (b.p()[0] == 6 || b.p()[0] == 13 || b.p()[0] == 14 || b.p()[0] == 9 || b.p()[0] == 15 || b.p()[0] == 18 || b.p()[0] == 3) continue;
        p.str(b); sv.feed(p.p(), p.size());
    }
}

// ---- настоящая сеть ----
static bool pumpOut(int fd, Transport& t) {
    while (t.out.size()) { ssize_t k = write(fd, t.out.p(), t.out.size()); if (k <= 0) return false; t.out.drop((u64)k); }
    return true;
}
struct NetPipe : sftp::Pipe {
    int fd; TestClient& c;
    NetPipe(int f, TestClient& x) : fd(f), c(x) {}
    bool spin() { char b[65536]; if (!pumpOut(fd, c)) return false; ssize_t n = ::read(fd, b, sizeof(b)); return n > 0 && c.feed(b, (u64)n) && pumpOut(fd, c); }
    bool send(const Buf& b) override { u64 at = 0; while (at < b.size()) { u64 k = c.write(b.p() + at, b.size() - at); at += k; if (!pumpOut(fd, c)) return false; if (!k && !spin()) return false; } return true; }
    bool wait(Buf& in) override { while (c.got.empty()) if (c.ended || !spin()) return false; in.put(c.got.data(), c.got.size()); c.got.clear(); return true; }
};
static int client(int argc, char** argv) {
    g_real = true;
    TestClient c;
    std::string goal = argv[3];
    if (const char* p = getenv("SSH_TEST_PASS")) c.pass = p;
    if (const char* p = getenv("SSH_TEST_KEY")) { std::string t = slurp(p); if (readPrivate(t.data(), t.size(), c.keys[0]) != KeyRead::OK) { puts("ключ не читается"); return 2; } c.setup.keys = c.keys; c.setup.nkeys = 1; }
    scopy(c.setup.user, getenv("USER"), 64);
    c.setup.pty = false;
    c.setup.goal = goal == "exec" ? Client::EXEC : Client::SFTP;
    if (goal == "exec") scopy(c.setup.command, argv[4], 1024);
    if (getenv("SSH_TEST_REKEY")) c.rekeyAfter = 400000;
    int fd = socket(AF_INET, SOCK_STREAM, 0);
    sockaddr_in a{}; a.sin_family = AF_INET; a.sin_port = htons((u16)atoi(argv[2])); a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    if (connect(fd, (sockaddr*)&a, sizeof(a))) { perror("connect"); return 2; }
    c.start();
    NetPipe p(fd, c);
    while (!c.started() && !c.ended) if (!p.spin()) { fprintf(stderr, "не вышло: %s | %s\n", c.error(), c.said.c_str()); return 3; }
    fprintf(stderr, "вошли: %s, %s, ключ %zu\n", c.peerVersion(), c.cipherName(), c.hostKey.size());
    if (goal == "exec") {
        c.sendEof();
        while (!c.ended) if (!p.spin()) break;
        fwrite(c.got.data(), 1, c.got.size(), stdout); fwrite(c.err.data(), 1, c.err.size(), stderr);
        fprintf(stderr, "смен ключей %d\n", c.rekeys);
        return c.exitCode;
    }
    sftp::Remote r(p);
    bool ok = r.hello();
    if (ok && goal == "get") { FILE* f = fopen(argv[5], "wb"); ok = r.get(argv[4], [](void* x, u64 o, const u8* d, u64 n) { return !fseek((FILE*)x, (long)o, SEEK_SET) && fwrite(d, 1, n, (FILE*)x) == n; }, f); fclose(f); }
    else if (ok && goal == "put") { FILE* f = fopen(argv[4], "rb"); fseek(f, 0, SEEK_END); u64 n = (u64)ftell(f); ok = r.put(argv[5], n, 0644, [](void* x, u64 o, u8* d, u64 k) { fseek((FILE*)x, (long)o, SEEK_SET); return (i64)fread(d, 1, k, (FILE*)x); }, f); fclose(f); }
    else if (ok && goal == "ls") ok = r.list(argv[4], [](void*, const char* n, const sftp::Attr& at) { printf("%s %llu\n", n, (unsigned long long)at.size); return true; }, nullptr);
    else if (ok && goal == "mkdir") ok = r.mkdir(argv[4]);
    if (!ok) fprintf(stderr, "sftp: %s\n", r.error());
    (void)argc;
    return ok ? 0 : 4;
}
static int server(char** argv) {
    g_real = true;
    int l = socket(AF_INET, SOCK_STREAM, 0), on = 1;
    setsockopt(l, SOL_SOCKET, SO_REUSEADDR, &on, sizeof(on));
    sockaddr_in a{}; a.sin_family = AF_INET; a.sin_port = htons((u16)atoi(argv[2])); a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    if (bind(l, (sockaddr*)&a, sizeof(a)) || listen(l, 8)) { perror("bind"); return 2; }
    u8 pub[32], sec[64];
    edKeypair(pub, sec);
    signal(SIGCHLD, SIG_IGN);
    for (;;) {
        int fd = accept(l, nullptr, nullptr);
        if (fd < 0 || fork()) { close(fd); continue; }
        signal(SIGCHLD, SIG_DFL);
        TestServer s;
        memcpy(s.secret, sec, 64);
        s.want = getenv("USER");
        s.authKeys = slurp(std::string(argv[3]) + "/auth");
        s.files.root = argv[3];
        scopy(s.setup.banner, "Стенд ЫвакОС\n", 200);
        if (getenv("SSH_TEST_REKEY")) s.rekeyAfter = 400000;
        s.start();
        bool ran = false;
        for (;;) {
            if (!pumpOut(fd, s)) break;
            if (s.mode == 2 && !ran && (s.eof || s.cmd.find("cat >") == std::string::npos)) {
                ran = true;
                FILE* p = popen(("cd '" + std::string(argv[3]) + "' && " + s.cmd).c_str(), "r");
                char b[4096]; size_t n; while ((n = fread(b, 1, sizeof(b), p))) s.toSend.append(b, n);
                int st = pclose(p);
                while (s.toSend.size()) { s.pump(); if (!pumpOut(fd, s)) break; if (s.toSend.size()) { char q[65536]; ssize_t k = ::read(fd, q, sizeof(q)); if (k <= 0 || !s.feed(q, (u64)k)) break; } }
                s.exit(WEXITSTATUS(st));
                continue;
            }
            if (s.mode == 3) { s.pump(); if (s.out.size()) continue; }
            char b[65536];
            ssize_t n = ::read(fd, b, sizeof(b));
            if (n <= 0 || !s.feed(b, (u64)n)) { pumpOut(fd, s); break; }
        }
        if (s.dead()) fprintf(stderr, "сервер: %s\n", s.error());
        _exit(0);
    }
}

static std::string typeLine(LineEdit& e, const std::string& keys, LineEdit::Event& last) {
    last = LineEdit::NONE;
    for (char c : keys) { LineEdit::Event v = e.key((u8)c); if (v != LineEdit::NONE) last = v; }
    char t[2100];
    e.text(t, sizeof(t));
    return t;
}
static void lineEdit() {
    LineEdit e;
    LineEdit::Event v;
    auto line = [&](const char* k) { e.prompt("> "); return typeLine(e, k, v); };
    CHECK(line("ls -l\r") == "ls -l" && v == LineEdit::LINE);
    CHECK(line("\n").empty() && v == LineEdit::NONE);              // хвост от \r\n - не вторая строка
    CHECK(line("привет\x7f\x7f!\r") == "прив!");
    CHECK(line("abc\x1b[D\x1b[DX\r") == "aXbc");
    CHECK(line("abc\x01" "1\x05" "2\r") == "1abc2");
    CHECK(line("abc\x1b[H\x1b[3~\r") == "bc");
    CHECK(line("one two  \x17\r") == "one ");
    CHECK(line("one\x15two\r") == "two");
    CHECK(line("\x1b[A\r") == "two");
    CHECK(line("\x1b[A\x1b[A\x1b[B\r") == "two");
    CHECK(line("\x1b[A\x1b[B\r").empty());
    CHECK(line("abc\x03").empty() && v == LineEdit::CANCEL);
    CHECK(line("\x04").empty() && v == LineEdit::END);
    CHECK(line("a\x04") == "a" && v == LineEdit::NONE);
    CHECK(line(std::string(3000, 'x').c_str()).size() == (size_t)LineEdit::MAX);
    CHECK(line("\x1b[200~q\r").size() <= 6);                     // незнакомое не портит строку
    char half[8];
    e.prompt("> "); typeLine(e, "яяяяяя", v); e.text(half, sizeof(half));
    CHECK(strlen(half) % 2 == 0);                                 // не режет букву пополам
    for (int i = 0; i < 300000; ++i) { u8 c; randomBytes(&c, 1); if (e.key(c) == LineEdit::LINE) e.prompt("$ "); if (e.out.size() > 100000) e.out.clear(); if (i % 5000 == 0) e.cols = c; }
}

// Получатель не успевает: отправитель должен ждать, а потом дослать всё.
struct SlowServer : TestServer { u64 held() const override { return got.size(); } };
static void slow() {
    static TestClient c; static SlowServer s;
    c.pass = "secret"; scopy(c.setup.user, "phil", 64);
    static_cast<Transport&>(c).start(); static_cast<Transport&>(s).start();
    run(c, s);
    CHECK(s.mode == 1 && c.started());
    std::string all(9000000, 0), seen;
    for (size_t i = 0; i < all.size(); ++i) all[i] = (char)(i * 7 + i / 251);
    size_t at = 0, most = 0;
    for (int i = 0; i < 20000 && seen.size() < all.size(); ++i) {
        at += c.write(all.data() + at, all.size() - at);
        run(c, s);
        if (s.got.size() > most) most = s.got.size();
        if (i % 3) continue;
        size_t k = s.got.size() < 100000 ? s.got.size() : 100000;
        seen.append(s.got, 0, k); s.got.erase(0, k);
        s.topUp();
        run(c, s);
    }
    CHECK(seen == all && !c.dead() && !s.dead());
    CHECK(most <= WINDOW);
}

int main(int argc, char** argv) {
    if (argc > 3 && !strcmp(argv[1], "client")) return client(argc, argv);
    if (argc > 3 && !strcmp(argv[1], "server")) return server(argv);
    if (argc > 2) { noise((u32)atoi(argv[2])); return g_bad != 0; }
    std::vector<pid_t> kids;                      // мусор считается дольше всего: четыре процесса
    for (const char* s : { "5", "6", "7", "8" }) if (pid_t p = fork()) kids.push_back(p); else { execl(argv[0], argv[0], "noise", s, nullptr); _exit(9); }
    vectors(); kem(); keyFiles(); paths(); talk(); rude(); lineEdit(); slow();
    for (pid_t p : kids) { int st = 1; waitpid(p, &st, 0); CHECK(st == 0); }
    printf(g_bad ? "SSH: провалов %d\n" : "SSH: всё сошлось\n", g_bad);
    return g_bad != 0;
}
