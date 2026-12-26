// ЫвакОС - мультимедиа: источники данных, декодеры звука, теги.

#pragma once
#include "../types.h"

namespace yvak::media {
class Source {
public:
    virtual ~Source() {}
    virtual yvak::i64 readAt(yvak::u64 off, void* buf, yvak::u64 len) = 0;
    virtual yvak::u64 size() = 0;
};

class Reader {
public:
    explicit Reader(Source* s);
    ~Reader();
    yvak::u64 read(void* dst, yvak::u64 n);
    bool skip(yvak::u64 n);
    void seek(yvak::u64 pos);
    yvak::u64 tell() const { return pos_; }
    yvak::u64 size() const { return size_; }
    bool eof() const { return pos_ >= size_; }
    int  byte();

    const yvak::u8* peek(yvak::u64 n);
private:
    Source* src_;
    yvak::u64 pos_ = 0, size_ = 0;
    yvak::u8* buf_ = nullptr;
    yvak::u64 bufStart_ = 0, bufLen_ = 0;
    bool fill(yvak::u64 need);
};

class Decoder {
public:
    virtual ~Decoder() {}
    yvak::u32 rate = 0;
    int channels = 0;
    yvak::u64 totalFrames = 0;
    yvak::u32 kbps = 0;
    const char* format = "";

    virtual int decode(yvak::i16* out, int max) = 0;

    virtual bool seek(yvak::u64 frame) = 0;
};

Decoder* open(Source* src, const char* name);
bool isAudioName(const char* name);

struct Tags {
    char title[192];
    char artist[192];
    char album[192];
    char genre[64];
    int  track;
    int  year;
    yvak::u8* cover;
    yvak::u64 coverLen;
    yvak::u64 durationMs;
};

bool readTags(Source* src, const char* name, Tags& out, bool wantCover);

namespace fsrc { Source* openNode(void* fsNode); }
}
