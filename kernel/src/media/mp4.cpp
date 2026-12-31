// ЫвакОС - видео MP4 (см. mp4.hpp). Чужие: third_party/minimp4, third_party/openh264.
#include "mp4.hpp"
#include "opusenc.hpp"
#include "speed_voice.hpp"
#include "../audio/audio.hpp"
#include "../lib/new.hpp"
#include "../lib/klog.hpp"
#include <stddef.h>
#include "../lib/string.h"
#include "minimp4.h"
#include "codec_api.h"
#include "aacdecoder_lib.h"
#include "opus.h"

namespace yvak::media::mp4 {
using namespace yvak;
using namespace yvak::ui;

namespace {
constexpr int MAX_STEPS = 6;        // сколько кадров разрешаем догнать за один заход
constexpr unsigned KEY_BACK = 900;  // как далеко назад ищем опорный кадр
constexpr int KEY_NALS = 16;        // сколько NAL в выборке смотрим, ища IDR
constexpr int REORDER_MAX = 16;     // столько кадров декодер может придержать
constexpr unsigned EXACT_SEEK = 45; // до стольких кадров от опорного перематываем точно

bool endsWith(const char* s, const char* suf) {
    int n = 0, m = 0;
    while (s[n]) ++n;
    while (suf[m]) ++m;
    if (m > n) return false;
    for (int i = 0; i < m; ++i) {
        char a = s[n - m + i];
        if (a >= 'A' && a <= 'Z') a = (char)(a + 32);
        if (a != suf[i]) return false;
    }
    return true;
}

// minimp4 читает заголовки по одному байту, а чтение с флешки стоит дорого,
// поэтому под разбор контейнера держим окно в памяти.
constexpr u64 WIN = 64 * 1024;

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

inline u8 clamp8(int v) { return (u8)(v < 0 ? 0 : v > 255 ? 255 : v); }

}
void yuvToBgra(u8* const* pl, const int* stride, int w, int h, Surface& out) {
    const u8* y = pl[0];
    const u8* u = pl[1];
    const u8* v = pl[2];
    for (int j = 0; j < h; ++j) {
        const u8* yr = y + (u64)j * stride[0];
        const u8* ur = u + (u64)(j / 2) * stride[1];
        const u8* vr = v + (u64)(j / 2) * stride[1];
        u32* dst = out.px + (u64)j * out.stride;
        for (int i = 0; i < w; ++i) {
            int c = yr[i] - 16, d = ur[i / 2] - 128, e = vr[i / 2] - 128;
            int r = (298 * c + 409 * e + 128) >> 8;
            int g = (298 * c - 100 * d - 208 * e + 128) >> 8;
            int b = (298 * c + 516 * d + 128) >> 8;
            dst[i] = 0xFF000000u | ((u32)clamp8(r) << 16) | ((u32)clamp8(g) << 8) | clamp8(b);
        }
    }
}
namespace {

class Movie : public Player {
public:
    ~Movie() override {
        if (dec_) { dec_->Uninitialize(); WelsDestroyDecoder(dec_); }
        if (aac_) aacDecoder_Close(aac_);
        { Guard og(opusLock()); if (opus_) opus_decoder_destroy(opus_); }
        if (sound_) voice_.close();
        delete[] abuf_;
        if (opened_) MP4D_close(&mp4_);
        delete[] buf_;
        surf_.release();
        delete src_;
    }

    static Movie* open(Source* src);

    int width() const override { return w_; }
    int height() const override { return h_; }
    u64 durationMs() const override { return durMs_; }
    u64 posMs() const override { return clock_; }
    bool ended() const override { return ended_; }
    bool paused() const override { return paused_; }
    void pause(bool p) override { if (paused_ != p) { paused_ = p; last_ = 0; if (sound_) voice_.pause(p); } }
    bool seekMs(u64 ms) override;
    // В кольце до трёх секунд звука на прежней скорости, поэтому дорожку ставим заново.
    void setSpeed(int pct) override { if (pct == speed_) return; speed_ = pct; voice_.speed(pct); seekSound(); }
    bool pump(u64 nowMs) override;
    const Surface& frame() const override { return surf_; }

private:
    bool decodeSample(unsigned n);
    void feedParams();
    int detectNalLen();
    void openSound();
    void pumpSound();
    void resetSound();
    void seekSound();
    unsigned keyBefore(unsigned n);
    bool isKeySample(unsigned i);
    u64 sampleMs(unsigned n);

