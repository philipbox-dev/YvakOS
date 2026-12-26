// ЫвакОС - декодер MP3 (MPEG-1/2/2.5 Audio Layer III).

#include "media.hpp"
#include "../mem/heap.hpp"
#include "../lib/string.h"
#include "../lib/new.hpp"
#include "../ai/mathf.hpp"
#include "mp3tables.inc"

namespace yvak::media {
using namespace yvak;

namespace {
constexpr float PI = 3.14159265358979323846f;

struct HuffTree { u16 node[512][2]; int n; };
HuffTree* g_huff = nullptr;
HuffTree g_quadA;
float g_pow43[8207];
float g_ca[8], g_cs[8];
float g_winLong[4][36];
float g_winShort[12];
float g_imdctLong[18][36];
float g_imdctShort[6][12];
float g_synthN[64][32];
float g_D[512];
float g_isTanL[7], g_isTanR[7];

constexpr int QS = 28, QC = 30;
i32 g_cwLong[4][18][36];
i32 g_cwShort[6][12];
i32 g_synthNQ[64][32];
i32 g_DQ[512];
i32 g_caQ[8], g_csQ[8];
inline i32 toQ(float v) { double d = (double)v * (double)(1 << QC); return (i32)(d < 0 ? d - 0.5 : d + 0.5); }
bool g_ready = false;

void treeAdd(HuffTree& t, u32 code, int len, u16 sym) {
    int cur = 0;
    for (int b = len - 1; b >= 0; --b) {
        int bit = (code >> b) & 1;
        if (b == 0) { t.node[cur][bit] = 0x8000 | sym; return; }
        u16 nx = t.node[cur][bit];
        if (!nx || (nx & 0x8000)) { nx = (u16)t.n++; t.node[cur][bit] = nx; t.node[nx][0] = t.node[nx][1] = 0; }
        cur = nx;
    }
}

void initTables() {
    if (g_ready) return;
    g_huff = static_cast<HuffTree*>(heap::kmalloc(sizeof(HuffTree) * 15));

    int p = 0;
    for (int t = 0; t < 15; ++t) {
        HuffTree& tr = g_huff[t];
        tr.n = 1; tr.node[0][0] = tr.node[0][1] = 0;
        u32 c = 0;
        for (int i = 0; i < MP3_HUFF_SIZES[t]; ++i, ++p) {
            int L = MP3_HUFF_LENS[p];
            treeAdd(tr, c >> (20 - L), L, MP3_HUFF_SYMS[p]);
            c += 1u << (20 - L);
        }
    }

    static const u8 qc[16] = { 1, 5, 4, 5, 6, 5, 4, 4, 7, 3, 6, 0, 7, 2, 3, 1 };
    static const u8 ql[16] = { 1, 4, 4, 5, 4, 6, 5, 6, 4, 5, 5, 6, 5, 6, 6, 6 };
    g_quadA.n = 1; g_quadA.node[0][0] = g_quadA.node[0][1] = 0;
    for (int i = 0; i < 16; ++i) treeAdd(g_quadA, qc[i], ql[i], (u16)i);
    for (int i = 0; i < 8207; ++i) g_pow43[i] = i ? (float)ai::powd((double)i, 4.0 / 3.0) : 0.0f;
    static const float ci[8] = { -0.6f, -0.535f, -0.33f, -0.185f, -0.095f, -0.041f, -0.0142f, -0.0037f };
    for (int i = 0; i < 8; ++i) { float sq = ai::sqrtf_(1.0f + ci[i] * ci[i]); g_cs[i] = 1.0f / sq; g_ca[i] = ci[i] / sq; }
    auto sinf = [](float x) { float s, c; ai::sincosf_(x, s, c); return s; };
    auto cosf = [](float x) { float s, c; ai::sincosf_(x, s, c); return c; };
    for (int i = 0; i < 36; ++i) g_winLong[0][i] = sinf(PI / 36 * (i + 0.5f));
    for (int i = 0; i < 36; ++i) {
        float v;
        if (i < 18) v = sinf(PI / 36 * (i + 0.5f));
        else if (i < 24) v = 1;
        else if (i < 30) v = sinf(PI / 12 * (i - 18 + 0.5f));
        else v = 0;
        g_winLong[1][i] = v;
        float w;
        if (i < 6) w = 0;
        else if (i < 12) w = sinf(PI / 12 * (i - 6 + 0.5f));
        else if (i < 18) w = 1;
        else w = sinf(PI / 36 * (i + 0.5f));
        g_winLong[3][i] = w;
    }
    for (int i = 0; i < 12; ++i) g_winShort[i] = sinf(PI / 12 * (i + 0.5f));
    for (int k = 0; k < 18; ++k) for (int i = 0; i < 36; ++i) g_imdctLong[k][i] = cosf(PI / 72 * (2 * i + 1 + 18) * (2 * k + 1));
    for (int k = 0; k < 6; ++k) for (int i = 0; i < 12; ++i) g_imdctShort[k][i] = cosf(PI / 24 * (2 * i + 1 + 6) * (2 * k + 1));
    for (int i = 0; i < 64; ++i) for (int k = 0; k < 32; ++k) g_synthN[i][k] = cosf((16 + i) * (2 * k + 1) * PI / 64);
    for (int i = 0; i < 257; ++i) {
        float v = MP3_ENWINDOW[i] / 65536.0f;
        g_D[i] = v;
        if (i & 63) v = -v;
        if (i) g_D[512 - i] = v;
    }
    for (int i = 0; i < 7; ++i) {
        float t = sinf(i * PI / 12), c = cosf(i * PI / 12);
        float k = c != 0 ? t / c : 1e9f;
        if (i == 6) { g_isTanL[i] = 1; g_isTanR[i] = 0; }
        else { g_isTanL[i] = k / (1 + k); g_isTanR[i] = 1 / (1 + k); }
    }
    for (int bt = 0; bt < 4; ++bt)
        for (int k = 0; k < 18; ++k) for (int i = 0; i < 36; ++i) g_cwLong[bt][k][i] = toQ(g_imdctLong[k][i] * g_winLong[bt == 2 ? 0 : bt][i]);
    for (int k = 0; k < 6; ++k) for (int i = 0; i < 12; ++i) g_cwShort[k][i] = toQ(g_imdctShort[k][i] * g_winShort[i]);
    for (int i = 0; i < 64; ++i) for (int k = 0; k < 32; ++k) g_synthNQ[i][k] = toQ(g_synthN[i][k]);
    for (int i = 0; i < 512; ++i) g_DQ[i] = toQ(g_D[i]);
    for (int i = 0; i < 8; ++i) { g_caQ[i] = toQ(g_ca[i]); g_csQ[i] = toQ(g_cs[i]); }
    g_ready = true;
}

inline float pow2q(int e4) {
    static const float frac[4] = { 1.0f, 1.18920711500272f, 1.41421356237310f, 1.68179283050743f };
    int n = e4 >> 2;
    float f = frac[e4 & 3];
    if (n < -126) return 0.0f;
    if (n > 127) n = 127;
    union { u32 u; float f; } v; v.u = (u32)(n + 127) << 23;
    return f * v.f;
}

struct Bits {
    const u8* p; u32 end; u32 pos;
    u32 get(int n) {
        u32 v = 0;
        for (int i = 0; i < n; ++i) {
            u32 bit = pos < end ? (p[pos >> 3] >> (7 - (pos & 7))) & 1 : 0;
            v = (v << 1) | bit; ++pos;
        }
        return v;
    }
    u32 get1() { u32 bit = pos < end ? (p[pos >> 3] >> (7 - (pos & 7))) & 1 : 0; ++pos; return bit; }
};

int huffDecode(Bits& b, const HuffTree& t) {
    int cur = 0;
    for (int guard = 0; guard < 24; ++guard) {
        u16 nx = t.node[cur][b.get1()];
        if (nx & 0x8000) return nx & 0xFF;
        if (!nx) return 0;
        cur = nx;
    }
    return 0;
}

const u16 BR[2][15] = {
    { 0, 32, 40, 48, 56, 64, 80, 96, 112, 128, 160, 192, 224, 256, 320 },
    { 0, 8, 16, 24, 32, 40, 48, 56, 64, 80, 96, 112, 128, 144, 160 },
};
const u32 SR[3] = { 44100, 48000, 32000 };
const u8 PRETAB[22] = { 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 2, 2, 3, 3, 3, 2, 0 };
const u8 SLEN[2][16] = { { 0, 0, 0, 0, 3, 1, 1, 1, 2, 2, 2, 3, 3, 3, 4, 4 }, { 0, 1, 2, 3, 0, 1, 2, 3, 1, 2, 3, 1, 2, 3, 2, 3 } };
const u8 LSF_NSF[6][3][4] = {
    { { 6, 5, 5, 5 }, { 9, 9, 9, 9 }, { 6, 9, 9, 9 } },
    { { 6, 5, 7, 3 }, { 9, 9, 12, 6 }, { 6, 9, 12, 6 } },
    { { 11, 10, 0, 0 }, { 18, 18, 0, 0 }, { 15, 18, 0, 0 } },
    { { 7, 7, 7, 0 }, { 12, 12, 12, 0 }, { 6, 15, 12, 0 } },
    { { 6, 6, 6, 3 }, { 12, 9, 9, 6 }, { 6, 12, 9, 6 } },
    { { 8, 8, 5, 0 }, { 15, 12, 9, 0 }, { 6, 18, 9, 0 } },
};

struct Gran {
    u32 part23, bigValues, globalGain, sfCompress;
    bool winSwitch, mixed;
    u32 blockType, table[3], subGain[3], r0count, r1count;
    bool preflag, sfScale, count1B;

