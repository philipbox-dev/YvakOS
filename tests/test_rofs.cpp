// Чтение чужих файловых систем: test_rofs образ печатает каждый файл строкой
// "crc размер путь", а tools/rofscheck.py сверяет это с исходной папкой.
#include "../kernel/src/fs/vol.hpp"
#include "../kernel/src/ui/deflate.hpp"
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fcntl.h>
#include <string>
#include <sys/stat.h>
#include <unistd.h>
#include <vector>

extern int g_fd;
using namespace yvak;
#ifndef HAVE_MORE
namespace yvak::vol { Volume* openBtrfs(int, u64, u64) { return nullptr; } Volume* openXfs(int, u64, u64) { return nullptr; } }
#endif

static bool grab(void* c, const vol::Entry& e) { static_cast<std::vector<vol::Entry>*>(c)->push_back(e); return true; }
static int bad = 0, dirs = 0;

static void walk(vol::Volume* v, u64 loc, u64 size, const std::string& path, int depth) {
    if (++dirs > 200) return;
    std::vector<vol::Entry> es;
    if (!v->list(loc, size, grab, &es)) { fprintf(stderr, "не читается папка %s\n", path.c_str()); ++bad; }
    for (auto& e : es) {
        std::string p = path + e.name;
        if (e.dir) { if (depth < 40) walk(v, e.loc, e.size, p + "/", depth + 1); continue; }
        if (e.size > (64u << 20)) { fprintf(stderr, "слишком большой %s\n", p.c_str()); ++bad; continue; }   // бывает на испорченном образе
        std::vector<char> b(e.size + 1);
        // Кусками неровной длины: так читают программы, и так видны ошибки на стыках.
        u64 got = 0; vol::Cursor cur;
        while (got < e.size) {
            u64 n = 100003 < e.size - got ? 100003 : e.size - got;
            i64 r = v->read(e.loc, e.size, got, b.data() + got, n, &cur);
            if (r != (i64)n) { fprintf(stderr, "не читается %s с %llu: %lld\n", p.c_str(), (unsigned long long)got, (long long)r); ++bad; break; }
            got += n;
        }
        printf("%08x %llu %s\n", deflate::crc32(reinterpret_cast<const u8*>(b.data()), e.size), (unsigned long long)e.size, p.c_str());
    }
}

int main(int, char** argv) {
    g_fd = open(argv[1], O_RDONLY);
    struct stat st; fstat(g_fd, &st);
    vol::Volume* v = vol::open(0, 0, (u64)st.st_size / 512);
    if (!v) { fprintf(stderr, "не открылось, вид %s\n", vol::fsName(vol::detect(0, 0, (u64)st.st_size / 512))); return 1; }
    fprintf(stderr, "%s \"%s\", всего %llu МБ, свободно %llu МБ\n", vol::fsName(v->type), v->label, (unsigned long long)v->totalBytes() >> 20, (unsigned long long)v->freeBytes() >> 20);
    walk(v, v->rootLoc(), v->rootSize(), "", 0);
    delete v;
    return bad ? 1 : 0;
}
