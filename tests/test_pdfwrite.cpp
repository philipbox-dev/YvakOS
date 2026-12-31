// Запись PDF: таблица смещений, страницы, текст. С аргументом кладёт файл для сторонних программ.
#include "../kernel/src/doc/pdfwrite.hpp"
#include <cassert>
#include <cstdio>
#include <cstdlib>
#include <string>
using namespace yvak;
namespace yvak::heap {
void* kmalloc(u64 n) { return malloc(n ? n : 1); }
void kfree(void* p) { free(p); }
}
static u8 g_cov[40 * 60];

static bool glyph(void*, int face, u32 cp, doc::PdfGlyph& g) {
    if (cp == 0x4E2D) return false;                   // такой буквы в шрифте нет
    g = { cp == ' ' ? nullptr : g_cov, cp == ' ' ? 0 : 40, cp == ' ' ? 0 : 60, 2, face ? 50 : 60, 44 * 64 };
    return true;
}

int main(int argc, char** argv) {
    for (int y = 0; y < 60; ++y) for (int x = 0; x < 40; ++x) g_cov[y * 40 + x] = (x < 8 || y < 8 || x > 31 || y > 51) ? 255 : 0;
    doc::PdfWriter w(glyph, nullptr, 64);
    u64 n = 0;
    assert(!w.finish("пусто", n) && n == 0);

    w.beginPage(595.276f, 841.89f);
    const std::string hello = "Привет, ЫвакОС! 123";
    float width = w.text(0, 12, 72, 72, 0x102030, hello.data(), hello.size());
    assert(width > 19 * 12 * 0.68f && width < 19 * 12 * 0.70f);
    w.text(0, 12, 72, 100, 0, "a\xD0", 2);            // обрезанная буква не читается за краем
    assert(w.text(0, 12, 72, 100, 0, "\xE4\xB8\xAD", 3) == 0);
    float fitted = w.text(0, 12, 72, 130, 0, "abcd", 4, 30);
    assert(fitted > 29.99f && fitted < 30.01f);
    w.rect(72, 110, 200.5f, 1, 0xFF0000);
    // Больше 224 разных букв: должен появиться второй шрифт.
    w.beginPage(595.276f, 841.89f);
    for (u32 c = 0x400; c < 0x400 + 300; ++c) { char b[4]; int l = doc::utf8Put(c, b); w.text(1, 10, 40.0f + (float)(c % 50) * 10, 60.0f + (float)(c / 50) * 14, 0, b, (u64)l); }
    assert(w.pages() == 1);
    u8* d = w.finish("Проверка", n);
    assert(d && w.pages() == 2);

    // Каждое смещение в таблице указывает на свой объект.
    std::string s((char*)d, n);
    size_t sx = s.rfind("startxref\n"), x = std::stoul(s.substr(sx + 10));
    assert(s.compare(x, 7, "xref\n0 ") == 0);
    int count = std::stoi(s.substr(x + 7));
    size_t row = s.find('\n', x + 5) + 1;
    for (int i = 1; i < count; ++i) {
        size_t at = std::stoul(s.substr(row + (size_t)i * 20, 10));
        std::string want = std::to_string(i) + " 0 obj\n";
        assert(s.compare(at, want.size(), want) == 0);
    }
    assert(s.find("/F2 ") != std::string::npos);
    if (argc > 1) { FILE* f = fopen(argv[1], "wb"); fwrite(d, 1, n, f); fclose(f); }
    heap::kfree(d);
    puts("test_pdfwrite: ок");
}
