// Сжатые ресурсы ядра: tools/packasset.py пакует, ui/packed.cpp распаковывает байт в байт.
#include "ui/packed.hpp"
#include "ui/core.hpp"
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <vector>

namespace yvak::ui {
void* allocBytes(u64 n) { return calloc(1, n); }
void freeBytes(void* p) { free(p); }
bool Surface::alloc(int, int) { return false; }
}
using namespace yvak;

static int fails = 0;
#define CHECK(c) do { if (!(c)) { printf("ПРОВАЛ %s:%d %s\n", __FILE__, __LINE__, #c); ++fails; } } while (0)

static std::vector<u8> load(const char* path) {
    std::vector<u8> d;
    FILE* f = fopen(path, "rb");
    if (!f) return d;
    for (int c; (c = fgetc(f)) != EOF;) d.push_back((u8)c);
    fclose(f);
    return d;
}

int main(int argc, char** argv) {
    if (argc < 3) { printf("test_packed исходник сжатый\n"); return 1; }
    std::vector<u8> raw = load(argv[1]), packed = load(argv[2]);
    CHECK(!raw.empty() && !packed.empty());
    CHECK(packed.size() < raw.size());

    u64 size = 0;
    const u8* out = ui::unpackAsset(packed.data(), packed.data() + packed.size(), size);
    CHECK(out && size == raw.size() && memcmp(out, raw.data(), size) == 0);
    if (out && out != packed.data()) ui::freeBytes(const_cast<u8*>(out));

    // Несжатый блок отдаётся как есть, без копии.
    const u8* same = ui::unpackAsset(raw.data(), raw.data() + raw.size(), size);
    CHECK(same == raw.data() && size == raw.size());

    // Обрезанный поток не должен выдаваться за целый.
    std::vector<u8> cut(packed.begin(), packed.begin() + packed.size() / 2);
    CHECK(ui::unpackAsset(cut.data(), cut.data() + cut.size(), size) == nullptr);

    if (fails) { printf("packed: провалов %d\n", fails); return 1; }
    printf("packed: ok (%zu -> %zu байт)\n", raw.size(), packed.size());
    return 0;
}