    u8 sf[40];
    u8 sfMaxLsf[40];
    int longEnd, shortStart;
};

class Mp3 : public Decoder {
public:
    Source* src;
    Reader rd;
    u64 dataStart = 0, dataEnd = 0;

    u64 xingFrames = 0, xingBytes = 0;
    u8 toc[100]; bool hasToc = false;
    u32 encDelay = 0, encPad = 0;

    int lsf = 0, mpeg25 = 0, sri = 0, nch = 0;
    u32 samplesPerFrame = 1152;
    u8 res[8192]; int resLen = 0;
    i32 overlap[2][32][18];
    i32 V[2][1024]; int voff[2] = { 0, 0 };
    float xr[2][576];
    int nonzero[2];
    i16 pcm[1152 * 2]; int pcmPos = 0, pcmLen = 0;
    u64 framesOut = 0;
    u64 skipOut = 0;
    u64 limitOut = ~0ull;
    int warmup = 0;

    explicit Mp3(Source* s) : src(s), rd(s) {}

    bool init() {
        initTables();
        if (!g_huff) return false;
        u64 sz = src->size();
        dataStart = 0; dataEnd = sz;
        u8 h[10];
        if (src->readAt(0, h, 10) == 10 && !memcmp(h, "ID3", 3)) {
            u32 tag = ((u32)(h[6] & 0x7F) << 21) | ((u32)(h[7] & 0x7F) << 14) | ((u32)(h[8] & 0x7F) << 7) | (h[9] & 0x7F);
            dataStart = 10 + tag + ((h[5] & 0x10) ? 10 : 0);
        }
        u8 t[3];
        if (sz > 128 && src->readAt(sz - 128, t, 3) == 3 && !memcmp(t, "TAG", 3)) dataEnd = sz - 128;
        rd.seek(dataStart);

        u64 first = 0; u32 hdr = 0;
        if (!syncFrom(dataStart, 64 * 1024, first, hdr)) return false;
        parseHeaderInfo(hdr);
        format = "MP3";
        channels = nch;

        u8 fr[2048];
        u32 flen = frameLen(hdr);
        u64 got = (u64)src->readAt(first, fr, flen < sizeof(fr) ? flen : sizeof(fr));
        u32 sideLen = lsf ? (nch == 1 ? 9 : 17) : (nch == 1 ? 17 : 32);
        u32 xo = 4 + ((hdr >> 16) & 1 ? 0 : 2) + sideLen;
        bool xing = false;
        if (got > xo + 16 && (!memcmp(fr + xo, "Xing", 4) || !memcmp(fr + xo, "Info", 4))) {
            xing = true;
            u32 flags = rd32be(fr + xo + 4);
            u32 o = xo + 8;
            if (flags & 1) { xingFrames = rd32be(fr + o); o += 4; }
            if (flags & 2) { xingBytes = rd32be(fr + o); o += 4; }
            if ((flags & 4) && o + 100 <= got) { memcpy(toc, fr + o, 100); hasToc = true; o += 100; }
            if (flags & 8) o += 4;

            bool printable = o + 24 <= got;
            for (int i = 0; printable && i < 4; ++i) printable = fr[o + i] >= 32 && fr[o + i] < 127;
            if (printable) {
                const u8* q = fr + o + 21;
                encDelay = ((u32)q[0] << 4) | (q[1] >> 4);
                encPad = ((u32)(q[1] & 15) << 8) | q[2];
            }
        } else if (got > 4 + 32 + 26 && !memcmp(fr + 4 + 32, "VBRI", 4)) {
            xingFrames = rd32be(fr + 4 + 32 + 14);
            xingBytes = rd32be(fr + 4 + 32 + 10);
            xing = true;
        }
        dataFirst = xing ? first + flen : first;
        if (xingFrames) {
            totalFrames = xingFrames * samplesPerFrame;
            u64 bytes = xingBytes ? xingBytes : dataEnd - first;
            kbps = totalFrames ? (u32)(bytes * 8 * rate / totalFrames / 1000) : 0;
        } else {
            kbps = BR[lsf][(hdr >> 12) & 15];
            if (kbps) totalFrames = (dataEnd - first) * 8 / kbps * rate / 1000;
        }

        skipOut = encDelay + 529;
        if (xingFrames && totalFrames > encDelay + encPad) { totalFrames -= encDelay + encPad; limitOut = totalFrames; }
        restart(dataFirst);
        return true;
    }
    u64 dataFirst = 0;

