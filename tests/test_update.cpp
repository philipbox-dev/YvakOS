// Обновление системы: список файлов, план и настройка загрузчика (kernel/src/update/list.cpp).
#include "update/list.hpp"
#include <cstdio>
#include <cstring>
#include <memory>
#include <string>
using namespace yvak;
using namespace yvak::update;

static int fails = 0;
#define CHECK(c) do { if (!(c)) { printf("ПРОВАЛ %s:%d %s\n", __FILE__, __LINE__, #c); ++fails; } } while (0)

static std::string sha(char c) { return std::string(64, c); }
static std::string head(const char* ver, const char* build, const char* edition = "full") {
    return std::string("YVAK-UPDATE 1\nversion ") + ver + "\nbuild " + build + "\nedition " + edition + "\niso 100000\n";
}
static std::unique_ptr<List> read(const std::string& s, bool want = true) {
    auto l = std::make_unique<List>();
    bool ok = parse(s.data(), s.size(), *l);
    if (ok != want) { printf("ПРОВАЛ разбор: %s\n", s.c_str()); ++fails; }
    return l;
}
static bool has(const std::string& s, const char* w) { return s.find(w) != std::string::npos; }

static const char CONF[] =
    "# шапка\ntimeout: 0\nquiet: yes\n\n/YvakOS (ЫвакОС)\n    protocol: limine\n    resolution: 1920x1080x32\n"
    "    path: $boot():/boot/ydro.elf.gz\n    cmdline: profile=full\n"
    "    module_path: boot():/boot/hello.bin\n    module_string: hello.bin\n";

static std::string conf(const List& next, const std::string& old, const List* oldList, i64* rc = nullptr) {
    static char out[65536];
    i64 n = renderConf(next, CONF, sizeof(CONF) - 1, old.empty() ? nullptr : old.data(), old.size(), oldList, out, sizeof(out));
    if (rc) *rc = n;
    return n < 0 ? "" : std::string(out, (size_t)n);
}

static void parsing() {
    std::string f = "file " + sha('a') + " 10 2048 boot/hello.bin\n";
    read(head("2.1", "5") + f + "end\n");
    read(head("2.1", "5") + f, false);                                              // оборван
    read("что-то другое\n" + f + "end\n", false);
    read(head("2.1", "5") + "file " + sha('a') + " 10 2048 ../etc/x\nend\n", false);   // наружу
    read(head("2.1", "5") + "file " + sha('a') + " 10 2048 /boot/x\nend\n", false);
    read(head("2.1", "5") + "file " + sha('a') + " 10 2048 boot//x\nend\n", false);
    read(head("2.1", "5") + "file " + sha('a') + " 10 2048 boot/a:b\nend\n", false);
    read(head("2.1", "5") + "file " + sha('a') + " 99999 2048 boot/x\nend\n", false);  // за концом образа
    read(head("2.1", "5") + "file " + sha('a') + " 18446744073709551615 2048 boot/x\nend\n", false);
    read(head("2.1", "5") + "file " + std::string(64, 'z') + " 1 0 boot/x\nend\n", false);
    auto l = read(head("2.1", "5") + "url https://x/y.iso\nnews Новое: звук\nбудущее 1 2 3\n" + f + "end\n");
    CHECK(!strcmp(l->url, "https://x/y.iso") && !strcmp(l->news, "Новое: звук") && l->n == 1);
}

