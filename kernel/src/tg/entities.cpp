// ЫвакОС - разметка сообщений. Сервер считает смещения в единицах UTF-16, а весь
// остальной код живёт в байтах UTF-8, так что на входе и выходе идёт перевод. Смайл
// перед жирным словом занимает 4 байта, но 2 единицы: без этого выделение уезжает.
#include "client_state.hpp"

namespace yvak::tg {
namespace {
constexpr u32 MAX_URL = 1024;

struct Pair { const char* mark; u8 kind; };
const Pair PAIRS[] = { { "**", SP_BOLD }, { "__", SP_ITALIC }, { "~~", SP_STRIKE }, { "||", SP_SPOILER } };

int seqLen(u8 c) { return c < 0x80 ? 1 : c >= 0xF0 ? 4 : c >= 0xE0 ? 3 : c >= 0xC0 ? 2 : 1; }

int byteOffset(const char* s, int len, int units) {
    int i = 0, u = 0;
    while (i < len && u < units) {
        int n = seqLen((u8)s[i]);
        u += n == 4 ? 2 : 1;
        i += n;
    }
    return i < len ? i : len;
}

int unitOffset(const char* s, int bytes) {
    int i = 0, u = 0;
    while (i < bytes) {
        int n = seqLen((u8)s[i]);
        u += n == 4 ? 2 : 1;
        i += n;
    }
    return u;
}

bool spanKind(u32 id, u8& kind) {
    switch (id) {
        case C_messageEntityBold: kind = SP_BOLD; return true;
        case C_messageEntityItalic: kind = SP_ITALIC; return true;
        case C_messageEntityUnderline: kind = SP_UNDERLINE; return true;
        case C_messageEntityStrike: kind = SP_STRIKE; return true;
        case C_messageEntitySpoiler: kind = SP_SPOILER; return true;
        case C_messageEntityCode: kind = SP_CODE; return true;
        case C_messageEntityPre: kind = SP_PRE; return true;
        case C_messageEntityBlockquote: kind = SP_QUOTE; return true;
        case C_messageEntityTextUrl: kind = SP_LINK; return true;
        case C_messageEntityUrl: kind = SP_URL; return true;
        case C_messageEntityMention: case C_messageEntityMentionName: case C_messageEntityHashtag:
        case C_messageEntityBotCommand: case C_messageEntityCashtag: case C_messageEntityEmail: case C_messageEntityPhone:
            kind = SP_ACCENT;
            return true;
        default: return false;
    }
}

void sortSpans(TextSpan* s, int n) {
    for (int i = 1; i < n; ++i) {
        TextSpan t = s[i];
        int k = i;
        for (; k > 0 && s[k - 1].from > t.from; --k) s[k] = s[k - 1];
        s[k] = t;
    }
}

const char* findMark(const char* s, const char* mark) {
    int n = (int)strlen(mark);
    for (; *s; ++s) if (!strncmp(s, mark, (u64)n)) return s;
    return nullptr;
}

const char* findOnLine(const char* s, char c) {
    for (; *s && *s != '\n'; ++s) if (*s == c) return s;
    return nullptr;
}

bool urlAllowed(const char* s) {
    return !strncmp(s, "http://", 7) || !strncmp(s, "https://", 8) || !strncmp(s, "tg://", 5);
}

// Строка после ``` считается языком, если дальше перевод строки: ```cpp\n
const char* skipLanguage(const char* s) {
    const char* p = s;
    while ((*p >= 'a' && *p <= 'z') || (*p >= 'A' && *p <= 'Z') || (*p >= '0' && *p <= '9') || *p == '+' || *p == '#') ++p;
    return *p == '\n' ? p + 1 : s;
}

struct Item {
    TextSpan span;
    const char* url;
    int ulen;
};

struct Builder {
    char* out;
    int n = 0, ns = 0, maxSpans;
    Item items[MAX_SPANS];
    void put(const char* s, int k) { memcpy(out + n, s, (u64)k); n += k; }
    void add(int from, int to, u8 kind, const char* url = nullptr, int ulen = 0) {
        if (ns >= maxSpans || ns >= MAX_SPANS || to <= from) return;
        items[ns++] = { { from, to, kind, 0 }, url, ulen };
    }
    // Адреса лежат в том же куске сразу за текстом: отдельно их пришлось бы освобождать.
    int finish(TextSpan* spans) {
        out[n++] = 0;
        for (int i = 1; i < ns; ++i) {
            Item t = items[i];
            int k = i;
            for (; k > 0 && items[k - 1].span.from > t.span.from; --k) items[k] = items[k - 1];
            items[k] = t;
        }
        for (int i = 0; i < ns; ++i) {
            spans[i] = items[i].span;
            if (!items[i].url) continue;
            spans[i].url = n;
            put(items[i].url, items[i].ulen);
            out[n++] = 0;
        }
        return ns;
    }
};

const char* parseCode(Builder& b, const char* s) {
    if (!strncmp(s, "```", 3)) {
        const char* body = skipLanguage(s + 3);
        const char* end = findMark(body, "```");
        if (!end || end == body) return nullptr;
        int len = (int)(end - body);
        if (body[len - 1] == '\n') --len;
        int from = b.n;
        b.put(body, len);
        b.add(from, b.n, SP_PRE);
        return end + 3;
    }
    const char* end = findOnLine(s + 1, '`');
    if (!end || end == s + 1) return nullptr;
    int from = b.n;
    b.put(s + 1, (int)(end - s - 1));
    b.add(from, b.n, SP_CODE);
    return end + 1;
}

const char* parseLink(Builder& b, const char* s) {
    const char* close = findOnLine(s + 1, ']');
    if (!close || close == s + 1 || close[1] != '(') return nullptr;
    const char* end = findOnLine(close + 2, ')');
    if (!end || (u32)(end - close - 2) > MAX_URL) return nullptr;
    int ulen = (int)(end - close - 2);
    char head[9] = {};
    memcpy(head, close + 2, (u64)(ulen < 8 ? ulen : 8));
    if (!urlAllowed(head)) return nullptr;
    int from = b.n;
    b.put(s + 1, (int)(close - s - 1));
    b.add(from, b.n, SP_LINK, close + 2, ulen);
    return end + 1;
}
}

int parseMarkdown(const char* in, char* out, TextSpan* spans, int maxSpans) {
    Builder b;
    b.out = out;
    b.maxSpans = maxSpans;
    int open[4] = { -1, -1, -1, -1 };
    const char* s = in;
    while (*s) {
        if (*s == '`' || *s == '[') {
            const char* next = *s == '`' ? parseCode(b, s) : parseLink(b, s);
            if (next) { s = next; continue; }
        }
        bool handled = false;
        for (int i = 0; i < 4 && !handled; ++i) {
            const char* m = PAIRS[i].mark;
            if (s[0] != m[0] || s[1] != m[1]) continue;
            if (open[i] >= 0) {
                b.add(open[i], b.n, PAIRS[i].kind);
                open[i] = -1;
                s += 2;
                handled = true;
            } else if (s[2] && s[2] != ' ' && s[2] != '\n') {
                const char* end = findMark(s + 2, m);
                if (end && end != s + 2) { open[i] = b.n; s += 2; handled = true; }
            }
        }
        if (handled) continue;
        int k = seqLen((u8)*s);
        int have = 0;
        while (have < k && s[have]) ++have;
        b.put(s, have);
        s += have;
    }
    return b.finish(spans);
}

int markdownOf(const char* text, const TextSpan* spans, int n, char* out, int cap) {
    int len = (int)strlen(text), k = 0;
    auto put = [&](const char* s) { for (; *s && k < cap - 1; ++s) out[k++] = *s; };
    auto mark = [](u8 kind) -> const char* {
        switch (kind) {
            case SP_BOLD: return "**";
            case SP_ITALIC: return "__";
            case SP_STRIKE: return "~~";
            case SP_SPOILER: return "||";
            case SP_CODE: return "`";
            default: return nullptr;
        }
    };
    for (int pos = 0; pos <= len; ++pos) {
        for (int i = n - 1; i >= 0; --i) {
            if (spans[i].to != pos) continue;
            if (spans[i].kind == SP_PRE) put("\n```");
            else if (spans[i].kind == SP_LINK) { put("]("); put(text + spans[i].url); put(")"); }
            else if (const char* m = mark(spans[i].kind)) put(m);
        }
        for (int i = 0; i < n; ++i) {
            if (spans[i].from != pos) continue;
            if (spans[i].kind == SP_PRE) put("```\n");
            else if (spans[i].kind == SP_LINK) put("[");
            else if (const char* m = mark(spans[i].kind)) put(m);
        }
        if (pos < len && k < cap - 1) out[k++] = text[pos];
    }
    out[k] = 0;
    return k;
}

void readEntities(Msg& m, const Vec* v) {
    if (!m.text || !v) return;
    int len = (int)strlen(m.text);
    int source[MAX_SPANS];
    u32 extra = 0;
    for (int i = 0; i < v->n && m.nspans < MAX_SPANS; ++i) {
        const Obj* e = v->items[i].o;
        u8 kind;
        if (!e || !spanKind(e->id, kind)) continue;
        int offset = (int)e->num("offset");
        int from = byteOffset(m.text, len, offset), to = byteOffset(m.text, len, offset + (int)e->num("length"));
        if (to <= from) continue;
        if (kind == SP_LINK) extra += (u32)strlen(e->str("url")) + 1;
        source[m.nspans] = i;
        m.spans[m.nspans++] = { from, to, kind, 0 };
    }
    char* block = extra ? (char*)io::alloc((u64)len + 1 + extra) : nullptr;
    if (block) {
        memcpy(block, m.text, (u64)len + 1);
        u32 at = (u32)len + 1;
        for (int i = 0; i < m.nspans; ++i) {
            if (m.spans[i].kind != SP_LINK) continue;
            const char* u = v->items[source[i]].o->str("url");
            u32 n = (u32)strlen(u) + 1;
            memcpy(block + at, u, n);
            m.spans[i].url = (int)at;
            at += n;
        }
        io::release(m.text);
        m.text = block;
    } else if (extra) {
        // Памяти на адреса нет: текст важнее, ссылка остаётся просто выделенной.
        for (int i = 0; i < m.nspans; ++i) if (m.spans[i].kind == SP_LINK) m.spans[i].kind = SP_ACCENT;
    }
    sortSpans(m.spans, m.nspans);
}

void putEntities(Out& o, const char* text, const TextSpan* spans, int n) {
    o.vec((u32)n);
    for (int i = 0; i < n; ++i) {
        const TextSpan& s = spans[i];
        int from = unitOffset(text, s.from), units = unitOffset(text, s.to) - from;
        switch (s.kind) {
            case SP_BOLD: o.u32le(C_messageEntityBold); break;
            case SP_ITALIC: o.u32le(C_messageEntityItalic); break;
            case SP_STRIKE: o.u32le(C_messageEntityStrike); break;
            case SP_SPOILER: o.u32le(C_messageEntitySpoiler); break;
            case SP_CODE: o.u32le(C_messageEntityCode); break;
            case SP_PRE: o.u32le(C_messageEntityPre); break;
            default: o.u32le(C_messageEntityTextUrl); break;
        }
        o.u32le((u32)from).u32le((u32)units);
        if (s.kind == SP_PRE) o.str("");
        else if (s.kind == SP_LINK) o.str(text + s.url);
    }
}
}
