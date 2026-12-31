// Орфография (kernel/src/lib/spell.hpp) на настоящих словарях из kernel/assets.
#include "lib/spell.hpp"
#include <chrono>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <iterator>
#include <string>
#include <vector>
using namespace yvak;
using namespace yvak::spell;

static int fails = 0;
#define CHECK(c) do { if (!(c)) { printf("ПРОВАЛ %s:%d %s\n", __FILE__, __LINE__, #c); ++fails; } } while (0)
static Dicts D;

static std::vector<u8> file(const char* p) { std::ifstream f(p, std::ios::binary); return { std::istreambuf_iterator<char>(f), {} }; }
static std::string utf(const Word& w) {
    std::string o;
    for (int i = 0; i < w.n; ++i) { u32 c = w.c[i]; if (c < 0x80) o += (char)c; else { o += (char)(0xC0 | c >> 6); o += (char)(0x80 | (c & 63)); } }
    return o;
}
static Word word(const std::string& s) { Word w; for (int i = 0; i < (int)s.size();) i += decode(s.data() + i, (int)s.size() - i, w.c[w.n]), ++w.n; return w; }
static std::string bad(const std::string& s) {              // ошибки через пробел
    std::string o;
    int at = 0, a, b;
    Word w;
    while (nextWord(s.data(), (int)s.size(), at, a, b, w)) if (!D.good(w)) o += (o.empty() ? "" : " ") + s.substr((size_t)a, (size_t)(b - a));
    return o;
}
static std::string tips(const char* s) {
    Word o[TIPS];
    int n = D.tips(word(s), o, TIPS);
    std::string r;
    for (int i = 0; i < n; ++i) r += "[" + utf(o[i]) + "]";
    return r;
}
static bool has(const std::string& s, const char* w) { return s.find(w) != std::string::npos; }

int main() {
    auto ru = file("kernel/assets/spell-ru.bin"), en = file("kernel/assets/spell-en.bin");
    CHECK(D.ru.load(ru.data(), ru.size()) && D.en.load(en.data(), en.size()));
    Dict broken;
    CHECK(!broken.load(ru.data(), 100) && !broken.load(ru.data(), ru.size() - 4) && !broken.load(nullptr, 0));

    CHECK(bad("Съешь ещё этих мягких французских булок, да выпей чаю.") == "");
    CHECK(bad("Всё ещё елка и ёлка. По-русски, чёрно-белый, из-за, дай-ка.") == "");
    CHECK(bad("The quick brown fox doesn't jump over the lazy dog's bed.") == "");
    CHECK(bad("Ывак сделал ЫвакОС, а Yvak made YvakOS") == "");
    CHECK(bad("Превет, как дила?") == "Превет дила");
    CHECK(bad("Teh recieve word") == "Teh recieve");
    CHECK(bad("«Карова» и \"сабака\" (малоко)") == "Карова сабака малоко");
    CHECK(bad("https://yvak.ru/ыыы файл.txt имя@почта.рф ГОСТ км2 x86 а б iPhone /home/фыв") == "");
    CHECK(bad("приветпривет-") == "приветпривет");
    CHECK(bad("") == "" && bad("---- ... '") == "" && bad(std::string(500, 'a')) == "" && bad("\xD0") == "");

    CHECK(has(tips("превет"), "[привет]"));
    CHECK(tips("ghbdtn").rfind("[привет]", 0) == 0);
    CHECK(tips("руддщ").rfind("[hello]", 0) == 0);
    CHECK(has(tips("Карова"), "[Корова]"));
    CHECK(tips("teh").rfind("[", 0) == 0 && has(tips("teh"), "[the]"));
    CHECK(has(tips("recieve"), "[receive]"));
    CHECK(has(tips("сабака"), "[собака]"));
    CHECK(tips("Карова").rfind("[Корова]", 0) == 0 && has(tips("прграмировние"), "[программирование]"));
    CHECK(tips("ъъъъъъъъъъъъъ") == "");

    using clk = std::chrono::steady_clock;
    auto t0 = clk::now();
    for (int i = 0; i < 20; ++i) tips("прграмировние");
    double tip = std::chrono::duration<double, std::milli>(clk::now() - t0).count() / 20;
    t0 = clk::now();
    Word w = word("достопримечательностями");
    int good = 0;
    for (int i = 0; i < 100000; ++i) good += D.good(w);
    CHECK(good == 100000);
    printf("  подсказки %.2f мс, проверка слова %.2f мкс\n", tip, std::chrono::duration<double, std::milli>(clk::now() - t0).count() / 100);
    if (getenv("TIPS")) for (const char* s : { "превет", "Карова", "сабака", "teh", "recieve", "прграмировние", "здраствуйте", "извените" }) printf("%s %s\n", s, tips(s).c_str());
    puts(fails ? "орфография: ПРОВАЛ" : "орфография: ok");
    return fails != 0;
}
