// Прошивальщик ЫвакОС - что и куда писать. Без окон и без системных вызовов: диск и
// образ приходят через интерфейсы, поэтому всё проверяется на файлах (flasher/test.sh).
#pragma once
#include <cstdint>
#include <functional>
#include <memory>
#include <stdexcept>
#include <string>
#include <vector>
#include "update/list.hpp"

namespace flash {
constexpr uint64_t SECTOR = 512;

// Ошибка с текстом для человека.
struct Error : std::runtime_error { using std::runtime_error::runtime_error; };
struct Cancelled : Error { Cancelled(); };

struct Reader {
    virtual ~Reader() = default;
    virtual uint64_t size() const = 0;
    virtual void read(uint64_t off, void* out, size_t n) = 0;       // бросает Error
};
// Диск. Смещения и длины кратны сектору.
struct Target : Reader {
    virtual void write(uint64_t off, const void* data, size_t n) = 0;
    virtual void flush() = 0;                                        // до железа, и забыть кэш
};

struct Image {
    std::shared_ptr<Reader> src;
    std::unique_ptr<yvak::update::List> list;
    bool trusted = false;                                            // подписан Ывак Inc.
    uint64_t bytes() const;                                          // сколько ляжет на диск
};
Image openImage(std::shared_ptr<Reader> src);
std::shared_ptr<Reader> openFile(const std::string& path);

// Что уже стоит на диске.
struct Installed {
    bool yvak = false;                 // разметка наша, можно обновить не трогая данные
    uint64_t espFirst = 0, espCount = 0;
    bool bios = false;                 // есть раздел второй ступени для старых BIOS
    bool data = false;
};
Installed inspect(Reader& disk);

enum Stage { S_PREPARE, S_WRITE, S_DATA, S_VERIFY, S_FINISH };
// false - остановиться.
using Progress = std::function<bool(Stage, uint64_t done, uint64_t total)>;

// Что положить в раздел данных сразу.
struct Extra {
    std::string setup;                 // текст ustanovka.txt
    std::shared_ptr<Reader> linux;     // слой Linux, root.ylx
    std::string linuxVersion = "1";
};
std::shared_ptr<Reader> openLinux(const std::string& path);      // root.ylx или архив с ним

uint64_t minimumDisk(const Image& image);
void install(const Image& image, Target& disk, const Progress& progress, const Extra& extra = {});      // стирает всё
void update(const Image& image, Target& disk, const Progress& progress);       // только система
}
