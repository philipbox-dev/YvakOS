// ЫвакОС - WAV: PCM 8/16/24/32 бит и float32, моно и стерео (и больше - берём два канала).
#include "media.hpp"
#include "../lib/string.h"
#include "../lib/new.hpp"

namespace yvak::media {
using namespace yvak;

namespace {
inline u32 rd32(const u8* p) { return p[0] | ((u32)p[1] << 8) | ((u32)p[2] << 16) | ((u32)p[3] << 24); }
inline u16 rd16(const u8* p) { return (u16)(p[0] | (p[1] << 8)); }

class Wav : public Decoder {
public:
    Source* src;
    Reader rd;
    u64 dataStart = 0, dataLen = 0;
    u32 fmtTag = 1, bits = 16, blockAlign = 4;
    u64 pos = 0;

    explicit Wav(Source* s) : src(s), rd(s) {}

    bool init() {
        u8 h[12];
        if (rd.read(h, 12) != 12) return false;
        bool fmt = false;
        while (!rd.eof()) {
            u8 c[8];
            if (rd.read(c, 8) != 8) break;
            u32 len = rd32(c + 4);
            if (!memcmp(c, "fmt ", 4)) {
                u8 f[40] = {};
                u64 n = rd.read(f, len < 40 ? len : 40);
                if (n < 16) return false;
                if (len > 40) rd.skip(len - 40);
                fmtTag = rd16(f);
                channels = rd16(f + 2);
                rate = rd32(f + 4);
                blockAlign = rd16(f + 12);
                bits = rd16(f + 14);
                if (fmtTag == 0xFFFE && n >= 26) fmtTag = rd16(f + 24);
                fmt = true;
            } else if (!memcmp(c, "data", 4)) {
                dataStart = rd.tell();
                dataLen = len;
                if (dataStart + dataLen > rd.size()) dataLen = rd.size() - dataStart;
                break;
            } else rd.skip(len + (len & 1));
        }
        if (!fmt || !dataStart || !channels || !rate || !blockAlign) return false;
        if (!(fmtTag == 1 && (bits == 8 || bits == 16 || bits == 24 || bits == 32)) && !(fmtTag == 3 && bits == 32)) return false;
        totalFrames = dataLen / blockAlign;
        kbps = rate * blockAlign * 8 / 1000;
        format = "WAV";
        rd.seek(dataStart);
        return true;
    }

    int sample(const u8* p) {
        switch (bits) {
            case 8: return ((int)p[0] - 128) << 8;
            case 16: return (i16)rd16(p);
            case 24: return (i16)(p[1] | (p[2] << 8));
            default:
                if (fmtTag == 3) {
                    union { u32 u; float f; } v; v.u = rd32(p);
                    int s = (int)(v.f * 32767.0f);
                    return s > 32767 ? 32767 : s < -32768 ? -32768 : s;
                }
                return (i16)rd16(p + 2);
        }
    }

    int decode(i16* out, int max) override {
        int done = 0;
        u32 bps = bits / 8;
        while (done < max && pos < totalFrames) {
            int n = max - done;
            if ((u64)n > totalFrames - pos) n = (int)(totalFrames - pos);
            if (n > 4096) n = 4096;
            const u8* p = rd.peek((u64)n * blockAlign);
            if (!p) { n = 1; p = rd.peek(blockAlign); if (!p) break; }
            for (int i = 0; i < n; ++i, p += blockAlign) {
                int l = sample(p);
                int r = channels > 1 ? sample(p + bps) : l;
                out[(done + i) * 2] = (i16)l;
                out[(done + i) * 2 + 1] = (i16)r;
            }
            rd.skip((u64)n * blockAlign);
            done += n; pos += (u64)n;
        }
        return done;
    }

    bool seek(u64 frame) override {
        if (frame > totalFrames) frame = totalFrames;
        pos = frame;
        rd.seek(dataStart + frame * blockAlign);
        return true;
    }
};

class Ykw : public Decoder {
public:
    Source* src; Reader rd;
    u64 pos = 0;
    explicit Ykw(Source* s) : src(s), rd(s) {}
    bool init() {
        u8 h[16];
        if (rd.read(h, 16) != 16 || memcmp(h, "YKW1", 4)) return false;
        totalFrames = rd32(h + 4);
        rate = rd32(h + 8);
        channels = rd16(h + 12);
        if (!rate || (channels != 1 && channels != 2)) return false;
        u64 avail = (rd.size() - 16) / (2u * (u64)channels);
        if (totalFrames > avail) totalFrames = avail;
        kbps = rate * channels * 16 / 1000;
        format = "YKW";
        return true;
    }
    int decode(i16* out, int max) override {
        int done = 0;
        while (done < max && pos < totalFrames) {
            int n = max - done;
            if ((u64)n > totalFrames - pos) n = (int)(totalFrames - pos);
            if (n > 4096) n = 4096;
            const u8* p = rd.peek((u64)n * 2 * (u64)channels);
            if (!p) break;
            for (int i = 0; i < n; ++i) {
                i16 l = (i16)rd16(p + i * 2 * channels);
                i16 r = channels > 1 ? (i16)rd16(p + i * 4 + 2) : l;
                out[(done + i) * 2] = l; out[(done + i) * 2 + 1] = r;
            }
            rd.skip((u64)n * 2 * (u64)channels);
            done += n; pos += (u64)n;
        }
        return done;
    }
    bool seek(u64 frame) override {
        if (frame > totalFrames) frame = totalFrames;
        pos = frame;
        rd.seek(16 + frame * 2 * (u64)channels);
        return true;
    }
};
}

Decoder* openYkw(Source* s) {
    Ykw* d = new Ykw(s);
    if (d->init()) return d;
    delete d;
    return nullptr;
}

Decoder* openWav(Source* s) {
    Wav* d = new Wav(s);
    if (d->init()) return d;
    delete d;
    return nullptr;
}
}
