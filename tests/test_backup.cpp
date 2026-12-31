// Хранилище резервных копий (lib/backup.hpp): повторы, обрывы записи, порча диска, уборка.
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <random>
#include <string>
#include <vector>
#include "lib/backup.hpp"
#include "desk/version_index.hpp"
using namespace yvak;
using namespace yvak::backup;
inline void* yvak::backup::grab(u64 n) { return malloc(n ? n : 1); }
inline void yvak::backup::drop(void* p) { free(p); }

static int fails = 0, checks = 0;
#define CHECK(c) do { ++checks; if (!(c)) { printf("ПРОВАЛ %s:%d %s\n", __FILE__, __LINE__, #c); ++fails; } } while (0)
static std::mt19937_64 gen(11);
static void rnd(void* p, u64 n) { for (u64 i = 0; i < n; ++i) static_cast<u8*>(p)[i] = (u8)gen(); }
static std::string noise(size_t n) { std::string s(n, 0); for (size_t i = 0; i < n; i += 8) { u64 v = gen(); memcpy(&s[i], &v, n - i < 8 ? n - i : 8); } return s; }

struct Disk : Storage {
    std::map<std::string, std::string> f;
    long budget = -1;                                      // сколько записей пройдёт, -1 - все
    bool save(const char* n, const u8* d, u64 k) override {
        if (budget == 0) return false;
        if (budget > 0) --budget;
        f[n] = std::string(reinterpret_cast<const char*>(d), k);
        return true;
    }
    i64 read(const char* n, u64 off, void* d, u64 k) override {
        auto it = f.find(n);
        if (it == f.end()) return -1;
        if (off >= it->second.size()) return 0;
        k = std::min<u64>(k, it->second.size() - off);
        memcpy(d, it->second.data() + off, k);
        return (i64)k;
    }
    i64 size(const char* n) override { auto it = f.find(n); return it == f.end() ? -1 : (i64)it->second.size(); }
    bool remove(const char* n) override { return f.erase(n) > 0; }
    void list(void (*fn)(void*, const char*), void* c) override { for (auto& x : f) fn(c, x.first.c_str()); }
    u64 bytes() const { u64 n = 0; for (auto& x : f) n += x.second.size(); return n; }
    int count(char k) const { int n = 0; for (auto& x : f) n += x.first[0] == k; return n; }
};

struct File { std::string data; u32 mtime; };
using Tree = std::map<std::string, File>;                  // "папка/имя", у папки данных нет и имя кончается на /

struct Host : Source {
    std::vector<const File*> of;
    int reads = 0, broken = -1, stopAfter = -1;
    Progress* p = nullptr;
    i64 read(u32 n, u64 off, void* d, u64 k) override {
        ++reads;
        if (stopAfter >= 0 && reads > stopAfter && p) p->stop = true;
        if ((int)n == broken) return -1;
        const std::string& s = of[n]->data;
        if (off >= s.size()) return 0;
        k = std::min<u64>(k, s.size() - off);
        memcpy(d, s.data() + off, k);
        return (i64)k;
    }
};

static void build(const Tree& t, u32 stamp, Snap& s, Host& h) {
    s.clear(); h.of.clear();
    s.stamp = stamp;
    std::vector<std::string> paths;
    auto put = [&](u32 parent, const std::string& name, const std::string& full, const File* f) {
        Node n = {};
        n.parent = parent; n.name = (u32)s.names.n;
        n.mode = f ? 0644 : 0755 | Node::DIR;
        if (f) { n.size = f->data.size(); n.mtime = f->mtime; }
        s.names.add(name.c_str(), name.size() + 1);
        s.nodes.push(n); h.of.push_back(f); paths.push_back(full);
    };
    put(0, "/home/фил", "", nullptr);
    for (u32 i = 0; i < s.nodes.n; ++i) {
        if (!s.nodes[i].dir()) continue;
        u32 first = (u32)s.nodes.n;
        std::string base = paths[i];
        std::string last;
        for (auto& [p, f] : t) {
            if (p.compare(0, base.size(), base)) continue;
            std::string rest = p.substr(base.size());
            size_t k = rest.find('/');
            std::string name = rest.substr(0, k);
            if (name.empty() || name == last) continue;
            last = name;
            put(i, name, base + name + (k == std::string::npos ? "" : "/"), k == std::string::npos ? &f : nullptr);
        }
        s.nodes[i].first = first; s.nodes[i].count = (u32)s.nodes.n - first;
        if (!s.nodes[i].count) s.nodes[i].first = 0;
    }
}

