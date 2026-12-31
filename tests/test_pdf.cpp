// Чтение PDF: свой документ рисуется и отдаёт текст, подстроенные и порченые файлы не валят разбор.
#include "../kernel/src/doc/pdf.hpp"
#include "../kernel/src/doc/pdfwrite.hpp"
#include "../kernel/src/lib/lock.hpp"
#include "../kernel/src/ui/emoji.hpp"
#include "../kernel/src/ui/gfx.hpp"
#include "../kernel/src/ui/icons.hpp"
#include "../kernel/src/ui/skin.hpp"
#include "../kernel/src/ui/text.hpp"
#include "../kernel/src/ui/unifont.hpp"
#include <cassert>
#include <cstdio>
#include <cstdlib>
#include <string>
using namespace yvak;
namespace yvak::heap { void* kmalloc(u64 n) { return malloc(n ? n : 1); } void* kmallocFrom(u64 n, void*) { return malloc(n ? n : 1); } void kfree(void* p) { free(p); } }
namespace yvak::klog { void f(const char*, ...) {} }
namespace yvak::sched { void yield() {} int noteLocked(void*, u8) { return 0; } void noteUnlocked(void*, u8, int) {} }
namespace yvak::ui {
int emojiMatch(const char*, int, int&) { return 0; }
int emojiAdvance64(int) { return 0; }
void emojiDraw(Painter&, int, Rect) {}
namespace skin { bool appIcon(Painter&, const char*, int, int, int) { return false; } }
namespace icons { const Image* find(const char*, int) { return nullptr; } }
namespace unifont { bool glyph(int, u32, Glyph&) { return false; } bool advance64(int, u32, int&) { return false; } }
bool decodeGif(const u8*, u64, Surface&) { return false; }
bool gifSize(const u8*, u64, int&, int&) { return false; }
bool decodeWebp(const u8*, u64, Surface&) { return false; }
bool webpSize(const u8*, u64, int&, int&) { return false; }
bool isWebp(const u8*, u64) { return false; }
u8* unpackAsset(const u8*, const u8*, u64&) { return nullptr; }
}
extern "C" { extern const u8 yvak_uifont_start[1] = {}, yvak_uifont_end[1] = {}, yvak_fonts_start[16] = {}, yvak_fonts_end[1] = {}; }

static u8 g_cov[40 * 60];
static bool glyphOf(void*, int, u32 cp, doc::PdfGlyph& g) { g = { cp == ' ' ? nullptr : g_cov, cp == ' ' ? 0 : 40, cp == ' ' ? 0 : 60, 2, 60, 44 * 64 }; return true; }

// Разобрать копию без запаса по краям: санитайзер увидит любое чтение мимо.
static std::string run(const std::string& s, u32* middle = nullptr) {
    u8* d = (u8*)malloc(s.size() ? s.size() : 1);
    memcpy(d, s.data(), s.size());
    std::string text;
    if (auto* x = doc::pdf::Document::open(d, s.size())) {
        ui::Surface o;
        for (int i = 0; i < 2; ++i) if (x->render(0, o, 1) && middle) *middle = o.row(o.h / 2)[o.w / 2];
        o.release();
        static char t[4096];
        x->text(0, t, sizeof(t));
        text = t;
        delete x;
    }
    free(d);
    return text;
}
static std::string page(const std::string& content, const std::string& extra = "") {
    return "%PDF-1.4\n1 0 obj<</Type/Catalog/Pages 2 0 R>>endobj\n2 0 obj<</Type/Pages/Kids[3 0 R" + extra + "]/Count 1>>endobj\n"
           "3 0 obj<</Type/Page/MediaBox[0 0 100 100]/Contents 4 0 R/Resources<<>>>>endobj\n4 0 obj<</Length " + std::to_string(content.size()) + ">>stream\n" + content + "\nendstream endobj\n%%EOF";
}

int main() {
    for (u8& c : g_cov) c = 255;
    doc::PdfWriter w(glyphOf, nullptr, 64);
    w.beginPage(200, 200);
    const std::string hello = "Привет, PDF";
    w.text(0, 12, 20, 40, 0, hello.data(), hello.size());
    w.rect(90, 90, 20, 20, 0xFF0000);
    u64 n = 0; u8* d = w.finish("т", n);
    const std::string own((char*)d, n); heap::kfree(d);
    u32 mid = 0;
    assert(run(own, &mid).find(hello) != std::string::npos);
    assert((mid & 0xFFFFFF) == 0xFF0000);

    // Кривые, чётность, прозрачные места, картинка в потоке.
    run(page("0 0 1 rg 20 20 60 60 re f"), &mid); assert((mid & 0xFFFFFF) == 0x0000FF);
    run(page("0 0 1 rg 10 10 80 80 re 30 30 40 40 re f*"), &mid); assert((mid & 0xFFFFFF) == 0xFFFFFF);
    run(page("0 1 0 rg 10 50 m 10 90 90 90 90 50 c 90 10 10 10 10 50 c h f"), &mid); assert((mid & 0xFFFFFF) == 0x00FF00);
    run(page("10 w 1 0 0 RG 0 50 m 100 50 l S"), &mid); assert((mid & 0xFFFFFF) == 0xFF0000);
    run(page("q 100 0 0 100 0 0 cm BI /W 8 /H 1 /IM true /BPC 1 /D [1 0] /F /AHx ID FF> EI Q"), &mid); assert((mid & 0xFFFFFF) == 0);

    // Подстроенные файлы.
    run(page(std::string(200000, '[')));
    run("%PDF-1.4\n1 0 obj" + std::string(100000, '<') + "endobj");
    run(page("0 0 m", " 2 0 R 2 0 R 2 0 R 2 0 R"));
    run(page("BI /W 99999 /H 99999 /IM true ID x"));
    run(page("1e9 0 0 99999999999999999999 0 0 cm 0 0 99999999999 9999999999 re W n 0 0 50 50 re f"));
    srand(7);
    for (int i = 0; i < 1500; ++i) {
        std::string s = own;
        for (int k = 1 + rand() % 10; k; --k) s[(size_t)rand() % s.size()] = (char)rand();
        if (i % 9 == 0) s.resize((size_t)rand() % s.size() + 1);
        run(s);
    }
    puts("чтение pdf: ок");
}
