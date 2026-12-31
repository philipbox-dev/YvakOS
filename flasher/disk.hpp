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

// Всё, что нужно сделать с диском, одним вызовом: им пользуются и окно, и строка.
struct Order {
    std::string image, disk;
    bool update = false;
    bool unsignedOk = false;           // образ без подписи Ывак Inc. человек выбрал сам
    std::string setup;                 // готовый текст ustanovka.txt
    std::string linux, linuxVersion = "1";     // путь к слою, пусто - не класть
};
void carryOut(const Order& o, const Progress& progress);

// Открыть для записи: тома закрываются, чужих записей в это время нет.
std::unique_ptr<Target> openDisk(const std::string& id);
// Только посмотреть разметку. nullptr - прав нет.
std::unique_ptr<Reader> peekDisk(const std::string& id);
}