static bool matches(Repo& r, const Snap& s, const Tree& t) {
    size_t files = 0;
    for (u32 i = 0; i < s.nodes.n; ++i) files += !s.nodes[i].dir();
    size_t want = 0;
    for (auto& [p, f] : t) {
        if (p.back() == '/') continue;
        ++want;
        u32 i = s.find(p.c_str());
        if (!i || s.nodes[i].size != f.data.size()) return false;
        std::string got(f.data.size(), 0);
        u64 at = 0;
        while (at < got.size()) { u64 k = std::min<u64>(777777, got.size() - at); if (r.read(s, i, at, &got[at], k) != (i64)k) return false; at += k; }
        if (got != f.data) return false;
    }
    return files == want;
}

// Ключ из пароля считается долго: каждый пароль хранилища открываем по-настоящему один раз.
static std::map<std::string, std::string> ready;
static Result unlock(Repo& r, const char* pass) {
    if (!pass) return r.open(nullptr);
    auto it = ready.find(pass);
    if (it != ready.end()) return r.open(nullptr, reinterpret_cast<const u8*>(it->second.data()));
    Result o = r.open(pass);
    if (o == OK) ready[pass] = std::string(reinterpret_cast<char*>(r.key), 32);
    return o;
}
struct Run { Result r; int reads; u64 stored; u32 lost; };
static Run backup_(Disk& d, const Tree& t, u32 stamp, const char* pass = nullptr, int stopAfter = -1, int broken = -1) {
    Repo r(d, rnd);
    Result o = d.f.empty() ? NONE : unlock(r, pass);
    if (o == NONE) { if (pass) ready.erase(pass); o = r.create(pass); }
    if (o != OK) return { o, 0, 0, 0 };
    r.loadIndex();
    Buf<u32> list;
    r.snaps(list);
    Snap prev, next;
    bool have = list.n && r.loadSnap(list[0], prev) == OK;
    Host h;
    Progress p;
    build(t, stamp, next, h);
    h.p = &p; h.stopAfter = stopAfter; h.broken = broken;
    Result res = r.store(next, have ? &prev : nullptr, h, p);
    return { res, h.reads, p.stored, p.lost };
}
static bool holds(Disk& d, u32 stamp, const Tree& t, const char* pass = nullptr) {
    Repo r(d, rnd);
    Snap s;
    return unlock(r, pass) == OK && r.loadIndex() == OK && r.loadSnap(stamp, s) == OK && matches(r, s, t);
}

static Tree sample() {
    Tree t;
    t["Документы/письмо.txt"] = { "Здравствуйте, это письмо.\n", 1000 };
    t["Документы/пусто.txt"] = { "", 1000 };
    t["Документы/ещё/глубже/отчёт.csv"] = { [] { std::string s; for (int i = 0; i < 60000; ++i) s += std::to_string(i * 7) + ";строка;\n"; return s; }(), 1000 };
    t["Видео/кино.mp4"] = { noise(21 << 20), 1000 };
    t["Пустая папка/"] = {};
    t["заметка"] = { "a", 1000 };
    return t;
}