    static u32 rd32be(const u8* p) { return ((u32)p[0] << 24) | ((u32)p[1] << 16) | ((u32)p[2] << 8) | p[3]; }

    static bool validHeader(u32 h) {
        if ((h & 0xFFE00000u) != 0xFFE00000u) return false;
        if (((h >> 19) & 3) == 1) return false;
        if (((h >> 17) & 3) != 1) return false;
        u32 br = (h >> 12) & 15, sr = (h >> 10) & 3;
        if (br == 0 || br == 15 || sr == 3) return false;
        return true;
    }
    static u32 frameLenOf(u32 h) {
        int ver = (h >> 19) & 3;
        int lsf_ = ver != 3;
        u32 sr = SR[(h >> 10) & 3] >> (ver == 3 ? 0 : ver == 2 ? 1 : 2);
        u32 br = BR[lsf_][(h >> 12) & 15] * 1000;
        u32 pad = (h >> 9) & 1;
        return (lsf_ ? 72 : 144) * br / sr + pad;
    }
    u32 frameLen(u32 h) { return frameLenOf(h); }

    void parseHeaderInfo(u32 h) {
        int ver = (h >> 19) & 3;
        lsf = ver != 3; mpeg25 = ver == 0;
        int s = (h >> 10) & 3;
        sri = s + (lsf ? 3 : 0) + (mpeg25 ? 3 : 0);
        rate = SR[s] >> (ver == 3 ? 0 : ver == 2 ? 1 : 2);
        nch = ((h >> 6) & 3) == 3 ? 1 : 2;
        samplesPerFrame = lsf ? 576 : 1152;
    }

