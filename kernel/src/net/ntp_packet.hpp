// ЫвакОС - пакет SNTP (RFC 4330): запрос, проверка ответа и расчёт времени.
// Ядра здесь нет, проверяется на хосте (tests/test_ntp.cpp).
#pragma once
#include "../types.h"

namespace yvak::net::ntp {
constexpr int PACKET = 48;
constexpr u64 UNIX_2000 = 946684800ull;          // от 1970 до 2000, откуда считает rtc
constexpr u64 NTP_UNIX = 2208988800ull;          // от 1900 до 1970
constexpr u64 SANE_FROM = 1798156800ull;         // 25 декабря 2026: раньше выпуска 2.0 быть не может

inline u32 be32(const u8* p) { return (u32)p[0] << 24 | (u32)p[1] << 16 | (u32)p[2] << 8 | p[3]; }
inline void put32(u8* p, u32 v) { p[0] = (u8)(v >> 24); p[1] = (u8)(v >> 16); p[2] = (u8)(v >> 8); p[3] = (u8)v; }

// cookie уходит на место времени отправки: сервер обязан вернуть его, чужой ответ не подойдёт.
// Настоящее время компьютера серверу знать незачем.
inline void request(u8* b, u64 cookie) {
    for (int i = 0; i < PACKET; ++i) b[i] = 0;
    b[0] = 0x23;                                 // версия 4, клиент
    put32(b + 40, (u32)(cookie >> 32));
    put32(b + 44, (u32)cookie);
}

// Отметка NTP в миллисекунды Unix. Счётчик секунд переполнится 7 февраля 2036 года,
// поэтому маленькие числа относятся уже к следующему кругу.
inline u64 toUnixMs(u32 sec, u32 frac) {
    u64 s = sec;
    if (!(sec & 0x80000000u)) s += 1ull << 32;
    return (s - NTP_UNIX) * 1000 + ((u64)frac * 1000 >> 32);
}

// Время сервера на момент прихода ответа. rttMs - сколько ждали от запроса до ответа.
// nullptr при успехе, иначе причина.
inline const char* reply(const u8* b, int len, u64 cookie, u64 rttMs, u64* unixMs) {
    if (len < PACKET) return "ответ короче положенного";
    int leap = b[0] >> 6, mode = b[0] & 7, stratum = b[1];
    if (mode != 4) return "это не ответ сервера времени";
    if (be32(b + 24) != (u32)(cookie >> 32) || be32(b + 28) != (u32)cookie) return "ответ не на наш запрос";
    if (stratum == 0) return "сервер просит спрашивать реже";
    if (leap == 3 || stratum > 15) return "сервер сам не знает точного времени";
    u32 rs = be32(b + 32), rf = be32(b + 36), ts = be32(b + 40), tf = be32(b + 44);
    if (!ts) return "в ответе нет времени";
    u64 sent = toUnixMs(ts, tf), got = rs ? toUnixMs(rs, rf) : sent;
    // Из ожидания вычитается то, что сервер думал сам; остальное поровну туда и обратно.
    u64 think = sent > got ? sent - got : 0;
    u64 way = rttMs > think ? (rttMs - think) / 2 : 0;
    if (sent / 1000 < SANE_FROM) return "сервер прислал время из прошлого";
    *unixMs = sent + way;
    return nullptr;
}
}