static void basics(const char* pass) {
    Disk d;
    Tree a = sample();
    Run r = backup_(d, a, 100000, pass);
    CHECK(r.r == OK); CHECK(holds(d, 100000, a, pass));
    u64 one = d.bytes();
    CHECK(one < (21u << 20) + 600000);                     // таблица сжалась, фильм лёг как есть

    // Ничего не менялось: файлы даже не читаются.
    r = backup_(d, a, 200000, pass);
    CHECK(r.r == OK && r.reads == 0 && d.bytes() - one < 4000);
    // Вставка в начало фильма меняет пару кусков, а не весь файл.
    Tree b = a;
    b["Видео/кино.mp4"] = { "вставка" + a["Видео/кино.mp4"].data, 200100 };
    b["Документы/письмо.txt"] = { "Здравствуйте, это письма.\n", 200100 };
    b.erase("заметка");
    b["новое/имя"] = a["Документы/ещё/глубже/отчёт.csv"];  // копия файла места не займёт
    u64 two = d.bytes();
    r = backup_(d, b, 300000, pass);
    CHECK(r.r == OK && d.bytes() - two < 9u << 20);
    CHECK(holds(d, 100000, a, pass)); CHECK(holds(d, 200000, a, pass)); CHECK(holds(d, 300000, b, pass));

    // Правка в ту же секунду, что и копия, при том же размере всё равно замечена.
    Tree c = b;
    c["Документы/письмо.txt"] = { "Здравствуйте, это письмо!\n", 300000 };
    CHECK(backup_(d, c, 400000, pass).r == OK); CHECK(holds(d, 400000, c, pass));

    // Уборка: первые две копии убраны, остальные целы, место вернулось.
    {
        Repo r2(d, rnd);
        Progress p;
        u32 gone = 0;
        CHECK(unlock(r2, pass) == OK && r2.removeSnap(100000) && r2.removeSnap(200000));
        CHECK(r2.clean(p, &gone) == OK);
    }
    CHECK(holds(d, 300000, b, pass)); CHECK(holds(d, 400000, c, pass)); CHECK(!holds(d, 100000, a, pass));
    {
        Repo r2(d, rnd);
        Progress p;
        unlock(r2, pass); r2.removeSnap(300000); r2.removeSnap(400000);
        CHECK(r2.clean(p) == OK); CHECK(d.count('p') == 0);
    }
}

static void partial() {
    // Половина кусков пачки больше не нужна: нужная половина переезжает.
    Disk d;
    Tree a, b;
    for (int i = 0; i < 12; ++i) a["f" + std::to_string(i)] = { noise(1 << 20), 1000 };
    for (int i = 0; i < 3; ++i) b["f" + std::to_string(i)] = a["f" + std::to_string(i)];
    CHECK(backup_(d, a, 100000).r == OK); CHECK(backup_(d, b, 200000).r == OK);
    u64 was = d.bytes();
    Disk fail = d;
    Repo r(d, rnd);
    Progress p;
    r.open(nullptr); r.removeSnap(100000);
    CHECK(r.clean(p) == OK); CHECK(d.bytes() < was / 2); CHECK(holds(d, 200000, b));
    // Диск полон во время уборки: ни одной старой пачки не убрано.
    Repo q(fail, rnd);
    q.open(nullptr); q.removeSnap(100000);
    fail.budget = 0;
    CHECK(q.clean(p) == NO_WRITE); CHECK(holds(fail, 200000, b));
}

static void crashes() {
    // Обрыв на каждой записи: прошлая копия цела, следующая попытка проходит и продолжает начатое.
    Tree a = sample(), b = a;
    for (int i = 0; i < 40; ++i) b["н/" + std::to_string(i)] = { noise(1 << 20), 1500 };
    Disk base;
    CHECK(backup_(base, a, 100000).r == OK);
    for (long k = 0;; ++k) {
        Disk d = base;
        d.budget = k;
        Run r = backup_(d, b, 200000);
        CHECK(holds(d, 100000, a));
        d.budget = -1;
        if (r.r == OK) { CHECK(k >= 3); break; }
        CHECK(r.r == NO_WRITE);
        Run again = backup_(d, b, 300000);
        CHECK(again.r == OK && holds(d, 300000, b));
        CHECK(k == 0 || again.stored < (40u << 20) - (u64)(k - 1) * (12u << 20));
    }
    Disk d = base;
    Run r = backup_(d, b, 200000, nullptr, 30);
    CHECK(r.r == STOPPED); CHECK(d.count('s') == 1); CHECK(d.count('p') > base.count('p'));
    CHECK(backup_(d, b, 300000).r == OK); CHECK(holds(d, 300000, b));
}

