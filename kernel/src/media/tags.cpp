// ЫвакОС - теги аудиофайлов: ID3v2.2/2.3/2.4 и ID3v1 (MP3), Vorbis-комментарии (FLAC, Ogg)

#include "media.hpp"
#include "../mem/heap.hpp"
#include "../lib/string.h"

namespace yvak::media {
using namespace yvak;
bool readYLayerTags(Source* s, Tags& t, bool wantCover);     // ylayer.cpp

namespace {
int put8(char* o, u32 c) {
    if (c < 0x80) { o[0] = (char)c; return 1; }
    if (c < 0x800) { o[0] = (char)(0xC0 | (c >> 6)); o[1] = (char)(0x80 | (c & 63)); return 2; }
    if (c < 0x10000) { o[0] = (char)(0xE0 | (c >> 12)); o[1] = (char)(0x80 | ((c >> 6) & 63)); o[2] = (char)(0x80 | (c & 63)); return 3; }
    o[0] = (char)(0xF0 | (c >> 18)); o[1] = (char)(0x80 | ((c >> 12) & 63)); o[2] = (char)(0x80 | ((c >> 6) & 63)); o[3] = (char)(0x80 | (c & 63)); return 4;
}

u32 cp1251(u8 b) {
    if (b < 0x80) return b;
    if (b >= 0xC0) return 0x410 + (b - 0xC0);
    if (b == 0xA8) return 0x401;
    if (b == 0xB8) return 0x451;
    static const u16 hi[64] = {
        0x0402,0x0403,0x201A,0x0453,0x201E,0x2026,0x2020,0x2021,0x20AC,0x2030,0x0409,0x2039,0x040A,0x040C,0x040B,0x040F,
        0x0452,0x2018,0x2019,0x201C,0x201D,0x2022,0x2013,0x2014,0x0020,0x2122,0x0459,0x203A,0x045A,0x045C,0x045B,0x045F,
        0x00A0,0x040E,0x045E,0x0408,0x00A4,0x0490,0x00A6,0x00A7,0x0401,0x00A9,0x0404,0x00AB,0x00AC,0x00AD,0x00AE,0x0407,
        0x00B0,0x00B1,0x0406,0x0456,0x0491,0x00B5,0x00B6,0x00B7,0x0451,0x2116,0x0454,0x00BB,0x0458,0x0405,0x0455,0x0457 };
    return hi[b - 0x80];
}

void singleByte(const u8* s, int n, char* out, int cap) {
    int hi = 0, cyr = 0;
    for (int i = 0; i < n; ++i) { if (s[i] >= 0x80) ++hi; if (s[i] >= 0xC0) ++cyr; }
    bool w1251 = hi && cyr * 2 >= hi;
    int k = 0;
    for (int i = 0; i < n && s[i]; ++i) {
        u32 c = w1251 ? cp1251(s[i]) : s[i];
        if (k + 4 >= cap) break;
        k += put8(out + k, c);
    }
    out[k] = 0;
}

void utf16(const u8* s, int n, bool be, char* out, int cap) {
    int k = 0, i = 0;
    if (n >= 2 && s[0] == 0xFF && s[1] == 0xFE) { be = false; i = 2; }
    else if (n >= 2 && s[0] == 0xFE && s[1] == 0xFF) { be = true; i = 2; }
    for (; i + 1 < n; i += 2) {
        u32 c = be ? (u32)(s[i] << 8 | s[i + 1]) : (u32)(s[i] | s[i + 1] << 8);
        if (!c) break;
        if (c >= 0xD800 && c < 0xDC00 && i + 3 < n) {
            u32 c2 = be ? (u32)(s[i + 2] << 8 | s[i + 3]) : (u32)(s[i + 2] | s[i + 3] << 8);
            if (c2 >= 0xDC00 && c2 < 0xE000) { c = 0x10000 + ((c - 0xD800) << 10) + (c2 - 0xDC00); i += 2; }
        }
        if (k + 4 >= cap) break;
        k += put8(out + k, c);
    }
    out[k] = 0;
}

void utf8copy(const u8* s, int n, char* out, int cap) {
    int k = 0;
    for (int i = 0; i < n && s[i] && k < cap - 1; ++i) out[k++] = (char)s[i];
    out[k] = 0;
}

void id3Text(const u8* d, int n, char* out, int cap) {
    if (n < 1) { out[0] = 0; return; }
    u8 enc = d[0];
    if (enc == 1) utf16(d + 1, n - 1, false, out, cap);
    else if (enc == 2) utf16(d + 1, n - 1, true, out, cap);
    else if (enc == 3) utf8copy(d + 1, n - 1, out, cap);
    else singleByte(d + 1, n - 1, out, cap);

    int l = (int)strlen(out);
    while (l && out[l - 1] == ' ') out[--l] = 0;
}

int atoiN(const char* s) { int v = 0; while (*s == ' ') ++s; while (*s >= '0' && *s <= '9') v = v * 10 + (*s++ - '0'); return v; }

void parseId3v2(Source* src, Tags& t, bool wantCover) {
    u8 h[10];
    if (src->readAt(0, h, 10) != 10 || memcmp(h, "ID3", 3)) return;
    int ver = h[3];
    u8 flags = h[5];
    u32 size = ((u32)(h[6] & 0x7F) << 21) | ((u32)(h[7] & 0x7F) << 14) | ((u32)(h[8] & 0x7F) << 7) | (h[9] & 0x7F);
    if (size > (16u << 20)) size = 16u << 20;
    u8* b = static_cast<u8*>(heap::kmalloc(size + 16));
    if (!b) return;
    i64 got = src->readAt(10, b, size);
    if (got <= 0) { heap::kfree(b); return; }
    u32 n = (u32)got;

    if (flags & 0x80) { u32 w = 0; for (u32 r = 0; r < n; ++r) { b[w++] = b[r]; if (b[r] == 0xFF && r + 1 < n && b[r + 1] == 0) ++r; } n = w; }
    u32 p = 0;
    if ((flags & 0x40) && ver >= 3) {
        u32 es = ver == 4 ? (((u32)(b[0] & 0x7F) << 21) | ((u32)(b[1] & 0x7F) << 14) | ((u32)(b[2] & 0x7F) << 7) | (b[3] & 0x7F))
                          : (((u32)b[0] << 24) | ((u32)b[1] << 16) | ((u32)b[2] << 8) | b[3]) + 4;
        p = es;
    }
    bool v22 = ver == 2;
    u32 hdr = v22 ? 6 : 10;
    while (p + hdr <= n) {
        const u8* f = b + p;
        if (!f[0]) break;
        char id[5] = { (char)f[0], (char)f[1], (char)f[2], (char)(v22 ? 0 : f[3]), 0 };
        u32 fs;
        if (v22) fs = ((u32)f[3] << 16) | ((u32)f[4] << 8) | f[5];
        else if (ver == 4) fs = ((u32)(f[4] & 0x7F) << 21) | ((u32)(f[5] & 0x7F) << 14) | ((u32)(f[6] & 0x7F) << 7) | (f[7] & 0x7F);
        else fs = ((u32)f[4] << 24) | ((u32)f[5] << 16) | ((u32)f[6] << 8) | f[7];
        p += hdr;
        if (fs > n - p) break;
        const u8* d = b + p;
        u32 dl = fs;

        u8 fflags = v22 ? 0 : f[9];
        u8* tmp = nullptr;
        if (ver == 4 && (fflags & 0x01) && dl >= 4) { d += 4; dl -= 4; }
        if (ver == 4 && (fflags & 0x02)) {
            tmp = static_cast<u8*>(heap::kmalloc(dl + 1));
            if (tmp) { u32 w = 0; for (u32 r = 0; r < dl; ++r) { tmp[w++] = d[r]; if (d[r] == 0xFF && r + 1 < dl && d[r + 1] == 0) ++r; } d = tmp; dl = w; }
        }
        bool compressed = !v22 && ((ver == 3 && (fflags & 0x80)) || (ver == 4 && (fflags & 0x08)));
        if (!compressed) {
            auto is = [&](const char* a, const char* b2) { return !strcmp(id, a) || !strcmp(id, b2); };
            char tmpS[192];
            if (is("TIT2", "TT2")) id3Text(d, (int)dl, t.title, sizeof(t.title));
            else if (is("TPE1", "TP1")) id3Text(d, (int)dl, t.artist, sizeof(t.artist));
            else if (is("TPE2", "TP2") && !t.artist[0]) id3Text(d, (int)dl, t.artist, sizeof(t.artist));
            else if (is("TALB", "TAL")) id3Text(d, (int)dl, t.album, sizeof(t.album));
            else if (is("TCON", "TCO")) id3Text(d, (int)dl, t.genre, sizeof(t.genre));
            else if (is("TRCK", "TRK")) { id3Text(d, (int)dl, tmpS, sizeof(tmpS)); t.track = atoiN(tmpS); }
            else if (is("TYER", "TYE") || !strcmp(id, "TDRC")) { id3Text(d, (int)dl, tmpS, sizeof(tmpS)); t.year = atoiN(tmpS); }
            else if (is("TLEN", "TLE")) { id3Text(d, (int)dl, tmpS, sizeof(tmpS)); if (!t.durationMs) t.durationMs = (u64)atoiN(tmpS); }
            else if (wantCover && !t.cover && (is("APIC", "PIC")) && dl > 4) {
                u8 enc = d[0];
                u32 q = 1;
                if (v22) q += 3;
                else { while (q < dl && d[q]) ++q; ++q; }
                u8 ptype = q < dl ? d[q] : 0; (void)ptype;
                ++q;

                if (enc == 1 || enc == 2) { while (q + 1 < dl && (d[q] || d[q + 1])) q += 2; q += 2; }
                else { while (q < dl && d[q]) ++q; ++q; }
                if (q < dl) {
                    t.cover = static_cast<u8*>(heap::kmalloc(dl - q));
                    if (t.cover) { memcpy(t.cover, d + q, dl - q); t.coverLen = dl - q; }
                }
            }
        }
        if (tmp) heap::kfree(tmp);
        p += fs;
    }
    heap::kfree(b);
}

void parseId3v1(Source* src, Tags& t) {
    u64 sz = src->size();
    if (sz < 128) return;
    u8 b[128];
    if (src->readAt(sz - 128, b, 128) != 128 || memcmp(b, "TAG", 3)) return;
    auto field = [&](const u8* s, int n, char* out, int cap) {
        int l = n; while (l && (s[l - 1] == ' ' || !s[l - 1])) --l;
        singleByte(s, l, out, cap);
    };
    if (!t.title[0]) field(b + 3, 30, t.title, sizeof(t.title));
    if (!t.artist[0]) field(b + 33, 30, t.artist, sizeof(t.artist));
    if (!t.album[0]) field(b + 63, 30, t.album, sizeof(t.album));
    if (!t.year) { char y[8]; field(b + 93, 4, y, 8); t.year = atoiN(y); }
    if (!t.track && b[125] == 0 && b[126]) t.track = b[126];
}

// Vorbis-комментарии: длина и строка поставщика, число записей, записи "КЛЮЧ=значение".
// Одинаковы у FLAC, Ogg Vorbis и Opus, отличается только то, где они лежат.
void vorbisComments(const u8* b, u32 len, Tags& t) {
    auto le = [&](u32 o) { return o + 4 <= len ? (u32)b[o] | ((u32)b[o + 1] << 8) | ((u32)b[o + 2] << 16) | ((u32)b[o + 3] << 24) : 0u; };
    u32 o = 4 + le(0);
    u32 cnt = le(o); o += 4;
    for (u32 i = 0; i < cnt && o + 4 <= len; ++i) {
        u32 l = le(o); o += 4;
        // Не "o + l > len": длина из битого файла под 4 ГБ перевернула бы сумму.
        if (o > len || l > len - o) break;
        const char* c = (const char*)b + o;
        u32 eq = 0; while (eq < l && c[eq] != '=') ++eq;
        auto key = [&](const char* k) { u32 kl = (u32)strlen(k); if (kl != eq) return false; for (u32 j = 0; j < kl; ++j) { char a = c[j]; if (a >= 'a' && a <= 'z') a = (char)(a - 32); if (a != k[j]) return false; } return true; };
        const u8* v = (const u8*)c + eq + 1; int vl = (int)(l - eq - 1);
        char tmp[64];
        if (eq < l) {
            if (key("TITLE")) utf8copy(v, vl, t.title, sizeof(t.title));
            else if (key("ARTIST")) utf8copy(v, vl, t.artist, sizeof(t.artist));
            else if (key("ALBUMARTIST") && !t.artist[0]) utf8copy(v, vl, t.artist, sizeof(t.artist));
            else if (key("ALBUM")) utf8copy(v, vl, t.album, sizeof(t.album));
            else if (key("GENRE")) utf8copy(v, vl, t.genre, sizeof(t.genre));
            else if (key("TRACKNUMBER")) { utf8copy(v, vl, tmp, 64); t.track = atoiN(tmp); }
            else if (key("DATE") || key("YEAR")) { utf8copy(v, vl, tmp, 64); t.year = atoiN(tmp); }
        }
        o += l;
    }
}

// Ogg: второй пакет потока (OpusTags или 0x03 "vorbis") и есть комментарии. Он может
// растянуться на несколько страниц, поэтому склеиваю полезную нагрузку страниц после
// первой. Больше 64 КБ не читаю: там обычно уже обложка, а заголовок и исполнитель раньше.
void parseOgg(Source* src, Tags& t) {
    constexpr u32 CAP = 64 * 1024;
    u8* buf = static_cast<u8*>(heap::kmalloc(CAP));
    if (!buf) return;
    u32 have = 0;
    u64 pos = 0;
    for (int page = 0; page < 32 && have < CAP; ++page) {
        u8 h[27 + 255];
        if (src->readAt(pos, h, 27) != 27 || memcmp(h, "OggS", 4)) break;
        int nseg = h[26];
        if (src->readAt(pos + 27, h + 27, (u64)nseg) != nseg) break;
        u32 body = 0;
        for (int i = 0; i < nseg; ++i) body += h[27 + i];
        u64 at = pos + 27 + (u64)nseg;
        if (page > 0) {
            u32 take = body < CAP - have ? body : CAP - have;
            if (src->readAt(at, buf + have, take) != (i64)take) break;
            have += take;
            // Пакет кончился, если последний сегмент страницы короче 255.
            if (nseg && h[27 + nseg - 1] < 255) break;
        }
        pos = at + body;
    }
    if (have > 8 && !memcmp(buf, "OpusTags", 8)) vorbisComments(buf + 8, have - 8, t);
    else if (have > 7 && buf[0] == 3 && !memcmp(buf + 1, "vorbis", 6)) vorbisComments(buf + 7, have - 7, t);
    heap::kfree(buf);
}

void parseFlac(Source* src, Tags& t, bool wantCover) {
    u64 pos = 4;
    u8 h[10];
    if (src->readAt(0, h, 10) == 10 && !memcmp(h, "ID3", 3))
        pos = 10 + (((u32)(h[6] & 0x7F) << 21) | ((u32)(h[7] & 0x7F) << 14) | ((u32)(h[8] & 0x7F) << 7) | (h[9] & 0x7F)) + 4;
    for (int guard = 0; guard < 64; ++guard) {
        u8 bh[4];
        if (src->readAt(pos, bh, 4) != 4) return;
        bool last = bh[0] & 0x80;
        u32 type = bh[0] & 0x7F, len = ((u32)bh[1] << 16) | ((u32)bh[2] << 8) | bh[3];
        pos += 4;
        if (type == 0 && len >= 18) {
            u8 s[18];
            if (src->readAt(pos, s, 18) == 18) {
                u32 rate = ((u32)s[10] << 12) | ((u32)s[11] << 4) | (s[12] >> 4);
                u64 total = ((u64)(s[13] & 15) << 32) | ((u32)s[14] << 24) | ((u32)s[15] << 16) | ((u32)s[16] << 8) | s[17];
                if (rate) t.durationMs = total * 1000 / rate;
            }
        } else if (type == 4 && len < (1u << 20)) {
            u8* b = static_cast<u8*>(heap::kmalloc(len + 1));
            if (b && src->readAt(pos, b, len) == (i64)len) vorbisComments(b, len, t);
            if (b) heap::kfree(b);
        } else if (type == 6 && wantCover && !t.cover && len < (16u << 20)) {
            u8* b = static_cast<u8*>(heap::kmalloc(len));
            if (b && src->readAt(pos, b, len) == (i64)len) {
                auto be = [&](u32 o) { return o + 4 <= len ? ((u32)b[o] << 24) | ((u32)b[o + 1] << 16) | ((u32)b[o + 2] << 8) | b[o + 3] : 0u; };
                u32 o = 4;
                o += 4 + be(o);
                o += 4 + be(o);
                o += 16;
                u32 dl = be(o); o += 4;
                if (o + dl <= len) {
                    t.cover = static_cast<u8*>(heap::kmalloc(dl));
                    if (t.cover) { memcpy(t.cover, b + o, dl); t.coverLen = dl; }
                }
            }
            if (b) heap::kfree(b);
        }
        pos += len;
        if (last) break;
    }
}

// --- MP4 (m4a): длительность из mvhd, теги из moov/udta/meta/ilst ---
struct Box { u64 body = 0, end = 0; u8 type[4] = {}; bool is(const char* t) const { return !memcmp(type, t, 4); } };
u32 be32(const u8* b) { return (u32)b[0] << 24 | (u32)b[1] << 16 | (u32)b[2] << 8 | b[3]; }
bool boxAt(Source* s, u64 at, u64 limit, Box& b) {
    u8 h[16];
    if (at + 8 > limit || s->readAt(at, h, 8) != 8) return false;
    u64 len = be32(h), head = 8;
    if (len == 1) { if (s->readAt(at + 8, h + 8, 8) != 8) return false; len = (u64)be32(h + 8) << 32 | be32(h + 12); head = 16; }
    else if (len == 0) len = limit - at;
    if (len < head || len > limit - at) return false;
    b.body = at + head; b.end = at + len;
    memcpy(b.type, h + 4, 4);
    return true;
}
bool boxIn(Source* s, u64 from, u64 end, const char* type, Box& out) {
    for (int guard = 0; guard < 4096 && boxAt(s, from, end, out); ++guard, from = out.end) if (out.is(type)) return true;
    return false;
}

void mp4Item(Source* s, const Box& item, Tags& t, bool wantCover) {
    Box d;
    if (!boxIn(s, item.body, item.end, "data", d) || d.end - d.body < 8) return;
    const u64 at = d.body + 8, len = d.end - at;         // тип и язык, дальше само значение
    if (item.is("covr")) {
        if (!wantCover || t.cover || !len || len > (16u << 20)) return;
        t.cover = static_cast<u8*>(heap::kmalloc(len));
        if (!t.cover) return;
        if (s->readAt(at, t.cover, len) == (i64)len) t.coverLen = len;
        else { heap::kfree(t.cover); t.cover = nullptr; }
        return;
    }
    u8 v[192];
    const int n = (int)(len < sizeof v ? len : sizeof v);
    if (n <= 0 || s->readAt(at, v, (u64)n) != n) return;
    if (item.is("\xA9nam")) utf8copy(v, n, t.title, sizeof t.title);
    else if (item.is("\xA9" "ART")) utf8copy(v, n, t.artist, sizeof t.artist);
    else if (item.is("aART")) { if (!t.artist[0]) utf8copy(v, n, t.artist, sizeof t.artist); }
    else if (item.is("\xA9" "alb")) utf8copy(v, n, t.album, sizeof t.album);
    else if (item.is("\xA9gen")) utf8copy(v, n, t.genre, sizeof t.genre);
    else if (item.is("\xA9" "day")) { char y[8]; utf8copy(v, n < 4 ? n : 4, y, sizeof y); t.year = atoiN(y); }
    else if (item.is("trkn") && n >= 4) t.track = v[2] << 8 | v[3];
}

void parseMp4(Source* s, Tags& t, bool wantCover) {
    Box moov, b;
    if (!boxIn(s, 0, s->size(), "moov", moov)) return;
    if (boxIn(s, moov.body, moov.end, "mvhd", b)) {
        u8 h[32];
        const bool wide = s->readAt(b.body, h, sizeof h) == (i64)sizeof h && h[0] == 1;
        const u64 rate = be32(h + (wide ? 20 : 12)), len = wide ? (u64)be32(h + 24) << 32 | be32(h + 28) : be32(h + 16);
        if (rate && b.end - b.body >= sizeof h) t.durationMs = len / rate * 1000 + len % rate * 1000 / rate;
    }
    Box meta, list;
    if (!boxIn(s, moov.body, moov.end, "udta", b) || !boxIn(s, b.body, b.end, "meta", meta)) return;
    if (meta.end - meta.body < 4 || !boxIn(s, meta.body + 4, meta.end, "ilst", list)) return;
    Box item;
    u64 at = list.body;
    for (int guard = 0; guard < 256 && boxAt(s, at, list.end, item); ++guard, at = item.end) mp4Item(s, item, t, wantCover);
}
}

bool readTags(Source* src, const char* name, Tags& t, bool wantCover) {
    memset(&t, 0, sizeof(t));
    if (!src) return false;
    u8 h[8] = {};
    src->readAt(0, h, 8);
    u64 fl = 0;
    if (!memcmp(h, "fLaC", 4)) parseFlac(src, t, wantCover);
    else if (!memcmp(h, "OggS", 4)) parseOgg(src, t);
    else if (!memcmp(h + 4, "ftyp", 4)) parseMp4(src, t, wantCover);
    else if (!memcmp(h, "YLYR", 4)) readYLayerTags(src, t, wantCover);
    else {
        parseId3v2(src, t, wantCover);

        u8 h2[10];
        if (src->readAt(0, h2, 10) == 10 && !memcmp(h2, "ID3", 3)) {
            fl = 10 + (((u32)(h2[6] & 0x7F) << 21) | ((u32)(h2[7] & 0x7F) << 14) | ((u32)(h2[8] & 0x7F) << 7) | (h2[9] & 0x7F));
            u8 m[4];
            if (src->readAt(fl, m, 4) == 4 && !memcmp(m, "fLaC", 4)) parseFlac(src, t, wantCover);
        }
        parseId3v1(src, t);
    }

    if (!t.title[0] && name) {
        const char* base = name;
        for (const char* c = name; *c; ++c) if (*c == '/') base = c + 1;
        int l = (int)strlen(base);
        int dot = l; for (int i = l - 1; i > 0; --i) if (base[i] == '.') { dot = i; break; }
        int s = 0;
        while (s < dot && base[s] >= '0' && base[s] <= '9') ++s;
        if (s && s < dot && (base[s] == ' ' || base[s] == '.' || base[s] == '-' || base[s] == '_')) {
            if (!t.track) t.track = atoiN(base);
            while (s < dot && (base[s] == ' ' || base[s] == '.' || base[s] == '-' || base[s] == '_')) ++s;
        } else s = 0;

        int dash = -1;
        for (int i = s; i + 2 < dot; ++i) if (base[i] == ' ' && base[i + 1] == '-' && base[i + 2] == ' ') { dash = i; break; }
        if (dash > s && !t.artist[0]) {
            int al = dash - s; if (al > 190) al = 190;
            memcpy(t.artist, base + s, (u64)al); t.artist[al] = 0;
            s = dash + 3;
        }
        int n = dot - s; if (n > 190) n = 190; if (n < 0) n = 0;
        memcpy(t.title, base + s, (u64)n); t.title[n] = 0;
    }
    return true;
}
}
