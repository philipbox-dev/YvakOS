// Архивы 7z и RAR: настоящие образцы целиком, обрезанные и испорченные.
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>
#include "../kernel/third_party/lzma/ya_7z.h"
extern "C" {
struct ya_rar;
struct archive_entry { char name[1024]; unsigned mode; int64_t size; int has_name, encrypted, link; };
ya_rar* ya_rar_open(const void*, size_t);
int ya_rar_next(ya_rar*, archive_entry*);
int ya_rar_read(ya_rar*, void*, size_t);
void ya_rar_close(ya_rar*);
}
using Bytes = std::vector<unsigned char>;
static int fails = 0;
#define OK(c) do { if (!(c)) { printf("ПРОВАЛ %d: %s\n", __LINE__, #c); ++fails; } } while (0)

static Bytes load(const char* n) {
    std::string p = std::string("tests/archives/") + n;
    Bytes b;
    if (FILE* f = fopen(p.c_str(), "rb")) {
        int c;
        while ((c = fgetc(f)) != EOF) b.push_back((unsigned char)c);
        fclose(f);
    }
    OK(!b.empty());
    return b;
}

struct Got { int files = 0; std::string names, text; };

static Got seven(const Bytes& b) {
    Got g;
    const char* why = "";
    ya_7z* z = ya_7z_open(b.data(), b.size(), 1 << 26, &why);
    if (!z) return g;
    for (unsigned i = 0; i < ya_7z_count(z) && i < 100; ++i) {
        char n[300];
        uint64_t s;
        int dir;
        size_t k = 0;
        ya_7z_info(z, i, n, sizeof n, &s, &dir);
        if (dir) continue;
        const void* p = ya_7z_data(z, i, &k, &why);
        if (p) { ++g.files; g.names += n; g.names += ';'; g.text.append((const char*)p, k); }
    }
    ya_7z_close(z);
    return g;
}

static Got rar(const Bytes& b) {
    Got g;
    archive_entry e;
    ya_rar* r = ya_rar_open(b.data(), b.size());
    if (!r) return g;
    for (int i = 0; i < 100 && ya_rar_next(r, &e) == 1; ++i) {
        if ((e.mode & 0170000) == 0040000 || e.link || e.size < 0 || e.size > (1 << 26)) continue;
        std::string out((size_t)e.size, 0);
        if (ya_rar_read(r, out.data(), out.size())) break;
        ++g.files;
        g.names += e.name;
        g.names += ';';
        g.text += out;
    }
    ya_rar_close(r);
    return g;
}

// Обрезанный или испорченный архив имеет право не открыться, но не выйти за память.
template <typename F> static void spoil(const Bytes& b, F f) {
    for (int i = 0; i < 400; ++i) {
        Bytes c = b;
        if (i & 1) c.resize((size_t)rand() % c.size());
        else for (int k = 0; k < 3; ++k) c[(size_t)rand() % c.size()] = (unsigned char)rand();
        c.shrink_to_fit();
        if (!c.empty()) f(c);
    }
}

int main() {
    Got a = seven(load("lzma.7z"));
    OK(a.files == 3);
    OK(a.names.find("Папка/числа.txt") != std::string::npos);
    OK(a.text.find("привет\n") != std::string::npos && a.text.find("499\n500\n") != std::string::npos);
    Got r4 = rar(load("rar4.rar"));
    OK(r4.files == 3);
    OK(r4.names.find("abcdefghijklmnopqrsテスト.txt") != std::string::npos);
    Got r5 = rar(load("rar5-solid.rar"));
    OK(r5.files == 4 && r5.text.size() == 4 * 4096);
    // Четыре тома подряд. Первый файл на 230 МБ пропускаем, за ним ещё три и папки.
    Got vol = rar(load("rar4-tomami.rar"));
    OK(vol.files == 3 && vol.names.find("testdir/test.txt") != std::string::npos);
    spoil(load("lzma.7z"), seven);
    spoil(load("rar4.rar"), rar);
    spoil(load("rar5-solid.rar"), rar);
    if (fails) return 1;
    printf("arc: ok\n");
}
