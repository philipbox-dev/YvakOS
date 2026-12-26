// ЫвакОС - общее для частей ленты Телеграма: числа разметки и мелкие помощники.
#pragma once
#include "tg_app.hpp"
#include "../lib/string.h"

namespace yvak::desk {
constexpr int TGV_LOCAL_ID = 0x7FFF0000;
constexpr int TGV_PAD = 10, TGV_RADIUS = 12, TGV_META_H = 18, TGV_CHIP_H = 26, TGV_NAME_H = 20, TGV_REPLY_H = 40, TGV_FILE_ROW = 56;
constexpr int TGV_DOWN_BTN = 42, TGV_CHECK_X = 34, TGV_STICKER = 200;

u64 tgvNextToken();
enum TgvFileAction : u8 { FA_OPEN, FA_COPY };

inline void tgvCopy(char* d, const char* s, int cap) { int i = 0; for (; s[i] && i < cap - 1; ++i) d[i] = s[i]; d[i] = 0; }

inline void tgvClock(int sec, char* out);
inline void tgvNum(int v, char* out) {
    char t[12];
    int n = 0;
    do { t[n++] = (char)('0' + v % 10); v /= 10; } while (v);
    for (int i = 0; i < n; ++i) out[i] = t[n - 1 - i];
    out[n] = 0;
}

// 1534 просмотра в подвале пузыря занимают лишнее, поэтому тысячи сокращаю.
inline void tgvShortNum(int v, char* out) {
    if (v < 1000) { tgvNum(v, out); return; }
    tgvNum(v / 1000, out);
    int n = (int)strlen(out);
    if (v < 10000 && v % 1000 >= 100) { out[n++] = '.'; out[n++] = (char)('0' + (v % 1000) / 100); }
    out[n++] = 'K';
    out[n] = 0;
}

inline bool tgvFileMedia(u8 m) { return m == tg::M_FILE || m == tg::M_MUSIC || m == tg::M_VOICE; }
inline bool tgvImageMedia(u8 m) { return m == tg::M_PHOTO || m == tg::M_VIDEO; }
inline void tgvClock(int sec, char* out) {
    tgvNum(sec / 60, out);
    int k = 0;
    while (out[k]) ++k;
    out[k++] = ':';
    out[k++] = (char)('0' + sec % 60 / 10);
    out[k++] = (char)('0' + sec % 10);
    out[k] = 0;
}
}
