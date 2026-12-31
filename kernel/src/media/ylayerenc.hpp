// ЫвакЛейер - упаковщик. Звук подаётся кусками, готовые пачки уходят в приёмник.
#pragma once
#include "ylayer.hpp"
#include "media.hpp"

namespace yvak::media::yl {
class Sink {
public:
    virtual ~Sink() {}
    virtual bool write(const void* data, u64 n) = 0;            // дописать в конец
    virtual bool patch(u64 at, const void* data, u64 n) = 0;    // переписать начало
};

constexpr int QUALITY_MIN = 1, QUALITY_MAX = 10, QUALITY_VOICE = 3, QUALITY_USUAL = 6, QUALITY_HIGH = 8;

class Encoder {
public:
    ~Encoder();
    // exact - со вторым слоем: распаковывается бит в бит. tags и обложка могут быть пустыми.
    bool begin(Sink* sink, u32 rate, int channels, int quality, bool exact, const Tags* tags);
    bool feed(const i16* stereo, int frames);       // всегда пары, как отдаёт Decoder; при одном канале берётся левый
    bool finish();
    u64 bytes() const { return written_; }
    u64 exactBytes() const { return exactBytes_; }
    const char* error() const { return error_; }
private:
    static constexpr int AHEAD = 4;                 // кадров в окне: прошлый, нынешний, следующий и ещё один
    struct Work;
    Work* w_ = nullptr;
    Sink* sink_ = nullptr;
    u32 rate_ = 0;
    int ch_ = 0, quality_ = 0, fill_ = 0, inGroup_ = 0, groups_ = 0, groupCap_ = 0;
    bool exact_ = false;
    u64 total_ = 0, pushed_ = 0, coded_ = 0, written_ = 0, exactBytes_ = 0;
    u32* index_ = nullptr;
    const char* error_ = "";

    bool put(const void* data, u64 n);
    bool fail(const char* why) { error_ = why; return false; }
    bool push();                                    // набрался кадр
    void decide(int slot);
    void encodeFrame();
    bool closeGroup(bool last);
};

// Копия файла без второго слоя: звук чуть меньше точный, файл в несколько раз легче.
bool dropExact(Source* from, Sink* to);
}
