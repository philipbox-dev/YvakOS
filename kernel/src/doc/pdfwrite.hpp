// ЫвакОС - запись PDF: текст, линейки, заливки и картинки JPEG.
// Шрифты системы растровые, поэтому буквы кладутся шрифтом Type 3: каждая один раз, маской
// с крупного кегля. Рядом таблица ToUnicode, так что текст ищется и копируется.
// Координаты снаружи: пункты (72 на дюйм) от левого верхнего угла листа.
// Про окна и шрифты системы не знает, собирается и в тесте.
#pragma once
#include "rich.hpp"
#include "../ui/deflate.hpp"

namespace yvak::doc {
struct PdfGlyph { const u8* cov = nullptr; int w = 0, h = 0, bx = 0, by = 0, adv64 = 0; };   // by: верх буквы над строкой
// face - начертание: биты PF_BOLD и PF_MONO. em - кегль, с которого снята маска.
constexpr int PF_BOLD = 1, PF_MONO = 2, PF_FONT_SHIFT = 2;
using PdfGlyphFn = bool (*)(void* ctx, int face, u32 cp, PdfGlyph& out);

class PdfWriter {
public:
    PdfWriter(PdfGlyphFn fn, void* ctx, int em) : fn_(fn), ctx_(ctx), em_(em) {
        out_.add("%PDF-1.4\n%\xE2\xE3\xCF\xD3\n");
        for (int i = 0; i < FIRST; ++i) offs_.push(0);
    }

    void beginPage(float w, float h) {
        if (open_) endPage();
        pw_ = w; ph_ = h; open_ = true;
        page_.clear(); images_.clear();
    }

    void rect(float x, float y, float w, float h, u32 rgb) {
        color(rgb);
        fix(x); fix(ph_ - y - h); fix(w); fix(h); page_.add("re f\n");
    }

    // Строка от точки x по базовой линии y. Возвращает ширину в пунктах.
    // fit > 0: сжать или растянуть буквы так, чтобы строка заняла ровно столько пунктов.
    float text(int face, float size, float x, float y, u32 rgb, const char* s, u64 n, float fit = 0) {
        float stretch = 1;
        if (fit > 0) {
            float own = 0;
            for (u64 i = 0; i < n;) { u32 cp; i += (u64)decode(s + i, n - i, cp); int f, c; float adv; if (code(face, cp, f, c, adv)) own += adv * size; }
            if (own > 0) stretch = fit / own;
            if (stretch < 0.8f || stretch > 1.25f) stretch = 1;     // замена буквы другим шрифтом, не подгонка
        }
        if (stretch != 1) { fix(stretch * 100); page_.add("Tz\n"); }
        color(rgb);
        float x0 = x;
        int font = -1;
        for (u64 i = 0; i < n;) {
            u32 cp; i += (u64)decode(s + i, n - i, cp);
            int f, c; float adv;
            if (!code(face, cp, f, c, adv)) continue;
            if (f != font) {
                if (font >= 0) page_.add("> Tj ET\n");
                page_.add("BT /F"); page_.num(f); page_.add(" "); fix(size); page_.add("Tf ");
                fix(x); fix(ph_ - y); page_.add("Td <");
                font = f;
            }
            hex(page_, (u8)c);
            x += adv * size * stretch;
        }
        if (font >= 0) page_.add("> Tj ET\n");
        if (stretch != 1) page_.add("100 Tz\n");
        return x - x0;
    }

    // Готовый JPEG в три цвета, растянутый на прямоугольник.
    void jpeg(const u8* d, u64 n, int iw, int ih, float x, float y, float w, float h) {
        int id = begin();
        out_.add("<</Type/XObject/Subtype/Image/ColorSpace/DeviceRGB/BitsPerComponent 8/Filter/DCTDecode/Width ");
        out_.num(iw); out_.add("/Height "); out_.num(ih); out_.add("/Length "); out_.num((i64)n);
        out_.add(">>\nstream\n"); out_.add((const char*)d, n); out_.add("\nendstream\nendobj\n");
        images_.push(id);
        page_.add("q "); fix(w); page_.add("0 0 "); fix(h); fix(x); fix(ph_ - y - h);
        page_.add("cm /I"); page_.num(id); page_.add(" Do Q\n");
    }

