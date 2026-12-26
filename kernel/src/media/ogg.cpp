// ЫвакОС - звук Opus в контейнере Ogg (.opus, .ogg). Чужой: third_party/opus.

#include "media.hpp"
#include "opusenc.hpp"
#include "../lib/new.hpp"
#include "../lib/klog.hpp"
#include "../lib/string.h"
#include "opus.h"

namespace yvak::media {
namespace {
constexpr int MAX_SEG = 255;
constexpr int BLOCK = 5760;          // 120 мс при 48 кГц
constexpr u64 PKT_CAP = 64 * 1024;

inline u32 rd32le(const u8* p) { return p[0] | (p[1] << 8) | ((u32)p[2] << 16) | ((u32)p[3] << 24); }
inline u64 rd64le(const u8* p) { return (u64)rd32le(p) | ((u64)rd32le(p + 4) << 32); }

// Одна страница Ogg: заголовок 27 байт, таблица длин, дальше сами отрезки.
struct Page {
    u64 granule = 0;
    u32 serial = 0;
    u8  flags = 0;
    int nseg = 0;
    u8  seg[MAX_SEG];
    u64 bodyAt = 0, bodyLen = 0, next = 0;
};

class OggOpus : public Decoder {
public:
    explicit OggOpus(Source* s) : src_(s) {}

    ~OggOpus() override {
        { Guard og(opusLock()); if (dec_) opus_decoder_destroy(dec_); }
        delete[] pkt_;
        delete[] pend_;
        delete src_;
    }

    bool init() {
        pkt_ = new u8[PKT_CAP];
        pend_ = new i16[BLOCK * 2];
        if (!pkt_ || !pend_) return false;

        Page p;
        if (!readPage(0, p)) return false;
        serial_ = p.serial;
        u64 len = 0;
        if (!readPacket(p, 0, len) || len < 19 || memcmp(pkt_, "OpusHead", 8)) return false;
        int ch = pkt_[9];
        if (ch < 1) ch = 1;
        if (ch > 2) ch = 2;
        preskip_ = pkt_[10] | (pkt_[11] << 8);
        int err = 0;
        { Guard og(opusLock()); dec_ = opus_decoder_create(48000, ch, &err); }
        if (!dec_ || err != OPUS_OK) { dec_ = nullptr; return false; }

        rate = 48000;
        channels = ch;
        format = "Opus";
        dataAt_ = p.next;
        // Вторая страница - теги, её пропускаем целиком.
        Page t;
        if (readPage(dataAt_, t) && t.serial == serial_) dataAt_ = t.next;

        totalFrames = lastGranule();
        if (totalFrames > (u64)preskip_) totalFrames -= (u64)preskip_;
        if (src_->size() && totalFrames)
            kbps = (u32)(src_->size() * 8 * 48000 / (totalFrames * 1000));
        klog::f("ogg: Opus 48000 Гц, каналов %d, отсчётов %u\n", channels, (unsigned)totalFrames);
        rewind();
        return true;
    }

    int decode(i16* out, int max) override {
        int done = 0;
        while (done < max) {
            if (!pendLeft_ && !fillPending()) break;
            int n = pendLeft_ < max - done ? pendLeft_ : max - done;
            memcpy(out + (u64)done * 2, pend_ + (u64)pendPos_ * 2, (u64)n * 2 * sizeof(i16));
            pendPos_ += n;
            pendLeft_ -= n;
            done += n;
        }
        pos_ += (u64)done;
        return done;
    }

    bool seek(u64 frame) override {
        if (!frame) { rewind(); return true; }
        // Страницы ищем половинным делением по файлу: в каждой записано,
        // сколько отсчётов отыграно к её концу.
        u64 want = frame + (u64)preskip_;
        u64 lo = dataAt_, hi = src_->size();
        u64 best = dataAt_;
        for (int step = 0; step < 40 && lo + 4096 < hi; ++step) {
            u64 mid = lo + (hi - lo) / 2;
            u64 at = findPage(mid);
            if (!at || at >= hi) { hi = mid; continue; }
            Page p;
            if (!readPage(at, p) || p.serial != serial_) { hi = mid; continue; }
            if (p.granule <= want) { best = at; lo = at + 1; } else hi = mid;
        }
        if (!readPage(best, page_)) return false;
        pageAt_ = best;
        segNext_ = 0;
        pendPos_ = pendLeft_ = 0;
        { Guard og(opusLock()); opus_decoder_ctl(dec_, OPUS_RESET_STATE); }
        skip_ = 0;
        pos_ = page_.granule > (u64)preskip_ ? page_.granule - (u64)preskip_ : 0;
        if (pos_ > frame) pos_ = frame;
        return true;
    }

private:
    void rewind() {
        readPage(dataAt_, page_);
        pageAt_ = dataAt_;
        segNext_ = 0;
        pendPos_ = pendLeft_ = 0;
        skip_ = preskip_;
        pos_ = 0;
        { Guard og(opusLock()); opus_decoder_ctl(dec_, OPUS_RESET_STATE); }
    }