    MP4D_demux_t mp4_{};
    Window win_;
    bool opened_ = false;
    Source* src_ = nullptr;
    ISVCDecoder* dec_ = nullptr;
    unsigned vtrack_ = 0, next_ = 0, scale_ = 1000;
    int nalLen_ = 4;
    u8* buf_ = nullptr;
    u64 bufCap_ = 0;
    int w_ = 0, h_ = 0;
    u64 durMs_ = 0, clock_ = 0, last_ = 0;
    bool ended_ = false, paused_ = false, fresh_ = false;
    u32 shown_ = 0;
    u64 markMs_ = 0;
    Surface surf_;

    HANDLE_AACDECODER aac_ = nullptr;
    OpusDecoder* opus_ = nullptr;
    bool firstSound_ = true;
    int preskip_ = 0;
    bool sound_ = false;
    SpeedVoice voice_;
    int speed_ = 100;
    u64 part_ = 0;                // остаток миллисекунд от умножения на скорость
    unsigned atrack_ = 0, anext_ = 0, ascale_ = 1000;
    int ach_ = 2;
    u8* abuf_ = nullptr;
    u64 abufCap_ = 0;
    Resampler rs_;
};

u64 Movie::sampleMs(unsigned n) {
    unsigned bytes = 0, ts = 0, dur = 0;
    if (n >= mp4_.track[vtrack_].sample_count) return durMs_;
    MP4D_frame_offset(&mp4_, vtrack_, n, &bytes, &ts, &dur);
    return (u64)ts * 1000 / scale_;
}

bool Movie::decodeSample(unsigned n) {
    MP4D_track_t& tr = mp4_.track[vtrack_];
    if (n >= tr.sample_count) return false;
    unsigned bytes = 0, ts = 0, dur = 0;
    MP4D_file_offset_t off = MP4D_frame_offset(&mp4_, vtrack_, n, &bytes, &ts, &dur);
    if (!bytes) return false;
    if (bytes > bufCap_) {
        delete[] buf_;
        bufCap_ = bytes + 4096;
        buf_ = new u8[bufCap_];
        if (!buf_) { bufCap_ = 0; return false; }
    }
    if (src_->readAt((u64)off, buf_, bytes) != (i64)bytes) return false;

    // Длины NAL меняем на старт-коды: openh264 ждёт поток Annex B.
    for (u64 p = 0; p + (u64)nalLen_ <= bytes;) {
        u64 len = 0;
        for (int k = 0; k < nalLen_; ++k) len = (len << 8) | buf_[p + k];
        for (int k = 0; k < nalLen_ - 1; ++k) buf_[p + k] = 0;
        buf_[p + nalLen_ - 1] = 1;
        if (nalLen_ < 4) buf_[p] = 0;   // три байта: 00 00 01
        p += (u64)nalLen_ + len;
        if (!len) break;
    }

    u8* planes[3] = { nullptr, nullptr, nullptr };
    SBufferInfo info;
    for (u64 i = 0; i < sizeof(info); ++i) reinterpret_cast<u8*>(&info)[i] = 0;
    // Код возврата не смотрим: с починкой ошибок (ERROR_CON) декодер ругается на битый
    // срез, но кадр отдаёт, и лучше показать его, чем стоять.
    dec_->DecodeFrameNoDelay(buf_, (int)bytes, planes, &info);
    if (info.iBufferStatus != 1 || !planes[0]) return false;

    int fw = info.UsrData.sSystemBuffer.iWidth;
    int fh = info.UsrData.sSystemBuffer.iHeight;
    if (fw <= 0 || fh <= 0) return false;
    if (fw != w_ || fh != h_ || !surf_.px) {
        surf_.release();
        if (!surf_.alloc(fw, fh)) return false;
        w_ = fw;
        h_ = fh;
    }
    yuvToBgra(planes, info.UsrData.sSystemBuffer.iStride, w_, h_, surf_);
    fresh_ = true;
    return true;
}

// Опорный ли кадр: в выборке ищем NAL с IDR (тип 5). Первым почти всегда идёт не он:
// YouTube и ffmpeg кладут впереди AUD (9), SEI (6) и SPS/PPS (7, 8), а прежде смотрели
// только на первый NAL. Опорный кадр не находился, декодер начинал с разностного, и после
// перемотки картинка стояла до следующего опорного, а звук шёл.
bool Movie::isKeySample(unsigned i) {
    unsigned bytes = 0, ts = 0, dur = 0;
    MP4D_file_offset_t off = MP4D_frame_offset(&mp4_, vtrack_, i, &bytes, &ts, &dur);
    u64 p = 0;
    for (int k = 0; k < KEY_NALS && p + (u64)nalLen_ < bytes; ++k) {
        u8 head[8];
        if (src_->readAt((u64)off + p, head, (u64)nalLen_ + 1) != (i64)nalLen_ + 1) return false;
        u64 len = 0;
        for (int b = 0; b < nalLen_; ++b) len = (len << 8) | head[b];
        int type = head[nalLen_] & 0x1F;
        if (type == 5) return true;
        if (type >= 1 && type <= 4) return false;   // уже срез разностного кадра
        if (!len) return false;
        p += (u64)nalLen_ + len;
    }
    return false;
}

unsigned Movie::keyBefore(unsigned n) {
    // Таблицу stss разборщик не хранит, смотрим сами выборки. Назад уходим не дальше
    // KEY_BACK кадров: на часовом ролике перебор всей дорожки означал бы десятки тысяч
    // чтений с флешки.
    unsigned stop = n > KEY_BACK ? n - KEY_BACK : 0;
    for (unsigned i = n + 1; i-- > stop;) {
        if (isKeySample(i)) return i;
        if (!i) break;
    }
    return stop;
}

// Длину поля NAL разобранный avcC не отдаёт, поэтому примеряем её к первому кадру.
int Movie::detectNalLen() {
    unsigned bytes = 0, ts = 0, dur = 0;
    MP4D_file_offset_t off = MP4D_frame_offset(&mp4_, vtrack_, 0, &bytes, &ts, &dur);
    if (!bytes || bytes > 1u << 20) return 4;
    u8* tmp = new u8[bytes];
    if (!tmp) return 4;
    int found = 4;
    if (src_->readAt((u64)off, tmp, bytes) == (i64)bytes) {
        const int sizes[4] = { 4, 2, 1, 3 };
        for (int si = 0; si < 4; ++si) {
            int n = sizes[si];
            u64 p = 0;
            bool ok = true;
            while (p + (u64)n <= bytes) {
                u64 len = 0;
                for (int k = 0; k < n; ++k) len = (len << 8) | tmp[p + k];
                if (!len || p + (u64)n + len > bytes) { ok = false; break; }
                p += (u64)n + len;
            }
            if (ok && p == bytes) { found = n; break; }
        }
    }
    delete[] tmp;
    return found;
}

void Movie::openSound() {
    if (quietOpen()) return;   // кадр для миниатюры: звук не нужен
    bool found = false;
    for (unsigned i = 0; i < mp4_.track_count; ++i) {
        MP4D_track_t& t = mp4_.track[i];
        if (t.handler_type == MP4D_HANDLER_TYPE_SOUN &&
            (t.object_type_indication == MP4_OBJECT_TYPE_AUDIO_ISO_IEC_14496_3 ||
             t.object_type_indication == MP4_OBJECT_TYPE_AUDIO_OPUS)) {
            atrack_ = i;
            found = true;
            break;
        }
    }
    if (!found) return;
    MP4D_track_t& at = mp4_.track[atrack_];
    if (!at.dsi || !at.dsi_bytes) return;

    if (at.object_type_indication == MP4_OBJECT_TYPE_AUDIO_OPUS) {
        // dOps: версия, каналы, пропуск в начале (старшим байтом вперёд), частота.
        int ch = at.dsi_bytes > 1 ? at.dsi[1] : 2;
        if (ch < 1) ch = 1;
        if (ch > 2) ch = 2;
        preskip_ = at.dsi_bytes > 3 ? (at.dsi[2] << 8 | at.dsi[3]) : 0;
        int err = 0;
        { Guard og(opusLock()); opus_ = opus_decoder_create(48000, ch, &err); }
        if (!opus_ || err != OPUS_OK) { opus_ = nullptr; return; }
        ascale_ = at.timescale ? at.timescale : 48000;
        sound_ = voice_.open("Видео");
        if (!sound_) return;
        rs_.reset(48000);
        voice_.pause(false);
        klog::f("mp4: звук Opus 48000 Гц, каналов %d, пропуск %d, кадров %u\n",
                ch, preskip_, at.sample_count);
        return;
    }

    aac_ = aacDecoder_Open(TT_MP4_RAW, 1);
    if (!aac_) return;
    UCHAR* conf[1] = { at.dsi };
    UINT confLen[1] = { at.dsi_bytes };
    if (aacDecoder_ConfigRaw(aac_, conf, confLen) != AAC_DEC_OK) {
        aacDecoder_Close(aac_);
        aac_ = nullptr;
        return;
    }
    ascale_ = at.timescale ? at.timescale : 48000;
    sound_ = voice_.open("Видео");
    if (!sound_) return;
    unsigned rate = at.SampleDescription.audio.samplerate_hz;
    rs_.reset(rate ? rate : 48000);
    voice_.pause(false);
    klog::f("mp4: звук AAC %u Гц, каналов %u, кадров %u\n",
            rate, at.SampleDescription.audio.channelcount, at.sample_count);
}

void Movie::resetSound() {
    if (!aac_ && !opus_) return;
    voice_.flush();
    if (opus_) { Guard og(opusLock()); opus_decoder_ctl(opus_, OPUS_RESET_STATE); return; }
    MP4D_track_t& at = mp4_.track[atrack_];
    UCHAR* conf[1] = { at.dsi };
    UINT confLen[1] = { at.dsi_bytes };
    aacDecoder_ConfigRaw(aac_, conf, confLen);
}

void Movie::pumpSound() {
    if ((!aac_ && !opus_) || !sound_) return;
    MP4D_track_t& at = mp4_.track[atrack_];
    INT_PCM pcm[5760 * 2 + 16];
    i16 lin[2048 * 2];
    i16 out[(2048 + 64) * 2];
    for (int guard = 0; guard < 8; ++guard) {
        if (anext_ >= at.sample_count) return;
        if (!voice_.room(rs_.outFor(2048))) return;
        unsigned bytes = 0, ts = 0, dur = 0;
        MP4D_file_offset_t off = MP4D_frame_offset(&mp4_, atrack_, anext_, &bytes, &ts, &dur);
        if (!bytes) { ++anext_; continue; }
        if (bytes > abufCap_) {
            delete[] abuf_;
            abufCap_ = bytes + 4096;
            abuf_ = new u8[abufCap_];
            if (!abuf_) { abufCap_ = 0; return; }
        }
        if (src_->readAt((u64)off, abuf_, bytes) != (i64)bytes) return;
        ++anext_;

        if (opus_) {
            int n;
            { Guard og(opusLock()); n = opus_decode(opus_, abuf_, (opus_int32)bytes, pcm, 5760, 0); }
            if (n <= 0) continue;
            int ch = opus_packet_get_nb_channels(abuf_) > 1 ? 2 : 1;
            int skip = preskip_ > n ? n : preskip_;
            preskip_ -= skip;
            n -= skip;
            if (n <= 0) continue;
            if (n > 2048) n = 2048;
            for (int i = 0; i < n; ++i) {
                i16 l = (i16)pcm[(u64)(i + skip) * ch];
                i16 r = ch > 1 ? (i16)pcm[(u64)(i + skip) * ch + 1] : l;
                lin[i * 2] = l;
                lin[i * 2 + 1] = r;
            }
            if (firstSound_) { klog::f("mp4: звук пошёл, отсчётов %d\n", n); firstSound_ = false; }
            voice_.write(lin, n);
            continue;
        }

        UCHAR* in[1] = { abuf_ };
        UINT inLen[1] = { bytes };
        UINT valid = bytes;
        if (aacDecoder_Fill(aac_, in, inLen, &valid) != AAC_DEC_OK) continue;
        if (aacDecoder_DecodeFrame(aac_, pcm, (INT)(sizeof(pcm) / sizeof(pcm[0])), 0) != AAC_DEC_OK) continue;
        CStreamInfo* si = aacDecoder_GetStreamInfo(aac_);
        if (!si || si->frameSize <= 0) continue;
        int n = si->frameSize;
        int ch = si->numChannels > 0 ? si->numChannels : 1;
        if (n > 2048) n = 2048;
        for (int i = 0; i < n; ++i) {
            i16 l = (i16)pcm[(u64)i * ch];
            i16 r = ch > 1 ? (i16)pcm[(u64)i * ch + 1] : l;
            lin[i * 2] = l;
            lin[i * 2 + 1] = r;
        }
        if (firstSound_) { klog::f("mp4: звук пошёл, отсчётов %d\n", n); firstSound_ = false; }
        if (rs_.passthrough()) { voice_.write(lin, n); continue; }
        int got = rs_.process(lin, n, out, 2048 + 64);
        if (got > 0) voice_.write(out, got);
    }
}

Movie* Movie::open(Source* src) {
    if (!src) return nullptr;
    Movie* m = new Movie();
    m->src_ = src;
    klog::f("mp4: разбираю контейнер, размер %u КБ\n", (unsigned)(src->size() / 1024));
    m->win_.src = src;
    if (!MP4D_open(&m->mp4_, readCb, &m->win_, (int64_t)src->size())) { delete m; return nullptr; }
    klog::f("mp4: контейнер разобран, дорожек %u\n", m->mp4_.track_count);
    m->opened_ = true;

    bool found = false;
    for (unsigned i = 0; i < m->mp4_.track_count; ++i) {
        MP4D_track_t& t = m->mp4_.track[i];
        if (t.handler_type == MP4D_HANDLER_TYPE_VIDE && t.object_type_indication == MP4_OBJECT_TYPE_AVC) {
            m->vtrack_ = i;
            found = true;
            break;
        }
    }
    if (!found) { delete m; return nullptr; }

    MP4D_track_t& tr = m->mp4_.track[m->vtrack_];
    m->scale_ = tr.timescale ? tr.timescale : 1000;
    m->durMs_ = (u64)tr.duration_lo * 1000 / m->scale_;
    m->nalLen_ = m->detectNalLen();

    if (WelsCreateDecoder(&m->dec_) != 0 || !m->dec_) { delete m; return nullptr; }
    SDecodingParam p;
    for (u64 i = 0; i < sizeof(p); ++i) reinterpret_cast<u8*>(&p)[i] = 0;
    p.sVideoProperty.eVideoBsType = VIDEO_BITSTREAM_DEFAULT;
    p.eEcActiveIdc = ERROR_CON_SLICE_COPY;
    if (m->dec_->Initialize(&p) != 0) { delete m; return nullptr; }

    m->feedParams();

    m->w_ = (int)tr.SampleDescription.video.width;
    m->h_ = (int)tr.SampleDescription.video.height;
    if (m->w_ > 0 && m->h_ > 0 && m->surf_.alloc(m->w_, m->h_)) m->surf_.clear(0xFF000000);
    klog::f("mp4: %dx%d, кадров %u, длина %u мс, длина NAL %d\n",
            m->w_, m->h_, tr.sample_count, (unsigned)m->durMs_, m->nalLen_);
    m->openSound();
    m->decodeSample(0);
    m->next_ = 1;
    return m;
}

// SPS и PPS лежат в avcC, а не в потоке, и их надо скармливать декодеру
// каждый раз после Initialize, иначе кадры не развернутся.
void Movie::feedParams() {
    for (int kind = 0; kind < 2; ++kind) {
        for (int k = 0;; ++k) {
            int n = 0;
            const void* rec = kind == 0 ? MP4D_read_sps(&mp4_, vtrack_, k, &n)
                                        : MP4D_read_pps(&mp4_, vtrack_, k, &n);
            if (!rec || n <= 0) break;
            u8 hdr[4096];
            if (n > (int)sizeof(hdr) - 4) continue;
            hdr[0] = 0; hdr[1] = 0; hdr[2] = 0; hdr[3] = 1;
            const u8* s = static_cast<const u8*>(rec);
            for (int i = 0; i < n; ++i) hdr[4 + i] = s[i];
            u8* planes[3] = { nullptr, nullptr, nullptr };
            SBufferInfo info;
            for (u64 i = 0; i < sizeof(info); ++i) reinterpret_cast<u8*>(&info)[i] = 0;
            dec_->DecodeFrameNoDelay(hdr, n + 4, planes, &info);
        }
    }
}

// Звук с того места, где стоит картинка.
void Movie::seekSound() {
    if (!aac_ && !opus_) return;
    resetSound();
    MP4D_track_t& at = mp4_.track[atrack_];
    anext_ = 0;
    for (unsigned i = 0; i < at.sample_count; ++i) {
        unsigned b = 0, t = 0, d = 0;
        MP4D_frame_offset(&mp4_, atrack_, i, &b, &t, &d);
        if ((u64)t * 1000 / ascale_ > clock_) break;
        anext_ = i;
    }
}

bool Movie::seekMs(u64 ms) {
    MP4D_track_t& tr = mp4_.track[vtrack_];
    if (!tr.sample_count) return false;
    unsigned lo = 0;
    for (unsigned i = 0; i < tr.sample_count; ++i) {
        if (sampleMs(i) > ms) break;
        lo = i;
    }
    unsigned key = keyBefore(lo);
    dec_->Uninitialize();
    SDecodingParam p;
    for (u64 i = 0; i < sizeof(p); ++i) reinterpret_cast<u8*>(&p)[i] = 0;
    p.sVideoProperty.eVideoBsType = VIDEO_BITSTREAM_DEFAULT;
    p.eEcActiveIdc = ERROR_CON_SLICE_COPY;
    dec_->Initialize(&p);
    feedParams();
    // Далеко от опорного кадра встаём на сам опорный: развернуть сотни кадров до
    // точного места - это секунды стоящей картинки, а звук тут же пошёл бы дальше.
    klog::f("mp4: перемотка на %u мс, кадр %u, опорный %u\n", (unsigned)ms, lo, key);
    if (lo - key > EXACT_SEEK) lo = key;
    bool drawn = false;
    for (unsigned i = key; i <= lo; ++i) if (decodeSample(i)) drawn = true;
    // Ролик с B-кадрами отдаёт первую картинку не сразу, декодер ждёт соседей. Без этого
    // после перемотки и на миниатюре в Файлах был чёрный прямоугольник.
    for (int more = 0; !drawn && more < REORDER_MAX && lo + 1 < tr.sample_count; ++more) drawn = decodeSample(++lo);
    next_ = lo + 1;
    clock_ = sampleMs(lo);
    seekSound();
    ended_ = false;
    last_ = 0;
    fresh_ = true;
    return true;
}

bool Movie::pump(u64 nowMs) {
    // Кадр после перемотки показать сразу, даже на паузе: иначе на экране оставался старый.
    if (ended_ || paused_) { last_ = nowMs; bool f = fresh_; fresh_ = false; return f; }
    if (!last_) { last_ = nowMs; bool f = fresh_; fresh_ = false; return f; }
    u64 dt = nowMs - last_;
    last_ = nowMs;
    if (dt > 250) dt = 250;
    part_ += dt * (u64)speed_;
    clock_ += part_ / 100;
    part_ %= 100;
    fresh_ = false;
    pumpSound();
    if (!markMs_) markMs_ = nowMs;
    if (nowMs - markMs_ >= 5000) {
        klog::f("mp4: за 5 с развёрнуто кадров %u, отставание %d мс\n",
                shown_, (int)((i64)clock_ - (i64)sampleMs(next_)));
        shown_ = 0;
        markMs_ = nowMs;
    }
    MP4D_track_t& tr = mp4_.track[vtrack_];
    for (int step = 0; step < MAX_STEPS; ++step) {
        if (next_ >= tr.sample_count) { ended_ = true; break; }
        if (sampleMs(next_) > clock_) break;
        decodeSample(next_);
        ++next_;
        ++shown_;
    }
    return fresh_;
}
}

bool isName(const char* name) {
    return name && (endsWith(name, ".mp4") || endsWith(name, ".m4v") || endsWith(name, ".mov"));
}

Player* open(Source* src) { return Movie::open(src); }
}
