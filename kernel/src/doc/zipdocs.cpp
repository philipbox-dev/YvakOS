// ЫвакОС - документы, которые на деле zip с XML внутри: docx, xlsx, pptx, odt, ods, odp, epub.
#include "parts.hpp"
#include "xml.hpp"
#include "../lib/unzip.hpp"

namespace yvak::doc {
namespace {
constexpr u64 MAX_PART = 128u << 20;

struct Zip {
    unzip::Archive a;
    bool load(const char* name, Text& t) {
        unzip::Entry e;
        t.clear();
        if (!a.find(name, e) || e.size > MAX_PART || !t.resize(e.size)) return false;
        if (!a.extract(e, reinterpret_cast<u8*>(t.data()))) { t.clear(); return false; }
        return true;
    }
};

// "папка/файл" + "../media/x.png" -> путь внутри архива.
void joinPath(const char* base, const char* rel, char* out, int cap) {
    int k = 0;
    if (*rel == '/') ++rel;
    else { int slash = -1; for (int i = 0; base[i]; ++i) if (base[i] == '/') slash = i; for (; k <= slash && k < cap - 1; ++k) out[k] = base[k]; }
    while (*rel && *rel != '#' && k < cap - 1) {
        if (rel[0] == '.' && rel[1] == '.' && rel[2] == '/') { rel += 3; if (k) --k; while (k && out[k - 1] != '/') --k; continue; }
        if (rel[0] == '.' && rel[1] == '/') { rel += 2; continue; }
        auto hex = [](char c) { return c >= '0' && c <= '9' ? c - '0' : (c | 32) >= 'a' && (c | 32) <= 'f' ? (c | 32) - 'a' + 10 : -1; };
        if (*rel == '%' && hex(rel[1]) >= 0 && hex(rel[2]) >= 0) { out[k++] = (char)(hex(rel[1]) * 16 + hex(rel[2])); rel += 3; continue; }
        out[k++] = *rel++;
    }
    out[k] = 0;
}

struct Rel { char id[40]; char target[216]; };
// Связи части: _rels/имя.rels рядом с ней.
void loadRels(Zip& z, const char* part, Vec<Rel>& out) {
    char p[300]; int slash = -1, n = (int)strlen(part);
    if (n > 250) return;
    for (int i = 0; i < n; ++i) if (part[i] == '/') slash = i;
    memcpy(p, part, (u64)slash + 1); memcpy(p + slash + 1, "_rels/", 6); memcpy(p + slash + 7, part + slash + 1, (u64)(n - slash - 1)); memcpy(p + n + 6, ".rels", 6);
    Text t; if (!z.load(p, t)) return;
    Xml x(t.data(), t.size());
    for (Xml::Tok k; (k = x.next()) != Xml::END;) {
        if (k != Xml::OPEN || !x.is("Relationship")) continue;
        Rel r; char tg[216];
        if (!x.attr("Id", r.id, sizeof(r.id)) || !x.attr("Target", tg, sizeof(tg))) continue;
        joinPath(part, tg, r.target, sizeof(r.target));
        out.push(r);
    }
}
const char* relTarget(const Vec<Rel>& r, const char* id) { for (u64 i = 0; i < r.size(); ++i) if (!strcmp(r[i].id, id)) return r[i].target; return nullptr; }

u32 hexColor(const char* s) {
    if (*s == '#') ++s;
    u32 v = 0; int k = 0;
    for (; k < 6; ++k) { int d = s[k] >= '0' && s[k] <= '9' ? s[k] - '0' : (s[k] | 32) >= 'a' && (s[k] | 32) <= 'f' ? (s[k] | 32) - 'a' + 10 : -1; if (d < 0) return 0; v = v * 16 + (u32)d; }
    return v;
}
u8 ptSize(int half) { int px = half * 2 / 3; return (u8)(px < 11 ? 11 : px > 44 ? 44 : px); }     // половинки пункта -> точки

// ---- docx ----

struct Style { char id[40]; char base[40]; int head, jc; int flags, size; };

struct Docx {
    Ctx& c; Vec<Style> styles; Vec<int> numIds;       // numId * 2 + 1, если список с номерами
    explicit Docx(Ctx& x) : c(x) {}

    const Style* find(const char* id) const { for (u64 i = 0; i < styles.size(); ++i) if (!strcmp(styles[i].id, id)) return &styles[i]; return nullptr; }

