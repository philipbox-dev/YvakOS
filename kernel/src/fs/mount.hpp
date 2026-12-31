// ЫвакОС - подключение томов (флешек, вторых дисков) в дерево ФС: /media/<метка>.
#pragma once
#include "ramfs.hpp"
#include "vol.hpp"
#include "part.hpp"

namespace yvak::mount {
struct Mounted {
    bool used;
    vol::Volume* v;
    fs::Node* root;
    int dev, partIndex;
    yvak::u32 gen;
    bool removable;
    char name[64];
    bool remote;                  // папка на другом компьютере, dev = -1
};
constexpr int MAX_MOUNTS = 16;

void refresh(int* added = nullptr, int* removed = nullptr);

// Сколько подключённых дисков не удалось открыть ни одним разделом. Системный
// не считается: на нём ESP и YVAK, они и не должны попадать в Файлы.
int unreadable();
int  count();
const Mounted* at(int i);
int  find(fs::Node* n);
bool eject(int i);
// Образ диска (.iso, .img) как папка в /media. Имя папки в name, при неудаче причина в err.
bool mountImage(const char* path, char* name, int cap, const char*& err);
fs::Node* disksDir();
fs::Node* disksDirIfAny();
const char* lastAdded();

int  allParts(part::Part* out, int max);

// Большой раздел с данными на загрузочном диске становится папкой /home:
// файлы пишутся на него сразу, а не копятся в памяти до снимка.
bool mountHome();
bool homeOnDisk();
int  homeDev();                    // номер диска в blk, -1 - дом в памяти
yvak::u32 changes();            // растёт, когда диск подключили или вынули
bool onHome(fs::Node* n);
const char* homeLabel();
int  homeFsType();
yvak::u64 homeFreeBytes();
yvak::u64 homeTotalBytes();

// Сжатый образ .ylx с раздела данных (onHomePart, путь внутри него) или с раздела EFI.
vol::Volume* openPack(bool onHomePart, const char* path);
// Том только для чтения папкой в дереве и обратно. Сам том после detachVolume не удаляется:
// его могут дочитывать помощники распаковки.
fs::Node* attachVolume(fs::Node* parent, const char* name, vol::Volume* v);
void detachVolume(fs::Node* n);
// Сетевая папка в /media, видна в Файлах среди устройств. Номер или -1. Убирает её eject.
int attachRemote(const char* name, vol::Volume* v);

// Кладёт файл в корень раздела EFI на диске, с которого загрузились.
bool saveToBootEsp(const char* name, const char* data, yvak::u64 len);
// Файл на разделе EFI загрузочного диска по пути вида "EFI/BOOT/limine.conf".
// Чтение возвращает длину или -1. Перезапись трогает только уже существующий файл.
int  readBootEsp(const char* path, char* buf, int cap);
// Целиком в новый буфер из кучи (прошивки в десятки МБ). nullptr - нет файла или памяти.
yvak::u8* loadBootEsp(const char* path, yvak::u64& size);
bool rewriteBootEsp(const char* path, const char* data, yvak::u64 len);
// Обновление системы (update/update.cpp). Путь "папка/файл", недостающая папка создаётся.
// Файл встаёт на место целиком: пока он не записан, в каталоге его нет.
using EspChunk = bool (*)(void* ctx, const yvak::u8* data, yvak::u64 n);
bool espWrite(const char* path, yvak::u64 len, vol::ReadFn fn, void* ctx);
bool espRead(const char* path, EspChunk fn, void* ctx);
bool espRemove(const char* path);
bool espList(const char* dir, vol::EntryFn fn, void* ctx);
yvak::u64 espFreeBytes();
}
