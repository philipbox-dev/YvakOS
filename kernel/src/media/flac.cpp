// ЫвакОС - декодер FLAC (без потерь): все виды подкадров, Rice-остатки,

#include "media.hpp"
#include "../mem/heap.hpp"
#include "../lib/string.h"
#include "../lib/new.hpp"

namespace yvak::media {
using namespace yvak;

namespace {
struct BitR {
    const u8* p; u64 len; u64 pos = 0;
    bool over = false;
    u32 get(int n) {
        u64 v = 0;
        for (int i = 0; i < n; ++i) {
            u64 byte = pos >> 3;
            u32 bit = byte < len ? (p[byte] >> (7 - (pos & 7))) & 1 : (over = true, 0u);
            v = (v << 1) | bit; ++pos;
        }
        return (u32)v;
    }
    i32 sget(int n) { if (!n) return 0; u32 v = get(n); if (v & (1u << (n - 1))) return (i32)(v | ~((1u << n) - 1)); return (i32)v; }
    u32 unary() {
        u32 n = 0;
        for (;;) {
            u64 byte = pos >> 3;
            if (byte >= len) { over = true; return n; }
            u8 b = (u8)(p[byte] << (pos & 7));
            if (b) { int lz = __builtin_clz((u32)b) - 24; n += (u32)lz; pos += (u32)lz + 1; return n; }
            n += 8 - (u32)(pos & 7);
            pos = (byte + 1) * 8;
        }
    }
    void align() { pos = (pos + 7) & ~7ull; }
};

class Flac : public Decoder {
public:
    Source* src;
    Reader rd;
    u32 minBlock = 0, maxBlock = 0, maxFrame = 0, bps = 16;
    u64 firstFrame = 0;
    i32* ch[8] = {};
    i16* pcm = nullptr; int pcmPos = 0, pcmLen = 0;
    u64 framesOut = 0, skip = 0;
    u8* fbuf = nullptr; u64 fcap = 0;

    explicit Flac(Source* s) : src(s), rd(s) {}
    ~Flac() override {
        for (auto& c : ch) if (c) heap::kfree(c);
        if (pcm) heap::kfree(pcm);
        if (fbuf) heap::kfree(fbuf);
    }

    static u32 be24(const u8* p) { return ((u32)p[0] << 16) | ((u32)p[1] << 8) | p[2]; }

    bool init() {
        u8 h[10];
        u64 start = 0;
        if (src->readAt(0, h, 10) == 10 && !memcmp(h, "ID3", 3))
            start = 10 + (((u32)(h[6] & 0x7F) << 21) | ((u32)(h[7] & 0x7F) << 14) | ((u32)(h[8] & 0x7F) << 7) | (h[9] & 0x7F));
        rd.seek(start);
        u8 m[4];
        if (rd.read(m, 4) != 4 || memcmp(m, "fLaC", 4)) return false;
        bool last = false, info = false;
        while (!last) {
            u8 bh[4];
            if (rd.read(bh, 4) != 4) return false;
            last = bh[0] & 0x80;
            u32 type = bh[0] & 0x7F, len = be24(bh + 1);
            if (type == 0 && len >= 34) {
                u8 s[34];
                rd.read(s, 34);
                rd.skip(len - 34);
                minBlock = (s[0] << 8) | s[1];
                maxBlock = (s[2] << 8) | s[3];
                maxFrame = be24(s + 7);
                rate = ((u32)s[10] << 12) | ((u32)s[11] << 4) | (s[12] >> 4);
                channels = ((s[12] >> 1) & 7) + 1;
                bps = (((s[12] & 1) << 4) | (s[13] >> 4)) + 1;
                totalFrames = ((u64)(s[13] & 15) << 32) | ((u32)s[14] << 24) | ((u32)s[15] << 16) | ((u32)s[16] << 8) | s[17];
                info = true;
            } else rd.skip(len);
        }
        if (!info || !rate || !maxBlock) return false;
        firstFrame = rd.tell();
        format = "FLAC";
        if (totalFrames) kbps = (u32)((rd.size() - firstFrame) * 8 * rate / totalFrames / 1000);
        for (int c = 0; c < channels; ++c) { ch[c] = static_cast<i32*>(heap::kmalloc(sizeof(i32) * (maxBlock + 16))); if (!ch[c]) return false; }
        pcm = static_cast<i16*>(heap::kmalloc(sizeof(i16) * 2 * (maxBlock + 16)));
        fcap = maxFrame ? maxFrame + 64 : 1 << 20;
        if (fcap < 64 * 1024) fcap = 64 * 1024;
        fbuf = static_cast<u8*>(heap::kmalloc(fcap));
        return pcm && fbuf;
    }

