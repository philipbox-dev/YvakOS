// Погода: настоящий ответ сервера, список городов, мусор вместо ответа.
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <iterator>
#include <string>
#include "desk/weather_data.hpp"
using namespace yvak;
using namespace yvak::desk::weather;
static int fails = 0;
#define OK(c) do { if (!(c)) { printf("ПРОВАЛ %d: %s\n", __LINE__, #c); ++fails; } } while (0)
static std::string load(const char* p) { std::ifstream f(p, std::ios::binary); return { std::istreambuf_iterator<char>(f), {} }; }
static JsonPeek J(const std::string& s) { return JsonPeek(s.data(), s.data() + s.size()); }

int main() {
    std::string s = load("tests/weather/forecast.json"), g = load("tests/weather/places.json");
    Report r = parseReport(s.data(), (int)s.size());
    OK(r.ok && r.temp == 0 && r.feels == -3 && r.humidity == 97 && r.wind == 2 && r.windFrom == 153 && r.mmHg == 742 && r.code == 71 && !r.day);
    OK(r.nhours == HOURS && r.hours[0].hour == 18 && r.hours[6].hour == 0 && r.hours[15].day && !r.hours[0].day && r.hours[1].rain == 98);
    OK(r.ndays == 7 && r.days[0].weekday == 2 && r.days[3].month == 1 && r.days[3].day == 1 && r.days[3].weekday == 5 && r.days[0].low == -2);
    OK(!strcmp(r.days[0].rise, "08:59") && !strcmp(r.days[0].set, "16:03"));
    Place p[MAX_PLACES];
    int n = parsePlaces(g.data(), (int)g.size(), p, MAX_PLACES);
    OK(n >= 4 && !strcmp(p[0].name, "Казань") && !strcmp(p[0].region, "Татарстан, Россия") && !strcmp(p[0].lat, "55.7887") && !strcmp(p[0].lon, "49.1221"));
    OK(!strcmp(windName(0), "северный") && !strcmp(windName(350), "северный") && !strcmp(windName(153), "юго-восточный") && !strcmp(windName(270), "западный"));
    for (int c = 0; c < 100; ++c) for (int d = 0; d < 2; ++d) {
        std::string icon = std::string("kernel/assets/lucide/") + codeIcon(c, d) + ".svg";
        OK(std::ifstream(icon).good());
    }
    std::string e = "{\"a\\\"b\":1, \"x\" : [ {\"y\":\"\\u041f\\n\\ud83d\\ude00z\"}, -2.75, null, [ [ ] ] ], \"last\":7}";
    char t[40];
    OK(J(e)["x"][0]["y"].str(t, sizeof t) && !strcmp(t, "П\n\xF0\x9F\x98\x80z")); OK(J(e)["x"][1].round() == -3 && J(e)["x"][2].num(5) == 5 && !J(e)["x"][4].ok() && J(e)["last"].round() == 7);
    OK(J("\"ПП\"").str(t, 4) && !strcmp(t, "П"));
    // Обрезанное и испорченное не роняет.
    for (int i = 0; i < 1500; ++i) {
        std::string c = i & 1 ? s : g;
        if (i % 3) c.resize((size_t)rand() % c.size()); else for (int k = 0; k < 4; ++k) c[(size_t)rand() % c.size()] = "{}[]\",:\\u0"[rand() % 10];
        c.shrink_to_fit();
        parseReport(c.data(), (int)c.size()); parsePlaces(c.data(), (int)c.size(), p, MAX_PLACES);
    }
    std::string deep(100000, '['); J(deep)[1].ok();
    if (fails) return 1;
    printf("weather: ok\n");
}
