// ЫвакОС - разбивка длинных сообщений Телеграма.
#include <cassert>
#include <cstdio>
#include <string>
#include "desk/tg_split.hpp"

using yvak::desk::splitChunk;

static void shortTextStaysWhole() {
    assert(splitChunk("привет", 4096) == 12);
    assert(splitChunk("", 4096) == 0);
}

static void cutsOnSpaceInSecondHalf() {
    assert(splitChunk("aaaa bbbb cccc", 10) == 10);
    assert(std::string("aaaa bbbb cccc").substr(0, 10) == "aaaa bbbb ");
}

static void prefersLineBreak() {
    assert(splitChunk("aaaaaa\nbb cc dd", 12) == 7);
}

static void hardCutWithoutSpaces() {
    std::string s(50, 'x');
    assert(splitChunk(s.c_str(), 10) == 10);
}

static void neverSplitsCyrillicLetter() {
    std::string s;
    for (int i = 0; i < 20; ++i) s += "я";
    assert(splitChunk(s.c_str(), 7) == 14);
}

// Эмодзи стоит две единицы UTF-16: третий в предел 5 уже не влезает.
static void countsUtf16Pairs() {
    std::string s;
    for (int i = 0; i < 4; ++i) s += "\xF0\x9F\x98\x80";
    assert(splitChunk(s.c_str(), 5) == 8);
}

static void wholeTextIsCovered() {
    std::string s;
    for (int i = 0; i < 3000; ++i) s += "слово ";
    size_t at = 0;
    int parts = 0;
    while (at < s.size()) {
        unsigned n = splitChunk(s.c_str() + at, 4096);
        assert(n > 0);
        at += n;
        ++parts;
    }
    assert(at == s.size() && parts >= 4);
}

int main() {
    shortTextStaysWhole(); cutsOnSpaceInSecondHalf(); prefersLineBreak(); hardCutWithoutSpaces();
    neverSplitsCyrillicLetter(); countsUtf16Pairs(); wholeTextIsCovered();
    puts("тест разбивки сообщений пройден");
}
