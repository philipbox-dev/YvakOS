// ЫвакОС - запись MP4: картинка H.264 (openh264), звук Opus, контейнер minimp4.
// Файл копится в памяти кусками, готовый забирают через size() и read().
#pragma once
#include "../types.h"
#include "../ui/core.hpp"

namespace yvak::media {
class Mp4Writer {
public:
    Mp4Writer() = default;
    ~Mp4Writer();
    Mp4Writer(const Mp4Writer&) = delete;
    Mp4Writer& operator=(const Mp4Writer&) = delete;

    // Стороны чётные. sound: добавить дорожку Opus, стерео 48 кГц.
    bool begin(int w, int h, int fps, int bitrate, bool sound);
    // Кадр с шагом step по точкам источника. ms - время от начала записи.
    bool video(const ui::Surface& s, int step, u64 ms);
    bool audio(const i16* pcm, u32 frames);
    // endMs - когда запись кончилась: столько держится последний кадр.
    bool finish(u64 endMs);

    u64 size() const { return size_; }
    void read(u64 off, void* out, u64 n) const;
    bool failed() const { return fail_; }
    u32 frames() const { return frames_; }

private:
    static constexpr u64 CHUNK = 1u << 20;
    static constexpr u32 MAX_CHUNKS = 4096;
    static constexpr u32 OPUS_FRAME = 960;

    static int sink(i64 off, const void* data, unsigned long n, void* self);
    bool put(u64 off, const void* data, u64 n);
    void convert(const ui::Surface& s, int step);
    bool flushFrame(u64 untilMs);
    bool openSound();
    bool soundPacket();

    void* enc_ = nullptr;
    void* opus_ = nullptr;
    void* mux_ = nullptr;
    void* h264_ = nullptr;
    u8* yuv_ = nullptr;
    u8* held_ = nullptr;           // кадр ждёт следующего: только тогда известна его длина
    u32 heldLen_ = 0, heldCap_ = 0;
    u64 heldMs_ = 0;
    int w_ = 0, h_ = 0, track_ = -1;
    i16 pcm_[OPUS_FRAME * 2] = {};
    u32 fill_ = 0, frames_ = 0;
    u8** chunks_ = nullptr;
    u64 size_ = 0;
    bool fail_ = false, done_ = false;
};
}
