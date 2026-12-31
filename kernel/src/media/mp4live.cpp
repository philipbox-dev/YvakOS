// ЫвакОС - H.264 на лету (см. mp4live.hpp). Чужое: third_party/openh264.
#include "mp4live.hpp"
#include "../lib/klog.hpp"
#include "../lib/new.hpp"
#include "../lib/string.h"
#include "../mem/heap.hpp"
#include "codec_api.h"

namespace yvak::media {
using ui::Surface;
void rgbToI420(const Surface& s, int step, u8* yuv, int w, int h);                       // mp4enc.cpp
namespace mp4 { void yuvToBgra(u8* const* pl, const int* stride, int w, int h, Surface& out); }            // mp4.cpp

namespace { constexpr int KEY_SEC = 10; }

bool LiveEncoder::open(int w, int h, int fps, int bitrate) {
    close();
    w_ = w; h_ = h;
    ISVCEncoder* e = nullptr;
    yuv_ = static_cast<u8*>(heap::kmalloc((u64)w * h * 3 / 2));
    if (!yuv_ || WelsCreateSVCEncoder(&e) != 0 || !e) { close(); return false; }
    enc_ = e;
    int quiet = WELS_LOG_QUIET;
    e->SetOption(ENCODER_OPTION_TRACE_LEVEL, &quiet);
    SEncParamExt p;
    e->GetDefaultParams(&p);
    p.iUsageType = SCREEN_CONTENT_REAL_TIME;
    p.iPicWidth = w; p.iPicHeight = h;
    p.fMaxFrameRate = (float)fps;
    p.iTargetBitrate = bitrate;
    p.iMaxBitrate = UNSPECIFIED_BIT_RATE;
    p.iRCMode = RC_BITRATE_MODE;
    p.bEnableFrameSkip = false;
    p.uiIntraPeriod = (unsigned)(fps * KEY_SEC);
    p.iMultipleThreadIdc = 1;
    p.iComplexityMode = LOW_COMPLEXITY;
    p.iSpatialLayerNum = p.iTemporalLayerNum = 1;
    p.eSpsPpsIdStrategy = CONSTANT_ID;
    SSpatialLayerConfig& l = p.sSpatialLayers[0];
    l.uiProfileIdc = PRO_BASELINE;
    l.iVideoWidth = w; l.iVideoHeight = h;
    l.fFrameRate = (float)fps;
    l.iSpatialBitrate = bitrate;
    l.iMaxSpatialBitrate = UNSPECIFIED_BIT_RATE;
    l.sSliceArgument.uiSliceMode = SM_SINGLE_SLICE;
    if (e->InitializeExt(&p) != cmResultSuccess) { klog::f("connect: кодировщик не принял %dx%d\n", w, h); close(); return false; }
    return true;
}
void LiveEncoder::close() {
    if (enc_) { ISVCEncoder* e = static_cast<ISVCEncoder*>(enc_); e->Uninitialize(); WelsDestroySVCEncoder(e); enc_ = nullptr; }
    if (yuv_) heap::kfree(yuv_);
    if (out_) heap::kfree(out_);
    yuv_ = out_ = nullptr;
    cap_ = 0;
}
void LiveEncoder::setBitrate(int bits) {
    if (!enc_) return;
    SBitrateInfo b;
    b.iLayer = SPATIAL_LAYER_ALL; b.iBitrate = bits;
    static_cast<ISVCEncoder*>(enc_)->SetOption(ENCODER_OPTION_BITRATE, &b);
}
int LiveEncoder::frame(const Surface& s, int step, u64 ms, const u8*& out) {
    if (!enc_ || s.w < w_ * step || s.h < h_ * step) return -1;
    rgbToI420(s, step, yuv_, w_, h_);
    ISVCEncoder* e = static_cast<ISVCEncoder*>(enc_);
    if (key_) { e->ForceIntraFrame(true); key_ = false; }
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
    if (e->EncodeFrame(&pic, &info) != cmResultSuccess) return -1;
    if (info.eFrameType == videoFrameTypeSkip || info.iFrameSizeInBytes <= 0) return 0;
    u32 need = (u32)info.iFrameSizeInBytes, n = 0;
    if (need > cap_) {
        if (out_) heap::kfree(out_);
        cap_ = need * 2;
        out_ = static_cast<u8*>(heap::kmalloc(cap_));
        if (!out_) { cap_ = 0; return -1; }
    }
    for (int i = 0; i < info.iLayerNum; ++i) {
        const SLayerBSInfo& l = info.sLayerInfo[i];
        u32 size = 0;
        for (int k = 0; k < l.iNalCount; ++k) size += (u32)l.pNalLengthInByte[k];
        if (n + size > cap_) return -1;
        memcpy(out_ + n, l.pBsBuf, size);
        n += size;
    }
    out = out_;
    return (int)n;
}

bool LiveDecoder::open() {
    close();
    ISVCDecoder* d = nullptr;
    if (WelsCreateDecoder(&d) != 0 || !d) return false;
    dec_ = d;
    int quiet = WELS_LOG_QUIET;
    d->SetOption(DECODER_OPTION_TRACE_LEVEL, &quiet);
    SDecodingParam p;
    memset(&p, 0, sizeof(p));
    p.sVideoProperty.eVideoBsType = VIDEO_BITSTREAM_DEFAULT;
    p.eEcActiveIdc = ERROR_CON_SLICE_COPY;
    if (d->Initialize(&p) != 0) { close(); return false; }
    return true;
}
void LiveDecoder::close() {
    if (!dec_) return;
    ISVCDecoder* d = static_cast<ISVCDecoder*>(dec_);
    d->Uninitialize();
    WelsDestroyDecoder(d);
    dec_ = nullptr;
}
bool LiveDecoder::frame(const u8* data, int len, Surface& out) {
    if (!dec_ || len <= 0) return false;
    u8* planes[3] = { nullptr, nullptr, nullptr };
    SBufferInfo info;
    memset(&info, 0, sizeof(info));
    static_cast<ISVCDecoder*>(dec_)->DecodeFrameNoDelay(data, len, planes, &info);
    if (info.iBufferStatus != 1 || !planes[0]) return false;
    int w = info.UsrData.sSystemBuffer.iWidth, h = info.UsrData.sSystemBuffer.iHeight;
    if (w <= 0 || h <= 0) return false;
    if (!out.px || out.w != w || out.h != h) { out.release(); if (!out.alloc(w, h)) return false; }
    mp4::yuvToBgra(planes, info.UsrData.sSystemBuffer.iStride, w, h, out);
    return true;
}
}
