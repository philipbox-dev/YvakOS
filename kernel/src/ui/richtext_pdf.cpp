// ЫвакОС - документ редактора на листах PDF: строки берутся из экранной раскладки.
#include "richtext.hpp"
#include "../doc/pdfwrite.hpp"

namespace yvak::ui {
namespace {
// Бумага белая, поэтому цвета темы не годятся: основной текст чёрный.
u32 inkOf(int color) {
    if (color == 0) return 0x000000;
    if (color == 7) return 0x666666;
    return rtColor(color) & 0xFFFFFF;
}
}

void RichEdit::writePdf(doc::PdfWriter& out, float pw, float ph) {
    layout();
    const float k = pw / (float)pageW;
    const int room = (int)(ph / k) - margin * 2;
    out.beginPage(pw, ph);
    int pageTop = 0, num = 0;
    u8 prevPara = 0;
    for (int i = 0; i < nln_; ++i) {
        const Line& L = ln_[i];
        if (L.top > pageTop && L.top + L.h - pageTop > room) { out.beginPage(pw, ph); pageTop = L.top; }
        bool first = i == 0 || ln_[i - 1].start + ln_[i - 1].len < L.start;
        if (first) {
            num = L.para & PA_NUM ? (prevPara & PA_NUM ? num + 1 : 1) : 0;
            prevPara = L.para;
        }
        int base = margin + indentOf(L.para), spare = textW() - indentOf(L.para) - L.w;
        u8 al = L.para & PA_ALIGN;
        if (al == AL_P_CENTER) base += spare / 2;
        else if (al == AL_P_RIGHT) base += spare;
        const int y = margin + L.top - pageTop + L.asc;

        if (first && L.para & PA_BULLET) {
            out.text(0, 16 * k, (float)(margin + 5) * k, (float)y * k, 0, "\xE2\x80\xA2", 3);
        } else if (first && L.para & PA_NUM) {
            doc::Text t; t.num(num); t.add(".");
            Attr ma = L.start < len_ ? attr_[L.start] : pending_;
            out.text(0, (float)effSize(ma) * k, (float)margin * k, (float)y * k, 0, t.data(), t.size());
        }

        int end = L.start + L.len, cx = base;
        for (int j = L.start; j < end;) {
            int e = runEnd(j, end);
            const Attr& at = attr_[j];
            const Face* f = faceAt(at);
            int face = ((at.flags & RT_BOLD) || (at.para & PA_HEAD) ? doc::PF_BOLD : 0) | (at.flags & RT_MONO ? doc::PF_MONO : 0) | rtFont(at) << doc::PF_FONT_SHIFT;
            u32 ink = inkOf(at.color & 7);
            // По словам: ширины на экране округлены, и к концу длинной строки набежал бы сдвиг.
            for (int a = j; a < e;) {
                int b = a;
                while (b < e && buf_[b] != ' ') ++b;
                while (b < e && buf_[b] == ' ') ++b;
                int x0 = textWidth(f, buf_ + j, a - j), x1 = textWidth(f, buf_ + j, b - j);
                out.text(face, (float)effSize(at) * k, (float)(cx + x0) * k, (float)y * k, ink, buf_ + a, (u64)(b - a), (float)(x1 - x0) * k);
                a = b;
            }
            int w = textWidth(f, buf_ + j, e - j);
            if (at.flags & RT_UNDER) out.rect((float)cx * k, (float)(y + 2) * k, (float)w * k, k, ink);
            if (at.flags & RT_STRIKE) out.rect((float)cx * k, (float)(y - ascent(f) / 3) * k, (float)w * k, k, ink);
            cx += w;
            j = e;
        }
    }
}
}
