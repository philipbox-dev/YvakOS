// ЫвакЛейер - распаковка для плеера: заголовок, пачки, перемотка, оба слоя, теги.
#include "ylayer.hpp"
#include "media.hpp"
#include "../lib/new.hpp"
#include "../lib/string.h"
#include "../mem/heap.hpp"

namespace yvak::media {
using namespace yvak;
using namespace yl;
namespace {
struct Header {
    u32 rate = 0, groups = 0;
    int channels = 0;
    bool exact = false;
    u64 total = 0, body = 0, index = 0;
    bool read(Source* s) {
        u8 h[HEADER];
        if (s->size() < HEADER || s->readAt(0, h, HEADER) != HEADER || memcmp(h, MAGIC, 4)) return false;
        if (h[4] != VERSION || get32(h + 40) != crc32(h, 40)) return false;
        channels = h[5]; exact = h[6] & F_EXACT; rate = get32(h + 8); groups = get32(h + 12);
        total = get64(h + 16); body = get64(h + 24); index = get64(h + 32);
        return channels >= 1 && channels <= MAX_CH && rate >= MIN_RATE && rate <= MAX_RATE && groups && body >= HEADER && body <= index &&
               index <= s->size() && groups <= (s->size() - index) / 4 && total && total <= (u64)groups * GROUP * FRAME;
    }
};

class YLayer : public Decoder {
public:
    explicit YLayer(Source* s) : src_(s) {}
    ~YLayer() override { heap::kfree(at_); heap::kfree(data_); }

    bool init() {
        if (!h_.read(src_)) return false;
        at_ = static_cast<u64*>(heap::kmalloc(((u64)h_.groups + 1) * 8));
        u8* raw = static_cast<u8*>(heap::kmalloc((u64)h_.groups * 4));
        bool ok = at_ && raw && src_->readAt(h_.index, raw, (u64)h_.groups * 4) == (i64)h_.groups * 4;
        if (ok) at_[0] = h_.body;
        for (u32 g = 0; ok && g < h_.groups; ++g) {
            const u32 n = get32(raw + g * 4);
            ok = n >= GROUP_HEADER && n <= 2 * GROUP_BYTES_MAX + GROUP_HEADER && n <= h_.index - at_[g];
            at_[g + 1] = at_[g] + n;
        }
        heap::kfree(raw);
        if (!ok) return false;
        frames_ = (h_.total + FRAME - 1) / FRAME;
        if ((frames_ + GROUP - 1) / GROUP != h_.groups) return false;
        rate = h_.rate; channels = h_.channels; totalFrames = h_.total;
        kbps = (u32)((h_.index - h_.body) * 8 * rate / (h_.total * 1000));
        format = h_.exact ? "ЫвакЛейер без потерь" : "ЫвакЛейер";
        core_.open(rate, channels);
        return true;
    }

    int decode(i16* out, int max) override {
        int done = 0;
        while (done < max) {
            if (have_ == used_ && !next()) break;
            int n = have_ - used_;
            if (n > max - done) n = max - done;
            for (int i = 0; i < n; ++i) {
                const i16* p = pcm_ + (used_ + i) * channels;
                out[(done + i) * 2] = p[0]; out[(done + i) * 2 + 1] = p[channels - 1];
            }
            used_ += n; done += n;
        }
        return done;
    }

    bool seek(u64 to) override {
        if (to > totalFrames) to = totalFrames;
        const u64 frame = to / FRAME;
        have_ = used_ = 0;
        // Кадру нужен сосед слева, поэтому первый в пачке начинаем с прошлой.
        read_ = frame ? (frame - 1) / GROUP * GROUP : 0;
        wanted_ = frame; skip_ = (int)(to % FRAME);
        core_.reset(read_ > 0);
        broken_ = 0;
        ended_ = false;
        return true;
    }

private:
    Source* src_;
    Header h_;
    u64* at_ = nullptr;                              // начала пачек
    u8* data_ = nullptr;
    u32 cap_ = 0;
    u64 frames_ = 0, read_ = 0, wanted_ = 0;              // всего, прочитать, с какого играть
    int skip_ = 0, have_ = 0, used_ = 0;
    int broken_ = 0;                                 // сколько ещё кадров молчать
    bool good_ = false, fine_ = false, ended_ = false;
    Core core_;
    Exact exact_;
    Parser residue_;
    i16 pcm_[FRAME * MAX_CH];

