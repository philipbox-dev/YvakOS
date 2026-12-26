// ЫвакОС - текст сообщения с разметкой. Жирный и моноширинный шире обычного, поэтому
// переносить надо с учётом начертания каждого куска, а обычный wrapLines этого не умеет.
// Один обход служит замеру, рисованию и нажатиям: разойтись они не могут.
#include "tg_view_util.hpp"

namespace yvak::desk {
using namespace tg;
namespace {
constexpr int QUOTE_INDENT = 12, PRE_INDENT = 8, SPOILER_SHADE = 110, MAX_WIDTH = 1 << 20;
constexpr u32 BIT_BLOCK = 1u << SP_PRE | 1u << SP_QUOTE;

struct Run {
    int off, n, x, y, w;
    u32 style;
    int span;                 // ссылка или скрытый текст под этим куском
};

// Размер текста из настроек. Средний совпадает с обычным шрифтом интерфейса.
constexpr int TEXT_SIZES[] = { 13, 14, 17 };
int textSize() { return TEXT_SIZES[iclamp(cfgInt("tg.textSize", 1), 0, 2)]; }

const Face* faceOf(u32 style) {
    const Fonts& F = fonts();
    if (style & (1u << SP_CODE | 1u << SP_PRE)) return F.mono;
    if (style & 1u << SP_BOLD) return font(textSize(), SEMIBOLD);
    return font(textSize(), REGULAR);
}

u32 styleAt(const Msg& m, int pos, int& span) {
    u32 style = 0;
    span = -1;
    for (int i = 0; i < m.nspans; ++i) {
        const TextSpan& s = m.spans[i];
        if (pos < s.from || pos >= s.to) continue;
        style |= 1u << s.kind;
        if (s.kind == SP_LINK || s.kind == SP_URL || s.kind == SP_SPOILER || (s.kind == SP_ACCENT && m.text[s.from] == '@')) span = i;
    }
    return style;
}

int segmentEnd(const Msg& m, const char* s, int pos, int len) {
    int end = pos;
    while (end < len && s[end] != '\n') ++end;
    for (int i = 0; i < m.nspans; ++i) {
        const TextSpan& t = m.spans[i];
        if (t.from > pos && t.from < end) end = t.from;
        if (t.to > pos && t.to < end) end = t.to;
    }
    return end;
}

int indentOf(u32 style) { return style & 1u << SP_QUOTE ? QUOTE_INDENT : style & 1u << SP_PRE ? PRE_INDENT : 0; }

// Сколько байт уходит на эту строку. Режем по пробелу, а слово длиннее строки по буквам.
int fitRun(const Face* f, const char* s, int n, int room, bool lineEmpty) {
    int fit = fitBytes(f, s, n, room);
    if (fit >= n) return n;
    int cut = fit;
    while (cut > 0 && s[cut] != ' ') --cut;
    if (cut > 0) return cut + 1;
    if (!lineEmpty) return 0;
    if (fit > 0) return fit;
    int one = 1;
    while (one < n && ((u8)s[one] & 0xC0) == 0x80) ++one;
    return one;
}

template <class Emit>
void walk(const Msg& m, int width, int lineH, int& lines, int& lastX, int& longest, Emit emit) {
    const char* s = m.text;
    int len = (int)strlen(s), pos = 0, x = 0, y = 0;
    u32 prevBlock = 0;
    longest = 0;
    auto newline = [&]() { longest = imax(longest, x); x = 0; y += lineH; };
    while (pos < len) {
        if (s[pos] == '\n') { newline(); ++pos; prevBlock = 0; continue; }
        int span;
        u32 style = styleAt(m, pos, span);
        u32 block = style & BIT_BLOCK;
        // Блок всегда начинается и заканчивается на своей строке.
        if (block != prevBlock && x) newline();
        prevBlock = block;
        int end = segmentEnd(m, s, pos, len);
        const Face* f = faceOf(style);
        int indent = indentOf(style);
        while (pos < end) {
            if (x < indent) x = indent;
            int n = fitRun(f, s + pos, end - pos, width - x, x == indent);
            if (!n) { newline(); continue; }
            int w = textWidth(f, s + pos, n);
            emit(Run{ pos, n, x, y, w, style, span });
            x += w;
            pos += n;
            if (pos < end) newline();
        }
    }
    longest = imax(longest, x);
    lines = y / lineH + 1;
    lastX = x;
}

void paintRun(Painter& p, const Msg& m, const Run& r, Rect box, int lineH, bool open, Color bg) {
    const Theme& t = theme();
    int x = box.x + r.x, y = box.y + r.y;
    if (r.style & 1u << SP_PRE) p.fillRound(Rect(box.x, y, box.w, lineH), 3, mix(bg, t.text, 22));
    if (r.style & 1u << SP_QUOTE) p.fill(Rect(box.x, y, 3, lineH), t.accent);
    if (r.style & 1u << SP_CODE) p.fillRound(Rect(x - 1, y + 1, r.w + 2, lineH - 2), 3, mix(bg, t.text, 22));
    if ((r.style & 1u << SP_SPOILER) && !open) {
        p.fillRound(Rect(x, y + 2, r.w, lineH - 4), 3, mix(bg, t.text, SPOILER_SHADE));
        return;
    }
    bool link = r.style & (1u << SP_LINK | 1u << SP_URL | 1u << SP_ACCENT);
    Color c = link ? t.accent : r.style & (1u << SP_CODE | 1u << SP_PRE) ? mix(t.text, t.accent, 130) : t.text;
    p.setSlant(r.style & 1u << SP_ITALIC ? 3 : 0);
    p.text(x, y, m.text + r.off, faceOf(r.style), c, r.n);
    p.setSlant(0);
    if (r.style & 1u << SP_STRIKE) p.fill(Rect(x, y + lineH / 2, r.w, 1), c);
    if (r.style & (1u << SP_UNDERLINE | 1u << SP_LINK)) p.fill(Rect(x, y + lineH - 3, r.w, 1), c);
}
}

TextBox tgTextMeasure(const Msg& m, int width) {
    const Face* f = font(textSize(), REGULAR);
    int lineH = lineHeight(f);
    TextBox b{};
    if (!m.nspans) {
        b.h = measureWrap(width, m.text, f);
        b.last = wrapLastLine(width, m.text, f);
        for (const char* s = m.text; *s;) {
            int n = 0;
            while (s[n] && s[n] != '\n') ++n;
            b.longest = imax(b.longest, textWidth(f, s, n));
            s += n;
            if (*s) ++s;
        }
        return b;
    }
    int lines = 1, skip = 0;
    walk(m, MAX_WIDTH, lineH, lines, skip, b.longest, [](const Run&) {});
    walk(m, width, lineH, lines, b.last, skip, [](const Run&) {});
    b.h = lines * lineH;
    return b;
}

void tgTextPaint(Painter& p, const Msg& m, Rect box, bool spoilerOpen, Color bg) {
    const Face* f = font(textSize(), REGULAR);
    if (!m.nspans) { p.textWrap(Rect(box.x, box.y, box.w, 4096), m.text, f, theme().text); return; }
    int lineH = lineHeight(f), lines, last, longest;
    walk(m, box.w, lineH, lines, last, longest, [&](const Run& r) { paintRun(p, m, r, box, lineH, spoilerOpen, bg); });
}

int tgTextSpanAt(const Msg& m, int width, int x, int y) {
    if (!m.nspans) return -1;
    int lineH = lineHeight(font(textSize(), REGULAR)), lines, last, longest, hit = -1;
    walk(m, width, lineH, lines, last, longest, [&](const Run& r) {
        if (r.span >= 0 && Rect(r.x, r.y, r.w, lineH).contains(x, y)) hit = r.span;
    });
    return hit;
}
}
