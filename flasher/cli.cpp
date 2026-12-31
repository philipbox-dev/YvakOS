// Строка: list | info ОБРАЗ | write ОБРАЗ ДИСК [ключи] | update ОБРАЗ ДИСК [--unsigned].
// Ключи write: --setup ФАЙЛ (docs/ustanovka.md), --linux СЛОЙ, --linux-version N, --unsigned.
// Окно под Linux зовёт сюда же через pkexec и читает ответ построчно:
//   s <этап> <сделано> <всего>   ok   e <текст>
#include "cli.hpp"
#include "disk.hpp"
#include "lang.hpp"
#include "setup.hpp"
#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <thread>

using namespace flash;

// Настройки с паролями идут не через аргументы: их видно всем в списке процессов.
static std::string fromInput() {
    std::string s;
    char line[1024];
    while (fgets(line, sizeof line, stdin) && strcmp(line, ".\n")) { s += line; if (s.size() > 8192) break; }
    return s;
}
static std::string fromFile(const std::string& path) {
    auto f = openFile(path);
    if (f->size() > 8192) throw Error(L("Файл настроек слишком большой", "The setup file is too large"));
    std::string s(size_t(f->size()), 0);
    f->read(0, s.data(), s.size());
    return s;
}

static int run(const std::vector<std::string>& a) {
    if (a.empty()) return -1;
    if (a[0] == "list") {
        for (auto& d : disks()) printf("%s\t%.1f GB\t%s\t%s\t%s\n", d.id.c_str(), double(d.size) / 1e9, d.name.c_str(), d.removable ? "USB" : "-", d.refuse.c_str());
        return 0;
    }
    bool info = a[0] == "info" && a.size() == 2, wipe = a[0] == "write" && a.size() >= 3, upd = a[0] == "update" && a.size() >= 3;
    if (!info && !wipe && !upd) return -1;
    try {
        if (info) {
            Image image = openImage(openFile(a[1]));
            printf("%s %s %llu, %.1f GB, %s\n", image.list->version, image.list->edition, (unsigned long long)image.list->build, double(minimumDisk(image)) / 1e9,
                   image.trusted ? L("подпись Ывак Inc.", "signed by Yvak Inc.").c_str() : L("без подписи", "not signed").c_str());
            return 0;
        }
        Order o;
        o.image = a[1]; o.disk = a[2]; o.update = upd;
        bool piped = false;
        for (size_t i = 3; i < a.size(); ++i) {
            bool more = i + 1 < a.size();
            if (a[i] == "piped" && more) { piped = true; g_english = a[++i] == "en"; }      // pkexec язык не передаёт
            else if (a[i] == "--setup" && more && wipe) o.setup = finishSetup(a[++i] == "-" ? fromInput() : fromFile(a[i]));
            else if (a[i] == "--linux" && more && wipe) o.linux = a[++i];
            else if (a[i] == "--linux-version" && more && wipe) o.linuxVersion = a[++i];
            else if (a[i] == "--unsigned") o.unsignedOk = true;
            else return -1;                              // опечатка не должна пройти молча
        }
        // Окно закрыло трубу - значит, просит остановиться.
        static std::atomic<bool> stop{ false };
        if (piped) std::thread([] { while (getchar() != EOF) {} stop = true; }).detach();
        int stage = -1; uint64_t last = 0;
        Progress say = [&](Stage s, uint64_t done, uint64_t total) {
            if (s != stage || done >= last + (4 << 20)) { printf("s %d %llu %llu\n", int(s), (unsigned long long)done, (unsigned long long)total); fflush(stdout); stage = s; last = done; }
            return !stop;
        };
        carryOut(o, say);
        puts("ok");
        return 0;
    } catch (const std::exception& e) {
        printf("e %s\n", e.what());
        return 1;
    }
}

int runCli(const std::vector<std::string>& a) {
    int code = run(a);
    // Поток выше ждёт ввода и держит stdin, обычный выход встал бы на нём навсегда.
    if (code >= 0) { fflush(stdout); std::_Exit(code); }
    return code;
}
