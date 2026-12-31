// ЫвакОС - H.264 на лету для Ывак Connect: экран телефону и экран телефона сюда. Без файла.
#pragma once
#include "../types.h"
#include "../ui/core.hpp"

namespace yvak::media {
class LiveEncoder {
public:
    LiveEncoder() = default;
    ~LiveEncoder() { close(); }
    LiveEncoder(const LiveEncoder&) = delete;
    LiveEncoder& operator=(const LiveEncoder&) = delete;
    bool open(int w, int h, int fps, int bitrate);
    void close();
    // Кадр с шагом step. Поток Annex B, живёт до следующего вызова. 0 - кадр пропущен, -1 - ошибка.
    int frame(const ui::Surface& s, int step, u64 ms, const u8*& out);
    void forceKey() { key_ = true; }
    void setBitrate(int bits);
    int width() const { return w_; }
    int height() const { return h_; }
private:
    void* enc_ = nullptr;
    u8 *yuv_ = nullptr, *out_ = nullptr;
    u32 cap_ = 0;
    int w_ = 0, h_ = 0;
    bool key_ = false;
};

class LiveDecoder {
public:
    LiveDecoder() = default;
    ~LiveDecoder() { close(); }
    LiveDecoder(const LiveDecoder&) = delete;
    LiveDecoder& operator=(const LiveDecoder&) = delete;
    bool open();
    void close();
    bool frame(const u8* data, int len, ui::Surface& out);   // true - в out новый кадр
private:
    void* dec_ = nullptr;
};
}