    void readStyles(const Text& t) {
        Xml x(t.data(), t.size()); Style s{}; bool in = false;
        for (Xml::Tok k; (k = x.next()) != Xml::END;) {
            if (k == Xml::CLOSE && in && x.is("style")) { styles.push(s); in = false; continue; }
            if (k != Xml::OPEN) continue;
            char v[64];
            if (x.is("style")) { s = Style{}; s.jc = -1; in = x.attr("styleId", s.id, sizeof(s.id)); continue; }
            if (!in) continue;
            if (x.is("name") && x.attr("val", v, sizeof(v))) {
                if (!strncmp(v, "heading ", 8) || !strncmp(v, "Heading ", 8)) s.head = v[8] - '0';
                else if (!strcmp(v, "Title") || !strcmp(v, "title")) s.head = 1;
            } else if (x.is("basedOn")) x.attr("val", s.base, sizeof(s.base));
            else if (x.is("outlineLvl")) { int l = x.attrInt("val", 9); if (l < 9) s.head = l + 1; }
            else if (x.is("jc")) { x.attr("val", v, sizeof(v)); s.jc = align(v); }
            else if (x.is("b")) { if (x.on()) s.flags |= F_BOLD; }
            else if (x.is("sz")) s.size = x.attrInt("val", 0);
        }
        // Унаследованное от родителя (хватает нескольких шагов).
        for (int pass = 0; pass < 6; ++pass) for (u64 i = 0; i < styles.size(); ++i) {
            const Style* b = styles[i].base[0] ? find(styles[i].base) : nullptr; if (!b) continue;
            if (!styles[i].head) styles[i].head = b->head;
            if (styles[i].jc < 0) styles[i].jc = b->jc;
            if (!styles[i].size) styles[i].size = b->size;
            styles[i].flags |= b->flags;
        }
    }
    static int align(const char* v) { return !strcmp(v, "center") ? P_CENTER : !strcmp(v, "right") || !strcmp(v, "end") ? P_RIGHT : 0; }

    void readNumbering(const Text& t) {
        struct Abs { int id; bool num; }; Vec<Abs> abs; Xml x(t.data(), t.size()); int cur = -1, num = -1; bool first = false;
        for (Xml::Tok k; (k = x.next()) != Xml::END;) {
            if (k != Xml::OPEN) continue;
            char v[32];
            if (x.is("abstractNum")) { cur = x.attrInt("abstractNumId", -1); first = true; }
            else if (x.is("numFmt") && first) { x.attr("val", v, sizeof(v)); abs.push({ cur, strcmp(v, "bullet") && strcmp(v, "none") }); first = false; }
            else if (x.is("num")) num = x.attrInt("numId", -1);
            else if (x.is("abstractNumId") && num >= 0) { int a = x.attrInt("val", -1); for (u64 i = 0; i < abs.size(); ++i) if (abs[i].id == a) numIds.push(num * 2 + abs[i].num); num = -1; }
        }
    }

