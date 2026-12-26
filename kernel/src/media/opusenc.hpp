// ЫвакОС - запись Opus в контейнер Ogg (.ogg/.opus): голосовые сообщения и диктофон.
// Вход: 48 кГц, 16 бит, моно или стерео. Кадры по 20 мс, одна страница Ogg на пакет.
#pragma once
#include "../types.h"
#include "../lib/lock.hpp"

namespace yvak::media {
// libopus собран с одним общим временным стеком: кодировщик и декодеры в разных
// потоках обязаны вызывать его по очереди.
Lock& opusLock();

class OpusWriter {
public:
    OpusWriter() = default;
    ~OpusWriter();
    OpusWriter(const OpusWriter&) = delete;
    OpusWriter& operator=(const OpusWriter&) = delete;

    // bitrate в бит/с; voip - режим для речи (как у голосовых Телеграма).
    bool begin(int channels, int bitrate, bool voip);
    // Отсчёты чередуются по каналам, frames - число кадров (отсчётов на канал).
    bool push(const i16* pcm, u32 frames);
    // Дописывает хвост и последнюю страницу. Данные остаются в writer до take().
    bool finish();
    // Забрать готовый файл: память переходит вызывающему (heap::kfree).
    u8* take(u32& size);
    u32 durationMs() const { return (u32)(samples_ / 48); }
    bool failed() const { return fail_; }

private:
    bool page(const u8* data, u32 len, u64 granule, u8 flags);
    bool encodeFrame(bool last);
    bool grow(u32 need);

    void* enc_ = nullptr;
    int ch_ = 1;
    int preskip_ = 0;
    i16 frame_[960 * 2] = {};
    u32 fill_ = 0;              // кадров в frame_
    u64 samples_ = 0;           // принято кадров
    u64 granule_ = 0;
    u32 seq_ = 0, serial_ = 0;
    u8* out_ = nullptr;
    u32 size_ = 0, cap_ = 0;
    bool fail_ = false, done_ = false;
};
}