static void unreadable() {
    Disk d;
    Tree a = sample();
    Snap s; Host h;
    build(a, 1, s, h);
    int bad = (int)s.find("Видео/кино.mp4");
    Run r = backup_(d, a, 100000, nullptr, -1, bad);
    CHECK(r.r == OK && r.lost == 1);
    r = backup_(d, a, 200000);                             // в прошлый раз не прочитался - пробуем снова
    CHECK(r.r == OK && r.reads > 0 && r.lost == 0); CHECK(holds(d, 200000, a));
}

static void passwords() {
    Disk d;
    Tree a = sample();
    a["Документы/секрет"] = { std::string(5000, 'Q') + "СЕКРЕТ", 1000 };
    CHECK(backup_(d, a, 100000, "длинный пароль").r == OK);
    Repo r(d, rnd);
    CHECK(r.open(nullptr) == NEED_PASS); CHECK(r.open("не тот") == WRONG); CHECK(r.open("длинный пароль") == OK);
    for (auto& f : d.f) CHECK(f.second.find("СЕКРЕТ") == std::string::npos && f.second.find("письмо") == std::string::npos);
    u8 key[32]; memcpy(key, r.key, 32);
    CHECK(r.saveHead("другой пароль") == OK);
    CHECK(holds(d, 100000, a, "другой пароль"));
    { Repo w(d, rnd); CHECK(w.open("длинный пароль") == WRONG); }
    Repo q(d, rnd);
    CHECK(q.open(nullptr, key) == OK && q.loadIndex() == OK);
}

static void damage(const char* pass) {
    // Испорченный диск: ни одного падения и ни одного неверного байта, порча замечена.
    Disk d;
    Tree a = sample();
    a["Видео/кино.mp4"].data.resize(700 << 10);
    int found = 0, total = 0;
    for (int i = 0; i < 2; ++i) a["Документы/" + std::to_string(i)] = { noise(9000), 1000 };
    d.f.clear();
    CHECK(backup_(d, a, 100000, pass).r == OK);
    for (auto& [name, body] : d.f) {
        const bool head = name[0] == 'h';                  // там есть запасные байты, их порча безвредна
        for (int k = 0; k < 40; ++k) {
            Disk x = d;
            std::string& s = x.f[name];
            size_t at = k < 20 ? (size_t)k * 3 % s.size() : gen() % s.size();
            if (k % 5 == 4) s.resize(at); else s[at] = (char)(s[at] ^ (1 << gen() % 8));
            if (!head) ++total;
            Repo r(x, rnd);
            Snap t;
            if (unlock(r, pass) != OK) { found += !head; continue; }
            r.loadIndex();
            if (r.loadSnap(100000, t) != OK) { found += !head; continue; }
            Progress p;
            u32 bad = 0;
            CHECK(r.verify(t, p, bad) == OK);
            bool good = matches(r, t, a);
            CHECK(good == (bad == 0));
            if (!good) found += !head;
            // Испорченная пачка не мешает сделать новую копию.
            if (k == 0) { CHECK(backup_(x, a, 200000, pass).r == OK); CHECK(holds(x, 200000, a, pass)); }
        }
    }
    printf("  порча: замечено %d из %d\n", found, total);
    CHECK(found == total);
}

static void cleanSafe() {
    // Не читается одна из копий - уборка не трогает ничего.
    Disk d;
    Tree a = sample(), b = a;
    b["x"] = { noise(3 << 20), 5000 };
    backup_(d, a, 100000); backup_(d, b, 200000);
    d.f["s0000200000.yvk"][100] ^= 1;
    int packs = d.count('p');
    Repo r(d, rnd);
    Progress p;
    r.open(nullptr); r.removeSnap(100000);
    CHECK(r.clean(p) == BROKEN); CHECK(d.count('p') == packs);
}

static void thinning() {
    // Копия каждый час два года подряд, прореживание после каждой.
    std::vector<u32> t;
    u32 now = 1700000000;
    for (int h = 0; h < 24 * 730; ++h) {
        now += HOUR;
        t.insert(t.begin(), now);
        std::vector<char> keep(t.size());
        thin(t.data(), (int)t.size(), now, COPIES, 4, reinterpret_cast<bool*>(keep.data()));
        std::vector<u32> k;
        for (size_t i = 0; i < t.size(); ++i) if (keep[i]) k.push_back(t[i]);
        t = k;
    }
    CHECK(t.size() > 24 + 28 + 44 + 10 && t.size() < 24 + 32 + 52 + 16);
    CHECK(t.front() == now && now - t.back() > 690 * DAY);
    u32 gap = 0;
    for (size_t i = 1; i < t.size(); ++i) if (now - t[i] < 29 * DAY) gap = std::max(gap, t[i - 1] - t[i]);
    CHECK(gap <= 2 * DAY);
    u32 old[] = { 500, 400 };                              // часы убежали назад, всё в будущем
    bool k2[2];
    thin(old, 2, 100, COPIES, 4, k2);
    CHECK(k2[0] && k2[1]);
}