    bool syncFrom(u64 pos, u64 limit, u64& at, u32& hdr) {
        u8 b[4];
        for (u64 p = pos; p < pos + limit && p + 4 <= dataEnd; ++p) {
            if (src->readAt(p, b, 4) != 4) return false;
            if (b[0] != 0xFF || (b[1] & 0xE0) != 0xE0) continue;
            u32 h = rd32be(b);
            if (!validHeader(h)) continue;
            u32 fl = frameLenOf(h);
            if (p + fl + 4 <= dataEnd) {
                u8 n[4];
                if (src->readAt(p + fl, n, 4) != 4) return false;
                u32 h2 = rd32be(n);
                if (!validHeader(h2) || ((h2 ^ h) & 0xFFFE0C00u)) continue;
            }
            at = p; hdr = h;
            return true;
        }
        return false;
    }

    void restart(u64 pos) {
        rd.seek(pos);
        resLen = 0;
        memset(overlap, 0, sizeof(overlap));
        memset(V, 0, sizeof(V));
        voff[0] = voff[1] = 0;
        pcmPos = pcmLen = 0;
    }

    u32 mainDataBegin = 0;
    u32 scfsi[2] = { 0, 0 };
    Gran gr[2][2];
    u32 modeExt = 0, mode = 0;

    bool parseSide(Bits& b) {
        int ngr = lsf ? 1 : 2;
        if (lsf) { mainDataBegin = b.get(8); b.get(nch == 1 ? 1 : 2); }
        else { mainDataBegin = b.get(9); b.get(nch == 1 ? 5 : 3); for (int c = 0; c < nch; ++c) scfsi[c] = b.get(4); }
        for (int g = 0; g < ngr; ++g)
            for (int c = 0; c < nch; ++c) {
                Gran& G = gr[g][c];
                G.part23 = b.get(12);
                G.bigValues = b.get(9);
                if (G.bigValues > 288) G.bigValues = 288;
                G.globalGain = b.get(8);
                G.sfCompress = b.get(lsf ? 9 : 4);
                G.winSwitch = b.get1();
                if (G.winSwitch) {
                    G.blockType = b.get(2);
                    if (!G.blockType) return false;
                    G.mixed = b.get1();
                    for (int i = 0; i < 2; ++i) G.table[i] = b.get(5);
                    G.table[2] = 0;
                    for (int i = 0; i < 3; ++i) G.subGain[i] = b.get(3);
                } else {
                    G.blockType = 0; G.mixed = false;
                    for (int i = 0; i < 3; ++i) G.table[i] = b.get(5);
                    G.r0count = b.get(4); G.r1count = b.get(3);
                    G.subGain[0] = G.subGain[1] = G.subGain[2] = 0;
                }
                G.preflag = lsf ? false : b.get1();
                G.sfScale = b.get1();
                G.count1B = b.get1();
                if (G.blockType == 2) {
                    if (G.mixed) { G.longEnd = sri != 8 ? 8 : 6; G.shortStart = 3; }
                    else { G.longEnd = 0; G.shortStart = 0; }
                } else { G.longEnd = 22; G.shortStart = 13; }
            }
        return true;
    }

