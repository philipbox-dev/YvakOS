// Видео: субтитры, скорость без смены высоты, запомненное место.
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>
#include "media/subs.hpp"
#include "media/stretch.hpp"
#include "media/video_marks.hpp"
using namespace yvak;
using namespace yvak::media;
static int fails = 0;
#define OK(c) do { if (!(c)) { printf("ПРОВАЛ %d: %s\n", __LINE__, #c); ++fails; } } while (0)

struct Subs { std::vector<subs::Cue> c; std::string text; std::string at(int i) const { return text.substr((size_t)c[(size_t)i].at, (size_t)c[(size_t)i].len); } };
static Subs parse(const std::string& s) {
    Subs r;
    r.c.resize(100);
    std::vector<char> out(s.size() + 1);
    int n = subs::Parser(s.data(), (int)s.size(), out.data(), r.c.data(), 100).run();
    r.c.resize((size_t)n);
    r.text.assign(out.begin(), out.end());
    return r;
}

static void subtitles() {
    Subs a = parse("\xEF\xBB\xBF" "1\r\n00:00:01,500 --> 00:00:03,000\r\n<i>Привет</i>, 2 < 3\r\nвторая строка\r\n\r\n2\r\n01:00:00,000 --> 01:00:02,000\r\n{\\an8}Конец &amp; всё\r\n");
    OK(a.c.size() == 2 && a.c[0].from == 1500 && a.c[0].to == 3000 && a.c[1].from == 3600000);
    OK(a.at(0) == "Привет, 2 < 3\nвторая строка"); OK(a.at(1) == "Конец & всё");
    Subs v = parse("WEBVTT\n\nNOTE x\n\n00:05.000 --> 00:06.250 align:start\n<v Боб>Раз\n\nid\n00:07.000 --> 00:06.000\nобратное время\n");
    OK(v.c.size() == 1 && v.c[0].from == 5000 && v.c[0].to == 6250 && v.at(0) == "Раз");
    Subs s = parse("[Events]\nFormat: x\nDialogue: 0,0:00:10.50,0:00:12.00,Default,,0,0,0,,Поздняя, с запятой\nDialogue: 0,0:00:01.00,0:00:11.00,Default,,0,0,0,,{\\b1}Ранняя\\Nстрока\n");
    OK(s.c.size() == 2 && s.at(0) == "Ранняя\nстрока" && s.at(1) == "Поздняя, с запятой" && s.c[1].from == 10500);
    int w[4];
    OK(subs::active(s.c.data(), 2, 10700, w, 4) == 2); OK(subs::active(s.c.data(), 2, 11500, w, 4) == 1 && w[0] == 1);
    OK(subs::active(s.c.data(), 2, 500, w, 4) == 0 && subs::active(s.c.data(), 2, 12000, w, 4) == 0);
    OK(subs::matches("кино.mp4", "кино.srt") && subs::matches("кино.mp4", "кино.ru.SRT") && !subs::matches("кино.mp4", "кино2.srt") && !subs::matches("кино.mp4", "кино.mp4"));
    // Мусор не роняет.
    const char* bits[] = { "00:01", " --> ", "<", "{\\", "Dialogue:", ",", "\n", "&amp;", "я", "9:9:9.9" };
    for (int i = 0; i < 3000; ++i) { std::string t; for (int k = rand() % 30; k; --k) t += bits[rand() % 10]; parse(t); }
}

// Частота по переходам через ноль, без краёв.
static double pitch(const std::vector<i16>& v) {
    int n = 0; size_t frames = v.size() / 2, from = 4800, first = 0, last = 0;
    for (size_t i = from; i + from < frames; ++i) if (v[(i - 1) * 2] < 0 && v[i * 2] >= 0) { if (!n) first = i; last = i; ++n; }
    return n > 1 ? (n - 1) * 48000.0 / (double)(last - first) : 0;
}
static void speed(int pct) {
    static Stretcher s;
    s.reset(pct);
    std::vector<i16> out;
    const int total = 48000 * 4;
    for (int at = 0; at < total;) {
        int n = 1024;
        if (n > total - at) n = total - at;
        std::vector<i16> in((size_t)n * 2);
        for (int i = 0; i < n; ++i) in[(size_t)i * 2] = in[(size_t)i * 2 + 1] = (i16)(12000 * sin(2 * M_PI * 440 * (at + i) / 48000.0));
        std::vector<i16> o((size_t)s.outFor(n) * 2);
        int k = s.process(in.data(), n, o.data(), s.outFor(n));
        out.insert(out.end(), o.begin(), o.begin() + k * 2);
        at += n;
    }
    double want = total * 100.0 / pct, got = (double)out.size() / 2;
    OK(fabs(got - want) < 6000); OK(fabs(pitch(out) - 440) < 4);
    int jump = 0;
    for (size_t i = 2; i < out.size(); i += 2) jump = std::max(jump, abs(out[i] - out[i - 2]));
    OK(jump < 1100);        // у самой синусоиды 691: на стыках не щёлкает
}

static void places() {
    OK(!marks::worth(60000, 90000)); OK(marks::worth(60000, 600000)); OK(!marks::worth(5000, 600000)); OK(!marks::worth(590000, 600000));
    char a[4000], b[4000];
    int n = marks::put("", 0, "/home/кино.mp4", 61000, a, sizeof a);
    n = marks::put(a, n, "/home/два.mp4", 5, b, sizeof b);
    OK(marks::find(b, n, "/home/кино.mp4") == 61000 && marks::find(b, n, "/home/два.mp4") == 5 && !marks::find(b, n, "/home/кино"));
    n = marks::put(b, n, "/home/кино.mp4", 0, a, sizeof a);
    OK(!marks::find(a, n, "/home/кино.mp4") && marks::find(a, n, "/home/два.mp4") == 5);
    n = 0;
    for (int i = 0; i < 200; ++i) { char p[32]; snprintf(p, sizeof p, "/f%d", i); memcpy(b, a, (size_t)n); n = marks::put(b, n, p, 1000, a, sizeof a); }
    int lines = 0; for (int i = 0; i < n; ++i) lines += a[i] == '\n';
    OK(lines == marks::MAX_MARKS && marks::find(a, n, "/f199") && !marks::find(a, n, "/f1"));
}

int main() {
    subtitles();
    for (int p : { 50, 75, 125, 150, 175, 200 }) speed(p);
    places();
    if (fails) return 1;
    printf("video: ok\n");
}
