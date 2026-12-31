// ЫвакОС - USB-камеры (класс UVC): разбор описаний, согласование потока, сборка кадров из пакетов.
// Без железа: пакеты приносит xhci.cpp, проверяет tests/test_uvc.cpp.
#pragma once
#include "../types.h"

namespace yvak::uvc {
constexpr int MAX_ALT = 16, MAX_FRAMES = 40;
constexpr int PROBE_10 = 26, PROBE_11 = 34, PROBE_15 = 48;
constexpr u8 SET_CUR = 0x01, GET_CUR = 0x81;
constexpr u16 VS_PROBE = 0x0100, VS_COMMIT = 0x0200;
constexpr u32 FPS_UNIT = 10000000;                 // интервалы кадров в долях по 100 нс

enum Kind : u8 { NONE, MJPEG, YUY2 };
struct Frame { Kind kind = NONE; u8 format = 0, index = 0; int w = 0, h = 0; u32 interval = 0; };
struct Alt { u8 alt = 0, ep = 0; int packet = 0, burst = 1, interval = 1; int bytes() const { return packet * burst; } };
struct Desc {
    int vcIf = -1, vsIf = -1;
    int version = 0x100;
    int nalt = 0, nframe = 0;
    bool bulk = false;                             // поток обычной точкой, без изохронной
    Alt alt[MAX_ALT];
    Frame frame[MAX_FRAMES];
    int probeLen() const { return version >= 0x150 ? PROBE_15 : version >= 0x110 ? PROBE_11 : PROBE_10; }
};

inline u32 le16(const u8* p) { return p[0] | (u32)p[1] << 8; }
inline u32 le32(const u8* p) { return le16(p) | le16(p + 2) << 16; }
inline void put32(u8* p, u32 v) { for (int i = 0; i < 4; ++i) p[i] = (u8)(v >> (i * 8)); }

// Самый короткий интервал не чаще 30 кадров в секунду; если таких нет, то, что камера предлагает сама.
inline u32 bestInterval(const u8* p, int len) {
    constexpr u32 FASTEST = FPS_UNIT / 30 - 100;
    u32 own = le32(p + 21), best = 0;
    int n = p[25];
    if (!n) return own < FASTEST ? FASTEST + 100 : own;
    for (int i = 0; i < n && 26 + i * 4 + 4 <= len; ++i) {
        u32 v = le32(p + 26 + i * 4);
        if (v >= FASTEST && (!best || v < best)) best = v;
    }
    return best ? best : own;
}

// Берём первый видеопоток с понятным форматом: у камер с распознаванием лица второй поток инфракрасный.
inline bool parse(const u8* cfg, int total, Desc& d) {
    d = Desc();
    int cls = 0, sub = 0, ifNo = -1, alt = 0;
    u8 format = 0;
    Kind kind = NONE;
    for (int i = 0; i + 2 <= total; ) {
        const u8* p = cfg + i;
        int len = p[0], type = p[1];
        if (len < 2 || i + len > total) break;
        i += len;
        if (type == 0x04 && len >= 9) {
            ifNo = p[2]; alt = p[3]; cls = p[5]; sub = p[6]; kind = NONE;
            if (cls == 14 && sub == 1 && d.vcIf < 0) d.vcIf = ifNo;
        } else if (cls != 14) {
            continue;
        } else if (type == 0x24 && sub == 1 && len >= 5 && p[2] == 1) {
            d.version = (int)le16(p + 3);
        } else if (type == 0x24 && sub == 2 && (d.vsIf < 0 || d.vsIf == ifNo) && len >= 4) {
            if (p[2] == 0x04 && len >= 22) { format = p[3]; kind = p[5] == 'Y' && p[6] == 'U' && p[7] == 'Y' && p[8] == '2' ? YUY2 : NONE; }
            else if (p[2] == 0x06) { format = p[3]; kind = MJPEG; }
            else if (p[2] == 0x10) kind = NONE;
            else if ((p[2] == 0x05 || p[2] == 0x07) && kind != NONE && len >= 26 && d.nframe < MAX_FRAMES) {
                Frame f;
                f.kind = kind; f.format = format; f.index = p[3];
                f.w = (int)le16(p + 5); f.h = (int)le16(p + 7);
                f.interval = bestInterval(p, len);
                if (f.w < 16 || f.h < 16 || f.w > 4096 || f.h > 4096 || !f.interval) continue;
                d.vsIf = ifNo;
                d.frame[d.nframe++] = f;
            }
        } else if (type == 0x05 && sub == 2 && ifNo == d.vsIf && len >= 7 && (p[2] & 0x80) && d.nalt < MAX_ALT) {
            int attr = p[3] & 3;
            if (attr != 1 && attr != 2) continue;
            u32 mps = le16(p + 4);
            Alt a;
            a.alt = (u8)alt; a.ep = p[2] & 15;
            a.packet = (int)(mps & 0x7FF); a.burst = (int)(mps >> 11 & 3) + 1;
            a.interval = p[6] ? p[6] : 1;
            if (a.burst > 3 || !a.packet || !a.ep) continue;
            d.bulk = attr == 2;
            d.alt[d.nalt++] = a;
        }
    }
    return d.nframe > 0 && d.nalt > 0;
}

// Лучший кадр не больше maxW x maxH. Сжатый важнее: несжатый 1280x720 через USB 2.0 идёт рывками.
inline int pick(const Desc& d, int maxW, int maxH) {
    int best = -1;
    i64 top = -1;
    for (int i = 0; i < d.nframe; ++i) {
        const Frame& f = d.frame[i];
        if (f.w > maxW || f.h > maxH || (f.kind == YUY2 && f.w * f.h > 640 * 480)) continue;
        i64 score = (f.kind == MJPEG ? 1ll << 40 : 0) + (i64)f.w * f.h * 64 + (f.interval <= FPS_UNIT / 24 ? 32 : 0);
        if (score > top) { top = score; best = i; }
    }
    return best;
}

// Самая узкая настройка, в которую влезает поток. need 0 - камера не сказала, берём самую широкую.
inline int pickAlt(const Desc& d, u32 need) {
    int best = -1, wide = -1;
    for (int i = 0; i < d.nalt; ++i) {
        int b = d.alt[i].bytes();
        if (wide < 0 || b > d.alt[wide].bytes()) wide = i;
        if (need && (u32)b >= need && (best < 0 || b < d.alt[best].bytes())) best = i;
    }
    return best >= 0 ? best : wide;
}

inline void fillProbe(u8 out[PROBE_15], const Frame& f) {
    for (int i = 0; i < PROBE_15; ++i) out[i] = 0;
    out[0] = 1;                                    // просим не менять интервал кадров
    out[2] = f.format; out[3] = f.index;
    put32(out + 4, f.interval);
}
inline u32 probeFrameSize(const u8* p) { return le32(p + 18); }
inline u32 probePayload(const u8* p) { return le32(p + 22); }

// Кадр из пакетов. У каждого пакета свой заголовок: длина, признаки (1 - чётность кадра, 2 - конец,
// 64 - ошибка). Камера может не прислать конец, тогда кадр закрывает смена чётности.
struct Assembler {
    u8* buf = nullptr;
    u32 cap = 0, len = 0;
    int fid = -1;
    bool bad = false;
    u32 broken = 0;
    void start(u8* b, u32 c) { buf = b; cap = c; len = 0; fid = -1; bad = true; broken = 0; }