    void readScalefactors(Bits& b, int g, int c) {
        Gran& G = gr[g][c];
        for (int i = 0; i < 40; ++i) { G.sf[i] = 0; G.sfMaxLsf[i] = 255; }
        if (!lsf) {
            u32 s1 = SLEN[0][G.sfCompress], s2 = SLEN[1][G.sfCompress];
            if (G.blockType == 2) {
                int n = G.mixed ? 17 : 18, j = 0;
                for (int i = 0; i < n; ++i) G.sf[j++] = (u8)b.get(s1);
                for (int i = 0; i < 18; ++i) G.sf[j++] = (u8)b.get(s2);
            } else {
                static const int grp[5] = { 0, 6, 11, 16, 21 };
                for (int k = 0; k < 4; ++k) {
                    u32 sl = k < 2 ? s1 : s2;
                    bool reuse = g == 1 && (scfsi[c] & (8 >> k));
                    for (int i = grp[k]; i < grp[k + 1]; ++i) G.sf[i] = reuse ? gr[0][c].sf[i] : (u8)b.get(sl);
                }
            }
            return;
        }

        u32 sfc = G.sfCompress, slen[4] = { 0, 0, 0, 0 };
        int tbl;
        bool isCh = (modeExt & 1) && c == 1;
        if (isCh) {
            sfc >>= 1;
            if (sfc < 180) { slen[0] = sfc / 36; slen[1] = (sfc % 36) / 6; slen[2] = (sfc % 36) % 6; tbl = 3; }
            else if (sfc < 244) { sfc -= 180; slen[0] = (sfc % 64) >> 4; slen[1] = (sfc % 16) >> 2; slen[2] = sfc % 4; tbl = 4; }
            else { sfc -= 244; slen[0] = sfc / 3; slen[1] = sfc % 3; tbl = 5; }
        } else {
            if (sfc < 400) { slen[0] = (sfc >> 4) / 5; slen[1] = (sfc >> 4) % 5; slen[2] = (sfc % 16) >> 2; slen[3] = sfc % 4; tbl = 0; }
            else if (sfc < 500) { sfc -= 400; slen[0] = (sfc >> 2) / 5; slen[1] = (sfc >> 2) % 5; slen[2] = sfc % 4; tbl = 1; }
            else { sfc -= 500; slen[0] = sfc / 3; slen[1] = sfc % 3; tbl = 2; G.preflag = true; }
        }
        int bi = G.blockType == 2 ? (G.mixed ? 2 : 1) : 0;
        int j = 0;
        for (int k = 0; k < 4; ++k) {
            int n = LSF_NSF[tbl][bi][k];
            for (int i = 0; i < n && j < 40; ++i, ++j) {
                G.sf[j] = slen[k] ? (u8)b.get(slen[k]) : 0;
                G.sfMaxLsf[j] = (u8)((1u << slen[k]) - 1);
            }
        }
    }

    int is_[576];

    void readHuffman(Bits& b, int g, int c, u32 part23End) {
        Gran& G = gr[g][c];
        const u8* bl = MP3_BAND_LONG + sri * 22;
        int bigEnd = (int)G.bigValues * 2;
        int r0, r1;
        if (G.winSwitch) {
            if (G.blockType == 2 && !G.mixed) r0 = 36;
            else r0 = sri <= 2 ? 36 : sri != 8 ? 54 : 108;
            r1 = 576;
        } else {
            int a = 0, k;
            for (k = 0; k <= (int)G.r0count && k < 22; ++k) a += bl[k];
            r0 = a;
            int l = (int)G.r0count + (int)G.r1count + 2;
            if (l > 22) l = 22;
            a = 0;
            for (k = 0; k < l; ++k) a += bl[k];
            r1 = a;
        }
        if (r0 > bigEnd) r0 = bigEnd;
        if (r1 > bigEnd) r1 = bigEnd;
        static const int8_t MAP[32] = { -1, 0, 1, 2, -2, 3, 4, 5, 6, 7, 8, 9, 10, 11, -2, 12,
                                        13, 13, 13, 13, 13, 13, 13, 13, 14, 14, 14, 14, 14, 14, 14, 14 };
        static const u8 LIN[32] = { 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0,
                                    1, 2, 3, 4, 6, 8, 10, 13, 4, 5, 6, 7, 8, 9, 11, 13 };
        int i = 0;
        for (; i < bigEnd; i += 2) {
            u32 tsel = G.table[i < r0 ? 0 : i < r1 ? 1 : 2];
            int ti = MAP[tsel];
            if (ti < 0) { is_[i] = is_[i + 1] = 0; continue; }
            int sym = huffDecode(b, g_huff[ti]);
            int x = sym >> 4, y = sym & 15;
            u32 lb = LIN[tsel];
            if (lb && x == 15) x += (int)b.get(lb);
            if (x && b.get1()) x = -x;
            if (lb && y == 15) y += (int)b.get(lb);
            if (y && b.get1()) y = -y;
            is_[i] = x; is_[i + 1] = y;
        }

        while (i + 4 <= 576 && b.pos < part23End) {
            int save = (int)b.pos;
            int v;
            if (G.count1B) v = (int)(~b.get(4) & 15);
            else v = huffDecode(b, g_quadA);
            int q[4] = { (v >> 3) & 1, (v >> 2) & 1, (v >> 1) & 1, v & 1 };
            for (int k = 0; k < 4; ++k) if (q[k] && b.get1()) q[k] = -q[k];
            if (b.pos > part23End) { b.pos = (u32)save; break; }
            for (int k = 0; k < 4; ++k) is_[i + k] = q[k];
            i += 4;
        }
        nonzero[c] = i;
        for (; i < 576; ++i) is_[i] = 0;
        b.pos = part23End;
    }