    bool residual(BitR& b, i32* out, u32 block, u32 order) {
        u32 method = b.get(2);
        if (method > 1) return false;
        u32 pbits = method ? 5 : 4, esc = method ? 31 : 15;
        u32 porder = b.get(4);
        u32 parts = 1u << porder;
        u32 k = 0;
        for (u32 p = 0; p < parts; ++p) {
            u32 n = (block >> porder) - (p == 0 ? order : 0);
            if ((block >> porder) < (p == 0 ? order : 0)) return false;
            u32 param = b.get((int)pbits);
            if (param == esc) {
                u32 raw = b.get(5);
                for (u32 i = 0; i < n; ++i) out[k++] = b.sget((int)raw);
            } else {
                for (u32 i = 0; i < n; ++i) {
                    u32 q = b.unary();
                    u32 v = (q << param) | (param ? b.get((int)param) : 0);
                    out[k++] = (i32)(v >> 1) ^ -(i32)(v & 1);
                }
            }
            if (b.over) return false;
        }
        return true;
    }

    bool subframe(BitR& b, i32* out, u32 block, u32 sbps) {
        if (b.get(1)) return false;
        u32 type = b.get(6);
        u32 wasted = 0;
        if (b.get(1)) wasted = b.unary() + 1;
        sbps -= wasted;
        if (type == 0) {
            i32 v = b.sget((int)sbps);
            for (u32 i = 0; i < block; ++i) out[i] = v;
        } else if (type == 1) {
            for (u32 i = 0; i < block; ++i) out[i] = b.sget((int)sbps);
        } else if (type >= 8 && type <= 12) {
            u32 order = type & 7;
            if (order > block) return false;
            for (u32 i = 0; i < order; ++i) out[i] = b.sget((int)sbps);
            if (!residual(b, out + order, block, order)) return false;
            for (u32 i = order; i < block; ++i) {
                i32 r = out[i];
                switch (order) {
                    case 1: out[i] = r + out[i - 1]; break;
                    case 2: out[i] = r + 2 * out[i - 1] - out[i - 2]; break;
                    case 3: out[i] = r + 3 * out[i - 1] - 3 * out[i - 2] + out[i - 3]; break;
                    case 4: out[i] = r + 4 * out[i - 1] - 6 * out[i - 2] + 4 * out[i - 3] - out[i - 4]; break;
                    default: break;
                }
            }
        } else if (type >= 32) {
            u32 order = (type & 31) + 1;
            if (order > block) return false;
            for (u32 i = 0; i < order; ++i) out[i] = b.sget((int)sbps);
            u32 prec = b.get(4) + 1;
            if (prec == 16) return false;
            i32 shift = b.sget(5);
            if (shift < 0) return false;
            i32 coef[32];
            for (u32 i = 0; i < order; ++i) coef[i] = b.sget((int)prec);
            if (!residual(b, out + order, block, order)) return false;
            for (u32 i = order; i < block; ++i) {
                i64 s = 0;
                for (u32 j = 0; j < order; ++j) s += (i64)coef[j] * out[i - 1 - j];
                out[i] += (i32)(s >> shift);
            }
        } else return false;
        if (wasted) for (u32 i = 0; i < block; ++i) out[i] <<= wasted;
        return !b.over;
    }

    int frame() {
        for (int guard = 0; guard < (1 << 20); ++guard) {
            int a = rd.byte();
            if (a < 0) return 0;
            if (a != 0xFF) continue;
            int b2 = rd.byte();
            if (b2 < 0) return 0;
            if ((b2 & 0xFE) != 0xF8) { if (b2 == 0xFF) rd.seek(rd.tell() - 1); continue; }
            u64 at = rd.tell() - 2;
            int r = frameAt(at);
            if (r != -1) return r;
            rd.seek(at + 1);
        }
        return 0;
    }

