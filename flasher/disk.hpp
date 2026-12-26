// Диски компьютера: перечень и запись. Своя половина для Linux и для Windows.
#pragma once
#include "core.hpp"

namespace flash {
struct DiskInfo {
    std::string id;                    // /dev/sdb или \\.\PhysicalDrive1
    std::string name;                  // как его называет производитель
    std::string where;                 // буквы томов или имя устройства
    uint64_t size = 0;
    bool removable = false;            // флешка, карта, внешний диск
    bool yvak = false;                 // здесь уже стоит ЫвакОС, её можно обновить
    std::string refuse;                // почему сюда нельзя; пусто - можно
    bool operator==(const DiskInfo&) const = default;
};
std::vector<DiskInfo> disks();
void addFileDisk(std::vector<DiskInfo>& v);

// Открыть для записи: тома закрываются, чужих записей в это время нет.
std::unique_ptr<Target> openDisk(const std::string& id);
// Только посмотреть разметку. nullptr - прав нет.
std::unique_ptr<Reader> peekDisk(const std::string& id);
}