    // Общий обход: абзацы и таблицы. В ячейке таблицы текст копится отдельно.
    void body(const Text& t) {
        Xml x(t.data(), t.size());
        struct Lvl { Table* t; u64 cellAt; int span; bool bold; }; Vec<Lvl> tab;
        Rich cell; Rich* o = &c.o;
        u64 pStart = 0; u8 para = 0; int pFlags = 0, pSize = 0; bool inP = false, inPPr = false, inField = false; Fmt run;
        int fields = 0;
        for (Xml::Tok k; (k = x.next()) != Xml::END && !c.o.full;) {
            if (k == Xml::OPEN) {
                char v[64];
                if (x.is("p")) { inP = true; pStart = o->size(); para = 0; pFlags = pSize = 0; run = Fmt{}; }
                else if (x.is("pPr")) inPPr = true;
                else if (x.is("pStyle") && inPPr) {
                    x.attr("val", v, sizeof(v));
                    if (const Style* s = find(v)) { if (s->head) para |= headPara(s->head); if (s->jc > 0) para |= (u8)s->jc; pFlags = s->flags; pSize = s->size; }
                } else if (x.is("jc") && inPPr) { x.attr("val", v, sizeof(v)); para = (u8)((para & ~3) | align(v)); }
                else if (x.is("outlineLvl") && inPPr) { int l = x.attrInt("val", 9); if (l < 9 && !(para & 12)) para |= headPara(l + 1); }
                else if (x.is("numId") && inPPr) { int id = x.attrInt("val", 0); if (id && !(para & 12)) { para |= P_BULLET; for (u64 i = 0; i < numIds.size(); ++i) if (numIds[i] == id * 2 + 1) para = (u8)((para & ~P_BULLET) | P_NUM); } }
                else if (x.is("r")) { run = Fmt{}; run.flags = (u8)pFlags; if (pSize) run.size = ptSize(pSize); }
                else if (!inPPr && x.is("b")) { if (x.on()) run.flags |= F_BOLD; else run.flags &= (u8)~F_BOLD; }
                else if (!inPPr && x.is("u")) { if (x.on()) run.flags |= F_UNDER; }
                else if (!inPPr && (x.is("strike") || x.is("dstrike"))) { if (x.on()) run.flags |= F_STRIKE; }
                else if (!inPPr && x.is("sz")) { int s = x.attrInt("val", 0); if (s) run.size = ptSize(s); }
                else if (!inPPr && x.is("color")) { if (x.attr("val", v, sizeof(v)) && strcmp(v, "auto")) run.color = (u8)((run.color & ~7) | nearColor(hexColor(v))); }
                else if (!inPPr && x.is("rFonts")) { v[0] = 0; x.attr("ascii", v, sizeof(v)); run.color = (u8)((run.color & 7) | fontBits(v)); if (!strncmp(v, "Courier", 7) || !strncmp(v, "Consolas", 8) || strHas(v, "Mono")) run.flags |= F_MONO; }
                else if (x.is("tab") && inP && !inPPr) { o->f = run; o->put("\t"); }
                else if ((x.is("br") || x.is("cr")) && inP) { o->f = run; o->nl(); }
                else if (x.is("noBreakHyphen")) { o->f = run; o->put("-"); }
                else if (x.is("fldChar")) { x.attr("fldCharType", v, sizeof(v)); if (!strcmp(v, "begin")) { ++fields; inField = true; } else if (!strcmp(v, "separate")) inField = false; else if (fields) { --fields; inField = false; } }
                else if (x.is("t") && !inField) {
                    o->f = run; o->f.para = para;
                    for (Xml::Tok q; (q = x.next()) == Xml::TEXT;) x.text([&](const char* s, u64 n) { for (u64 i = 0; i < n; ++i) if (s[i] != '\n') o->put(s + i, 1); else o->put(" "); });
                }
                // Удалённое при правке, запасной вариант фигуры и коды полей не показываем.
                else if (x.is("del") || x.is("Fallback") || x.is("instrText") || x.is("moveFrom") || x.is("sectPr")) x.skip();
                else if (x.is("tbl")) { void* m = heap::kmalloc(sizeof(Table)); if (!m) return; Lvl l{ new (m) Table(), 0, 1, false }; tab.push(l); o = &cell; if (tab.size() == 1) cell.cut(0); }
                else if (x.is("tc") && tab.size()) { tab[tab.size() - 1].cellAt = cell.size(); tab[tab.size() - 1].span = 1; }
                else if (x.is("gridSpan") && tab.size()) tab[tab.size() - 1].span = x.attrInt("val", 1);
            } else if (k == Xml::CLOSE) {
                if (x.is("pPr")) inPPr = false;
                else if (x.is("p") && inP) { o->f = Fmt{}; o->f.para = para; o->nl(); o->setPara(pStart < o->size() ? pStart : o->size(), para); inP = false; }
                else if (x.is("tc") && tab.size()) {
                    Lvl& l = tab[tab.size() - 1]; u64 a = l.cellAt < cell.size() ? l.cellAt : cell.size(); bool bold = cell.size() > a && (cell.fmt()[a].flags & F_BOLD);
                    l.t->cell(cell.text() + a, cell.size() - a, bold, cell.size() > a && (cell.fmt()[a].para & 3) == P_RIGHT, l.span); cell.cut(a);
                } else if (x.is("tr") && tab.size()) tab[tab.size() - 1].t->endRow();
                else if (x.is("tbl") && tab.size()) {
                    Lvl l = tab[tab.size() - 1]; tab.cut(tab.size() - 1);
                    if (!tab.size()) { o = &c.o; drawTable(c, *l.t); } else { l.t->maxWidth = 40; l.t->render(cell); }
                    l.t->~Table(); heap::kfree(l.t);
                }
            }
        }
        for (u64 i = 0; i < tab.size(); ++i) { tab[i].t->~Table(); heap::kfree(tab[i].t); }
    }
    static bool strHas(const char* s, const char* w) { u64 l = strlen(w); for (; *s; ++s) if (!strncmp(s, w, l)) return true; return false; }
};

bool readDocx(Ctx& c, Zip& z) {
    Docx d(c); Text t; c.r.kind = "Word";
    if (z.load("word/styles.xml", t)) d.readStyles(t);
    if (z.load("word/numbering.xml", t)) d.readNumbering(t);
    if (!z.load("word/document.xml", t)) return false;
    d.body(t);
    static const char* const NOTES[] = { "word/footnotes.xml", "word/endnotes.xml" };
    for (const char* extra : NOTES) {
        if (!z.load(extra, t)) continue;
        Rich notes; Ctx nc{ notes, c.r }; Docx nd(nc); nd.body(t);
        bool any = false; for (u64 i = 0; i < notes.size(); ++i) if (notes.text()[i] > ' ' || notes.text()[i] < 0) any = true;
        if (!any) continue;
        c.o.gap(); c.o.f = Fmt{}; c.o.f.para = headPara(3); c.o.put("Сноски\n"); c.o.f = Fmt{}; c.o.append(notes);
    }
    return true;
}

// ---- xlsx ----

struct XlsxFmt { int id; char code[80]; };

void readStrings(const Text& t, Vec<u32>& at, Text& pool) {
    Xml x(t.data(), t.size()); bool in = false;
    for (Xml::Tok k; (k = x.next()) != Xml::END;) {
        if (k == Xml::OPEN && x.is("si")) at.push((u32)pool.size());
        else if (k == Xml::OPEN && x.is("t")) in = true; else if (k == Xml::CLOSE && x.is("t")) in = false;
        else if (k == Xml::OPEN && x.is("rPh")) x.skip();
        else if (k == Xml::TEXT && in) x.text(pool);
    }
    at.push((u32)pool.size());
}

bool readXlsx(Ctx& c, Zip& z) {
    c.r.kind = "Excel";
    Text t, pool; Vec<u32> strs; Vec<XlsxFmt> fmts; Vec<int> xf; Vec<Rel> rels; bool d1904 = false;
    if (z.load("xl/sharedStrings.xml", t)) readStrings(t, strs, pool);
    if (z.load("xl/styles.xml", t)) {
        Xml x(t.data(), t.size()); bool cellXfs = false;
        for (Xml::Tok k; (k = x.next()) != Xml::END;) {
            if (x.is("cellXfs")) cellXfs = k == Xml::OPEN;
            if (k != Xml::OPEN) continue;
            if (x.is("numFmt")) { XlsxFmt f; f.id = x.attrInt("numFmtId", 0); if (x.attr("formatCode", f.code, sizeof(f.code))) fmts.push(f); }
            else if (x.is("xf") && cellXfs) xf.push(x.attrInt("numFmtId", 0));
        }
    }
    loadRels(z, "xl/workbook.xml", rels);
    if (!z.load("xl/workbook.xml", t)) return false;
    struct Sheet { char name[128]; char part[216]; }; Vec<Sheet> sheets; Xml w(t.data(), t.size());
    for (Xml::Tok k; (k = w.next()) != Xml::END;) {
        if (k != Xml::OPEN) continue;
        char v[64];
        if (w.is("workbookPr")) { w.attr("date1904", v, sizeof(v)); d1904 = v[0] == '1' || v[0] == 't'; }
        if (!w.is("sheet")) continue;
        Sheet s{}; w.attr("name", s.name, sizeof(s.name)); w.attr("id", v, sizeof(v));
        if (const char* p = relTarget(rels, v)) { u64 l = strlen(p); memcpy(s.part, p, l + 1); sheets.push(s); }
    }
    for (u64 i = 0; i < sheets.size() && !c.o.full; ++i) {
        if (!z.load(sheets[i].part, t)) continue;
        Table tab; tab.grid = false; tab.maxWidth = SHEET_WIDTH;
        Xml x(t.data(), t.size()); char type = 'n'; int style = 0, row = 0, col = 0; Text val, formula; bool inV = false, inF = false, chart = false;
        for (Xml::Tok k; (k = x.next()) != Xml::END;) {
            if (k == Xml::OPEN) {
                if (x.is("row")) { row = x.attrInt("r", row + 1); tab.rowTo(row - 1); col = 0; }
                else if (x.is("c")) {
                    char v[16]; type = x.attr("t", v, sizeof(v)) ? (!strcmp(v, "str") ? 'S' : !strcmp(v, "inlineStr") ? 'I' : v[0]) : 'n'; style = x.attrInt("s", 0); val.clear(); formula.clear();
                    if (x.attr("r", v, sizeof(v))) { int n = 0; for (const char* q = v; *q >= 'A' && *q <= 'Z' && n < 100000; ++q) n = n * 26 + (*q - 'A' + 1); if (n) col = n - 1; }
                } else if (x.is("v") || x.is("t")) inV = true; else if (x.is("f")) inF = true; else if (x.is("rPh")) x.skip(); else if (x.is("chartsheet")) chart = true;
            } else if (k == Xml::TEXT) { if (inV) x.text(val); else if (inF) x.text(formula); }
            else if (x.is("v") || x.is("t")) inV = false;
            else if (x.is("f")) inF = false;
            else if (x.is("c")) {
                tab.skipTo(col); ++col;
                // Формулу никто не посчитал (так пишут программы без Excel) - показываем её саму.
                if (!val.size() && formula.size()) { val.add("="); val.add(formula.data(), formula.size()); type = 'S'; }
                if (!val.size()) continue;
                Text out; bool right = false;
                if (type == 's') { u64 n = (u64)parseDouble(val.c()); if (n + 1 < strs.size()) out.add(pool.data() + strs[n], strs[n + 1] - strs[n]); }
                else if (type == 'b') out.add(val[0] == '1' ? "ИСТИНА" : "ЛОЖЬ");
                else if (type == 'n') { int id = style >= 0 && (u64)style < xf.size() ? xf[(u64)style] : 0; const char* code = nullptr; for (u64 q = 0; q < fmts.size(); ++q) if (fmts[q].id == id) code = fmts[q].code; formatCell(parseDouble(val.c()), id, code, d1904, out); right = true; }
                else if (type == 'd') out.add(val.c(), val.size() < 10 ? val.size() : 10);
                else out.add(val.data(), val.size());
                tab.cell(out.data(), out.size(), false, right);
            }
        }
        if (tab.empty() && (chart || sheets.size() > 1)) continue;
        c.o.gap(); c.o.f = Fmt{}; c.o.f.para = headPara(2); c.o.put(sheets[i].name); c.o.nl(); c.o.f = Fmt{};
        if (tab.empty()) { c.o.f.color = C_DIM; c.o.put("Лист пустой\n"); } else drawTable(c, tab);
    }
    return true;
}

// ---- pptx ----

void slide(Ctx& c, const Text& t, int no) {
    Xml x(t.data(), t.size()); Fmt run; bool title = false, inT = false, titled = false; u64 pStart = 0; u8 para = 0; Rich body; Text head; Table* tab = nullptr; u64 cellAt = 0;
    for (Xml::Tok k; (k = x.next()) != Xml::END;) {
        char v[32];
        if (k == Xml::OPEN) {
            if (x.is("sp")) title = false;
            else if (x.is("ph")) { x.attr("type", v, sizeof(v)); title = !strcmp(v, "title") || !strcmp(v, "ctrTitle"); if (!strcmp(v, "sldNum") || !strcmp(v, "dt") || !strcmp(v, "ftr")) { while ((k = x.next()) != Xml::END && !(k == Xml::CLOSE && x.is("sp"))) {} } }
            else if (x.is("p")) { pStart = body.size(); para = 0; }
            else if (x.is("pPr")) { if (x.attr("algn", v, sizeof(v))) para |= (u8)(!strcmp(v, "ctr") ? 1 : !strcmp(v, "r") ? 2 : 0); }
            else if (x.is("buChar")) para |= P_BULLET; else if (x.is("buAutoNum")) para |= P_NUM;
            else if (x.is("rPr")) { run = Fmt{}; if (x.attr("b", v, sizeof(v)) && v[0] == '1') run.flags |= F_BOLD; if (x.attr("u", v, sizeof(v)) && strcmp(v, "none")) run.flags |= F_UNDER; }
            else if (x.is("t")) inT = true; else if (x.is("br")) { if (title) head.add(" "); else body.nl(); }
            else if (x.is("tbl") && !tab) { void* m = heap::kmalloc(sizeof(Table)); if (m) tab = new (m) Table(); }
            else if (x.is("tc")) cellAt = body.size(); else if (x.is("Fallback")) x.skip();
        } else if (k == Xml::TEXT) { if (inT) { if (title) x.text(head); else { body.f = run; x.text([&](const char* s, u64 n) { body.put(s, n); }); } } }
        else if (x.is("t")) inT = false;
        else if (x.is("p")) { if (title) head.add(" "); else if (body.size() > pStart) { body.f = Fmt{}; body.nl(); body.setPara(pStart, para); } }
        else if (x.is("tc") && tab) { u64 a = cellAt < body.size() ? cellAt : body.size(); tab->cell(body.text() + a, body.size() - a); body.cut(a); }
        else if (x.is("tr") && tab) tab->endRow();
        else if (x.is("tbl") && tab) { int w = tab->render(body); if (w > c.r.cols) c.r.cols = w; tab->~Table(); heap::kfree(tab); tab = nullptr; }
    }
    if (tab) { tab->~Table(); heap::kfree(tab); }
    c.o.gap(); c.o.f = Fmt{}; c.o.f.para = headPara(2);
    u64 a = 0, e = head.size(); while (a < e && head[a] <= ' ' && head[a] >= 0) ++a; while (e > a && head[e - 1] <= ' ' && head[e - 1] >= 0) --e; titled = e > a;
    Text n; if (!titled) n.add("Слайд "); n.num(no); if (titled) { n.add(". "); n.add(head.data() + a, e - a); }
    c.o.put(n.data(), n.size());
    c.o.nl(); c.o.f = Fmt{}; c.o.append(body);
}

bool readPptx(Ctx& c, Zip& z) {
    c.r.kind = "PowerPoint";
    Vec<Rel> rels; loadRels(z, "ppt/presentation.xml", rels); Text t, s; if (!z.load("ppt/presentation.xml", t)) return false;
    Xml x(t.data(), t.size()); int no = 0;
    for (Xml::Tok k; (k = x.next()) != Xml::END && !c.o.full;) {
        if (k != Xml::OPEN || !x.is("sldId")) continue;
        // У sldId два атрибута id: свой номер и r:id. Нужен тот, что есть среди связей.
        for (u64 i = 0; i < rels.size(); ++i) if (x.hasValue(rels[i].id)) { if (z.load(rels[i].target, s)) slide(c, s, ++no); break; }
    }
    return no > 0;
}

// ---- OpenDocument ----

struct OdStyle { char name[48]; char parent[48]; u8 flags, color, align, size; i8 bold; };

struct Odf {
    Ctx& c; Vec<OdStyle> st; Vec<u32> numbered;       // hash имени стиля списка с номерами
    explicit Odf(Ctx& x) : c(x) {}
    static u32 hash(const char* s) { u32 h = 2166136261u; while (*s) h = (h ^ (u8)*s++) * 16777619u; return h; }
    const OdStyle* find(const char* n) const { for (u64 i = 0; i < st.size(); ++i) if (!strcmp(st[i].name, n)) return &st[i]; return nullptr; }