    int pages() const { return (int)kids_.size(); }

    // Собрать файл. Буфер из кучи отдаётся вызвавшему, nullptr - не хватило памяти или страниц нет.
    u8* finish(const char* title, u64& len) {
        len = 0;
        if (open_) endPage();
        if (!kids_.size()) return nullptr;
        for (u64 i = 0; i < fonts_.size(); ++i) writeFont((int)i);
        at(PAGES); out_.add("<</Type/Pages/Count "); out_.num((i64)kids_.size()); out_.add("/Kids[");
        for (u64 i = 0; i < kids_.size(); ++i) ref(kids_[i]);
        out_.add("]>>\nendobj\n");
        at(CATALOG); out_.add("<</Type/Catalog/Pages "); ref(PAGES); out_.add(">>\nendobj\n");
        at(INFO); out_.add("<</Producer(YvakOS)/Title<FEFF");
        for (u64 i = 0, n = strlen(title); i < n;) { u32 cp; i += (u64)decode(title + i, n - i, cp); utf16(out_, cp); }
        out_.add(">>>\nendobj\n");
        at(RES); out_.add("<</Font<<");
        for (u64 i = 0; i < fonts_.size(); ++i) { out_.add("/F"); out_.num((i64)i); out_.add(" "); ref(fonts_[i].obj); }
        out_.add(">>/XObject<<");
        for (u64 i = 0; i < allImages_.size(); ++i) { out_.add("/I"); out_.num(allImages_[i]); out_.add(" "); ref(allImages_[i]); }
        out_.add(">>>>\nendobj\n");
        u64 x = out_.size();
        out_.add("xref\n0 "); out_.num((i64)offs_.size()); out_.add("\n0000000000 65535 f \n");
        for (u64 i = 1; i < offs_.size(); ++i) {
            char b[21]; u64 v = offs_[i];
            for (int k = 9; k >= 0; --k) { b[k] = (char)('0' + v % 10); v /= 10; }
            memcpy(b + 10, " 00000 n \n", 10); out_.add(b, 20);
        }
        out_.add("trailer\n<</Size "); out_.num((i64)offs_.size()); out_.add("/Root "); ref(CATALOG);
        out_.add("/Info "); ref(INFO); out_.add(">>\nstartxref\n"); out_.num((i64)x); out_.add("\n%%EOF\n");
        if (failed_) return nullptr;
        len = out_.size();
        return (u8*)out_.take();
    }

private:
    enum { CATALOG = 1, PAGES, INFO, RES, FIRST };
    static constexpr int PER_FONT = 224, FIRST_CODE = 32;   // коды 32..255
    struct Font { int face, count, obj; };
    struct Used { u32 cp; int font, code; float adv; int face; };

    PdfGlyphFn fn_; void* ctx_; int em_;
    Text out_, page_;
    Vec<u64> offs_; Vec<int> kids_, images_, allImages_;
    Vec<Font> fonts_; Vec<Used> used_;
    float pw_ = 595, ph_ = 842;
    bool open_ = false, failed_ = false;

    void ref(int id) { out_.num(id); out_.add(" 0 R "); }
    void at(int id) { offs_[(u64)id] = out_.size(); out_.num(id); out_.add(" 0 obj\n"); }
    int begin() { int id = (int)offs_.size(); if (!offs_.push(0)) { failed_ = true; return 0; } at(id); return id; }
    static void hex(Text& t, u8 v) { const char* H = "0123456789ABCDEF"; char b[2] = { H[v >> 4], H[v & 15] }; t.add(b, 2); }
    static void utf16(Text& t, u32 cp) {
        if (cp >= 0x10000) { cp -= 0x10000; u32 hi = 0xD800 + (cp >> 10); hex(t, (u8)(hi >> 8)); hex(t, (u8)hi); cp = 0xDC00 + (cp & 1023); }
        hex(t, (u8)(cp >> 8)); hex(t, (u8)cp);
    }
    static void fixTo(Text& t, float v) {
        if (v < 0) { t.add("-"); v = -v; }
        i64 k = (i64)(v * 1000 + 0.5f);
        t.num(k / 1000);
        if (int f = (int)(k % 1000)) { char b[4] = { '.', (char)('0' + f / 100), (char)('0' + f / 10 % 10), (char)('0' + f % 10) }; t.add(b, 4); }
        t.add(" ");
    }
    void fix(float v) { fixTo(page_, v); }
    void color(u32 rgb) { fix((float)(rgb >> 16 & 255) / 255); fix((float)(rgb >> 8 & 255) / 255); fix((float)(rgb & 255) / 255); page_.add("rg\n"); }