static void updating() {
    auto cur = read(head("2.1", "5") + "file " + sha('a') + " 10 0 boot/hello.bin\nfile " + sha('b') + " 20 0 boot/ydro.elf.gz\nend\n");
    auto next = read(head("2.2", "9") + "file " + sha('a') + " 10 0 boot/hello.bin\nfile " + sha('c') + " 30 0 boot/ydro.elf.gz\n"
                     "file " + sha('d') + " 5 0 boot/mod05.jpg\nend\n");
    CHECK(plan(*next, cur.get()) == 35);
    CHECK(find(*next, "boot/hello.bin")->have && !strcmp(find(*next, "boot/hello.bin")->path, "boot/hello.bin"));
    CHECK(!strcmp(find(*next, "boot/ydro.elf.gz")->path, "os/cccccccccccccccc.gz"));

    // Свои настройки человека переезжают: разрешение и слова cmdline.
    std::string old = CONF;
    old.replace(old.find("1920x1080"), 9, "3840x2160");
    old.replace(old.find("profile=full"), 12, "profile=full splash=slow");
    std::string c = conf(*next, old, cur.get());
    CHECK(has(c, "/ЫвакОС 2.2\n") && has(c, "path: $boot():/os/cccccccccccccccc.gz\n"));
    CHECK(has(c, "resolution: 3840x2160x32\n"));
    CHECK(has(c, "cmdline: profile=full splash=slow files=os/9.txt idx=os/9.idx\n"));
    CHECK(has(c, "timeout: 3\n") && has(c, "module_path: boot():/boot/hello.bin\n"));
    CHECK(has(c, "/Прошлая версия: ЫвакОС 2.1\n") && has(c, "path: $boot():/boot/ydro.elf.gz\n"));
    CHECK(hasPrevious(c.data(), c.size()) && !hasPrevious(CONF, sizeof(CONF) - 1));

    // Список, записанный на диск, читается обратно и помнит оба имени.
    static char out[65536];
    i64 n = renderList(*next, out, sizeof(out));
    CHECK(n > 0);
    auto back = read(std::string(out, (size_t)n));
    CHECK(back->build == 9 && !strcmp(find(*back, "boot/ydro.elf.gz")->path, "os/cccccccccccccccc.gz"));

    // Третья версия: в меню ровно две, позапрошлой нет, неизменное берётся из os/.
    auto third = read(head("2.3", "12") + "file " + sha('a') + " 10 0 boot/hello.bin\nfile " + sha('c') + " 30 0 boot/ydro.elf.gz\nend\n");
    CHECK(plan(*third, back.get()) == 0);
    std::string d = conf(*third, c, back.get());
    CHECK(has(d, "/ЫвакОС 2.3\n") && has(d, "/Прошлая версия: ЫвакОС 2.2\n") && !has(d, "ЫвакОС 2.1"));
    CHECK(has(d, "files=os/12.txt") && has(d, "files=os/9.txt"));

    // Возврат и ещё раз возврат: приходим туда же.
    i64 k = renderSwap(d.data(), d.size(), out, sizeof(out));
    CHECK(k > 0);
    std::string s(out, (size_t)k);
    CHECK(s.find("/ЫвакОС 2.2\n") < s.find("/Прошлая версия: ЫвакОС 2.3\n"));
    k = renderSwap(s.data(), s.size(), out, sizeof(out));
    std::string s2(out, (size_t)k);
    CHECK(s2.find("/ЫвакОС 2.3\n") < s2.find("/Прошлая версия: ЫвакОС 2.2\n"));
    CHECK(s2.find("files=os/12.txt") < s2.find("files=os/9.txt"));

    CHECK(!runsSecond(d.data(), d.size(), "os/12.txt") && runsSecond(d.data(), d.size(), "os/9.txt"));
    CHECK(runsSecond(c.data(), c.size(), "os/files.txt") && !runsSecond(CONF, sizeof(CONF) - 1, "os/files.txt"));
    k = renderSingle(d.data(), d.size(), out, sizeof(out));
    CHECK(k > 0 && !hasPrevious(out, (u64)k) && has(std::string(out, (size_t)k), "/ЫвакОС 2.3\n"));

    k = renderTimeout(d.data(), d.size(), 0, out, sizeof(out));
    CHECK(k > 0 && has(std::string(out, (size_t)k), "timeout: 0\n") && !has(std::string(out, (size_t)k), "timeout: 3"));

    static const char IDX[] = "mod05.jpg\tAurora@1440.jpg\n";
    k = renderIdx(*next, IDX, sizeof(IDX) - 1, out, sizeof(out));
    CHECK(k > 0 && !strcmp(out, "os/dddddddddddddddd.jpg\tAurora@1440.jpg\n"));
}

static void refusing() {
    // Ядра из настройки в выпуске нет: такую настройку писать нельзя, система не загрузится.
    auto bad = read(head("2.2", "9") + "file " + sha('a') + " 10 0 boot/hello.bin\nend\n");
    plan(*bad, nullptr);
    i64 rc = 0;
    conf(*bad, "", nullptr, &rc);
    CHECK(rc == -1);
    // Не влезло в буфер: тоже отказ, а не обрезок.
    auto ok = read(head("2.2", "9") + "file " + sha('a') + " 10 0 boot/hello.bin\nfile " + sha('c') + " 30 0 boot/ydro.elf.gz\nend\n");
    plan(*ok, nullptr);
    char small[100];
    CHECK(renderConf(*ok, CONF, sizeof(CONF) - 1, nullptr, 0, nullptr, small, sizeof(small)) == -1);
    // Другая сборка поверх: профиль берётся из неё, а не из старой строки.
    auto zen = read(head("2.2", "9", "zen") + "file " + sha('a') + " 10 0 boot/hello.bin\nfile " + sha('c') + " 30 0 boot/ydro.elf.gz\nend\n");
    auto cur = read(head("2.1", "5") + "file " + sha('a') + " 10 0 boot/hello.bin\nend\n");
    plan(*zen, cur.get());
    std::string old = CONF;
    old.replace(old.find("profile=full"), 12, "profile=text");
    CHECK(has(conf(*zen, old, cur.get()), "cmdline: profile=full files="));

    char w[32];
    CHECK(word("profile=full files=os/9.txt", "files", w, sizeof(w)) && !strcmp(w, "os/9.txt"));
    CHECK(!word("profile=full", "files", w, sizeof(w)) && !word(nullptr, "files", w, sizeof(w)));
}

int main(int argc, char** argv) {
    parsing();
    updating();
    refusing();
    if (argc > 1) {                                       // список из настоящего образа
        FILE* f = fopen(argv[1], "rb");
        std::string s; char b[4096]; size_t n;
        while (f && (n = fread(b, 1, sizeof(b), f)) > 0) s.append(b, n);
        if (f) fclose(f);
        CHECK(read(s)->n > 50);
    }
    puts(fails ? "обновление: ПРОВАЛ" : "обновление: ok");
    return fails != 0;
}
