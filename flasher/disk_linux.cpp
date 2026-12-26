#include "disk.hpp"
#include "lang.hpp"
#include <algorithm>
#include <cerrno>
#include <cstdlib>
#include <cstring>
#include <fcntl.h>
#include <filesystem>
#include <fstream>
#include <linux/fs.h>
#include <map>
#include <set>
#include <sstream>
#include <sys/ioctl.h>
#include <sys/mount.h>
#include <sys/stat.h>
#include <unistd.h>

namespace flash {
namespace {
namespace fs = std::filesystem;
constexpr uint64_t SYNC_EVERY = 32 << 20;               // ход записи честный, а не по кэшу

std::string line(const fs::path& p) {
    std::ifstream f(p);
    std::string s;
    std::getline(f, s);
    while (!s.empty() && isspace(uint8_t(s.back()))) s.pop_back();
    return s;
}
std::vector<std::string> names(const fs::path& dir) {
    std::vector<std::string> v;
    std::error_code e;
    for (auto& d : fs::directory_iterator(dir, e)) v.push_back(d.path().filename());
    std::sort(v.begin(), v.end());
    return v;
}
// /dev/mapper/x, /dev/disk/by-uuid/... -> sda1, dm-0
std::string device(const std::string& path) {
    std::error_code e;
    fs::path real = fs::canonical(path, e);
    return e || real.string().rfind("/dev/", 0) ? "" : real.filename().string();
}
std::string parent(const std::string& dev) {            // sda1 -> sda
    std::error_code e;
    fs::path real = fs::canonical("/sys/class/block/" + dev, e);
    if (e) return "";
    return fs::exists(real / "partition") ? real.parent_path().filename().string() : dev;
}
// Физические диски под устройством: сквозь LVM, RAID и шифрование.
void under(const std::string& dev, std::set<std::string>& out) {
    if (dev.empty()) return;
    auto slaves = names("/sys/class/block/" + dev + "/slaves");
    if (slaves.empty()) { std::string p = parent(dev); if (!p.empty()) out.insert(p); return; }
    for (auto& s : slaves) under(s, out);
}

struct Mount { std::string dev, dir; };
std::vector<Mount> mounts() {
    std::vector<Mount> v;
    std::ifstream f("/proc/self/mounts");
    for (std::string l; std::getline(f, l);) {
        std::istringstream s(l);
        Mount m;
        s >> m.dev >> m.dir;
        for (size_t p; (p = m.dir.find("\\040")) != std::string::npos;) m.dir.replace(p, 4, " ");
        if (m.dev.rfind("/dev/", 0) == 0 && !(m.dev = device(m.dev)).empty()) v.push_back(m);
    }
    return v;
}
std::set<std::string> systemDisks() {
    std::set<std::string> out;
    for (auto& m : mounts())
        for (const char* d : { "/", "/boot", "/boot/efi", "/efi", "/usr", "/home", "/var", "/nix" })
            if (m.dir == d) under(m.dev, out);
    std::ifstream f("/proc/swaps");
    std::string l;
    std::getline(f, l);
    while (std::getline(f, l)) {
        std::string dev = l.substr(0, l.find(' '));
        if (dev.rfind("/dev/", 0) == 0) under(device(dev), out);
    }
    // Btrfs на нескольких дисках в списке монтирования показывает только один из них.
    for (auto& id : names("/sys/fs/btrfs")) {
        std::set<std::string> group;
        for (auto& d : names("/sys/fs/btrfs/" + id + "/devices")) under(d, group);
        if (std::any_of(group.begin(), group.end(), [&](auto& g) { return out.count(g); })) out.insert(group.begin(), group.end());
    }
    return out;
}

struct Device : Target {
    int fd;
    uint64_t bytes = 0, dirty = 0;
    bool block;
    Device(const std::string& path, int flags) : fd(open(path.c_str(), flags | O_CLOEXEC)) {
        if (fd < 0) {
            if (errno == EBUSY) throw Error(L("Диск занят: закройте программы, которые с ним работают", "The disk is busy: close the programs using it"));
            throw Error(L("Диск не открылся: ", "Cannot open the disk: ") + strerror(errno));
        }
        struct stat st{};
        fstat(fd, &st);
        block = S_ISBLK(st.st_mode);
        if (!block) bytes = uint64_t(st.st_size);
        else if (ioctl(fd, BLKGETSIZE64, &bytes)) { close(fd); throw Error(L("Диск не отвечает", "The disk does not respond")); }
    }
    ~Device() override {
        if (block) ioctl(fd, BLKRRPART, 0);
        close(fd);
    }
    uint64_t size() const override { return bytes; }
    template <typename F, typename P> void all(F f, P p, size_t n, uint64_t off) {
        while (n) {
            ssize_t k = f(fd, p, n, off_t(off));
            if (k < 0 && errno == EINTR) continue;
            if (k <= 0) throw Error(L("Ошибка диска: ", "Disk error: ") + (k ? strerror(errno) : L("место кончилось", "no space left")));
            p += k; n -= size_t(k); off += uint64_t(k);
        }
    }
    void read(uint64_t off, void* out, size_t n) override { all(pread, static_cast<char*>(out), n, off); }
    void write(uint64_t off, const void* data, size_t n) override {
        all(pwrite, static_cast<const char*>(data), n, off);
        if ((dirty += n) >= SYNC_EVERY) { sync(); dirty = 0; }
    }
    void sync() { if (fdatasync(fd)) throw Error(L("Ошибка диска: ", "Disk error: ") + strerror(errno)); }
    void flush() override {
        sync();
        if (block) ioctl(fd, BLKFLSBUF, 0);
        posix_fadvise(fd, 0, 0, POSIX_FADV_DONTNEED);   // сверять с диском, а не с памятью
    }
};
}

std::vector<DiskInfo> disks() {
    std::vector<DiskInfo> v;
    auto sys = systemDisks();
    auto ms = mounts();
    for (auto& n : names("/sys/block")) {
        fs::path dir = fs::path("/sys/block") / n;
        if (n.rfind("loop", 0) == 0 || n.rfind("ram", 0) == 0 || n.rfind("zram", 0) == 0 || n.rfind("sr", 0) == 0 || n.rfind("dm-", 0) == 0 || n.rfind("md", 0) == 0 ||
            n.rfind("fd", 0) == 0 || n.rfind("nbd", 0) == 0 || n.find("boot") != std::string::npos) continue;
        DiskInfo d;
        d.size = strtoull(line(dir / "size").c_str(), nullptr, 10) * SECTOR;
        if (!d.size) continue;
        d.id = "/dev/" + n;
        std::string vendor = line(dir / "device/vendor"), model = line(dir / "device/model");
        if (model.empty()) model = line(dir / "device/name");
        d.name = vendor.empty() || vendor == "ATA" || vendor.rfind("0x", 0) == 0 ? model : vendor + " " + model;
        if (d.name.empty()) d.name = n;
        d.where = n;
        std::error_code e;
        std::string real = fs::canonical(dir, e);
        d.removable = line(dir / "removable") == "1" || real.find("/usb") != std::string::npos || n.rfind("mmcblk", 0) == 0;
        // Прав читать диск у окна нет, но имена разделов уже прочитал udev.
        bool esp = false, snapshot = false;
        for (auto& p : names(dir)) {
            std::ifstream f("/run/udev/data/b" + line(dir / p / "dev"));
            for (std::string l; std::getline(f, l);) {
                if (l == "E:ID_PART_ENTRY_NAME=YVAK") snapshot = true;
                if (l == "E:ID_PART_ENTRY_TYPE=c12a7328-f81f-11d2-ba4b-00a0c93ec93b") esp = true;
            }
        }
        d.yvak = esp && snapshot;
        bool held = !names(dir / "holders").empty();
        for (auto& p : names(dir)) if (fs::exists(dir / p / "partition")) held = held || !names(dir / p / "holders").empty();
        if (sys.count(n)) d.refuse = L("С него работает этот компьютер", "This computer runs from it");
        else if (held) d.refuse = L("Занят: LVM, RAID или шифрование", "In use: LVM, RAID or encryption");
        else if (line(dir / "ro") == "1") d.refuse = L("Защищён от записи", "Write-protected");
        else if (line(dir / "queue/logical_block_size") != "512") d.refuse = L("Секторы по 4 КБ, система такие не читает", "4 KB sectors, the system cannot read them");
        v.push_back(d);
    }
    std::stable_sort(v.begin(), v.end(), [](auto& a, auto& b) { return a.removable > b.removable; });
    addFileDisk(v);
    return v;
}

std::unique_ptr<Reader> peekDisk(const std::string& id) {
    try { return std::make_unique<Device>(id, O_RDONLY); } catch (const Error&) { return nullptr; }
}

std::unique_ptr<Target> openDisk(const std::string& id) {
    struct stat st{};
    if (stat(id.c_str(), &st) == 0 && S_ISREG(st.st_mode)) return std::make_unique<Device>(id, O_RDWR);   // файл вместо диска
    // Список мог устареть, а окно - обычная программа: проверяю ещё раз, уже с правами.
    auto all = disks();
    auto d = std::find_if(all.begin(), all.end(), [&](auto& x) { return x.id == id; });
    if (d == all.end()) throw Error(L("Диск вынули", "The disk was removed"));
    if (!d->refuse.empty()) throw Error(d->refuse);
    for (auto& m : mounts())
        if (parent(m.dev) == d->where && umount(m.dir.c_str()))
            throw Error(L("Диск занят, не отключается: ", "The disk is busy, cannot unmount: ") + m.dir);
    return std::make_unique<Device>(id, O_RDWR | O_EXCL);
}
}
