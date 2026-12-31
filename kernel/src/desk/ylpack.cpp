// ЫвакОС - упаковка звука в ЫвакЛейер (см. ylpack.hpp).
#include "ylpack.hpp"
#include "fileutil.hpp"
#include "../fs/ramfs.hpp"
#include "../fs/writeback.hpp"
#include "../lib/mutex.hpp"
#include "../lib/string.h"
#include "../mem/heap.hpp"

namespace yvak::desk {
namespace {
// Файл ищется заново при каждом чтении: удалили посреди работы - получим отказ, а не чужую память.
class PathSource : public media::Source {
public:
    explicit PathSource(const char* p) : path_(p) { MutexGuard g(fs::treeLock()); fs::Node* f = node(); size_ = f ? fs::sizeOf(f) : 0; }
    i64 readAt(u64 off, void* buf, u64 n) override { MutexGuard g(fs::treeLock()); fs::Node* f = node(); return f ? fs::readAt(f, off, buf, n) : -1; }
    u64 size() override { return size_; }
private:
    const char* path_;
    u64 size_ = 0;
    fs::Node* node() { fs::Node* f = fs::lookup(path_, nullptr); return f && !f->isDir ? f : nullptr; }
};
}

ChunkSink::~ChunkSink() { for (u8* p : part_) if (p) heap::kfree(p); }

bool ChunkSink::write(const void* data, u64 n) {
    const u8* d = static_cast<const u8*>(data);
    while (n) {
        const u64 i = size_ / CHUNK, at = size_ % CHUNK, k = n < CHUNK - at ? n : CHUNK - at;
        if (i >= (u64)CHUNKS) return false;
        if (!part_[i] && !(part_[i] = static_cast<u8*>(heap::kmalloc(CHUNK)))) return false;
        memcpy(part_[i] + at, d, k);
        size_ += k; d += k; n -= k;
    }
    return true;
}
bool ChunkSink::patch(u64 at, const void* data, u64 n) {
    if (at + n > size_ || at / CHUNK != (at + n - 1) / CHUNK) return false;
    memcpy(part_[at / CHUNK] + at % CHUNK, data, n);
    return true;
}

bool ChunkSink::save(const char* folder, const char* base, const char* ext, char* name, int cap) {
    fs::BigWrite b;
    bool big;
    {
        MutexGuard g(fs::treeLock());
        fs::Node* d = fs::lookup(folder, nullptr);
        if (!d || !fs::canCreateIn(d, fs::UID_USER)) return false;
        fs::uniqueName(d, base, ext, name, cap);
        fs::Node* f = fs::createFile(d, name);
        if (!f) return false;
        big = size_ > 1u << 20 && fs::bigBegin(f, size_, b);
        if (!big) {
            for (u64 off = 0; off < size_; off += CHUNK)
                if (!fs::writeAt(f, off, reinterpret_cast<const char*>(part_[off / CHUNK]), size_ - off < CHUNK ? size_ - off : CHUNK)) { fs::remove(f); return false; }
            return true;
        }
    }
    bool ok = true;
    for (u64 off = 0; ok && off < size_; off += CHUNK) ok = fs::bigPart(b, off, part_[off / CHUNK], size_ - off < CHUNK ? size_ - off : CHUNK);
    MutexGuard g(fs::treeLock());
    fs::Node* d = fs::lookup(folder, nullptr);
    fs::Node* f = d ? fs::find(d, name) : nullptr;
    if (ok && f && fs::bigCommit(f, b)) return true;
    fs::bigAbort(b);
    if (f) fs::remove(f);
    return false;
}

void PackJob::run() { work(); }

void PackJob::work() {
    PathSource src(path);
    before = src.size();
    if (!before) { error = "Файл не читается"; return; }
    media::Decoder* d = media::open(&src, path);
    if (!d) { error = "Такой звук не распаковать"; return; }
    ChunkSink* out = new ChunkSink();
    media::yl::Encoder* e = new media::yl::Encoder();
    const bool layered = !memcmp(d->format, "ЫвакЛейер", sizeof("ЫвакЛейер") - 1);
    bool done = false;
    if (!out || !e) error = "Не хватило памяти";
    else if (layered && !exact) {
        // Точный файл уже хранит лёгкий внутри: второй слой просто снимается.
        done = media::yl::dropExact(&src, out);
        if (!done) error = "Файл испорчен";
        else if (out->size() + 1024 > before) { done = false; error = "Второго слоя тут и нет"; }
    } else if (layered) error = "Уже ЫвакЛейер";
    else {
        media::Tags tags;
        media::readTags(&src, nullptr, tags, true);      // без имени: иначе названием станет имя файла
        constexpr int PIECE = 4096;
        i16* pcm = static_cast<i16*>(heap::kmalloc(PIECE * 4));
        done = pcm && e->begin(out, d->rate, d->channels == 1 ? 1 : 2, quality, exact, &tags);
        u64 at = 0;
        while (done && !stop) {
            const int n = d->decode(pcm, PIECE);
            if (n <= 0) break;
            done = e->feed(pcm, n);
            at += (u64)n;
            if (d->totalFrames) { const u64 p = at * 98 / d->totalFrames; percent = p > 98 ? 98 : (int)p; }
        }
        done = done && !stop && e->finish();
        if (stop) error = "Остановлено";
        else if (!done) error = *e->error() ? e->error() : "Не хватило памяти";
        heap::kfree(pcm);
        heap::kfree(tags.cover);
    }
    delete d;
    if (done && !stop) {
        char folder[YL_PATH], base[200];
        int slash = 0, dot = 0;
        for (int i = 0; path[i]; ++i) { if (path[i] == '/') { slash = i; dot = 0; } else if (path[i] == '.') dot = i; }
        const int len = dot > slash + 1 ? dot : (int)strlen(path);
        memcpy(folder, path, (usize)slash); folder[slash] = 0;
        if (!slash) { folder[0] = '/'; folder[1] = 0; }
        int n = len - slash - 1;
        if (n > (int)sizeof(base) - 1) { n = sizeof(base) - 1; while (n && ((u8)path[slash + 1 + n] & 0xC0) == 0x80) --n; }
        memcpy(base, path + slash + 1, (usize)n); base[n] = 0;
        after = out->size();
        ok = out->save(folder, base, ".ykl", result, sizeof result);
        if (!ok) error = "Файл не записался: нет места или прав";
    }
    percent = 100;
    delete e;
    delete out;
}
}
