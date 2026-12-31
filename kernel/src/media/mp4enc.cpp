// ЫвакОС - запись MP4 (см. mp4enc.hpp). Чужие: third_party/openh264, opus, minimp4.
#include "mp4enc.hpp"
#include "opusenc.hpp"
#include "../lib/klog.hpp"
#include "../lib/new.hpp"
#include "../lib/string.h"
#include "../mem/heap.hpp"
#include <stddef.h>
#include "minimp4.h"
#include "codec_api.h"
#include "opus.h"

namespace yvak::media {
using ui::Surface;

namespace {
constexpr int KEY_SEC = 3;             // опорный кадр раз в столько секунд: шаг перемотки
constexpr int SOUND_BITRATE = 128000;
constexpr u32 TICKS_PER_MS = 90;       // шкала дорожки видео 90 кГц

inline u8 luma(u32 c) { return (u8)(((66 * (c >> 16 & 255) + 129 * (c >> 8 & 255) + 25 * (c & 255) + 128) >> 8) + 16); }
}

Mp4Writer::~Mp4Writer() {
    if (enc_) {
        ISVCEncoder* e = static_cast<ISVCEncoder*>(enc_);
        e->Uninitialize();
        WelsDestroySVCEncoder(e);
    }
    if (opus_) { Guard g(opusLock()); opus_encoder_destroy(static_cast<OpusEncoder*>(opus_)); }
    if (h264_) { mp4_h26x_write_close(static_cast<mp4_h26x_writer_t*>(h264_)); heap::kfree(h264_); }
    if (mux_) MP4E_close(static_cast<MP4E_mux_t*>(mux_));
    if (yuv_) heap::kfree(yuv_);
    if (held_) heap::kfree(held_);
    if (chunks_) {
        for (u32 i = 0; i < MAX_CHUNKS; ++i) if (chunks_[i]) heap::kfree(chunks_[i]);
        heap::kfree(chunks_);
    }
}

bool Mp4Writer::put(u64 off, const void* data, u64 n) {
    const u8* p = static_cast<const u8*>(data);
    if (off + n > CHUNK * MAX_CHUNKS) { fail_ = true; return false; }
    if (off + n > size_) size_ = off + n;
    while (n) {
        u64 i = off / CHUNK, at = off % CHUNK, k = CHUNK - at < n ? CHUNK - at : n;
        if (!chunks_[i]) {
            chunks_[i] = static_cast<u8*>(heap::kmalloc(CHUNK));
            if (!chunks_[i]) { fail_ = true; return false; }
        }
        memcpy(chunks_[i] + at, p, k);
        off += k; p += k; n -= k;
    }
    return true;
}

int Mp4Writer::sink(i64 off, const void* data, unsigned long n, void* self) {
    return static_cast<Mp4Writer*>(self)->put((u64)off, data, n) ? 0 : 1;
}

void Mp4Writer::read(u64 off, void* out, u64 n) const {
    u8* d = static_cast<u8*>(out);
    while (n) {
        u64 i = off / CHUNK, at = off % CHUNK, k = CHUNK - at < n ? CHUNK - at : n;
        if (chunks_[i]) memcpy(d, chunks_[i] + at, k);
        else memset(d, 0, k);
        off += k; d += k; n -= k;
    }
}

bool Mp4Writer::openSound() {
    int err = 0;
    opus_int32 ahead = 0;
    {
        Guard g(opusLock());
        OpusEncoder* e = opus_encoder_create(48000, 2, OPUS_APPLICATION_AUDIO, &err);
        if (!e || err != OPUS_OK) return false;
        opus_encoder_ctl(e, OPUS_SET_BITRATE(SOUND_BITRATE));
        opus_encoder_ctl(e, OPUS_GET_LOOKAHEAD(&ahead));
        opus_ = e;
    }
    MP4E_track_t t;
    memset(&t, 0, sizeof(t));
    t.object_type_indication = MP4_OBJECT_TYPE_AUDIO_OPUS;
    memcpy(t.language, "und", 4);
    t.track_media_kind = e_audio;
    t.time_scale = 48000;
    t.default_duration = OPUS_FRAME;
    t.u.a.channelcount = 2;
    track_ = MP4E_add_track(static_cast<MP4E_mux_t*>(mux_), &t);
    // dOps: версия, каналы, пропуск и частота старшим байтом вперёд, усиление, раскладка.
    const u8 dops[11] = { 0, 2, (u8)(ahead >> 8), (u8)ahead, 0, 0, 0xBB, 0x80, 0, 0, 0 };
    return track_ >= 0 && MP4E_set_dsi(static_cast<MP4E_mux_t*>(mux_), track_, dops, sizeof(dops)) == MP4E_STATUS_OK;
}

bool Mp4Writer::begin(int w, int h, int fps, int bitrate, bool sound) {
    w_ = w; h_ = h;
    chunks_ = static_cast<u8**>(heap::kmalloc(sizeof(u8*) * MAX_CHUNKS));
    if (!chunks_) return false;
    memset(chunks_, 0, sizeof(u8*) * MAX_CHUNKS);
    yuv_ = static_cast<u8*>(heap::kmalloc((u64)w * h * 3 / 2));
    ISVCEncoder* e = nullptr;
    if (!yuv_ || WelsCreateSVCEncoder(&e) != 0 || !e) return false;
    enc_ = e;
    int quiet = WELS_LOG_QUIET;      // иначе советы кодировщика сыплются в журнал
    e->SetOption(ENCODER_OPTION_TRACE_LEVEL, &quiet);
    SEncParamExt p;
    e->GetDefaultParams(&p);
    p.iUsageType = SCREEN_CONTENT_REAL_TIME;
    p.iPicWidth = w; p.iPicHeight = h;
    p.fMaxFrameRate = (float)fps;
    p.iTargetBitrate = bitrate;
    p.iMaxBitrate = UNSPECIFIED_BIT_RATE;
    p.iRCMode = RC_QUALITY_MODE;
    p.bEnableFrameSkip = false;
    p.uiIntraPeriod = (unsigned)(fps * KEY_SEC);
    p.iMultipleThreadIdc = 1;
    p.iComplexityMode = LOW_COMPLEXITY;
    p.iSpatialLayerNum = 1;
    p.iTemporalLayerNum = 1;
    p.eSpsPpsIdStrategy = CONSTANT_ID;
    SSpatialLayerConfig& l = p.sSpatialLayers[0];
    l.iVideoWidth = w; l.iVideoHeight = h;
    l.fFrameRate = (float)fps;
    l.iSpatialBitrate = bitrate;
    l.iMaxSpatialBitrate = UNSPECIFIED_BIT_RATE;
    l.sSliceArgument.uiSliceMode = SM_SINGLE_SLICE;
    // Без этой пометки проигрыватели берут для больших кадров другие коэффициенты цвета.
    l.bVideoSignalTypePresent = true;
    l.bColorDescriptionPresent = true;
    l.uiColorPrimaries = CP_BT709;
    l.uiTransferCharacteristics = TRC_BT709;
    l.uiColorMatrix = CM_SMPTE170M;
    int rc = e->InitializeExt(&p);
    if (rc != cmResultSuccess) { klog::f("запись: кодировщик не принял %dx%d (%d)\n", w, h, rc); return false; }

    mux_ = MP4E_open(0, 0, this, sink);
    h264_ = heap::kmalloc(sizeof(mp4_h26x_writer_t));
    if (h264_) memset(h264_, 0, sizeof(mp4_h26x_writer_t));
    if (!mux_ || !h264_) return false;
    if (mp4_h26x_write_init(static_cast<mp4_h26x_writer_t*>(h264_), static_cast<MP4E_mux_t*>(mux_), w, h, 0) != MP4E_STATUS_OK) return false;
    return !sound || openSound();
}

// BGRA в I420, цвет - среднее по квадрату 2x2.
void rgbToI420(const Surface& s, int step, u8* yuv, int w, int h) {
    u8* Y = yuv;
    u8* U = yuv + (u64)w * h;
    u8* V = U + (u64)w * h / 4;
    for (int y = 0; y < h; y += 2) {
        const u32* a = s.row(y * step);
        const u32* b = s.row((y + 1) * step);
        u8* ya = Y + (u64)y * w;
        u8* yb = ya + w;
        for (int x = 0; x < w; x += 2) {
            u32 p0 = a[x * step], p1 = a[(x + 1) * step], p2 = b[x * step], p3 = b[(x + 1) * step];
            ya[x] = luma(p0); ya[x + 1] = luma(p1);
            yb[x] = luma(p2); yb[x + 1] = luma(p3);
            int r = (int)((p0 >> 16 & 255) + (p1 >> 16 & 255) + (p2 >> 16 & 255) + (p3 >> 16 & 255));
            int g = (int)((p0 >> 8 & 255) + (p1 >> 8 & 255) + (p2 >> 8 & 255) + (p3 >> 8 & 255));
            int c = (int)((p0 & 255) + (p1 & 255) + (p2 & 255) + (p3 & 255));
            *U++ = (u8)(((-38 * r - 74 * g + 112 * c + 512) >> 10) + 128);
            *V++ = (u8)(((112 * r - 94 * g - 18 * c + 512) >> 10) + 128);
        }
    }
}

void Mp4Writer::convert(const Surface& s, int step) { rgbToI420(s, step, yuv_, w_, h_); }

bool Mp4Writer::flushFrame(u64 untilMs) {
    if (!heldLen_) return true;
    u64 d = untilMs > heldMs_ ? untilMs - heldMs_ : 1;
    int rc = mp4_h26x_write_nal(static_cast<mp4_h26x_writer_t*>(h264_), held_, (int)heldLen_, (unsigned)(d * TICKS_PER_MS));
    heldLen_ = 0;
    if (rc != MP4E_STATUS_OK) { klog::f("запись: кадр не записан (%d)\n", rc); fail_ = true; }
    return !fail_;
}

bool Mp4Writer::video(const Surface& s, int step, u64 ms) {
    if (fail_ || done_ || s.w < w_ * step || s.h < h_ * step) return false;
    convert(s, step);
    SSourcePicture pic;
    memset(&pic, 0, sizeof(pic));
    pic.iColorFormat = videoFormatI420;
    pic.iPicWidth = w_; pic.iPicHeight = h_;
    pic.iStride[0] = w_; pic.iStride[1] = pic.iStride[2] = w_ / 2;
    pic.pData[0] = yuv_;
    pic.pData[1] = yuv_ + (u64)w_ * h_;
    pic.pData[2] = pic.pData[1] + (u64)w_ * h_ / 4;
    pic.uiTimeStamp = (long long)ms;
    SFrameBSInfo info;
    memset(&info, 0, sizeof(info));
    int rc = static_cast<ISVCEncoder*>(enc_)->EncodeFrame(&pic, &info);
    if (rc != cmResultSuccess) { klog::f("запись: кадр не сжат (%d)\n", rc); fail_ = true; return false; }
    if (info.eFrameType == videoFrameTypeSkip || info.iFrameSizeInBytes <= 0) return true;
    if (!flushFrame(ms)) return false;
    u32 need = (u32)info.iFrameSizeInBytes;
    if (need > heldCap_) {
        if (held_) heap::kfree(held_);
        heldCap_ = need + need / 2;
        held_ = static_cast<u8*>(heap::kmalloc(heldCap_));
        if (!held_) { heldCap_ = 0; fail_ = true; return false; }
    }
    for (int i = 0; i < info.iLayerNum; ++i) {
        const SLayerBSInfo& l = info.sLayerInfo[i];
        u32 n = 0;
        for (int k = 0; k < l.iNalCount; ++k) n += (u32)l.pNalLengthInByte[k];
        if (heldLen_ + n > heldCap_) { fail_ = true; return false; }
        memcpy(held_ + heldLen_, l.pBsBuf, n);
        heldLen_ += n;
    }
    heldMs_ = ms;
    ++frames_;
    return true;
}

bool Mp4Writer::soundPacket() {
    u8 pkt[1500];
    int n;
    { Guard g(opusLock()); n = opus_encode(static_cast<OpusEncoder*>(opus_), pcm_, (int)OPUS_FRAME, pkt, (opus_int32)sizeof(pkt)); }
    fill_ = 0;
    if (n < 0 || MP4E_put_sample(static_cast<MP4E_mux_t*>(mux_), track_, pkt, n, (int)OPUS_FRAME, MP4E_SAMPLE_RANDOM_ACCESS) != MP4E_STATUS_OK) fail_ = true;
    return !fail_;
}

// pcm == nullptr - тишина.
bool Mp4Writer::audio(const i16* pcm, u32 frames) {
    if (!opus_ || fail_ || done_) return false;
    for (u32 i = 0; i < frames; ++i) {
        pcm_[fill_ * 2] = pcm ? pcm[i * 2] : 0;
        pcm_[fill_ * 2 + 1] = pcm ? pcm[i * 2 + 1] : 0;
        if (++fill_ == OPUS_FRAME && !soundPacket()) return false;
    }
    return true;
}

bool Mp4Writer::finish(u64 endMs) {
    if (fail_ || done_ || !frames_) return false;
    done_ = true;
    if (!flushFrame(endMs)) return false;
    if (opus_ && fill_) {
        for (u32 i = fill_ * 2; i < OPUS_FRAME * 2; ++i) pcm_[i] = 0;
        if (!soundPacket()) return false;
    }
    int rc = MP4E_close(static_cast<MP4E_mux_t*>(mux_));
    mux_ = nullptr;
    return rc == MP4E_STATUS_OK && !fail_;
}
}
