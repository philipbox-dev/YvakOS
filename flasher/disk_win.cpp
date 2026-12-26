#include "disk.hpp"
#include "lang.hpp"
#include "wide.hpp"
#include <windows.h>
#include <winioctl.h>
#include <algorithm>
#include <cstring>
#include <map>
#include <set>

namespace flash {
namespace {
constexpr int MAX_DISKS = 32, MAX_PARTS = 32;
constexpr size_t BOUNCE = 1 << 20;                      // запись мимо кэша хочет выровненную память

struct Handle {
    HANDLE h = INVALID_HANDLE_VALUE;
    Handle() = default;
    explicit Handle(HANDLE x) : h(x) {}
    Handle(Handle&& o) noexcept : h(o.h) { o.h = INVALID_HANDLE_VALUE; }
    Handle(const Handle&) = delete;
    Handle& operator=(Handle&& o) noexcept { std::swap(h, o.h); return *this; }
    ~Handle() { if (h != INVALID_HANDLE_VALUE) CloseHandle(h); }
    explicit operator bool() const { return h != INVALID_HANDLE_VALUE; }
};
Handle openRaw(const std::wstring& path, DWORD access, DWORD flags = 0) {
    return Handle(CreateFileW(path.c_str(), access, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING, flags, nullptr));
}
bool ask(HANDLE h, DWORD code, void* out, DWORD outSize, void* in = nullptr, DWORD inSize = 0) {
    DWORD got;
    return DeviceIoControl(h, code, in, inSize, out, outSize, &got, nullptr);
}
std::string why(DWORD code = GetLastError()) {
    wchar_t* w = nullptr;
    FormatMessageW(FORMAT_MESSAGE_ALLOCATE_BUFFER | FORMAT_MESSAGE_FROM_SYSTEM | FORMAT_MESSAGE_IGNORE_INSERTS, nullptr, code, 0, reinterpret_cast<wchar_t*>(&w), 0, nullptr);
    std::string s = w ? narrow(w) : std::to_string(code);
    LocalFree(w);
    while (!s.empty() && isspace(uint8_t(s.back()))) s.pop_back();
    return s;
}
std::wstring diskPath(int n) { return L"\\\\.\\PhysicalDrive" + std::to_wstring(n); }

// На каких дисках лежит том.
std::set<int> disksOf(const std::wstring& volume) {
    std::set<int> out;
    Handle h = openRaw(volume, 0);
    alignas(8) uint8_t b[sizeof(VOLUME_DISK_EXTENTS) + 15 * sizeof(DISK_EXTENT)];
    if (!h || !ask(h.h, IOCTL_VOLUME_GET_VOLUME_DISK_EXTENTS, b, sizeof b)) return out;
    auto* e = reinterpret_cast<VOLUME_DISK_EXTENTS*>(b);
    for (DWORD i = 0; i < e->NumberOfDiskExtents; ++i) out.insert(int(e->Extents[i].DiskNumber));
    return out;
}
std::set<int> systemDisks() {
    wchar_t dir[MAX_PATH] = L"C:";
    GetWindowsDirectoryW(dir, MAX_PATH);
    std::set<int> out = disksOf(std::wstring(L"\\\\.\\") + dir[0] + L":");
    // Загрузчик Windows бывает на другом диске, чем сама Windows.
    wchar_t part[MAX_PATH]; DWORD n = sizeof part;
    if (RegGetValueW(HKEY_LOCAL_MACHINE, L"SYSTEM\\Setup", L"SystemPartition", RRF_RT_REG_SZ, nullptr, part, &n) == ERROR_SUCCESS)
        for (int d : disksOf(std::wstring(L"\\\\?\\GLOBALROOT") + part)) out.insert(d);
    return out;
}
std::map<int, std::string> letters() {
    std::map<int, std::string> out;
    DWORD mask = GetLogicalDrives();
    for (int i = 0; i < 26; ++i) {
        if (!(mask >> i & 1)) continue;
        std::wstring root = { wchar_t(L'A' + i), L':' };
        UINT type = GetDriveTypeW((root + L"\\").c_str());
        if (type != DRIVE_FIXED && type != DRIVE_REMOVABLE) continue;
        for (int d : disksOf(L"\\\\.\\" + root)) out[d] += (out[d].empty() ? "" : " ") + narrow(root);
    }
    return out;
}

struct Device : Target {
    Handle h;
    std::vector<Handle> locks;                          // закрытые тома держим до конца записи
    uint64_t bytes = 0;
    uint8_t* bounce;
    bool block = true;
    Device(const std::string& id, bool write) : bounce(static_cast<uint8_t*>(VirtualAlloc(nullptr, BOUNCE, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE))) {
        if (!bounce) throw Error(L("Не хватило памяти", "Not enough memory"));
        block = id.rfind("\\\\.\\", 0) == 0;
        h = openRaw(wide(id), write ? GENERIC_READ | GENERIC_WRITE : GENERIC_READ, FILE_FLAG_NO_BUFFERING | FILE_FLAG_WRITE_THROUGH);
        if (!h) throw Error(L("Диск не открылся: ", "Cannot open the disk: ") + why());
        LARGE_INTEGER n;
        if (!block && GetFileSizeEx(h.h, &n)) { bytes = uint64_t(n.QuadPart); return; }
        DISK_GEOMETRY_EX g;
        if (!ask(h.h, IOCTL_DISK_GET_DRIVE_GEOMETRY_EX, &g, sizeof g)) throw Error(L("Диск не отвечает", "The disk does not respond"));
        bytes = uint64_t(g.DiskSize.QuadPart);
    }
    ~Device() override {
        locks.clear();
        if (block) ask(h.h, IOCTL_DISK_UPDATE_PROPERTIES, nullptr, 0);
        VirtualFree(bounce, 0, MEM_RELEASE);
    }
    // Windows не даёт писать туда, где подключён том. Закрываем все тома этого диска.
    void lockVolumes(int disk) {
        for (int i = 1; i <= MAX_PARTS; ++i) {
            std::wstring p = L"\\\\?\\GLOBALROOT\\Device\\Harddisk" + std::to_wstring(disk) + L"\\Partition" + std::to_wstring(i);
            Handle v = openRaw(p, GENERIC_READ | GENERIC_WRITE);
            if (!v) continue;
            bool ok = false;
            for (int t = 0; t < 30 && !ok; ++t) { ok = ask(v.h, FSCTL_LOCK_VOLUME, nullptr, 0); if (!ok) Sleep(100); }
            if (!ok) throw Error(L("Диск занят: закройте окна и программы, где он открыт, и попробуйте ещё раз", "The disk is busy: close the windows and programs that use it and try again"));
            ask(v.h, FSCTL_DISMOUNT_VOLUME, nullptr, 0);
            locks.push_back(std::move(v));
        }
    }
    uint64_t size() const override { return bytes; }
    void seek(uint64_t off) {
        LARGE_INTEGER o; o.QuadPart = LONGLONG(off);
        if (!SetFilePointerEx(h.h, o, nullptr, FILE_BEGIN)) throw Error(L("Ошибка диска: ", "Disk error: ") + why());
    }
    void read(uint64_t off, void* out, size_t n) override {
        for (uint8_t* p = static_cast<uint8_t*>(out); n;) {
            DWORD k = DWORD(std::min(n, BOUNCE)), got = 0;
            seek(off);
            if (!ReadFile(h.h, bounce, k, &got, nullptr) || got != k) throw Error(L("Ошибка диска: ", "Disk error: ") + why());
            memcpy(p, bounce, k); p += k; off += k; n -= k;
        }
    }
    void write(uint64_t off, const void* data, size_t n) override {
        for (const uint8_t* p = static_cast<const uint8_t*>(data); n;) {
            DWORD k = DWORD(std::min(n, BOUNCE)), got = 0;
            memcpy(bounce, p, k);
            seek(off);
            if (!WriteFile(h.h, bounce, k, &got, nullptr) || got != k) throw Error(L("Ошибка диска: ", "Disk error: ") + why());
            p += k; off += k; n -= k;
        }
    }
    void flush() override { FlushFileBuffers(h.h); }
};
}

std::vector<DiskInfo> disks() {
    std::vector<DiskInfo> v;
    auto sys = systemDisks();
    auto let = letters();
    for (int i = 0; i < MAX_DISKS; ++i) {
        Handle h = openRaw(diskPath(i), 0);
        DISK_GEOMETRY_EX g;
        if (!h || !ask(h.h, IOCTL_DISK_GET_DRIVE_GEOMETRY_EX, &g, sizeof g) || !g.DiskSize.QuadPart) continue;
        DiskInfo d;
        d.id = narrow(diskPath(i));
        d.size = uint64_t(g.DiskSize.QuadPart);
        d.where = let.count(i) ? let[i] : L("Диск ", "Disk ") + std::to_string(i);
        STORAGE_PROPERTY_QUERY q{};
        q.PropertyId = StorageDeviceProperty; q.QueryType = PropertyStandardQuery;
        alignas(8) char b[1024]{};
        if (ask(h.h, IOCTL_STORAGE_QUERY_PROPERTY, b, sizeof b - 1, &q, sizeof q)) {
            auto* s = reinterpret_cast<STORAGE_DEVICE_DESCRIPTOR*>(b);
            auto text = [&](DWORD off) {
                std::string t = off && off < sizeof b ? b + off : "";
                while (!t.empty() && t.back() == ' ') t.pop_back();
                return t.substr(std::min(t.size(), t.find_first_not_of(' ')));
            };
            std::string vendor = text(s->VendorIdOffset);
            d.name = (vendor.empty() ? "" : vendor + " ") + text(s->ProductIdOffset);
            d.removable = s->RemovableMedia || s->BusType == BusTypeUsb || s->BusType == BusTypeSd || s->BusType == BusTypeMmc;
        }
        if (d.name.empty()) d.name = L("Диск ", "Disk ") + std::to_string(i);
        if (auto r = peekDisk(d.id)) try { d.yvak = inspect(*r).yvak; } catch (const Error&) {}
        // Не узнали, где Windows, - не пишем ни на один внутренний диск.
        if (sys.count(i)) d.refuse = L("С него работает этот компьютер", "This computer runs from it");
        else if (sys.empty() && !d.removable) d.refuse = L("Не удалось проверить, что это не системный диск", "Could not make sure this is not the system disk");
        else if (g.Geometry.BytesPerSector != SECTOR) d.refuse = L("Секторы по 4 КБ, система такие не читает", "4 KB sectors, the system cannot read them");
        v.push_back(d);
    }
    std::stable_sort(v.begin(), v.end(), [](auto& a, auto& b) { return a.removable > b.removable; });
    addFileDisk(v);
    return v;
}

std::unique_ptr<Reader> peekDisk(const std::string& id) {
    try { return std::make_unique<Device>(id, false); } catch (const Error&) { return nullptr; }
}

std::unique_ptr<Target> openDisk(const std::string& id) {
    if (id.rfind("\\\\.\\", 0) != 0) return std::make_unique<Device>(id, true);      // файл вместо диска
    auto all = disks();
    auto d = std::find_if(all.begin(), all.end(), [&](auto& x) { return x.id == id; });
    if (d == all.end()) throw Error(L("Диск вынули", "The disk was removed"));
    if (!d->refuse.empty()) throw Error(d->refuse);
    auto dev = std::make_unique<Device>(id, true);
    dev->lockVolumes(atoi(id.c_str() + strlen("\\\\.\\PhysicalDrive")));
    return dev;
}
}
