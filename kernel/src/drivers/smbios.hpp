// ЫвакОС - разбор таблиц SMBIOS: кто сделал компьютер и как называется плата.
// По этим строкам система узнаёт знакомое железо (например, панели Мостех) и сразу
// включает для него нужные настройки. Здесь только байты, проверяет test_smbios.
#pragma once
#include "../types.h"

namespace yvak::smbios {
constexpr int STR = 48;
constexpr int MAX_HOTKEYS = 32;

struct HotkeyEntry {
    u16 scancode;
    u16 keycode;
};

struct Info {
    char sysVendor[STR];    // тип 1: производитель
    char product[STR];      // тип 1: модель
    char version[STR];
    char family[STR];
    char boardVendor[STR];  // тип 2: производитель платы
    char boardName[STR];
    char biosVendor[STR];   // тип 0
    char biosVersion[STR];
    int chassis;            // тип 3: вид корпуса (3 настольный, 9 ноутбук, 13 моноблок...)
    bool hasHotkeyTable;     // Dell type 0xB2
    u8 hotkeyCount;
    HotkeyEntry hotkeys[MAX_HOTKEYS];
};

inline void clear(Info& i) {
    char* all[] = { i.sysVendor, i.product, i.version, i.family, i.boardVendor, i.boardName, i.biosVendor, i.biosVersion };
    for (char* s : all) s[0] = 0;
    i.chassis = 0;
    i.hasHotkeyTable = false;
    i.hotkeyCount = 0;
    for (auto& h : i.hotkeys) h = { 0, 0 };
}

// Строка номер n (с 1) после форматированной части структуры. Пробелы по краям убираются.
inline void str(const u8* s, const u8* end, int n, char* out) {
    out[0] = 0;
    if (n <= 0) return;
    for (int k = 1; s < end && *s; ++k) {
        const u8* e = s;
        while (e < end && *e) ++e;
        if (k == n) {
            while (s < e && *s == ' ') ++s;
            while (e > s && e[-1] == ' ') --e;
            int len = 0;
            for (; s < e && len < STR - 1; ++s) out[len++] = (char)(*s >= 32 || *s >= 0x80 ? *s : '?');
            out[len] = 0;
            return;
        }
        s = e + 1;
    }
}

// Таблица структур целиком (адрес и длина из точки входа).
inline bool parse(const u8* t, u64 len, Info& out) {
    clear(out);
    bool any = false;
    u64 p = 0;
    while (p + 4 <= len) {
        u8 type = t[p], hl = t[p + 1];
        if (hl < 4 || p + hl > len) break;
        const u8* f = t + p;
        const u8* strs = f + hl;
        u64 q = p + hl;
        while (q + 1 < len && !(t[q] == 0 && t[q + 1] == 0)) ++q;
        const u8* strEnd = t + q;
        if (type == 0 && hl >= 6) { str(strs, strEnd, f[4], out.biosVendor); str(strs, strEnd, f[5], out.biosVersion); any = true; }
        if (type == 1 && hl >= 8) {
            str(strs, strEnd, f[4], out.sysVendor); str(strs, strEnd, f[5], out.product);
            str(strs, strEnd, f[6], out.version);
            if (hl >= 0x1B) str(strs, strEnd, f[0x1A], out.family);
            any = true;
        }
        if (type == 2 && hl >= 6) { str(strs, strEnd, f[4], out.boardVendor); str(strs, strEnd, f[5], out.boardName); any = true; }
        if (type == 3 && hl >= 6) out.chassis = f[5] & 0x7F;
        if (type == 0xB2 && hl >= 8) {
            // Таблица горячих клавиш Dell: пары {скан-код, код клавиши} сразу за
            // четырьмя байтами заголовка. По ней видно, что BIOS думает о кнопках громкости.
            u64 n = (hl - 4) / 4;
            if (n > MAX_HOTKEYS) n = MAX_HOTKEYS;
            out.hasHotkeyTable = true;
            out.hotkeyCount = (u8)n;
            for (u64 i = 0; i < n; ++i) {
                const u8* h = f + 4 + i * 4;
                out.hotkeys[i] = { (u16)(h[0] | ((u16)h[1] << 8)),
                                   (u16)(h[2] | ((u16)h[3] << 8)) };
            }
            any = true;
        }
        if (type == 127) break;
        p = q + 2;
    }
    return any;
}

// Точка входа "_SM3_" (64 бита) или "_SM_"/"_DMI_" (32 бита): где таблица и сколько в ней.
inline bool entry(const u8* e, u64& addr, u64& len) {
    if (e[0] == '_' && e[1] == 'S' && e[2] == 'M' && e[3] == '3' && e[4] == '_') {
        len = e[12] | (u32)e[13] << 8 | (u32)e[14] << 16 | (u32)e[15] << 24;
        addr = 0;
        for (int k = 7; k >= 0; --k) addr = addr << 8 | e[16 + k];
        return addr && len;
    }
    if (e[0] == '_' && e[1] == 'S' && e[2] == 'M' && e[3] == '_') {
        const u8* d = e + 16;   // "_DMI_"
        len = d[6] | (u32)d[7] << 8;
        addr = d[8] | (u32)d[9] << 8 | (u32)d[10] << 16 | (u32)d[11] << 24;
        return addr && len;
    }
    return false;
}

inline char lower(char c) { return c >= 'A' && c <= 'Z' ? (char)(c + 32) : c; }
inline bool has(const char* s, const char* sub) {
    for (; *s; ++s) {
        int k = 0;
        while (sub[k] && s[k] && lower(s[k]) == sub[k]) ++k;
        if (!sub[k]) return true;
    }
    return false;
}
inline bool hasAny(const Info& i, const char* sub) {
    return has(i.sysVendor, sub) || has(i.product, sub) || has(i.family, sub) || has(i.boardVendor, sub) ||
           has(i.boardName, sub) || has(i.biosVendor, sub) || has(i.biosVersion, sub) || has(i.version, sub);
}

// Панель Мостех: имя встречается в строках производителя, модели или прошивки.
// Латиницей по-разному, кириллицей в UTF-8 (сравнение без учёта регистра только для латиницы).
inline bool isMostech(const Info& i) {
    return hasAny(i, "mostech") || hasAny(i, "mos tech") || hasAny(i, "mos-tech") || hasAny(i, "mosteh") ||
           hasAny(i, "\xD0\xBC\xD0\xBE\xD1\x81\xD1\x82\xD0\xB5\xD1\x85") ||   // мостех
           hasAny(i, "\xD0\x9C\xD0\xBE\xD1\x81\xD1\x82\xD0\xB5\xD1\x85") ||   // Мостех
           hasAny(i, "\xD0\x9C\xD0\x9E\xD0\xA1\xD0\xA2\xD0\x95\xD0\xA5") ||   // МОСТЕХ
           hasAny(i, "ops6725");     // мини-ПК в слоте OPS панели (OPS6725-SHA, снято в РОСЕ)
}
}