    bool readPage(u64 at, Page& p) {
        u8 h[27];
        if (at + 27 > src_->size()) return false;
        if (src_->readAt(at, h, 27) != 27 || memcmp(h, "OggS", 4) || h[4] != 0) return false;
        p.flags = h[5];
        p.granule = rd64le(h + 6);
        p.serial = rd32le(h + 14);
        p.nseg = h[26];
        if (p.nseg < 0 || p.nseg > MAX_SEG) return false;
        if (src_->readAt(at + 27, p.seg, (u64)p.nseg) != (i64)p.nseg) return false;
        p.bodyAt = at + 27 + (u64)p.nseg;
        p.bodyLen = 0;
        for (int i = 0; i < p.nseg; ++i) p.bodyLen += p.seg[i];
        p.next = p.bodyAt + p.bodyLen;
        return true;
    }

    // Ближайшее начало страницы не раньше from.
    u64 findPage(u64 from) {
        u8 buf[4096];
        u64 end = src_->size();
        for (u64 at = from; at < end;) {
            u64 n = end - at < sizeof(buf) ? end - at : sizeof(buf);
            if (src_->readAt(at, buf, n) != (i64)n) return 0;
            for (u64 i = 0; i + 4 <= n; ++i)
                if (!memcmp(buf + i, "OggS", 4)) return at + i;
            if (n < 4) break;
            at += n - 3;
        }
        return 0;
    }

    u64 lastGranule() {
        u64 size = src_->size();
        u64 from = size > 64 * 1024 ? size - 64 * 1024 : 0;
        u64 best = 0;
        for (u64 at = findPage(from); at && at < size;) {
            Page p;
            if (!readPage(at, p)) break;
            if (p.serial == serial_ && p.granule != (u64)-1) best = p.granule;
            u64 nxt = findPage(p.next);
            if (!nxt || nxt <= at) break;
            at = nxt;
        }
        return best;
    }

    // Собирает пакет номер idx из страницы (с продолжением на следующих).
    bool readPacket(Page& p, int idx, u64& len) {
        len = 0;
        u64 off = p.bodyAt;
        int seg = 0;
        for (int k = 0; k < idx && seg < p.nseg; ++k) {
            while (seg < p.nseg) { off += p.seg[seg]; bool last = p.seg[seg] < 255; ++seg; if (last) break; }
        }
        if (seg >= p.nseg) return false;
        while (true) {
            while (seg < p.nseg) {
                u8 n = p.seg[seg++];
                if (len + n > PKT_CAP) return false;
                if (n && src_->readAt(off, pkt_ + len, n) != (i64)n) return false;
                off += n;
                len += n;
                if (n < 255) return true;
            }
            Page nx;
            if (!readPage(p.next, nx) || nx.serial != p.serial) return len > 0;
            p = nx;
            off = p.bodyAt;
            seg = 0;
        }
    }

    bool fillPending() {
        for (int guard = 0; guard < 16; ++guard) {
            u64 len = 0;
            if (!nextPacket(len)) return false;
            if (!len) continue;
            opus_int16 pcm[BLOCK * 2 + 16];
            int n;
            { Guard og(opusLock()); n = opus_decode(dec_, pkt_, (opus_int32)len, pcm, BLOCK, 0); }
            if (n <= 0) continue;
            int ch = opus_packet_get_nb_channels(pkt_) > 1 ? 2 : 1;
            int skip = skip_ > n ? n : skip_;
            skip_ -= skip;
            n -= skip;
            if (n <= 0) continue;
            for (int i = 0; i < n; ++i) {
                i16 l = (i16)pcm[(u64)(i + skip) * ch];
                pend_[i * 2] = l;
                pend_[i * 2 + 1] = ch > 1 ? (i16)pcm[(u64)(i + skip) * ch + 1] : l;
            }
            pendPos_ = 0;
            pendLeft_ = n;
            return true;
        }
        return false;
    }

    // Следующий пакет потока: идём по отрезкам страницы, кончились - берём новую.
    bool nextPacket(u64& len) {
        len = 0;
        while (true) {
            if (segNext_ >= page_.nseg) {
                Page nx;
                if (!readPage(page_.next, nx) || nx.serial != serial_) return false;
                pageAt_ = page_.next;
                page_ = nx;
                segNext_ = 0;
                continue;
            }
            u64 off = page_.bodyAt;
            for (int i = 0; i < segNext_; ++i) off += page_.seg[i];
            while (segNext_ < page_.nseg) {
                u8 n = page_.seg[segNext_++];
                if (len + n > PKT_CAP) { len = 0; return true; }
                if (n && src_->readAt(off, pkt_ + len, n) != (i64)n) return false;
                off += n;
                len += n;
                if (n < 255) return true;
            }
            Page nx;
            if (!readPage(page_.next, nx) || nx.serial != serial_) return len > 0;
            pageAt_ = page_.next;
            page_ = nx;
            segNext_ = 0;
        }
    }

    Source* src_ = nullptr;
    OpusDecoder* dec_ = nullptr;
    u32 serial_ = 0;
    int preskip_ = 0, skip_ = 0;
    u64 dataAt_ = 0, pageAt_ = 0, pos_ = 0;
    Page page_;
    int segNext_ = 0;
    u8* pkt_ = nullptr;
    i16* pend_ = nullptr;
    int pendPos_ = 0, pendLeft_ = 0;
};
}

Decoder* openOgg(Source* src) {
    OggOpus* d = new OggOpus(src);
    if (!d) { delete src; return nullptr; }
    if (!d->init()) { delete d; return nullptr; }
    return d;
}
}
