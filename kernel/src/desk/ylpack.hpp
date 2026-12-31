// ЫвакОС - упаковка звука в ЫвакЛейер вне потока интерфейса. Окно в app_ylayer.cpp.
#pragma once
#include "desk.hpp"
#include "bgjob.hpp"
#include "../media/ylayerenc.hpp"

namespace yvak::desk {
constexpr int YL_PATH = 1024;

// Готовый файл копится в памяти кусками и пишется на диск целиком: у диска нет дозаписи,
// а оборванная работа не оставляет обрезков.
class ChunkSink : public media::yl::Sink {
public:
    ~ChunkSink() override;
    bool write(const void* data, u64 n) override;
    bool patch(u64 at, const void* data, u64 n) override;
    u64  size() const { return size_; }
    bool save(const char* folder, const char* base, const char* ext, char* name, int cap);  // name - как назвали
private:
    static constexpr u64 CHUNK = 4u << 20;
    static constexpr int CHUNKS = 1024;             // до 4 ГБ
    u8* part_[CHUNKS] = {};
    u64 size_ = 0;
};

struct PackJob : BgJob {
    char path[YL_PATH] = "";                        // что упаковать
    int quality = media::yl::QUALITY_USUAL;
    bool exact = false;
    volatile int percent = 0;
    bool ok = false;
    char result[256] = "";                          // имя нового файла
    const char* error = "";
    u64 before = 0, after = 0;
    void run() override;
private:
    void work();
};
}
