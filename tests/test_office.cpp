// Разбор документов: test_office файл печатает текст, -f вдобавок оформление, -x файл.docx
// пересобирает прочитанное в docx.
#include "../kernel/src/doc/office.hpp"
#include <cstdio>
#include <cstdlib>

namespace yvak::heap {
void* kmalloc(u64 n) { return n > (2ull << 30) ? nullptr : malloc(n ? n : 1); }
void kfree(void* p) { free(p); }
}
using namespace yvak;

int main(int argc, char** argv) {
    bool fmt = argc > 2 && !strcmp(argv[2], "-f");
    FILE* f = fopen(argv[1], "rb"); if (!f) return 2;
    fseek(f, 0, SEEK_END); size_t total = (size_t)ftell(f); rewind(f);
    u8* d = (u8*)malloc(total ? total : 1); if (fread(d, 1, total, f) != total) return 2;   // ровно по размеру: ASan ловит выход за край
    fclose(f);
    doc::Result r; u64 len = 0; u8* y = doc::convert(d, total, argv[1], len, r); free(d);
    if (!y) { printf("ОШИБКА: %s\n", r.error); return 1; }
    u32 n; memcpy(&n, y + 8, 4); const char* s = (const char*)y + 12; const doc::Fmt* a = (const doc::Fmt*)(y + 12 + n);
    if (argc > 3 && !strcmp(argv[2], "-x")) { u64 l = 0; u8* z = doc::toDocx(y, len, l); FILE* o = fopen(argv[3], "wb"); fwrite(z, 1, l, o); fclose(o); free(z); free(y); return 0; }
    fprintf(stderr, "[%s] ширина %d%s\n", r.kind, r.cols, r.cutShort ? ", не целиком" : "");
    if (!fmt) fwrite(s, 1, n, stdout);
    else for (u32 i = 0; i < n; ++i) {
        if (i == 0 || memcmp(&a[i], &a[i - 1], 4)) printf("‹%s%s%s%s%d%s%d p%d›", a[i].flags & 1 ? "Ж" : "", a[i].flags & 2 ? "П" : "", a[i].flags & 4 ? "З" : "", a[i].flags & 8 ? "М" : "", a[i].size, a[i].color ? " ц" : " ", a[i].color, a[i].para);
        putchar(s[i]);
    }
    putchar('\n'); free(y);
    return 0;
}
