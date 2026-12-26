// ЫвакОС - разбор встроенного шрифта YKF1 и UTF-8.
#include "font.hpp"

extern "C" const yvak::u8 yvak_font_start[];
extern "C" const yvak::u8 yvak_font_end[];

namespace yvak::font {
namespace {
struct __attribute__((packed)) Ykf1Header {
    u8  magic[4];
    u16 cellW;
    u16 cellH;
    u32 numGlyphs;
    u32 mapSize;
    u32 reserved;
};

const Ykf1Header* g_hdr = nullptr;
const u8* g_glyphs = nullptr;
const u16* g_map = nullptr;
u32 g_cellBytes = 0;
bool g_ready = false;
}

int decodeUtf8(const char* s, u32& out) {
    const auto* p = reinterpret_cast<const u8*>(s);
    u8 c = p[0];
    if (c < 0x80) { out = c; return 1; }
    if ((c & 0xE0) == 0xC0) {
        if ((p[1] & 0xC0) != 0x80) { out = 0xFFFD; return 1; }
        out = ((u32)(c & 0x1F) << 6) | (p[1] & 0x3F);
        return 2;
    }
    if ((c & 0xF0) == 0xE0) {
        if ((p[1] & 0xC0) != 0x80 || (p[2] & 0xC0) != 0x80) { out = 0xFFFD; return 1; }
        out = ((u32)(c & 0x0F) << 12) | ((u32)(p[1] & 0x3F) << 6) | (p[2] & 0x3F);
        return 3;
    }
    if ((c & 0xF8) == 0xF0) {
        if ((p[1] & 0xC0) != 0x80 || (p[2] & 0xC0) != 0x80 || (p[3] & 0xC0) != 0x80) { out = 0xFFFD; return 1; }
        out = ((u32)(c & 0x07) << 18) | ((u32)(p[1] & 0x3F) << 12)
            | ((u32)(p[2] & 0x3F) << 6) | (p[3] & 0x3F);
        return 4;
    }
    out = 0xFFFD;
    return 1;
}

namespace {
struct __attribute__((packed)) ExtraEntry { u32 cp; u16 idx; };
const ExtraEntry* g_extra = nullptr;
u32 g_extraCount = 0;
}

bool init() {
    g_hdr = reinterpret_cast<const Ykf1Header*>(yvak_font_start);
    if (g_hdr->magic[0] != 'Y' || g_hdr->magic[1] != 'K' ||
        g_hdr->magic[2] != 'F' || g_hdr->magic[3] != '1') {
        return false;
    }
    g_cellBytes = (u32)g_hdr->cellW * g_hdr->cellH;
    g_glyphs = yvak_font_start + sizeof(Ykf1Header);
    const u8* afterGlyphs = g_glyphs + (u64)g_hdr->numGlyphs * g_cellBytes;
    g_map = reinterpret_cast<const u16*>(afterGlyphs);
    const u8* afterMap = afterGlyphs + (u64)g_hdr->mapSize * sizeof(u16);

    u32 extraCount = 0;
    if (afterMap + 4 <= yvak_font_end) {
        extraCount = afterMap[0] | (afterMap[1] << 8) | (afterMap[2] << 16) | (afterMap[3] << 24);
    }
    g_extra = reinterpret_cast<const ExtraEntry*>(afterMap + 4);
    g_extraCount = extraCount;

    g_ready = true;
    return true;
}

u32 width()  { return g_ready ? g_hdr->cellW : 8; }
u32 height() { return g_ready ? g_hdr->cellH : 16; }

const u8* glyph(u32 codepoint) {
    if (!g_ready) return nullptr;
    u16 idx = 0;
    if (codepoint < g_hdr->mapSize) {
        idx = g_map[codepoint];
    } else {
        for (u32 i = 0; i < g_extraCount; ++i) {
            if (g_extra[i].cp == codepoint) { idx = g_extra[i].idx; break; }
        }
    }
    if (idx == 0 && codepoint != 0) {
        u32 q = '?';
        idx = (q < g_hdr->mapSize) ? g_map[q] : 0;
    }
    return g_glyphs + (u64)idx * g_cellBytes;
}
}
