// ЫвакОС - распаковка deflate против zlib: все уровни и стратегии, урезанные и порченые данные.
#include <zlib.h>
#include <cstdio>
#include <cstdlib>
#include <vector>
#include "../kernel/src/ui/inflate.hpp"

using Bytes = std::vector<unsigned char>;

static Bytes sample(int kind, size_t n) {
    Bytes v(n);
    for (size_t i = 0; i < n; ++i)
        v[i] = (unsigned char)(kind == 0 ? rand() : kind == 1 ? "программа linux "[rand() % 20] : kind == 2 ? 7 :
               kind == 3 ? (i > 300 && rand() % 9 ? v[i - 1 - rand() % 300] : rand()) : (rand() % 100 < 97 ? 'a' + rand() % 3 : rand()));
    return v;
}

static Bytes squeeze(const Bytes& in, int level, int strategy) {
    z_stream z{};
    deflateInit2(&z, level, Z_DEFLATED, -15, 9, strategy);
    Bytes out(deflateBound(&z, in.size()) + 64);
    z.next_in = const_cast<unsigned char*>(in.data()); z.avail_in = (uInt)in.size();
    z.next_out = out.data(); z.avail_out = (uInt)out.size();
    deflate(&z, Z_FINISH);
    out.resize(z.total_out);
    deflateEnd(&z);
    return out;
}

int main() {
    srand(1);
    int bad = 0, runs = 0;
    for (int round = 0; round < 40; ++round)
        for (int kind = 0; kind < 5; ++kind) {
            Bytes in = sample(kind, round < 20 ? (size_t)rand() % 400 : (size_t)rand() % 140000);
            if (yvak::deflate::crc32(in.data(), in.size()) != crc32(0, in.data(), (uInt)in.size())) { ++bad; printf("crc32 %zu\n", in.size()); }
            for (int level = 0; level <= 9; level += 3)
                for (int st : { Z_DEFAULT_STRATEGY, Z_HUFFMAN_ONLY, Z_RLE, Z_FIXED }) {
                    // Точные размеры: выход за край поймает ASan.
                    Bytes z = squeeze(in, level, st), out(in.size());
                    yvak::u64 got = 0;
                    ++runs;
                    if (!yvak::inflate::run(z.data(), z.size(), out.data(), out.size(), got) || got != in.size() || out != in) {
                        ++bad; printf("вид %d, размер %zu, уровень %d, стратегия %d\n", kind, in.size(), level, st);
                    }
                    if (in.size() > 1 && yvak::inflate::run(z.data(), z.size(), out.data(), out.size() - 1, got)) { ++bad; puts("влезло в меньший буфер"); }
                    if (z.size() > 1) {
                        Bytes cut(z.begin(), z.begin() + (long)((size_t)rand() % (z.size() - 1)));
                        if (yvak::inflate::run(cut.data(), cut.size(), out.data(), out.size(), got) && got == in.size() && out != in) { ++bad; puts("обрезок"); }
                        Bytes hurt = z;
                        for (int k = 0; k < 3; ++k) hurt[(size_t)rand() % hurt.size()] ^= (unsigned char)(1 << rand() % 8);
                        yvak::inflate::run(hurt.data(), hurt.size(), out.data(), out.size(), got);
                    }
                }
        }
    printf("test_inflate: %d наборов, ошибок %d\n", runs, bad);
    return bad ? 1 : 0;
}