// Список прежних версий: имена файлов, пути, порча строк.
static void versionIndex() {
    using namespace yvak::desk::vers;
    CHECK(wanted("/home/phil/a.txt", "/home/phil") && wanted("/home/phil/Папка/б в.md", "/home/phil"));
    CHECK(!wanted("/home/phil", "/home/phil") && !wanted("/home/philip/a.txt", "/home/phil") && !wanted("/etc/a", "/home/phil"));
    CHECK(!wanted("/home/phil/.версии/1", "/home/phil") && !wanted("/home/phil/x/.git/HEAD", "/home/phil") && !wanted("/a", ""));
    CHECK(under("/a/b/c", "/a/b") && under("/a/b", "/a/b") && !under("/a/bc", "/a/b") && !under("/a", "/a/b"));
    char out[64];
    CHECK(rebase("/a/b/c.txt", "/a/b", "/новая", out, sizeof(out)) && !strcmp(out, "/новая/c.txt"));
    CHECK(!rebase("/a/b/c.txt", "/a/b", "/новая", out, 10));
    char nm[32]; u32 id = 0, st = 0;
    fileName(nm, 0x1f, 851977704);
    CHECK(parseName(nm, id, st) && id == 0x1f && st == 851977704);
    CHECK(!parseName("список", id, st) && !parseName("0000001f-32c8", id, st) && !parseName("00000000-32c80000", id, st) && !parseName("0000001f-32c80000x", id, st));
    char buf[4096]; int n = writeLine(buf, 1, 0xabcdef, "/home/phil/a\tб.txt");
    n += sprintf(buf + n, "мусор\n\n0000zz\n");
    n += writeLine(buf + n, 77, ~0ull, "/x");
    n -= 1;                                                // последняя строка без перевода
    const char *s = buf, *end = buf + n; Line l; int good = 0, bad = 0;
    while (readLine(s, end, l)) {
        if (!l.id) { ++bad; continue; }
        ++good;
        if (l.id == 1) CHECK(l.hash == 0xabcdef && std::string(l.path, (size_t)l.pathLen) == "/home/phil/a\tб.txt");
        else CHECK(l.id == 77 && l.hash == ~0ull && std::string(l.path, (size_t)l.pathLen) == "/x");
    }
    CHECK(good == 2 && bad == 3);
    for (int k = 0; k < 20000; ++k) {                      // случайная порча: лишь бы не выйти за край
        std::string t(buf, (size_t)n);
        for (int c = 0; c < 3; ++c) t[gen() % t.size()] = (char)gen();
        t.resize(gen() % (t.size() + 1));
        std::vector<char> v(t.begin(), t.end());
        const char *a = v.data(), *e = a + v.size();
        while (readLine(a, e, l)) if (l.id) CHECK(l.path >= v.data() && l.path + l.pathLen <= v.data() + v.size());
    }
}
int main() {
    versionIndex();
    auto t0 = std::chrono::steady_clock::now();
    auto lap = [&](const char* s) { auto t = std::chrono::steady_clock::now(); printf("  %-10s %.1f с\n", s, std::chrono::duration<double>(t - t0).count()); t0 = t; };
    basics(nullptr); lap("копии"); basics("пароль"); lap("с паролем"); partial(); crashes(); lap("обрывы");
    unreadable(); passwords(); lap("пароли"); damage(nullptr); damage("пароль"); lap("порча"); cleanSafe(); thinning(); lap("прочее");
    printf("%s: %d проверок, провалов %d\n", fails ? "ПРОВАЛ" : "ok", checks, fails);
    return fails != 0;
}
