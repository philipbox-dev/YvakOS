// ЫвакОС - общее для мультимедиа: буферное чтение, выбор декодера, источник-файл.
#include "media.hpp"
#include "../mem/heap.hpp"
#include "../fs/ramfs.hpp"
#include "../lib/string.h"
#include "../lib/new.hpp"

namespace yvak::media {
using namespace yvak;

constexpr u64 BUF = 128 * 1024;

Reader::Reader(Source* s) : src_(s) {
    size_ = s ? s->size() : 0;
    buf_ = static_cast<u8*>(heap::kmalloc(BUF));
}
Reader::~Reader() { if (buf_) heap::kfree(buf_); }

bool Reader::fill(u64 need) {
    if (!buf_) return false;
    if (pos_ >= bufStart_ && pos_ + need <= bufStart_ + bufLen_) return true;
    bufStart_ = pos_;
    u64 want = BUF;
    if (bufStart_ + want > size_) want = size_ - bufStart_;
    i64 r = want ? src_->readAt(bufStart_, buf_, want) : 0;
    bufLen_ = r > 0 ? (u64)r : 0;
    return pos_ + need <= bufStart_ + bufLen_;
}

u64 Reader::read(void* dst, u64 n) {
    u8* d = static_cast<u8*>(dst);
    u64 done = 0;
    while (done < n && pos_ < size_) {
        if (!fill(1)) break;
        u64 avail = bufStart_ + bufLen_ - pos_;
        u64 k = n - done < avail ? n - done : avail;
        memcpy(d + done, buf_ + (pos_ - bufStart_), k);
        done += k; pos_ += k;
    }
    return done;
}

bool Reader::skip(u64 n) { pos_ += n; if (pos_ > size_) { pos_ = size_; return false; } return true; }
void Reader::seek(u64 p) { pos_ = p > size_ ? size_ : p; }
int Reader::byte() { if (pos_ >= size_ || !fill(1)) return -1; return buf_[pos_++ - bufStart_]; }
const u8* Reader::peek(u64 n) {
    if (n > BUF || pos_ + n > size_) return nullptr;
    if (!fill(n)) return nullptr;
    return buf_ + (pos_ - bufStart_);
}

Decoder* openMp3(Source* s);
Decoder* openFlac(Source* s);
Decoder* openWav(Source* s);
Decoder* openYkw(Source* s);
Decoder* openM4a(Source* s);
Decoder* openOgg(Source* s);
Decoder* openMidi(Source* s);
Decoder* openYLayer(Source* s);

namespace {
bool endsWithCi(const char* s, const char* ext) {
    int n = (int)strlen(s), m = (int)strlen(ext);
    if (m > n) return false;
    for (int i = 0; i < m; ++i) {
        char a = s[n - m + i], b = ext[i];
        if (a >= 'A' && a <= 'Z') a = (char)(a + 32);
        if (a != b) return false;
    }
    return true;
}
}

bool isAudioName(const char* n) {
    return n && (endsWithCi(n, ".mp3") || endsWithCi(n, ".flac") || endsWithCi(n, ".wav") ||
                 endsWithCi(n, ".ykw") || endsWithCi(n, ".ykl") || endsWithCi(n, ".m4a") || endsWithCi(n, ".m4b") ||
                 endsWithCi(n, ".aac") || endsWithCi(n, ".mp4") ||
                 endsWithCi(n, ".opus") || endsWithCi(n, ".ogg") || endsWithCi(n, ".oga") ||
                 endsWithCi(n, ".mid") || endsWithCi(n, ".midi") || endsWithCi(n, ".kar"));
}

Decoder* open(Source* src, const char* name) {
    if (!src || src->size() < 16) return nullptr;
    u8 h[16];
    if (src->readAt(0, h, 16) != 16) return nullptr;
    if (!memcmp(h, "fLaC", 4)) return openFlac(src);
    if (!memcmp(h, "MThd", 4)) return openMidi(src);
    if (!memcmp(h, "OggS", 4)) return openOgg(src);
    if (!memcmp(h, "YKW1", 4)) return openYkw(src);
    if (!memcmp(h, "YLYR", 4)) return openYLayer(src);
    if (!memcmp(h, "RIFF", 4) && !memcmp(h + 8, "WAVE", 4)) return openWav(src);
    if (!memcmp(h, "ID3", 3) || (h[0] == 0xFF && (h[1] & 0xE0) == 0xE0)) return openMp3(src);

    // В MP4 звук лежит за заголовком, по первым байтам его не узнать.
    if (!memcmp(h + 4, "ftyp", 4)) return openM4a(src);

    if (name && (endsWithCi(name, ".m4a") || endsWithCi(name, ".m4b") ||
                 endsWithCi(name, ".aac") || endsWithCi(name, ".mp4"))) return openM4a(src);
    if (name && endsWithCi(name, ".flac")) return openFlac(src);
    if (name && endsWithCi(name, ".mp3")) return openMp3(src);
    return nullptr;
}

namespace fsrc {
class NodeSource : public Source {
public:
    fs::Node* n;
    explicit NodeSource(fs::Node* x) : n(x) {}
    i64 readAt(u64 off, void* buf, u64 len) override { return fs::readAt(n, off, buf, len); }
    u64 size() override { return fs::sizeOf(n); }
};
Source* openNode(void* node) { return node ? new NodeSource(static_cast<fs::Node*>(node)) : nullptr; }
}
}
