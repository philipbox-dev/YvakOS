// Строка: list | info ОБРАЗ | write ОБРАЗ ДИСК | update ОБРАЗ ДИСК.
// Окно под Linux зовёт сюда же через pkexec и читает ответ построчно:
//   s <этап> <сделано> <всего>   ok   e <текст>
#include "cli.hpp"
#include "disk.hpp"
#include "lang.hpp"
#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <thread>

using namespace flash;

static int run(const std::vector<std::string>& a) {
    if (a.empty()) return -1;
    if (a[0] == "list") {
        for (auto& d : disks()) printf("%s\t%.1f GB\t%s\t%s\t%s\n", d.id.c_str(), double(d.size) / 1e9, d.name.c_str(), d.removable ? "USB" : "-", d.refuse.c_str());
        return 0;
    }
    bool info = a[0] == "info" && a.size() == 2, wipe = a[0] == "write" && a.size() >= 3, upd = a[0] == "update" && a.size() >= 3;
    if (!info && !wipe && !upd) return -1;
    try {
        Image image = openImage(openFile(a[1]));
        if (info) {
            printf("%s %s %llu, %.1f GB\n", image.list->version, image.list->edition, (unsigned long long)image.list->build, double(minimumDisk(image)) / 1e9);
            return 0;
        }
        // Окно закрыло трубу - значит, просит остановиться.
        static std::atomic<bool> stop{ false };
        if (a.size() == 5 && a[3] == "piped") g_english = a[4] == "en";        // pkexec язык не передаёт
        if (a.size() == 5 && a[3] == "piped") std::thread([] { while (getchar() != EOF) {} stop = true; }).detach();
        auto disk = openDisk(a[2]);
        int stage = -1; uint64_t last = 0;
        Progress say = [&](Stage s, uint64_t done, uint64_t total) {
            if (s != stage || done >= last + (4 << 20)) { printf("s %d %llu %llu\n", int(s), (unsigned long long)done, (unsigned long long)total); fflush(stdout); stage = s; last = done; }
            return !stop;
        };
        if (wipe) install(image, *disk, say); else update(image, *disk, say);
        disk.reset();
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