    int frameAt(u64 at) {
        rd.seek(at);
        u64 left = rd.size() - at;
        u64 want = left < fcap ? left : fcap;

        const u8* p = rd.peek(want < 65536 ? want : 65536);
        u64 have = want < 65536 ? want : 65536;
        if (!p) return 0;
        if (have < want) { rd.seek(at); rd.read(fbuf, want); rd.seek(at); p = fbuf; have = want; }
        BitR b{ p, have };
        b.get(16);
        u32 bsCode = b.get(4), srCode = b.get(4), chAsg = b.get(4), ssCode = b.get(3);
        if (b.get(1)) return -1;

        u32 c0 = b.get(8);
        int extra = 0;
        if (c0 & 0x80) { if ((c0 & 0xE0) == 0xC0) extra = 1; else if ((c0 & 0xF0) == 0xE0) extra = 2; else if ((c0 & 0xF8) == 0xF0) extra = 3;
                         else if ((c0 & 0xFC) == 0xF8) extra = 4; else if ((c0 & 0xFE) == 0xFC) extra = 5; else if (c0 == 0xFE) extra = 6; else return -1; }
        for (int i = 0; i < extra; ++i) if ((b.get(8) & 0xC0) != 0x80) return -1;
        u32 block;
        if (bsCode == 0) return -1;
        else if (bsCode == 1) block = 192;
        else if (bsCode <= 5) block = 576u << (bsCode - 2);
        else if (bsCode == 6) block = b.get(8) + 1;
        else if (bsCode == 7) block = b.get(16) + 1;
        else block = 256u << (bsCode - 8);
        if (srCode == 12) b.get(8); else if (srCode == 13 || srCode == 14) b.get(16); else if (srCode == 15) return -1;

        u64 hdrEnd = b.pos / 8;
        u8 crc = 0;
        for (u64 i = 0; i < hdrEnd; ++i) {
            crc ^= p[i];
            for (int k = 0; k < 8; ++k) crc = (u8)((crc & 0x80) ? (crc << 1) ^ 0x07 : crc << 1);
        }
        if (crc != (u8)b.get(8)) return -1;
        if (block > maxBlock + 16 || block == 0) return -1;
        static const u8 SS[8] = { 0, 8, 12, 0, 16, 20, 24, 32 };
        u32 fbps = ssCode ? SS[ssCode] : bps;
        if (!fbps) return -1;
        int nch = chAsg < 8 ? (int)chAsg + 1 : 2;
        if (nch > channels || nch > 8) return -1;
        for (int c = 0; c < nch; ++c) {
            u32 sb = fbps;
            if ((chAsg == 8 && c == 1) || (chAsg == 9 && c == 0) || (chAsg == 10 && c == 1)) ++sb;
            if (!subframe(b, ch[c], block, sb)) return -1;
        }
        b.align();
        b.get(16);
        if (b.over) return -1;

        i32* L = ch[0]; i32* R = nch > 1 ? ch[1] : ch[0];
        if (chAsg == 8) for (u32 i = 0; i < block; ++i) R[i] = L[i] - R[i];
        else if (chAsg == 9) for (u32 i = 0; i < block; ++i) L[i] += R[i];
        else if (chAsg == 10) for (u32 i = 0; i < block; ++i) { i32 m = L[i] * 2 | (R[i] & 1), s = R[i]; L[i] = (m + s) >> 1; R[i] = (m - s) >> 1; }
        int sh = (int)fbps - 16;
        for (u32 i = 0; i < block; ++i) {
            i32 l = sh >= 0 ? L[i] >> sh : L[i] << -sh;
            i32 r = sh >= 0 ? R[i] >> sh : R[i] << -sh;
            pcm[i * 2] = (i16)(l > 32767 ? 32767 : l < -32768 ? -32768 : l);
            pcm[i * 2 + 1] = (i16)(r > 32767 ? 32767 : r < -32768 ? -32768 : r);
        }
        pcmLen = (int)block; pcmPos = 0;
        rd.seek(at + b.pos / 8);
        return 1;
    }

