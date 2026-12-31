// ЫвакОС - прогноз Open-Meteo: разбор ответа и слова к кодам погоды. Без ядра, проверяет
// tests/test_weather.cpp.
#pragma once
#include "../lib/json_peek.hpp"

namespace yvak::desk::weather {
constexpr int HOURS = 24, DAYS = 7, MAX_PLACES = 8;

struct Place { char name[64] = ""; char region[100] = ""; char lat[16] = "", lon[16] = ""; };
struct Hour { int hour = 0, temp = 0, code = 0, rain = 0; bool day = true; };
struct Day { int month = 1, day = 1, weekday = 0, high = 0, low = 0, code = 0, rain = 0; char rise[6] = "", set[6] = ""; };
struct Report {
    bool ok = false;
    int temp = 0, feels = 0, humidity = 0, wind = 0, windFrom = 0, mmHg = 0, code = 0;
    bool day = true;
    int nhours = 0, ndays = 0;
    Hour hours[HOURS];
    Day days[DAYS];
};

inline const char* codeText(int c) {
    switch (c) {
        case 0: return "Ясно";
        case 1: return "Малооблачно";
        case 2: return "Переменная облачность";
        case 3: return "Пасмурно";
        case 45: case 48: return "Туман";
        case 51: case 53: case 55: return "Морось";
        case 56: case 57: case 66: case 67: return "Ледяной дождь";
        case 61: return "Небольшой дождь";
        case 63: return "Дождь";
        case 65: return "Сильный дождь";
        case 71: return "Небольшой снег";
        case 73: return "Снег";
        case 75: return "Сильный снег";
        case 77: return "Снежная крупа";
        case 80: case 81: return "Ливень";
        case 82: return "Сильный ливень";
        case 85: case 86: return "Снегопад";
        case 95: return "Гроза";
        case 96: case 99: return "Гроза с градом";
        default: return "Непонятно";
    }
}
inline const char* codeIcon(int c, bool day) {
    if (c == 0) return day ? "sun" : "moon";
    if (c <= 2) return day ? "cloud-sun" : "cloud-moon";
    if (c == 3) return "cloud";
    if (c == 45 || c == 48) return "cloud-fog";
    if (c >= 95) return "cloud-lightning";
    if ((c >= 71 && c <= 77) || c == 85 || c == 86) return "cloud-snow";
    return c >= 51 ? "cloud-rain" : "cloud";
}
// Откуда дует. Градусы по часовой от севера.
inline const char* windName(int deg) {
    static const char* const N[] = { "северный", "северо-восточный", "восточный", "юго-восточный", "южный", "юго-западный", "западный", "северо-западный" };
    int d = deg % 360;
    if (d < 0) d += 360;
    return N[(d * 2 + 45) / 90 % 8];
}

namespace detail {
inline int two(const char* s) { return s[0] >= '0' && s[0] <= '9' && s[1] >= '0' && s[1] <= '9' ? (s[0] - '0') * 10 + s[1] - '0' : 0; }
// 2026-12-29T18:00
inline void clock(JsonPeek j, char* out) {
    char t[20];
    out[0] = 0;
    if (!j.str(t, sizeof(t))) return;
    int n = 0;
    while (t[n]) ++n;
    if (n < 16) return;
    for (int i = 0; i < 5; ++i) out[i] = t[11 + i];
    out[5] = 0;
}
// Координата как есть, если это число: она потом уходит в адрес запроса.
inline void coord(JsonPeek j, char* out, int cap) {
    double v = j.num(1000);
    int k = 0;
    if (v < -180 || v > 180) { out[0] = 0; return; }
    if (v < 0) { out[k++] = '-'; v = -v; }
    int whole = (int)v, frac = (int)((v - whole) * 10000);
    char d[8]; int n = 0;
    do { d[n++] = (char)('0' + whole % 10); whole /= 10; } while (whole);
    while (n) out[k++] = d[--n];
    out[k++] = '.';
    for (int u = 1000; u && k < cap - 1; u /= 10) out[k++] = (char)('0' + frac / u % 10);
    out[k] = 0;
}
}
// Воскресенье - 0.
inline int weekday(int y, int m, int d) {
    static const int T[] = { 0, 3, 2, 5, 0, 3, 5, 1, 4, 6, 2, 4 };
    if (m < 1 || m > 12) return 0;
    if (m < 3) --y;
    return (y + y / 4 - y / 100 + y / 400 + T[m - 1] + d) % 7;
}

inline Report parseReport(const char* s, int n) {
    Report r;
    JsonPeek j(s, s + n), c = j["current"], h = j["hourly"], d = j["daily"];
    if (!c["temperature_2m"].ok()) return r;
    r.temp = c["temperature_2m"].round();
    r.feels = c["apparent_temperature"].round(r.temp);
    r.humidity = c["relative_humidity_2m"].round();
    r.wind = c["wind_speed_10m"].round();
    r.windFrom = c["wind_direction_10m"].round();
    r.mmHg = (int)(c["surface_pressure"].num() * 0.750062 + 0.5);
    r.code = c["weather_code"].round();
    r.day = c["is_day"].round(1) != 0;
    char t[20];
    for (int i = 0; i < HOURS && h["time"][i].str(t, sizeof(t)); ++i) {
        r.hours[i] = { detail::two(t + 11), h["temperature_2m"][i].round(), h["weather_code"][i].round(), h["precipitation_probability"][i].round(), h["is_day"][i].round(1) != 0 };
        r.nhours = i + 1;
    }
    for (int i = 0; i < DAYS && d["time"][i].str(t, sizeof(t)); ++i) {
        Day& x = r.days[i];
        x.month = detail::two(t + 5); x.day = detail::two(t + 8);
        x.weekday = weekday(detail::two(t) * 100 + detail::two(t + 2), x.month, x.day);
        x.high = d["temperature_2m_max"][i].round(); x.low = d["temperature_2m_min"][i].round();
        x.code = d["weather_code"][i].round(); x.rain = d["precipitation_probability_max"][i].round();
        detail::clock(d["sunrise"][i], x.rise); detail::clock(d["sunset"][i], x.set);
        r.ndays = i + 1;
    }
    r.ok = true;
    return r;
}

inline int parsePlaces(const char* s, int n, Place* out, int max) {
    JsonPeek list = JsonPeek(s, s + n)["results"];
    int k = 0;
    for (int i = 0; k < max && list[i].ok(); ++i) {
        JsonPeek p = list[i];
        Place& x = out[k];
        x = Place();
        detail::coord(p["latitude"], x.lat, sizeof(x.lat));
        detail::coord(p["longitude"], x.lon, sizeof(x.lon));
        if (!p["name"].str(x.name, sizeof(x.name)) || !x.lat[0] || !x.lon[0]) continue;
        char country[48];
        p["admin1"].str(x.region, 48);
        if (p["country"].str(country, sizeof(country)) && country[0]) {
            int m = 0;
            while (x.region[m]) ++m;
            if (m) { x.region[m++] = ','; x.region[m++] = ' '; }
            for (int q = 0; country[q]; ++q) x.region[m++] = country[q];
            x.region[m] = 0;
        }
        ++k;
    }
    return k;
}
}
