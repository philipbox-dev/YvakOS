// ЫвакОС - какой документ чем читать и запись docx.
#include "parts.hpp"
#include "cfb.hpp"
#include "../ui/zipwrite.hpp"

namespace yvak::doc {
namespace {
bool ext(const char* name, const char* e) {
    u64 n = strlen(name), m = strlen(e); if (m >= n) return false;
    for (u64 i = 0; i < m; ++i) { char c = name[n - m + i]; if (c >= 'A' && c <= 'Z') c = (char)(c + 32); if (c != e[i]) return false; }
    return true;
}
}

bool knownName(const char* name) {
    static const char* const E[] = { ".doc", ".dot", ".docx", ".docm", ".dotx", ".rtf", ".odt", ".ott", ".fodt", ".fods", ".fodp", ".xls", ".xlt", ".xlsx", ".xlsm", ".ods", ".csv", ".tsv", ".ppt", ".pps", ".pptx", ".ppsx", ".odp", ".epub", ".fb2", ".fb2.zip", ".md" };
    for (const char* e : E) if (ext(name, e)) return true;
    return false;
}

u8* convert(const u8* d, u64 n, const char* name, u64& len, Result& r) {
    Rich o; Ctx c{ o, r }; bool ok = false; len = 0;
    if (n >= 4 && !memcmp(d, "PK\3\4", 4)) ok = readZip(c, d, n);
    else if (Cfb::looks(d, n)) { ok = readDoc(c, d, n); if (!ok && !r.error) { o.cut(0); ok = readXls(c, d, n); } if (!ok && !r.error) { o.cut(0); ok = readPpt(c, d, n); } }
    else if (n >= 5 && !memcmp(d, "{\\rtf", 5)) ok = readRtf(c, d, n);
    else {
        Text t; toUtf8(d, n, t);
        if (ext(name, ".fodt") || ext(name, ".fods") || ext(name, ".fodp")) ok = readFlatOdf(c, t);
        else if (ext(name, ".fb2")) ok = readFb2(c, t.data(), t.size());
        else if (ext(name, ".csv") || ext(name, ".tsv")) ok = readCsv(c, t.data(), t.size(), ext(name, ".tsv"));
        else if (ext(name, ".md")) { readMarkdown(c, t.data(), t.size()); ok = true; }
        else if (ext(name, ".doc") || ext(name, ".xls") || ext(name, ".html") || ext(name, ".htm")) { r.kind = "HTML"; readHtml(c, t.data(), t.size()); ok = true; }   // под видом .doc часто лежит HTML
        else { r.kind = "Текст"; o.put(t.data(), t.size()); ok = true; }
    }
    if (!ok) { if (!r.error) r.error = "Файл повреждён или это не тот формат."; return nullptr; }
    r.cutShort = o.full;
    return o.finish(len);
}

// ---- docx ----

namespace {
void esc(Text& t, const char* s, u64 n) { for (u64 i = 0; i < n; ++i) switch (s[i]) { case '&': t.add("&amp;"); break; case '<': t.add("&lt;"); break; case '>': t.add("&gt;"); break; default: t.add(s + i, 1); } }
}

// Имя шрифта из списка в конце документа, без списка - встроенный под этим номером.
static const char* fontOf(const u8* y, u64 n, u64 len, int id) {
    const u8* t = y + 12 + len * 5; u64 rest = n - 12 - len * 5;
    if (rest >= 5 && !memcmp(t, "YFNT", 4) && rest >= 5 + (u64)t[4] * 64)
        for (int i = 0; i < t[4]; ++i) if (t[5 + i * 64] == id && !t[5 + i * 64 + 63]) return reinterpret_cast<const char*>(t + 5 + i * 64 + 1);
    return fontName(id);
}

u8* toDocx(const u8* y, u64 n, u64& outLen) {
    outLen = 0; if (n < 12 || memcmp(y, "YKTX", 4)) return nullptr;
    u64 len = rd32(y + 8); if (12 + len * 5 > n) return nullptr;
    const char* s = reinterpret_cast<const char*>(y + 12); const Fmt* a = reinterpret_cast<const Fmt*>(y + 12 + len); Text t;
    static const char* const COL[8] = { "", "E8503A", "B8860B", "2E9E66", "2F66D8", "7D55D8", "D2508C", "808080" }; static const char* const JC[4] = { "", "center", "right", "" };
    t.add("<?xml version=\"1.0\" encoding=\"UTF-8\" standalone=\"yes\"?><w:document xmlns:w=\"http://schemas.openxmlformats.org/wordprocessingml/2006/main\"><w:body>");
    for (u64 i = 0; i <= len;) {
        u64 e = i; while (e < len && s[e] != '\n') ++e;
        u8 para = i < len ? a[i].para : 0; int h = (para & 12) >> 2;
        t.add("<w:p><w:pPr>"); if (h) { t.add("<w:pStyle w:val=\"Heading"); t.num(h); t.add("\"/>"); } if (para & (P_BULLET | P_NUM)) t.add(para & P_NUM ? "<w:numPr><w:ilvl w:val=\"0\"/><w:numId w:val=\"2\"/></w:numPr>" : "<w:numPr><w:ilvl w:val=\"0\"/><w:numId w:val=\"1\"/></w:numPr>"); if (para & 3) { t.add("<w:jc w:val=\""); t.add(JC[para & 3]); t.add("\"/>"); } t.add("</w:pPr>");
        for (u64 b = i; b < e;) {
            u64 k = b + 1; while (k < e && a[k].flags == a[b].flags && a[k].size == a[b].size && a[k].color == a[b].color) ++k;
            const Fmt& f = a[b]; t.add("<w:r><w:rPr>"); if (f.color >> C_FONT_SHIFT) { const char* nm = fontOf(y, n, len, f.color >> C_FONT_SHIFT); if (nm[0]) { t.add("<w:rFonts w:ascii=\""); esc(t, nm, strlen(nm)); t.add("\" w:hAnsi=\""); esc(t, nm, strlen(nm)); t.add("\" w:cs=\""); esc(t, nm, strlen(nm)); t.add("\"/>"); } }
            else if (f.flags & F_MONO) t.add("<w:rFonts w:ascii=\"Consolas\" w:hAnsi=\"Consolas\" w:cs=\"Consolas\"/>"); if (f.flags & F_BOLD) t.add("<w:b/>"); if (f.flags & F_STRIKE) t.add("<w:strike/>");
            if (f.color & 7) { t.add("<w:color w:val=\""); t.add(COL[f.color & 7]); t.add("\"/>"); } if (!h && f.size) { t.add("<w:sz w:val=\""); t.num(f.size * 3 / 2); t.add("\"/>"); } if (f.flags & F_UNDER) t.add("<w:u w:val=\"single\"/>"); t.add("</w:rPr>");
            for (u64 q = b; q < k;) { u64 z = q; while (z < k && s[z] != '\t') ++z; if (z > q) { t.add("<w:t xml:space=\"preserve\">"); esc(t, s + q, z - q); t.add("</w:t>"); } if (z < k) { t.add("<w:tab/>"); ++z; } q = z; }
            t.add("</w:r>"); b = k;
        }
        t.add("</w:p>"); i = e + 1; if (e >= len) break;
    }
    t.add("<w:sectPr><w:pgSz w:w=\"11906\" w:h=\"16838\"/><w:pgMar w:top=\"1134\" w:right=\"850\" w:bottom=\"1134\" w:left=\"1701\"/></w:sectPr></w:body></w:document>");
    static const char TYPES[] = "<?xml version=\"1.0\" encoding=\"UTF-8\"?><Types xmlns=\"http://schemas.openxmlformats.org/package/2006/content-types\"><Default Extension=\"rels\" ContentType=\"application/vnd.openxmlformats-package.relationships+xml\"/><Default Extension=\"xml\" ContentType=\"application/xml\"/><Override PartName=\"/word/document.xml\" ContentType=\"application/vnd.openxmlformats-officedocument.wordprocessingml.document.main+xml\"/><Override PartName=\"/word/styles.xml\" ContentType=\"application/vnd.openxmlformats-officedocument.wordprocessingml.styles+xml\"/><Override PartName=\"/word/numbering.xml\" ContentType=\"application/vnd.openxmlformats-officedocument.wordprocessingml.numbering+xml\"/></Types>";
    static const char RELS[] = "<?xml version=\"1.0\" encoding=\"UTF-8\"?><Relationships xmlns=\"http://schemas.openxmlformats.org/package/2006/relationships\"><Relationship Id=\"rId1\" Type=\"http://schemas.openxmlformats.org/officeDocument/2006/relationships/officeDocument\" Target=\"word/document.xml\"/></Relationships>";
    static const char DRELS[] = "<?xml version=\"1.0\" encoding=\"UTF-8\"?><Relationships xmlns=\"http://schemas.openxmlformats.org/package/2006/relationships\"><Relationship Id=\"rId1\" Type=\"http://schemas.openxmlformats.org/officeDocument/2006/relationships/styles\" Target=\"styles.xml\"/><Relationship Id=\"rId2\" Type=\"http://schemas.openxmlformats.org/officeDocument/2006/relationships/numbering\" Target=\"numbering.xml\"/></Relationships>";
    static const char STYLES[] = "<?xml version=\"1.0\" encoding=\"UTF-8\"?><w:styles xmlns:w=\"http://schemas.openxmlformats.org/wordprocessingml/2006/main\"><w:docDefaults><w:rPrDefault><w:rPr><w:rFonts w:ascii=\"Calibri\" w:hAnsi=\"Calibri\" w:cs=\"Calibri\"/><w:sz w:val=\"24\"/></w:rPr></w:rPrDefault></w:docDefaults><w:style w:type=\"paragraph\" w:default=\"1\" w:styleId=\"Normal\"><w:name w:val=\"Normal\"/></w:style>"
        "<w:style w:type=\"paragraph\" w:styleId=\"Heading1\"><w:name w:val=\"heading 1\"/><w:basedOn w:val=\"Normal\"/><w:next w:val=\"Normal\"/><w:pPr><w:outlineLvl w:val=\"0\"/></w:pPr><w:rPr><w:b/><w:sz w:val=\"44\"/></w:rPr></w:style><w:style w:type=\"paragraph\" w:styleId=\"Heading2\"><w:name w:val=\"heading 2\"/><w:basedOn w:val=\"Normal\"/><w:next w:val=\"Normal\"/><w:pPr><w:outlineLvl w:val=\"1\"/></w:pPr><w:rPr><w:b/><w:sz w:val=\"36\"/></w:rPr></w:style><w:style w:type=\"paragraph\" w:styleId=\"Heading3\"><w:name w:val=\"heading 3\"/><w:basedOn w:val=\"Normal\"/><w:next w:val=\"Normal\"/><w:pPr><w:outlineLvl w:val=\"2\"/></w:pPr><w:rPr><w:b/><w:sz w:val=\"28\"/></w:rPr></w:style></w:styles>";
    static const char NUMS[] = "<?xml version=\"1.0\" encoding=\"UTF-8\"?><w:numbering xmlns:w=\"http://schemas.openxmlformats.org/wordprocessingml/2006/main\"><w:abstractNum w:abstractNumId=\"0\"><w:lvl w:ilvl=\"0\"><w:start w:val=\"1\"/><w:numFmt w:val=\"bullet\"/><w:lvlText w:val=\"•\"/><w:pPr><w:ind w:left=\"720\" w:hanging=\"360\"/></w:pPr></w:lvl></w:abstractNum><w:abstractNum w:abstractNumId=\"1\"><w:lvl w:ilvl=\"0\"><w:start w:val=\"1\"/><w:numFmt w:val=\"decimal\"/><w:lvlText w:val=\"%1.\"/><w:pPr><w:ind w:left=\"720\" w:hanging=\"360\"/></w:pPr></w:lvl></w:abstractNum><w:num w:numId=\"1\"><w:abstractNumId w:val=\"0\"/></w:num><w:num w:numId=\"2\"><w:abstractNumId w:val=\"1\"/></w:num></w:numbering>";
    auto part = [](const char* nm, const char* p, u64 l) { return zip::Entry{ nm, reinterpret_cast<const u8*>(p), l, false, 0, 0x21 }; };
    zip::Entry e[6] = { part("[Content_Types].xml", TYPES, sizeof(TYPES) - 1), part("_rels/.rels", RELS, sizeof(RELS) - 1), part("word/document.xml", t.data(), t.size()), part("word/_rels/document.xml.rels", DRELS, sizeof(DRELS) - 1), part("word/styles.xml", STYLES, sizeof(STYLES) - 1), part("word/numbering.xml", NUMS, sizeof(NUMS) - 1) };
    u64 cap = zip::bound(e, 6); Vec<u8> out, hash; if (!out.reserve(cap) || !hash.reserve(sizeof(i32) * deflate::HASH_N)) return nullptr;
    outLen = zip::build(e, 6, out.data(), cap, reinterpret_cast<i32*>(hash.data()));
    return outLen ? out.take() : nullptr;
}
}
