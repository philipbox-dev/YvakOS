// ЫвакОС - запись zip: архив открывается питоновским zipfile, содержимое совпадает.
#include <cassert>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <vector>
#include "ui/zipwrite.hpp"

using namespace yvak;

int main(int argc, char** argv) {
    std::string text;
    for (int i = 0; i < 400; ++i) text += "Ывак ывак строка " + std::to_string(i % 7) + "\n";
    std::vector<u8> noise(5000);
    srand(7);
    for (auto& b : noise) b = (u8)rand();
    zip::Entry e[] = {
        { "Документы", nullptr, 0, true, 0, 0x5B6D },
        { "Документы/заметка.txt", (const u8*)text.data(), text.size(), false, 0x6000, 0x5B6D },
        { "шум.bin", noise.data(), noise.size(), false, 0, 0x5B6D },
        { "пустой.txt", nullptr, 0, false, 0, 0x5B6D },
    };
    std::vector<u8> out(zip::bound(e, 4));
    std::vector<i32> scratch(deflate::HASH_N);
    u64 n = zip::build(e, 4, out.data(), out.size(), scratch.data());
    assert(n > 0 && n < text.size() + noise.size());
    const char* path = argc > 1 ? argv[1] : "/tmp/test_zip.zip";
    FILE* f = fopen(path, "wb");
    fwrite(out.data(), 1, n, f);
    fclose(f);
    FILE* t = fopen((std::string(path) + ".txt").c_str(), "wb");
    fwrite(text.data(), 1, text.size(), t);
    fclose(t);
    FILE* b = fopen((std::string(path) + ".bin").c_str(), "wb");
    fwrite(noise.data(), 1, noise.size(), b);
    fclose(b);
    printf("zip: %llu байт, текст сжат в %.0f раз\n", (unsigned long long)n, (double)text.size() / (double)n);
    return 0;
}