    int decode(i16* out, int max) override {
        int done = 0;
        while (done < max) {
            if (pcmPos >= pcmLen) {
                if (frame() <= 0) return done;
                if (skip) { u64 s = skip < (u64)pcmLen ? skip : (u64)pcmLen; pcmPos = (int)s; skip -= s; }
                continue;
            }
            int n = pcmLen - pcmPos;
            if (n > max - done) n = max - done;
            memcpy(out + done * 2, pcm + pcmPos * 2, (u64)n * 4);
            pcmPos += n; done += n; framesOut += (u64)n;
        }
        return done;
    }

    bool seek(u64 target) override {
        if (!totalFrames) return false;
        if (target >= totalFrames) target = totalFrames - 1;
        u64 len = rd.size() - firstFrame;
        u64 pos = firstFrame + (u64)((double)target / (double)totalFrames * (double)len);

        u64 back = (u64)maxBlock * 8;
        pos = pos > firstFrame + back ? pos - back : firstFrame;
        for (int attempt = 0; attempt < 8; ++attempt) {
            rd.seek(pos);
            pcmPos = pcmLen = 0;
            u64 sampleNo;
            u64 at;
            if (!findFrame(pos, at, sampleNo)) return false;
            if (sampleNo > target) {
                if (at <= firstFrame) { rd.seek(firstFrame); skip = target; framesOut = 0; return true; }
                u64 d = (at - firstFrame) / 2 + 1;
                pos = at - d < firstFrame ? firstFrame : at - d;
                continue;
            }
            rd.seek(at);
            skip = target - sampleNo;
            framesOut = sampleNo;
            return true;
        }
        rd.seek(firstFrame); skip = target; framesOut = 0;
        return true;
    }

    bool findFrame(u64 pos, u64& at, u64& sampleNo) {
        rd.seek(pos);
        for (int guard = 0; guard < (1 << 22); ++guard) {
            int a = rd.byte();
            if (a < 0) return false;
            if (a != 0xFF) continue;
            u64 here = rd.tell() - 1;
            const u8* p = rd.peek(15);
            if (!p) return false;
            if ((p[0] & 0xFE) != 0xF8) continue;
            bool variable = p[0] & 1;

            BitR b{ p - 1, 16 };
            (void)b;
            u8 hb[16]; hb[0] = 0xFF; memcpy(hb + 1, p, 15);
            BitR h{ hb, 16 };
            h.get(16);
            u32 bsCode = h.get(4), srCode = h.get(4); h.get(4); h.get(3);
            if (h.get(1) || bsCode == 0 || srCode == 15) continue;
            u32 c0 = h.get(8);
            int extra = 0;
            u64 num;
            if (!(c0 & 0x80)) num = c0;
            else if ((c0 & 0xE0) == 0xC0) { extra = 1; num = c0 & 0x1F; }
            else if ((c0 & 0xF0) == 0xE0) { extra = 2; num = c0 & 0x0F; }
            else if ((c0 & 0xF8) == 0xF0) { extra = 3; num = c0 & 0x07; }
            else if ((c0 & 0xFC) == 0xF8) { extra = 4; num = c0 & 0x03; }
            else if ((c0 & 0xFE) == 0xFC) { extra = 5; num = c0 & 0x01; }
            else if (c0 == 0xFE) { extra = 6; num = 0; }
            else continue;
            bool bad = false;
            for (int i = 0; i < extra; ++i) { u32 c = h.get(8); if ((c & 0xC0) != 0x80) bad = true; num = (num << 6) | (c & 0x3F); }
            if (bad) continue;
            if (bsCode == 6) h.get(8); else if (bsCode == 7) h.get(16);
            if (srCode == 12) h.get(8); else if (srCode == 13 || srCode == 14) h.get(16);
            u64 hdrEnd = h.pos / 8;
            u8 crc = 0;
            for (u64 i = 0; i < hdrEnd; ++i) { crc ^= hb[i]; for (int k = 0; k < 8; ++k) crc = (u8)((crc & 0x80) ? (crc << 1) ^ 0x07 : crc << 1); }
            if (crc != (u8)h.get(8)) continue;
            at = here;
            sampleNo = variable ? num : num * (minBlock ? minBlock : maxBlock);
            return true;
        }
        return false;
    }
};
}

Decoder* openFlac(Source* s) {
    Flac* d = new Flac(s);
    if (d->init()) return d;
    delete d;
    return nullptr;
}
}