    // Готовый кадр отдаётся в done(данные, длина) до того, как буфер пойдёт под следующий.
    template <class F> void packet(const u8* p, u32 n, F&& done) {
        if (n < 2) return;
        u32 head = p[0];
        u8 flags = p[1];
        if (head < 2 || head > n) { bad = true; return; }
        int now = flags & 1;
        if (now != fid) {
            if (fid >= 0) finish(done);
            else { bad = false; len = 0; }
            fid = now;
        }
        if (flags & 0x40) bad = true;
        u32 body = n - head;
        if (body > cap - len) { bad = true; body = 0; }
        for (u32 i = 0; i < body; ++i) buf[len + i] = p[head + i];
        len += body;
        if (flags & 2) finish(done);
    }
    void lost() { bad = true; }                    // пакет пропал: кадр уже не собрать
    template <class F> void finish(F&& done) {
        if (len && !bad) done(static_cast<const u8*>(buf), len);
        else if (len) ++broken;
        len = 0;
        bad = false;
    }
};

// Камеры часто шлют JPEG без таблиц Хаффмана: подразумеваются стандартные. Разборщики их ждут.
inline constexpr u8 DHT[] = {
    0xFF,0xC4,0x01,0xA2,
    0x00, 0,1,5,1,1,1,1,1,1,0,0,0,0,0,0,0, 0,1,2,3,4,5,6,7,8,9,10,11,
    0x10, 0,2,1,3,3,2,4,3,5,5,4,4,0,0,1,0x7D,
    0x01,0x02,0x03,0x00,0x04,0x11,0x05,0x12,0x21,0x31,0x41,0x06,0x13,0x51,0x61,0x07,0x22,0x71,0x14,0x32,0x81,0x91,0xA1,0x08,0x23,0x42,0xB1,0xC1,0x15,0x52,0xD1,0xF0,
    0x24,0x33,0x62,0x72,0x82,0x09,0x0A,0x16,0x17,0x18,0x19,0x1A,0x25,0x26,0x27,0x28,0x29,0x2A,0x34,0x35,0x36,0x37,0x38,0x39,0x3A,0x43,0x44,0x45,0x46,0x47,0x48,0x49,
    0x4A,0x53,0x54,0x55,0x56,0x57,0x58,0x59,0x5A,0x63,0x64,0x65,0x66,0x67,0x68,0x69,0x6A,0x73,0x74,0x75,0x76,0x77,0x78,0x79,0x7A,0x83,0x84,0x85,0x86,0x87,0x88,0x89,
    0x8A,0x92,0x93,0x94,0x95,0x96,0x97,0x98,0x99,0x9A,0xA2,0xA3,0xA4,0xA5,0xA6,0xA7,0xA8,0xA9,0xAA,0xB2,0xB3,0xB4,0xB5,0xB6,0xB7,0xB8,0xB9,0xBA,0xC2,0xC3,0xC4,0xC5,
    0xC6,0xC7,0xC8,0xC9,0xCA,0xD2,0xD3,0xD4,0xD5,0xD6,0xD7,0xD8,0xD9,0xDA,0xE1,0xE2,0xE3,0xE4,0xE5,0xE6,0xE7,0xE8,0xE9,0xEA,0xF1,0xF2,0xF3,0xF4,0xF5,0xF6,0xF7,0xF8,
    0xF9,0xFA,
    0x01, 0,3,1,1,1,1,1,1,1,1,1,0,0,0,0,0, 0,1,2,3,4,5,6,7,8,9,10,11,
    0x11, 0,2,1,2,4,4,3,4,7,5,4,4,0,1,2,0x77,
    0x00,0x01,0x02,0x03,0x11,0x04,0x05,0x21,0x31,0x06,0x12,0x41,0x51,0x07,0x61,0x71,0x13,0x22,0x32,0x81,0x08,0x14,0x42,0x91,0xA1,0xB1,0xC1,0x09,0x23,0x33,0x52,0xF0,
    0x15,0x62,0x72,0xD1,0x0A,0x16,0x24,0x34,0xE1,0x25,0xF1,0x17,0x18,0x19,0x1A,0x26,0x27,0x28,0x29,0x2A,0x35,0x36,0x37,0x38,0x39,0x3A,0x43,0x44,0x45,0x46,0x47,0x48,
    0x49,0x4A,0x53,0x54,0x55,0x56,0x57,0x58,0x59,0x5A,0x63,0x64,0x65,0x66,0x67,0x68,0x69,0x6A,0x73,0x74,0x75,0x76,0x77,0x78,0x79,0x7A,0x82,0x83,0x84,0x85,0x86,0x87,
    0x88,0x89,0x8A,0x92,0x93,0x94,0x95,0x96,0x97,0x98,0x99,0x9A,0xA2,0xA3,0xA4,0xA5,0xA6,0xA7,0xA8,0xA9,0xAA,0xB2,0xB3,0xB4,0xB5,0xB6,0xB7,0xB8,0xB9,0xBA,0xC2,0xC3,
    0xC4,0xC5,0xC6,0xC7,0xC8,0xC9,0xCA,0xD2,0xD3,0xD4,0xD5,0xD6,0xD7,0xD8,0xD9,0xDA,0xE2,0xE3,0xE4,0xE5,0xE6,0xE7,0xE8,0xE9,0xEA,0xF2,0xF3,0xF4,0xF5,0xF6,0xF7,0xF8,
    0xF9,0xFA,
};
static_assert(sizeof(DHT) == 2 + 0x1A2);

// Длина готового JPEG в out или 0, если это не JPEG или не влез. Хвост после конца картинки отрезается.
inline u32 fixJpeg(const u8* in, u32 n, u8* out, u32 cap) {
    if (n < 4 || in[0] != 0xFF || in[1] != 0xD8) return 0;
    u32 i = 2;
    bool tables = false, scan = false;
    while (i + 4 <= n) {
        if (in[i] != 0xFF) return 0;
        if (in[i + 1] == 0xFF) { ++i; continue; }
        if (in[i + 1] == 0xC4) tables = true;
        if (in[i + 1] == 0xDA) { scan = true; break; }
        u32 len = (u32)in[i + 2] << 8 | in[i + 3];
        if (len < 2) return 0;
        i += 2 + len;
    }
    if (!scan) return 0;
    u32 end = n;
    while (end > i && !(in[end - 2] == 0xFF && in[end - 1] == 0xD9)) --end;
    if (end <= i + 4) return 0;                    // конца нет: кадр оборван
    u32 add = tables ? 0 : (u32)sizeof(DHT);
    if (end + add > cap) return 0;
    __builtin_memcpy(out, in, i);
    __builtin_memcpy(out + i, DHT, add);
    __builtin_memcpy(out + i + add, in + i, end - i);
    return end + add;
}

// Строка YUY2 в BGRX.
inline void yuy2Row(const u8* s, u32* d, int w) {
    auto clip = [](int v) { return (u32)(v < 0 ? 0 : v > 255 ? 255 : v); };
    for (int x = 0; x + 1 < w; x += 2, s += 4) {
        int u = s[1] - 128, v = s[3] - 128;
        for (int k = 0; k < 2; ++k) {
            int y = 298 * (s[k * 2] - 16) + 128;
            d[x + k] = 0xFF000000u | clip((y + 409 * v) >> 8) << 16 | clip((y - 100 * u - 208 * v) >> 8) << 8 | clip((y + 516 * u) >> 8);
        }
    }
}
}
