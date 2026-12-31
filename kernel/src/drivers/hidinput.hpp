// ЫвакОС - клавиатуры, мыши и кнопки мультимедиа по описанию отчётов USB HID.
//
// Беспроводной приёмник (Logitech Unifying, Bolt, Lightspeed и дешёвые "всё в одном") шлёт через
// один интерфейс разное: клавиши, мышь, громкость. Что именно, говорит первый байт, номер отчёта.
// Загрузочный разбор "8 байт клавиатуры" там читает мусор. Здесь по описанию находится, где в каком
// отчёте лежат клавиши, а результат приводится к тем же 8 байтам.
//
// Только разбор байтов, без ядра: tests/test_hidinput.cpp.
#pragma once
#include "hidtouch.hpp"

namespace yvak::hidinput {
constexpr int MAX_FIELDS = 40, MAX_MEDIA = 4, BOOT = 8;
constexpr u16 PAGE_DESKTOP = 1, PAGE_KEYS = 7, PAGE_BUTTONS = 9, PAGE_MEDIA = 0x0C;

// Подряд идущие поля: либо биты "клавиша нажата", либо массив номеров нажатых клавиш.
struct Field {
    u8 id = 0, size = 0;
    bool array = false;
    u16 page = 0, first = 0, count = 0;      // first - номер первой клавиши
    int bit = 0;
    i32 min = 0;
};

struct Mouse {
    bool mouseLayout = false;
    int reportId = 0;
    int xBit = 0, xSize = 0, yBit = 0, ySize = 0, wBit = 0, wSize = 0, btnBit = -1;
};

struct Map {
    Field f[MAX_FIELDS];
    int n = 0;
    bool ids = false, keys = false, media = false;      // есть номера отчётов, клавиши, мультимедиа
    Mouse mouse;
    // Загрузочные 8 байт тут не подойдут.
    bool needsReports() const { return keys && (ids || media || mouse.mouseLayout); }
};

inline bool parse(const u8* rp, int len, Map& out) {
    out = Map();
    struct Global { u32 page = 0; i32 min = 0; int size = 0, count = 0, id = 0; } g, stack[4];
    int sp = 0, nUse = 0;
    u32 usages[32], uMin = 0;
    bool range = false;
    static_assert(hidtouch::MAX_REPORT_IDS == 256);
    int bits[hidtouch::MAX_REPORT_IDS] = {};
    Mouse best;                                          // собирается, пока номер отчёта тот же
    int buttons[hidtouch::MAX_REPORT_IDS];
    for (int& b : buttons) b = -1;
    bool gotX = false, gotY = false;
    auto add = [&](const Field& x) {
        if (out.n >= MAX_FIELDS) return;
        out.f[out.n++] = x;
        if (x.page == PAGE_KEYS) out.keys = true;
        if (x.page == PAGE_MEDIA) out.media = true;
    };
    for (int i = 0; i < len;) {
        u8 b = rp[i];
        if (b == 0xFE) { i += 3 + (i + 1 < len ? rp[i + 1] : 0); continue; }
        int sz = b & 3; if (sz == 3) sz = 4;
        int type = (b >> 2) & 3, tag = (b >> 4) & 0xF;
        u32 data = 0;
        for (int k = 0; k < sz && i + 1 + k < len; ++k) data |= (u32)rp[i + 1 + k] << (8 * k);
        if (type == 1) {
            if (tag == 0) g.page = data;
            else if (tag == 1) g.min = sz == 1 ? (i32)(i8)data : sz == 2 ? (i32)(i16)data : (i32)data;
            else if (tag == 7) g.size = (int)(data & 0xFF);
            else if (tag == 8) { g.id = (int)(data & 0xFF); out.ids = true; }
            else if (tag == 9) g.count = (int)(data & 0x3FF);
            else if (tag == 10 && sp < 4) stack[sp++] = g;
            else if (tag == 11 && sp > 0) g = stack[--sp];
        } else if (type == 2) {
            u32 u = sz == 4 ? data : (g.page << 16) | data;
            if (tag == 0) { if (nUse < 32) usages[nUse++] = u; range = false; }
            else if (tag == 1) { uMin = u; range = true; }
        } else if (type == 0) {
            if (tag == 8 && g.size > 0) {
                int base = bits[g.id];
                bits[g.id] += g.size * g.count;
                bool constant = data & 1, variable = data & 2, relative = data & 4;
                u32 first = range ? uMin : nUse ? usages[0] : 0;
                u16 page = (u16)(first >> 16);
                bool wanted = page == PAGE_KEYS || page == PAGE_MEDIA;
                if (constant) {}
                else if (!variable) {
                    if (wanted && g.size <= 16) add({ (u8)g.id, (u8)g.size, true, page, (u16)first, (u16)g.count, base, g.min });
                } else if (wanted && g.size == 1 && range) {
                    add({ (u8)g.id, 1, false, page, (u16)first, (u16)g.count, base, 0 });
                } else for (int k = 0; k < g.count; ++k) {
                    u32 u = range ? uMin + (u32)k : nUse ? usages[k < nUse ? k : nUse - 1] : 0;
                    int bit = base + k * g.size;
                    if (g.size == 1 && ((u >> 16) == PAGE_KEYS || (u >> 16) == PAGE_MEDIA)) add({ (u8)g.id, 1, false, (u16)(u >> 16), (u16)u, 1, bit, 0 });
                    else if ((u >> 16) == PAGE_BUTTONS) { if (buttons[g.id] < 0) buttons[g.id] = bit; }
                    else if (u == 0x00010030 && relative && !gotX) { best.reportId = g.id; best.xBit = bit; best.xSize = g.size; gotX = true; }
                    else if (u == 0x00010031 && relative && gotX && !gotY && best.reportId == g.id) { best.yBit = bit; best.ySize = g.size; gotY = true; }
                    else if (u == 0x00010038 && !best.wSize && (!gotX || best.reportId == g.id)) { best.wBit = bit; best.wSize = g.size; }
                }
            }
            nUse = 0; range = false;
        }
        i += 1 + sz;
    }
    if (gotX && gotY) { out.mouse = best; out.mouse.mouseLayout = true; out.mouse.btnBit = buttons[best.reportId]; }
    return out.n || out.mouse.mouseLayout;
}

struct Keys {
    bool keys = false, media = false;        // отчёт говорит о клавишах, о мультимедиа
    u8 boot[BOOT] = {};
    u16 use[MAX_MEDIA] = {};                 // нажатые кнопки страницы 0x0C
};

inline bool isMouse(const Map& m, const u8* r, int len) {
    return m.mouse.mouseLayout && len > 0 && (!m.ids || r[0] == m.mouse.reportId);
}

inline Keys decode(const Map& m, const u8* r, int len) {
    Keys k;
    if (len <= 0) return k;
    int id = m.ids ? r[0] : 0, skip = m.ids ? 8 : 0, nk = 2, nm = 0;
    auto press = [&](u16 page, u32 u) {
        if (!u) return;
        if (page == PAGE_MEDIA) { if (nm < MAX_MEDIA) k.use[nm++] = (u16)u; }
        else if (u >= 0xE0 && u <= 0xE7) k.boot[0] |= (u8)(1 << (u - 0xE0));
        else if (u < 0xE0 && nk < BOOT) k.boot[nk++] = (u8)u;
    };
    for (int i = 0; i < m.n; ++i) {
        const Field& f = m.f[i];
        if (f.id != id) continue;
        if (skip + f.bit + f.size > len * 8) continue;   // отчёт короче описания
        (f.page == PAGE_KEYS ? k.keys : k.media) = true;
        for (int c = 0; c < f.count; ++c) {
            i32 v = hidtouch::bits(r, len, skip + f.bit + c * f.size, f.size, false);
            if (!f.array) { if (v) press(f.page, (u32)f.first + (u32)c); }
            else if (v >= f.min && v) {
                u32 u = (u32)f.first + (u32)(v - f.min);
                if (f.page == PAGE_KEYS && u == 1) { k.keys = false; return k; }     // нажато слишком много, отчёт пустой
                press(f.page, u);
            }
        }
    }
    return k;
}

// Кнопка мультимедиа в код клавиатуры PS/2 (набор 1, все с приставкой E0). 0 - не знаем.
inline u8 mediaCode(u16 use) {
    switch (use) {
        case 0xE9: return 0x30;
        case 0xEA: return 0x2E;
        case 0xE2: return 0x20;
        case 0xB0: case 0xB1: case 0xCD: return 0x22;
        case 0xB7: return 0x24;
        case 0xB5: return 0x19;
        case 0xB6: return 0x10;
        case 0x192: return 0x21;
    }
    return 0;
}
}