    void styles(const Text& t) {
        Xml x(t.data(), t.size()); OdStyle s{}; bool in = false; char list[48] = {}, v[48];
        for (Xml::Tok k; (k = x.next()) != Xml::END;) {
            if (k == Xml::CLOSE && x.is("style") && in) { in = false; const OdStyle* p = s.parent[0] ? find(s.parent) : nullptr; if (p) { if (!s.size) s.size = p->size; if (!s.align) s.align = p->align; s.flags |= p->flags; } st.push(s); continue; }
            if (k != Xml::OPEN) continue;
            if (x.is("body")) return;
            if (x.is("style")) { s = OdStyle{}; in = x.attr("name", s.name, sizeof(s.name)); x.attr("parent-style-name", s.parent, sizeof(s.parent)); }
            else if (x.is("text-properties") && in) {
                if (x.attr("font-weight", v, sizeof(v)) && (!strcmp(v, "bold") || v[0] >= '6')) s.flags |= F_BOLD;
                if (x.attr("text-underline-style", v, sizeof(v)) && strcmp(v, "none")) s.flags |= F_UNDER;
                if (x.attr("text-line-through-style", v, sizeof(v)) && strcmp(v, "none")) s.flags |= F_STRIKE;
                if (x.attr("font-size", v, sizeof(v))) { int pt = 0; for (const char* q = v; *q >= '0' && *q <= '9' && pt < 1000; ++q) pt = pt * 10 + (*q - '0'); if (pt) s.size = ptSize(pt * 2); }
                if (x.attr("color", v, sizeof(v))) s.color = nearColor(hexColor(v));
                if (x.attr("font-name", v, sizeof(v)) && (Docx::strHas(v, "Mono") || Docx::strHas(v, "Courier"))) s.flags |= F_MONO;
            } else if (x.is("paragraph-properties") && in) { if (x.attr("text-align", v, sizeof(v))) s.align = (u8)Docx::align(v); }
            else if (x.is("list-style")) x.attr("name", list, sizeof(list));
            else if (x.is("list-level-style-number") && list[0]) { numbered.push(hash(list)); list[0] = 0; }
            else if (x.is("list-level-style-bullet")) list[0] = 0;
        }
    }
    bool isNumbered(const char* n) const { u32 h = hash(n); for (u64 i = 0; i < numbered.size(); ++i) if (numbered[i] == h) return true; return false; }