    void load(u64 g) {
        good_ = fine_ = false;
        const u32 whole = (u32)(at_[g + 1] - at_[g]);
        if (whole > cap_) { heap::kfree(data_); data_ = static_cast<u8*>(heap::kmalloc(whole)); cap_ = data_ ? whole : 0; }
        if (!data_ || src_->readAt(at_[g], data_, whole) != (i64)whole) return;
        const u32 n = get32(data_), m = get32(data_ + 4);
        if (n > whole - GROUP_HEADER || m != whole - GROUP_HEADER - n || get32(data_ + 8) != crc32(data_ + GROUP_HEADER, n)) return;
        good_ = true;
        core_.group(data_ + GROUP_HEADER, n);
        fine_ = h_.exact && m;
        if (fine_) { exact_.reset(); residue_.begin(data_ + GROUP_HEADER + n, m); }
    }

    // Следующий кадр звука в pcm_. Чтение кадра отдаёт предыдущий, конец файла - последний.
    bool next() {
        while (!ended_) {
            u64 mine;
            if (read_ < frames_) {
                if (read_ % GROUP == 0) load(read_ / GROUP);
                if (good_) core_.frame(pcm_);
                else core_.reset(true);
                mine = read_++;
                if (!mine) continue;
                --mine;
            } else { if (good_) core_.tail(pcm_); mine = frames_ - 1; ended_ = true; }
            const u64 begin = mine * FRAME;
            const int n = totalFrames - begin < FRAME ? (int)(totalFrames - begin) : FRAME;
            if (fine_) for (int i = 0; i < n * channels; ++i) pcm_[i] = sat16((i64)pcm_[i] + exact_.code(residue_, i % channels, 0));
            // Испорченная пачка звучит тишиной, и оба кадра на стыке с ней тоже: им не хватает соседа.
            if (!good_) broken_ = 2;
            if (broken_) memset(pcm_, 0, sizeof pcm_);
            if (good_ && broken_) --broken_;
            if (mine < wanted_) continue;
            used_ = mine == wanted_ ? skip_ : 0;
            have_ = n;
            if (used_ < have_) return true;
        }
        have_ = used_ = 0;
        return false;
    }
};
}

Decoder* openYLayer(Source* s) {
    YLayer* d = new YLayer(s);
    if (d && d->init()) return d;
    delete d;
    return nullptr;
}

// Теги лежат между заголовком и первой пачкой: вид, длина, данные.
bool readYLayerTags(Source* s, Tags& t, bool wantCover) {
    Header h;
    if (!h.read(s)) return false;
    t.durationMs = h.total * 1000 / h.rate;
    auto text = [&](u64 at, u32 n, char* to, u32 cap) {
        if (n >= cap) n = cap - 1;
        while (n && s->readAt(at, to, n) != (i64)n) n = 0;
        while (n && ((u8)to[n - 1] & 0xC0) == 0x80 && n == cap - 1) --n;            // не рвём букву пополам
        to[n] = 0;
    };
    for (u64 at = HEADER; at + 8 <= h.body;) {
        u8 k[8];
        if (s->readAt(at, k, 8) != 8) break;
        const u32 n = get32(k + 4);
        at += 8;
        if (n > h.body - at) break;
        if (k[0] == 1) text(at, n, t.title, sizeof t.title);
        else if (k[0] == 2) text(at, n, t.artist, sizeof t.artist);
        else if (k[0] == 3) text(at, n, t.album, sizeof t.album);
        else if (k[0] == 4) text(at, n, t.genre, sizeof t.genre);
        else if (k[0] == 5 && n == 8) { u8 v[8]; if (s->readAt(at, v, 8) == 8) { t.track = (int)get32(v); t.year = (int)get32(v + 4); } }
        else if (k[0] == 6 && wantCover && !t.cover && n && n <= 16u << 20) {
            t.cover = static_cast<u8*>(heap::kmalloc(n));
            if (t.cover && s->readAt(at, t.cover, n) == (i64)n) t.coverLen = n;
            else { heap::kfree(t.cover); t.cover = nullptr; }
        }
        at += n;
    }
    return true;
}
}