    void requantize(int g, int c) {
        Gran& G = gr[g][c];
        float* x = xr[c];
        const u8* bl = MP3_BAND_LONG + sri * 22;
        const u8* bs = MP3_BAND_SHORT + sri * 13;
        int gg = (int)G.globalGain - 210;
        int mul = G.sfScale ? 4 : 2;
        int i = 0;
        auto val = [&](int k, int e4) -> float {
            int v = is_[k];
            if (!v) return 0.0f;
            float m = g_pow43[v < 0 ? -v : v] * pow2q(e4);
            return v < 0 ? -m : m;
        };

        int sfb = 0;
        for (; sfb < G.longEnd && sfb < 22 && i < 576; ++sfb) {
            int e4 = gg - mul * ((int)G.sf[sfb] + (G.preflag ? PRETAB[sfb] : 0));
            for (int k = 0; k < bl[sfb] && i < 576; ++k, ++i) x[i] = i < nonzero[c] ? val(i, e4) : 0.0f;
        }
        if (G.blockType != 2) return;

        int j = G.longEnd;
        for (int s = G.shortStart; s < 13 && i < 576; ++s) {
            for (int w = 0; w < 3; ++w) {
                int sf = s < 12 ? G.sf[j + w] : 0;
                int e4 = gg - 8 * (int)G.subGain[w] - mul * sf;
                for (int k = 0; k < bs[s] && i < 576; ++k, ++i) x[i] = i < nonzero[c] ? val(i, e4) : 0.0f;
            }
            j += 3;
        }
    }

    void stereo(int g) {
        Gran& G0 = gr[g][0];
        Gran& G1 = gr[g][1];
        bool ms = (mode == 1) && (modeExt & 2);
        bool intensity = (mode == 1) && (modeExt & 1);
        float* L = xr[0];
        float* R = xr[1];
        int isStart = 576;
        if (intensity && G1.blockType != 2) {
            const u8* bl = MP3_BAND_LONG + sri * 22;
            int last = -1;
            for (int k = 575; k >= 0; --k) if (R[k] != 0.0f) { last = k; break; }
            int pos = 0, sfb = 0;
            while (sfb < 22 && pos + bl[sfb] <= last) { pos += bl[sfb]; ++sfb; }
            if (last >= 0) { pos += bl[sfb]; ++sfb; }
            isStart = pos;
            for (; sfb < 22; ++sfb) {
                int isPos = G1.sf[sfb < 21 ? sfb : 20];
                int isMax = lsf ? G1.sfMaxLsf[sfb < 21 ? sfb : 20] : 7;
                for (int k = 0; k < bl[sfb] && pos < 576; ++k, ++pos) {
                    if (isPos == isMax || (!lsf && isPos >= 7)) {
                        if (ms) { float m = L[pos], s = R[pos]; L[pos] = (m + s) * 0.70710678f; R[pos] = (m - s) * 0.70710678f; }
                        continue;
                    }
                    float v = L[pos];
                    if (!lsf) { L[pos] = v * g_isTanL[isPos]; R[pos] = v * g_isTanR[isPos]; }
                    else {
                        float kk = (G1.sfCompress & 1) ? 0.70710678f : 0.84089642f;
                        float f = 1.0f;
                        int p2 = isPos & 1 ? (isPos + 1) / 2 : isPos / 2;
                        for (int q = 0; q < p2; ++q) f *= kk;
                        if (isPos == 0) { L[pos] = v; R[pos] = v; }
                        else if (isPos & 1) { L[pos] = v * f; R[pos] = v; }
                        else { L[pos] = v; R[pos] = v * f; }
                    }
                }
            }
        }
        (void)G0;
        if (ms) {
            for (int k = 0; k < isStart; ++k) {
                float m = L[k], s = R[k];
                L[k] = (m + s) * 0.70710678f;
                R[k] = (m - s) * 0.70710678f;
            }
        }
    }

    float ro[576];
    i32 xq[576];

    static inline i32 mulq(i32 a, i32 b) { return (i32)(((i64)a * b) >> QC); }