    static int decode(const char* s, u64 n, u32& cp) {
        u8 c = (u8)s[0]; int l = c < 0x80 ? 1 : c < 0xC2 ? 0 : c < 0xE0 ? 2 : c < 0xF0 ? 3 : c < 0xF5 ? 4 : 0;
        cp = 0xFFFD;
        if (!l || (u64)l > n) return 1;
        u32 v = l == 1 ? c : c & (0x7Fu >> l);
        for (int i = 1; i < l; ++i) { if (((u8)s[i] & 0xC0) != 0x80) return 1; v = v << 6 | ((u8)s[i] & 63); }
        cp = v; return l;
    }

    bool code(int face, u32 cp, int& f, int& c, float& adv) {
        if (cp < 32) return false;
        for (u64 i = 0; i < used_.size(); ++i) if (used_[i].cp == cp && used_[i].face == face) { f = used_[i].font; c = used_[i].code; adv = used_[i].adv; return true; }
        PdfGlyph g;
        if (!fn_(ctx_, face, cp, g)) return false;
        f = -1;
        for (u64 i = 0; i < fonts_.size(); ++i) if (fonts_[i].face == face && fonts_[i].count < PER_FONT) f = (int)i;
        if (f < 0) { f = (int)fonts_.size(); if (!fonts_.push({ face, 0, 0 })) { failed_ = true; return false; } }
        c = FIRST_CODE + fonts_[(u64)f].count++;
        adv = (float)g.adv64 / 64 / (float)em_;
        if (!used_.push({ cp, f, c, adv, face })) { failed_ = true; return false; }
        return true;
    }

    // Поток со сжатием zlib. head - начало словаря без "<<".
    int stream(const char* head, const Text& body) {
        u64 n = body.size(), cap = n + n / 8 + 64;
        u8* z = (u8*)heap::kmalloc(cap);
        i32* scratch = (i32*)heap::kmalloc(sizeof(i32) * deflate::HASH_N);
        u64 zn = z && scratch ? deflate::encode((const u8*)body.data(), n, z, cap, scratch) : 0;
        u32 a = 1, b = 0;
        for (u64 i = 0; i < n; ++i) { a = (a + (u8)body[i]) % 65521; b = (b + a) % 65521; }
        int id = begin();
        out_.add("<<"); out_.add(head);
        if (zn) {
            u8 tail[4] = { (u8)(b >> 8), (u8)b, (u8)(a >> 8), (u8)a };
            out_.add("/Filter/FlateDecode/Length "); out_.num((i64)zn + 6); out_.add(">>\nstream\n");
            out_.add("\x78\x01", 2); out_.add((const char*)z, zn); out_.add((const char*)tail, 4);
        } else {
            out_.add("/Length "); out_.num((i64)n); out_.add(">>\nstream\n"); out_.add(body.data(), n);
        }
        out_.add("\nendstream\nendobj\n");
        if (z) heap::kfree(z);
        if (scratch) heap::kfree(scratch);
        return id;
    }

    void endPage() {
        open_ = false;
        int body = stream("", page_);
        for (u64 i = 0; i < images_.size(); ++i) allImages_.push(images_[i]);
        int id = begin();
        out_.add("<</Type/Page/Parent "); ref(PAGES); out_.add("/MediaBox[0 0 "); fixTo(out_, pw_); fixTo(out_, ph_);
        out_.add("]/Resources "); ref(RES); out_.add("/Contents "); ref(body); out_.add(">>\nendobj\n");
        if (!kids_.push(id)) failed_ = true;
    }

