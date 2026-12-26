// ЫвакОС - запись Opus в Ogg. Формат страниц: RFC 3533, заголовки Opus: RFC 7845.
#include "opusenc.hpp"
#include "../mem/heap.hpp"
#include "../lib/string.h"
#include "../cpu/pit.hpp"

extern "C" {
#include "opus.h"
}

namespace yvak::media {
namespace {
Lock g_opusLock;
constexpr u32 FRAME = 960;      // 20 мс при 48 кГц

u32 g_crc[256];
bool g_crcReady = false;
void crcInit() {
    for (u32 i = 0; i < 256; ++i) {
        u32 r = i << 24;
        for (int k = 0; k < 8; ++k) r = (r & 0x80000000u) ? (r << 1) ^ 0x04C11DB7u : r << 1;
        g_crc[i] = r;
    }
    g_crcReady = true;
}
u32 crc(const u8* p, u32 n, u32 c) {
    for (u32 i = 0; i < n; ++i) c = (c << 8) ^ g_crc[((c >> 24) ^ p[i]) & 0xFF];
    return c;
}
void le16(u8* p, u32 v) { p[0] = (u8)v; p[1] = (u8)(v >> 8); }
void le32(u8* p, u32 v) { le16(p, v); le16(p + 2, v >> 16); }
void le64(u8* p, u64 v) { le32(p, (u32)v); le32(p + 4, (u32)(v >> 32)); }
}

Lock& opusLock() { return g_opusLock; }

OpusWriter::~OpusWriter() {
    if (enc_) { Guard g(g_opusLock); opus_encoder_destroy((OpusEncoder*)enc_); }
    if (out_) heap::kfree(out_);
}

bool OpusWriter::grow(u32 need) {
    if (size_ + need <= cap_) return true;
    u32 nc = cap_ ? cap_ * 2 : 65536;
    while (nc < size_ + need) nc *= 2;
    u8* n = static_cast<u8*>(heap::kmalloc(nc));
    if (!n) { fail_ = true; return false; }
    if (out_) { memcpy(n, out_, size_); heap::kfree(out_); }
    out_ = n; cap_ = nc;
    return true;
}

// Одна страница с одним пакетом. Пакет длиннее 255 даёт несколько сегментов.
bool OpusWriter::page(const u8* data, u32 len, u64 granule, u8 flags) {
    u32 segs = len / 255 + 1;
    if (segs > 255) { fail_ = true; return false; }
    u32 hdr = 27 + segs;
    if (!grow(hdr + len)) return false;
    u8* p = out_ + size_;
    memcpy(p, "OggS", 4);
    p[4] = 0; p[5] = flags;
    le64(p + 6, granule);
    le32(p + 14, serial_);
    le32(p + 18, seq_++);
    le32(p + 22, 0);
    p[26] = (u8)segs;
    for (u32 i = 0; i < segs; ++i) p[27 + i] = (u8)(i + 1 < segs ? 255 : len % 255);
    memcpy(p + hdr, data, len);
    le32(p + 22, crc(p, hdr + len, 0));
    size_ += hdr + len;
    return true;
}

bool OpusWriter::begin(int channels, int bitrate, bool voip) {
    if (!g_crcReady) crcInit();
    ch_ = channels == 2 ? 2 : 1;
    int err = 0;
    {
        Guard g(g_opusLock);
        enc_ = opus_encoder_create(48000, ch_, voip ? OPUS_APPLICATION_VOIP : OPUS_APPLICATION_AUDIO, &err);
        if (!enc_ || err != OPUS_OK) { enc_ = nullptr; fail_ = true; return false; }
        opus_encoder_ctl((OpusEncoder*)enc_, OPUS_SET_BITRATE(bitrate));
        opus_int32 la = 0;
        opus_encoder_ctl((OpusEncoder*)enc_, OPUS_GET_LOOKAHEAD(&la));
        preskip_ = (int)la;
    }
    serial_ = (u32)pit::ticks() * 2654435761u + 1;
    u8 head[19];
    memcpy(head, "OpusHead", 8);
    head[8] = 1; head[9] = (u8)ch_;
    le16(head + 10, (u32)preskip_);
    le32(head + 12, 48000);
    le16(head + 16, 0);
    head[18] = 0;
    if (!page(head, sizeof(head), 0, 0x02)) return false;
    const char* vendor = "YvakOS";
    u8 tags[8 + 4 + 6 + 4];
    memcpy(tags, "OpusTags", 8);
    le32(tags + 8, 6); memcpy(tags + 12, vendor, 6);
    le32(tags + 18, 0);
    if (!page(tags, sizeof(tags), 0, 0)) return false;
    granule_ = 0;
    return true;
}

bool OpusWriter::encodeFrame(bool last) {
    u8 pkt[1500];
    int n;
    {
        Guard g(g_opusLock);
        n = opus_encode((OpusEncoder*)enc_, frame_, (int)FRAME, pkt, (opus_int32)sizeof(pkt));
    }
    if (n < 0) { fail_ = true; return false; }
    granule_ += FRAME;
    // У последней страницы гранула - конец настоящего звука, без добивки нулями.
    u64 g = last ? samples_ + (u64)preskip_ : granule_;
    return page(pkt, (u32)n, g, last ? 0x04 : 0);
}

bool OpusWriter::push(const i16* pcm, u32 frames) {
    if (!enc_ || fail_ || done_) return false;
    for (u32 i = 0; i < frames; ++i) {
        for (int c = 0; c < ch_; ++c) frame_[fill_ * ch_ + c] = pcm[i * ch_ + c];
        ++samples_;
        if (++fill_ == FRAME) {
            fill_ = 0;
            if (!encodeFrame(false)) return false;
        }
    }
    return true;
}

bool OpusWriter::finish() {
    if (!enc_ || fail_ || done_) return false;
    // Декодер отдаёт сначала preskip отсчётов задержки, поэтому кадров нужно столько,
    // чтобы покрыть preskip + весь звук. Хвост добиваем тишиной; последний кадр несёт
    // флаг конца потока и гранулу ровно по концу звука.
    u64 need = ((u64)preskip_ + samples_ + FRAME - 1) / FRAME;
    for (u32 i = fill_; i < FRAME; ++i) for (int c = 0; c < ch_; ++c) frame_[i * ch_ + c] = 0;
    fill_ = 0;
    done_ = true;
    while (granule_ / FRAME + 1 < need) {
        if (!encodeFrame(false)) return false;
        for (u32 i = 0; i < FRAME * (u32)ch_; ++i) frame_[i] = 0;
    }
    return encodeFrame(true);
}

u8* OpusWriter::take(u32& size) {
    u8* p = out_;
    size = size_;
    out_ = nullptr; size_ = cap_ = 0;
    return p;
}
}