    void hybrid(int g, int c, i32 out[18][32]) {
        Gran& G = gr[g][c];
        float* x = xr[c];
        const u8* bs = MP3_BAND_SHORT + sri * 13;
        if (G.blockType == 2) {
            const u8* bl = MP3_BAND_LONG + sri * 22;
            int start = 0, f0 = 0;
            for (int k = 0; k < G.longEnd; ++k) start += bl[k];
            for (int k = 0; k < G.shortStart; ++k) f0 += bs[k];
            for (int i = 0; i < start; ++i) ro[i] = x[i];
            int i = start;
            for (int s = G.shortStart; s < 13; ++s) {
                for (int w = 0; w < 3; ++w)
                    for (int k = 0; k < bs[s]; ++k, ++i) {
                        int f = f0 + k;
                        int dst = (f / 6) * 18 + w * 6 + f % 6;
                        if (dst < 576 && i < 576) ro[dst] = x[i];
                    }
                f0 += bs[s];
            }
            x = ro;
        }

        int last = -1;
        for (int i = 0; i < 576; ++i) {
            float v = x[i] * (float)(1 << QS);
            i32 q = v >= 2147483520.0f ? 2147483647 : v <= -2147483520.0f ? -2147483647 : (i32)v;
            xq[i] = q;
            if (q) last = i;
        }
        i32* xi = xq;

        int longSb = 32;
        if (G.blockType == 2) { int l = 0; const u8* bl = MP3_BAND_LONG + sri * 22; for (int k = 0; k < G.longEnd; ++k) l += bl[k]; longSb = l / 18; }
        int sbLimit = G.blockType == 2 ? (longSb ? longSb - 1 : 0) : 31;
        int aaLimit = last < 0 ? 0 : last / 18 + 1;
        if (sbLimit > aaLimit) sbLimit = aaLimit;
        for (int sb = 1; sb <= sbLimit; ++sb)
            for (int i = 0; i < 8; ++i) {
                i32 lo = xi[sb * 18 - 1 - i], hi = xi[sb * 18 + i];
                xi[sb * 18 - 1 - i] = (i32)(((i64)lo * g_csQ[i] - (i64)hi * g_caQ[i]) >> QC);
                xi[sb * 18 + i] = (i32)(((i64)hi * g_csQ[i] + (i64)lo * g_caQ[i]) >> QC);
            }

        for (int sb = 0; sb < 32; ++sb) {
            i32 z[36];
            const i32* in = xi + sb * 18;
            bool longBlk = G.blockType != 2 || sb < longSb;
            bool any = false;
            for (int k = 0; k < 18; ++k) if (in[k]) { any = true; break; }
            if (!any) for (int i = 0; i < 36; ++i) z[i] = 0;
            else if (longBlk) {
                int bt = G.blockType == 2 ? 0 : (int)G.blockType;
                const i32 (*cw)[36] = g_cwLong[bt];
                i64 acc[36];
                for (int i = 0; i < 36; ++i) acc[i] = 0;
                for (int k = 0; k < 18; ++k) {
                    i64 v = in[k];
                    if (!v) continue;
                    const i32* row = cw[k];
                    for (int i = 0; i < 36; ++i) acc[i] += v * row[i];
                }
                for (int i = 0; i < 36; ++i) z[i] = (i32)(acc[i] >> QC);
            } else {
                for (int i = 0; i < 36; ++i) z[i] = 0;
                for (int w = 0; w < 3; ++w)
                    for (int i = 0; i < 12; ++i) {
                        i64 s = 0;
                        for (int k = 0; k < 6; ++k) s += (i64)in[w * 6 + k] * g_cwShort[k][i];
                        z[6 + w * 6 + i] += (i32)(s >> QC);
                    }
            }
            i32* ov = overlap[c][sb];
            for (int i = 0; i < 18; ++i) {
                i32 v = z[i] + ov[i];
                ov[i] = z[18 + i];
                if ((sb & 1) && (i & 1)) v = -v;
                out[i][sb] = v;
            }
        }
    }

    void synth(int c, const i32* S, i16* outp, int stride) {
        int off = voff[c] = (voff[c] - 64) & 1023;
        i32* v = V[c];
        for (int i = 0; i < 64; ++i) {
            i64 s = 0;
            const i32* n = g_synthNQ[i];
            for (int k = 0; k < 32; ++k) s += (i64)n[k] * S[k];
            v[(off + i) & 1023] = (i32)(s >> QC);
        }

        constexpr int SH = QS + QC - 15;
        for (int j = 0; j < 32; ++j) {
            i64 sum = 0;
            for (int i = 0; i < 16; ++i) {
                int vi = (i >> 1) * 128 + ((i & 1) ? 96 : 0) + j;
                sum += (i64)v[(off + vi) & 1023] * g_DQ[i * 32 + j];
            }
            i64 sm = (sum + ((i64)1 << (SH - 1))) >> SH;
            if (sm > 32767) sm = 32767; else if (sm < -32768) sm = -32768;
            outp[j * stride] = (i16)sm;
        }
    }

