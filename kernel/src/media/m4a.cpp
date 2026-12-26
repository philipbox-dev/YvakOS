// ЫвакОС - звук из контейнера MP4: AAC и Opus (.m4a, .aac, .mp4 без картинки).
// Чужие: third_party/minimp4, third_party/fdk-aac, third_party/opus.

#include "media.hpp"
#include "opusenc.hpp"
#include "../lib/new.hpp"
#include "../lib/klog.hpp"
#include <stddef.h>
#include "../lib/string.h"
#include "minimp4.h"
#include "aacdecoder_lib.h"
#include "opus.h"

namespace yvak::media {
namespace {
constexpr u64 WIN = 64 * 1024;
constexpr int MAX_BLOCK = 2048;     // сколько отсчётов отдаёт один кадр AAC
constexpr int OPUS_BLOCK = 5760;    // 120 мс при 48 кГц

struct Window {
    Source* src = nullptr;
    u8* buf = nullptr;
    u64 base = 0, len = 0;

    ~Window() { delete[] buf; }

    i64 read(u64 off, void* dst, u64 n) {
        if (n > WIN / 2) return src->readAt(off, dst, n);
        if (!buf) {
            buf = new u8[WIN];
            if (!buf) return src->readAt(off, dst, n);
        }
        if (off < base || off + n > base + len) {
            i64 got = src->readAt(off, buf, WIN);
            if (got <= 0) return got;
            base = off;
            len = (u64)got;
            if (n > len) n = len;
        }
        memcpy(dst, buf + (off - base), n);
        return (i64)n;
    }
};

int readCb(int64_t off, void* buf, size_t size, void* token) {
    Window* w = static_cast<Window*>(token);
    i64 got = w->read((u64)off, buf, size);
    return got == (i64)size ? 0 : 1;
}

class M4a : public Decoder {
public:
    explicit M4a(Source* s) : src_(s) { win_.src = s; }

    ~M4a() override {
        if (aac_) aacDecoder_Close(aac_);
        { Guard og(opusLock()); if (opus_) opus_decoder_destroy(opus_); }
        if (opened_) MP4D_close(&mp4_);
        delete[] pend_;
        delete[] buf_;
        delete src_;
    }

    bool init() {
        if (!MP4D_open(&mp4_, readCb, &win_, (int64_t)src_->size())) return false;
        opened_ = true;

        bool found = false;
        for (unsigned i = 0; i < mp4_.track_count; ++i) {
            MP4D_track_t& t = mp4_.track[i];
            if (t.handler_type != MP4D_HANDLER_TYPE_SOUN) continue;
            if (t.object_type_indication != MP4_OBJECT_TYPE_AUDIO_ISO_IEC_14496_3 &&
                t.object_type_indication != MP4_OBJECT_TYPE_AUDIO_OPUS) continue;
            track_ = i;
            found = true;
            break;
        }
        if (!found) return false;

        MP4D_track_t& at = mp4_.track[track_];
        if (!at.dsi || !at.dsi_bytes) return false;
        scale_ = at.timescale ? at.timescale : 48000;

        if (at.object_type_indication == MP4_OBJECT_TYPE_AUDIO_OPUS) {
            int ch = at.dsi_bytes > 1 ? at.dsi[1] : 2;
            if (ch < 1) ch = 1;
            if (ch > 2) ch = 2;
            preskip_ = at.dsi_bytes > 3 ? (at.dsi[2] << 8 | at.dsi[3]) : 0;
            int err = 0;
            { Guard og(opusLock()); opus_ = opus_decoder_create(48000, ch, &err); }
            if (!opus_ || err != OPUS_OK) { opus_ = nullptr; return false; }
            rate = 48000;
            channels = ch;
            format = "Opus";
        } else {
            aac_ = aacDecoder_Open(TT_MP4_RAW, 1);
            if (!aac_) return false;
            UCHAR* conf[1] = { at.dsi };
            UINT confLen[1] = { at.dsi_bytes };
            if (aacDecoder_ConfigRaw(aac_, conf, confLen) != AAC_DEC_OK) return false;
            rate = at.SampleDescription.audio.samplerate_hz;
            channels = (int)at.SampleDescription.audio.channelcount;
            format = "AAC";
        }
        if (!rate) rate = 48000;
        if (channels < 1) channels = 1;
        if (channels > 2) channels = 2;

        pend_ = new i16[(u64)(OPUS_BLOCK > MAX_BLOCK ? OPUS_BLOCK : MAX_BLOCK) * 2];
        if (!pend_) return false;

        u64 dur = (u64)at.duration_lo;
        totalFrames = dur * rate / scale_;
        if (src_->size() && totalFrames)
            kbps = (u32)(src_->size() * 8 * rate / (totalFrames * 1000));

        // У AAC с SBR частота на выходе вдвое выше, чем в заголовке дорожки:
        // узнаём настоящую, развернув первый кадр.
        if (aac_ && fillPending() && rateOut_ && rateOut_ != rate) {
            totalFrames = totalFrames * rateOut_ / rate;
            rate = rateOut_;
        }
        klog::f("m4a: %s %u Гц, каналов %d, отсчётов %u\n", format, rate, channels, (unsigned)totalFrames);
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
        return done;
    }

