// ЫвакОС - сохранение документа в PDF (см. pdfexport.hpp).
#include "pdfexport.hpp"
#include "fileutil.hpp"
#include "../doc/pdfwrite.hpp"
#include "../ui/dialogs.hpp"
#include "../ui/text.hpp"
#include "../ui/vecface.hpp"
#include "../lib/string.h"

namespace yvak::desk {
namespace {
constexpr int EM = 64;                                   // кегль, с которого снимаются буквы
constexpr float A4_W = 595.276f, A4_H = 841.89f;
constexpr int PLAIN_SIZE = 13;

bool glyphOf(void*, int face, u32 cp, doc::PdfGlyph& out) {
    int own = face >> doc::PF_FONT_SHIFT;                  // номер шрифта из "Текста", 0 - обычный
    const Face* f = font(EM, face & doc::PF_BOLD ? BOLD : REGULAR, own ? VEC_FAMILY + own - 1 : face & doc::PF_MONO ? MONO : SANS);
    Glyph g{};
    if (!f || !glyph(f, cp, g)) return false;
    out = { g.bmp, g.w, g.h, g.bx, g.by, g.adv64 };
    return true;
}

void copyName(char* d, const char* s, int cap) { int i = 0; for (; s[i] && i < cap - 1; ++i) d[i] = s[i]; d[i] = 0; }

// имя.docx -> имя.pdf
void pdfName(char* out, const char* name, int cap) {
    copyName(out, name && name[0] ? name : "Документ", cap - 4);
    int n = (int)strlen(out);
    for (int k = n - 1; k > 0; --k) if (out[k] == '.') { n = k; break; }
    copyName(out + n, ".pdf", cap - n);
}

void failed(Window* owner) {
    messageBox(owner, "Не сохранилось", "Не записался: нет памяти или неверный путь.", "ОК", DLG_ERROR, nullptr);
}

void ask(Window* owner, u8* data, u64 len, const char* source, const char* name) {
    if (!data) { failed(owner); return; }
    // Файл собран заранее: пока открыто окно выбора, документ могут изменить или закрыть.
    struct Ready { u8* d; u64 n; ~Ready() { heap::kfree(d); } };
    static Ready* ready = nullptr;                        // окно выбора одно, прошлый отказ чистится тут
    delete ready;
    ready = new Ready{ data, len };
    char def[160]; pdfName(def, name, sizeof(def));
    fileDialog(owner, FD_SAVE, "Сохранить в PDF", source && source[0] ? source : nullptr, def, [owner](const char* p) {
        if (!ready) return;
        fs::Node* f = fs::resolve(p, nullptr);
        if (!f) f = fs::writePath(p, "", 0);
        bool ok = f && !f->isDir && fs::write(f, (const char*)ready->d, ready->n, false);
        delete ready; ready = nullptr;
        if (!ok) { failed(owner); return; }
        addRecent(p);
        notify("PDF", "Документ сохранён", "file-text");
    });
}

}

u8* richToPdf(RichEdit& ed, const char* title, u64& len) {
    doc::PdfWriter w(glyphOf, nullptr, EM);
    ed.writePdf(w, A4_W, A4_H);
    return w.finish(title, len);
}

u8* plainToPdf(const char* text, int len, const char* title, u64& out) {
    doc::Rich rich; rich.f.flags = doc::F_MONO; rich.f.size = PLAIN_SIZE;
    rich.put(text, (u64)len);
    u64 n = 0; u8* y = rich.finish(n);
    RichEdit ed;
    u8* d = y && !rich.full && ed.load(y, (int)n) ? richToPdf(ed, title, out) : nullptr;
    if (y) heap::kfree(y);
    return d;
}

void savePdfDialog(Window* owner, RichEdit& ed, const char* source, const char* name) {
    u64 n = 0; u8* d = richToPdf(ed, name, n);
    ask(owner, d, n, source, name);
}

void savePlainPdfDialog(Window* owner, const char* text, int len, const char* source, const char* name) {
    u64 n = 0; u8* d = plainToPdf(text, len, name, n);
    ask(owner, d, n, source, name);
}
}
