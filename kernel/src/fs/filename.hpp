// ЫвакОС - как назвать скачанный файл. Без зависимостей от ядра, чтобы проверять на хосте.
#pragma once

namespace yvak::fs {
inline int nameLength(const char* s) { int n = 0; while (s[n]) ++n; return n; }

// Точка в начале это скрытый файл, а не расширение.
inline int extensionAt(const char* name) {
    int n = nameLength(name);
    for (int i = n - 1; i > 0; --i) if (name[i] == '.') return i;
    return n;
}

inline char lowerAscii(char c) { return c >= 'A' && c <= 'Z' ? (char)(c + 32) : c; }

inline bool extensionIs(const char* name, const char* ext) {
    const char* p = name + extensionAt(name);
    while (*p && *ext && lowerAscii(*p) == *ext) { ++p; ++ext; }
    return !*p && !*ext;
}

// Видео и фото обычно приходят как video.mp4 и photo.jpg, номер им ни о чём не говорит.
// У музыки имя своё, поэтому дата там только мешает.
inline bool wantsDateInName(const char* name) {
    static const char* const STAMPED[] = { ".mp4", ".m4v", ".mov", ".webm", ".mkv", ".avi",
                                           ".jpg", ".jpeg", ".png", ".webp", ".gif", ".bmp" };
    for (const char* ext : STAMPED) if (extensionIs(name, ext)) return true;
    return false;
}

// Начало + хвост + расширение. Лишнее срезается с начала имени, и не посреди русской буквы.
inline void joinName(char* out, int cap, const char* name, const char* tail) {
    int stem = extensionAt(name), ext = nameLength(name) - stem, tailLen = nameLength(tail);
    int room = cap - 1 - tailLen - ext;
    if (room < 0) room = 0;
    int keep = stem < room ? stem : room;
    while (keep > 0 && keep < stem && ((unsigned char)name[keep] & 0xC0) == 0x80) --keep;
    int k = 0;
    for (int i = 0; i < keep; ++i) out[k++] = name[i];
    for (int i = 0; i < tailLen && k < cap - 1; ++i) out[k++] = tail[i];
    for (int i = 0; i < ext && k < cap - 1; ++i) out[k++] = name[stem + i];
    out[k] = 0;
}

// Имя в cap байт: укорачивается основа, расширение остаётся. Простое обрезание конца
// съедало ".mp4" у длинных русских имён из Телеграма, и файл не открывался.
inline void fitName(char* out, int cap, const char* name) { joinName(out, cap, name, ""); }

inline void numberedName(char* out, int cap, const char* name, int number) {
    char tail[12] = { '_' }, digits[10];
    int n = 0, k = 1;
    do { digits[n++] = (char)('0' + number % 10); number /= 10; } while (number && n < 9);
    while (n) tail[k++] = digits[--n];
    tail[k] = 0;
    joinName(out, cap, name, tail);
}

inline void stampedName(char* out, int cap, const char* name, int year, int month, int day, int hour, int minute) {
    const int parts[] = { year / 100, year % 100, month, day, -1, hour, minute };
    char tail[16] = { '-' };
    int k = 1;
    for (int part : parts) {
        if (part < 0) { tail[k++] = '-'; continue; }
        tail[k++] = (char)('0' + part / 10);
        tail[k++] = (char)('0' + part % 10);
    }
    tail[k] = 0;
    joinName(out, cap, name, tail);
}
}
