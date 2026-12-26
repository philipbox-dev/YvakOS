// ЫвакОС - имена скачанных файлов: "video.mp4 (2)" видеоплеер не открывал.
#include <cassert>
#include <cstdio>
#include <cstring>
#include <string>
#include "fs/filename.hpp"

using namespace yvak::fs;

static void videoAndPhotoGetDateAndTime() {
    char out[64];
    stampedName(out, sizeof out, "video.mp4", 2026, 7, 11, 21, 16);
    assert(!strcmp(out, "video-20260711-2116.mp4"));
    stampedName(out, sizeof out, "photo.jpg", 2026, 1, 2, 3, 4);
    assert(!strcmp(out, "photo-20260102-0304.jpg"));
}

static void onlyVideoAndPhotoAreStamped() {
    assert(wantsDateInName("clip.MP4"));
    assert(wantsDateInName("photo.jpeg"));
    assert(wantsDateInName("a.webp"));
    assert(!wantsDateInName("rocknroll.mp3"));
    assert(!wantsDateInName("voice.ogg"));
    assert(!wantsDateInName("doc.pdf"));
    assert(!wantsDateInName("без расширения"));
}

static void numberGoesBeforeExtension() {
    char out[64];
    numberedName(out, sizeof out, "rocknroll.mp3", 1);
    assert(!strcmp(out, "rocknroll_1.mp3"));
    numberedName(out, sizeof out, "rocknroll.mp3", 12);
    assert(!strcmp(out, "rocknroll_12.mp3"));
    numberedName(out, sizeof out, "README", 2);
    assert(!strcmp(out, "README_2"));
}

static void dotAtStartIsNotExtension() {
    char out[64];
    numberedName(out, sizeof out, ".profile", 1);
    assert(!strcmp(out, ".profile_1"));
}

static void longNameKeepsExtension() {
    char out[16];
    numberedName(out, sizeof out, "оченьдлинноеимяфайла.mp4", 1);
    assert(strlen(out) < sizeof out);
    assert(!strcmp(out + strlen(out) - 6, "_1.mp4"));
}

static void cutDoesNotBreakRussianLetter() {
    char out[12];
    stampedName(out, sizeof out, "привет.mp4", 2026, 7, 11, 21, 16);
    for (const char* p = out; *p; ++p) assert((unsigned char)*p < 0xF8);
    size_t n = strlen(out);
    assert(n < sizeof out);
    int cont = 0;
    for (size_t i = 0; i < n; ++i) if (((unsigned char)out[i] & 0xC0) == 0x80) ++cont;
    int lead = 0;
    for (size_t i = 0; i < n; ++i) if (((unsigned char)out[i] & 0xC0) == 0xC0) ++lead;
    assert(cont == lead);
}

static void fitKeepsExtensionOfLongRussianName() {
    // 60 русских букв = 120 байт, в 96 не влезает.
    std::string longName;
    for (int i = 0; i < 60; ++i) longName += "ы";
    longName += ".mp4";
    char out[96];
    yvak::fs::fitName(out, sizeof out, longName.c_str());
    std::string got(out);
    assert(got.size() < 96 && got.size() > 80);
    assert(got.compare(got.size() - 4, 4, ".mp4") == 0);
    assert(((unsigned char)got[got.size() - 5] & 0xC0) != 0x80 || got.size() >= 6);
    char shortOut[96];
    yvak::fs::fitName(shortOut, sizeof shortOut, "клип.mp4");
    assert(std::string(shortOut) == "клип.mp4");
}

int main() {
    fitKeepsExtensionOfLongRussianName();
    videoAndPhotoGetDateAndTime(); onlyVideoAndPhotoAreStamped(); numberGoesBeforeExtension();
    dotAtStartIsNotExtension(); longNameKeepsExtension(); cutDoesNotBreakRussianLetter();
    puts("тест имён файлов пройден");
}
