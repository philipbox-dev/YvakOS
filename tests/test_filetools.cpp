// Поиск внутри файлов, переименование пачкой, карта диска.
#include <cstdio>
#include <cstring>
#include <cstdlib>
#include "desk/renamer.hpp"
#include "desk/treemap.hpp"
using namespace yvak; using namespace yvak::desk;
static int fails = 0;
#define OK(c) do { if (!(c)) { printf("ПРОВАЛ %d: %s\n", __LINE__, #c); ++fails; } } while (0)
static void eq(int line, const char* a, const char* b) { if (strcmp(a, b)) { printf("ПРОВАЛ %d: \"%s\" вместо \"%s\"\n", line, a, b); ++fails; } }
#define EQ(a, b) eq(__LINE__, a, b)

static void search() {
    const char* t = "первая строка\nвторая: ЁЛКА и Hello   мир\nтретья";
    u64 n = strlen(t), end = 0;
    i64 at = tf::find(t, n, 0, tf::Needle("елка"), end);
    OK(at > 0 && !strncmp(t + at, "ЁЛКА", 8) && end == (u64)at + 8);
    char s[64]; int m, l;
    tf::snippet(t, n, (u64)at, end, 60, s, sizeof(s), m, l);
    EQ(s, "вторая: ЁЛКА и Hello мир"); OK(!strncmp(s + m, "ЁЛКА", 8) && l == 8);
    OK(tf::contains(t, tf::Needle("hELLO"))); OK(!tf::contains(t, tf::Needle("нету"))); OK(!tf::contains(t, tf::Needle("")));
    OK(tf::contains("日本語", tf::Needle("本")));
    tf::snippet(t, n, (u64)at, end, 5, s, 12, m, l); OK(strlen(s) < 12);
    // Битый UTF-8 и мусор: не выходим за край.
    char junk[256];
    for (int r = 0; r < 20000; ++r) {
        for (char& c : junk) c = (char)(rand() & 255);
        u64 k = (u64)(rand() % 256);
        char* tight = (char*)malloc(k ? k : 1); memcpy(tight, junk, k);
        i64 p = tf::find(tight, k, 0, tf::Needle(r & 1 ? "ы" : "a"), end);
        if (p >= 0) { OK(end <= k); tf::snippet(tight, k, (u64)p, end, 20, s, sizeof(s), m, l); OK(m + l <= (int)strlen(s)); }
        free(tight);
    }
    OK(tf::binary("a\0b", 3)); OK(!tf::binary("abc", 3));
}

static void rename() {
    char o[256];
    auto go = [&](ren::Rule r, const char* name, int i = 0, bool dir = false) { return ren::make(r, name, dir, i, "2026-12-29", o, sizeof(o)); };
    ren::Rule r;
    OK(go(r, "a.txt")); EQ(o, "a.txt");
    r.find = "img"; r.with = "Фото";
    OK(go(r, "IMG_img.JPG")); EQ(o, "Фото_Фото.JPG");
    OK(go(r, "x.img")); EQ(o, "x.img");                 // расширение не трогаем
    r = ren::Rule(); r.pattern = "Отпуск [N]"; r.digits = 3; r.start = 9;
    OK(go(r, "DSC1.jpeg", 1)); EQ(o, "Отпуск 010.jpeg");
    r.pattern = "[дата] [имя]"; OK(go(r, "архив.tar.gz")); EQ(o, "2026-12-29 архив.tar.gz");
    r.pattern = "[имя]"; r.letters = ren::UPPER; OK(go(r, "ёж yes.txt")); EQ(o, "ЁЖ YES.txt");
    r.letters = ren::LOWER; OK(go(r, "ПАПКА.старая", 0, true)); EQ(o, "папка.старая");
    OK(go(r, ".bashrc")); EQ(o, ".bashrc");
    r = ren::Rule(); r.find = "a"; r.with = ""; OK(!go(r, "aaa.txt"));
    r = ren::Rule(); r.pattern = "[что]"; OK(go(r, "a.txt")); EQ(o, "[что].txt");
    r.pattern = "[имя][имя][имя]"; char big[251]; memset(big, 'x', 250); big[250] = 0; OK(!go(r, big));
}

static void map() {
    for (int t = 0; t < 400; ++t) {
        int n = 1 + rand() % 60;
        u64 s[60]; tmap::Box b[60];
        for (int i = 0; i < n; ++i) s[i] = 1 + (u64)rand() % (i % 3 ? 1000 : 1000000);
        for (int i = 0; i < n; ++i) for (int j = i + 1; j < n; ++j) if (s[j] > s[i]) { u64 q = s[i]; s[i] = s[j]; s[j] = q; }
        tmap::Box a{ 5, 7, 300 + rand() % 900, 200 + rand() % 600 };
        tmap::layout(s, n, a, b);
        long sum = 0;
        for (int i = 0; i < n; ++i) { sum += (long)b[i].w * b[i].h; OK(b[i].w >= 0 && b[i].h >= 0 && b[i].x >= a.x && b[i].y >= a.y && b[i].x + b[i].w <= a.x + a.w && b[i].y + b[i].h <= a.y + a.h); }
        OK(sum == (long)a.w * a.h);
    }
    u64 e[4] = { 1, 1, 1, 1 }; tmap::Box b[4];
    tmap::layout(e, 4, tmap::Box{ 0, 0, 100, 100 }, b);
    for (auto& x : b) OK(x.w == 50 && x.h == 50);
}

int main() {
    search(); rename(); map();
    if (fails) return 1;
    printf("filetools: ok\n");
}