    bool seek(u64 frame) override {
        MP4D_track_t& at = mp4_.track[track_];
        u64 want = rate ? frame * scale_ / rate : 0;
        unsigned lo = 0;
        for (unsigned i = 0; i < at.sample_count; ++i) {
            unsigned b = 0, t = 0, d = 0;
            MP4D_frame_offset(&mp4_, track_, i, &b, &t, &d);
            if ((u64)t > want) break;
            lo = i;
        }
        next_ = lo;
        pendPos_ = pendLeft_ = 0;
        if (aac_) {
            // Декодер держит внутри себя хвост прошлого кадра, его надо сбросить.
            aacDecoder_SetParam(aac_, AAC_TPDEC_CLEAR_BUFFER, 1);
        } else if (opus_) {
            { Guard og(opusLock()); opus_decoder_ctl(opus_, OPUS_RESET_STATE); }
        }
        return true;
    }

private:
    bool fillPending() {
        MP4D_track_t& at = mp4_.track[track_];
        for (int guard = 0; guard < 8; ++guard) {
            if (next_ >= at.sample_count) return false;
            unsigned bytes = 0, ts = 0, dur = 0;
            MP4D_file_offset_t off = MP4D_frame_offset(&mp4_, track_, next_, &bytes, &ts, &dur);
            ++next_;
            if (!bytes) continue;
            if (bytes > bufCap_) {
                delete[] buf_;
                bufCap_ = bytes + 4096;
                buf_ = new u8[bufCap_];
                if (!buf_) { bufCap_ = 0; return false; }
            }
            if (src_->readAt((u64)off, buf_, bytes) != (i64)bytes) return false;
            int got = opus_ ? decodeOpus(bytes) : decodeAac(bytes);
            if (got > 0) { pendPos_ = 0; pendLeft_ = got; return true; }
        }
        return false;
    }

    int decodeAac(unsigned bytes) {
        INT_PCM pcm[MAX_BLOCK * 8 + 16];
        UCHAR* in[1] = { buf_ };
        UINT inLen[1] = { bytes };
        UINT valid = bytes;
        if (aacDecoder_Fill(aac_, in, inLen, &valid) != AAC_DEC_OK) return 0;
        if (aacDecoder_DecodeFrame(aac_, pcm, (INT)(sizeof(pcm) / sizeof(pcm[0])), 0) != AAC_DEC_OK) return 0;
        CStreamInfo* si = aacDecoder_GetStreamInfo(aac_);
        if (!si || si->frameSize <= 0) return 0;
        rateOut_ = (u32)si->sampleRate;
        int n = si->frameSize;
        int ch = si->numChannels > 0 ? si->numChannels : 1;
        if (n > MAX_BLOCK) n = MAX_BLOCK;
        for (int i = 0; i < n; ++i) {
            i16 l = (i16)pcm[(u64)i * ch];
            pend_[i * 2] = l;
            pend_[i * 2 + 1] = ch > 1 ? (i16)pcm[(u64)i * ch + 1] : l;
        }
        return n;
    }

    int decodeOpus(unsigned bytes) {
        INT_PCM pcm[OPUS_BLOCK * 2 + 16];
        int n;
        { Guard og(opusLock()); n = opus_decode(opus_, buf_, (opus_int32)bytes, pcm, OPUS_BLOCK, 0); }
        if (n <= 0) return 0;
        int ch = opus_packet_get_nb_channels(buf_) > 1 ? 2 : 1;
        int skip = preskip_ > n ? n : preskip_;
        preskip_ -= skip;
        n -= skip;
        if (n <= 0) return 0;
        if (n > OPUS_BLOCK) n = OPUS_BLOCK;
        for (int i = 0; i < n; ++i) {
            i16 l = (i16)pcm[(u64)(i + skip) * ch];
            pend_[i * 2] = l;
            pend_[i * 2 + 1] = ch > 1 ? (i16)pcm[(u64)(i + skip) * ch + 1] : l;
        }
        return n;
    }

    Source* src_ = nullptr;
    Window win_;
    MP4D_demux_t mp4_{};
    bool opened_ = false;
    HANDLE_AACDECODER aac_ = nullptr;
    OpusDecoder* opus_ = nullptr;
    unsigned track_ = 0, next_ = 0, scale_ = 48000;
    int preskip_ = 0;
    u32 rateOut_ = 0;
    u8* buf_ = nullptr;
    u64 bufCap_ = 0;
    i16* pend_ = nullptr;
    int pendPos_ = 0, pendLeft_ = 0;
};
}

Decoder* openM4a(Source* src) {
    M4a* d = new M4a(src);
    if (!d) { delete src; return nullptr; }
    if (!d->init()) { delete d; return nullptr; }
    return d;
}
}