    void body(const Text& t, bool sheets) {
        Xml x(t.data(), t.size()); bool in = false; Rich cell; Rich* o = &c.o;
        struct Tab { Table* t; u64 at; int rep, span, rowRep; bool num; }; Vec<Tab> tabs; Vec<u8> lists; Vec<Fmt> spans;
        Fmt cur; u8 para = 0; u64 pStart = 0; int inP = 0, page = 0; bool space = true;
        auto drop = [&](Table* p) { p->~Table(); heap::kfree(p); };
        for (Xml::Tok k; (k = x.next()) != Xml::END && !c.o.full;) {
            char v[128];
            if (x.is("body")) { in = k == Xml::OPEN; continue; }
            if (!in) continue;
            if (k == Xml::OPEN) {
                if (x.is("p") || x.is("h")) {
                    if (inP++) continue;                       // абзац рамки внутри абзаца
                    cur = Fmt{}; para = 0; space = true; pStart = o->size();
                    if (x.attr("style-name", v, 48)) if (const OdStyle* s = find(v)) { cur.flags = s->flags; cur.color = s->color; if (s->size) cur.size = s->size; para = s->align; }
                    if (x.is("h")) para |= headPara(x.attrInt("outline-level", 1)); else if (lists.size()) para |= lists[lists.size() - 1];
                } else if (x.is("span")) { spans.push(cur); if (x.attr("style-name", v, 48)) if (const OdStyle* s = find(v)) { cur.flags |= s->flags; if (s->color) cur.color = s->color; if (s->size) cur.size = s->size; } }
                else if (x.is("s")) { o->f = cur; for (int n = x.attrInt("c", 1); n > 0 && n < 1000; --n) o->put(" "); space = false; }
                else if (x.is("tab")) { o->f = cur; o->put("\t"); } else if (x.is("line-break")) { o->f = cur; o->nl(); space = true; }
                else if (x.is("list")) { u8 prev = lists.size() ? lists[lists.size() - 1] : (u8)P_BULLET; lists.push(x.attr("style-name", v, 48) ? (u8)(isNumbered(v) ? P_NUM : P_BULLET) : prev); }
                else if (x.is("page") && !sheets) { x.attr("name", v, sizeof(v)); o->gap(); o->f = Fmt{}; o->f.para = headPara(2); Text h; h.add("Слайд "); h.num(++page); h.add("\n"); o->put(h.data(), h.size()); o->f = Fmt{}; }
                else if (x.is("table")) {
                    if (sheets && !tabs.size()) { x.attr("name", v, sizeof(v)); o->gap(); o->f = Fmt{}; o->f.para = headPara(2); o->put(v); o->nl(); o->f = Fmt{}; }
                    void* m = heap::kmalloc(sizeof(Table)); if (!m) break;
                    Tab n{ new (m) Table(), 0, 1, 1, 1, false }; if (sheets) { n.t->grid = false; n.t->maxWidth = SHEET_WIDTH; } tabs.push(n); if (tabs.size() == 1) cell.cut(0); o = &cell;
                } else if (x.is("table-row") && tabs.size()) tabs[tabs.size() - 1].rowRep = x.attrInt("number-rows-repeated", 1);
                else if ((x.is("table-cell") || x.is("covered-table-cell")) && tabs.size()) {
                    Tab& b = tabs[tabs.size() - 1]; b.at = cell.size(); b.rep = x.attrInt("number-columns-repeated", 1); b.span = 1;
                    x.attr("value-type", v, sizeof(v)); b.num = !strcmp(v, "float") || !strcmp(v, "currency") || !strcmp(v, "percentage") || !strcmp(v, "date");
                }
                else if (x.is("annotation") || x.is("tracked-changes") || x.is("note-citation") || x.is("notes") || x.is("object") || x.is("forms") || x.is("sequence-decls")) x.skip();
                else if (x.is("note-body")) { o->f = cur; o->put(" ("); ++inP; }
            } else if (k == Xml::TEXT) {
                if (!inP) continue;
                o->f = cur; o->f.para = para;
                // Пробелы и переводы строк в XML считаются одним пробелом.
                x.text([&](const char* s, u64 n) { for (u64 i = 0; i < n; ++i) { char ch = s[i]; if (ch == '\n' || ch == '\t' || ch == '\r') ch = ' '; if (ch == ' ' && space) continue; space = ch == ' '; o->put(&ch, 1); } });
            } else {
                if (x.is("note-body")) { if (o->last() == ' ') o->cut(o->size() - 1); o->f = cur; o->put(")"); if (inP) --inP; }
                else if (x.is("p") || x.is("h")) { if (inP && --inP) { o->put(" "); continue; } o->f = Fmt{}; o->nl(); o->setPara(pStart < o->size() ? pStart : o->size(), para); }
                else if (x.is("span") && spans.size()) { cur = spans[spans.size() - 1]; spans.cut(spans.size() - 1); }
                else if (x.is("list") && lists.size()) lists.cut(lists.size() - 1);
                else if ((x.is("table-cell") || x.is("covered-table-cell")) && tabs.size()) {
                    Tab& b = tabs[tabs.size() - 1]; u64 a = b.at < cell.size() ? b.at : cell.size(), n = cell.size() - a;
                    if (!n && b.rep > 1) b.t->skipTo(b.t->col() + b.rep); else for (int i = 0; i < b.rep && i < 256; ++i) b.t->cell(cell.text() + a, n, n && (cell.fmt()[a].flags & F_BOLD), b.num);
                    cell.cut(a);
                } else if (x.is("table-row") && tabs.size()) tabs[tabs.size() - 1].t->endRow();
                else if (x.is("table") && tabs.size()) {
                    Tab b = tabs[tabs.size() - 1]; tabs.cut(tabs.size() - 1);
                    if (!tabs.size()) { o = &c.o; if (b.t->empty() && sheets) { o->f.color = C_DIM; o->put("Лист пустой\n"); o->f = Fmt{}; } else drawTable(c, *b.t); } else { b.t->maxWidth = 40; b.t->render(cell); }
                    drop(b.t);
                }
            }
        }
        for (u64 i = 0; i < tabs.size(); ++i) drop(tabs[i].t);
    }
};

bool readOdf(Ctx& c, Zip& z, const char* mime) {
    Text t; Odf o(c); bool sheets = Docx::strHas(mime, "spreadsheet");
    c.r.kind = sheets ? "Таблица OpenDocument" : Docx::strHas(mime, "presentation") ? "Презентация OpenDocument" : "Текст OpenDocument";
    if (z.load("styles.xml", t)) o.styles(t);
    if (!z.load("content.xml", t)) return false;
    o.styles(t); o.body(t, sheets);
    return true;
}

// ---- epub ----

bool readEpub(Ctx& c, Zip& z) {
    c.r.kind = "Книга EPUB"; Text t; char opf[256] = {}, v[256];
    if (!z.load("META-INF/container.xml", t)) return false;
    { Xml x(t.data(), t.size()); for (Xml::Tok k; (k = x.next()) != Xml::END;) if (k == Xml::OPEN && x.is("rootfile") && x.attr("full-path", opf, sizeof(opf))) break; }
    if (!z.load(opf, t)) return false;
    struct Item { char id[96]; char href[256]; }; Vec<Item> items; Text title, author; char in = 0; int parts = 0; bool headed = false;
    Xml x(t.data(), t.size());
    for (Xml::Tok k; (k = x.next()) != Xml::END && !c.o.full;) {
        if (k == Xml::TEXT) { if (in == 't') x.text(title); else if (in == 'a') x.text(author); continue; }
        in = 0; if (k != Xml::OPEN) continue;
        if (x.is("title") && !title.size()) in = 't'; else if (x.is("creator")) { if (author.size()) author.add(", "); in = 'a'; }
        else if (x.is("item")) { Item i; if (x.attr("id", i.id, sizeof(i.id)) && x.attr("href", v, sizeof(v))) { joinPath(opf, v, i.href, sizeof(i.href)); items.push(i); } }
        else if (x.is("itemref")) {
            if (!headed) { headed = true; c.o.f.para = headPara(1); c.o.put(title.data(), title.size()); c.o.nl(); c.o.f = Fmt{}; c.o.f.color = C_DIM; c.o.put(author.data(), author.size()); c.o.nl(); c.o.f = Fmt{}; }
            x.attr("idref", v, sizeof(v)); Text s;
            for (u64 i = 0; i < items.size(); ++i) if (!strcmp(items[i].id, v)) { if (z.load(items[i].href, s)) { c.o.gap(); readHtml(c, s.data(), s.size()); ++parts; } break; }
        }
    }
    return parts > 0;
}
}

bool readFlatOdf(Ctx& c, const Text& t) {
    const char* s = t.data(); u64 n = t.size() < 4096 ? t.size() : 4096; Text head; head.add(s, n); const char* h = head.c();
    if (!Docx::strHas(h, "<office:document")) return false;
    bool sheets = Docx::strHas(h, "opendocument.spreadsheet"); c.r.kind = "OpenDocument";
    Odf o(c); o.styles(t); o.body(t, sheets);
    return true;
}

bool readZip(Ctx& c, const u8* d, u64 n) {
    Zip z; unzip::Entry e; Text m;
    if (!z.a.open(d, n)) return false;
    if (z.a.find("word/document.xml", e)) return readDocx(c, z);
    if (z.a.find("xl/workbook.xml", e)) return readXlsx(c, z);
    if (z.a.find("ppt/presentation.xml", e)) return readPptx(c, z);
    if (z.a.find("META-INF/container.xml", e)) return readEpub(c, z);
    if (z.a.find("content.xml", e)) { z.load("mimetype", m); return readOdf(c, z, m.c()); }
    // Книга FB2 в архиве.
    z.a.rewind();
    while (z.a.next(e)) { u64 l = strlen(e.name); if (l > 4 && !strcmp(e.name + l - 4, ".fb2") && e.size <= MAX_PART) { Text raw, u; if (!z.load(e.name, raw)) return false; toUtf8(reinterpret_cast<const u8*>(raw.data()), raw.size(), u); return readFb2(c, u.data(), u.size()); } }
    return false;
}
}