    int decodeFrame() {
        u8 frame[2048];
        for (int tries = 0; tries < 4; ++tries) {
            u64 at = rd.tell();
            if (at + 4 > dataEnd) return 0;
            u8 hb[4];
            if (rd.read(hb, 4) != 4) return 0;
            u32 h = rd32be(hb);
            if (!validHeader(h) || frameLenOf(h) < 4) {
                u32 hh = 0; u64 p = 0;
                if (!syncFrom(at + 1, 256 * 1024, p, hh)) return 0;
                rd.seek(p);
                continue;
            }
            u32 fl = frameLenOf(h);
            if (fl > sizeof(frame)) { rd.seek(at + 1); continue; }
            memcpy(frame, hb, 4);
            if (rd.read(frame + 4, fl - 4) != fl - 4) return 0;
            parseHeaderInfo(h);
            mode = (h >> 6) & 3; modeExt = (h >> 4) & 3;
            u32 p = 4;
            if (!((h >> 16) & 1)) p += 2;
            u32 sideLen = lsf ? (nch == 1 ? 9 : 17) : (nch == 1 ? 17 : 32);
            if (p + sideLen > fl) continue;
            Bits sb{ frame + p, sideLen * 8, 0 };
            if (!parseSide(sb)) { resLen = 0; return 1; }
            p += sideLen;

            u32 mlen = fl - p;
            if (resLen + (int)mlen > (int)sizeof(res)) {
                int keep = 2048;
                if (keep > resLen) keep = resLen;
                memmove(res, res + resLen - keep, (u64)keep);
                resLen = keep;
            }
            int before = resLen;
            memcpy(res + resLen, frame + p, mlen);
            resLen += (int)mlen;
            if ((int)mainDataBegin > before) return 2;
            Bits b{ res + (before - (int)mainDataBegin), (u32)(resLen - (before - (int)mainDataBegin)) * 8, 0 };
            int ngr = lsf ? 1 : 2;
            pcmLen = 0; pcmPos = 0;
            for (int g = 0; g < ngr; ++g) {
                for (int c = 0; c < nch; ++c) {
                    u32 start = b.pos;
                    readScalefactors(b, g, c);
                    readHuffman(b, g, c, start + gr[g][c].part23);
                    requantize(g, c);
                }
                if (nch == 2) stereo(g);
                for (int c = 0; c < nch; ++c) {
                    i32 tmp[18][32];
                    hybrid(g, c, tmp);
                    for (int t = 0; t < 18; ++t) synth(c, tmp[t], pcm + (g * 576 + t * 32) * 2 + c, 2);
                }
                if (nch == 1) for (int i = 0; i < 576; ++i) pcm[(g * 576 + i) * 2 + 1] = pcm[(g * 576 + i) * 2];
            }
            pcmLen = ngr * 576;
            return 1;
        }
        return 0;
    }

    int decode(i16* out, int max) override {
        int done = 0;
        while (done < max) {
            if (framesOut >= limitOut) return done;
            if (pcmPos >= pcmLen) {
                int r = decodeFrame();
                if (r == 0) return done;
                if (r == 2) continue;
                if (warmup > 0) { --warmup; pcmPos = pcmLen; continue; }
                if (skipOut) { u64 sk = skipOut < (u64)pcmLen ? skipOut : (u64)pcmLen; pcmPos = (int)sk; skipOut -= sk; }
                continue;
            }
            int n = pcmLen - pcmPos;
            if (n > max - done) n = max - done;
            if (limitOut != ~0ull && framesOut + (u64)n > limitOut) n = (int)(limitOut - framesOut);
            memcpy(out + done * 2, pcm + pcmPos * 2, (u64)n * 4);
            pcmPos += n; done += n; framesOut += (u64)n;
        }
        return done;
    }

    bool seek(u64 frame) override {
        if (!totalFrames) return false;
        if (frame >= totalFrames) frame = totalFrames - 1;
        u64 len = dataEnd - dataFirst;
        u64 pos;
        double pct = (double)frame / (double)totalFrames;
        if (hasToc) {
            double p = pct * 100.0;
            int i = (int)p; if (i > 99) i = 99;
            double a = toc[i], b2 = i < 99 ? toc[i + 1] : 256.0;
            double x = a + (b2 - a) * (p - i);
            pos = dataFirst + (u64)(x / 256.0 * (double)(xingBytes ? xingBytes : len));
        } else pos = dataFirst + (u64)(pct * (double)len);
        u64 at; u32 h;
        if (!syncFrom(pos, 256 * 1024, at, h)) return false;
        restart(at);
        warmup = 1;
        framesOut = frame;
        skipOut = 0;
        return true;
    }
};
}

Decoder* openMp3(Source* s) {
    Mp3* d = new Mp3(s);
    if (d->init()) return d;
    delete d;
    return nullptr;
}
}