    int glyphProc(const Used& u) {
        PdfGlyph g; Text t;
        if (!fn_(ctx_, u.face, u.cp, g)) g = PdfGlyph{};
        int bottom = g.by - g.h;
        fixTo(t, (float)g.adv64 / 64); t.add("0 "); t.num(g.bx); t.add(" "); t.num(bottom); t.add(" ");
        t.num(g.bx + g.w); t.add(" "); t.num(g.by); t.add(" d1\n");
        if (g.w > 0 && g.h > 0 && g.cov) {
            t.add("q "); t.num(g.w); t.add(" 0 0 "); t.num(g.h); t.add(" "); t.num(g.bx); t.add(" "); t.num(bottom);
            t.add(" cm\nBI /W "); t.num(g.w); t.add(" /H "); t.num(g.h); t.add(" /IM true /BPC 1 /D [1 0] /F /AHx ID ");
            for (int y = 0; y < g.h; ++y) for (int x = 0; x < g.w; x += 8) {
                u8 b = 0;
                for (int k = 0; k < 8 && x + k < g.w; ++k) if (g.cov[y * g.w + x + k] >= 128) b |= (u8)(0x80 >> k);
                hex(t, b);
            }
            t.add(">\nEI Q\n");
        }
        return stream("", t);
    }

    void writeFont(int f) {
        Vec<int> procs, codes; Vec<float> widths; Text map;
        map.add("/CIDInit /ProcSet findresource begin\n12 dict begin\nbegincmap\n/CMapName /Yvak def\n/CMapType 2 def\n"
                "1 begincodespacerange\n<00> <FF>\nendcodespacerange\n");
        for (u64 i = 0; i < used_.size(); ++i) {
            if (used_[i].font != f) continue;
            procs.push(glyphProc(used_[i])); codes.push(used_[i].code); widths.push(used_[i].adv * (float)em_);
            map.add("1 beginbfchar\n<"); hex(map, (u8)used_[i].code); map.add("> <"); utf16(map, used_[i].cp); map.add(">\nendbfchar\n");
        }
        map.add("endcmap\nend\nend\n");
        int uni = stream("", map);
        int id = begin(); fonts_[(u64)f].obj = id;
        int box = em_ * 2;
        out_.add("<</Type/Font/Subtype/Type3/Name/Yvak");
        int face = fonts_[(u64)f].face;
        if (face & PF_MONO) out_.add("Mono");
        if (face & PF_BOLD) out_.add("Bold");
        out_.add("/FontBBox[-"); out_.num(box); out_.add(" -"); out_.num(box); out_.add(" "); out_.num(box); out_.add(" "); out_.num(box);
        out_.add("]/FontMatrix["); Text m; ratio(m); out_.add(m.data(), m.size()); out_.add("0 0 "); out_.add(m.data(), m.size());
        out_.add("0 0]/Resources<<>>/ToUnicode "); ref(uni);
        out_.add("/FirstChar "); out_.num(FIRST_CODE); out_.add("/LastChar "); out_.num(FIRST_CODE + (i64)codes.size() - 1);
        out_.add("/Widths["); for (u64 i = 0; i < widths.size(); ++i) fixTo(out_, widths[i]);
        out_.add("]/Encoding<</Differences["); out_.num(FIRST_CODE);
        for (u64 i = 0; i < codes.size(); ++i) { out_.add("/g"); out_.num(codes[i]); }
        out_.add("]>>/CharProcs<<");
        for (u64 i = 0; i < codes.size(); ++i) { out_.add("/g"); out_.num(codes[i]); out_.add(" "); ref(procs[i]); }
        out_.add(">>>>\nendobj\n");
    }
    // 1/em с семью знаками: трёх не хватило бы.
    void ratio(Text& t) const {
        u64 v = 10000000ull / (u64)em_; char b[9] = { '0', '.' };
        for (int i = 8; i >= 2; --i) { b[i] = (char)('0' + v % 10); v /= 10; }
        t.add(b, 9); t.add(" ");
    }
};
}
